#include "TaskbarWatcher.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include "Platform/Log.h"
#include "Platform/TaskbarRules.h"

#include <optional>
#include <string_view>

namespace vitalis::host {
namespace {

// Class name of the taskbar window of Explorer, the window that holds the notification area.
constexpr wchar_t kTaskbarClassName[] = L"Shell_TrayWnd";

// wParam of the wake-ups that the watcher posts to its own window through the appbar callback message: one for a coalesced
// OnTaskbarMoved and one for a coalesced OnForegroundMoved. They are not ABN_* values (those are 0 to 3), so OnAppBarMessage
// can tell them apart.
constexpr WPARAM kMovedWakeupCode = 0x5A5A;
constexpr WPARAM kForegroundWakeupCode = 0x5A5B;

void Note(vitalis::Log* log, vitalis::LogLevel level, std::string_view message)
{
    if (log != nullptr) {
        log->log(level, message);
    }
}

// APPBARDATA for the messages that need only the window and the callback message (ABM_NEW and ABM_REMOVE).
APPBARDATA MakeAppBarData(HWND window, UINT callbackMessage)
{
    APPBARDATA data{};
    data.cbSize = sizeof(data);
    data.hWnd = window;
    data.uCallbackMessage = callbackMessage;
    return data;
}

// The physical rectangle of a RECT, as the pure taskbar rules take it.
vitalis::PixelRect ToPixelRect(const RECT& rect)
{
    return vitalis::PixelRect{rect.left, rect.top, rect.right, rect.bottom};
}

// Reads the rectangle and the monitor of a window: two user32 calls, with no shell round trip and no allocation. A null
// window reads as an empty rectangle and no monitor. A window that is gone keeps the empty rectangle.
void ReadPlacement(HWND window, RECT& rect, HMONITOR& monitor)
{
    rect = RECT{};
    monitor = nullptr;
    if (window == nullptr) {
        return;
    }
    GetWindowRect(window, &rect);
    monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
}

}  // namespace

TaskbarWatcher* TaskbarWatcher::active_ = nullptr;

TaskbarWatcher::TaskbarWatcher(HWND messageWindow, UINT appBarCallbackMessage, ITaskbarWatcherDelegate& delegate,
    vitalis::Log* log)
    : messageWindow_(messageWindow), appBarCallbackMessage_(appBarCallbackMessage), delegate_(delegate), log_(log)
{
}

TaskbarWatcher::~TaskbarWatcher()
{
    Stop();
}

bool TaskbarWatcher::Start()
{
    if (started_) {
        return true;
    }
    if (messageWindow_ == nullptr || appBarCallbackMessage_ == 0) {
        Note(log_, vitalis::LogLevel::Notice, "taskbar watcher not started: no message window");
        return false;
    }

    // Explorer not running: the taskbar window does not exist. The watcher stays stopped and the host decides what to show.
    trayHwnd_ = FindWindowW(kTaskbarClassName, nullptr);
    if (trayHwnd_ == nullptr) {
        Note(log_, vitalis::LogLevel::Notice, "taskbar watcher not started: taskbar window not found");
        return false;
    }
    DWORD processId = 0;
    GetWindowThreadProcessId(trayHwnd_, &processId);
    if (processId == 0) {
        trayHwnd_ = nullptr;
        Note(log_, vitalis::LogLevel::Notice, "taskbar watcher not started: taskbar process not found");
        return false;
    }
    lastTrayRect_ = RECT{};
    GetWindowRect(trayHwnd_, &lastTrayRect_);

    // Callback-only appbar: ABM_NEW is the only registration call. ABM_SETPOS and ABM_QUERYPOS are never sent, so no work
    // area is reserved (architecture Decision 5; the spike kept the work area unchanged).
    APPBARDATA data = MakeAppBarData(messageWindow_, appBarCallbackMessage_);
    if (SHAppBarMessage(ABM_NEW, &data) == 0) {
        trayHwnd_ = nullptr;
        Note(log_, vitalis::LogLevel::Notice, "taskbar watcher not started: appbar registration failed");
        return false;
    }
    appBarRegistered_ = true;

    // Out-of-context hooks: the callbacks run on this thread, in its message loop, and no code is injected into Explorer.
    // Location and reorder are scoped to the taskbar process; the foreground hook is global, so the changes of this
    // process reach the fullscreen rule too.
    // The location, reorder and foreground-location hooks are scoped to one process each. Process-scoped hooks are an
    // accepted trade-off (ADR 0019): their event volume is not measured yet, and no timer or polling replaces them.
    constexpr DWORD kOutOfContext = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    locationHook_ = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr,
        &TaskbarWatcher::TrayEventProc, processId, 0, kOutOfContext);
    reorderHook_ = SetWinEventHook(EVENT_OBJECT_REORDER, EVENT_OBJECT_REORDER, nullptr,
        &TaskbarWatcher::TrayEventProc, processId, 0, kOutOfContext);
    foregroundHook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
        &TaskbarWatcher::ForegroundEventProc, 0, 0, WINEVENT_OUTOFCONTEXT);
    if (locationHook_ == nullptr || reorderHook_ == nullptr || foregroundHook_ == nullptr) {
        Note(log_, vitalis::LogLevel::Notice, "taskbar watcher not started: event hook failed");
        Stop();
        return false;
    }

    active_ = this;
    started_ = true;
    needsRestart_ = false;
    InvalidateAppBar();
    lastVisible_ = -1;
    lastHidden_ = false;
    // The foreground window at start has no event yet, so its process is hooked here (T076).
    ReinstallForegroundHook(GetForegroundWindow());
    Note(log_, vitalis::LogLevel::Info, "taskbar watcher started");
    return true;
}

