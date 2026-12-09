// Tests of the pure scroll model (Platform/ScrollModel, used by the panel window and the Disk card): the offset stays in
// [0, content - viewport], content that fits does not scroll, a page is 90% of the viewport, Home and End go to the ends,
// a wheel movement is a signed offset change, a focused row is revealed, and the fraction drives the bar. The functions
// are pure, so no window is needed.
#include "TestHarness.h"

#include "Platform/ScrollModel.h"

#include <cmath>

namespace {

namespace scroll = vitalis::scroll;

using scroll::ScrollState;

// The inputs are DIP values, so a tolerance of 1e-4 DIP is far below any visible step.
bool Near(float actual, float expected)
{
    return std::fabs(actual - expected) < 1e-4f;
}

}  // namespace

TEST(scroll_max_offset_is_content_minus_viewport)
{
    ScrollState state;
    scroll::SetSizes(state, 100.0f, 350.0f);
    CHECK(Near(scroll::MaxOffset(state), 250.0f));
    CHECK(scroll::CanScroll(state));
}

TEST(scroll_clamp_keeps_the_offset_in_range)
{
    ScrollState state{100.0f, 350.0f, 400.0f};
    scroll::Clamp(state);
    CHECK(Near(state.offset, 250.0f));

    state.offset = -5.0f;
    scroll::Clamp(state);
    CHECK(Near(state.offset, 0.0f));

    state.offset = 120.0f;
    scroll::Clamp(state);
    CHECK(Near(state.offset, 120.0f));
}

TEST(scroll_content_shorter_than_the_viewport_gives_no_offset)
{
    ScrollState state{300.0f, 120.0f, 50.0f};
    scroll::Clamp(state);
    CHECK(Near(scroll::MaxOffset(state), 0.0f));
    CHECK(Near(state.offset, 0.0f));
    CHECK(!scroll::CanScroll(state));
    CHECK(Near(scroll::Fraction(state), 0.0f));

    // Content exactly as tall as the viewport does not scroll either.
    scroll::SetSizes(state, 300.0f, 300.0f);
    CHECK(!scroll::CanScroll(state));
    CHECK(!scroll::End(state));
    CHECK(!scroll::Home(state));
}

TEST(scroll_by_reports_whether_the_offset_changed)
{
    ScrollState state;
    scroll::SetSizes(state, 100.0f, 350.0f);
    CHECK(scroll::ScrollBy(state, 30.0f));
    CHECK(Near(state.offset, 30.0f));
    CHECK(!scroll::ScrollBy(state, 0.0f));

    CHECK(scroll::ScrollBy(state, -50.0f));  // stops at the top
    CHECK(Near(state.offset, 0.0f));
    CHECK(!scroll::ScrollBy(state, -10.0f));  // already at the top

    CHECK(scroll::ScrollBy(state, 1000.0f));  // stops at the bottom
    CHECK(Near(state.offset, 250.0f));
    CHECK(!scroll::ScrollBy(state, 5.0f));  // already at the bottom
}

TEST(scroll_page_down_and_up_move_90_percent_of_the_viewport)
{
    ScrollState state;
    scroll::SetSizes(state, 100.0f, 1000.0f);
    CHECK(scroll::Page(state, 1));
    CHECK(Near(state.offset, 90.0f));
    CHECK(scroll::Page(state, 1));
    CHECK(Near(state.offset, 180.0f));
    CHECK(scroll::Page(state, -1));
    CHECK(Near(state.offset, 90.0f));
    CHECK(!scroll::Page(state, 0));
    CHECK(Near(state.offset, 90.0f));
}

TEST(scroll_page_stops_at_the_ends)
{
    ScrollState state;
    scroll::SetSizes(state, 100.0f, 150.0f);  // maximum offset 50
    CHECK(scroll::Page(state, 1));
    CHECK(Near(state.offset, 50.0f));
    CHECK(!scroll::Page(state, 1));

    CHECK(scroll::Page(state, -1));
    CHECK(Near(state.offset, 0.0f));
    CHECK(!scroll::Page(state, -1));
}

TEST(scroll_home_and_end_move_to_the_ends)
{
    ScrollState state;
    scroll::SetSizes(state, 100.0f, 1000.0f);
    CHECK(scroll::End(state));
    CHECK(Near(state.offset, 900.0f));
    CHECK(!scroll::End(state));

    CHECK(scroll::Home(state));
    CHECK(Near(state.offset, 0.0f));
    CHECK(!scroll::Home(state));
}

