// Tests for the floating row chart rules (Platform/RowGraphRules.{h,cpp}): hover state machine, placement, range
// stepping, the range last picked in a floating chart, and keys. Port of native/macos/Tests/RowGraphTests.swift.
//
// Placement tests use the Swift test geometry mirrored for a top-left origin: every rectangle's y is 900 - (y + height)
// of the Swift rectangle, so the screen (25 to 875) is the same in both. "Clamped at the top of the screen" in Swift
// becomes "clamped at the top edge" here, with the same numbers.
//
// Tests that read the picked range reset it first. Tests that write the panel memory "cpu" restore its old value.

#include "TestHarness.h"

#include "Platform/CoreJson.h"
#include "Platform/RangeSelection.h"
#include "Platform/RowGraphRules.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using vitalis::kRangeCount;
using vitalis::RowHistory;
using vitalis::RowHistorySeries;
using vitalis::RememberedRange;
using vitalis::RememberRange;
using vitalis::rowgraph::ActionForKey;
using vitalis::rowgraph::Effect;
using vitalis::rowgraph::Event;
using vitalis::rowgraph::HoverPhase;
using vitalis::rowgraph::Key;
using vitalis::rowgraph::KeyAction;
using vitalis::rowgraph::kGap;
using vitalis::rowgraph::LastPickedRange;
using vitalis::rowgraph::Place;
using vitalis::rowgraph::RectF;
using vitalis::rowgraph::RememberPickedRange;
using vitalis::rowgraph::ResetPickedRangeForTests;
using vitalis::rowgraph::RowGraphHover;
using vitalis::rowgraph::RowGraphRange;
using vitalis::rowgraph::RowId;
using vitalis::rowgraph::SameRowSeries;

using Effects = std::vector<Effect>;

constexpr RowId kRowA = 1;
constexpr RowId kRowB = 2;

constexpr float kChartWidth = 300.0f;
constexpr float kChartHeight = 200.0f;

// A rectangle from its top-left corner and its size, in pixels.
RectF Box(float left, float top, float width, float height)
{
    return RectF{left, top, left + width, top + height};
}

// True when inner lies inside outer, edges included.
bool Inside(const RectF& outer, const RectF& inner)
{
    return inner.left >= outer.left && inner.top >= outer.top && inner.right <= outer.right &&
           inner.bottom <= outer.bottom;
}

// A hover with the pointer on row at time 0: its chart is open on that row.
RowGraphHover HoverOn(RowId row = kRowA)
{
    RowGraphHover hover;
    hover.Handle(Event::PointerEntersRow(row), 0);
    return hover;
}

// The Swift state .open(row).
bool IsOpenOn(const RowGraphHover& hover, RowId row)
{
    return hover.Phase() == HoverPhase::Open && hover.ShownRow() == row;
}

// The Swift state .closing(row, deadline:).
bool IsClosingOn(const RowGraphHover& hover, RowId row, std::int64_t deadline)
{
    return hover.Phase() == HoverPhase::Closing && hover.ShownRow() == row && hover.Deadline() == deadline;
}

const RectF kScreen = Box(0.0f, 25.0f, 1440.0f, 850.0f);

// A row history with the given unit and series keys, and no roles.
RowHistory HistoryWith(int unit, const std::vector<std::string>& keys)
{
    RowHistory history;
    history.unit = unit;
    for (const std::string& key : keys) {
        history.series.push_back(RowHistorySeries{key, {}});
    }
    return history;
}

}  // namespace

// Hover state machine (Swift RowGraphHoverTests)

TEST(row_graph_starts_closed)
{
    RowGraphHover hover;
    CHECK(hover.Phase() == HoverPhase::Closed);
    CHECK(!hover.ShownRow().has_value());
    CHECK(!hover.Deadline().has_value());
    CHECK(!hover.IsShown());
}

TEST(row_graph_pointer_on_row_opens)
{
    RowGraphHover hover;
    CHECK(hover.Handle(Event::PointerEntersRow(kRowA), 5) == Effects{Effect::Open(kRowA)});
    CHECK(IsOpenOn(hover, kRowA));
}

TEST(row_graph_focus_on_row_opens)
{
    RowGraphHover hover;
    CHECK(hover.Handle(Event::RowFocused(kRowA), 0) == Effects{Effect::Open(kRowA)});
    CHECK(IsOpenOn(hover, kRowA));
    CHECK(hover.ShownRowIsFocused());
}

TEST(row_graph_entering_the_shown_row_again_changes_nothing)
{
    RowGraphHover hover = HoverOn();
    CHECK(hover.Handle(Event::PointerEntersRow(kRowA), 1) == Effects{});
    CHECK(IsOpenOn(hover, kRowA));
}

