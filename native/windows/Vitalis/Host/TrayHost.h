#pragma once
// Notification-area host of the resident process (T075). It owns the TrayModel with its shell
// calls and rendering seams, turns the tray callbacks into ITrayHostDelegate calls for the panels,
// and shows the context menu. The UI-free model lives in Platform/TrayModel.
// Adapted from telaviva-oled's TrayHost: many icons instead of one, the GUID table of TrayModel,
// NIF_SHOWTIP (the system tooltip shows the value on hover), rendered HICONs.

#include "CoreBridge.h"
#include "Platform/CoreJson.h"
#include "Platform/SettingsIpc.h"
#include "Platform/TrayModel.h"

#include <windows.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace vitalis::host {

// Indicator events for the panels (W3). Callbacks run on the UI thread, from OnTrayCallback, and must not block.
// The slot is the LayoutSlot.slot of the indicator; the rectangle is its icon in screen pixels.
class ITrayHostDelegate {
public:
    virtual ~ITrayHostDelegate() = default;

    // The pointer entered an indicator (NIN_POPUPOPEN). Hover opens no panel (owner decision, 2026-12-06): the delegate
    // only logs it. slot is nullopt when no indicator matched the anchor; rect is the icon rectangle (empty then).
    virtual void OnPopupOpen(std::optional<std::uint16_t> slot, const RECT& rect, POINT point) = 0;
    // The pointer left an indicator (NIN_POPUPCLOSE). Logged only.
    virtual void OnPopupClose(POINT point) = 0;
    // A click or tap on an indicator (NIN_SELECT), or Enter or Space on a focused one (NIN_KEYSELECT). slot is the
    // LayoutSlot.slot of the indicator and rect its icon in screen pixels. The panel layer opens or toggles the panel.
    virtual void OnSelect(std::uint16_t slot, const RECT& rect, POINT point) = 0;
    // The Settings or About item of the context menu (T106): the settings process opens on that page.
    virtual void OnSettingsMenu(vitalis::ipc::SettingsPage page) = 0;
    // The Quit item of the context menu was chosen. Called before the message loop ends. This is the one exception to
    // the "must not block" rule above: it may wait up to the grace period of the settings stop (2 s).
    virtual void OnQuitMenu() = 0;
};

class TrayHost {
public:
    // window receives the tray callbacks and anchors the context menu. Icons appear with ApplyLayout.
    // log, when given, receives one Info line per icon add (the shell's result).
    TrayHost(HWND window, ITrayHostDelegate& delegate, Log* log = nullptr);
    // Removes every icon from the notification area.
    ~TrayHost();

    TrayHost(const TrayHost&) = delete;
    TrayHost& operator=(const TrayHost&) = delete;

    // Applies a layout (see TrayModel::ApplyLayout).
    void ApplyLayout(const vitalis::Layout& layout);

    // Applies one tick. The layout is read again from the core first when the frame's layout
    // revision differs from the applied one; a failed read is retried on the next tick.
    void ApplyFrame(CoreBridge& core, const FrameView& frame);

    // The tray callback message (kTrayCallbackMessage). wParam is the anchor point and LOWORD(lParam)
    // the notification event (NOTIFYICON_VERSION_4 layout).
    void OnTrayCallback(WPARAM wParam, LPARAM lParam);

    // "TaskbarCreated": Explorer restarted, so every icon is added again.
    void OnTaskbarCreated();

    // Diagnostic (--debug-open-menu): opens the context menu above the primary taskbar, at the center of its work area.
    // The menu is shown on its own thread, so the call returns at once.
    void ShowDebugMenu();

    // Opens the context menu at a screen point, as a right click does (the taskbar widget's right click). The menu is shown on
    // its own thread, so the call returns at once. A request while the menu is open moves it to the new point.
    void OpenContextMenu(POINT anchor);

    // WM_SETTINGCHANGE "ImmersiveColorSet" or WM_DPICHANGED: clears the icon cache and redraws every icon.
    void OnThemeOrDpiChanged();

    // The "crisp icon" setting (SettingsSummary::crispIcon). A change redraws every icon that has a reading.
    void SetCrispIcon(bool crisp);

    // What the notification area shows (TrayModel::SetMode): Indicators is the tray mode, AppIconOnly shows the single
    // application icon, whose left and right clicks open the context menu, and None shows nothing. Applied at once.
    void SetMode(vitalis::TrayMode mode);

    // The layout revision applied, or nullopt before the first layout.
    std::optional<std::uint32_t> LayoutRevision() const;

    // True once the shell accepted at least one icon (NIM_ADD).
    bool HasIcons() const;

    // Shows a balloon on the first icon the shell accepted (NIM_MODIFY with NIF_INFO, no sound). False when no
    // icon was added or the shell refused the call. Title and body are clipped to the shell's field sizes.
    bool ShowBalloon(const std::wstring& title, const std::wstring& body);

private:
    struct Impl;
    // Shows the context menu. fromKeyboard is true when the request came from the keyboard, so the menu takes focus.
    void ShowContextMenu(POINT anchor, bool fromKeyboard);
    // Runs the command of a chosen item, on the main thread, after the menu has hidden.
    void runMenuCommand(UINT command);

    std::unique_ptr<Impl> impl_;
    HWND window_;
    ITrayHostDelegate& delegate_;
};

}  // namespace vitalis::host
