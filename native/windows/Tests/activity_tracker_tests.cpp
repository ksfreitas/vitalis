// Activity tracker tests: lock, display off and suspend each pause the monitor,
// and it resumes only when none of the three reasons is still active.
#include "TestHarness.h"

#include "Platform/ActivityTracker.h"

#include <algorithm>
#include <array>
#include <cstddef>

using vitalis::ActivityTracker;

namespace {

// Setters indexed by reason, so the permutation test can drive every order.
using Setter = bool (ActivityTracker::*)(bool);
constexpr std::array<Setter, 3> kSetters = {
    &ActivityTracker::setLocked,
    &ActivityTracker::setDisplayOff,
    &ActivityTracker::setSuspended,
};

}  // namespace

TEST(activity_tracker_starts_active)
{
    ActivityTracker tracker;
    CHECK(!tracker.paused());
}

TEST(activity_tracker_lock_pauses_and_unlock_resumes)
{
    ActivityTracker tracker;
    CHECK(tracker.setLocked(true));
    CHECK(tracker.paused());
    CHECK(tracker.setLocked(false));
    CHECK(!tracker.paused());
}

TEST(activity_tracker_display_off_pauses_and_display_on_resumes)
{
    ActivityTracker tracker;
    CHECK(tracker.setDisplayOff(true));
    CHECK(tracker.paused());
    CHECK(tracker.setDisplayOff(false));
    CHECK(!tracker.paused());
}

TEST(activity_tracker_suspend_pauses_and_resume_resumes)
{
    ActivityTracker tracker;
    CHECK(tracker.setSuspended(true));
    CHECK(tracker.paused());
    CHECK(tracker.setSuspended(false));
    CHECK(!tracker.paused());
}

TEST(activity_tracker_repeated_events_are_idempotent)
{
    ActivityTracker tracker;

    CHECK(tracker.setLocked(true));
    CHECK(!tracker.setLocked(true));
    CHECK(!tracker.setLocked(true));
    CHECK(tracker.paused());
    CHECK(tracker.setLocked(false));
    CHECK(!tracker.setLocked(false));
    CHECK(!tracker.paused());

    CHECK(tracker.setDisplayOff(true));
    CHECK(!tracker.setDisplayOff(true));
    CHECK(tracker.setDisplayOff(false));
    CHECK(!tracker.setDisplayOff(false));
    CHECK(!tracker.paused());

    CHECK(tracker.setSuspended(true));
    CHECK(!tracker.setSuspended(true));
    CHECK(tracker.setSuspended(false));
    CHECK(!tracker.setSuspended(false));
    CHECK(!tracker.paused());
}

TEST(activity_tracker_resume_after_suspend_while_locked_stays_paused)
{
    ActivityTracker tracker;
    CHECK(tracker.setLocked(true));
    CHECK(!tracker.setSuspended(true));
    CHECK(!tracker.setSuspended(false));
    CHECK(tracker.paused());
    CHECK(tracker.setLocked(false));
    CHECK(!tracker.paused());
}

TEST(activity_tracker_unlock_while_display_off_stays_paused)
{
    ActivityTracker tracker;
    CHECK(tracker.setDisplayOff(true));
    CHECK(!tracker.setLocked(true));
    CHECK(!tracker.setLocked(false));
    CHECK(tracker.paused());
    CHECK(tracker.setDisplayOff(false));
    CHECK(!tracker.paused());
}

TEST(activity_tracker_display_on_while_locked_stays_paused)
{
    ActivityTracker tracker;
    CHECK(tracker.setLocked(true));
    CHECK(!tracker.setDisplayOff(true));
    CHECK(!tracker.setDisplayOff(false));
    CHECK(tracker.paused());
    CHECK(tracker.setLocked(false));
    CHECK(!tracker.paused());
}

TEST(activity_tracker_clearing_an_inactive_reason_changes_nothing)
{
    ActivityTracker tracker;
    CHECK(tracker.setSuspended(true));
    CHECK(!tracker.setLocked(false));
    CHECK(!tracker.setDisplayOff(false));
    CHECK(tracker.paused());
    CHECK(tracker.setSuspended(false));
    CHECK(!tracker.paused());
}

TEST(activity_tracker_every_order_of_pause_and_resume_is_correct)
{
    std::array<std::size_t, 3> pauseOrder = {0, 1, 2};
    do {
        std::array<std::size_t, 3> resumeOrder = {0, 1, 2};
        do {
            ActivityTracker tracker;

            // Only the first pause reason is a transition; the others add no change.
            for (std::size_t step = 0; step < 3; ++step) {
                const bool changed = (tracker.*kSetters[pauseOrder[step]])(true);
                CHECK_EQ(changed, step == 0);
                CHECK(tracker.paused());
            }

            // Still paused until the last reason clears, which is the only transition.
            for (std::size_t step = 0; step < 3; ++step) {
                const bool changed = (tracker.*kSetters[resumeOrder[step]])(false);
                CHECK_EQ(changed, step == 2);
                CHECK_EQ(tracker.paused(), step < 2);
            }
        } while (std::next_permutation(resumeOrder.begin(), resumeOrder.end()));
    } while (std::next_permutation(pauseOrder.begin(), pauseOrder.end()));
}
