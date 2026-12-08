#pragma once
// Size and placement of a hover panel window (Vitalis.exe, Panels/PanelWindow) as pure functions. The panel is laid out
// in DIP (1/96 inch) and drawn in the pixels of its monitor's DPI. Nothing here reads a window or a monitor, so tests.exe
// checks the rule without a display. Rectangles are in pixels with right and bottom exclusive, as RECT is.

namespace vitalis {

// Width of every panel in DIP (design HoverDetail: 340).
inline constexpr int kPanelWidthDip = 340;
// Gap between the icon and the panel in DIP (space-2 of the design: 8).
inline constexpr int kPanelGapDip = 8;
// Margin between the panel and the edges of its work area in DIP (design HoverDetail: 8).
inline constexpr int kPanelMarginDip = 8;

struct PanelRect {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

struct PanelSize {
    int width = 0;
    int height = 0;
};

// The side of the monitor that the taskbar sits on: the side where the work area is shorter than the monitor.
enum class PanelEdge { Bottom, Top, Left, Right };

// A DIP length in pixels at dpi, rounded to the nearest pixel as MulDiv does (for positive values). A dpi of 0 counts as 96.
int PanelDipsToPixels(int dips, unsigned dpi);

// A height in DIP in pixels at dpi, rounded up so that no row of the content is cut. A dpi of 0 counts as 96.
int PanelHeightToPixels(float heightDip, unsigned dpi);

// The window size in pixels of a panel whose content is heightDip high, at dpi. The width is kPanelWidthDip plus
// extraWidthDip, the width of the scroll bar when the panel scrolls (0 when it does not). The extra width is rounded up
// to whole pixels, as the height is.
PanelSize PanelSizeForDpi(float heightDip, unsigned dpi, float extraWidthDip = 0.0f);

// The height in DIP of the viewport of a panel: the content height, capped so that the panel keeps marginDip inside the
// work area at the top and at the bottom. Never below 0. A panel capped this way scrolls (ScrollModel).
float PanelViewportHeight(float contentHeightDip, float workAreaHeightDip, float marginDip);

// The side the taskbar sits on, from the monitor rectangle and its work area. Equal rectangles (no taskbar): Bottom.
PanelEdge PanelTaskbarEdge(const PanelRect& monitor, const PanelRect& work);

// The rectangle of a panel of size beside icon, on the side away from the taskbar. The panel is centred on the icon
// along the taskbar: horizontally for a bottom or top taskbar, vertically for a left or right one (design HoverDetail).
// gapPx separates the panel from the icon, and the panel is then kept marginPx inside work. A panel larger than the work
// area keeps its top and left edges. A panel taller than the work area is capped by the caller (PanelViewportHeight)
// before it is placed, so it scrolls instead of running past the edge.
PanelRect PlacePanel(const PanelRect& icon, PanelSize size, const PanelRect& work, PanelEdge edge, int gapPx, int marginPx);

}  // namespace vitalis
