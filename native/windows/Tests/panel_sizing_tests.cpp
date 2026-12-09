// Tests of the hover panel window size and placement (Vitalis.exe, Panels/PanelWindow): the width is 340 DIP at every
// DPI, the height rounds up to the next pixel, a DIP gap or margin is scaled to pixels, and the panel is centred on its
// icon inside the work area. A scrolling panel is capped to the work area and adds the scroll bar width, and a capped
// panel stays inside the work area at 100% and 200% scale. The functions are pure, so no window or monitor is needed.
#include "TestHarness.h"

#include "Platform/PanelSizing.h"

#include <cmath>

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

namespace {

// The inputs are DIP values, so a tolerance of 1e-4 DIP is far below any visible step.
bool Near(float actual, float expected)
{
    return std::fabs(actual - expected) < 1e-4f;
}

// A scrolling panel: its content is 3000 DIP high, so it is capped to the work area. The work area is workHeightPx high at
// dpi, with the taskbar below it. The icon sits in the taskbar, centred horizontally on the bottom taskbar.
PanelRect PlaceCappedPanel(unsigned dpi, int workHeightPx)
{
    const float workHeightDip = static_cast<float>(workHeightPx) * 96.0f / static_cast<float>(dpi);
    const float viewportDip =
        vitalis::PanelViewportHeight(3000.0f, workHeightDip, static_cast<float>(vitalis::kPanelMarginDip));
    const PanelSize size = vitalis::PanelSizeForDpi(viewportDip, dpi, 17.0f);
    const int gapPx = vitalis::PanelDipsToPixels(vitalis::kPanelGapDip, dpi);
    const int marginPx = vitalis::PanelDipsToPixels(vitalis::kPanelMarginDip, dpi);
    const PanelRect work{0, 0, 3840, workHeightPx};
    const PanelRect icon{1800, workHeightPx + 10, 1840, workHeightPx + 50};
    return vitalis::PlacePanel(icon, size, work, PanelEdge::Bottom, gapPx, marginPx);
}

// The capped panel fills the work area less one margin at each end, and no part of it is outside the work area.
void CheckCappedPanelInsideWorkArea(unsigned dpi, int workHeightPx)
{
    const PanelRect placed = PlaceCappedPanel(dpi, workHeightPx);
    const int marginPx = vitalis::PanelDipsToPixels(vitalis::kPanelMarginDip, dpi);
    CHECK_EQ(placed.top, marginPx);
    CHECK_EQ(placed.bottom, workHeightPx - marginPx);
    CHECK(placed.left >= 0);
    CHECK(placed.right <= 3840);
}

}  // namespace

TEST(panel_viewport_height_is_capped_at_work_area_minus_two_margins)
{
    // A 1050 DIP work area with an 8 DIP margin at each end leaves 1034 DIP.
    CHECK(Near(vitalis::PanelViewportHeight(3000.0f, 1050.0f, 8.0f), 1034.0f));
}

TEST(panel_viewport_height_is_the_content_height_when_it_fits)
{
    CHECK(Near(vitalis::PanelViewportHeight(524.0f, 1050.0f, 8.0f), 524.0f));
    CHECK(Near(vitalis::PanelViewportHeight(1034.0f, 1050.0f, 8.0f), 1034.0f));  // exactly the cap
}

TEST(panel_viewport_height_is_never_negative)
{
    // The margins are larger than the work area: no room, so the viewport is 0.
    CHECK(Near(vitalis::PanelViewportHeight(524.0f, 10.0f, 8.0f), 0.0f));
    CHECK(Near(vitalis::PanelViewportHeight(-5.0f, 1050.0f, 8.0f), 0.0f));
}

TEST(panel_size_without_a_bar_is_unchanged)
{
    const PanelSize plain = vitalis::PanelSizeForDpi(524.0f, 96u);
    CHECK_EQ(plain.width, 340);
    CHECK_EQ(plain.height, 524);
}

TEST(panel_size_adds_the_scroll_bar_width_at_96_dpi)
{
    // The 17 DIP scroll bar is 17 px at 96 dpi: the width is 340 + 17.
    const PanelSize scrolling = vitalis::PanelSizeForDpi(524.0f, 96u, 17.0f);
    CHECK_EQ(scrolling.width, 357);
    CHECK_EQ(scrolling.height, 524);
}

TEST(panel_size_adds_the_scroll_bar_width_at_192_dpi)
{
    // 340 DIP is 680 px and the 17 DIP bar is 34 px at 192 dpi.
    const PanelSize scrolling = vitalis::PanelSizeForDpi(524.0f, 192u, 17.0f);
    CHECK_EQ(scrolling.width, 714);
    CHECK_EQ(scrolling.height, 1048);
}

TEST(panel_scroll_bar_width_rounds_up_to_a_pixel)
{
    // 17.5 DIP at 96 dpi is 17.5 px, rounded up to 18 so the bar is not narrower than its DIP width.
    CHECK_EQ(vitalis::PanelSizeForDpi(100.0f, 96u, 17.5f).width, 358);
}

TEST(capped_panel_stays_inside_the_work_area_at_100_percent)
{
    // 2100 px work area at 96 dpi: the viewport is 2084 DIP, so the panel is 2084 px between 8 px margins.
    CheckCappedPanelInsideWorkArea(96u, 2100);
}

TEST(capped_panel_stays_inside_the_work_area_at_200_percent)
{
    // 2080 px work area at 192 dpi (1040 DIP): the viewport is 1024 DIP, so the panel is 2048 px between 16 px margins.
    CheckCappedPanelInsideWorkArea(192u, 2080);
}