TEST(row_graph_row_to_chart_is_one_region)
{
    RowGraphHover hover = HoverOn();
    CHECK(hover.Handle(Event::PointerEntersChart(), 10) == Effects{});
    CHECK(hover.Handle(Event::PointerLeavesRow(kRowA), 10) == Effects{});
    // Leaving the row into the chart does not start closing.
    CHECK(IsOpenOn(hover, kRowA));
    CHECK(!hover.Deadline().has_value());
}

TEST(row_graph_chart_to_row_is_one_region)
{
    RowGraphHover hover = HoverOn();
    hover.Handle(Event::PointerEntersChart(), 1);
    hover.Handle(Event::PointerLeavesRow(kRowA), 1);
    hover.Handle(Event::PointerEntersRow(kRowA), 2);
    CHECK(hover.Handle(Event::PointerLeavesChart(), 2) == Effects{});
    CHECK(IsOpenOn(hover, kRowA));
}

TEST(row_graph_leaving_both_starts_closing_with_200_ms)
{
    RowGraphHover hover = HoverOn();
    CHECK(hover.Handle(Event::PointerLeavesRow(kRowA), 1000) == Effects{});
    CHECK(IsClosingOn(hover, kRowA, 1200));
    CHECK(hover.Deadline() == std::int64_t{1200});
    // A closing chart is still shown.
    CHECK(hover.IsShown());
}

TEST(row_graph_leaving_the_chart_last_starts_closing)
{
    RowGraphHover hover = HoverOn();
    hover.Handle(Event::PointerEntersChart(), 0);
    hover.Handle(Event::PointerLeavesRow(kRowA), 0);
    hover.Handle(Event::PointerLeavesChart(), 50);
    CHECK(IsClosingOn(hover, kRowA, 250));
}

TEST(row_graph_deadline_boundary)
{
    RowGraphHover hover = HoverOn();
    hover.Handle(Event::PointerLeavesRow(kRowA), 1000);
    CHECK(hover.Handle(Event::Tick(), 1199) == Effects{});
    // 199 ms does not close.
    CHECK(IsClosingOn(hover, kRowA, 1200));
    CHECK(hover.Handle(Event::Tick(), 1200) == Effects{Effect::Close()});
    // Exactly 200 ms closes.
    CHECK(hover.Phase() == HoverPhase::Closed);
    CHECK(!hover.Deadline().has_value());
}

TEST(row_graph_tick_does_nothing_while_open_or_closed)
{
    RowGraphHover hover;
    CHECK(hover.Handle(Event::Tick(), 10000) == Effects{});
    hover.Handle(Event::PointerEntersRow(kRowA), 0);
    CHECK(hover.Handle(Event::Tick(), 10000) == Effects{});
    CHECK(IsOpenOn(hover, kRowA));
}

TEST(row_graph_entering_the_row_while_closing_reopens_without_new_open)
{
    RowGraphHover hover = HoverOn();
    hover.Handle(Event::PointerLeavesRow(kRowA), 0);
    // The chart stays, so there is no range reset.
    CHECK(hover.Handle(Event::PointerEntersRow(kRowA), 100) == Effects{});
    CHECK(IsOpenOn(hover, kRowA));
    CHECK(hover.Handle(Event::Tick(), 500) == Effects{});
}

TEST(row_graph_entering_the_chart_while_closing_reopens)
{
    RowGraphHover hover = HoverOn();
    hover.Handle(Event::PointerLeavesRow(kRowA), 0);
    CHECK(hover.Handle(Event::PointerEntersChart(), 199) == Effects{});
    CHECK(IsOpenOn(hover, kRowA));
    CHECK(hover.Handle(Event::Tick(), 400) == Effects{});
}

TEST(row_graph_entering_another_row_while_open_switches)
{
    RowGraphHover hover = HoverOn();
    hover.Handle(Event::PointerLeavesRow(kRowA), 10);
    CHECK(hover.Handle(Event::PointerEntersRow(kRowB), 10) == Effects{Effect::Open(kRowB)});
    CHECK(IsOpenOn(hover, kRowB));
}

TEST(row_graph_entering_another_row_before_the_leave_arrives_still_switches)
{
    RowGraphHover hover = HoverOn();
    CHECK(hover.Handle(Event::PointerEntersRow(kRowB), 10) == Effects{Effect::Open(kRowB)});
    // A late leave of the old row is ignored.
    CHECK(hover.Handle(Event::PointerLeavesRow(kRowA), 10) == Effects{});
    CHECK(IsOpenOn(hover, kRowB));
}