TEST(scroll_wheel_notch_is_three_lines_of_40_dip)
{
    // Wheel up (positive) moves the content down, so the offset falls: one notch of three 40 DIP lines is -120.
    CHECK(Near(scroll::WheelDelta(120, 3u, 40.0f), -120.0f));
    // Wheel down (negative) is the opposite.
    CHECK(Near(scroll::WheelDelta(-120, 3u, 40.0f), 120.0f));
    CHECK(Near(scroll::WheelDelta(240, 3u, 40.0f), -240.0f));
    // A part of a notch, as a touchpad sends it, is a part of the lines.
    CHECK(Near(scroll::WheelDelta(30, 3u, 40.0f), -30.0f));
    CHECK(Near(scroll::WheelDelta(0, 3u, 40.0f), 0.0f));
    // Zero lines per notch scrolls nothing.
    CHECK(Near(scroll::WheelDelta(120, 0u, 40.0f), 0.0f));
}

TEST(scroll_wheel_delta_moves_the_offset_and_stops_at_the_ends)
{
    ScrollState state;
    scroll::SetSizes(state, 100.0f, 1000.0f);
    CHECK(scroll::ScrollBy(state, scroll::WheelDelta(-120, 3u, 40.0f)));  // wheel down: content moves up by 120
    CHECK(Near(state.offset, 120.0f));
    CHECK(scroll::ScrollBy(state, scroll::WheelDelta(120, 3u, 40.0f)));  // wheel up: back to the top
    CHECK(Near(state.offset, 0.0f));
    CHECK(!scroll::ScrollBy(state, scroll::WheelDelta(120, 3u, 40.0f)));  // already at the top
}

TEST(scroll_to_revealed_item_above_scrolls_up_to_its_top)
{
    ScrollState state{100.0f, 1000.0f, 500.0f};
    CHECK(scroll::ScrollToRevealed(state, 200.0f, 230.0f));
    CHECK(Near(state.offset, 200.0f));
}

TEST(scroll_to_revealed_item_below_scrolls_down_to_its_bottom)
{
    ScrollState state{100.0f, 1000.0f, 0.0f};
    CHECK(scroll::ScrollToRevealed(state, 250.0f, 280.0f));
    CHECK(Near(state.offset, 180.0f));  // the bottom of the item at the bottom of the viewport
}

TEST(scroll_to_revealed_visible_item_does_not_move)
{
    ScrollState state{100.0f, 1000.0f, 100.0f};
    CHECK(!scroll::ScrollToRevealed(state, 120.0f, 150.0f));
    CHECK(Near(state.offset, 100.0f));
    // An item whose bottom touches the bottom edge of the viewport is still visible.
    CHECK(!scroll::ScrollToRevealed(state, 150.0f, 200.0f));
    CHECK(Near(state.offset, 100.0f));
}

TEST(scroll_to_revealed_taller_item_aligns_its_top)
{
    // 250 DIP tall in a 100 DIP viewport: the top is shown.
    ScrollState state{100.0f, 1000.0f, 0.0f};
    CHECK(scroll::ScrollToRevealed(state, 150.0f, 400.0f));
    CHECK(Near(state.offset, 150.0f));

    // The middle of the item is showing: the top is still aligned.
    state.offset = 300.0f;
    CHECK(scroll::ScrollToRevealed(state, 150.0f, 400.0f));
    CHECK(Near(state.offset, 150.0f));
    CHECK(!scroll::ScrollToRevealed(state, 150.0f, 400.0f));
}

TEST(scroll_to_revealed_last_item_stops_at_the_maximum_offset)
{
    ScrollState state{100.0f, 1000.0f, 0.0f};
    CHECK(scroll::ScrollToRevealed(state, 950.0f, 1000.0f));
    CHECK(Near(state.offset, 900.0f));  // the maximum offset, 1000 - 100
}

TEST(scroll_fraction_is_the_share_of_the_maximum_offset)
{
    ScrollState state{100.0f, 1000.0f, 0.0f};
    CHECK(Near(scroll::Fraction(state), 0.0f));
    state.offset = 450.0f;
    CHECK(Near(scroll::Fraction(state), 0.5f));
    state.offset = 900.0f;
    CHECK(Near(scroll::Fraction(state), 1.0f));

    ScrollState fits{300.0f, 120.0f, 0.0f};
    CHECK(Near(scroll::Fraction(fits), 0.0f));
}

TEST(scroll_set_sizes_clamps_the_offset_to_the_new_range)
{
    ScrollState state{100.0f, 1000.0f, 900.0f};
    scroll::SetSizes(state, 100.0f, 500.0f);
    CHECK(Near(state.offset, 400.0f));

    scroll::SetSizes(state, 600.0f, 500.0f);  // the content fits now
    CHECK(Near(state.offset, 0.0f));
}
