// Tests of the hover panel window size and placement (Vitalis.exe, Panels/PanelWindow): the width is 340 DIP at every
// DPI, the height rounds up to the next pixel, a DIP gap or margin is scaled to pixels, and the panel is centred on its
// icon inside the work area. The functions are pure, so no window or monitor is needed.
#include "TestHarness.h"

#include "Platform/PanelSizing.h"

namespace {

using vitalis::PanelEdge;
using vitalis::PanelRect;
using vitalis::PanelSize;

// A 3840 x 2160 monitor with a taskbar at the bottom: the work area stops 60 px above the monitor's bottom edge.
const PanelRect kMonitor{0, 0, 3840, 2160};
const PanelRect kWorkBottomTaskbar{0, 0, 3840, 2100};

void CheckRect(const PanelRect& actual, int left, int top, int right, int bottom)
{
    CHECK_EQ(actual.left, left);
    CHECK_EQ(actual.top, top);
    CHECK_EQ(actual.right, right);
    CHECK_EQ(actual.bottom, bottom);
}

}  // namespace

TEST(panel_width_is_340_dip_at_every_dpi)
{
    CHECK_EQ(vitalis::PanelDipsToPixels(vitalis::kPanelWidthDip, 96), 340);
    CHECK_EQ(vitalis::PanelDipsToPixels(vitalis::kPanelWidthDip, 120), 425);
    CHECK_EQ(vitalis::PanelDipsToPixels(vitalis::kPanelWidthDip, 144), 510);
    CHECK_EQ(vitalis::PanelDipsToPixels(vitalis::kPanelWidthDip, 192), 680);
}

TEST(panel_dips_round_to_the_nearest_pixel)
{
    CHECK_EQ(vitalis::PanelDipsToPixels(8, 120), 10);   // 10.0
    CHECK_EQ(vitalis::PanelDipsToPixels(1, 144), 2);    // 1.5 rounds up
    CHECK_EQ(vitalis::PanelDipsToPixels(3, 120), 4);    // 3.75 rounds to 4
    CHECK_EQ(vitalis::PanelDipsToPixels(3, 110), 3);    // 3.44 rounds down
}

TEST(panel_height_rounds_up_to_the_next_pixel)
{
    CHECK_EQ(vitalis::PanelHeightToPixels(524.0f, 120), 655);  // exact
    CHECK_EQ(vitalis::PanelHeightToPixels(578.0f, 120), 723);  // 722.5 rounds up, so no row is cut
    CHECK_EQ(vitalis::PanelHeightToPixels(524.2f, 96), 525);   // a fraction of a DIP still takes a pixel
    CHECK_EQ(vitalis::PanelHeightToPixels(100.0f, 144), 150);
}

TEST(panel_size_is_the_scaled_dip_size)
{
    const PanelSize at120 = vitalis::PanelSizeForDpi(524.0f, 120);
    CHECK_EQ(at120.width, 425);
    CHECK_EQ(at120.height, 655);

    const PanelSize at192 = vitalis::PanelSizeForDpi(524.0f, 192);
    CHECK_EQ(at192.width, 680);
    CHECK_EQ(at192.height, 1048);
}

TEST(panel_dpi_of_zero_counts_as_96)
{
    CHECK_EQ(vitalis::PanelDipsToPixels(vitalis::kPanelWidthDip, 0), 340);
    CHECK_EQ(vitalis::PanelHeightToPixels(524.0f, 0), 524);
    const PanelSize size = vitalis::PanelSizeForDpi(524.0f, 0);
    CHECK_EQ(size.width, 340);
    CHECK_EQ(size.height, 524);
}

TEST(panel_gap_and_margin_are_8_dip_at_every_dpi)
{
    CHECK_EQ(vitalis::PanelDipsToPixels(vitalis::kPanelGapDip, 96), 8);
    CHECK_EQ(vitalis::PanelDipsToPixels(vitalis::kPanelGapDip, 120), 10);
    CHECK_EQ(vitalis::PanelDipsToPixels(vitalis::kPanelGapDip, 144), 12);
    CHECK_EQ(vitalis::PanelDipsToPixels(vitalis::kPanelMarginDip, 120), 10);
}

TEST(panel_taskbar_edge_is_the_side_the_work_area_leaves_out)
{
    CHECK(vitalis::PanelTaskbarEdge(kMonitor, kWorkBottomTaskbar) == PanelEdge::Bottom);
    CHECK(vitalis::PanelTaskbarEdge(kMonitor, PanelRect{0, 60, 3840, 2160}) == PanelEdge::Top);
    CHECK(vitalis::PanelTaskbarEdge(kMonitor, PanelRect{60, 0, 3840, 2160}) == PanelEdge::Left);
    CHECK(vitalis::PanelTaskbarEdge(kMonitor, PanelRect{0, 0, 3780, 2160}) == PanelEdge::Right);
    // No taskbar on the monitor (hidden or auto-hide): the panel opens above the icon, as on the usual bottom taskbar.
    CHECK(vitalis::PanelTaskbarEdge(kMonitor, kMonitor) == PanelEdge::Bottom);
}