TEST(row_graph_entering_another_row_while_closing_switches)
{
    RowGraphHover hover = HoverOn();
    hover.Handle(Event::PointerLeavesRow(kRowA), 0);
    CHECK(hover.Handle(Event::PointerEntersRow(kRowB), 100) == Effects{Effect::Open(kRowB)});
    CHECK(IsOpenOn(hover, kRowB));
    CHECK(!hover.Deadline().has_value());
}

TEST(row_graph_escape_closes_immediately_from_open_and_closing)
{
    RowGraphHover openHover = HoverOn();
    CHECK(openHover.Handle(Event::Escape(), 1) == Effects{Effect::Close()});
    CHECK(openHover.Phase() == HoverPhase::Closed);

    RowGraphHover closingHover = HoverOn();
    closingHover.Handle(Event::PointerLeavesRow(kRowA), 1);
    CHECK(closingHover.Handle(Event::Escape(), 2) == Effects{Effect::Close()});
    CHECK(closingHover.Phase() == HoverPhase::Closed);
}

TEST(row_graph_escape_when_closed_does_nothing)
{
    RowGraphHover hover;
    CHECK(hover.Handle(Event::Escape(), 0) == Effects{});
}

TEST(row_graph_panel_closed_closes_immediately)
{
    RowGraphHover hover = HoverOn();
    hover.Handle(Event::RowFocused(kRowA), 1);
    CHECK(hover.Handle(Event::PanelClosed(), 2) == Effects{Effect::Close()});
    CHECK(hover.Phase() == HoverPhase::Closed);
    CHECK(!hover.ShownRowIsFocused());
    // A new panel starts clean.
    CHECK(hover.Handle(Event::PointerEntersRow(kRowA), 3) == Effects{Effect::Open(kRowA)});
}

TEST(row_graph_focus_keeps_the_chart_open_when_the_pointer_leaves)
{
    RowGraphHover hover;
    hover.Handle(Event::RowFocused(kRowA), 0);
    hover.Handle(Event::PointerEntersRow(kRowA), 1);
    CHECK(hover.Handle(Event::PointerLeavesRow(kRowA), 2) == Effects{});
    // A focused row does not start closing.
    CHECK(IsOpenOn(hover, kRowA));
    hover.Handle(Event::PointerEntersChart(), 3);
    hover.Handle(Event::PointerLeavesChart(), 4);
    CHECK(IsOpenOn(hover, kRowA));
    CHECK(hover.Handle(Event::Tick(), 10000) == Effects{});
}

TEST(row_graph_blur_with_the_pointer_outside_closes)
{
    RowGraphHover hover;
    hover.Handle(Event::RowFocused(kRowA), 0);
    CHECK(hover.Handle(Event::RowBlurred(kRowA), 1) == Effects{Effect::Close()});
    CHECK(hover.Phase() == HoverPhase::Closed);
}

TEST(row_graph_blur_with_the_pointer_on_the_row_keeps_the_chart)
{
    RowGraphHover hover;
    hover.Handle(Event::PointerEntersRow(kRowA), 0);
    hover.Handle(Event::RowFocused(kRowA), 0);
    CHECK(hover.Handle(Event::RowBlurred(kRowA), 1) == Effects{});
    CHECK(IsOpenOn(hover, kRowA));
    hover.Handle(Event::PointerLeavesRow(kRowA), 2);
    // Without focus the pointer rule applies again.
    CHECK(IsClosingOn(hover, kRowA, 202));
}

TEST(row_graph_blur_with_the_pointer_on_the_chart_keeps_the_chart)
{
    RowGraphHover hover;
    hover.Handle(Event::RowFocused(kRowA), 0);
    hover.Handle(Event::PointerEntersChart(), 0);
    CHECK(hover.Handle(Event::RowBlurred(kRowA), 1) == Effects{});
    CHECK(IsOpenOn(hover, kRowA));
    hover.Handle(Event::PointerLeavesChart(), 2);
    CHECK(IsClosingOn(hover, kRowA, 202));
}

TEST(row_graph_blur_of_another_row_does_not_close_the_chart)
{
    RowGraphHover hover = HoverOn(kRowB);
    // Focus on a switches the chart to a.
    hover.Handle(Event::RowFocused(kRowA), 0);
    // The pointer moves the chart to b.
    hover.Handle(Event::PointerEntersRow(kRowB), 1);
    // The chart on b is held by the pointer.
    CHECK(hover.Handle(Event::RowBlurred(kRowA), 2) == Effects{});
    CHECK(IsOpenOn(hover, kRowB));
}

