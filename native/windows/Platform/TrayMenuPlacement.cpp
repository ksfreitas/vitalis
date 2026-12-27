// Placement of the tray context menu next to the tray icon. Declarations are in TrayMenuPlacement.h.
#include "TrayMenuPlacement.h"

#include <algorithm>
#include <cstdint>

namespace vitalis {
namespace {

// DIPs are 1/96 inch.
constexpr unsigned kBaseDpi = 96;

unsigned EffectiveDpi(unsigned dpi)
{
    return dpi == 0 ? kBaseDpi : dpi;
}

// The value kept inside [low, high]. A range that is empty keeps the low end.
int ClampTo(int value, int low, int high)
{
    if (high < low) {
        return low;
    }
    return std::clamp(value, low, high);
}

// The side of the monitor that the taskbar sits on: the side where the work area is shorter than the monitor.
enum class Edge : std::uint8_t { Bottom, Top, Left, Right };

Edge TaskbarEdge(const TrayMenuRect& monitor, const TrayMenuRect& work)
{
    if (work.bottom < monitor.bottom) {
        return Edge::Bottom;
    }
    if (work.top > monitor.top) {
        return Edge::Top;
    }
    if (work.right < monitor.right) {
        return Edge::Right;
    }
    if (work.left > monitor.left) {
        return Edge::Left;
    }
    // No taskbar (hidden or auto-hide): the menu opens above the icon, as on the usual bottom taskbar.
    return Edge::Bottom;
}

}  // namespace

int TrayMenuDipsToPixels(int dips, unsigned dpi)
{
    // The 64-bit product keeps a large DPI from wrapping; the rounding is half up for positive values, as MulDiv does.
    const long long scaled = static_cast<long long>(dips) * EffectiveDpi(dpi);
    return static_cast<int>((scaled + kBaseDpi / 2) / kBaseDpi);
}

TrayMenuRect PlaceTrayMenu(TrayMenuSize size, int anchorX, int anchorY, const TrayMenuRect& monitor, const TrayMenuRect& work,
                           unsigned dpi)
{
    const int gap = TrayMenuDipsToPixels(kTrayMenuMarginDip, dpi);
    // A cursor on the taskbar is moved to the work area's edge, so the menu sits the gap above the taskbar.
    const int x = ClampTo(anchorX, work.left, work.right);
    const int y = ClampTo(anchorY, work.top, work.bottom);

    int left = 0;
    int top = 0;
    switch (TaskbarEdge(monitor, work)) {
    case Edge::Bottom:
        left = x - size.width;
        top = y - gap - size.height;
        break;
    case Edge::Top:
        left = x - size.width;
        top = y + gap;
        break;
    case Edge::Left:
        left = x + gap;
        top = y - size.height;
        break;
    case Edge::Right:
        left = x - gap - size.width;
        top = y - size.height;
        break;
    }
    left = ClampTo(left, work.left, work.right - size.width);
    top = ClampTo(top, work.top, work.bottom - size.height);
    return TrayMenuRect{left, top, left + size.width, top + size.height};
}

bool TrayMenuFromKeyboard(int cursorX, int cursorY, const TrayMenuRect& icon)
{
    // The PtInRect rules: left and top are inside, right and bottom are outside, and an empty rectangle has no inside.
    const bool inside = cursorX >= icon.left && cursorX < icon.right && cursorY >= icon.top && cursorY < icon.bottom;
    return !inside;
}

}  // namespace vitalis
