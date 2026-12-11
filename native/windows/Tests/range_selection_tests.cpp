// Tests for the history range selector state (Platform/RangeSelection.{h,cpp}; design ModuleDetails).
//
// Pure state: no window and no Direct2D. The five ranges are 1 h (default), 6 h, 12 h, 24 h and 7 days.
// Focus stops 0 to 4 are the range buttons, 5 is the chart, 6 is the row group (only while it has rows), 7 is
// kNoFocus, meaning no stop has focus, and kHistoryRowStopBase + row (8 and up) is a history row.

#include "TestHarness.h"

#include "Platform/RangeSelection.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace {

using vitalis::kChartStop;
using vitalis::kDefaultRangeIndex;
using vitalis::kGroupStop;
using vitalis::kHistoryRowStopBase;
using vitalis::kNoFocus;
using vitalis::kNoRow;
using vitalis::kRangeCount;
using vitalis::kRangeSeconds;
using vitalis::kVkDown;
using vitalis::kVkEnd;
using vitalis::kVkHome;
using vitalis::kVkLeft;
using vitalis::kVkReturn;
using vitalis::kVkRight;
using vitalis::kVkSpace;
using vitalis::kVkUp;
using vitalis::RangeSelection;
using vitalis::RememberedRange;
using vitalis::RememberRange;
using vitalis::ResetRememberedRangesForTests;

}  // namespace

TEST(range_selection_defaults)
{
    RangeSelection selection;
    CHECK_EQ(selection.Selected(), std::size_t{0});
    CHECK_EQ(selection.Seconds(), std::uint32_t{3600});
    CHECK_EQ(selection.Focus(), kNoFocus);
}

TEST(range_selection_default_is_one_hour)
{
    // The panel period starts at 1 hour on every start of the application.
    CHECK_EQ(kDefaultRangeIndex, std::size_t{0});
    CHECK_EQ(kRangeSeconds[kDefaultRangeIndex], std::uint32_t{3600});
}

TEST(range_selection_seconds_table)
{
    CHECK_EQ(kRangeCount, std::size_t{5});
    CHECK_EQ(kRangeSeconds[0], std::uint32_t{3600});
    CHECK_EQ(kRangeSeconds[1], std::uint32_t{21600});
    CHECK_EQ(kRangeSeconds[2], std::uint32_t{43200});
    CHECK_EQ(kRangeSeconds[3], std::uint32_t{86400});
    CHECK_EQ(kRangeSeconds[4], std::uint32_t{604800});
}

TEST(range_selection_select_clamps_and_reports_change)
{
    RangeSelection selection;
    CHECK(selection.Select(4));
    CHECK(!selection.Select(4));
    CHECK(!selection.Select(5));
    CHECK_EQ(selection.Selected(), std::size_t{4});
}

TEST(range_selection_tab_wraps)
{
    RangeSelection forward;
    forward.MoveFocus(false);
    CHECK_EQ(forward.Focus(), std::size_t{0});
    forward.MoveFocus(false);
    CHECK_EQ(forward.Focus(), std::size_t{1});
    forward.MoveFocus(false);
    CHECK_EQ(forward.Focus(), std::size_t{2});
    forward.MoveFocus(false);
    CHECK_EQ(forward.Focus(), std::size_t{3});
    forward.MoveFocus(false);
    CHECK_EQ(forward.Focus(), std::size_t{4});
    forward.MoveFocus(false);
    CHECK_EQ(forward.Focus(), kChartStop);
    forward.MoveFocus(false);
    CHECK_EQ(forward.Focus(), std::size_t{0});

    RangeSelection backward;
    backward.MoveFocus(true);
    CHECK_EQ(backward.Focus(), kChartStop);
    backward.MoveFocus(true);
    CHECK_EQ(backward.Focus(), std::size_t{4});
}

TEST(range_selection_arrows_move_selection)
{
    // Starts at 12 hours explicitly; the default is now 1 hour.
    RangeSelection selection(2);
    selection.SetFocus(2);
    CHECK_EQ(selection.Selected(), std::size_t{2});

    const RangeSelection::KeyOutcome right = selection.OnKey(kVkRight);
    CHECK(right.handled);
    CHECK(right.changed);
    CHECK_EQ(selection.Selected(), std::size_t{3});
    CHECK_EQ(selection.Focus(), std::size_t{3});

    const RangeSelection::KeyOutcome left = selection.OnKey(kVkLeft);
    CHECK(left.handled);
    CHECK(left.changed);
    CHECK_EQ(selection.Selected(), std::size_t{2});
    CHECK_EQ(selection.Focus(), std::size_t{2});
}