void TaskbarWatcher::Stop()
{
    if (locationHook_ != nullptr) {
        UnhookWinEvent(locationHook_);
        locationHook_ = nullptr;
    }
    if (reorderHook_ != nullptr) {
        UnhookWinEvent(reorderHook_);
        reorderHook_ = nullptr;
    }
    if (foregroundHook_ != nullptr) {
        UnhookWinEvent(foregroundHook_);
        foregroundHook_ = nullptr;
    }
    if (foregroundLocationHook_ != nullptr) {
        UnhookWinEvent(foregroundLocationHook_);
        foregroundLocationHook_ = nullptr;
    }
    foregroundWindow_ = nullptr;
    if (appBarRegistered_) {
        APPBARDATA data = MakeAppBarData(messageWindow_, appBarCallbackMessage_);
        SHAppBarMessage(ABM_REMOVE, &data);
        appBarRegistered_ = false;
    }
    if (active_ == this) {
        active_ = nullptr;
    }
    trayHwnd_ = nullptr;
    lastTrayRect_ = RECT{};
    movePending_ = false;
    foregroundMovePending_ = false;
    evaluatedWindow_ = nullptr;
    evaluatedRect_ = RECT{};
    evaluatedMonitor_ = nullptr;
    InvalidateAppBar();
    lastVisible_ = -1;
    lastHidden_ = false;
    if (started_) {
        started_ = false;
        Note(log_, vitalis::LogLevel::Info, "taskbar watcher stopped");
    }
}

AppBarInfo TaskbarWatcher::ReadAppBar() const
{
    AppBarInfo info;
    if (trayHwnd_ == nullptr) {
        return info;
    }

    // The two appbar results come from the cache while it is filled (T010). A failed read fills nothing, so it is asked
    // again.
    if (!appBarCache_.filled) {
        APPBARDATA data{};
        data.cbSize = sizeof(data);
        data.hWnd = trayHwnd_;
        if (SHAppBarMessage(ABM_GETTASKBARPOS, &data) == 0) {
            return info;
        }
        const std::optional<vitalis::TaskbarEdge> edge = vitalis::EdgeFromAppBar(data.uEdge);
        if (!edge) {
            return info;
        }
        appBarCache_.edge = *edge;
        appBarCache_.rect = data.rc;
        appBarCache_.autoHide = (SHAppBarMessage(ABM_GETSTATE, &data) & ABS_AUTOHIDE) != 0;
        appBarCache_.filled = true;
    }

    info.edge = appBarCache_.edge;
    info.rect = appBarCache_.rect;
    info.autoHide = appBarCache_.autoHide;
    info.valid = IsRectEmpty(&info.rect) == FALSE;

    // Auto-hide state (architecture Decision 6, Path B): the taskbar counts as hidden by the direction rule of TaskbarRules.h,
    // which compares the visible part with the one of the last read. The visible part is the window rectangle of
    // Shell_TrayWnd cut to the monitor; the thickness is the one of the appbar rectangle.
    if (info.valid && info.autoHide) {
        RECT window{};
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        const HMONITOR screen = MonitorFromWindow(trayHwnd_, MONITOR_DEFAULTTONEAREST);
        if (GetWindowRect(trayHwnd_, &window) != FALSE && GetMonitorInfoW(screen, &monitor) != FALSE) {
            // The pure rules of TaskbarRules.h: the visible part, then the hidden state from the last read.
            const vitalis::PixelRect taskbar = ToPixelRect(info.rect);
            const long visible = vitalis::VisibleThickness(ToPixelRect(window), ToPixelRect(monitor.rcMonitor),
                                                           info.edge);
            info.hidden = vitalis::IsTaskbarHidden(visible, lastVisible_, vitalis::TaskbarThickness(info.edge, taskbar),
                                                   lastHidden_);
            lastVisible_ = visible;
            lastHidden_ = info.hidden;
        }
    } else {
        lastVisible_ = -1;
        lastHidden_ = false;
    }
    return info;
}

