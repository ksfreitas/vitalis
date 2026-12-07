#pragma once
// Direct2D and DirectWrite drawing of the tray context menu (FR-025, adr/0008 amendment of 2026-12-06). The window
// (Vitalis/Host/TrayMenuWindow) and the tests (tests.exe, tray_menu_render_tests.cpp) call the same Draw on an
// ID2D1RenderTarget: a window target while the menu is open, a WIC bitmap target in the tests. The target must be at
// 96 DPI, so one DIP is one pixel and the layout of TrayMenuLayout.h is used as it is. ConfigureTrayMenuTarget sets that
// DPI, and both the window and the tests call it on the target they create.
//
// The text uses the first installed family of the two named in the call (Segoe UI Variable Text, then Segoe UI); the
// glyphs use Segoe Fluent Icons, then Segoe MDL2 Assets. No font file is shipped: both families belong to Windows.
// Text is drawn in grayscale antialiasing, so the renders do not depend on the subpixel setting of the window.

#include "TrayMenuLayout.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace vitalis {

// The first of primary and fallback that the DirectWrite font collection has. A null factory gives the fallback.
std::wstring ChooseTrayMenuFont(IDWriteFactory* dwrite, const wchar_t* primary, const wchar_t* fallback);

// The DPI of every render target of the menu. The layout is in device pixels at the DPI of the window's monitor, so a target
// at this DPI maps one DIP to one pixel, and the drawing code adds no scale of its own.
inline constexpr float kTrayMenuTargetDpi = 96.0f;

// Sets a render target of the menu to kTrayMenuTargetDpi. The window calls it on its HWND target, and the tests on their WIC
// targets, so both draw alike. A target left at its default DPI takes the system DPI (120 at 125% scale) and scales every
// coordinate a second time: the menu then draws 1.25 times too large.
void ConfigureTrayMenuTarget(ID2D1RenderTarget* target);

// The text formats of one menu size. Created when the menu opens and released with it.
class TrayMenuPainter {
public:
    // fontPx and iconPx are the sizes of TrayMenuTextPx and TrayMenuIconPx at the menu's DPI.
    TrayMenuPainter(IDWriteFactory* dwrite, int fontPx, int iconPx, const std::wstring& textFamily, const std::wstring& iconFamily);

    // False when DirectWrite refused a text format; Draw and MeasureLabels then do nothing.
    bool IsReady() const;

    // The width in pixels of each label, rounded up, with the text format of the menu.
    std::vector<int> MeasureLabels(const std::vector<TrayMenuEntry>& entries) const;

    // Draws the card (its fill and its 1 px border), then each row: the pill when the row is highlighted, the 2 px focus ring
    // when focusRing is set on the highlighted row, the glyph and the label. highlighted is the focused item, if any.
    // Call between BeginDraw and EndDraw of target. A failed brush skips that part and keeps the rest.
    void Draw(ID2D1RenderTarget* target, const TrayMenuLayout& layout, const TrayMenuPalette& palette,
              std::optional<std::size_t> highlighted, bool focusRing) const;

private:
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> label_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> glyph_;
};

}  // namespace vitalis
