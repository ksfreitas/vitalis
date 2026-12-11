// Widget animation tests: the slide and fade of the taskbar widget while auto-hide hides or shows the taskbar
// (design/vitalis-design-system/components/TaskbarWidget/README.md, "Hide and fade"; architecture Decision 6,
// Path B). Time is passed in as milliseconds, so these tests run no timer and need no window.
#include "TestHarness.h"

#include "Platform/WidgetAnimation.h"

#include <cstdint>

using vitalis::AnimationDirection;
using vitalis::AnimationSample;
using vitalis::TaskbarEdge;
using vitalis::WidgetAnimation;

namespace {

// One run of the contract: 167 ms from shown to hidden, or back.
constexpr std::int64_t kRunMs = 167;

// A round taskbar thickness keeps the expected offsets easy to read.
constexpr int kThickness = 100;

// Every edge, for the tests that must hold on all four.
constexpr TaskbarEdge kEdges[] = {TaskbarEdge::Bottom, TaskbarEdge::Top, TaskbarEdge::Left, TaskbarEdge::Right};

// Starts a hide at time zero and returns the sample at the end of the run.
AnimationSample hideToEnd(TaskbarEdge edge)
{
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Hide, 0, kThickness, edge);
    return animation.Sample(kRunMs);
}

// Starts a show at time zero and returns the sample at time zero, which is the hidden position.
AnimationSample showFromStart(TaskbarEdge edge)
{
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Show, 0, kThickness, edge);
    return animation.Sample(0);
}

// Starts a show at time zero and returns the sample at the end of the run, which is the shown position.
AnimationSample showToEnd(TaskbarEdge edge)
{
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Show, 0, kThickness, edge);
    return animation.Sample(kRunMs);
}

}  // namespace

TEST(widget_animation_is_idle_until_started)
{
    WidgetAnimation animation;
    CHECK(!animation.Active());
}

TEST(widget_animation_progress_runs_over_167_ms_with_ease_out)
{
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Hide, 1000, kThickness, TaskbarEdge::Bottom);

    const AnimationSample start = animation.Sample(1000);
    CHECK_EQ(start.offsetY, 0);
    CHECK(!start.done);

    // Half the time has passed. The cubic ease-out is already past half the slide; a linear curve would give 50.
    // The exact value is 87 (87.27 rounded); the bounds only allow for rounding.
    const AnimationSample middle = animation.Sample(1000 + 83);
    CHECK(middle.offsetY >= 86 && middle.offsetY <= 88);
    CHECK(!middle.done);

    const AnimationSample end = animation.Sample(1000 + kRunMs);
    CHECK_EQ(end.offsetY, kThickness);
    CHECK(end.done);
}

TEST(widget_animation_progress_clamps_outside_the_run)
{
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Hide, 1000, kThickness, TaskbarEdge::Bottom);

    // Before the start the progress clamps to zero: the widget is still shown and the run is not finished.
    const AnimationSample early = animation.Sample(500);
    CHECK_EQ(early.offsetY, 0);
    CHECK_EQ(static_cast<int>(early.alpha), 255);
    CHECK(!early.done);

    // Long after the end the progress clamps to one: the widget is hidden and the run is done.
    const AnimationSample late = animation.Sample(1000 + 5000);
    CHECK_EQ(late.offsetY, kThickness);
    CHECK_EQ(static_cast<int>(late.alpha), 0);
    CHECK(late.done);
}

TEST(widget_animation_hide_slides_the_thickness_toward_each_edge)
{
    // Hidden at the end: +y at the bottom, -y at the top, -x at the left and +x at the right.
    const AnimationSample bottom = hideToEnd(TaskbarEdge::Bottom);
    CHECK(bottom.done);
    CHECK_EQ(bottom.offsetX, 0);
    CHECK_EQ(bottom.offsetY, kThickness);

    const AnimationSample top = hideToEnd(TaskbarEdge::Top);
    CHECK(top.done);
    CHECK_EQ(top.offsetX, 0);
    CHECK_EQ(top.offsetY, -kThickness);

    const AnimationSample left = hideToEnd(TaskbarEdge::Left);
    CHECK(left.done);
    CHECK_EQ(left.offsetX, -kThickness);
    CHECK_EQ(left.offsetY, 0);

    const AnimationSample right = hideToEnd(TaskbarEdge::Right);
    CHECK(right.done);
    CHECK_EQ(right.offsetX, kThickness);
    CHECK_EQ(right.offsetY, 0);
}

TEST(widget_animation_show_starts_at_the_thickness_toward_each_edge)
{
    // A show starts at the hidden position: one thickness toward the edge, the same direction as a hide ends at.
    const AnimationSample bottom = showFromStart(TaskbarEdge::Bottom);
    CHECK_EQ(bottom.offsetX, 0);
    CHECK_EQ(bottom.offsetY, kThickness);

    const AnimationSample top = showFromStart(TaskbarEdge::Top);
    CHECK_EQ(top.offsetX, 0);
    CHECK_EQ(top.offsetY, -kThickness);

    const AnimationSample left = showFromStart(TaskbarEdge::Left);
    CHECK_EQ(left.offsetX, -kThickness);
    CHECK_EQ(left.offsetY, 0);

    const AnimationSample right = showFromStart(TaskbarEdge::Right);
    CHECK_EQ(right.offsetX, kThickness);
    CHECK_EQ(right.offsetY, 0);
}