TEST(range_selection_arrows_clamp)
{
    RangeSelection low;
    low.Select(0);
    low.SetFocus(0);
    const RangeSelection::KeyOutcome left = low.OnKey(kVkLeft);
    CHECK(left.handled);
    CHECK(!left.changed);
    CHECK_EQ(low.Selected(), std::size_t{0});

    RangeSelection high;
    high.Select(4);
    high.SetFocus(4);
    const RangeSelection::KeyOutcome right = high.OnKey(kVkRight);
    CHECK(right.handled);
    CHECK(!right.changed);
    CHECK_EQ(high.Selected(), std::size_t{4});
}

TEST(range_selection_keys_from_default_one_hour)
{
    // The default is the 1 hour button (index 0). Left clamps there, Right moves on, Home returns to it.
    RangeSelection selection;
    selection.SetFocus(0);

    const RangeSelection::KeyOutcome left = selection.OnKey(kVkLeft);
    CHECK(left.handled);
    CHECK(!left.changed);
    CHECK_EQ(selection.Selected(), std::size_t{0});
    CHECK_EQ(selection.Focus(), std::size_t{0});

    const RangeSelection::KeyOutcome right = selection.OnKey(kVkRight);
    CHECK(right.handled);
    CHECK(right.changed);
    CHECK_EQ(selection.Selected(), std::size_t{1});
    CHECK_EQ(selection.Seconds(), std::uint32_t{21600});

    const RangeSelection::KeyOutcome home = selection.OnKey(kVkHome);
    CHECK(home.handled);
    CHECK(home.changed);
    CHECK_EQ(selection.Selected(), std::size_t{0});
    CHECK_EQ(selection.Seconds(), std::uint32_t{3600});

    // Space on the focused default button selects it again: handled, nothing changes.
    RangeSelection space;
    space.SetFocus(0);
    const RangeSelection::KeyOutcome spaceOutcome = space.OnKey(kVkSpace);
    CHECK(spaceOutcome.handled);
    CHECK(!spaceOutcome.changed);
    CHECK_EQ(space.Selected(), std::size_t{0});
}

TEST(range_selection_home_end)
{
    RangeSelection selection;
    selection.SetFocus(1);

    const RangeSelection::KeyOutcome end = selection.OnKey(kVkEnd);
    CHECK(end.handled);
    CHECK(end.changed);
    CHECK_EQ(selection.Selected(), std::size_t{4});

    const RangeSelection::KeyOutcome home = selection.OnKey(kVkHome);
    CHECK(home.handled);
    CHECK(home.changed);
    CHECK_EQ(selection.Selected(), std::size_t{0});
}

TEST(range_selection_space_enter_select_focus)
{
    RangeSelection space;
    space.Select(2);
    space.SetFocus(0);
    const RangeSelection::KeyOutcome spaceOutcome = space.OnKey(kVkSpace);
    CHECK(spaceOutcome.handled);
    CHECK(spaceOutcome.changed);
    CHECK_EQ(space.Selected(), std::size_t{0});

    RangeSelection enter;
    enter.Select(2);
    enter.SetFocus(3);
    const RangeSelection::KeyOutcome enterOutcome = enter.OnKey(kVkReturn);
    CHECK(enterOutcome.handled);
    CHECK(enterOutcome.changed);
    CHECK_EQ(enter.Selected(), std::size_t{3});
}

TEST(range_selection_keys_not_handled)
{
    // No stop has focus.
    RangeSelection none;
    const RangeSelection::KeyOutcome noFocus = none.OnKey(kVkRight);
    CHECK(!noFocus.handled);
    CHECK(!noFocus.changed);

    // The chart has focus.
    RangeSelection chart;
    chart.SetFocus(kChartStop);
    const RangeSelection::KeyOutcome chartOutcome = chart.OnKey(kVkLeft);
    CHECK(!chartOutcome.handled);
    CHECK(!chartOutcome.changed);

    // A range button has focus, but the letter A is not a key of the range buttons.
    RangeSelection letter;
    letter.SetFocus(1);
    const RangeSelection::KeyOutcome letterOutcome = letter.OnKey(0x41u);
    CHECK(!letterOutcome.handled);
    CHECK(!letterOutcome.changed);
}

