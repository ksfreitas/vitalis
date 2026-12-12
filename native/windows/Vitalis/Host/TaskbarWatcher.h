#pragma once
// Taskbar events of the taskbar widget (architecture Decision 5). The watcher registers a callback-only appbar (ABM_NEW,
// never ABM_SETPOS or ABM_QUERYPOS, so no work area is reserved) and installs out-of-context WinEvent hooks: location and
// reorder of the taskbar window (Shell_TrayWnd) of the Explorer process, and the foreground window. A third hook, the
// location of the foreground window, is scoped to the process of the foreground window and moved on every foreground change
// (architecture Decision 10). The location, reorder and foreground-location hooks are scoped to one process each; that is an
// accepted trade-off (ADR 0019). Hook callbacks run on the thread that called Start, which is the UI thread. Nothing polls
// and no thread is started.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "Platform/FullscreenRule.h"
#include "Platform/TaskbarGeometry.h"

namespace vitalis {

class Log;

}  // namespace vitalis

namespace vitalis::host {

// Receives the taskbar events on the UI thread. Methods must not block and must not destroy the watcher.
class ITaskbarWatcherDelegate {
public:
    virtual ~ITaskbarWatcherDelegate() = default;

    // The location or the z-order of Shell_TrayWnd changed. Bursts are coalesced into one call per message-loop turn. A
    // location event with an unchanged rectangle is not reported.
    virtual void OnTaskbarMoved() = 0;
    // The foreground window changed. foreground is the new foreground window of any process.
    virtual void OnForegroundChanged(HWND foreground) = 0;
    // The rectangle or the monitor of the foreground window changed since the last evaluation. Only the foreground window is
    // reported, and only while its hook is installed (it is moved on every foreground change). Bursts are coalesced into one
    // call per message-loop turn, and a location event that leaves both unchanged is not reported (T034).
    virtual void OnForegroundMoved(HWND foreground) = 0;
    // An appbar notification: notifyCode is an ABN_* value (ABN_STATECHANGE, ABN_POSCHANGED, ABN_FULLSCREENAPP,
    // ABN_WINDOWARRANGE), and lParam is the value the shell sent with it (TRUE or FALSE for ABN_FULLSCREENAPP).
    virtual void OnAppBarNotify(UINT notifyCode, LPARAM lParam) = 0;
};

// The taskbar as the appbar API reports it. edge, rect, autoHide and hidden are meaningful only when valid is true. valid is
// false while the watcher is stopped, when the taskbar cannot be read and when its rectangle is empty. hidden is true when
// auto-hide is on and any part of the taskbar is off its monitor (IsTaskbarHidden of TaskbarRules.h; architecture Decision 6).
struct AppBarInfo {
    vitalis::TaskbarEdge edge = vitalis::TaskbarEdge::Bottom;
    RECT rect{};
    bool autoHide = false;
    bool valid = false;
    bool hidden = false;
};

// Only one watcher may be started at a time: the static hook procedures find it through a static pointer.
class TaskbarWatcher {
public:
    // messageWindow receives the appbar callbacks (appBarCallbackMessage), which the host must pass to OnAppBarMessage.
    // log may be null.
    TaskbarWatcher(HWND messageWindow, UINT appBarCallbackMessage, ITaskbarWatcherDelegate& delegate, vitalis::Log* log);
    // Calls Stop.
    ~TaskbarWatcher();

    TaskbarWatcher(const TaskbarWatcher&) = delete;
    TaskbarWatcher& operator=(const TaskbarWatcher&) = delete;