TEST(widget_animation_show_ends_shown_with_zero_offset_on_each_edge)
{
    for (const TaskbarEdge edge : kEdges) {
        const AnimationSample shown = showToEnd(edge);
        CHECK(shown.done);
        CHECK_EQ(shown.offsetX, 0);
        CHECK_EQ(shown.offsetY, 0);
        CHECK_EQ(static_cast<int>(shown.alpha), 255);
    }
}

TEST(widget_animation_alpha_fades_out_while_hiding)
{
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Hide, 0, kThickness, TaskbarEdge::Bottom);
    CHECK_EQ(static_cast<int>(animation.Sample(0).alpha), 255);

    // From 255 the alpha never rises while hiding, and it ends at 0.
    int previous = 255;
    for (std::int64_t now = 1; now <= kRunMs; ++now) {
        const int alpha = static_cast<int>(animation.Sample(now).alpha);
        CHECK(alpha <= previous);
        previous = alpha;
    }
    CHECK_EQ(previous, 0);
}

TEST(widget_animation_alpha_rises_while_showing)
{
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Show, 0, kThickness, TaskbarEdge::Bottom);
    CHECK_EQ(static_cast<int>(animation.Sample(0).alpha), 0);

    // From 0 the alpha never falls while showing, and it ends at 255.
    int previous = 0;
    for (std::int64_t now = 1; now <= kRunMs; ++now) {
        const int alpha = static_cast<int>(animation.Sample(now).alpha);
        CHECK(alpha >= previous);
        previous = alpha;
    }
    CHECK_EQ(previous, 255);
}

TEST(widget_animation_reverse_continues_from_the_current_progress)
{
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Hide, 0, kThickness, TaskbarEdge::Bottom);
    const AnimationSample before = animation.Sample(83);
    animation.Reverse(83);
    const AnimationSample after = animation.Sample(83);

    // No jump: the sample at the reversal time is the same one that was on screen just before it.
    CHECK_EQ(after.offsetY, before.offsetY);
    CHECK_EQ(static_cast<int>(after.alpha), static_cast<int>(before.alpha));
    CHECK(!after.done);
    CHECK(animation.Active());
}

TEST(widget_animation_reverse_takes_only_the_time_needed_to_return)
{
    // At 83 ms the hide is about 87 percent through, so the return covers about 87 percent of the run:
    // about 146 ms, not the full 167 ms again.
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Hide, 0, kThickness, TaskbarEdge::Bottom);
    animation.Reverse(83);

    CHECK(!animation.Sample(83 + 120).done);

    const AnimationSample shown = animation.Sample(83 + 150);
    CHECK(shown.done);
    CHECK_EQ(shown.offsetY, 0);
    CHECK_EQ(static_cast<int>(shown.alpha), 255);
    CHECK(!animation.Active());
}

TEST(widget_animation_finished_run_reports_done_and_is_not_active)
{
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Hide, 0, kThickness, TaskbarEdge::Bottom);
    CHECK(animation.Active());

    CHECK(!animation.Sample(kRunMs - 1).done);
    CHECK(animation.Active());

    CHECK(animation.Sample(kRunMs).done);
    CHECK(!animation.Active());
}

TEST(widget_animation_reverse_does_nothing_after_the_run_is_done)
{
    WidgetAnimation animation;
    animation.Start(AnimationDirection::Hide, 0, kThickness, TaskbarEdge::Bottom);
    CHECK(animation.Sample(kRunMs).done);

    // The run is over, so there is nothing to turn around: the widget stays hidden.
    animation.Reverse(300);
    const AnimationSample rest = animation.Sample(300);
    CHECK(rest.done);
    CHECK_EQ(rest.offsetY, kThickness);
    CHECK_EQ(static_cast<int>(rest.alpha), 0);
    CHECK(!animation.Active());
}

// A second thickness (60) on every edge: the hidden offset is the thickness given to Start, in both directions, and the
// same object runs the hide and the show again with it.
TEST(widget_animation_second_thickness_gives_offsets_of_60_on_each_edge)
{
    constexpr int kSecondThickness = 60;
    struct EdgeOffsets {
        TaskbarEdge edge;
        int offsetX;
        int offsetY;
    };
    const EdgeOffsets cases[] = {
        {TaskbarEdge::Bottom, 0, 60},
        {TaskbarEdge::Top, 0, -60},
        {TaskbarEdge::Left, -60, 0},
        {TaskbarEdge::Right, 60, 0},
    };

    WidgetAnimation animation;
    for (const EdgeOffsets& c : cases) {
        // Hide: the run ends at the hidden offset, fully transparent.
        animation.Start(AnimationDirection::Hide, 0, kSecondThickness, c.edge);
        const AnimationSample hidden = animation.Sample(kRunMs);
        CHECK(hidden.done);
        CHECK_EQ(hidden.offsetX, c.offsetX);
        CHECK_EQ(hidden.offsetY, c.offsetY);
        CHECK_EQ(static_cast<int>(hidden.alpha), 0);

        // Show: the run starts at the hidden offset and ends at rest.
        animation.Start(AnimationDirection::Show, 1000, kSecondThickness, c.edge);
        const AnimationSample start = animation.Sample(1000);
        CHECK_EQ(start.offsetX, c.offsetX);
        CHECK_EQ(start.offsetY, c.offsetY);
        const AnimationSample shown = animation.Sample(1000 + kRunMs);
        CHECK(shown.done);
        CHECK_EQ(shown.offsetX, 0);
        CHECK_EQ(shown.offsetY, 0);
        CHECK_EQ(static_cast<int>(shown.alpha), 255);
    }
}