TEST(range_selection_remembers_per_module)
{
    // The map is process-wide, so these names are used by this test only.
    CHECK_EQ(RememberedRange("test.range.remember.cpu"), kDefaultRangeIndex);
    RememberRange("test.range.remember.cpu", 2);
    CHECK_EQ(RememberedRange("test.range.remember.cpu"), std::size_t{2});
    CHECK_EQ(RememberedRange("test.range.remember.mem"), kDefaultRangeIndex);
    // An index past the last range is clamped to it, not ignored: a write that was ignored would keep 2.
    RememberRange("test.range.remember.cpu", 9);
    CHECK_EQ(RememberedRange("test.range.remember.cpu"), kRangeCount - 1);
}

TEST(range_selection_initial_history_range_is_one_hour_for_every_panel)
{
    // Each panel (Vitalis/Panels/PanelContentFactory.cpp) builds its RangeSelection from RememberedRange, and the
    // first history query asks for that selection's seconds. Other tests write the process-wide memory, including
    // "cpu", so it is cleared first: every module then starts at the default, 1 hour.
    ResetRememberedRangesForTests();
    const char* const modules[] = {"cpu", "mem", "tmp", "disk", "net", "gpu"};
    for (const char* module : modules) {
        CHECK_EQ(RememberedRange(module), kDefaultRangeIndex);
        const RangeSelection initial(RememberedRange(module));
        CHECK_EQ(initial.Selected(), std::size_t{0});
        CHECK_EQ(initial.Seconds(), std::uint32_t{3600});
    }
}

TEST(range_selection_later_open_keeps_remembered_range)
{
    // A panel opened later in the same run starts with the range the person chose in that run.
    RememberRange("test.range.later", 3);
    const RangeSelection later(RememberedRange("test.range.later"));
    CHECK_EQ(later.Selected(), std::size_t{3});
    CHECK_EQ(later.Seconds(), std::uint32_t{86400});
}

// Row group: the rows of a module list share the focus order after the chart. A group stop exists only while
// the group has rows. Up and Down move the row focus, Home and End move it to the first and last row, and
// Enter and Space return the focused row for the caller to select; none of these change the range selection.

TEST(range_group_tab_enters_at_selected_row)
{
    RangeSelection selection;
    selection.SetRowGroup(3, 2);
    selection.MoveFocus(false);
    CHECK_EQ(selection.Focus(), std::size_t{0});
    selection.MoveFocus(false);
    CHECK_EQ(selection.Focus(), std::size_t{1});
    selection.MoveFocus(false);
    CHECK_EQ(selection.Focus(), std::size_t{2});
    selection.MoveFocus(false);
    CHECK_EQ(selection.Focus(), std::size_t{3});
    selection.MoveFocus(false);
    CHECK_EQ(selection.Focus(), std::size_t{4});
    selection.MoveFocus(false);
    CHECK_EQ(selection.Focus(), kChartStop);
    selection.MoveFocus(false);
    CHECK_EQ(selection.Focus(), kGroupStop);
    CHECK_EQ(selection.FocusedRow(), std::size_t{2});
}

TEST(range_group_tab_leaves_to_first_button)
{
    RangeSelection selection;
    selection.SetRowGroup(3, 2);
    selection.FocusRow(0);
    CHECK_EQ(selection.Focus(), kGroupStop);
    selection.MoveFocus(false);
    CHECK_EQ(selection.Focus(), std::size_t{0});
}

TEST(range_group_shift_tab_enters_at_selected_row)
{
    RangeSelection selection;
    selection.SetRowGroup(3, 2);
    selection.MoveFocus(true);
    CHECK_EQ(selection.Focus(), kGroupStop);
    CHECK_EQ(selection.FocusedRow(), std::size_t{2});
}

TEST(range_group_shift_tab_leaves_to_chart)
{
    RangeSelection selection;
    selection.SetRowGroup(3, 2);
    selection.FocusRow(2);
    CHECK_EQ(selection.Focus(), kGroupStop);
    selection.MoveFocus(true);
    CHECK_EQ(selection.Focus(), kChartStop);
}

TEST(range_group_no_rows_keeps_old_order)
{
    // Without SetRowGroup the group has no rows, so the chart is followed by the first button.
    RangeSelection chart;
    chart.SetFocus(kChartStop);
    chart.MoveFocus(false);
    CHECK_EQ(chart.Focus(), std::size_t{0});

    // Shift+Tab from the first button goes back to the chart.
    RangeSelection first;
    first.SetFocus(0);
    first.MoveFocus(true);
    CHECK_EQ(first.Focus(), kChartStop);
}

