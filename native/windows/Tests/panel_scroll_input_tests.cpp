// Scroll input of the panels (ADR 0016): the key that scrolls, and what a key or a wheel notch does to the scroll state.
// The virtual-key codes are the Windows SDK values, written out as in the other tests, so no windows.h is needed.
#include "TestHarness.h"

#include "Platform/PanelScrollInput.h"
#include "Platform/ScrollModel.h"

namespace {

using vitalis::ApplyScrollKey;
using vitalis::ApplyWheel;
using vitalis::KeyToScroll;
using vitalis::ScrollKey;
using vitalis::WheelTarget;
using vitalis::kWheelPageScroll;
using vitalis::scroll::ScrollState;

constexpr unsigned int kVkTab = 0x09;
constexpr unsigned int kVkEscape = 0x1B;
constexpr unsigned int kVkSpace = 0x20;
constexpr unsigned int kVkPrior = 0x21;
constexpr unsigned int kVkNext = 0x22;
constexpr unsigned int kVkEnd = 0x23;
constexpr unsigned int kVkHome = 0x24;
constexpr unsigned int kVkLeft = 0x25;
constexpr unsigned int kVkUp = 0x26;
constexpr unsigned int kVkRight = 0x27;
constexpr unsigned int kVkDown = 0x28;
constexpr unsigned int kVkLetterA = 0x41;

// One line of the panel body, in DIP (the window uses the same height).
constexpr float kLine = 40.0f;

// A body of 300 DIP shown in a 100 DIP viewport: the offset runs from 0 to 200.
ScrollState LongBody(float offset = 0.0f)
{
    return ScrollState{100.0f, 300.0f, offset};
}

// The results are float: they are compared within a hundredth of a DIP.
bool Near(float value, float expected)
{
    return value - expected < 0.01f && expected - value < 0.01f;
}

}  // namespace

TEST(scroll_key_arrows_move_a_line)
{
    CHECK(KeyToScroll(kVkUp) == ScrollKey::LineUp);
    CHECK(KeyToScroll(kVkDown) == ScrollKey::LineDown);
}

TEST(scroll_key_page_keys_move_a_page)
{
    CHECK(KeyToScroll(kVkPrior) == ScrollKey::PageUp);
    CHECK(KeyToScroll(kVkNext) == ScrollKey::PageDown);
}

TEST(scroll_key_home_and_end_go_to_the_ends)
{
    CHECK(KeyToScroll(kVkHome) == ScrollKey::Home);
    CHECK(KeyToScroll(kVkEnd) == ScrollKey::End);
}

TEST(scroll_key_other_keys_do_not_scroll)
{
    // Left and Right belong to the range buttons, Tab and Space to the focus, Esc to the window, and a letter to nothing.
    CHECK(KeyToScroll(kVkLeft) == ScrollKey::None);
    CHECK(KeyToScroll(kVkRight) == ScrollKey::None);
    CHECK(KeyToScroll(kVkTab) == ScrollKey::None);
    CHECK(KeyToScroll(kVkSpace) == ScrollKey::None);
    CHECK(KeyToScroll(kVkEscape) == ScrollKey::None);
    CHECK(KeyToScroll(kVkLetterA) == ScrollKey::None);
}

TEST(scroll_line_key_moves_one_line)
{
    ScrollState state = LongBody();
    CHECK(ApplyScrollKey(state, ScrollKey::LineDown, kLine));
    CHECK(Near(state.offset, 40.0f));
    CHECK(ApplyScrollKey(state, ScrollKey::LineUp, kLine));
    CHECK(Near(state.offset, 0.0f));
}

TEST(scroll_line_key_stops_at_the_ends)
{
    ScrollState state = LongBody(190.0f);
    CHECK(ApplyScrollKey(state, ScrollKey::LineDown, kLine));
    CHECK(Near(state.offset, 200.0f));
    CHECK(!ApplyScrollKey(state, ScrollKey::LineDown, kLine));
    state = LongBody(0.0f);
    CHECK(!ApplyScrollKey(state, ScrollKey::LineUp, kLine));
    CHECK(Near(state.offset, 0.0f));
}

TEST(scroll_page_key_moves_ninety_percent_of_the_viewport)
{
    // The page is the step of scroll::Page: 90% of the 100 DIP viewport, whatever the line height is.
    ScrollState state = LongBody();
    CHECK(ApplyScrollKey(state, ScrollKey::PageDown, kLine));
    CHECK(Near(state.offset, 90.0f));
    CHECK(ApplyScrollKey(state, ScrollKey::PageUp, kLine));
    CHECK(Near(state.offset, 0.0f));
}

TEST(scroll_home_and_end_keys_go_to_the_ends)
{
    ScrollState state = LongBody(90.0f);
    CHECK(ApplyScrollKey(state, ScrollKey::End, kLine));
    CHECK(Near(state.offset, 200.0f));
    CHECK(ApplyScrollKey(state, ScrollKey::Home, kLine));
    CHECK(Near(state.offset, 0.0f));
}