    // Finds Shell_TrayWnd, registers the appbar and installs the hooks. Returns false when Explorer is not running or a
    // registration or hook fails, and logs the reason; the watcher then stays stopped. Returns true, and changes nothing,
    // when it is already started.
    bool Start();
    // Removes the appbar registration and removes every hook. Safe to call when stopped.
    void Stop();
    // Reads the taskbar: its rectangle and edge (ABM_GETTASKBARPOS) and its auto-hide state (ABM_GETSTATE). The two appbar
    // results are kept until InvalidateAppBar, a taskbar move, an appbar notification or Stop, so a read costs no shell
    // round trip. The window rectangle is read on every call, so the hidden state follows a move (T010).
    AppBarInfo ReadAppBar() const;
    // The window rectangle of the taskbar right now (GetWindowRect of Shell_TrayWnd). It needs no call into Explorer, so it is
    // cheap and never waits on the shell. False when there is no taskbar window or the read fails.
    bool ReadTaskbarWindowRect(RECT& rect) const;
    // Drops the cached appbar results; the next ReadAppBar asks the shell again. The host calls it on a display or DPI
    // change.
    void InvalidateAppBar();
    // The notification state of the user (SHQueryUserNotificationState). A failed query reads as AcceptsNotifications, which
    // hides nothing in the fullscreen rule.
    vitalis::NotificationState ReadNotificationState() const;
    // Reinstalls everything after an Explorer restart: the host calls it on the TaskbarCreated message. Same as Stop, then Start.
    // A failed Start is logged and sets NeedsRestart().
    void OnTaskbarCreated();
    // True after a failed re-arm in OnTaskbarCreated. The host can retry Start from a later event (tick or TaskbarCreated);
    // a successful Start clears it. Stop does not clear it. No timer or thread is used for the retry.
    bool NeedsRestart() const;
    // Handles one message of the appbar callback. wParam is an ABN_* value and lParam its value. The watcher also posts
    // wake-ups of this same message to its window for a coalesced OnTaskbarMoved and a coalesced OnForegroundMoved; those
    // wake-ups are handled here and never reach OnAppBarNotify. Returns false when the watcher is stopped, and true
    // otherwise.
    bool OnAppBarMessage(WPARAM wParam, LPARAM lParam);

private:
    // Hook procedures (WINEVENTPROC). They run on the UI thread and never throw.
    static void CALLBACK TrayEventProc(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG idObject, LONG idChild,
                                       DWORD thread, DWORD time);
    static void CALLBACK ForegroundEventProc(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG idObject, LONG idChild,
                                             DWORD thread, DWORD time);
    static void CALLBACK ForegroundLocationProc(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG idObject, LONG idChild,
                                                DWORD thread, DWORD time);

    // Filters one event of Shell_TrayWnd and schedules OnTaskbarMoved when it counts.
    void OnTrayEvent(DWORD event, HWND hwnd, LONG idObject);
    // Moves the location hook to the process of the new foreground window, then reports the change to the delegate.
    void OnForegroundEvent(HWND foreground);
    // Reports a location event of the foreground window when its rectangle or monitor differs from the last evaluation, and
    // posts the coalescing wake-up for it (other windows of its process are not reported).
    void OnForegroundLocation(HWND window);
    // Reports the foreground window to the delegate once per wake-up, when its rectangle or monitor changed (T034).
    void EvaluateForegroundMove();
    // True when window, with the given rectangle and monitor, is the window and placement last evaluated.
    bool SameAsEvaluated(HWND window, const RECT& rect, HMONITOR monitor) const;
    // Removes the location hook of the previous foreground process and installs one for foreground (null installs none).
    // Also makes the placement of foreground the evaluated one.
    void ReinstallForegroundHook(HWND foreground);
    // Posts the coalescing wake-up unless one is already queued.
    void ScheduleMove();
    // Drops the cached appbar results after a move of the taskbar, except while auto-hide is on: its slide moves the taskbar
    // many times, and each shell read would wait on Explorer's animation. See the definition.
    void InvalidateAppBarForMove();

    // The two appbar results of ReadAppBar (ABM_GETTASKBARPOS and ABM_GETSTATE), kept until an invalidation (T010). Only a
    // successful ABM_GETTASKBARPOS fills them, so a failed read is asked again on the next call.
    struct AppBarCache {
        bool filled = false;
        vitalis::TaskbarEdge edge = vitalis::TaskbarEdge::Bottom;
        RECT rect{};
        bool autoHide = false;
    };

    static TaskbarWatcher* active_;

    HWND messageWindow_;
    UINT appBarCallbackMessage_;
    ITaskbarWatcherDelegate& delegate_;
    vitalis::Log* log_;
    bool started_ = false;
    bool appBarRegistered_ = false;
    // True after a failed re-arm in OnTaskbarCreated, until a Start succeeds.
    bool needsRestart_ = false;
    // True from the post of the wake-up until OnAppBarMessage handles it.
    bool movePending_ = false;
    // True from the post of the foreground wake-up until OnAppBarMessage handles it.
    bool foregroundMovePending_ = false;
    HWND trayHwnd_ = nullptr;
    // The rectangle of Shell_TrayWnd at the last event, so an unchanged location is not reported.
    RECT lastTrayRect_{};
    // The cached appbar results; mutable because ReadAppBar is const.
    mutable AppBarCache appBarCache_;
    HWINEVENTHOOK locationHook_ = nullptr;
    HWINEVENTHOOK reorderHook_ = nullptr;
    HWINEVENTHOOK foregroundHook_ = nullptr;
    // The location hook of the foreground window's process (T076), and that window, whose location events it reports.
    HWINEVENTHOOK foregroundLocationHook_ = nullptr;
    HWND foregroundWindow_ = nullptr;
    // The window, rectangle and monitor of the foreground window at its last evaluation (T034). A location event that leaves
    // them unchanged is not reported.
    HWND evaluatedWindow_ = nullptr;
    RECT evaluatedRect_{};
    HMONITOR evaluatedMonitor_ = nullptr;
};

}  // namespace vitalis::host