TEST(range_group_up_down_clamp)
{
    RangeSelection selection;
    selection.SetRowGroup(3, 0);
    selection.FocusRow(0);
    CHECK_EQ(selection.Focus(), kGroupStop);

    const RangeSelection::KeyOutcome down1 = selection.OnKey(kVkDown);
    CHECK(down1.handled);
    CHECK_EQ(selection.FocusedRow(), std::size_t{1});
    const RangeSelection::KeyOutcome down2 = selection.OnKey(kVkDown);
    CHECK(down2.handled);
    CHECK_EQ(selection.FocusedRow(), std::size_t{2});
    const RangeSelection::KeyOutcome down3 = selection.OnKey(kVkDown);
    CHECK(down3.handled);
    CHECK_EQ(selection.FocusedRow(), std::size_t{2});

    // Each step is checked, so a wrap from row 0 to row 2 cannot hide behind the final row.
    const RangeSelection::KeyOutcome up1 = selection.OnKey(kVkUp);
    CHECK(up1.handled);
    CHECK_EQ(selection.FocusedRow(), std::size_t{1});
    const RangeSelection::KeyOutcome up2 = selection.OnKey(kVkUp);
    CHECK(up2.handled);
    CHECK_EQ(selection.FocusedRow(), std::size_t{0});
    const RangeSelection::KeyOutcome up3 = selection.OnKey(kVkUp);
    CHECK(up3.handled);
    CHECK_EQ(selection.FocusedRow(), std::size_t{0});
    const RangeSelection::KeyOutcome up4 = selection.OnKey(kVkUp);
    CHECK(up4.handled);
    CHECK_EQ(selection.FocusedRow(), std::size_t{0});
    const RangeSelection::KeyOutcome up5 = selection.OnKey(kVkUp);
    CHECK(up5.handled);
    CHECK_EQ(selection.FocusedRow(), std::size_t{0});
    CHECK_EQ(selection.Focus(), kGroupStop);
}

TEST(range_group_home_end_move_focus_only)
{
    RangeSelection selection;
    selection.SetRowGroup(3, 1);
    selection.FocusRow(1);
    CHECK_EQ(selection.Focus(), kGroupStop);
    const std::size_t selected = selection.Selected();

    const RangeSelection::KeyOutcome home = selection.OnKey(kVkHome);
    CHECK(home.handled);
    CHECK(!home.changed);
    CHECK_EQ(home.selectRow, kNoRow);
    CHECK_EQ(selection.FocusedRow(), std::size_t{0});
    CHECK_EQ(selection.Selected(), selected);

    const RangeSelection::KeyOutcome end = selection.OnKey(kVkEnd);
    CHECK(end.handled);
    CHECK(!end.changed);
    CHECK_EQ(end.selectRow, kNoRow);
    CHECK_EQ(selection.FocusedRow(), std::size_t{2});
    CHECK_EQ(selection.Selected(), selected);
}

TEST(range_group_enter_space_return_row)
{
    RangeSelection enter;
    enter.SetRowGroup(3, 0);
    enter.FocusRow(1);
    const std::size_t enterSelected = enter.Selected();
    const RangeSelection::KeyOutcome enterOutcome = enter.OnKey(kVkReturn);
    CHECK(enterOutcome.handled);
    CHECK_EQ(enterOutcome.selectRow, std::size_t{1});
    CHECK(!enterOutcome.changed);
    CHECK_EQ(enter.Selected(), enterSelected);

    RangeSelection space;
    space.SetRowGroup(3, 0);
    space.FocusRow(1);
    const std::size_t spaceSelected = space.Selected();
    const RangeSelection::KeyOutcome spaceOutcome = space.OnKey(kVkSpace);
    CHECK(spaceOutcome.handled);
    CHECK_EQ(spaceOutcome.selectRow, std::size_t{1});
    CHECK(!spaceOutcome.changed);
    CHECK_EQ(space.Selected(), spaceSelected);
}

TEST(range_group_left_right_not_handled)
{
    RangeSelection left;
    left.SetRowGroup(3, 0);
    left.FocusRow(1);
    const RangeSelection::KeyOutcome leftOutcome = left.OnKey(kVkLeft);
    CHECK(!leftOutcome.handled);
    CHECK(!leftOutcome.changed);
    CHECK_EQ(left.Focus(), kGroupStop);
    CHECK_EQ(left.FocusedRow(), std::size_t{1});

    RangeSelection right;
    right.SetRowGroup(3, 0);
    right.FocusRow(1);
    const RangeSelection::KeyOutcome rightOutcome = right.OnKey(kVkRight);
    CHECK(!rightOutcome.handled);
    CHECK(!rightOutcome.changed);
    CHECK_EQ(right.Focus(), kGroupStop);
    CHECK_EQ(right.FocusedRow(), std::size_t{1});
}

