// Tests of the hover panel window size and placement (Vitalis.exe, Panels/PanelWindow): the width is 340 DIP at every
// DPI, the height rounds up to the next pixel, a DIP gap or margin is scaled to pixels, and the panel sits beside its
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

TEST(panel_sits_above_a_bottom_taskbar_and_right_aligns_to_the_icon)
{
    // Icon at 3300..3320 x 2110..2130 (125%: the 8 DIP gap is 10 px). The panel is 425 x 655 px.
    const PanelRect icon{3300, 2110, 3320, 2130};
    const PanelRect placed = vitalis::PlacePanel(icon, PanelSize{425, 655}, kWorkBottomTaskbar, PanelEdge::Bottom, 10, 10);
    // Right edge at the icon's right edge; bottom at the top of the icon minus the gap, then kept 10 px above the work area.
    CheckRect(placed, 2895, 1435, 3320, 2090);
}

TEST(panel_is_clamped_to_the_right_margin_of_the_work_area)
{
    const PanelRect icon{3820, 2110, 3840, 2130};
    const PanelRect placed = vitalis::PlacePanel(icon, PanelSize{425, 655}, kWorkBottomTaskbar, PanelEdge::Bottom, 10, 10);
    // The right edge would be 3840; the margin keeps it at 3830.
    CheckRect(placed, 3405, 1435, 3830, 2090);
}

TEST(panel_is_clamped_to_the_left_margin_of_the_work_area)
{
    const PanelRect icon{0, 2110, 20, 2130};
    const PanelRect placed = vitalis::PlacePanel(icon, PanelSize{425, 655}, kWorkBottomTaskbar, PanelEdge::Bottom, 10, 10);
    CHECK_EQ(placed.left, 10);
    CHECK_EQ(placed.right, 435);
}

TEST(panel_below_a_top_taskbar_sits_under_the_icon)
{
    const PanelRect icon{3300, 68, 3320, 88};
    const PanelRect work{0, 60, 3840, 2160};
    const PanelRect placed = vitalis::PlacePanel(icon, PanelSize{425, 655}, work, PanelEdge::Top, 10, 10);
    CheckRect(placed, 2895, 98, 3320, 753);
}

TEST(panel_beside_a_left_taskbar_bottom_aligns_to_the_icon)
{
    const PanelRect icon{20, 2110, 40, 2130};
    const PanelRect work{60, 0, 3840, 2160};
    const PanelRect placed = vitalis::PlacePanel(icon, PanelSize{425, 655}, work, PanelEdge::Left, 10, 10);
    CheckRect(placed, 70, 1475, 495, 2130);
}

TEST(panel_beside_a_right_taskbar_bottom_aligns_to_the_icon)
{
    const PanelRect icon{3800, 2110, 3820, 2130};
    const PanelRect work{0, 0, 3780, 2160};
    const PanelRect placed = vitalis::PlacePanel(icon, PanelSize{425, 655}, work, PanelEdge::Right, 10, 10);
    CheckRect(placed, 3345, 1475, 3770, 2130);
}
