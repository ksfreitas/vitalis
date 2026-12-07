#pragma once
// Notification-area host of the resident process (T075). It owns the TrayModel with its shell
// calls and rendering seams, turns the tray callbacks into ITrayHostDelegate calls for the panels,
// and shows the context menu. The UI-free model lives in Platform/TrayModel.
// Adapted from telaviva-oled's TrayHost: many icons instead of one, the GUID table of TrayModel,
// no NIF_SHOWTIP (so the shell sends NIN_POPUPOPEN and NIN_POPUPCLOSE), rendered HICONs.

#include "CoreBridge.h"
#include "Platform/CoreJson.h"

#include <windows.h>

#include <cstdint>
#include <memory>
#include <optional>

namespace vitalis::host {

// Indicator events for the panels (W3). Callbacks run on the UI thread, from OnTrayCallback, and must not block.
// The slot is the LayoutSlot.slot of the indicator; the rectangle is its icon in screen pixels.
class ITrayHostDelegate {
public:
    virtual ~ITrayHostDelegate() = default;

    // The pointer entered an indicator (NIN_POPUPOPEN): open its panel, anchored to the icon.
    virtual void OnPopupOpen(std::uint16_t slot, const RECT& anchor) = 0;
    // The pointer left the indicators (NIN_POPUPCLOSE). Closing waits for the 200 ms rule of the panel layer.
    virtual void OnPopupClose() = 0;
    // Keyboard focus on an indicator (NIN_KEYSELECT).
    virtual void OnKeySelect(std::uint16_t slot, const RECT& anchor) = 0;
    // A click on an indicator (NIN_SELECT). Touch has no hover, so the panel layer may open the panel here.
    virtual void OnSelect(std::uint16_t slot, const RECT& anchor) = 0;
};

class TrayHost {
public:
    // window receives the tray callbacks and anchors the context menu. Icons appear with ApplyLayout.
    TrayHost(HWND window, ITrayHostDelegate& delegate);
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

    // WM_SETTINGCHANGE "ImmersiveColorSet" or WM_DPICHANGED: clears the icon cache and redraws every icon.
    void OnThemeOrDpiChanged();

    // The layout revision applied, or nullopt before the first layout.
    std::optional<std::uint32_t> LayoutRevision() const;

private:
    struct Impl;
    void ShowContextMenu(POINT anchor);

    std::unique_ptr<Impl> impl_;
    HWND window_;
    ITrayHostDelegate& delegate_;
};

}  // namespace vitalis::host
