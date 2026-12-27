#pragma once
// The resident application object of Vitalis.exe (T080). It runs the startup sequence, owns the core,
// the message window, the tray host and the power events, turns each tick into a frame, and reacts to
// the shell and the session. It is the delegate of both MessageWindow and TrayHost.
// Hooks for later phases are marked "W3:" (panels, tray events) and "W4:" (settings window).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "CoreBridge.h"
#include "MessageWindow.h"
#include "PowerEvents.h"
#include "TaskbarHost.h"
#include "TrayHost.h"
#include "../Panels/PanelWindow.h"
#include "Platform/AppPaths.h"
#include "Platform/EfficiencyController.h"
#include "Platform/Log.h"
#include "Platform/PanelController.h"
#include "Platform/SettingsLauncher.h"
#include "Platform/Win32Efficiency.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace vitalis::host {

// The command line of the process, parsed in Main.cpp.
struct AppOptions {
    // --background: accepted for the start-at-login entry. The process has no main window, so it changes nothing.
    bool background = false;
    // --exit-after <seconds>: diagnostic for automated runs. WM_QUIT is posted once that many seconds have
    // passed. A one-shot timer of its own counts the time, so the exit happens also while the clock is paused.
    std::optional<std::uint32_t> exitAfterSeconds;
    // --debug-open-panel <module>: diagnostic. Opens the panel of that module at start, anchored to the first
    // tray icon, and keeps it open until --exit-after (or quit). Used to check the panel window on a machine.
    std::optional<std::string> debugOpenPanel;
    // --debug-open-menu: diagnostic. Opens the tray context menu at start, above the primary taskbar, until it closes.
    bool debugOpenMenu = false;
};

// Exit codes of the process.
inline constexpr int kExitOk = 0;
inline constexpr int kExitFailed = 1;         // window, message loop or other startup failure
inline constexpr int kExitStartupFailed = 2;  // data folder or core could not start (no tray, no message boxes)

