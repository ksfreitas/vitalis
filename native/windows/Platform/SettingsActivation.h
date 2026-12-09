#pragma once
// Brings the running settings window to the front when a second start asks for it (T015, FR-025). The window calls are
// behind IWindowOps, so the tests substitute a fake and never touch a window. This header has no Windows dependency.

namespace vitalis {

// The window operations of a second start. Production wraps the HWND in VitalisSettings/main.cpp; tests use a fake.
struct IWindowOps {
    virtual ~IWindowOps() = default;

    virtual bool IsMinimized() const = 0;
    virtual void Restore() = 0;
    // SetForegroundWindow: true when Windows granted the foreground.
    virtual bool SetForeground() = 0;
    // ForceForeground (ForegroundWindow.h): the fallback for a refused SetForeground.
    virtual bool ForceForeground() = 0;
};

// Restores a minimized window, then brings it to the foreground: SetForeground first, ForceForeground when that is
// refused. Returns whether the window got the foreground.
bool ActivateSettingsWindow(IWindowOps& ops);

}  // namespace vitalis