vitalis::NotificationState TaskbarWatcher::ReadNotificationState() const
{
    QUERY_USER_NOTIFICATION_STATE state{};
    if (FAILED(SHQueryUserNotificationState(&state))) {
        return vitalis::NotificationState::AcceptsNotifications;
    }
    switch (state) {
    case QUNS_NOT_PRESENT:
        return vitalis::NotificationState::NotPresent;
    case QUNS_BUSY:
        return vitalis::NotificationState::Busy;
    case QUNS_RUNNING_D3D_FULL_SCREEN:
        return vitalis::NotificationState::RunningD3DFullScreen;
    case QUNS_PRESENTATION_MODE:
        return vitalis::NotificationState::PresentationMode;
    case QUNS_ACCEPTS_NOTIFICATIONS:
        return vitalis::NotificationState::AcceptsNotifications;
    case QUNS_QUIET_TIME:
        return vitalis::NotificationState::QuietTime;
    case QUNS_APP:
        return vitalis::NotificationState::App;
    }
    return vitalis::NotificationState::AcceptsNotifications;
}

void TaskbarWatcher::InvalidateAppBar()
{
    // Only the cached appbar results are dropped. The last visible thickness and hidden result are kept: the direction rule of
    // IsTaskbarHidden compares each read with the one before it, and a taskbar move invalidates the cache on every step.
    appBarCache_ = AppBarCache{};
}

void TaskbarWatcher::InvalidateAppBarForMove()
{
    // With auto-hide on, the taskbar moves on its own while it slides in or out, and Explorer is busy with the slide: each
    // SHAppBarMessage read then waits on it for about 90 ms, which delayed the widget's reaction to the slide (measured on the
    // development machine with the timeline sampler; hands-on record pending). The edge, the rectangle and the auto-hide flag do
    // not change in a slide, and a real change of them comes with ABN_POSCHANGED or ABN_STATECHANGE, which invalidate. The visible
    // part is read from the window rectangle, which needs no call into Explorer.
    if (appBarCache_.filled && appBarCache_.autoHide) {
        return;
    }
    InvalidateAppBar();
}

bool TaskbarWatcher::NeedsRestart() const
{
    return needsRestart_;
}

void TaskbarWatcher::OnTaskbarCreated()
{
    // The appbar and the hooks of the old Explorer are gone with it. Remove what is left, then install again.
    Stop();
    if (!Start()) {
        // Start has logged its reason. The flag lets the host retry from a later event; no timer is started here (T024).
        needsRestart_ = true;
        Note(log_, vitalis::LogLevel::Notice, "taskbar watcher: re-arm after TaskbarCreated failed");
    }
}

bool TaskbarWatcher::OnAppBarMessage(WPARAM wParam, LPARAM lParam)
{
    if (!started_) {
        return false;
    }
    if (wParam == kMovedWakeupCode) {
        // Cleared before the call, so events that arrive during the call post a new wake-up.
        movePending_ = false;
        InvalidateAppBarForMove();
        delegate_.OnTaskbarMoved();
        return true;
    }
    if (wParam == kForegroundWakeupCode) {
        // Cleared before the read, so location events that arrive after it post a new wake-up.
        foregroundMovePending_ = false;
        EvaluateForegroundMove();
        return true;
    }
    // An appbar notification (ABN_POSCHANGED, ABN_STATECHANGE and the others) may change the rectangle, the edge or the
    // auto-hide state, so the cached appbar results are dropped before the delegate reads them (T010).
    InvalidateAppBar();
    delegate_.OnAppBarNotify(static_cast<UINT>(wParam), lParam);
    return true;
}

void CALLBACK TaskbarWatcher::TrayEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG, DWORD, DWORD)
{
    TaskbarWatcher* self = active_;
    if (self == nullptr) {
        return;
    }
    try {
        self->OnTrayEvent(event, hwnd, idObject);
    } catch (...) {
        // A hook procedure must not throw; the event is dropped.
    }
}

void CALLBACK TaskbarWatcher::ForegroundEventProc(HWINEVENTHOOK, DWORD, HWND hwnd, LONG idObject, LONG, DWORD, DWORD)
{
    TaskbarWatcher* self = active_;
    if (self == nullptr || idObject != OBJID_WINDOW) {
        return;
    }
    try {
        self->OnForegroundEvent(hwnd);
    } catch (...) {
        // A hook procedure must not throw; the event is dropped.
    }
}

