// Tests for the placement of the tray context menu (Platform/TrayMenuPlacement.{h,cpp}, FR-025, ADR 0008): the DIP-to-pixel
// scale, the position next to the taskbar on each edge at each DPI, the clamp to the work area, and the keyboard test of the
// tray icon that decides where the menu is anchored.

#include "TestHarness.h"

#include "Platform/TrayMenuPlacement.h"

#include <cstdint>

namespace {

using vitalis::TrayMenuRect;
using vitalis::TrayMenuSize;

// The size of the three-row menu at the minimum width, in pixels at dpi. PlaceTrayMenu takes any size; these values are the
// arithmetic of the reference cases below.
TrayMenuSize MenuSizeAt(unsigned dpi)
{
    return TrayMenuSize{vitalis::TrayMenuDipsToPixels(220, dpi), vitalis::TrayMenuDipsToPixels(116, dpi)};
}

bool SameRect(const TrayMenuRect& a, const TrayMenuRect& b)
{
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

}  // namespace

// A DIP length is whole pixels at each DPI, rounded half up: 14 DIP is 17.5 px at 120 DPI and rounds to 18.
TEST(tray_menu_dips_to_pixels_round_half_up)
{
    CHECK_EQ(vitalis::TrayMenuDipsToPixels(4, 96), 4);
    CHECK_EQ(vitalis::TrayMenuDipsToPixels(4, 120), 5);
    CHECK_EQ(vitalis::TrayMenuDipsToPixels(14, 96), 14);
    CHECK_EQ(vitalis::TrayMenuDipsToPixels(14, 120), 18);
    CHECK_EQ(vitalis::TrayMenuDipsToPixels(36, 144), 54);
    CHECK_EQ(vitalis::TrayMenuDipsToPixels(220, 192), 440);
}

// A DPI of 0 means 96, so a size is never scaled to zero.
TEST(tray_menu_dips_to_pixels_treats_zero_dpi_as_96)
{
    CHECK_EQ(vitalis::TrayMenuDipsToPixels(220, 0), 220);
    CHECK_EQ(vitalis::TrayMenuDipsToPixels(4, 0), 4);
}

// The gap of the menu is 4 DIP, as telaviva-oled's TrayMenuWindow.xaml.cpp sets it.
TEST(tray_menu_margin_is_4_dip)
{
    CHECK_EQ(vitalis::kTrayMenuMarginDip, 4);
}

// A menu under the bottom taskbar: the right edge is the anchor, the bottom edge is 4 DIP above the work area.
TEST(tray_menu_placement_above_bottom_taskbar)
{
    const TrayMenuRect monitor{0, 0, 1920, 1080};
    const TrayMenuRect work{0, 0, 1920, 1040};
    const TrayMenuRect placed = vitalis::PlaceTrayMenu(MenuSizeAt(96), 1900, 1060, monitor, work, 96);
    CHECK(SameRect(placed, TrayMenuRect{1680, 920, 1900, 1036}));
}

// The bottom edge keeps 4 DIP at 144 DPI, which is 6 px, and the size is the one of that DPI.
TEST(tray_menu_placement_scales_with_dpi)
{
    const TrayMenuRect monitor{0, 0, 1920, 1080};
    const TrayMenuRect work{0, 0, 1920, 1040};
    const TrayMenuRect placed = vitalis::PlaceTrayMenu(MenuSizeAt(144), 1900, 1060, monitor, work, 144);
    CHECK(SameRect(placed, TrayMenuRect{1570, 860, 1900, 1034}));
}

// A menu whose anchor is near the left edge is clamped inside the work area.
TEST(tray_menu_placement_clamps_to_the_work_area)
{
    const TrayMenuRect monitor{0, 0, 1920, 1080};
    const TrayMenuRect work{0, 0, 1920, 1040};
    const TrayMenuRect placed = vitalis::PlaceTrayMenu(MenuSizeAt(96), 100, 1060, monitor, work, 96);
    CHECK_EQ(placed.left, 0);
    CHECK_EQ(placed.right, 220);
    CHECK_EQ(placed.bottom, 1036);
}

// A top taskbar opens the menu below the icon, 4 DIP under the work area's top edge.
TEST(tray_menu_placement_below_top_taskbar)
{
    const TrayMenuRect monitor{0, 0, 1920, 1080};
    const TrayMenuRect work{0, 40, 1920, 1080};
    const TrayMenuRect placed = vitalis::PlaceTrayMenu(MenuSizeAt(96), 1900, 10, monitor, work, 96);
    CHECK(SameRect(placed, TrayMenuRect{1680, 44, 1900, 160}));
}

// A left taskbar opens the menu beside the icon, 4 DIP right of the work area, with its bottom at the anchor.
TEST(tray_menu_placement_beside_left_taskbar)
{
    const TrayMenuRect monitor{0, 0, 1920, 1080};
    const TrayMenuRect work{60, 0, 1920, 1080};
    const TrayMenuRect placed = vitalis::PlaceTrayMenu(MenuSizeAt(96), 10, 1000, monitor, work, 96);
    CHECK(SameRect(placed, TrayMenuRect{64, 884, 284, 1000}));
}

// A right taskbar opens the menu beside the icon: its right edge is 4 DIP left of the work area and its bottom is the anchor.
TEST(tray_menu_placement_beside_right_taskbar)
{
    const TrayMenuRect monitor{0, 0, 1920, 1080};
    const TrayMenuRect work{0, 0, 1860, 1080};
    const TrayMenuRect placed = vitalis::PlaceTrayMenu(MenuSizeAt(96), 1900, 500, monitor, work, 96);
    CHECK(SameRect(placed, TrayMenuRect{1636, 384, 1856, 500}));
}

// With no taskbar (the work area is the whole monitor) the menu opens above the anchor, as on a bottom taskbar.
TEST(tray_menu_placement_without_a_taskbar_opens_above_the_anchor)
{
    const TrayMenuRect monitor{0, 0, 1920, 1080};
    const TrayMenuRect placed = vitalis::PlaceTrayMenu(MenuSizeAt(96), 1900, 1060, monitor, monitor, 96);
    CHECK(SameRect(placed, TrayMenuRect{1680, 940, 1900, 1056}));
}

// The icon is inside its rectangle: a point in the middle of it is a right click on the icon, not the keyboard.
TEST(tray_menu_from_keyboard_is_false_inside_the_icon)
{
    const TrayMenuRect icon{1000, 1040, 1020, 1080};
    CHECK(!vitalis::TrayMenuFromKeyboard(1010, 1060, icon));
}

// The cursor away from the icon means the menu was asked from the keyboard (Shift+F10, the menu key, Enter or Space).
TEST(tray_menu_from_keyboard_is_true_outside_the_icon)
{
    const TrayMenuRect icon{1000, 1040, 1020, 1080};
    CHECK(vitalis::TrayMenuFromKeyboard(10, 10, icon));
    CHECK(vitalis::TrayMenuFromKeyboard(1500, 1060, icon));
}

// The rectangle follows PtInRect: the left and top edges are inside, the right and bottom edges are outside.
TEST(tray_menu_from_keyboard_edges_follow_ptinrect)
{
    const TrayMenuRect icon{1000, 1040, 1020, 1080};
    CHECK(!vitalis::TrayMenuFromKeyboard(1000, 1040, icon));  // left and top are inside
    CHECK(!vitalis::TrayMenuFromKeyboard(1019, 1079, icon));  // last pixel inside
    CHECK(vitalis::TrayMenuFromKeyboard(1020, 1060, icon));   // right edge is outside
    CHECK(vitalis::TrayMenuFromKeyboard(1010, 1080, icon));   // bottom edge is outside
    CHECK(vitalis::TrayMenuFromKeyboard(999, 1060, icon));    // one pixel left of the icon
}

// An empty icon rectangle holds no point, so no cursor is inside it and the request counts as keyboard.
TEST(tray_menu_from_keyboard_empty_icon_holds_no_point)
{
    const TrayMenuRect empty{5, 5, 5, 5};
    CHECK(vitalis::TrayMenuFromKeyboard(5, 5, empty));
}
