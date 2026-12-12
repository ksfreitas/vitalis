#pragma once
// Hidden window of the resident process. It receives the broadcasts and registered
// messages that the tray, the tick and the power code react to, and it guards the
// process with a named mutex.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <optional>

namespace vitalis::host {

// Callback message of the tray icons (NOTIFYICONDATA uCallbackMessage). The window
// passes wParam and lParam to the delegate unchanged.
inline constexpr UINT kTrayCallbackMessage = WM_APP + 1;

// Receives window events from the window procedure, on the thread that owns the
// window. Methods must not block and must not destroy the window.
class IMessageWindowDelegate {
public:
    virtual ~IMessageWindowDelegate() = default;

    // Shell notification of a tray icon (kTrayCallbackMessage).
    virtual void OnTrayCallback(WPARAM wParam, LPARAM lParam) = 0;
    // Tick timer started by StartTick.
    virtual void OnTick() = 0;
    // One-shot timer started by StartExitTimer (--exit-after). It runs whether or not the clock is paused.
    virtual void OnExitTimer() = 0;
    // WM_POWERBROADCAST and WM_WTSSESSION_CHANGE, for PowerEvents::HandleMessage.
    // Return the value the window procedure should report, or std::nullopt for
    // default processing.
    virtual std::optional<LRESULT> OnPowerOrSession(UINT message, WPARAM wParam, LPARAM lParam) = 0;
    // WM_DPICHANGED; suggested is the rectangle Windows proposes for the window.
    virtual void OnDpiChanged(UINT dpi, const RECT& suggested) = 0;
    // WM_SETTINGCHANGE with "ImmersiveColorSet": the taskbar or app theme changed.
    virtual void OnThemeChanged() = 0;
    // WM_SETTINGCHANGE with "intl": the user's locale or number formats changed.
    virtual void OnLocaleChanged() = 0;
    // WM_DISPLAYCHANGE: the monitor layout or resolution changed.
    virtual void OnDisplayChanged() = 0;
    // "TaskbarCreated": Explorer restarted and the tray icons must be added again.
    virtual void OnTaskbarCreated() = 0;
    // Vitalis.SettingsChanged: settings.json was written and must be reloaded.
    virtual void OnSettingsChanged() = 0;
    // Vitalis.CapabilitiesChanged: capabilities.json was rewritten.
    virtual void OnCapabilitiesChanged() = 0;
    // Vitalis.OpenSettings: a second start asks for Settings to open or focus. pageIndex is the wParam of the
    // message, the SettingsPage index; a second start sends 0 (general).
    virtual void OnOpenSettings(WPARAM pageIndex) = 0;
    // Vitalis.Quit: the elevated mode helper asks the running resident to quit (ADR 0010). The resident leaves its
    // message loop through the normal shutdown path.
    virtual void OnQuitRequested() = 0;
    // Vitalis.TaskbarAppBar: the appbar callback of the taskbar widget (ABN_* notifications from explorer.exe). wParam and
    // lParam are passed on unchanged (TaskbarWatcher::OnAppBarMessage).
    virtual void OnAppBarCallback(WPARAM wParam, LPARAM lParam) = 0;
    // Vitalis.TaskbarProbe: a wake-up of the probe thread saying that a new UI Automation snapshot is ready. It carries no
    // data (wParam and lParam are 0); the receiver takes the snapshot from the probe itself.
    virtual void OnTaskbarProbe() = 0;
    // WM_DWMCOLORIZATIONCOLORCHANGED: the accent color changed.
    virtual void OnDwmColorizationChanged() = 0;
};

// Hidden top-level window of the resident process. It is not HWND_MESSAGE: message-only
// windows do not receive broadcasts such as WM_DISPLAYCHANGE, WM_SETTINGCHANGE or
// "TaskbarCreated".
class MessageWindow {
public:
    // Throws std::runtime_error when the window class or the window cannot be created.
    explicit MessageWindow(IMessageWindowDelegate& delegate);
    ~MessageWindow();

    MessageWindow(const MessageWindow&) = delete;
    MessageWindow& operator=(const MessageWindow&) = delete;

    HWND Hwnd() const { return hwnd_; }

    // Starts the tick timer, or restarts it at a new interval (Decision 4). The
    // timer is coalescable with a tolerance of 10% of the interval, at most 250 ms.
    // Returns false when the timer cannot be set.
    bool StartTick(UINT intervalMs);
    void StopTick();

    // Arms a one-shot timer that calls OnExitTimer after delayMs and then releases itself. It is independent of the
    // tick timer, so a paused clock does not delay it. Returns false when the timer cannot be set.
    bool StartExitTimer(UINT delayMs);
    void StopExitTimer();

    // Lets a message from a lower integrity level (the non-elevated settings process, a second start) reach this window
    // when the resident runs elevated (UIPI, ADR 0010). Returns false when the filter could not be set.
    bool AllowFromLowerIntegrity(UINT message);

private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT Dispatch(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

    IMessageWindowDelegate& delegate_;
    HWND hwnd_ = nullptr;
};

// One resident process per session, guarded by the named mutex Local\Vitalis.Resident. The mutex lets the same user's
// non-elevated processes see it (a denied open means another instance runs; ADR 0010).
class SingleInstance {
public:
    SingleInstance();
    ~SingleInstance();

    SingleInstance(const SingleInstance&) = delete;
    SingleInstance& operator=(const SingleInstance&) = delete;

    bool IsFirst() const { return first_; }

    // Called by a second start before it exits: posts Vitalis.OpenSettings to the
    // running resident window, found by its class name. Does nothing when none is found.
    static void NotifyFirstInstance();

private:
    HANDLE mutex_ = nullptr;
    bool first_ = false;
};

// Registered window messages, looked up once with RegisterWindowMessageW.
UINT SettingsChangedMessage();      // Vitalis.SettingsChanged
UINT CapabilitiesChangedMessage();  // Vitalis.CapabilitiesChanged
UINT OpenSettingsMessage();         // Vitalis.OpenSettings
UINT TaskbarCreatedMessage();       // TaskbarCreated
UINT TaskbarAppBarMessage();        // Vitalis.TaskbarAppBar: the appbar callback of the taskbar widget
UINT TaskbarProbeMessage();         // Vitalis.TaskbarProbe: a pure wake-up, posted by the probe thread (no data)
// Vitalis.Quit is registered in Platform/ElevatedMode.h (elevated::ResidentQuitMessage).

}  // namespace vitalis::host