TEST(range_group_zero_rows_drops_focus)
{
    RangeSelection selection;
    selection.SetRowGroup(3, 1);
    selection.FocusRow(1);
    CHECK_EQ(selection.FocusedRow(), std::size_t{1});

    selection.SetRowGroup(0, 0);
    CHECK_EQ(selection.Focus(), kChartStop);
    CHECK_EQ(selection.FocusedRow(), kNoRow);
}

TEST(range_group_focus_row_clamps)
{
    RangeSelection selection;
    selection.SetRowGroup(3, 0);
    selection.FocusRow(9);
    CHECK_EQ(selection.Focus(), kGroupStop);
    CHECK_EQ(selection.FocusedRow(), std::size_t{2});

    // Without rows the group has no stop, so FocusRow changes nothing.
    RangeSelection empty;
    empty.FocusRow(0);
    CHECK_EQ(empty.Focus(), kNoFocus);

    RangeSelection chart;
    chart.SetFocus(kChartStop);
    chart.FocusRow(0);
    CHECK_EQ(chart.Focus(), kChartStop);
}

TEST(range_group_selected_row_clamped)
{
    // The selected row 7 is beyond the two rows and enters at the last row, row 1.
    RangeSelection selection;
    selection.SetRowGroup(2, 7);
    selection.MoveFocus(true);
    CHECK_EQ(selection.Focus(), kGroupStop);
    CHECK_EQ(selection.FocusedRow(), std::size_t{1});
}

TEST(range_group_focused_row_only_on_group)
{
    RangeSelection selection;
    selection.SetRowGroup(3, 2);
    CHECK_EQ(selection.FocusedRow(), kNoRow);

    selection.SetFocus(0);
    CHECK_EQ(selection.FocusedRow(), kNoRow);

    selection.SetFocus(kChartStop);
    CHECK_EQ(selection.FocusedRow(), kNoRow);

    selection.FocusRow(1);
    CHECK_EQ(selection.FocusedRow(), std::size_t{1});
}

TEST(range_group_buttons_keep_keys)
{
    RangeSelection selection;
    selection.SetRowGroup(3, 0);
    selection.SetFocus(2);

    const RangeSelection::KeyOutcome right = selection.OnKey(kVkRight);
    CHECK(right.handled);
    CHECK_EQ(selection.Selected(), std::size_t{3});
    CHECK_EQ(selection.Focus(), std::size_t{3});

    const RangeSelection::KeyOutcome home = selection.OnKey(kVkHome);
    CHECK(home.handled);
    CHECK_EQ(selection.Selected(), std::size_t{0});
}

TEST(range_group_shift_tab_from_first_button_enters_the_group_at_the_selected_row)
{
    // Shift+Tab from the first button goes to the last stop, which is the row group while it has rows.
    RangeSelection selection;
    selection.SetRowGroup(3, 2);
    selection.SetFocus(0);
    selection.MoveFocus(true);
    CHECK_EQ(selection.Focus(), kGroupStop);
    CHECK_EQ(selection.FocusedRow(), std::size_t{2});
}

TEST(range_group_shrinking_the_rows_clamps_the_focused_row)
{
    RangeSelection selection;
    selection.SetRowGroup(3, 0);
    selection.FocusRow(2);
    CHECK_EQ(selection.FocusedRow(), std::size_t{2});
    selection.SetRowGroup(2, 0);
    CHECK_EQ(selection.FocusedRow(), std::size_t{1});
}

// History rows: one focus stop per row that has a history chart, kHistoryRowStopBase + row. They come after the chart
// and the row group, so Tab walks through them after the group and then returns to the first button. Left and Right
// ask the caller to step the range of the chart. Up, Down, Home, End, Space, Enter and Escape are not handled here.

namespace {

// Presses Tab (Shift+Tab when backward is true) steps times and returns the focus after each press.
std::vector<std::size_t> PressTab(RangeSelection& selection, bool backward, std::size_t steps)
{
    std::vector<std::size_t> focus;
    for (std::size_t step = 0; step < steps; ++step) {
        selection.MoveFocus(backward);
        focus.push_back(selection.Focus());
    }
    return focus;
}

}  // namespace