// The rule (design HoverDetail: "Centralize no indicador", 8 px from the screen): the panel is centred on the icon
// along the taskbar, with left = icon.left + (iconWidth - width) / 2, then kept margin inside the work area.
// Icon 672..712 x 1025..1065 at 125% (gap 10 px): iconWidth 40, panel 425 x 655, so left = 672 - 192 = 480.

TEST(panel_is_centred_on_a_bottom_taskbar_icon)
{
    const PanelRect icon{672, 1025, 712, 1065};
    const PanelRect placed = vitalis::PlacePanel(icon, PanelSize{425, 655}, kWorkBottomTaskbar, PanelEdge::Bottom, 10, 10);
    // Bottom: the icon top minus the gap (1025 - 10 = 1015). Horizontal: centred on the icon (centre 692).
    CheckRect(placed, 480, 360, 905, 1015);
}

TEST(panel_centred_icon_near_right_edge_is_clamped_to_margin)
{
    const PanelRect icon{3800, 1025, 3840, 1065};
    const PanelRect placed = vitalis::PlacePanel(icon, PanelSize{425, 655}, kWorkBottomTaskbar, PanelEdge::Bottom, 10, 10);
    // Centred left would be 3608; the right edge is kept 10 px inside the work area: 3830 - 425 = 3405.
    CheckRect(placed, 3405, 360, 3830, 1015);
}

TEST(panel_centred_icon_near_left_edge_is_clamped_to_margin)
{
    const PanelRect icon{0, 1025, 40, 1065};
    const PanelRect placed = vitalis::PlacePanel(icon, PanelSize{425, 655}, kWorkBottomTaskbar, PanelEdge::Bottom, 10, 10);
    // Centred left would be -192; the left edge is kept 10 px inside the work area.
    CheckRect(placed, 10, 360, 435, 1015);
}

TEST(panel_below_a_top_taskbar_is_centred_on_the_icon)
{
    const PanelRect icon{3300, 68, 3340, 108};
    const PanelRect work{0, 60, 3840, 2160};
    const PanelRect placed = vitalis::PlacePanel(icon, PanelSize{425, 655}, work, PanelEdge::Top, 10, 10);
    // Top: the icon bottom plus the gap (108 + 10 = 118). Centred: 3300 - 192 = 3108.
    CheckRect(placed, 3108, 118, 3533, 773);
}

TEST(panel_beside_a_left_taskbar_is_centred_on_the_icon)
{
    const PanelRect icon{10, 1000, 50, 1040};
    const PanelRect work{60, 0, 3840, 2160};
    const PanelRect placed = vitalis::PlacePanel(icon, PanelSize{425, 655}, work, PanelEdge::Left, 10, 10);
    // Left: the icon right plus the gap (60) is kept 10 px inside the work area (70).
    // Vertical: centred on the icon (centre 1020): 1000 + (40 - 655) / 2 = 693.
    CheckRect(placed, 70, 693, 495, 1348);
}

TEST(panel_beside_a_right_taskbar_is_centred_on_the_icon)
{
    const PanelRect icon{3800, 1000, 3840, 1040};
    const PanelRect work{0, 0, 3780, 2160};
    const PanelRect placed = vitalis::PlacePanel(icon, PanelSize{425, 655}, work, PanelEdge::Right, 10, 10);
    // Left: the icon left minus the gap and the width (3365) is kept 10 px inside the work area (3770 - 425 = 3345).
    CheckRect(placed, 3345, 693, 3770, 1348);
}

TEST(panel_with_auto_hide_taskbar_sits_above_the_icon)
{
    // Auto-hide: the work area is the whole monitor, so no clamp applies at the bottom. The icon is inside the taskbar,
    // so the panel bottom is the icon top minus the gap and never overlaps the icon.
    const PanelRect icon{672, 1025, 712, 1065};
    const PanelEdge edge = vitalis::PanelTaskbarEdge(kMonitor, kMonitor);
    const PanelRect placed = vitalis::PlacePanel(icon, PanelSize{425, 655}, kMonitor, edge, 10, 10);
    CheckRect(placed, 480, 360, 905, 1015);
    CHECK(placed.bottom < icon.top);
}

TEST(panel_taller_than_the_work_area_keeps_the_top_margin)
{
    // The range of the top is empty (the panel is 2200 tall in a 2100 high work area), so the top keeps the margin
    // instead of going negative above the work area.
    const PanelRect icon{672, 1025, 712, 1065};
    const PanelRect work{0, 0, 3840, 2100};
    const PanelRect placed = vitalis::PlacePanel(icon, PanelSize{425, 2200}, work, PanelEdge::Bottom, 10, 10);
    CHECK_EQ(placed.top, 10);
    CHECK_EQ(placed.bottom, 2210);
}
