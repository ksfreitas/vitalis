// Tests of the taskbar geometry (Platform/TaskbarGeometry.h): the edge and thickness from the appbar data, the free span
// between the end of the task list and the start of the tray for each edge, and the DIP and pixel conversion at 100%,
// 125% and 150%. The rectangles of the bottom-edge cases are the spike's measurements (specs/archived/taskbar-widget/validation/
// spike-record.md, build 26300, DPI 120). The top, left and right rectangles are not verified on hardware; they follow
// the same rule.
#include "TestHarness.h"

#include "Platform/TaskbarGeometry.h"

#include <cmath>

namespace {

using vitalis::FreeSpan;
using vitalis::PixelRect;
using vitalis::ProbeRects;
using vitalis::TaskbarEdge;

// The ABE_* values that ABM_GETTASKBARPOS reports for the edge (shellapi.h).
constexpr unsigned kAbeLeft = 0;
constexpr unsigned kAbeTop = 1;
constexpr unsigned kAbeRight = 2;
constexpr unsigned kAbeBottom = 3;

// The spike's bottom taskbar at 120 DPI (125%): 0,2100,3840,2160, which is 60 px high.
const PixelRect kSpikeTaskbar{0, 2100, 3840, 2160};

// The last app button of the spike, whose right edge is 2388. The spike does not record its left edge; the span uses
// only the right edge, so 60 px is assumed for the width.
const PixelRect kSpikeLastAppButton{2328, 2100, 2388, 2160};

// The Start button of the spike (1452,2100 56x60), the end of the task list when no app is open.
const PixelRect kSpikeStartButton{1452, 2100, 1508, 2160};

// The tray of the spike: the first SystemTrayIcon element starts at x 3013, and the clock ends at x 3820 (3733 + 87).
const PixelRect kSpikeTray{3013, 2100, 3820, 2160};

}  // namespace

TEST(geometry_edge_from_appbar_maps_the_four_abe_values)
{
    CHECK(vitalis::EdgeFromAppBar(kAbeLeft) == TaskbarEdge::Left);
    CHECK(vitalis::EdgeFromAppBar(kAbeTop) == TaskbarEdge::Top);
    CHECK(vitalis::EdgeFromAppBar(kAbeRight) == TaskbarEdge::Right);
    CHECK(vitalis::EdgeFromAppBar(kAbeBottom) == TaskbarEdge::Bottom);
}

TEST(geometry_edge_from_appbar_rejects_other_values)
{
    CHECK(!vitalis::EdgeFromAppBar(4u).has_value());
    CHECK(!vitalis::EdgeFromAppBar(99u).has_value());
}

TEST(geometry_edge_and_thickness_follow_the_appbar_data)
{
    struct EdgeCase {
        unsigned abeEdge;
        TaskbarEdge edge;
        PixelRect rect;
        long thickness;
    };
    // The thickness is the height of a top or bottom taskbar and the width of a left or right one.
    const EdgeCase cases[] = {
        {kAbeBottom, TaskbarEdge::Bottom, kSpikeTaskbar, 60},
        {kAbeTop, TaskbarEdge::Top, PixelRect{0, 0, 3840, 48}, 48},
        {kAbeLeft, TaskbarEdge::Left, PixelRect{0, 0, 64, 2160}, 64},
        {kAbeRight, TaskbarEdge::Right, PixelRect{3776, 0, 3840, 2160}, 64},
    };
    for (const EdgeCase& c : cases) {
        const auto edge = vitalis::EdgeFromAppBar(c.abeEdge);
        CHECK(edge.has_value() && *edge == c.edge);
        CHECK_EQ(vitalis::TaskbarThickness(c.edge, c.rect), c.thickness);
    }
}

TEST(geometry_thickness_is_not_positive_for_an_empty_rectangle)
{
    const PixelRect empty{0, 2160, 3840, 2160};
    CHECK(vitalis::TaskbarThickness(TaskbarEdge::Bottom, empty) <= 0);
}

