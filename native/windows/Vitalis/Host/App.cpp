#include "App.h"

#include "../Panels/PanelContentFactory.h"
#include "Platform/ElevatedMode.h"
#include "Platform/ElevatedTask.h"
#include "Platform/ExitAfter.h"
#include "Platform/GpuPreference.h"
#include "Platform/LoginItem.h"
#include "Platform/NumberFormat.h"
#include "Platform/SettingsIpc.h"
#include "Platform/SettingsLauncher.h"
#include "Platform/Strings.h"
#include "Platform/SystemMotion.h"
#include "Platform/TaskbarRules.h"
#include "Platform/TaskbarSupport.h"
#include "Platform/TickPace.h"
#include "Platform/TrayModel.h"
#include "StringIds.h"

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace vitalis::host {
namespace {

// Environment variable that keeps the Run value untouched. Automated runs and tests set it to 1, so the
// developer's start-at-login entry is never read or written by them.
constexpr wchar_t kNoLoginItemVariable[] = L"VITALIS_NO_LOGIN_ITEM";

// Upper bound of an executable path (the extended-length path limit).
constexpr std::size_t kMaxPathChars = 32768;

// Tick interval when the settings cannot be read: the default of contracts.md (1 s).
constexpr UINT kDefaultIntervalMs = 1000;

// Time the settings process has to close after the close request of the tray menu Quit, before it is ended.
constexpr DWORD kSettingsStopGraceMs = 2000;

// The process rows of the settings for a panel: the stored count, or the default when the settings cannot be read.
int ProcessRowsOf(CoreBridge& core)
{
    const std::optional<SettingsSummary> settings = core.Settings();
    return static_cast<int>(settings ? settings->processRows : kDefaultProcessRows);
}

// The content of a panel module with the process rows of the settings and whether the process list is possible (the
// elevation of this process). The count is set before the window measures it.
std::unique_ptr<IPanelContent> PanelContentWithRows(const std::string& module, int processRows, bool processElevated)
{
    std::unique_ptr<IPanelContent> content = CreatePanelContent(module);
    content->SetProcessRows(processRows);
    content->SetProcessListPossible(processElevated);
    return content;
}

// UTF-16 to UTF-8 for log lines. Empty for empty or invalid input.
std::string ToUtf8(std::wstring_view text)
{
    if (text.empty()) {
        return {};
    }
    const int length = static_cast<int>(text.size());
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        return {};
    }
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), length, out.data(), size, nullptr, nullptr);
    return out;
}

// "(x,y)" of a point, for the diagnostics.
std::string DescribePoint(POINT point)
{
    return "(" + std::to_string(point.x) + "," + std::to_string(point.y) + ")";
}

// "(l,t,r,b)" of a rectangle, for the diagnostics.
std::string DescribeRect(const RECT& rect)
{
    return "(" + std::to_string(rect.left) + "," + std::to_string(rect.top) + "," + std::to_string(rect.right) + "," +
           std::to_string(rect.bottom) + ")";
}

// "(l,t,w,h)" of the open panel, for the diagnostics. "none" when no panel is open.
std::string DescribePanel(bool open, const PanelWindow* panel)
{
    if (!open || panel == nullptr) {
        return "none";
    }
    const RECT placed = panel->PlacedRect();
    return "(" + std::to_string(placed.left) + "," + std::to_string(placed.top) + "," +
           std::to_string(placed.right - placed.left) + "," + std::to_string(placed.bottom - placed.top) + ")";
}

// The commands of a controller decision by name, for the diagnostics. "none" for an empty list.
std::string DescribeDecision(const std::vector<PanelCommand>& commands)
{
    if (commands.empty()) {
        return "none";
    }
    std::string text;
    for (const PanelCommand& command : commands) {
        if (!text.empty()) {
            text += "+";
        }
        switch (command.kind) {
        case PanelCommandKind::Open:
            text += "open";
            break;
        case PanelCommandKind::Switch:
            text += "switch";
            break;
        case PanelCommandKind::Activate:
            text += "activate";
            break;
        case PanelCommandKind::Close:
            text += "close";
            break;
        }
    }
    return text;
}

// True only when the variable is exactly "1".
bool LoginItemDisabledByEnvironment()
{
    wchar_t value[4] = {};
    const DWORD length = GetEnvironmentVariableW(kNoLoginItemVariable, value, static_cast<DWORD>(std::size(value)));
    return length == 1 && value[0] == L'1';
}

// Full path of this executable for the Run value. Empty when the system does not report one.
std::wstring ExecutablePath()
{
    std::wstring path(MAX_PATH, L'\0');
    while (true) {
        const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (length == 0) {
            return {};
        }
        // A length below the buffer size means the whole path fitted.
        if (length < path.size()) {
            path.resize(length);
            return path;
        }
        if (path.size() >= kMaxPathChars) {
            return {};
        }
        path.resize(std::min(path.size() * 2, kMaxPathChars), L'\0');
    }
}

// Current value of the performance counter. The open latency of a panel (SC-009) is measured with it.
std::int64_t PerformanceTicks()
{
    LARGE_INTEGER ticks{};
    QueryPerformanceCounter(&ticks);
    return ticks.QuadPart;
}

// Milliseconds since startTicks.
double ElapsedMs(std::int64_t startTicks)
{
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    if (frequency.QuadPart <= 0) {
        return 0.0;
    }
    return static_cast<double>(PerformanceTicks() - startTicks) * 1000.0 / static_cast<double>(frequency.QuadPart);
}

