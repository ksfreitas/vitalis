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

// The window size in pixels of a panel whose content is heightDip high, at dpi. The width is kPanelWidthDip.
PanelSize PanelSizeForDpi(float heightDip, unsigned dpi);

// The side the taskbar sits on, from the monitor rectangle and its work area. Equal rectangles (no taskbar): Bottom.
PanelEdge PanelTaskbarEdge(const PanelRect& monitor, const PanelRect& work);

// The rectangle of a panel of size beside icon, on the side away from the taskbar. The panel is centred on the icon
// along the taskbar: horizontally for a bottom or top taskbar, vertically for a left or right one (design HoverDetail).
// gapPx separates the panel from the icon, and the panel is then kept marginPx inside work. A panel larger than the work
// area keeps its top and left edges.
PanelRect PlacePanel(const PanelRect& icon, PanelSize size, const PanelRect& work, PanelEdge edge, int gapPx, int marginPx);

}  // namespace vitalis
