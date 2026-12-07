#include "PanelSizing.h"

#include <algorithm>
#include <cmath>

namespace vitalis {

namespace {

// DIPs are 1/96 inch.
constexpr unsigned kBaseDpi = 96;

unsigned EffectiveDpi(unsigned dpi)
{
    return dpi == 0 ? kBaseDpi : dpi;
}

// value kept inside [low, high]. An empty range (a panel larger than the work area) keeps the low end.
int ClampAxis(int value, int low, int high)
{
    if (high < low) {
        return low;
    }
    return std::clamp(value, low, high);
}

}  // namespace

int PanelDipsToPixels(int dips, unsigned dpi)
{
    // Rounds half up for positive values, as MulDiv does. The 64-bit product keeps a large DPI from wrapping.
    const long long scaled = static_cast<long long>(dips) * EffectiveDpi(dpi);
    return static_cast<int>((scaled + kBaseDpi / 2) / kBaseDpi);
}

int PanelHeightToPixels(float heightDip, unsigned dpi)
{
    // Computed in double and rounded up: a fraction of a pixel takes the whole pixel, so the content is never cut.
    const double pixels = static_cast<double>(heightDip) * EffectiveDpi(dpi) / kBaseDpi;
    return static_cast<int>(std::ceil(pixels));
}

PanelSize PanelSizeForDpi(float heightDip, unsigned dpi)
{
    return PanelSize{PanelDipsToPixels(kPanelWidthDip, dpi), PanelHeightToPixels(heightDip, dpi)};
}

PanelEdge PanelTaskbarEdge(const PanelRect& monitor, const PanelRect& work)
{
    if (work.bottom < monitor.bottom) {
        return PanelEdge::Bottom;
    }
    if (work.top > monitor.top) {
        return PanelEdge::Top;
    }
    if (work.right < monitor.right) {
        return PanelEdge::Right;
    }
    if (work.left > monitor.left) {
        return PanelEdge::Left;
    }
    // No taskbar on this monitor (hidden or auto-hide): the panel opens above the icon, as on the usual bottom taskbar.
    return PanelEdge::Bottom;
}

PanelRect PlacePanel(const PanelRect& icon, PanelSize size, const PanelRect& work, PanelEdge edge, int gapPx, int marginPx)
{
    // The panel is centred on the icon along the taskbar (design HoverDetail: "Centralize no indicador"). An odd difference
    // of the sizes is truncated toward zero, so the centre may be half a pixel off.
    const int centredLeft = icon.left + (icon.right - icon.left - size.width) / 2;
    const int centredTop = icon.top + (icon.bottom - icon.top - size.height) / 2;
    int left = 0;
    int top = 0;
    switch (edge) {
    case PanelEdge::Bottom:
        left = centredLeft;
        top = icon.top - gapPx - size.height;
        break;
    case PanelEdge::Top:
        left = centredLeft;
        top = icon.bottom + gapPx;
        break;
    case PanelEdge::Left:
        left = icon.right + gapPx;
        top = centredTop;
        break;
    case PanelEdge::Right:
        left = icon.left - gapPx - size.width;
        top = centredTop;
        break;
    }
    left = ClampAxis(left, work.left + marginPx, work.right - marginPx - size.width);
    top = ClampAxis(top, work.top + marginPx, work.bottom - marginPx - size.height);
    return PanelRect{left, top, left + size.width, top + size.height};
}

}  // namespace vitalis