TEST(geometry_free_span_bottom_edge_uses_the_spike_rectangles)
{
    // The task list ends at 2388 and the tray starts at 3013. 8 DIP is 10 px at 120 DPI, so the span runs from 2398 to
    // 3003.
    const ProbeRects probes{kSpikeLastAppButton, kSpikeTray};
    const FreeSpan span = vitalis::ComputeFreeSpan(TaskbarEdge::Bottom, kSpikeTaskbar, probes, 120);
    CHECK(span.valid);
    CHECK_EQ(span.begin, 2398L);
    CHECK_EQ(span.end, 3003L);
    CHECK_EQ(span.crossBegin, 2100L);
    CHECK_EQ(span.crossEnd, 2160L);
}

TEST(geometry_free_span_bottom_edge_without_apps_starts_after_the_start_button)
{
    // The Start button ends at 1508, so the span starts at 1518 (10 px after it).
    const ProbeRects probes{kSpikeStartButton, kSpikeTray};
    const FreeSpan span = vitalis::ComputeFreeSpan(TaskbarEdge::Bottom, kSpikeTaskbar, probes, 120);
    CHECK(span.valid);
    CHECK_EQ(span.begin, 1518L);
    CHECK_EQ(span.end, 3003L);
}

TEST(geometry_free_span_top_edge_runs_along_the_x_axis)
{
    const PixelRect taskbar{0, 0, 3840, 60};
    const ProbeRects probes{PixelRect{2328, 0, 2388, 60}, PixelRect{3013, 0, 3820, 60}};
    const FreeSpan span = vitalis::ComputeFreeSpan(TaskbarEdge::Top, taskbar, probes, 120);
    CHECK(span.valid);
    CHECK_EQ(span.begin, 2398L);
    CHECK_EQ(span.end, 3003L);
    CHECK_EQ(span.crossBegin, 0L);
    CHECK_EQ(span.crossEnd, 60L);
}

TEST(geometry_free_span_left_edge_runs_along_the_y_axis)
{
    // The task list ends at y 1000 and the tray starts at y 1900. 10 px margins at 120 DPI.
    const PixelRect taskbar{0, 0, 60, 2160};
    const ProbeRects probes{PixelRect{0, 940, 60, 1000}, PixelRect{0, 1900, 60, 2160}};
    const FreeSpan span = vitalis::ComputeFreeSpan(TaskbarEdge::Left, taskbar, probes, 120);
    CHECK(span.valid);
    CHECK_EQ(span.begin, 1010L);
    CHECK_EQ(span.end, 1890L);
    CHECK_EQ(span.crossBegin, 0L);
    CHECK_EQ(span.crossEnd, 60L);
}

TEST(geometry_free_span_right_edge_runs_along_the_y_axis)
{
    const PixelRect taskbar{3780, 0, 3840, 2160};
    const ProbeRects probes{PixelRect{3780, 940, 3840, 1000}, PixelRect{3780, 1900, 3840, 2160}};
    const FreeSpan span = vitalis::ComputeFreeSpan(TaskbarEdge::Right, taskbar, probes, 120);
    CHECK(span.valid);
    CHECK_EQ(span.begin, 1010L);
    CHECK_EQ(span.end, 1890L);
    CHECK_EQ(span.crossBegin, 3780L);
    CHECK_EQ(span.crossEnd, 3840L);
}

TEST(geometry_free_span_margin_scales_with_dpi)
{
    // 8 DIP is 8, 10 and 12 px at 100%, 125% and 150%.
    const ProbeRects probes{PixelRect{900, 2100, 1000, 2160}, PixelRect{2000, 2100, 2100, 2160}};

    const FreeSpan at100 = vitalis::ComputeFreeSpan(TaskbarEdge::Bottom, kSpikeTaskbar, probes, 96);
    CHECK_EQ(at100.begin, 1008L);
    CHECK_EQ(at100.end, 1992L);

    const FreeSpan at125 = vitalis::ComputeFreeSpan(TaskbarEdge::Bottom, kSpikeTaskbar, probes, 120);
    CHECK_EQ(at125.begin, 1010L);
    CHECK_EQ(at125.end, 1990L);

    const FreeSpan at150 = vitalis::ComputeFreeSpan(TaskbarEdge::Bottom, kSpikeTaskbar, probes, 144);
    CHECK_EQ(at150.begin, 1012L);
    CHECK_EQ(at150.end, 1988L);
}

