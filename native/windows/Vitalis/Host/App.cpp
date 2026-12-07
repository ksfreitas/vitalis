#include "App.h"

#include "Platform/LoginItem.h"
#include "Platform/Strings.h"
#include "StringIds.h"

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <exception>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>

namespace vitalis::host {
namespace {

// Environment variable that keeps the Run value untouched. Automated runs and tests set it to 1, so the
// developer's start-at-login entry is never read or written by them.
constexpr wchar_t kNoLoginItemVariable[] = L"VITALIS_NO_LOGIN_ITEM";

// Upper bound of an executable path (the extended-length path limit).
constexpr std::size_t kMaxPathChars = 32768;

// Tick interval when the settings cannot be read: the default of contracts.md (1 s).
constexpr UINT kDefaultIntervalMs = 1000;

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

}  // namespace

App::App(AppPaths paths, AppOptions options)
    : paths_(std::move(paths)),
      options_(std::move(options)),
      log_(paths_.logFile(), LogLevel::Info),
      controller_(efficiency_, GetCurrentThreadId())
{
}

int App::Run()
{
    const int started = Start();
    if (started != kExitOk) {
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

    // Settings: the interval of the tick, and the Run value when it differs from start_at_login.
    if (const std::optional<SettingsSummary> settings = core_->Settings()) {
        intervalMs_ = settings->updateIntervalS * 1000;
        ApplyStartAtLogin(settings->startAtLogin);
    } else {
        intervalMs_ = kDefaultIntervalMs;
        log_.log(LogLevel::Error, "settings could not be read; default interval, start at login not changed");
    }

    try {
        window_.emplace(*this);
        PowerEventCallbacks callbacks;
        callbacks.OnActivityChanged = [this](bool paused) { SetPaused(paused); };
        // The tray does not use battery values yet, so OnBatteryChanged stays empty.
        power_.emplace(std::move(callbacks));
        if (!power_->RegisterFor(window_->Hwnd())) {
            log_.log(LogLevel::Notice, "session or display notifications are unavailable");
        }

        tray_.emplace(window_->Hwnd(), *this, &log_);
    } catch (const std::exception& error) {
        log_.log(LogLevel::Error, std::string("window or tray could not be created: ") + error.what());
        return kExitFailed;
    }

    if (const std::optional<vitalis::Layout> layout = core_->Layout()) {
        tray_->ApplyLayout(*layout);
    } else {
        // TrayHost::ApplyFrame reads the layout again on the next tick.
        log_.log(LogLevel::Error, "layout could not be read at start");
    }

    if (!window_->StartTick(intervalMs_)) {
        log_.log(LogLevel::Error, "tick timer could not start");
        return kExitFailed;
    }
    log_.log(LogLevel::Info, "tick every " + std::to_string(intervalMs_) + " ms");

    if (options_.exitAfterSeconds) {
        exitAtMs_ = GetTickCount64() + static_cast<std::uint64_t>(*options_.exitAfterSeconds) * 1000;
    }

    // One tick at once, so the icons show their values without waiting for the first interval.
    OnTick();

    // The first-run hint is a balloon on the tray icons, so it waits until the shell has accepted one.
    // TakeFirstRunHint persists the flag, so it is called only when the hint can be shown.
    if (tray_->HasIcons() && core_->TakeFirstRunHint()) {
        ShowFirstRunHint();
    }
    return kExitOk;
}

void App::Shutdown()
{
    if (window_) {
        window_->StopTick();
    }
    if (core_) {
        // Pausing flushes history and records a gap; vt_destroy flushes again.
        core_->SetActivity(VT_PAUSED);
        core_->DiagnosticsDrain(log_);
    }
    // Icons first, then the power registrations, then the window they were made for, then the core.
    tray_.reset();
    power_.reset();
    window_.reset();
    core_.reset();
    log_.log(LogLevel::Info, "resident stop");
}

void App::ApplyStartAtLogin(bool wanted)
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

void App::SetPaused(bool paused)
{
    if (paused == paused_) {
        return;
    }
    paused_ = paused;
    if (!core_ || !window_) {
        return;
    }
    if (paused) {
        window_->StopTick();
        core_->SetActivity(VT_PAUSED);
        log_.log(LogLevel::Info, "clock paused");
        return;
    }
    core_->SetActivity(VT_ACTIVE);
    if (!window_->StartTick(intervalMs_)) {
        log_.log(LogLevel::Error, "tick timer could not restart");
    }
    log_.log(LogLevel::Info, "clock resumed");
    // One tick at once and no catch-up for the time that passed.
    OnTick();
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

void App::OnTrayCallback(WPARAM wParam, LPARAM lParam)
{
    if (tray_) {
        tray_->OnTrayCallback(wParam, lParam);
    }
}

void App::OnTick()
{
    if (!core_ || !tray_) {
        return;
    }
    if (const std::optional<FrameView> frame = core_->Tick()) {
        tickRefused_ = false;
        // ApplyFrame reads the layout again when the frame's layout_revision differs from the applied one.
        tray_->ApplyFrame(*core_, *frame);
    } else if (!tickRefused_) {
        tickRefused_ = true;
        log_.log(LogLevel::Error, "the core refused a tick");
    }
    core_->DiagnosticsDrain(log_);

    if (exitAtMs_ && window_ && GetTickCount64() >= *exitAtMs_) {
        // --exit-after: stop the timer and leave the message loop once.
        exitAtMs_.reset();
        window_->StopTick();
        PostQuitMessage(0);
    }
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
}

void App::OnThemeChanged()
{
    RedrawIcons();
}

void App::OnLocaleChanged()
{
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
}

void App::OnTaskbarCreated()
{
    log_.log(LogLevel::Info, "taskbar created again; the tray icons are added again");
    if (tray_) {
        tray_->OnTaskbarCreated();
    }
}

void App::OnSettingsChanged()
{
    if (!core_) {
        return;
    }
    if (!core_->SettingsReload()) {
        log_.log(LogLevel::Error, "settings reload refused by the core");
    }
    if (const std::optional<vitalis::Layout> layout = core_->Layout(); layout && tray_) {
        tray_->ApplyLayout(*layout);
    }
    // start_at_login is applied at start only (T081); a change made in Settings takes effect at the next start.
    const std::optional<SettingsSummary> settings = core_->Settings();
    if (!settings) {
        return;
    }
    intervalMs_ = settings->updateIntervalS * 1000;
    // A paused clock stays paused; the new interval applies when it resumes.
    if (!paused_ && window_ && !window_->StartTick(intervalMs_)) {
        log_.log(LogLevel::Error, "tick timer could not restart with the new interval");
    }
}

void App::OnCapabilitiesChanged()
{
    // W3: the panels read the capabilities through the core. The tray has nothing to change here.
}

void App::OnOpenSettings()
{
    // W4: open or focus the Settings window (VitalisSettings.exe). Ignored until then.
}

void App::OnPopupOpen(std::uint16_t, const RECT&)
{
    // W3: open the panel of this slot anchored to the icon, then controller_.SetPanelOpen(true), which turns
    // process EcoQoS off while the panel is visible. Ignored until then.
}

void App::OnPopupClose()
{
    // W3: close the panel after the 200 ms rule, then controller_.SetPanelOpen(false).
}

void App::OnKeySelect(std::uint16_t, const RECT&)
{
    // W3: keyboard focus on an indicator opens its panel, the same as a hover. Ignored until then.
}

void App::OnSelect(std::uint16_t, const RECT&)
{
    // W3: a click on an indicator (touch) may open its panel. Ignored until then.
}

}  // namespace vitalis::host