TEST(range_history_tab_order_zero_rows_without_group)
{
    // Without history rows and without a group the order is the old one: the buttons, the chart, then the first button.
    RangeSelection forward;
    forward.SetHistoryRows(0);
    const std::vector<std::size_t> forwardOrder = {0, 1, 2, 3, 4, kChartStop, 0};
    CHECK(PressTab(forward, false, forwardOrder.size()) == forwardOrder);

    RangeSelection backward;
    backward.SetHistoryRows(0);
    const std::vector<std::size_t> backwardOrder = {kChartStop, 4, 3, 2, 1, 0, kChartStop};
    CHECK(PressTab(backward, true, backwardOrder.size()) == backwardOrder);
}

TEST(range_history_tab_order_one_row_without_group)
{
    RangeSelection forward;
    forward.SetHistoryRows(1);
    const std::vector<std::size_t> forwardOrder = {0, 1, 2, 3, 4, kChartStop, kHistoryRowStopBase, 0};
    CHECK(PressTab(forward, false, forwardOrder.size()) == forwardOrder);

    RangeSelection backward;
    backward.SetHistoryRows(1);
    const std::vector<std::size_t> backwardOrder = {kHistoryRowStopBase, kChartStop, 4, 3, 2, 1, 0, kHistoryRowStopBase};
    CHECK(PressTab(backward, true, backwardOrder.size()) == backwardOrder);
}

TEST(range_history_tab_order_three_rows_without_group)
{
    RangeSelection forward;
    forward.SetHistoryRows(3);
    const std::vector<std::size_t> forwardOrder = {0, 1, 2, 3, 4, kChartStop, kHistoryRowStopBase,
                                                   kHistoryRowStopBase + 1, kHistoryRowStopBase + 2, 0};
    CHECK(PressTab(forward, false, forwardOrder.size()) == forwardOrder);

    RangeSelection backward;
    backward.SetHistoryRows(3);
    const std::vector<std::size_t> backwardOrder = {kHistoryRowStopBase + 2, kHistoryRowStopBase + 1,
                                                    kHistoryRowStopBase, kChartStop, 4, 3, 2, 1, 0,
                                                    kHistoryRowStopBase + 2};
    CHECK(PressTab(backward, true, backwardOrder.size()) == backwardOrder);
}

TEST(range_history_tab_order_zero_rows_with_group)
{
    // The group keeps its place after the chart; with no history rows the first button follows it.
    RangeSelection forward;
    forward.SetRowGroup(3, 1);
    forward.SetHistoryRows(0);
    const std::vector<std::size_t> forwardOrder = {0, 1, 2, 3, 4, kChartStop, kGroupStop, 0};
    CHECK(PressTab(forward, false, forwardOrder.size()) == forwardOrder);

    RangeSelection backward;
    backward.SetRowGroup(3, 1);
    backward.SetHistoryRows(0);
    const std::vector<std::size_t> backwardOrder = {kGroupStop, kChartStop, 4, 3, 2, 1, 0, kGroupStop};
    CHECK(PressTab(backward, true, backwardOrder.size()) == backwardOrder);
}

TEST(range_history_tab_order_one_row_with_group)
{
    RangeSelection forward;
    forward.SetRowGroup(3, 1);
    forward.SetHistoryRows(1);
    const std::vector<std::size_t> forwardOrder = {0, 1, 2, 3, 4, kChartStop, kGroupStop, kHistoryRowStopBase, 0};
    CHECK(PressTab(forward, false, forwardOrder.size()) == forwardOrder);

    RangeSelection backward;
    backward.SetRowGroup(3, 1);
    backward.SetHistoryRows(1);
    const std::vector<std::size_t> backwardOrder = {kHistoryRowStopBase, kGroupStop, kChartStop, 4, 3, 2, 1, 0,
                                                    kHistoryRowStopBase};
    CHECK(PressTab(backward, true, backwardOrder.size()) == backwardOrder);
}

TEST(range_history_tab_order_three_rows_with_group)
{
    RangeSelection forward;
    forward.SetRowGroup(3, 1);
    forward.SetHistoryRows(3);
    const std::vector<std::size_t> forwardOrder = {0, 1, 2, 3, 4, kChartStop, kGroupStop, kHistoryRowStopBase,
                                                   kHistoryRowStopBase + 1, kHistoryRowStopBase + 2, 0};
    CHECK(PressTab(forward, false, forwardOrder.size()) == forwardOrder);

    RangeSelection backward;
    backward.SetRowGroup(3, 1);
    backward.SetHistoryRows(3);
    const std::vector<std::size_t> backwardOrder = {kHistoryRowStopBase + 2, kHistoryRowStopBase + 1,
                                                    kHistoryRowStopBase, kGroupStop, kChartStop, 4, 3, 2, 1, 0,
                                                    kHistoryRowStopBase + 2};
    CHECK(PressTab(backward, true, backwardOrder.size()) == backwardOrder);
}