// One decimal with a dot, so the log line reads the same in every locale.
std::string FormatMs(double ms)
{
    char text[32] = {};
    std::snprintf(text, sizeof(text), "%.1f", ms);
    return text;
}

// Name of a clock reason in the log lines.
const char* ClockReasonName(ClockReason reason)
{
    switch (reason) {
    case ClockReason::Lock:
        return "lock";
    case ClockReason::Display:
        return "display";
    case ClockReason::Suspend:
        return "suspend";
    }
    return "unknown";
}

// Name of a GPU preference outcome in the log lines.
const char* GpuPreferenceName(GpuPreferenceResult result)
{
    switch (result) {
    case GpuPreferenceResult::Written:
        return "written";
    case GpuPreferenceResult::AlreadySet:
        return "already set";
    case GpuPreferenceResult::Failed:
        return "failed";
    }
    return "unknown";
}

}  // namespace

App::App(AppPaths paths, AppOptions options)
    : paths_(std::move(paths)),
      options_(std::move(options)),
      log_(paths_.logFile(), LogLevel::Info),
      controller_(efficiency_, GetCurrentThreadId()),
      routeLauncher_(processLauncher_, shellTokenLauncher_, elevated::IsProcessElevated()),
      settingsLauncher_(routeLauncher_, ExecutablePath())
{
}

App::~App() = default;