TEST(scroll_none_key_changes_nothing)
{
    ScrollState state = LongBody(90.0f);
    CHECK(!ApplyScrollKey(state, ScrollKey::None, kLine));
    CHECK(Near(state.offset, 90.0f));
}

TEST(scroll_keys_do_nothing_when_the_content_fits)
{
    ScrollState state{100.0f, 80.0f, 0.0f};
    CHECK(!ApplyScrollKey(state, ScrollKey::LineDown, kLine));
    CHECK(!ApplyScrollKey(state, ScrollKey::PageDown, kLine));
    CHECK(!ApplyScrollKey(state, ScrollKey::End, kLine));
    CHECK(Near(state.offset, 0.0f));
}

TEST(scroll_wheel_notch_moves_the_lines_of_the_system_setting)
{
    // Three lines of 40 DIP per notch (the default of SPI_GETWHEELSCROLLLINES): wheel down moves the content up.
    ScrollState state = LongBody();
    CHECK(ApplyWheel(state, -120, 3, kLine));
    CHECK(Near(state.offset, 120.0f));
    CHECK(ApplyWheel(state, 120, 3, kLine));
    CHECK(Near(state.offset, 0.0f));
}

TEST(scroll_wheel_follows_the_line_count_of_the_setting)
{
    ScrollState state = LongBody();
    CHECK(ApplyWheel(state, -120, 1, kLine));
    CHECK(Near(state.offset, 40.0f));
}

TEST(scroll_wheel_up_at_the_top_changes_nothing)
{
    ScrollState state = LongBody();
    CHECK(!ApplyWheel(state, 120, 3, kLine));
    CHECK(Near(state.offset, 0.0f));
}

TEST(scroll_wheel_zero_delta_changes_nothing)
{
    ScrollState state = LongBody(50.0f);
    CHECK(!ApplyWheel(state, 0, 3, kLine));
    CHECK(Near(state.offset, 50.0f));
}

TEST(scroll_wheel_is_clamped_at_the_end)
{
    ScrollState state = LongBody(180.0f);
    CHECK(ApplyWheel(state, -120, 3, kLine));
    CHECK(Near(state.offset, 200.0f));
}

TEST(scroll_wheel_page_scroll_moves_a_page_per_notch)
{
    // WHEEL_PAGESCROLL: one notch is one page (90% of the 100 DIP viewport), not three lines.
    ScrollState state = LongBody();
    CHECK(ApplyWheel(state, -120, kWheelPageScroll, kLine));
    CHECK(Near(state.offset, 90.0f));
}

TEST(scroll_wheel_page_scroll_part_of_a_notch_moves_part_of_a_page)
{
    // A touchpad sends deltas below one notch: half a notch is half a page.
    ScrollState state = LongBody();
    CHECK(ApplyWheel(state, -60, kWheelPageScroll, kLine));
    CHECK(Near(state.offset, 45.0f));
}

// The chaining rule of a list inside the panel (ADR 0016): the list takes a notch only when the pointer is over it and it
// can still move that way. The list is LongBody: 100 DIP shown, 200 DIP to scroll.
TEST(wheel_over_the_list_in_the_middle_goes_to_the_list_both_ways)
{
    CHECK(vitalis::ChooseWheelTarget(true, LongBody(100.0f), -120) == WheelTarget::Inner);
    CHECK(vitalis::ChooseWheelTarget(true, LongBody(100.0f), 120) == WheelTarget::Inner);
}

TEST(wheel_outside_the_list_goes_to_the_window)
{
    // The pointer is not over the list: the list does not move, whatever its state.
    CHECK(vitalis::ChooseWheelTarget(false, LongBody(100.0f), -120) == WheelTarget::Window);
    CHECK(vitalis::ChooseWheelTarget(false, LongBody(100.0f), 120) == WheelTarget::Window);
}

TEST(wheel_over_a_list_that_fits_goes_to_the_window)
{
    const ScrollState fits{100.0f, 80.0f, 0.0f};
    CHECK(vitalis::ChooseWheelTarget(true, fits, -120) == WheelTarget::Window);
    CHECK(vitalis::ChooseWheelTarget(true, fits, 120) == WheelTarget::Window);
}

TEST(wheel_over_a_list_at_its_top_chains_up_and_scrolls_down)
{
    // At the top, wheel up has no room in the list: the window takes it. Wheel down still moves the list.
    CHECK(vitalis::ChooseWheelTarget(true, LongBody(0.0f), 120) == WheelTarget::Window);
    CHECK(vitalis::ChooseWheelTarget(true, LongBody(0.0f), -120) == WheelTarget::Inner);
}

TEST(wheel_over_a_list_at_its_end_chains_down_and_scrolls_up)
{
    // At the end, wheel down has no room in the list: the window takes it. Wheel up still moves the list.
    CHECK(vitalis::ChooseWheelTarget(true, LongBody(200.0f), -120) == WheelTarget::Window);
    CHECK(vitalis::ChooseWheelTarget(true, LongBody(200.0f), 120) == WheelTarget::Inner);
}

TEST(wheel_with_no_delta_goes_to_the_window)
{
    CHECK(vitalis::ChooseWheelTarget(true, LongBody(100.0f), 0) == WheelTarget::Window);
}