TEST(range_history_group_entered_backward_from_first_row)
{
    // Shift+Tab from the first history row goes to the group and focuses the row that Tab enters, row 1.
    RangeSelection selection;
    selection.SetRowGroup(3, 1);
    selection.SetHistoryRows(2);
    PressTab(selection, false, 8);  // 0 to 4, the chart, the group, then history row 0
    CHECK_EQ(selection.FocusedHistoryRow(), std::size_t{0});

    selection.MoveFocus(true);
    CHECK_EQ(selection.Focus(), kGroupStop);
    CHECK_EQ(selection.FocusedRow(), std::size_t{1});
    CHECK_EQ(selection.FocusedHistoryRow(), kNoRow);
}

TEST(range_history_shrink_below_focused_row_moves_focus_to_chart)
{
    RangeSelection selection;
    selection.SetHistoryRows(3);
    PressTab(selection, false, 9);  // 0 to 4, the chart, history rows 0 and 1, then row 2
    CHECK_EQ(selection.FocusedHistoryRow(), std::size_t{2});

    selection.SetHistoryRows(2);
    CHECK_EQ(selection.Focus(), kChartStop);
    CHECK_EQ(selection.FocusedHistoryRow(), kNoRow);
}

TEST(range_history_shrink_keeps_focus_on_a_row_still_present)
{
    RangeSelection selection;
    selection.SetHistoryRows(3);
    PressTab(selection, false, 8);  // history row 1
    CHECK_EQ(selection.FocusedHistoryRow(), std::size_t{1});

    selection.SetHistoryRows(2);
    CHECK_EQ(selection.FocusedHistoryRow(), std::size_t{1});
    CHECK_EQ(selection.Focus(), kHistoryRowStopBase + 1);
}

TEST(range_history_shrink_to_zero_moves_row_focus_to_chart)
{
    RangeSelection selection;
    selection.SetHistoryRows(1);
    PressTab(selection, false, 7);  // 0 to 4, the chart, then history row 0
    CHECK_EQ(selection.FocusedHistoryRow(), std::size_t{0});

    selection.SetHistoryRows(0);
    CHECK_EQ(selection.Focus(), kChartStop);
    CHECK_EQ(selection.FocusedHistoryRow(), kNoRow);
}

TEST(range_history_count_changes_leave_other_focus_alone)
{
    // Growing the count keeps a focus on the chart; shrinking it keeps a focus on a button or on the group.
    RangeSelection chart;
    chart.SetHistoryRows(1);
    chart.SetFocus(kChartStop);
    chart.SetHistoryRows(3);
    CHECK_EQ(chart.Focus(), kChartStop);

    RangeSelection button;
    button.SetHistoryRows(3);
    button.SetFocus(2);
    button.SetHistoryRows(0);
    CHECK_EQ(button.Focus(), std::size_t{2});

    RangeSelection group;
    group.SetRowGroup(2, 0);
    group.SetHistoryRows(2);
    group.FocusRow(1);
    group.SetHistoryRows(0);
    CHECK_EQ(group.Focus(), kGroupStop);
    CHECK_EQ(group.FocusedRow(), std::size_t{1});
}

TEST(range_history_focused_row_values)
{
    // Without history rows, or with the focus on a button, the chart or the group, no history row has focus.
    RangeSelection none;
    CHECK_EQ(none.FocusedHistoryRow(), kNoRow);
    none.SetFocus(0);
    CHECK_EQ(none.FocusedHistoryRow(), kNoRow);

    RangeSelection rows;
    rows.SetHistoryRows(3);
    CHECK_EQ(rows.FocusedHistoryRow(), kNoRow);
    rows.SetFocus(kChartStop);
    CHECK_EQ(rows.FocusedHistoryRow(), kNoRow);

    // Tab from the chart enters the rows in order, and the Tab after the last row returns to the first button.
    rows.MoveFocus(false);
    CHECK_EQ(rows.FocusedHistoryRow(), std::size_t{0});
    rows.MoveFocus(false);
    CHECK_EQ(rows.FocusedHistoryRow(), std::size_t{1});
    rows.MoveFocus(false);
    CHECK_EQ(rows.FocusedHistoryRow(), std::size_t{2});
    rows.MoveFocus(false);
    CHECK_EQ(rows.FocusedHistoryRow(), kNoRow);
    CHECK_EQ(rows.Focus(), std::size_t{0});

    // The row group is not a history row.
    RangeSelection grouped;
    grouped.SetRowGroup(2, 0);
    grouped.SetHistoryRows(1);
    grouped.FocusRow(1);
    CHECK_EQ(grouped.FocusedHistoryRow(), kNoRow);
    CHECK_EQ(grouped.FocusedRow(), std::size_t{1});
}

