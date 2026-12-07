#pragma once
// Notification-area host of the resident process (T075). It owns the TrayModel with its shell
// calls and rendering seams, turns the tray callbacks into ITrayHostDelegate calls for the panels,
// and shows the context menu. The UI-free model lives in Platform/TrayModel.
// Adapted from telaviva-oled's TrayHost: many icons instead of one, the GUID table of TrayModel,
// no NIF_SHOWTIP (so the shell sends NIN_POPUPOPEN and NIN_POPUPCLOSE), rendered HICONs.

#include "CoreBridge.h"
#include "Platform/CoreJson.h"
#include "Platform/SettingsIpc.h"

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

    // The pointer entered an indicator (NIN_POPUPOPEN): open its panel, anchored to the icon. point is the anchor from
    // wParam, kept for the diagnostics.
    virtual void OnPopupOpen(std::uint16_t slot, const RECT& rect, POINT point) = 0;
    // The pointer entered a point that FindSlot could not match to an indicator. The panel layer treats it as a leave.
    virtual void OnPopupOpenUnmatched(POINT point) = 0;
    // The pointer left an indicator (NIN_POPUPCLOSE). The close has no icon identity: pointerOnIndicator tells whether the
    // pointer is on an indicator now. Closing waits for the 200 ms rule of the panel layer.
    virtual void OnPopupClose(bool pointerOnIndicator, POINT point) = 0;
    // Keyboard focus on an indicator (NIN_KEYSELECT).
    virtual void OnKeySelect(std::uint16_t slot, const RECT& anchor) = 0;
    // A click on an indicator (NIN_SELECT). Touch has no hover, so the panel layer may open the panel here.
    virtual void OnSelect(std::uint16_t slot, const RECT& anchor) = 0;
    // The Settings or About item of the context menu (T106): the settings process opens on that page.
    virtual void OnSettingsMenu(vitalis::ipc::SettingsPage page) = 0;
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

    // Diagnostic (--debug-open-menu): opens the context menu above the primary taskbar, at the centre of its work area.
    // The menu runs its own modal loop, so the call returns when the menu closes.
    void ShowDebugMenu();

    // WM_SETTINGCHANGE "ImmersiveColorSet" or WM_DPICHANGED: clears the icon cache, redraws every icon and
    // refreshes the menu theme.
    void OnThemeOrDpiChanged();

    // The "crisp icon" setting (SettingsSummary::crispIcon). A change redraws every icon that has a reading.
    void SetCrispIcon(bool crisp);

    // The layout revision applied, or nullopt before the first layout.
    std::optional<std::uint32_t> LayoutRevision() const;

    // True once the shell accepted at least one icon (NIM_ADD).
    bool HasIcons() const;

    // Shows a balloon on the first icon the shell accepted (NIM_MODIFY with NIF_INFO, no sound). False when no
    // icon was added or the shell refused the call. Title and body are clipped to the shell's field sizes.
    bool ShowBalloon(const std::wstring& title, const std::wstring& body);

private:
    struct Impl;
    void ShowContextMenu(POINT anchor);

    std::unique_ptr<Impl> impl_;
    HWND window_;
    ITrayHostDelegate& delegate_;
};

}  // namespace vitalis::host
