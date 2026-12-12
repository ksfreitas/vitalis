// Widget animation tests: the fade of the taskbar widget while auto-hide hides or shows the taskbar (architecture
// Decision 6, Path B). The widget fades in opacity only and never moves, so every offset here is zero. Time is passed in
// as milliseconds, so these tests run no timer and need no window.
#include "TestHarness.h"

#include "Platform/WidgetAnimation.h"

#include <cstdint>

using vitalis::AnimationDirection;
using vitalis::AnimationSample;
using vitalis::WidgetAnimation;

namespace {

// The owner's decision of 2026-12-11: hide fades out in 100 ms; show fades in over 100 ms once the taskbar is fully
// shown and stable. No movement.
constexpr std::int64_t kHideRunMs = 100;
constexpr std::int64_t kShowRunMs = 100;

}  // namespace

TEST(widget_animation_is_idle_until_started)
{
    WidgetAnimation animation;
    CHECK(!animation.Active());
}

// Hide fades linearly from shown to hidden in 100 ms. Halfway through the run the alpha is about half of 255.
TEST(widget_animation_hide_fades_out_linearly_in_100_ms)
{
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Hide, 1000);

    const AnimationSample start = animation.Sample(1000);
    CHECK_EQ(start.offsetX, 0);
    CHECK_EQ(start.offsetY, 0);
    CHECK_EQ(static_cast<int>(start.alpha), 255);
    CHECK(!start.done);

    // Half the time has passed: the alpha is 128 (127.5 rounded up). The bounds only allow for rounding.
    const AnimationSample middle = animation.Sample(1000 + 50);
    CHECK(static_cast<int>(middle.alpha) >= 126 && static_cast<int>(middle.alpha) <= 130);
    CHECK(!middle.done);

    const AnimationSample end = animation.Sample(1000 + kHideRunMs);
    CHECK_EQ(end.offsetX, 0);
    CHECK_EQ(end.offsetY, 0);
    CHECK_EQ(static_cast<int>(end.alpha), 0);
    CHECK(end.done);
}

// Show fades linearly from hidden to shown in 100 ms. Halfway through the run the alpha is about half of 255.
TEST(widget_animation_show_fades_in_linearly_over_100_ms)
{
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Show, 1000);

    const AnimationSample start = animation.Sample(1000);
    CHECK_EQ(static_cast<int>(start.alpha), 0);
    CHECK(!start.done);

    // Half the time has passed: the alpha is 128 again. The bounds only allow for rounding.
    const AnimationSample middle = animation.Sample(1000 + 50);
    CHECK(static_cast<int>(middle.alpha) >= 126 && static_cast<int>(middle.alpha) <= 130);
    CHECK(!middle.done);

    const AnimationSample end = animation.Sample(1000 + kShowRunMs);
    CHECK_EQ(end.offsetX, 0);
    CHECK_EQ(end.offsetY, 0);
    CHECK_EQ(static_cast<int>(end.alpha), 255);
    CHECK(end.done);
}

// The widget never moves: every sample of a hide and of a show has zero offsets.
TEST(widget_animation_offsets_are_zero_at_every_instant)
{
    WidgetAnimation hide;
    hide.Start(AnimationDirection::Hide, 0);
    for (std::int64_t now = 0; now <= kHideRunMs; ++now) {
        const AnimationSample sample = hide.Sample(now);
        CHECK_EQ(sample.offsetX, 0);
        CHECK_EQ(sample.offsetY, 0);
    }

    WidgetAnimation show;
    show.Start(AnimationDirection::Show, 0);
    for (std::int64_t now = 0; now <= kShowRunMs; ++now) {
        const AnimationSample sample = show.Sample(now);
        CHECK_EQ(sample.offsetX, 0);
        CHECK_EQ(sample.offsetY, 0);
    }
}

TEST(widget_animation_progress_clamps_outside_the_run)
{
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Hide, 1000);

    // Before the start the progress clamps to zero: the widget is still shown and the run is not finished.
    const AnimationSample early = animation.Sample(500);
    CHECK_EQ(static_cast<int>(early.alpha), 255);
    CHECK(!early.done);

    // Long after the end the progress clamps to one: the widget is hidden and the run is done.
    const AnimationSample late = animation.Sample(1000 + 5000);
    CHECK_EQ(static_cast<int>(late.alpha), 0);
    CHECK(late.done);
}

// A show with a delay of 150 ms keeps the hidden alpha, with an active and unfinished run, until the delay has passed.
// Then it fades in over 100 ms from that instant.
TEST(widget_animation_show_with_delay_waits_before_it_fades_in)
{
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Show, 1000, 150);

    const AnimationSample early = animation.Sample(1000);
    CHECK_EQ(static_cast<int>(early.alpha), 0);
    CHECK(!early.done);
    CHECK(animation.Active());

    const AnimationSample beforeStart = animation.Sample(1149);
    CHECK_EQ(static_cast<int>(beforeStart.alpha), 0);
    CHECK(!beforeStart.done);
    CHECK(animation.Active());

    // 50 ms into the 100 ms fade: the alpha is 128.
    const AnimationSample middle = animation.Sample(1200);
    CHECK(static_cast<int>(middle.alpha) >= 126 && static_cast<int>(middle.alpha) <= 130);
    CHECK(!middle.done);

    const AnimationSample end = animation.Sample(1250);
    CHECK_EQ(static_cast<int>(end.alpha), 255);
    CHECK(end.done);
    CHECK(!animation.Active());
}