TEST(row_graph_blur_after_a_vanished_row_does_not_keep_a_later_chart_open)
{
    RowGraphHover hover;
    hover.Handle(Event::RowFocused(kRowA), 0);
    // The row goes away: its chart closes, and the focus that was on it is forgotten.
    CHECK(hover.Handle(Event::RowVanished(kRowA), 1) == Effects{Effect::Close()});
    CHECK(hover.Phase() == HoverPhase::Closed);
    CHECK(!hover.ShownRowIsFocused());
    // The blur the panel reports after the row vanished changes nothing.
    CHECK(hover.Handle(Event::RowBlurred(kRowA), 1) == Effects{});
    // The row comes back under the pointer: its chart opens, and closes once the pointer leaves, as a chart without focus does.
    CHECK(hover.Handle(Event::PointerEntersRow(kRowA), 2) == Effects{Effect::Open(kRowA)});
    CHECK(hover.Handle(Event::PointerLeavesRow(kRowA), 3) == Effects{});
    CHECK(IsClosingOn(hover, kRowA, 203));
    CHECK(hover.Handle(Event::Tick(), 203) == Effects{Effect::Close()});
    CHECK(hover.Phase() == HoverPhase::Closed);
}

TEST(row_graph_vanished_row_without_focus_leaves_the_chart_state_clean)
{
    RowGraphHover hover;
    hover.Handle(Event::PointerEntersRow(kRowA), 0);
    CHECK(hover.Handle(Event::RowVanished(kRowA), 1) == Effects{Effect::Close()});
    CHECK(hover.Handle(Event::PointerEntersRow(kRowA), 2) == Effects{Effect::Open(kRowA)});
    CHECK(hover.Handle(Event::PointerLeavesRow(kRowA), 3) == Effects{});
    CHECK(IsClosingOn(hover, kRowA, 203));
}

TEST(row_graph_vanished_other_row_keeps_the_chart_and_the_focus)
{
    RowGraphHover hover;
    hover.Handle(Event::RowFocused(kRowA), 0);
    CHECK(hover.Handle(Event::RowVanished(kRowB), 1) == Effects{});
    CHECK(IsOpenOn(hover, kRowA));
    CHECK(hover.ShownRowIsFocused());
}

TEST(row_graph_focus_moves_the_chart_to_the_focused_row)
{
    RowGraphHover hover = HoverOn();
    CHECK(hover.Handle(Event::RowFocused(kRowB), 1) == Effects{Effect::Open(kRowB)});
    CHECK(IsOpenOn(hover, kRowB));
}

TEST(row_graph_tab_from_one_row_to_another_switches)
{
    RowGraphHover hover;
    hover.Handle(Event::RowFocused(kRowA), 0);
    CHECK(hover.Handle(Event::RowBlurred(kRowA), 1) == Effects{Effect::Close()});
    CHECK(hover.Handle(Event::RowFocused(kRowB), 1) == Effects{Effect::Open(kRowB)});
}

TEST(row_graph_pointer_entering_the_chart_when_closed_does_nothing)
{
    RowGraphHover hover;
    CHECK(hover.Handle(Event::PointerEntersChart(), 0) == Effects{});
    CHECK(hover.Phase() == HoverPhase::Closed);
}

TEST(row_graph_after_escape_the_pointer_must_enter_a_row_again)
{
    RowGraphHover hover = HoverOn();
    hover.Handle(Event::Escape(), 1);
    CHECK(hover.Handle(Event::PointerLeavesRow(kRowA), 2) == Effects{});
    CHECK(hover.Phase() == HoverPhase::Closed);
    CHECK(hover.Handle(Event::PointerEntersRow(kRowA), 3) == Effects{Effect::Open(kRowA)});
}

TEST(row_graph_blur_of_a_row_without_focus_changes_nothing)
{
    RowGraphHover hover = HoverOn(kRowA);
    // No row has focus, so a blur of row b is not the focused row and changes nothing.
    CHECK(hover.Handle(Event::RowBlurred(kRowB), 1) == Effects{});
    CHECK(IsOpenOn(hover, kRowA));
    // Row a has the focus: a blur of row b still changes nothing, and the focus stays on a.
    hover.Handle(Event::RowFocused(kRowA), 2);
    CHECK(hover.Handle(Event::RowBlurred(kRowB), 3) == Effects{});
    CHECK(IsOpenOn(hover, kRowA));
    CHECK(hover.ShownRowIsFocused());
}