void CALLBACK TaskbarWatcher::ForegroundLocationProc(HWINEVENTHOOK, DWORD, HWND hwnd, LONG idObject, LONG, DWORD, DWORD)
{
    TaskbarWatcher* self = active_;
    if (self == nullptr || idObject != OBJID_WINDOW) {
        return;
    }
    try {
        self->OnForegroundLocation(hwnd);
    } catch (...) {
        // A hook procedure must not throw; the event is dropped.
    }
}

void TaskbarWatcher::OnForegroundEvent(HWND foreground)
{
    if (!started_) {
        return;
    }
    // The location hook moves to the process of the new foreground window before the delegate reads the rule's inputs.
    ReinstallForegroundHook(foreground);
    delegate_.OnForegroundChanged(foreground);
}

void TaskbarWatcher::OnForegroundLocation(HWND window)
{
    // Only the foreground window itself counts: its process may have other windows that move without changing the rule.
    if (!started_ || window == nullptr || window != foregroundWindow_) {
        return;
    }
    RECT rect{};
    HMONITOR monitor = nullptr;
    ReadPlacement(window, rect, monitor);
    // A location event that leaves the rectangle and the monitor unchanged is not reported (T034).
    if (SameAsEvaluated(window, rect, monitor)) {
        return;
    }
    // One wake-up per burst: the wake-up reads the placement again, so it reports the latest state. No timer is used.
    if (foregroundMovePending_) {
        return;
    }
    foregroundMovePending_ = PostMessageW(messageWindow_, appBarCallbackMessage_, kForegroundWakeupCode, 0) != FALSE;
}

void TaskbarWatcher::EvaluateForegroundMove()
{
    if (foregroundWindow_ == nullptr) {
        return;
    }
    RECT rect{};
    HMONITOR monitor = nullptr;
    ReadPlacement(foregroundWindow_, rect, monitor);
    if (SameAsEvaluated(foregroundWindow_, rect, monitor)) {
        return;
    }
    evaluatedWindow_ = foregroundWindow_;
    evaluatedRect_ = rect;
    evaluatedMonitor_ = monitor;
    delegate_.OnForegroundMoved(foregroundWindow_);
}

bool TaskbarWatcher::SameAsEvaluated(HWND window, const RECT& rect, HMONITOR monitor) const
{
    return window == evaluatedWindow_ && monitor == evaluatedMonitor_ && EqualRect(&rect, &evaluatedRect_) != FALSE;
}

void TaskbarWatcher::ReinstallForegroundHook(HWND foreground)
{
    // One location hook at a time: the one of the previous foreground process goes first.
    if (foregroundLocationHook_ != nullptr) {
        UnhookWinEvent(foregroundLocationHook_);
        foregroundLocationHook_ = nullptr;
    }
    foregroundWindow_ = foreground;
    // The placement of the new foreground window is the evaluated one from now on, so later location events compare with it.
    evaluatedWindow_ = foreground;
    ReadPlacement(foreground, evaluatedRect_, evaluatedMonitor_);
    DWORD processId = 0;
    if (foreground != nullptr) {
        GetWindowThreadProcessId(foreground, &processId);
    }
    if (processId == 0) {
        return;
    }
    // Out-of-context and scoped to the process, as the other hooks; the events of this process itself are skipped.
    foregroundLocationHook_ = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr,
        &TaskbarWatcher::ForegroundLocationProc, processId, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (foregroundLocationHook_ == nullptr) {
        Note(log_, vitalis::LogLevel::Notice, "taskbar watcher: foreground location hook failed");
    }
}

void TaskbarWatcher::OnTrayEvent(DWORD event, HWND hwnd, LONG idObject)
{
    if (!started_ || hwnd == nullptr || hwnd != trayHwnd_) {
        return;
    }
    // A location event of the window itself carries OBJID_WINDOW; the child objects of the taskbar do not move it.
    if (event == EVENT_OBJECT_LOCATIONCHANGE && idObject != OBJID_WINDOW) {
        return;
    }
    RECT rect{};
    if (GetWindowRect(hwnd, &rect) == FALSE) {
        return;
    }
    // The shell also sends location events with the same rectangle (during auto-hide toggles), so only a new rectangle
    // counts for a location event. A reorder always counts.
    const bool moved = EqualRect(&rect, &lastTrayRect_) == FALSE;
    lastTrayRect_ = rect;
    if (event == EVENT_OBJECT_REORDER || moved) {
        // The taskbar moved or changed its z-order, so the cached appbar results are stale until they are read again (T010).
        InvalidateAppBarForMove();
        ScheduleMove();
    }
}

void TaskbarWatcher::ScheduleMove()
{
    // One wake-up per burst: while one is still queued, further events only update the rectangle. No timer is used.
    if (movePending_) {
        return;
    }
    movePending_ = PostMessageW(messageWindow_, appBarCallbackMessage_, kMovedWakeupCode, 0) != FALSE;
}

}  // namespace vitalis::host
