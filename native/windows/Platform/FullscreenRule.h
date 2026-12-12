#pragma once
// Fullscreen rule of the taskbar widget (architecture Decision 10; ADR 0021 item 7; FR-012, D-007). Pure: no OS call
// and no windows.h. The shell reads the inputs (GetForegroundWindow and its monitor, SHQueryUserNotificationState,
// ABN_FULLSCREENAPP) and passes them here; this class decides whether the widget is hidden.
//
// Not verified on hardware. The spike ran no fullscreen case (validation/spike-record.md, fullscreen sources), so none
// of the three sources below is confirmed for a real game, borderless window, browser or presentation. T077 confirms
// them. If a case fails, adjust this rule and nothing else.
//
// The rule. The widget is hidden while any of these sources holds; each one is kept apart in the class:
//   1. Window rule. The foreground window is on the widget's monitor (its monitor rectangle equals the widget's
//      monitor rectangle), its rectangle contains the whole widget monitor rectangle (left and top at or above it,
//      right and bottom at or below it, so a window one pixel short is not full screen), its class name is not
//      Progman, WorkerW, Shell_TrayWnd or Shell_SecondaryTrayWnd (compared exactly), and it has no caption
//      (WS_CAPTION). A window with a caption never counts for source 1: a maximized window keeps its caption and,
//      with the taskbar on auto-hide, extends past the monitor, but Windows does not count it as full screen.
//   2. Notification rule. The foreground window is on the widget's monitor and the notification state is Busy,
//      RunningD3DFullScreen or PresentationMode. This rule does not look at the class name (ADR 0021 item 7).
//   3. App bar rule. The last OnAppBarFullscreen call said open. The flag is taken as applying to the widget's monitor:
//      the caller passes only the ABN_FULLSCREENAPP notifications of the taskbar it registered.
// A full-screen app on another monitor hides nothing (D-007). Version 1 has no exception list.
//
// Sources 1 and 2 are the result of the last OnForeground call, so they clear at the first call whose inputs do not
// hold. Source 3 is the last OnAppBarFullscreen flag. Hidden() is true while any source holds. While hidden the
// caller draws nothing and keeps the sample buffers current.

#include <string>

namespace vitalis {

// A rectangle in screen pixels, as RECT: left and top inclusive, right and bottom exclusive. Not defined elsewhere
// in native/windows yet, so it lives here until a shared geometry header takes it.
struct RectPx {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

// The states of SHQueryUserNotificationState. The values are the QUNS_* constants of shellapi.h (QUNS_NOT_PRESENT = 1
// to QUNS_APP = 7), so the shell may cast the returned value. Any other value hides nothing.
enum class NotificationState {
    NotPresent = 1,
    Busy = 2,
    RunningD3DFullScreen = 3,
    PresentationMode = 4,
    AcceptsNotifications = 5,
    QuietTime = 6,
    App = 7,
};

// The foreground window at one moment.
struct ForegroundInfo {
    std::wstring className;  // the class name of the window (GetClassName)
    RectPx rect;             // the window rectangle (GetWindowRect)
    RectPx monitor;          // the monitor rectangle of the monitor the window is on (rcMonitor)
    // True when the window has the WS_CAPTION style. A maximized window keeps its caption and, with the taskbar on
    // auto-hide, covers the whole monitor, but Windows does not count it as full screen; real full-screen windows
    // (games, F11 browsers, slideshows) have no caption.
    bool hasCaption = false;
};

class FullscreenRule {
public:
    // Takes the foreground window and the notification state and re-evaluates sources 1 and 2 against widgetMonitor
    // (the rcMonitor of the widget's monitor). Returns Hidden() after the update. When the foreground rectangle, the
    // foreground monitor or the widget monitor has no area, sources 1 and 2 are cleared and nothing is hidden by them.
    bool OnForeground(const ForegroundInfo& foreground, const RectPx& widgetMonitor, NotificationState state);

    // Source 3, ABN_FULLSCREENAPP: open is true when a full-screen app opened and false when it closed.
    void OnAppBarFullscreen(bool open);

    // True while the widget must be hidden: any of the three sources holds. Starts false.
    bool Hidden() const;

private:
    bool foregroundHides_ = false;  // sources 1 and 2, from the last OnForeground call
    bool appBarOpen_ = false;       // source 3, from the last OnAppBarFullscreen call
};

}  // namespace vitalis