class App final : public IMessageWindowDelegate,
                  public ITrayHostDelegate,
                  public IPanelWindowDelegate,
                  public ITaskbarHostDelegate {
public:
    App(AppPaths paths, AppOptions options);
    ~App();

    App(const App&) = delete;
    App& operator=(const App&) = delete;

    // Startup, message loop and shutdown. Returns the process exit code.
    int Run();

    // IMessageWindowDelegate
    void OnTrayCallback(WPARAM wParam, LPARAM lParam) override;
    void OnTick() override;
    void OnExitTimer() override;
    std::optional<LRESULT> OnPowerOrSession(UINT message, WPARAM wParam, LPARAM lParam) override;
    void OnDpiChanged(UINT dpi, const RECT& suggested) override;
    void OnThemeChanged() override;
    void OnLocaleChanged() override;
    void OnDisplayChanged() override;
    void OnTaskbarCreated() override;
    void OnSettingsChanged() override;
    void OnCapabilitiesChanged() override;
    void OnOpenSettings(WPARAM pageIndex) override;
    void OnQuitRequested() override;
    void OnAppBarCallback(WPARAM wParam, LPARAM lParam) override;
    void OnTaskbarProbe() override;
    void OnDwmColorizationChanged() override;

    // ITrayHostDelegate
    void OnPopupOpen(std::optional<std::uint16_t> slot, const RECT& rect, POINT point) override;
    void OnPopupClose(POINT point) override;
    void OnSelect(std::uint16_t slot, const RECT& rect, POINT point) override;
    void OnSettingsMenu(vitalis::ipc::SettingsPage page) override;
    void OnQuitMenu() override;

    // IPanelWindowDelegate
    void OnPanelDeactivated() override;
    void OnPanelEscape() override;
    void OnPanelFirstPaint() override;
    void OnPanelInteraction() override;
    void OnPanelFocusDenied(bool fallbackGranted) override;
    void OnPanelFadeFinished(bool opening, std::int64_t elapsedMs, int steps) override;
    std::optional<HistoryResult> OnPanelQueryHistory(const std::string& seriesCsv, std::uint32_t rangeS, std::uint32_t bars) override;

    // ITaskbarHostDelegate
    void OnWidgetSelect(std::uint16_t slot, const RECT& rectScreenPx) override;
    void OnWidgetContextMenu(POINT screenPoint) override;
    void OnWidgetApplicationIconWanted(bool wanted) override;
    void OnWidgetFullscreenChanged(bool hidden) override;

private:
    // Creates the core, the window, the tray and the timer. Returns kExitOk or the exit code of the failure.
    int Start();
    void Shutdown();
    // Writes start_at_login to the Run value, only when it differs from the stored value. With the elevated mode task
    // (ADR 0010) the Run value stays absent instead.
    void ApplyStartAtLogin(bool wanted, bool elevatedTaskInstalled);
    // Pauses (session lock, display off, suspend) or resumes the clock and the core's activity. The change names
    // the event and its raw value, which the log line reports.
    void SetPaused(const ActivityChange& change);
    // Restarts the tick timer at the pace of the open panel (TickPaceMs). A paused clock stays paused.
    void ApplyTickPace();
    void ShowFirstRunHint();
    void RedrawIcons();
    // Applies the display mode (taskbar widget, T025): creates or releases the taskbar host and switches the tray between
    // its indicator icons and the application icon. Runs at start and when the setting changes; no restart is needed.
    void ApplyDisplayMode(DisplayMode mode);
    // Releases the taskbar widget, when there is one, and shows the indicator icons again. The stored display_mode
    // is not changed.
    void ShowIndicatorIcons();

    // Panel (W3, T089). The controller decides; these carry out its commands on the window and the core.
    void ApplyPanelCommands(const std::vector<vitalis::PanelCommand>& commands, const RECT& anchor);
    // Creates the panel for module: the core gets the module first, then the window is created, filled and faded in
    // (ADR 0023). A window that is still fading out is destroyed first. False when the window could not be created.
    bool OpenPanel(const std::string& module, const RECT& anchor);
    // Shows another module in the open panel and re-anchors it to the icon of the new indicator. The window turns
    // invisible, takes the new content and place, and fades in.
    void SwitchPanel(const std::string& module, const RECT& anchor);
    // Closes the panel: the core's panel and the efficiency state are cleared at once. With animate the window fades out and
    // destroys itself later (ADR 0023); otherwise it is destroyed now. Safe inside the panel's own procedure.
    void ClosePanel(bool animate = false);
    // Deletes a panel object whose window is gone. Called outside the panel's window procedure.
    void ReleaseDestroyedPanel();
    // Fetches vt_panel_details and gives it to the open panel window (each core tick while open).
    void RefreshPanel();
    // Asks the core for the history of the open panel when it is due, and hands the result to the panel.
    void RefreshHistory();
    // The module code of a layout slot, or nullopt when the layout has no such slot.
    std::optional<std::string> ModuleForSlot(std::uint16_t slot);
    // Diagnostic (--debug-open-panel): opens the panel anchored to the first tray icon.
    void OpenDebugPanel(const std::string& module);
    // Starts VitalisSettings.exe on a page (T106). A failed start is logged only; no balloon is shown.
    void LaunchSettings(vitalis::ipc::SettingsPage page);

    AppPaths paths_;
    AppOptions options_;
    Log log_;
    Win32Efficiency efficiency_;
    EfficiencyController controller_;
    // The settings process is started through the launcher. The route (ADR 0010, D3) is chosen by the elevation of this
    // process: an elevated resident starts the settings with the token of the shell. The launchers are declared in the
    // order they are used in the constructor.
    CreateProcessLauncher processLauncher_;
    ShellTokenProcessLauncher shellTokenLauncher_;
    RouteByElevationLauncher routeLauncher_;
    SettingsLauncher settingsLauncher_;
    // Finds, closes and ends the settings process when the tray menu Quit runs (OnQuitMenu).
    Win32SettingsProcessControl settingsProcessControl_;
    LANGID language_ = 0;
    std::optional<CoreBridge> core_;
    // Declared in the order of teardown: the tray and the power events go before the window they use.
    std::optional<MessageWindow> window_;
    std::optional<PowerEvents> power_;
    std::optional<TrayHost> tray_;
    // The taskbar widget, present only in taskbar mode. Declared after the tray, so it is destroyed before it.
    std::optional<TaskbarHost> taskbar_;
    // The panel: lifecycle state, the window while it exists, and the module it shows. Declared after the
    // tray, so they are destroyed before it. The window object is released on a later tick (ReleaseDestroyedPanel).
    PanelController panelController_;
    std::unique_ptr<PanelWindow> panelWindow_;
    std::string panelModule_;
    bool panelOpen_ = false;
    std::int64_t openStartTicks_ = 0;  // performance counter at the open request, for the open latency log
    UINT intervalMs_ = 1000;
    bool paused_ = false;
    bool crispIcon_ = false;  // the "crisp icon" setting, applied to the tray (TrayHost::SetCrispIcon)
    DisplayMode displayMode_ = DisplayMode::Tray;  // the display mode last applied (ApplyDisplayMode)
    // The widget side last read from the settings (taskbar_position), given to the taskbar host (SetPosition).
    vitalis::WidgetSide taskbarPosition_ = vitalis::WidgetSide::Right;
    // The widget is hidden for full screen, so the per-indicator tray icons are shown. Runtime only: the stored
    // display_mode is not changed.
    bool fullscreenTray_ = false;
    // The last value of OnWidgetApplicationIconWanted, for the tray mode of the widget (TrayModeInTaskbarMode).
    bool widgetIconWanted_ = false;
    bool tickRefused_ = false;
    bool exitAtStart_ = false;  // Start decided that this background start exits (ADR 0010, PlanStart)
    // The elevated mode task, read once at Start; a settings change applies start at login with it (OnSettingsChanged).
    bool taskInstalled_ = false;
    // The elevation of this process, read once at Start. An elevated process lets the taskbar appbar message through UIPI
    // when the taskbar host is created (ApplyDisplayMode), and tells the Network panel whether its process list is possible
    // (SetProcessListPossible).
    bool processElevated_ = false;
};

}  // namespace vitalis::host