TEST(geometry_free_span_gap_smaller_than_the_margins_is_valid_and_empty)
{
    // The task list ends at 3000 and the tray starts at 3010. The two 10 px margins leave no room.
    const ProbeRects probes{PixelRect{2952, 2100, 3000, 2160}, PixelRect{3010, 2100, 3820, 2160}};
    const FreeSpan span = vitalis::ComputeFreeSpan(TaskbarEdge::Bottom, kSpikeTaskbar, probes, 120);
    CHECK(span.valid);
    CHECK_EQ(span.end, span.begin);
}

TEST(geometry_free_span_is_invalid_when_the_task_list_ends_after_the_tray)
{
    // The task list ends at 3100, after the tray starts at 3013.
    const ProbeRects probes{PixelRect{3040, 2100, 3100, 2160}, kSpikeTray};
    const FreeSpan span = vitalis::ComputeFreeSpan(TaskbarEdge::Bottom, kSpikeTaskbar, probes, 120);
    CHECK(!span.valid);
    CHECK_EQ(span.begin, 0L);
    CHECK_EQ(span.end, 0L);
}

TEST(geometry_free_span_is_invalid_when_a_vertical_task_list_ends_after_the_tray)
{
    // On a left taskbar the task list ends at y 2000, after the tray starts at y 1900.
    const PixelRect taskbar{0, 0, 60, 2160};
    const ProbeRects probes{PixelRect{0, 1940, 60, 2000}, PixelRect{0, 1900, 60, 2160}};
    const FreeSpan span = vitalis::ComputeFreeSpan(TaskbarEdge::Left, taskbar, probes, 120);
    CHECK(!span.valid);
    CHECK_EQ(span.begin, 0L);
    CHECK_EQ(span.end, 0L);
}

TEST(geometry_free_span_is_invalid_for_an_empty_taskbar)
{
    const PixelRect taskbar{0, 2160, 3840, 2160};
    const ProbeRects probes{kSpikeLastAppButton, kSpikeTray};
    const FreeSpan span = vitalis::ComputeFreeSpan(TaskbarEdge::Bottom, taskbar, probes, 120);
    CHECK(!span.valid);
}

TEST(geometry_dip_to_px_at_100_125_and_150_percent)
{
    // 100% is 96 DPI, 125% is 120 DPI and 150% is 144 DPI.
    CHECK_EQ(vitalis::DipToPx(8.0f, 96), 8L);
    CHECK_EQ(vitalis::DipToPx(8.0f, 120), 10L);
    CHECK_EQ(vitalis::DipToPx(8.0f, 144), 12L);
    CHECK_EQ(vitalis::DipToPx(14.0f, 96), 14L);
    CHECK_EQ(vitalis::DipToPx(14.0f, 120), 18L);
    CHECK_EQ(vitalis::DipToPx(14.0f, 144), 21L);
}

TEST(geometry_dip_to_px_rounds_halves_away_from_zero)
{
    // 17.5 rounds to 18, 22.5 rounds to 23, 1.25 rounds to 1 and 1.5 rounds to 2.
    CHECK_EQ(vitalis::DipToPx(14.0f, 120), 18L);
    CHECK_EQ(vitalis::DipToPx(18.0f, 120), 23L);
    CHECK_EQ(vitalis::DipToPx(1.0f, 120), 1L);
    CHECK_EQ(vitalis::DipToPx(1.0f, 144), 2L);
}

TEST(geometry_dip_to_px_treats_an_unknown_dpi_as_96)
{
    CHECK_EQ(vitalis::DipToPx(8.0f, 0), 8L);
}

TEST(geometry_px_to_dip_at_100_125_and_150_percent)
{
    CHECK_EQ(vitalis::PxToDip(8, 96), 8.0f);
    CHECK_EQ(vitalis::PxToDip(10, 120), 8.0f);
    CHECK_EQ(vitalis::PxToDip(12, 144), 8.0f);
    // 18 px at 125% is 14.4 DIP, and the 60 px taskbar is 48 DIP.
    CHECK(std::fabs(vitalis::PxToDip(18, 120) - 14.4f) < 0.001f);
    CHECK(std::fabs(vitalis::PxToDip(60, 120) - 48.0f) < 0.001f);
}