TEST(widget_animation_alpha_fades_out_while_hiding)
{
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Hide, 0);
    CHECK_EQ(static_cast<int>(animation.Sample(0).alpha), 255);

    // From 255 the alpha never rises while hiding, and it ends at 0.
    int previous = 255;
    for (std::int64_t now = 1; now <= kHideRunMs; ++now) {
        const int alpha = static_cast<int>(animation.Sample(now).alpha);
        CHECK(alpha <= previous);
        previous = alpha;
    }
    CHECK_EQ(previous, 0);
}

TEST(widget_animation_alpha_rises_while_showing)
{
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Show, 0);
    CHECK_EQ(static_cast<int>(animation.Sample(0).alpha), 0);

    // From 0 the alpha never falls while showing, and it ends at 255.
    int previous = 0;
    for (std::int64_t now = 1; now <= kShowRunMs; ++now) {
        const int alpha = static_cast<int>(animation.Sample(now).alpha);
        CHECK(alpha >= previous);
        previous = alpha;
    }
    CHECK_EQ(previous, 255);
}

TEST(widget_animation_reverse_continues_from_the_current_progress)
{
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Hide, 0);
    const AnimationSample before = animation.Sample(83);
    animation.Reverse(83);
    const AnimationSample after = animation.Sample(83);

    // No jump: the sample at the reversal time is the same one that was on screen just before it.
    CHECK_EQ(static_cast<int>(after.alpha), static_cast<int>(before.alpha));
    CHECK(!after.done);
    CHECK(animation.Active());
}

TEST(widget_animation_reverse_takes_only_the_time_needed_to_return)
{
    // At 83 ms the hide is 83 percent through, so the return covers 83 percent of the 100 ms show: 83 ms, not the
    // full 100 ms again.
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Hide, 0);
    animation.Reverse(83);

    CHECK(!animation.Sample(83 + 82).done);

    const AnimationSample shown = animation.Sample(83 + 83);
    CHECK(shown.done);
    CHECK_EQ(static_cast<int>(shown.alpha), 255);
    CHECK(!animation.Active());
}

// A hide that is 40 percent done (alpha 153) turns into a show. The return runs at the full 100 ms pace for the 40
// percent left: 40 ms, with no jump at the reversal.
TEST(widget_animation_reverse_mid_hide_returns_in_the_distance_left)
{
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Hide, 1000);
    const AnimationSample before = animation.Sample(1040);
    CHECK(static_cast<int>(before.alpha) >= 151 && static_cast<int>(before.alpha) <= 155);

    animation.Reverse(1040);
    const AnimationSample after = animation.Sample(1040);
    CHECK(static_cast<int>(after.alpha) >= 151 && static_cast<int>(after.alpha) <= 155);
    CHECK(!after.done);

    CHECK(!animation.Sample(1079).done);
    const AnimationSample shown = animation.Sample(1080);
    CHECK_EQ(static_cast<int>(shown.alpha), 255);
    CHECK(shown.done);
    CHECK(!animation.Active());
}

// A show that is half done (alpha 128) turns into a hide. The return runs at the 100 ms pace for the half left: 50 ms.
TEST(widget_animation_reverse_mid_show_returns_in_the_distance_left)
{
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Show, 1000);
    const AnimationSample before = animation.Sample(1050);
    CHECK(static_cast<int>(before.alpha) >= 126 && static_cast<int>(before.alpha) <= 130);

    animation.Reverse(1050);
    const AnimationSample after = animation.Sample(1050);
    CHECK(static_cast<int>(after.alpha) >= 126 && static_cast<int>(after.alpha) <= 130);
    CHECK(!after.done);

    CHECK(!animation.Sample(1099).done);
    const AnimationSample hidden = animation.Sample(1100);
    CHECK_EQ(static_cast<int>(hidden.alpha), 0);
    CHECK(hidden.done);
    CHECK(!animation.Active());
}

// A show that is reversed during its delay has no distance left: the widget is still hidden, so the return ends at once.
TEST(widget_animation_reverse_during_a_show_delay_is_done_at_once)
{
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Show, 1000, 150);
    animation.Reverse(1100);

    const AnimationSample sample = animation.Sample(1100);
    CHECK_EQ(static_cast<int>(sample.alpha), 0);
    CHECK(sample.done);
    CHECK(!animation.Active());
}

TEST(widget_animation_finished_run_reports_done_and_is_not_active)
{
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Hide, 0);
    CHECK(animation.Active());

    CHECK(!animation.Sample(kHideRunMs - 1).done);
    CHECK(animation.Active());

    CHECK(animation.Sample(kHideRunMs).done);
    CHECK(!animation.Active());
}

TEST(widget_animation_reverse_does_nothing_after_the_run_is_done)
{
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Hide, 0);
    CHECK(animation.Sample(kHideRunMs).done);

    // The run is over, so there is nothing to turn around: the widget stays hidden.
    animation.Reverse(300);
    const AnimationSample rest = animation.Sample(300);
    CHECK(rest.done);
    CHECK_EQ(static_cast<int>(rest.alpha), 0);
    CHECK(!animation.Active());
}