TEST(row_graph_pointer_leaving_the_chart_when_closed_does_nothing)
{
    RowGraphHover hover;
    CHECK(hover.Handle(Event::PointerLeavesChart(), 0) == Effects{});
    CHECK(hover.Phase() == HoverPhase::Closed);
    CHECK(!hover.Deadline().has_value());
}

TEST(row_graph_focus_on_b_holds_the_chart_after_the_pointer_leaves_a)
{
    RowGraphHover hover;
    hover.Handle(Event::PointerEntersRow(kRowA), 0);
    // The focus moves to b: the chart follows the focused row.
    CHECK(hover.Handle(Event::RowFocused(kRowB), 1) == Effects{Effect::Open(kRowB)});
    CHECK(IsOpenOn(hover, kRowB));
    // The pointer leaves a, but b has the focus: the chart does not start closing.
    CHECK(hover.Handle(Event::PointerLeavesRow(kRowA), 2) == Effects{});
    CHECK(IsOpenOn(hover, kRowB));
    CHECK(!hover.Deadline().has_value());
    // The focus leaves b with the pointer already outside: the chart closes at once.
    CHECK(hover.Handle(Event::RowBlurred(kRowB), 3) == Effects{Effect::Close()});
    CHECK(hover.Phase() == HoverPhase::Closed);
}

// Placement (Swift RowGraphPlacementTests), in the mirrored top-left coordinates described at the top of this file

TEST(row_graph_gap_is_the_design_package_gap)
{
    CHECK_EQ(kGap, 8.0f);
}

TEST(row_graph_left_of_the_panel_centred_on_the_row)
{
    const RectF panel = Box(1000.0f, 100.0f, 340.0f, 500.0f);
    const RectF row = Box(1014.0f, 280.0f, 312.0f, 20.0f);
    const RectF frame = Place(row, panel, kScreen, kChartWidth, kChartHeight, kGap);
    CHECK_EQ(frame.right, panel.left - kGap);
    CHECK_EQ(frame.MidY(), row.MidY());
    CHECK_EQ(frame.Width(), kChartWidth);
    CHECK_EQ(frame.Height(), kChartHeight);
}

TEST(row_graph_left_fits_exactly_at_the_screen_edge)
{
    const RectF panel = Box(308.0f, 100.0f, 340.0f, 500.0f);
    const RectF row = Box(322.0f, 280.0f, 312.0f, 20.0f);
    const RectF frame = Place(row, panel, kScreen, kChartWidth, kChartHeight, kGap);
    CHECK_EQ(frame.left, 0.0f);
    CHECK_EQ(frame.right, panel.left - kGap);
}

TEST(row_graph_left_too_narrow_goes_right)
{
    const RectF panel = Box(100.0f, 100.0f, 340.0f, 500.0f);
    const RectF row = Box(114.0f, 280.0f, 312.0f, 20.0f);
    const RectF frame = Place(row, panel, kScreen, kChartWidth, kChartHeight, kGap);
    CHECK_EQ(frame.left, panel.right + kGap);
    CHECK_EQ(frame.MidY(), row.MidY());
}

TEST(row_graph_vertical_clamping_at_the_top)
{
    const RectF panel = Box(1000.0f, 30.0f, 340.0f, 570.0f);
    const RectF row = Box(1014.0f, 20.0f, 312.0f, 20.0f);
    const RectF frame = Place(row, panel, kScreen, kChartWidth, kChartHeight, kGap);
    CHECK_EQ(frame.top, kScreen.top);
    // The side does not change.
    CHECK_EQ(frame.right, panel.left - kGap);
}

TEST(row_graph_vertical_clamping_at_the_bottom)
{
    const RectF panel = Box(1000.0f, 370.0f, 340.0f, 500.0f);
    const RectF row = Box(1014.0f, 840.0f, 312.0f, 20.0f);
    const RectF frame = Place(row, panel, kScreen, kChartWidth, kChartHeight, kGap);
    CHECK_EQ(frame.bottom, kScreen.bottom);
}

TEST(row_graph_neither_side_fits_takes_the_side_with_more_room_left)
{
    const RectF narrow = Box(0.0f, 25.0f, 600.0f, 850.0f);
    // Left room 282 - 8 and right room negative.
    const RectF panel = Box(290.0f, 300.0f, 340.0f, 500.0f);
    const float wideWidth = 400.0f;
    const float wideHeight = 200.0f;
    const RectF row = Box(304.0f, 480.0f, 312.0f, 20.0f);
    const RectF frame = Place(row, panel, narrow, wideWidth, wideHeight, kGap);
    // Clamped to the left edge of the screen.
    CHECK_EQ(frame.left, narrow.left);
    CHECK(Inside(narrow, frame));
}