TEST(geometry_px_to_dip_treats_an_unknown_dpi_as_96)
{
    CHECK_EQ(vitalis::PxToDip(8, 0), 8.0f);
}

// No app open: the task list ends at the Start button, so the span starts 10 px after it (8 DIP at 120 DPI).
TEST(geometry_free_span_top_edge_without_apps_starts_after_the_start_button)
{
    const PixelRect taskbar{0, 0, 3840, 60};
    const ProbeRects probes{PixelRect{1452, 0, 1508, 60}, PixelRect{3013, 0, 3820, 60}};
    const FreeSpan span = vitalis::ComputeFreeSpan(TaskbarEdge::Top, taskbar, probes, 120);
    CHECK(span.valid);
    CHECK_EQ(span.begin, 1518L);
    CHECK_EQ(span.end, 3003L);
    CHECK_EQ(span.crossBegin, 0L);
    CHECK_EQ(span.crossEnd, 60L);
}

TEST(geometry_free_span_left_edge_without_apps_starts_after_the_start_button)
{
    // The Start button ends at y 1056, so the span starts at 1066; the tray starts at y 1900, so it ends at 1890.
    const PixelRect taskbar{0, 0, 60, 2160};
    const ProbeRects probes{PixelRect{0, 1000, 60, 1056}, PixelRect{0, 1900, 60, 2160}};
    const FreeSpan span = vitalis::ComputeFreeSpan(TaskbarEdge::Left, taskbar, probes, 120);
    CHECK(span.valid);
    CHECK_EQ(span.begin, 1066L);
    CHECK_EQ(span.end, 1890L);
    CHECK_EQ(span.crossBegin, 0L);
    CHECK_EQ(span.crossEnd, 60L);
}

TEST(geometry_free_span_right_edge_without_apps_starts_after_the_start_button)
{
    const PixelRect taskbar{3780, 0, 3840, 2160};
    const ProbeRects probes{PixelRect{3780, 1000, 3840, 1056}, PixelRect{3780, 1900, 3840, 2160}};
    const FreeSpan span = vitalis::ComputeFreeSpan(TaskbarEdge::Right, taskbar, probes, 120);
    CHECK(span.valid);
    CHECK_EQ(span.begin, 1066L);
    CHECK_EQ(span.end, 1890L);
    CHECK_EQ(span.crossBegin, 3780L);
    CHECK_EQ(span.crossEnd, 3840L);
}

// The task list ends after the tray starts on a top taskbar: the span is invalid.
TEST(geometry_free_span_is_invalid_when_a_top_task_list_ends_after_the_tray)
{
    const PixelRect taskbar{0, 0, 3840, 60};
    const ProbeRects probes{PixelRect{3040, 0, 3100, 60}, PixelRect{3013, 0, 3820, 60}};
    const FreeSpan span = vitalis::ComputeFreeSpan(TaskbarEdge::Top, taskbar, probes, 120);
    CHECK(!span.valid);
    CHECK_EQ(span.begin, 0L);
    CHECK_EQ(span.end, 0L);
}

// The task list ends (bottom edge) after the tray starts (top edge) on a right taskbar: the span is invalid.
TEST(geometry_free_span_is_invalid_when_a_right_task_list_ends_after_the_tray)
{
    const PixelRect taskbar{3780, 0, 3840, 2160};
    const ProbeRects probes{PixelRect{3780, 1940, 3840, 2000}, PixelRect{3780, 1900, 3840, 2160}};
    const FreeSpan span = vitalis::ComputeFreeSpan(TaskbarEdge::Right, taskbar, probes, 120);
    CHECK(!span.valid);
    CHECK_EQ(span.begin, 0L);
    CHECK_EQ(span.end, 0L);
}

// ---- The two sides (contracts.md of taskbar-widget-left-position, "Free span") ----
// The bottom taskbar, the Start button and the tray of the spike at 120 DPI (the 8 DIP margin is 10 px). The Widgets button
// is at x 8, 190 px wide.
namespace {

using vitalis::WidgetSide;

const PixelRect kWidgetsAtBegin{8, 2100, 198, 2160};
const PixelRect kWidgetsNearTray{2800, 2100, 2990, 2160};

FreeSpan BottomSpan(PixelRect start, PixelRect widgets, WidgetSide side, unsigned int dpi = 120)
{
    ProbeRects probes{kSpikeLastAppButton, kSpikeTray};
    probes.start = start;
    probes.widgets = widgets;
    return vitalis::ComputeFreeSpan(TaskbarEdge::Bottom, kSpikeTaskbar, probes, dpi, side);
}

}  // namespace

