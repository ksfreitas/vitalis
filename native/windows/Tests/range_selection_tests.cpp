// Tests for the history range selector state (Platform/RangeSelection.{h,cpp}; design ModuleDetails).
//
// Pure state: no window and no Direct2D. The five ranges are 1 h, 6 h, 12 h (default), 24 h and 7 days.
// Focus stops 0 to 4 are the range buttons, 5 is the chart and 6 means no stop has focus.

#include "TestHarness.h"

#include "Platform/RangeSelection.h"

#include <cstddef>
#include <cstdint>

namespace {

using vitalis::kChartStop;
using vitalis::kNoFocus;
using vitalis::kRangeCount;
using vitalis::kRangeSeconds;
using vitalis::kVkEnd;
using vitalis::kVkHome;
using vitalis::kVkLeft;
using vitalis::kVkReturn;
using vitalis::kVkRight;
using vitalis::kVkSpace;
using vitalis::RangeSelection;
using vitalis::RememberedRange;
using vitalis::RememberRange;

}  // namespace

TEST(range_selection_defaults)
{
    RangeSelection selection;
    CHECK_EQ(selection.Selected(), std::size_t{2});
    CHECK_EQ(selection.Seconds(), std::uint32_t{43200});
    CHECK_EQ(selection.Focus(), kNoFocus);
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
    RangeSelection selection;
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
    CHECK_EQ(RememberedRange("test.range.cpu"), std::size_t{2});
    RememberRange("test.range.cpu", 4);
    CHECK_EQ(RememberedRange("test.range.cpu"), std::size_t{4});
    CHECK_EQ(RememberedRange("test.range.mem"), std::size_t{2});
    RememberRange("test.range.cpu", 9);
    CHECK_EQ(RememberedRange("test.range.cpu"), std::size_t{4});
}