TEST(row_graph_neither_side_fits_takes_the_side_with_more_room_right)
{
    const RectF narrow = Box(0.0f, 25.0f, 700.0f, 850.0f);
    // Left room 142, right room 202.
    const RectF panel = Box(150.0f, 300.0f, 340.0f, 500.0f);
    const float wideWidth = 400.0f;
    const float wideHeight = 200.0f;
    const RectF row = Box(164.0f, 480.0f, 312.0f, 20.0f);
    const RectF frame = Place(row, panel, narrow, wideWidth, wideHeight, kGap);
    // Clamped to the right edge of the screen.
    CHECK_EQ(frame.right, narrow.right);
    CHECK(Inside(narrow, frame));
}

TEST(row_graph_right_fits_exactly_at_the_screen_edge)
{
    // The left has no room (-8), and the right edge of the chart lands exactly on the right edge of the screen.
    const RectF panel = Box(300.0f, 100.0f, 340.0f, 500.0f);
    const RectF row = Box(314.0f, 280.0f, 312.0f, 20.0f);
    const RectF exact = Box(0.0f, 25.0f, panel.right + kGap + kChartWidth, 850.0f);
    const RectF frame = Place(row, panel, exact, kChartWidth, kChartHeight, kGap);
    // It fits on the right, so it is not moved.
    CHECK_EQ(frame.left, panel.right + kGap);
    CHECK_EQ(frame.right, exact.right);
    CHECK_EQ(frame.MidY(), row.MidY());

    // One point narrower: neither side fits whole. The right has more room, so the chart is clamped inside.
    const RectF narrower = Box(0.0f, 25.0f, exact.Width() - 1.0f, 850.0f);
    const RectF clamped = Place(row, panel, narrower, kChartWidth, kChartHeight, kGap);
    CHECK_EQ(clamped.right, narrower.right);
    // Moved by the one point that did not fit.
    CHECK_EQ(clamped.left, panel.right + kGap - 1.0f);
}

TEST(row_graph_secondary_screen_with_an_offset_origin)
{
    const RectF second = Box(1440.0f, 20.0f, 1920.0f, 1080.0f);
    const RectF panel = Box(1460.0f, 100.0f, 340.0f, 500.0f);
    const RectF row = Box(1474.0f, 380.0f, 312.0f, 20.0f);
    const RectF frame = Place(row, panel, second, kChartWidth, kChartHeight, kGap);
    // The left would leave this screen.
    CHECK_EQ(frame.left, panel.right + kGap);
}

TEST(row_graph_equal_room_on_both_sides_goes_left)
{
    // Neither side fits whole. Both sides have room 192: the left is 200 - 8 and the right is 500 - (300 + 8).
    const RectF tieScreen = Box(0.0f, 0.0f, 500.0f, 800.0f);
    const RectF panel = Box(200.0f, 100.0f, 100.0f, 500.0f);
    const RectF row = Box(214.0f, 280.0f, 72.0f, 20.0f);
    const RectF frame = Place(row, panel, tieScreen, kChartWidth, kChartHeight, kGap);
    // Left clamps to x = 0 (the screen's left edge); right would clamp to x = 200.
    CHECK_EQ(frame.left, 0.0f);
    CHECK_EQ(frame.right, kChartWidth);
}

TEST(row_graph_chart_larger_than_the_screen_keeps_the_low_edges)
{
    // The screen is 200 px wide and 850 px high; the chart is 300 px wide and 1000 px high.
    // Clamping to an empty range keeps the low edge, so the chart keeps its size and starts at the screen's top-left.
    const RectF narrowScreen = Box(0.0f, 25.0f, 200.0f, 850.0f);
    const RectF panel = Box(100.0f, 100.0f, 50.0f, 500.0f);
    const RectF row = Box(104.0f, 280.0f, 42.0f, 20.0f);
    const float tallHeight = 1000.0f;
    const RectF frame = Place(row, panel, narrowScreen, kChartWidth, tallHeight, kGap);
    CHECK_EQ(frame.left, 0.0f);
    CHECK_EQ(frame.top, 25.0f);
    CHECK_EQ(frame.Width(), kChartWidth);
    CHECK_EQ(frame.Height(), tallHeight);
}