TEST(range_history_left_right_ask_for_a_range_step)
{
    RangeSelection selection(2);
    selection.SetHistoryRows(3);
    PressTab(selection, false, 8);  // history row 1
    CHECK_EQ(selection.FocusedHistoryRow(), std::size_t{1});

    const RangeSelection::KeyOutcome left = selection.OnKey(kVkLeft);
    CHECK(left.handled);
    CHECK(!left.changed);
    CHECK_EQ(left.rangeStep, -1);
    CHECK_EQ(selection.Selected(), std::size_t{2});
    CHECK_EQ(selection.FocusedHistoryRow(), std::size_t{1});

    const RangeSelection::KeyOutcome right = selection.OnKey(kVkRight);
    CHECK(right.handled);
    CHECK(!right.changed);
    CHECK_EQ(right.rangeStep, 1);
    CHECK_EQ(selection.Selected(), std::size_t{2});
    CHECK_EQ(selection.FocusedHistoryRow(), std::size_t{1});
}

TEST(range_history_button_and_group_left_right_keep_their_behaviour)
{
    // A range button still moves the selection and reports no range step.
    RangeSelection buttons;
    buttons.SetFocus(2);
    const RangeSelection::KeyOutcome right = buttons.OnKey(kVkRight);
    CHECK(right.handled);
    CHECK(right.changed);
    CHECK_EQ(right.rangeStep, 0);
    CHECK_EQ(buttons.Selected(), std::size_t{3});
    CHECK_EQ(buttons.Focus(), std::size_t{3});

    // The row group does not handle Left and Right and reports no range step.
    RangeSelection group;
    group.SetRowGroup(3, 0);
    group.SetHistoryRows(2);
    group.FocusRow(1);
    const RangeSelection::KeyOutcome left = group.OnKey(kVkLeft);
    CHECK(!left.handled);
    CHECK_EQ(left.rangeStep, 0);
    CHECK_EQ(group.Focus(), kGroupStop);
    CHECK_EQ(group.FocusedRow(), std::size_t{1});
}

TEST(range_history_other_keys_not_handled)
{
    RangeSelection selection(1);
    selection.SetHistoryRows(3);
    PressTab(selection, false, 8);  // history row 1
    CHECK_EQ(selection.FocusedHistoryRow(), std::size_t{1});

    // Up, Down, Home, End, Space, Enter and Escape (0x1B) belong to the panel: none of them is handled here.
    const unsigned int keys[] = {kVkUp, kVkDown, kVkHome, kVkEnd, kVkSpace, kVkReturn, 0x1Bu};
    for (const unsigned int key : keys) {
        const RangeSelection::KeyOutcome outcome = selection.OnKey(key);
        CHECK(!outcome.handled);
        CHECK(!outcome.changed);
        CHECK_EQ(outcome.rangeStep, 0);
        CHECK_EQ(outcome.selectRow, kNoRow);
    }
    CHECK_EQ(selection.FocusedHistoryRow(), std::size_t{1});
    CHECK_EQ(selection.Selected(), std::size_t{1});
}

TEST(range_history_keys_leave_selection_unchanged)
{
    RangeSelection selection(3);
    selection.SetHistoryRows(3);
    PressTab(selection, false, 8);  // history row 1

    // Row keys never change the selected range. RangeSelection has no module and writes no memory, so the remembered
    // range is not checked here: the memory rules are tested in range_memory_policy_tests.cpp.
    selection.OnKey(kVkLeft);
    selection.OnKey(kVkRight);
    selection.OnKey(kVkUp);
    selection.OnKey(kVkDown);
    selection.OnKey(kVkSpace);
    selection.OnKey(kVkReturn);
    CHECK_EQ(selection.Selected(), std::size_t{3});
}