int App::Run()
{
    const int started = Start();
    // A background start that the start decision ends (ADR 0010) leaves here without a message loop.
    if (started != kExitOk || exitAtStart_) {
        Shutdown();
        return started;
    }

    MSG message{};
    BOOL result = 0;
    while ((result = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    // WM_QUIT carries the exit code posted by PostQuitMessage; -1 means the loop itself failed.
    const int exitCode = result == 0 ? static_cast<int>(message.wParam) : kExitFailed;
    if (result < 0) {
        log_.log(LogLevel::Error, "message loop failed");
    }
    Shutdown();
    return exitCode;
}

int App::Start()
{
    // The data folder comes first: the log and the core live in it.
    if (!paths_.ensureCreated()) {
        return kExitStartupFailed;
    }
    log_.log(LogLevel::Info, "resident start");

    // The per-app GPU preference asks Windows for the integrated GPU (ADR 0001, amendment of 2026-12-07). It runs before
    // the first tray icon, panel or Direct2D target of this process. An entry that is already set is never overwritten.
    const GpuPreferenceResult gpu = EnsurePowerSavingGpuPreference(ExecutablePath());
    log_.log(gpu == GpuPreferenceResult::Failed ? LogLevel::Notice : LogLevel::Info,
             std::string("gpu preference: ") + GpuPreferenceName(gpu));

    // The optional elevated mode (ADR 0010): the token of this process and the logon task, read once at start.
    const elevated::ElevationState elevation = elevated::QueryElevationState();
    taskInstalled_ = elevation.taskInstalled;
    processElevated_ = elevation.processElevated;
    log_.log(LogLevel::Info, elevation.processElevated ? "process: elevated" : "process: not elevated");
    log_.log(LogLevel::Info, elevation.taskInstalled ? "elevated mode: logon task present" : "elevated mode: off");

    // The language follows the system UI language; the core and the tray make the same choice.
    language_ = SystemLanguage();
    log_.log(LogLevel::Info, language_ == kLangEnUs ? "language: en-US" : "language: pt-BR");

    // EcoQoS and below-normal priority come before anything heavy starts (SC-005).
    controller_.onStartup();
    log_.log(LogLevel::Info,
             controller_.stateString() + (efficiency_.IsThrottled() ? ", throttled" : ", not throttled"));

    core_ = CoreBridge::Create(CoreBridgeOptions{paths_.root()}, &log_);
    if (!core_) {
        log_.log(LogLevel::Error, "core could not start; exiting");
        return kExitStartupFailed;
    }
    log_.log(LogLevel::Info, "core " + CoreBridge::CoreVersion() + " ready");

    // Settings: the interval of the tick, and the start at login. An unreadable setting counts as on (the default).
    const std::optional<SettingsSummary> settings = core_->Settings();
    if (settings) {
        intervalMs_ = settings->updateIntervalS * 1000;
        crispIcon_ = settings->crispIcon;
    } else {
        intervalMs_ = kDefaultIntervalMs;
        log_.log(LogLevel::Error, "settings could not be read; default interval, start at login not changed");
    }

    // The start decision of the elevated mode (ADR 0010, table C) and the Run value that goes with it.
    const elevated::StartInputs inputs{elevation.taskInstalled, settings ? settings->startAtLogin : true,
                                       options_.background, elevation.processElevated};
    const elevated::StartPlan plan = elevated::PlanStart(inputs);
    if (settings || elevation.taskInstalled) {
        ApplyStartAtLogin(plan.runValue == elevated::RunValueAction::Write, elevation.taskInstalled);
    }
    if (plan.action == elevated::StartAction::ExitSilently) {
        // Only a --background start of the logon task gets here; the task's elevated copy, or the setting, decides.
        log_.log(LogLevel::Info, elevation.processElevated
                                     ? "background start: start at login is off; exiting"
                                     : "background start: not elevated while the logon task is on; exiting");
        exitAtStart_ = true;
        return kExitOk;
    }

    try {
        window_.emplace(*this);
        PowerEventCallbacks callbacks;
        callbacks.OnActivityChanged = [this](const ActivityChange& change) { SetPaused(change); };
        power_.emplace(std::move(callbacks));
        if (!power_->RegisterFor(window_->Hwnd())) {
            log_.log(LogLevel::Notice, "session or display notifications are unavailable");
        }

        tray_.emplace(window_->Hwnd(), *this, &log_);
        tray_->SetCrispIcon(crispIcon_);

        if (elevation.processElevated) {
            // UIPI (ADR 0010): the settings process, a second start and explorer.exe (TaskbarCreated) are not elevated.
            // Their messages must still reach this window, so each one is allowed through the filter.
            const bool settingsOk = window_->AllowFromLowerIntegrity(SettingsChangedMessage());
            const bool openOk = window_->AllowFromLowerIntegrity(OpenSettingsMessage());
            const bool quitOk = window_->AllowFromLowerIntegrity(elevated::ResidentQuitMessage());
            const bool taskbarOk = window_->AllowFromLowerIntegrity(TaskbarCreatedMessage());
            // The appbar callback of the taskbar widget is allowed when the widget starts (ApplyDisplayMode), not here.
            if (settingsOk && openOk && quitOk && taskbarOk) {
                log_.log(LogLevel::Info, "elevated: messages from the user's other processes allowed (UIPI filter)");
            } else {
                log_.log(LogLevel::Error, "elevated: the UIPI filter could not be set for every message");
            }
        }
    } catch (const std::exception& error) {
        log_.log(LogLevel::Error, std::string("window or tray could not be created: ") + error.what());
        return kExitFailed;
    }

    // The widget side is set before the host is made: the setting read above, or the right side when the settings cannot be read.
    taskbarPosition_ = settings ? settings->taskbarPosition : vitalis::WidgetSide::Right;

    // The display mode (taskbar widget, T025) comes before the layout, so that in taskbar mode the indicator icons are
    // never added to the notification area and removed again: the setting read above, or the tray when it cannot be read.
    ApplyDisplayMode(settings ? settings->displayMode : DisplayMode::Tray);

    if (const std::optional<vitalis::Layout> layout = core_->Layout()) {
        tray_->ApplyLayout(*layout);
        log_.log(LogLevel::Info, "layout applied, revision " + std::to_string(layout->revision));
    } else {
        // TrayHost::ApplyFrame reads the layout again on the next tick.
        log_.log(LogLevel::Error, "layout could not be read at start");
    }

    // A pause that the power events reported already stops the clock: it must not tick until it resumes.
    if (!paused_) {
        const UINT tickMs = vitalis::TickPaceMs(intervalMs_, panelOpen_);
        if (!window_->StartTick(tickMs)) {
            log_.log(LogLevel::Error, "tick timer could not start");
            return kExitFailed;
        }
        log_.log(LogLevel::Info, "tick every " + std::to_string(tickMs) + " ms");
    }

    if (options_.exitAfterSeconds) {
        // A timer of its own, so --exit-after also ends a run whose clock stays paused.
        if (!window_->StartExitTimer(ExitAfterDelayMs(*options_.exitAfterSeconds))) {
            log_.log(LogLevel::Error, "exit timer could not start");
            return kExitFailed;
        }
    }

    // One tick at once, so the icons show their values without waiting for the first interval.
    if (!paused_) {
        OnTick();
    }

    // Diagnostic (--debug-open-panel): the panel opens at start, anchored to the first icon.
    if (options_.debugOpenPanel) {
        OpenDebugPanel(*options_.debugOpenPanel);
    }
    // Diagnostic (--debug-open-menu): the context menu opens at start and runs until it closes.
    if (options_.debugOpenMenu && tray_) {
        tray_->ShowDebugMenu();
    }

    // The first-run hint is a balloon about the tray icons, so it is shown only when they are in use, and waits until the
    // shell has accepted one. TakeFirstRunHint persists the flag, so it is called only when the hint can be shown.
    if (vitalis::FirstRunHintDue(taskbar_.has_value(), tray_->HasIcons()) && core_->TakeFirstRunHint()) {
        ShowFirstRunHint();
    }
    return kExitOk;
}

void App::Shutdown()
{
    // The panel goes first: it reads the core's panel state and its window belongs to the message window. It closes at once,
    // and the reset also destroys a window that is still fading out.
    ClosePanel();
    panelWindow_.reset();
    // The tick stops after the panel closes, because closing the panel re-arms the timer (ApplyTickPace).
    if (window_) {
        window_->StopTick();
    }
    if (core_) {
        // Pausing flushes history and records a gap; vt_destroy flushes again.
        core_->SetActivity(VT_PAUSED);
        core_->DiagnosticsDrain(log_);
    }
    // The taskbar widget goes before the tray, as declared. It exists only in taskbar mode.
    taskbar_.reset();
    fullscreenTray_ = false;
    widgetIconWanted_ = false;
    // Icons first, then the power registrations, then the window they were made for, then the core.
    tray_.reset();
    power_.reset();
    window_.reset();
    core_.reset();
    log_.log(LogLevel::Info, "resident stop");
}

void App::ApplyStartAtLogin(bool wanted, bool elevatedTaskInstalled)
{
    if (LoginItemDisabledByEnvironment()) {
        log_.log(LogLevel::Info, "start at login: not changed (VITALIS_NO_LOGIN_ITEM is set)");
        return;
    }
    const std::wstring path = ExecutablePath();
    if (path.empty()) {
        log_.log(LogLevel::Error, "start at login: the executable path is unknown");
        return;
    }

    RunKeyLoginItemStore store;
    LoginItem item(store, path);
    if (elevatedTaskInstalled) {
        // The elevated mode task starts Vitalis at sign-in (ADR 0010): the Run value stays absent, so no second copy starts.
        const bool stale = store.Read().has_value();
        const LoginItemResult result = item.ApplyForTask(wanted, true);
        if (!result.ok) {
            log_.log(LogLevel::Error, "start at login: " + ToUtf8(result.error));
        } else if (stale) {
            log_.log(LogLevel::Info, "start at login: the elevated mode task starts Vitalis; a stale Run value was removed");
        } else {
            log_.log(LogLevel::Info, "start at login: the elevated mode task starts Vitalis");
        }
        return;
    }
    // Writes only when the stored value differs. Enabling needs the exact command; disabling needs no value.
    const bool differs = wanted ? !item.IsEnabled() : store.Read().has_value();
    if (!differs) {
        return;
    }
    const LoginItemResult result = item.Apply(wanted);
    if (result.ok) {
        log_.log(LogLevel::Info, wanted ? "start at login: enabled" : "start at login: disabled");
    } else {
        log_.log(LogLevel::Error, "start at login: " + ToUtf8(result.error));
    }
}

void App::SetPaused(const ActivityChange& change)
{
    if (change.paused == paused_) {
        return;
    }
    paused_ = change.paused;
    if (!core_ || !window_) {
        return;
    }
    // One line per transition: the event that caused it and the raw Windows value it reported.
    const std::string detail = std::string(": reason=") + ClockReasonName(change.reason) +
                               " code=" + std::to_string(change.code);
    if (paused_) {
        window_->StopTick();
        core_->SetActivity(VT_PAUSED);
        log_.log(LogLevel::Notice, "clock paused" + detail);
        return;
    }
    core_->SetActivity(VT_ACTIVE);
    if (!window_->StartTick(vitalis::TickPaceMs(intervalMs_, panelOpen_))) {
        log_.log(LogLevel::Error, "tick timer could not restart");
    }
    log_.log(LogLevel::Notice, "clock resumed" + detail);
    // One tick at once and no catch-up for the time that passed.
    OnTick();
}

void App::ApplyTickPace()
{
    // A paused clock stays paused; the pace applies when it resumes.
    if (paused_ || !window_) {
        return;
    }
    if (!window_->StartTick(vitalis::TickPaceMs(intervalMs_, panelOpen_))) {
        log_.log(LogLevel::Error, "tick timer could not restart with the panel pace");
    }
}

void App::ShowFirstRunHint()
{
    const std::wstring title = LoadStringForLanguage(strings::IDS_HINT_FIRST_RUN_TITLE, language_);
    const std::wstring body = LoadStringForLanguage(strings::IDS_HINT_FIRST_RUN_BODY, language_);
    const bool shown = tray_->ShowBalloon(title, body);
    log_.log(LogLevel::Info, shown ? "first-run hint shown" : "first-run hint refused by the shell");
}

void App::RedrawIcons()
{
    if (tray_) {
        tray_->OnThemeOrDpiChanged();
    }
}

void App::ApplyDisplayMode(DisplayMode mode)
{
    if (!window_ || !tray_ || !core_) {
        return;
    }
    displayMode_ = mode;

    // The mode the shell runs: taskbar only when it is requested and this Windows build supports it (TaskbarRules).
    const vitalis::DisplayModeValue requested =
        mode == DisplayMode::Taskbar ? vitalis::DisplayModeValue::Taskbar : vitalis::DisplayModeValue::Tray;
    // The build is read only when the taskbar is requested: a tray setting adds no call (disabled means free).
    const vitalis::DisplayModeValue runs = requested == vitalis::DisplayModeValue::Taskbar
                                               ? vitalis::EffectiveDisplayMode(requested, vitalis::CurrentBuild())
                                               : vitalis::DisplayModeValue::Tray;
    const DisplayMode effective =
        runs == vitalis::DisplayModeValue::Taskbar ? DisplayMode::Taskbar : DisplayMode::Tray;

    if (effective == DisplayMode::Taskbar) {
        if (!taskbar_) {
            taskbar_.emplace(window_->Hwnd(), *this, &log_);
            // A new host evaluates the full-screen rule again at its Start; that calls OnWidgetFullscreenChanged
            // when the hide holds. The host starts in the Starting state, which wants the application icon.
            fullscreenTray_ = false;
            widgetIconWanted_ = true;
            log_.log(LogLevel::Info, "display mode: taskbar");
            if (processElevated_) {
                // UIPI (ADR 0010, ADR 0021): explorer.exe sends the appbar callback of the widget from a lower
                // integrity level. The filter is idempotent and is set once, here, before the host registers its
                // appbar. The probe message is posted by this process and needs no entry.
                if (!window_->AllowFromLowerIntegrity(TaskbarAppBarMessage())) {
                    log_.log(LogLevel::Error,
                             "elevated: the UIPI filter for the taskbar appbar message could not be set");
                }
            }
            // The indicator icons leave the notification area. The single application icon stays there: the new host starts
            // in the Starting state, which wants it. Later changes come from the host through OnWidgetApplicationIconWanted.
            tray_->SetMode(vitalis::TrayMode::AppIconOnly);
        }
        taskbar_->SetPosition(taskbarPosition_);
        taskbar_->Start(*core_);
        return;
    }

    if (mode == DisplayMode::Taskbar) {
        log_.log(LogLevel::Notice, "taskbar mode is not supported on this Windows build; keeping the tray");
    }
    const bool hadWidget = taskbar_.has_value();
    ShowIndicatorIcons();
    if (hadWidget) {
        log_.log(LogLevel::Info, "display mode: tray");
    }
}

void App::ShowIndicatorIcons()
{
    if (!tray_) {
        return;
    }
    if (taskbar_) {
        taskbar_->Stop();
        taskbar_.reset();
    }
    // No widget is left, so no full-screen hide is in effect and no application icon is wanted (runtime state only).
    fullscreenTray_ = false;
    widgetIconWanted_ = false;
    // The indicator icons come back with their last readings, then the current layout is applied to them.
    tray_->SetMode(vitalis::TrayMode::Indicators);
    if (core_) {
        if (const std::optional<vitalis::Layout> layout = core_->Layout()) {
            tray_->ApplyLayout(*layout);
        }
    }
}

void App::OnTrayCallback(WPARAM wParam, LPARAM lParam)
{
    if (tray_) {
        tray_->OnTrayCallback(wParam, lParam);
    }
}

void App::OnTick()
{
    ReleaseDestroyedPanel();
    if (!core_ || !tray_) {
        return;
    }
    if (const std::optional<FrameView> frame = core_->Tick()) {
        tickRefused_ = false;
        // ApplyFrame reads the layout again when the frame's layout_revision differs from the applied one.
        tray_->ApplyFrame(*core_, *frame);
        if (taskbar_) {
            taskbar_->ApplyFrame(*core_, *frame);
            // Without a widget the user would keep one icon and no reading, so the indicator icons come back. The
            // stored mode stays, and the next start of Vitalis tries the widget again.
            if (taskbar_->StartFailed()) {
                log_.log(LogLevel::Error, "taskbar: the widget could not be created; the tray icons are shown");
                ShowIndicatorIcons();
                // The same gate as at start: the balloon about the tray icons is due once the widget is gone.
                if (vitalis::FirstRunHintDue(taskbar_.has_value(), tray_->HasIcons()) && core_->TakeFirstRunHint()) {
                    ShowFirstRunHint();
                }
            }
        }
        // The core rewrote capabilities.json. The settings window refreshes through this broadcast (T105).
        if (frame->capabilitiesChanged()) {
            if (vitalis::ipc::BroadcastCapabilitiesChanged()) {
                log_.log(LogLevel::Info, "capabilities changed; broadcast sent");
            } else {
                log_.log(LogLevel::Error, "capabilities changed; broadcast not queued");
            }
        }
    } else if (!tickRefused_) {
        tickRefused_ = true;
        log_.log(LogLevel::Error, "the core refused a tick");
    }
    // While a panel is open its details refresh on every tick (contracts.md, Panel).
    RefreshPanel();
    core_->DiagnosticsDrain(log_);
}

void App::OnExitTimer()
{
    // --exit-after: stop the tick and leave the message loop once. The timer fires whether or not the clock is paused.
    if (window_) {
        window_->StopTick();
    }
    PostQuitMessage(0);
}

std::optional<LRESULT> App::OnPowerOrSession(UINT message, WPARAM wParam, LPARAM lParam)
{
    if (!power_) {
        return std::nullopt;
    }
    return power_->HandleMessage(message, wParam, lParam);
}

void App::OnDpiChanged(UINT, const RECT&)
{
    RedrawIcons();
    if (taskbar_) {
        taskbar_->OnDisplayOrDpiChanged();
    }
}

void App::OnThemeChanged()
{
    RedrawIcons();
    if (taskbar_) {
        taskbar_->OnColorsChanged();
    }
}

void App::OnLocaleChanged()
{
    // The shell's own numbers (chart readouts) read the regional format again on their next text.
    InvalidateNumberStyle();
    if (!core_) {
        return;
    }
    const LocaleSeparators separators = CoreBridge::UserLocaleSeparators();
    if (!core_->SetLocale(separators.decimal, separators.group)) {
        log_.log(LogLevel::Error, "the core refused the locale separators");
    }
}

void App::OnDisplayChanged()
{
    RedrawIcons();
    if (taskbar_) {
        taskbar_->OnDisplayOrDpiChanged();
    }
}

void App::OnTaskbarCreated()
{
    log_.log(LogLevel::Info, "taskbar created again; the tray icons are added again");
    if (tray_) {
        tray_->OnTaskbarCreated();
    }
    if (taskbar_) {
        taskbar_->OnTaskbarCreated();
    }
}

void App::OnSettingsChanged()
{
    if (!core_) {
        return;
    }
    if (!core_->SettingsReload()) {
        log_.log(LogLevel::Error, "settings reload refused by the core");
    } else {
        log_.log(LogLevel::Info, "settings reloaded");
    }
    if (const std::optional<vitalis::Layout> layout = core_->Layout(); layout && tray_) {
        tray_->ApplyLayout(*layout);
        log_.log(LogLevel::Info, "layout applied, revision " + std::to_string(layout->revision));
    }
    const std::optional<SettingsSummary> settings = core_->Settings();
    if (!settings) {
        return;
    }
    intervalMs_ = settings->updateIntervalS * 1000;
    crispIcon_ = settings->crispIcon;
    if (tray_) {
        tray_->SetCrispIcon(crispIcon_);
    }
    // The widget side follows the setting at once; a host made by the display mode change below starts with it.
    taskbarPosition_ = settings->taskbarPosition;
    if (taskbar_) {
        taskbar_->SetPosition(taskbarPosition_);
    }
    // The display mode changes at once, with no restart. Only a change of the setting reaches ApplyDisplayMode.
    if (settings->displayMode != displayMode_) {
        ApplyDisplayMode(settings->displayMode);
    }
    // The open panel lists the process rows of the setting: its content is made again with the new count (as a panel switch
    // makes one) and then refreshed with the current details, so its card has the new height at once.
    if (panelOpen_ && panelWindow_) {
        panelWindow_->SetContent(
            PanelContentWithRows(panelModule_, static_cast<int>(settings->processRows), processElevated_));
        RefreshPanel();
    }
    // start_at_login takes effect now, as at the start: the Run value follows the setting, or stays absent while the
    // elevated mode task starts Vitalis (ADR 0010, PlanStart).
    const elevated::StartInputs inputs{taskInstalled_, settings->startAtLogin, false, false};
    ApplyStartAtLogin(elevated::PlanStart(inputs).runValue == elevated::RunValueAction::Write, taskInstalled_);
    // A paused clock stays paused; the new interval applies when it resumes.
    if (!paused_ && window_ && !window_->StartTick(vitalis::TickPaceMs(intervalMs_, panelOpen_))) {
        log_.log(LogLevel::Error, "tick timer could not restart with the new interval");
    }
}

void App::OnCapabilitiesChanged()
{
    // W3: the panels read the capabilities through the core. The tray has nothing to change here.
}

void App::OnOpenSettings(WPARAM pageIndex)
{
    // A second start of Vitalis.exe sends 0, so the general page opens; an index outside the pages does the same.
    LaunchSettings(vitalis::SettingsPageForRequest(pageIndex));
}

void App::OnQuitRequested()
{
    // The elevated mode helper replaces this copy with an elevated one (ADR 0010). The message loop ends here and
    // Shutdown runs as on a quit from the tray menu, except that a running settings process is left alone (the settings
    // window itself starts this helper).
    log_.log(LogLevel::Info, "quit requested by the elevated mode helper");
    PostQuitMessage(0);
}

void App::OnAppBarCallback(WPARAM wParam, LPARAM lParam)
{
    // The appbar notifications of the taskbar widget. Without a widget (tray mode) they are ignored.
    if (taskbar_) {
        taskbar_->OnAppBarCallback(wParam, lParam);
    }
}

void App::OnTaskbarProbe()
{
    // The probe thread posts a wake-up with no data: a new UI Automation snapshot is ready, and the taskbar host takes it
    // from the probe itself. Without a host (tray mode, or a host that has been released) the wake-up does nothing.
    if (taskbar_) {
        taskbar_->OnProbeWake();
    }
}

void App::OnDwmColorizationChanged()
{
    // The accent color changed (WM_DWMCOLORIZATIONCOLORCHANGED): the widget's palette is read again.
    if (taskbar_) {
        taskbar_->OnColorsChanged();
    }
}

void App::OnSettingsMenu(vitalis::ipc::SettingsPage page)
{
    LaunchSettings(page);
}

void App::OnQuitMenu()
{
    // Only the menu Quit stops the settings process; the elevated mode helper quit comes from the settings window itself.
    const SettingsStopResult stopped =
        StopSettingsProcesses(settingsProcessControl_, ExecutablePath(), kSettingsStopGraceMs);
    if (stopped.found != 0) {
        log_.log(LogLevel::Info, "quit: settings process stopped (closed " + std::to_string(stopped.closed) + ", ended " +
                                     std::to_string(stopped.terminated) + ", failed " + std::to_string(stopped.failed) + ")");
    }
}

void App::LaunchSettings(vitalis::ipc::SettingsPage page)
{
    // VitalisSettings.exe is single-instance, so a repeated start only brings its window forward.
    std::wstring error;
    if (settingsLauncher_.Open(page, error)) {
        log_.log(LogLevel::Info, "settings: started page " + ToUtf8(vitalis::ipc::SettingsPageName(page)));
    } else {
        // Silent for the user: the failure is only logged (no balloon, no message box).
        log_.log(LogLevel::Error, "settings: " + ToUtf8(error));
    }
}

void App::OnPopupOpen(std::optional<std::uint16_t> slot, const RECT& rect, POINT point)
{
    // Hover opens no panel (owner decision, 2026-12-06): the system tooltip shows the value. One Notice line per hover
    // open, for the diagnostics: the raw anchor, the indicator and its icon rectangle, and the open panel.
    const std::string target = slot ? std::to_string(*slot) : std::string("none");
    const std::string iconRect = slot ? DescribeRect(rect) : std::string("none");
    log_.log(LogLevel::Notice, "popup open: anchor=" + DescribePoint(point) + " slot=" + target + " rect=" + iconRect +
                                   " panel=" + DescribePanel(panelOpen_, panelWindow_.get()) + " (no panel)");
}

void App::OnPopupClose(POINT point)
{
    // Logged only (owner decision, 2026-12-06): closing a panel never waits for the pointer.
    log_.log(LogLevel::Notice, "popup close: anchor=" + DescribePoint(point));
}

void App::OnPanelEscape()
{
    ApplyPanelCommands(panelController_.Escape(), RECT{});
}

void App::OnPanelDeactivated()
{
    // The panel lost the keyboard: a click outside it closes it (owner decision, 2026-12-06). The controller ignores the
    // event when no panel is open.
    ApplyPanelCommands(panelController_.Deactivate(GetTickCount64()), RECT{});
}

void App::OnPanelFirstPaint()
{
    // SC-009: from the click (NIN_SELECT or NIN_KEYSELECT) to the first painted frame.
    log_.log(LogLevel::Info, "panel: opened " + panelModule_ + " in " + FormatMs(ElapsedMs(openStartTicks_)) + " ms");
}

void App::OnPanelFadeFinished(bool opening, std::int64_t elapsedMs, int steps)
{
    // Diagnostics of the transition (ADR 0023): its duration and the timer steps it got.
    log_.log(LogLevel::Info, std::string("panel: fade ") + (opening ? "in " : "out ") + std::to_string(elapsedMs) + " ms, " +
                                 std::to_string(steps) + " steps");
}

void App::OnPanelInteraction()
{
    RefreshHistory();
}

std::optional<HistoryResult> App::OnPanelQueryHistory(const std::string& seriesCsv, std::uint32_t rangeS, std::uint32_t bars)
{
    // The same query as the panel's history (RefreshHistory), for a floating row chart. The core is used from the UI thread only.
    if (!core_) {
        return std::nullopt;
    }
    return core_->HistoryQuery(seriesCsv, rangeS, bars);
}

void App::OnPanelFocusDenied(bool fallbackGranted)
{
    // The Log class has no warning level; Notice is the level kept for support.
    log_.log(LogLevel::Notice, "panel keyboard focus not granted");
    log_.log(LogLevel::Notice,
             fallbackGranted ? "panel keyboard focus fallback: granted" : "panel keyboard focus fallback: not granted");
}

void App::ApplyPanelCommands(const std::vector<PanelCommand>& commands, const RECT& anchor)
{
    for (const PanelCommand& command : commands) {
        switch (command.kind) {
        case PanelCommandKind::Open:
            if (!OpenPanel(command.module, anchor)) {
                // The window was not created: the controller forgets the open, so its state matches the window.
                panelController_.AbandonOpen();
            }
            break;
        case PanelCommandKind::Switch:
            SwitchPanel(command.module, anchor);
            break;
        case PanelCommandKind::Activate:
            if (panelWindow_) {
                panelWindow_->Activate();
            }
            break;
        case PanelCommandKind::Close:
            // The user dismissed the panel (Esc, the same indicator or a click outside): it fades out, unless the system
            // asks for less motion.
            ClosePanel(vitalis::ClientAreaAnimationEnabled());
            break;
        }
    }
}

bool App::OpenPanel(const std::string& module, const RECT& anchor)
{
    ClosePanel();
    // A window that is still fading out is destroyed at once, before the new one exists (ADR 0023).
    panelWindow_.reset();
    if (!core_) {
        return false;
    }

    // The core samples the panel's sources from here on (architecture Decision 11). The module is set before the
    // window exists, so the first details are for this module.
    core_->SetPanel(module);
    controller_.SetPanelOpen(true);
    panelModule_ = module;

    auto content = PanelContentWithRows(module, ProcessRowsOf(*core_), processElevated_);
    panelWindow_ = std::make_unique<PanelWindow>(*this, std::move(content), anchor, vitalis::ClientAreaAnimationEnabled());
    if (!panelWindow_->IsAlive()) {
        log_.log(LogLevel::Error, "panel: window could not be created");
        panelWindow_.reset();
        panelModule_.clear();
        core_->SetPanel(std::nullopt);
        controller_.SetPanelOpen(false);
        return false;
    }
    panelOpen_ = true;
    ApplyTickPace();
    RefreshPanel();
    panelWindow_->StartFadeIn();
    return true;
}

void App::SwitchPanel(const std::string& module, const RECT& anchor)
{
    if (!panelOpen_ || !panelWindow_ || !core_) {
        return;
    }
    log_.log(LogLevel::Notice, "panel switch: " + panelModule_ + " -> " + module);
    // Another module starts at the top of its details; the same module keeps its scroll offset.
    const bool otherModule = module != panelModule_;
    core_->SetPanel(module);
    panelModule_ = module;
    // The window turns invisible while it takes the new content and place (ADR 0023).
    panelWindow_->ArmFadeIn(vitalis::ClientAreaAnimationEnabled());
    panelWindow_->SetContent(PanelContentWithRows(module, ProcessRowsOf(*core_), processElevated_));
    if (otherModule) {
        panelWindow_->ResetScroll();
    }
    panelWindow_->MoveTo(anchor);
    RefreshPanel();
    panelWindow_->StartFadeIn();
}

void App::ClosePanel(bool animate)
{
    if (!panelOpen_) {
        return;
    }
    panelOpen_ = false;
    // The panel's state closes at once; only its picture may stay for the fade. Both calls are safe inside the panel's own
    // procedure. The object goes on a later tick (ReleaseDestroyedPanel).
    if (panelWindow_) {
        if (animate) {
            panelWindow_->FadeOut();
        } else {
            panelWindow_->Destroy();
        }
    }
    log_.log(LogLevel::Info, "panel: closed " + panelModule_);
    panelModule_.clear();
    if (core_) {
        core_->SetPanel(std::nullopt);
    }
    controller_.SetPanelOpen(false);
    ApplyTickPace();
}

void App::ReleaseDestroyedPanel()
{
    if (panelWindow_ && !panelWindow_->IsAlive()) {
        panelWindow_.reset();
    }
}

void App::RefreshPanel()
{
    if (!panelOpen_ || !panelWindow_ || !core_) {
        return;
    }
    if (const std::optional<PanelData> details = core_->PanelDetails()) {
        panelWindow_->Update(*details);
    }
    RefreshHistory();
}

void App::RefreshHistory()
{
    if (!panelOpen_ || !panelWindow_ || !core_) {
        return;
    }
    // The window asks for the history when a query is due (on open, on a range change and every 10 s while open).
    const std::optional<PanelHistoryRequest> request = panelWindow_->HistoryDue(GetTickCount64());
    if (!request) {
        return;
    }
    if (const std::optional<HistoryResult> result = core_->HistoryQuery(request->seriesCsv, request->rangeS, request->bars)) {
        panelWindow_->SetHistory(*result);
    }
}

std::optional<std::string> App::ModuleForSlot(std::uint16_t slot)
{
    if (!core_) {
        return std::nullopt;
    }
    const std::optional<vitalis::Layout> layout = core_->Layout();
    if (!layout) {
        return std::nullopt;
    }
    for (const LayoutSlot& item : layout->slots) {
        if (item.slot == slot) {
            return item.module;
        }
    }
    return std::nullopt;
}

void App::OpenDebugPanel(const std::string& module)
{
    if (!core_ || !window_) {
        return;
    }
    const std::optional<vitalis::Layout> layout = core_->Layout();
    if (!layout || layout->slots.empty()) {
        log_.log(LogLevel::Error, "panel: no tray icon to anchor the debug panel to");
        return;
    }
    const LayoutSlot& first = layout->slots.front();

    // The icon rectangle of the first indicator. An empty rectangle anchors the panel to the cursor.
    RECT icon{};
    if (const std::optional<GUID> guid = TrayGuidFor(first.indicator, first.gpuSlot)) {
        NOTIFYICONIDENTIFIER identifier{};
        identifier.cbSize = sizeof(identifier);
        identifier.hWnd = window_->Hwnd();
        identifier.guidItem = *guid;
        if (FAILED(Shell_NotifyIconGetRect(&identifier, &icon))) {
            icon = RECT{};
        }
    }
    openStartTicks_ = PerformanceTicks();
    ApplyPanelCommands(panelController_.Select(module, first.slot, GetTickCount64()), icon);
}

void App::OnSelect(std::uint16_t slot, const RECT& rect, POINT point)
{
    // A click or tap on an indicator (NIN_SELECT), or Enter or Space on a focused one (NIN_KEYSELECT), opens the panel
    // activated. A second click on the same indicator closes it (PanelController::Select).
    openStartTicks_ = PerformanceTicks();
    ReleaseDestroyedPanel();
    std::string decision = "none";
    if (const std::optional<std::string> module = ModuleForSlot(slot)) {
        const std::vector<PanelCommand> commands = panelController_.Select(*module, slot, GetTickCount64());
        ApplyPanelCommands(commands, rect);
        decision = DescribeDecision(commands);
    }
    // One Notice line per click: the raw anchor, the indicator, its icon rectangle, the DPI the panel was sized with,
    // the panel rectangle that resulted and the controller decision.
    const std::string dpi = panelOpen_ && panelWindow_ ? std::to_string(panelWindow_->Dpi()) : std::string("none");
    log_.log(LogLevel::Notice, "panel open: anchor=" + DescribePoint(point) + " slot=" + std::to_string(slot) +
                                   " rect=" + DescribeRect(rect) + " dpi=" + dpi +
                                   " panel=" + DescribePanel(panelOpen_, panelWindow_.get()) + " decision=" + decision);
}

void App::OnWidgetSelect(std::uint16_t slot, const RECT& rectScreenPx)
{
    // The widget's delegate call carries no pointer position, so the center of the item rectangle is the anchor of the
    // diagnostic line. The panel opens exactly as for a tray icon.
    const POINT center{(rectScreenPx.left + rectScreenPx.right) / 2, (rectScreenPx.top + rectScreenPx.bottom) / 2};
    OnSelect(slot, rectScreenPx, center);
}

void App::OnWidgetContextMenu(POINT screenPoint)
{
    // The right click of the widget opens the same context menu as the right click of the tray.
    if (tray_) {
        tray_->OpenContextMenu(screenPoint);
    }
}

void App::OnWidgetApplicationIconWanted(bool wanted)
{
    // The host calls this only when the wanted value changes. The application icon replaces the indicator icons while the
    // widget starts, is unavailable or has no room for an item; when it is not wanted, the notification area shows nothing.
    // While the widget is hidden for full screen, the indicator icons are shown instead (TrayModeInTaskbarMode).
    widgetIconWanted_ = wanted;
    if (tray_) {
        tray_->SetMode(vitalis::TrayModeInTaskbarMode(fullscreenTray_, wanted));
    }
}

void App::OnWidgetFullscreenChanged(bool hidden)
{
    // While the widget is hidden for full screen, the per-indicator tray icons take its place, as in tray mode. The previous
    // state returns when the hide ends. Runtime state only: the stored display_mode is not changed.
    fullscreenTray_ = hidden;
    if (!taskbar_ || !tray_) {
        return;
    }
    tray_->SetMode(vitalis::TrayModeInTaskbarMode(hidden, widgetIconWanted_));
    if (hidden && core_) {
        // The indicator icons come back with their last readings; the current layout is applied as in ApplyDisplayMode.
        if (const std::optional<vitalis::Layout> layout = core_->Layout()) {
            tray_->ApplyLayout(*layout);
        }
    }
    log_.log(LogLevel::Info,
             hidden ? "taskbar: full screen, tray icons shown" : "taskbar: full screen ended, tray icons hidden");
}

}  // namespace vitalis::host