TEST(row_graph_negative_screen_origin_places_the_chart_inside_it)
{
    // The secondary screen is left of the primary and spans x -1920 .. 0. The left of the panel would start at -2208,
    // outside it, so the chart goes right of the panel.
    const RectF second = Box(-1920.0f, 0.0f, 1920.0f, 1080.0f);
    const RectF panel = Box(-1900.0f, 100.0f, 340.0f, 500.0f);
    const RectF row = Box(-1886.0f, 280.0f, 312.0f, 20.0f);
    const RectF frame = Place(row, panel, second, kChartWidth, kChartHeight, kGap);
    CHECK_EQ(frame.left, -1552.0f);
    CHECK_EQ(frame.right, -1252.0f);
    CHECK_EQ(frame.MidY(), 290.0f);
    CHECK(Inside(second, frame));
}

// Range (Swift RowGraphRangeTests). Index 0 is 1 hour, 1 is 6 hours, 2 is 12 hours, 3 is 24 hours, 4 is 7 days.

TEST(row_graph_starts_at_the_panel_range)
{
    for (std::size_t panelRange = 0; panelRange < kRangeCount; ++panelRange) {
        CHECK_EQ(RowGraphRange(panelRange).Current(), panelRange);
    }
}

TEST(row_graph_step_changes_only_the_chart_range)
{
    const std::size_t before = RememberedRange("cpu");
    RememberRange("cpu", 1);
    RowGraphRange range(RememberedRange("cpu"));
    CHECK(range.Step(1));
    CHECK_EQ(range.Current(), std::size_t{2});
    // The panel range is untouched.
    CHECK_EQ(RememberedRange("cpu"), std::size_t{1});
    RememberRange("cpu", before);
}

TEST(row_graph_step_walks_the_ranges_in_order)
{
    RowGraphRange range(0);
    CHECK(range.Step(1));
    CHECK_EQ(range.Current(), std::size_t{1});
    CHECK(range.Step(1));
    CHECK_EQ(range.Current(), std::size_t{2});
    CHECK(range.Step(1));
    CHECK_EQ(range.Current(), std::size_t{3});
    CHECK(range.Step(1));
    CHECK_EQ(range.Current(), std::size_t{4});
    CHECK(range.Step(-1));
    CHECK_EQ(range.Current(), std::size_t{3});
}

TEST(row_graph_step_clamps_at_the_ends)
{
    RowGraphRange shortest(0);
    CHECK(!shortest.Step(-1));
    CHECK_EQ(shortest.Current(), std::size_t{0});
    RowGraphRange longest(kRangeCount - 1);
    CHECK(!longest.Step(1));
    CHECK_EQ(longest.Current(), kRangeCount - 1);
}

TEST(row_graph_step_ignores_zero)
{
    RowGraphRange range(2);
    CHECK(!range.Step(0));
    CHECK_EQ(range.Current(), std::size_t{2});
}

TEST(row_graph_range_index_above_the_last_is_clamped_on_start)
{
    CHECK_EQ(RowGraphRange(std::size_t{5}).Current(), std::size_t{4});
    CHECK_EQ(RowGraphRange(std::size_t{99}).Current(), std::size_t{4});
    // The clamped chart starts at the longest range, so one more step longer is refused.
    RowGraphRange longest(std::size_t{99});
    CHECK(!longest.Step(1));
    CHECK_EQ(longest.Current(), std::size_t{4});
}

TEST(row_graph_step_moves_one_range_for_a_larger_delta)
{
    // Only the sign of delta matters: a delta of 5 or -9 still moves one range.
    RowGraphRange range(std::size_t{2});
    CHECK(range.Step(5));
    CHECK_EQ(range.Current(), std::size_t{3});
    CHECK(range.Step(-9));
    CHECK_EQ(range.Current(), std::size_t{2});
}

// Range last picked in a floating chart (Swift RowGraphRangeMemory)

TEST(row_graph_range_memory_is_nil_until_the_first_pick)
{
    ResetPickedRangeForTests();
    CHECK(!LastPickedRange().has_value());
}

TEST(row_graph_range_memory_keeps_the_last_pick)
{
    ResetPickedRangeForTests();
    RememberPickedRange(3);
    CHECK(LastPickedRange() == std::size_t{3});
    RememberPickedRange(1);
    CHECK(LastPickedRange() == std::size_t{1});
    ResetPickedRangeForTests();
}

TEST(row_graph_range_memory_clamps_the_index)
{
    ResetPickedRangeForTests();
    RememberPickedRange(99);
    CHECK(LastPickedRange() == kRangeCount - 1);
    ResetPickedRangeForTests();
}