TEST(geometry_free_span_left_side_runs_from_the_taskbar_begin_to_the_start_button)
{
    const FreeSpan span = BottomSpan(kSpikeStartButton, PixelRect{}, WidgetSide::Left);
    CHECK(span.valid);
    CHECK_EQ(span.begin, 10L);
    CHECK_EQ(span.end, 1442L);
    CHECK_EQ(span.crossBegin, 2100L);
    CHECK_EQ(span.crossEnd, 2160L);
}

TEST(geometry_free_span_left_side_starts_after_the_widgets_button)
{
    const FreeSpan span = BottomSpan(kSpikeStartButton, kWidgetsAtBegin, WidgetSide::Left);
    CHECK_EQ(span.begin, 208L);
    CHECK_EQ(span.end, 1442L);
}

TEST(geometry_free_span_left_side_ignores_a_widgets_button_after_the_start_button)
{
    const FreeSpan span = BottomSpan(kSpikeStartButton, kWidgetsNearTray, WidgetSide::Left);
    CHECK_EQ(span.begin, 10L);
    CHECK_EQ(span.end, 1442L);
}

TEST(geometry_free_span_left_side_without_room_is_empty)
{
    const FreeSpan span = BottomSpan(PixelRect{12, 2100, 68, 2160}, PixelRect{}, WidgetSide::Left);
    CHECK(span.valid);
    CHECK_EQ(span.begin, 10L);
    CHECK_EQ(span.end, 10L);
}

TEST(geometry_free_span_left_side_is_invalid_when_start_begins_before_the_taskbar)
{
    const FreeSpan span = BottomSpan(PixelRect{-20, 2100, 36, 2160}, PixelRect{}, WidgetSide::Left);
    CHECK(!span.valid);
}

TEST(geometry_free_span_right_side_ends_before_a_widgets_button_near_the_tray)
{
    const FreeSpan span = BottomSpan(kSpikeStartButton, kWidgetsNearTray, WidgetSide::Right);
    CHECK_EQ(span.begin, 2398L);
    CHECK_EQ(span.end, 2790L);
}

TEST(geometry_free_span_right_side_ignores_a_widgets_button_before_the_start_button)
{
    const FreeSpan span = BottomSpan(kSpikeStartButton, kWidgetsAtBegin, WidgetSide::Right);
    CHECK_EQ(span.begin, 2398L);
    CHECK_EQ(span.end, 3003L);
}

TEST(geometry_free_span_left_side_at_150_percent_uses_a_12_px_margin)
{
    const FreeSpan span = BottomSpan(kSpikeStartButton, PixelRect{}, WidgetSide::Left, 144);
    CHECK_EQ(span.begin, 12L);
    CHECK_EQ(span.end, 1440L);
}

TEST(geometry_free_span_vertical_taskbar_has_both_sides_along_y)
{
    // Made-up numbers for a taskbar on the left edge, 64 px wide.
    const PixelRect taskbar{0, 0, 64, 2160};
    ProbeRects probes{PixelRect{0, 1150, 64, 1200}, PixelRect{0, 1900, 64, 2160}};
    probes.start = PixelRect{0, 800, 64, 856};

    probes.widgets = PixelRect{0, 8, 64, 198};
    const FreeSpan left = vitalis::ComputeFreeSpan(TaskbarEdge::Left, taskbar, probes, 120, WidgetSide::Left);
    CHECK_EQ(left.begin, 208L);
    CHECK_EQ(left.end, 790L);
    CHECK_EQ(left.crossBegin, 0L);
    CHECK_EQ(left.crossEnd, 64L);

    probes.widgets = PixelRect{0, 1600, 64, 1790};
    const FreeSpan right = vitalis::ComputeFreeSpan(TaskbarEdge::Left, taskbar, probes, 120, WidgetSide::Right);
    CHECK_EQ(right.begin, 1210L);
    CHECK_EQ(right.end, 1590L);
}
