// Panel fade tests: the opacity fade of a panel that opens or closes. The fade changes opacity only, so these tests need no
// window. Time is passed in as milliseconds, so these tests run no timer.
#include "TestHarness.h"

#include "Platform/PanelFade.h"

#include <cstdint>

using vitalis::PanelFade;

namespace {

// Fade in runs from 0 to 255 in 150 ms. Fade out runs from the current opacity to 0 in 100 ms when it starts at 255.
constexpr std::int64_t kInRunMs = 150;
constexpr std::int64_t kOutRunMs = 100;

}  // namespace

TEST(panel_fade_is_idle_until_started)
{
    PanelFade fade;
    CHECK(!fade.Active());
    CHECK_EQ(static_cast<int>(fade.Alpha(0)), 255);
}

// Fade in is linear from 0 to 255 over 150 ms. Halfway through the run the alpha is about 128. The bounds only allow for
// rounding.
TEST(panel_fade_fades_in_linearly_over_150_ms)
{
    PanelFade fade;
    fade.StartIn(1000);
    CHECK_EQ(static_cast<int>(fade.Alpha(1000)), 0);

    const int middle = static_cast<int>(fade.Alpha(1000 + 75));
    CHECK(middle >= 126 && middle <= 130);

    // One millisecond before the end the fade in is still running.
    CHECK(static_cast<int>(fade.Alpha(1000 + kInRunMs - 1)) < 255);
    CHECK(fade.Active());

    CHECK_EQ(static_cast<int>(fade.Alpha(1000 + kInRunMs)), 255);
    CHECK(!fade.Active());
}

// Fade out from idle starts at 255 and is linear over 100 ms. Halfway through the run the alpha is about 128.
TEST(panel_fade_fades_out_linearly_over_100_ms_from_idle)
{
    PanelFade fade;
    fade.StartOut(2000);
    CHECK_EQ(static_cast<int>(fade.Alpha(2000)), 255);

    const int middle = static_cast<int>(fade.Alpha(2000 + 50));
    CHECK(middle >= 126 && middle <= 130);

    CHECK_EQ(static_cast<int>(fade.Alpha(2000 + kOutRunMs)), 0);
    CHECK(!fade.Active());
}

// A fade out that follows a finished fade in starts at 255, not at any earlier opacity.
TEST(panel_fade_out_after_a_finished_fade_in_starts_at_255)
{
    PanelFade fade;
    fade.StartIn(0);
    CHECK_EQ(static_cast<int>(fade.Alpha(kInRunMs)), 255);

    fade.StartOut(500);
    CHECK_EQ(static_cast<int>(fade.Alpha(500)), 255);
}

// A fade out started at 75 ms of a fade in starts from the opacity reached then (about 128), so it lasts about half of
// 100 ms and ends at 125 ms.
TEST(panel_fade_out_started_halfway_through_a_fade_in)
{
    PanelFade fade;
    fade.StartIn(0);
    fade.StartOut(75);

    const int start = static_cast<int>(fade.Alpha(75));
    CHECK(start >= 126 && start <= 130);

    // From 75 to 124 ms the opacity never rises.
    int previous = start;
    for (std::int64_t now = 76; now <= 124; ++now) {
        const int alpha = static_cast<int>(fade.Alpha(now));
        CHECK(alpha <= previous);
        previous = alpha;
    }

    // One millisecond before the end the fade out is still running.
    CHECK(previous > 0);
    CHECK(fade.Active());

    CHECK_EQ(static_cast<int>(fade.Alpha(125)), 0);
    CHECK(!fade.Active());
}

// Every millisecond of a fade out is no higher than the one before, and every millisecond of a fade in is no lower.
TEST(panel_fade_out_never_rises_and_fade_in_never_falls)
{
    PanelFade fadeOut;
    fadeOut.StartOut(0);
    int previousOut = static_cast<int>(fadeOut.Alpha(0));
    for (std::int64_t now = 1; now <= kOutRunMs; ++now) {
        const int alpha = static_cast<int>(fadeOut.Alpha(now));
        CHECK(alpha <= previousOut);
        previousOut = alpha;
    }
    CHECK_EQ(previousOut, 0);

    PanelFade fadeIn;
    fadeIn.StartIn(0);
    int previousIn = static_cast<int>(fadeIn.Alpha(0));
    for (std::int64_t now = 1; now <= kInRunMs; ++now) {
        const int alpha = static_cast<int>(fadeIn.Alpha(now));
        CHECK(alpha >= previousIn);
        previousIn = alpha;
    }
    CHECK_EQ(previousIn, 255);
}

// Times before the start clamp to the starting opacity, and times long after the end clamp to the end opacity.
TEST(panel_fade_times_outside_the_run_clamp)
{
    PanelFade fadeIn;
    fadeIn.StartIn(1000);
    CHECK_EQ(static_cast<int>(fadeIn.Alpha(500)), 0);
    CHECK_EQ(static_cast<int>(fadeIn.Alpha(1000 + 5000)), 255);
    CHECK(!fadeIn.Active());

    PanelFade fadeOut;
    fadeOut.StartOut(1000);
    CHECK_EQ(static_cast<int>(fadeOut.Alpha(500)), 255);
    CHECK_EQ(static_cast<int>(fadeOut.Alpha(1000 + 5000)), 0);
    CHECK(!fadeOut.Active());
}

// After a finished fade out the opacity stays at 0 and the fade stays inactive.
TEST(panel_fade_out_stays_zero_after_it_finishes)
{
    PanelFade fade;
    fade.StartOut(0);
    CHECK_EQ(static_cast<int>(fade.Alpha(kOutRunMs)), 0);
    CHECK(!fade.Active());

    CHECK_EQ(static_cast<int>(fade.Alpha(kOutRunMs + 100)), 0);
    CHECK_EQ(static_cast<int>(fade.Alpha(kOutRunMs + 1000)), 0);
    CHECK(!fade.Active());
}