TEST(row_graph_stepping_and_remembering_leave_the_panel_memory_unchanged)
{
    ResetPickedRangeForTests();
    const std::size_t before = RememberedRange("cpu");
    RememberRange("cpu", 2);
    RowGraphRange range(RememberedRange("cpu"));
    range.Step(1);
    range.Step(1);
    RememberPickedRange(range.Current());
    // The panel range of cpu is still 2, and the picked range is 4.
    CHECK_EQ(RememberedRange("cpu"), std::size_t{2});
    CHECK(LastPickedRange() == std::size_t{4});
    RememberRange("cpu", before);
    ResetPickedRangeForTests();
}

// Keys (Swift RowGraphKeysTests)

TEST(row_graph_arrows_step_only_with_an_open_chart_on_a_focused_row)
{
    CHECK(ActionForKey(Key::Left, true, true) == KeyAction::StepRange(-1));
    CHECK(ActionForKey(Key::Right, true, true) == KeyAction::StepRange(1));
    CHECK(ActionForKey(Key::Left, false, true) == KeyAction::PassThrough());
    CHECK(ActionForKey(Key::Right, false, true) == KeyAction::PassThrough());
    CHECK(ActionForKey(Key::Left, true, false) == KeyAction::PassThrough());
    CHECK(ActionForKey(Key::Right, true, false) == KeyAction::PassThrough());
    CHECK(ActionForKey(Key::Left, false, false) == KeyAction::PassThrough());
}

TEST(row_graph_arrows_do_nothing_when_the_chart_shows_another_row)
{
    // Focus on a, then the pointer moves the chart to b: the focus stays on a, the chart is on b.
    RowGraphHover hover;
    hover.Handle(Event::RowFocused(kRowA), 0);
    hover.Handle(Event::PointerEntersRow(kRowB), 1);
    CHECK(IsOpenOn(hover, kRowB));
    CHECK(!hover.ShownRowIsFocused());
    CHECK(ActionForKey(Key::Left, hover.IsShown(), hover.ShownRowIsFocused()) == KeyAction::PassThrough());
    CHECK(ActionForKey(Key::Right, hover.IsShown(), hover.ShownRowIsFocused()) == KeyAction::PassThrough());
    // Focus on b: the chart is on the focused row, so the arrows step it.
    hover.Handle(Event::RowFocused(kRowB), 2);
    CHECK(hover.ShownRowIsFocused());
    CHECK(ActionForKey(Key::Left, hover.IsShown(), hover.ShownRowIsFocused()) == KeyAction::StepRange(-1));
    CHECK(ActionForKey(Key::Right, hover.IsShown(), hover.ShownRowIsFocused()) == KeyAction::StepRange(1));
}

TEST(row_graph_escape_closes_the_chart_then_passes_through)
{
    CHECK(ActionForKey(Key::Escape, true, true) == KeyAction::CloseChart());
    CHECK(ActionForKey(Key::Escape, true, false) == KeyAction::CloseChart());
    CHECK(ActionForKey(Key::Escape, false, true) == KeyAction::PassThrough());
    CHECK(ActionForKey(Key::Escape, false, false) == KeyAction::PassThrough());
}

// Series identity of a chart (T002): the chart closes when the row behind its id has other series.

TEST(row_graph_same_series_when_keys_and_unit_match)
{
    CHECK(SameRowSeries(HistoryWith(5, {"net_down", "net_up"}), HistoryWith(5, {"net_down", "net_up"})));
    CHECK(SameRowSeries(HistoryWith(5, {}), HistoryWith(5, {})));
}

TEST(row_graph_series_with_other_keys_differ)
{
    CHECK(!SameRowSeries(HistoryWith(5, {"cpu_usage"}), HistoryWith(5, {"mem_usage"})));
    CHECK(!SameRowSeries(HistoryWith(5, {"net_down"}), HistoryWith(5, {"net_down", "net_up"})));
}

TEST(row_graph_series_order_of_the_keys_matters)
{
    CHECK(!SameRowSeries(HistoryWith(5, {"net_down", "net_up"}), HistoryWith(5, {"net_up", "net_down"})));
}

TEST(row_graph_series_unit_matters)
{
    CHECK(!SameRowSeries(HistoryWith(5, {"net_down"}), HistoryWith(6, {"net_down"})));
}

TEST(row_graph_series_roles_do_not_count)
{
    RowHistory withRoles = HistoryWith(5, {"net_down", "net_up"});
    withRoles.series[0].role = 3;
    withRoles.series[1].role = 4;
    CHECK(SameRowSeries(withRoles, HistoryWith(5, {"net_down", "net_up"})));
    CHECK(!SameRowSeries(HistoryWith(5, {"net_down"}), withRoles));
}
