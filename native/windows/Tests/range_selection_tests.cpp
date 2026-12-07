// Tests for the history range selector state (Platform/RangeSelection.{h,cpp}; design ModuleDetails).
//
// Pure state: no window and no Direct2D. The five ranges are 1 h (default), 6 h, 12 h, 24 h and 7 days.
// Focus stops 0 to 4 are the range buttons, 5 is the chart, 6 is the row group (only while it has rows) and
// kNoFocus means no stop has focus.

#include "TestHarness.h"

#include "Platform/RangeSelection.h"

#include <cstddef>
#include <cstdint>

namespace {

using vitalis::kChartStop;
using vitalis::kDefaultRangeIndex;
using vitalis::kGroupStop;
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
    // first history query asks for that selection's seconds. Nothing is remembered at the start of a run, so every
    // module starts at the default, 1 hour. These names are used by no other test.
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
