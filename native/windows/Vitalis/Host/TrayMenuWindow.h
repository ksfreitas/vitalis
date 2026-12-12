#pragma once
// The tray context menu window (FR-025, adr/0008 amendment of 2026-12-06). It copies the look of telaviva-oled's
// TrayMenuWindow: a card with DWM round corners and a 1 px border, rows of 36 DIP with a glyph and a label, and the hovered or
// focused row drawn as a pill with 8 DIP corners. It sits above the taskbar, at the tray anchor.
//
// The menu is a topmost WS_POPUP tool window. It is created when the user opens it and destroyed when it closes, so no
// window, timer or Direct2D object stays after that. Run shows it and runs a modal message loop until it closes, as
// TrackPopupMenu did; the caller gets the command of the chosen item and runs it after the menu has gone.
//
// It closes on Escape, on a click outside (the mouse is captured while it is open), when another window takes activation
// (once the menu has been active), or after a command. Keyboard and UI Automation use the model of TrayMenuLayout.h.
//
// Lifetime: the Direct2D and DirectWrite objects are released when the window closes. The window procedure never deletes
// the object; the caller owns it on its stack.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "Platform/TrayMenuLayout.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace vitalis {

class TrayMenuAccessibility;
class TrayMenuPainter;
struct TrayMenuA11yRequest;

class TrayMenuWindow {
public:
    // entries: the items in display order. rootName: the accessible name of the menu (the product name). anchor: the tray
    // anchor in screen pixels, the cursor of the tray callback. owner: the window that owns the menu window, or null. The
    // taskbar window is given so the menu is drawn above the Start menu and the widget, which are in a higher z-order band
    // than a window without an owner.
    TrayMenuWindow(std::vector<TrayMenuEntry> entries, std::wstring rootName, POINT anchor, HWND owner = nullptr);
    // Destroys the window if it is still open.
    ~TrayMenuWindow();

    TrayMenuWindow(const TrayMenuWindow&) = delete;
    TrayMenuWindow& operator=(const TrayMenuWindow&) = delete;

    // Shows the menu and runs its messages until it closes. Returns the command of the item the user chose, or 0 when the
    // menu was dismissed or could not be shown. A quit message that arrives meanwhile is posted again for the caller.
    UINT Run();

private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT Dispatch(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

    // Registers the window class on first use, measures the menu, places it and creates the hidden window.
    bool Create();
    // Shows the window, takes the foreground (with the ForceForeground fallback) and captures the mouse.
    void Show();
    // The window's render target, created when it is missing. False when Direct2D refuses.
    bool EnsureTarget();
    void ReleaseDeviceResources();
    void Paint();
    // The colors of the menu: the apps theme tokens, or the system colors in high contrast.
    TrayMenuPalette Palette() const;
    // True when the point, in client pixels, is inside the card.
    bool Inside(int x, int y) const;
    // Carries out a model outcome: redraws, announces a focus change, or closes the menu.
    void ApplyOutcome(const TrayMenuOutcome& outcome);
    // Raises the focus change of the item for UI Automation when the focus moved and a client listens.
    void NotifyFocus();
    // Closes the menu. command is the chosen item, or 0 for a dismissal. The window is destroyed here.
    void Close(UINT command);
    // Serves a request of the UI Automation provider on the window thread, unless the provider has stopped waiting for it (F-F05).
    // The caller (WindowProc) releases the request's message reference afterwards.
    void ServeAccessibility(TrayMenuA11yRequest& request);

    std::vector<TrayMenuEntry> entries_;
    std::wstring rootName_;
    POINT anchor_{};
    HWND owner_ = nullptr;
    bool light_ = true;          // the apps theme (AppsUseLightTheme)
    bool highContrast_ = false;  // SPI_GETHIGHCONTRAST at open
    TrayMenuModel model_;
    TrayMenuLayout layout_;
    Microsoft::WRL::ComPtr<ID2D1Factory> d2d_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> target_;
    std::unique_ptr<TrayMenuPainter> painter_;
    // The UI Automation root of this menu. Created by the first client (WM_GETOBJECT); absent while no client asks.
    std::unique_ptr<TrayMenuAccessibility> a11y_;
    std::optional<std::size_t> raisedFocus_;  // the focus last announced to UI Automation
    HWND hwnd_ = nullptr;
    UINT command_ = 0;
    bool closing_ = false;    // Close has started: the destruction it causes (a deactivation) does not close again
    bool activated_ = false;  // the window has been active, so a later deactivation dismisses the menu
};

}  // namespace vitalis
