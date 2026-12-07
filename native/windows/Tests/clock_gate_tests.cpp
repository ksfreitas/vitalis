// Clock gate tests: the raw Windows values that pause or resume the clock, and the decision table
// they produce in ActivityTracker. The mapping of each raw value is covered here, through the helpers in
// ClockGate.h. The glue that PowerEvents (Vitalis/Host/PowerEvents.cpp) keeps for display, lock and suspend
// is not run by these tests: a wrong setter or reason there is only caught on a machine.
#include "TestHarness.h"

#include "Platform/ActivityTracker.h"
#include "Platform/ClockGate.h"

#include <cstdint>
#include <optional>

using vitalis::ActivityTracker;
using vitalis::DisplayOffForStatus;
using vitalis::LockedForSessionEvent;
using vitalis::SuspendedForPowerEvent;

namespace {

// Raw values as Windows reports them. WTS_SESSION_* from wtsapi32.h, PBT_* from winuser.h.
constexpr std::uint32_t kWtsConsoleConnect = 1;
constexpr std::uint32_t kWtsConsoleDisconnect = 2;
constexpr std::uint32_t kWtsRemoteConnect = 3;
constexpr std::uint32_t kWtsRemoteDisconnect = 4;
constexpr std::uint32_t kWtsSessionLogon = 5;
constexpr std::uint32_t kWtsSessionLogoff = 6;
constexpr std::uint32_t kWtsSessionLock = 7;
constexpr std::uint32_t kWtsSessionUnlock = 8;
constexpr std::uint32_t kWtsSessionRemoteControl = 9;

constexpr std::uint32_t kPbtApmSuspend = 4;
constexpr std::uint32_t kPbtApmResumeSuspend = 7;
constexpr std::uint32_t kPbtApmResumeAutomatic = 18;
constexpr std::uint32_t kPbtPowerSettingChange = 0x8013;

// GUID_SESSION_DISPLAY_STATUS values: 0 off, 1 on, 2 dimmed.
constexpr std::uint32_t kDisplayOff = 0;
constexpr std::uint32_t kDisplayOn = 1;
constexpr std::uint32_t kDisplayDimmed = 2;

// Each helper feeds one raw value the way PowerEvents does and returns true when the paused state changed.
bool applyDisplay(ActivityTracker& tracker, std::uint32_t status)
{
    const std::optional<bool> off = DisplayOffForStatus(status);
    return off.has_value() && tracker.setDisplayOff(*off);
}

bool applyLock(ActivityTracker& tracker, std::uint32_t wtsEvent)
{
    const std::optional<bool> locked = LockedForSessionEvent(wtsEvent);
    return locked.has_value() && tracker.setLocked(*locked);
}

bool applySuspend(ActivityTracker& tracker, std::uint32_t pbt)
{
    const std::optional<bool> suspended = SuspendedForPowerEvent(pbt);
    return suspended.has_value() && tracker.setSuspended(*suspended);
}

}  // namespace

TEST(clock_gate_display_status_0_is_off)
{
    const std::optional<bool> off = DisplayOffForStatus(kDisplayOff);
    CHECK(off.has_value());
    CHECK(off.has_value() && *off);
}

TEST(clock_gate_display_status_1_is_on)
{
    const std::optional<bool> off = DisplayOffForStatus(kDisplayOn);
    CHECK(off.has_value());
    CHECK(off.has_value() && !*off);
}

TEST(clock_gate_display_status_2_dimmed_is_on)
{
    // A dimmed screen is still a running machine: the clock keeps running until the screen is off.
    const std::optional<bool> off = DisplayOffForStatus(kDisplayDimmed);
    CHECK(off.has_value());
    CHECK(off.has_value() && !*off);
}

TEST(clock_gate_unknown_display_status_is_ignored)
{
    CHECK(!DisplayOffForStatus(3).has_value());
    CHECK(!DisplayOffForStatus(0x0FFFFFFF).has_value());
    CHECK(!DisplayOffForStatus(0xFFFFFFFF).has_value());
}

TEST(clock_gate_session_lock_and_unlock_codes)
{
    const std::optional<bool> locked = LockedForSessionEvent(kWtsSessionLock);
    CHECK(locked.has_value());
    CHECK(locked.has_value() && *locked);

    const std::optional<bool> unlocked = LockedForSessionEvent(kWtsSessionUnlock);
    CHECK(unlocked.has_value());
    CHECK(unlocked.has_value() && !*unlocked);
}

TEST(clock_gate_logon_logoff_and_connect_events_are_not_lock_state)
{
    // Logoff and remote disconnect must not read as a lock: the clock would pause on a session that is open.
    CHECK(!LockedForSessionEvent(kWtsConsoleConnect).has_value());
    CHECK(!LockedForSessionEvent(kWtsConsoleDisconnect).has_value());
    CHECK(!LockedForSessionEvent(kWtsRemoteConnect).has_value());
    CHECK(!LockedForSessionEvent(kWtsRemoteDisconnect).has_value());
    CHECK(!LockedForSessionEvent(kWtsSessionLogon).has_value());
    CHECK(!LockedForSessionEvent(kWtsSessionLogoff).has_value());
    CHECK(!LockedForSessionEvent(kWtsSessionRemoteControl).has_value());
    CHECK(!LockedForSessionEvent(0).has_value());
}

TEST(clock_gate_suspend_and_automatic_resume_codes)
{
    const std::optional<bool> suspended = SuspendedForPowerEvent(kPbtApmSuspend);
    CHECK(suspended.has_value());
    CHECK(suspended.has_value() && *suspended);

    const std::optional<bool> resumed = SuspendedForPowerEvent(kPbtApmResumeAutomatic);
    CHECK(resumed.has_value());
    CHECK(resumed.has_value() && !*resumed);

    // A user-initiated resume is followed by the automatic one; the other codes change nothing.
    CHECK(!SuspendedForPowerEvent(kPbtApmResumeSuspend).has_value());
    CHECK(!SuspendedForPowerEvent(kPbtPowerSettingChange).has_value());
    CHECK(!SuspendedForPowerEvent(0).has_value());
}

TEST(clock_gate_startup_is_running_until_a_notification)
{
    ActivityTracker tracker;
    CHECK(!tracker.paused());
    // The first display-on notification is not a change: the clock was already running.
    CHECK(!applyDisplay(tracker, kDisplayOn));
    CHECK(!tracker.paused());
}

TEST(clock_gate_dimmed_display_keeps_clock_running)
{
    ActivityTracker tracker;
    CHECK(!applyDisplay(tracker, kDisplayDimmed));
    CHECK(!tracker.paused());

    // Off pauses; dimmed then resumes, because the machine is on again.
    CHECK(applyDisplay(tracker, kDisplayOff));
    CHECK(tracker.paused());
    CHECK(applyDisplay(tracker, kDisplayDimmed));
    CHECK(!tracker.paused());
}

TEST(clock_gate_display_off_pauses_and_display_on_resumes_by_raw_code)
{
    ActivityTracker tracker;
    CHECK(applyDisplay(tracker, kDisplayOff));
    CHECK(tracker.paused());
    CHECK(applyDisplay(tracker, kDisplayOn));
    CHECK(!tracker.paused());
}

TEST(clock_gate_initial_display_off_pauses_like_a_later_one)
{
    // The initial value that RegisterPowerSettingNotification delivers goes through the same path as later values.
    ActivityTracker tracker;
    CHECK(applyDisplay(tracker, kDisplayOff));
    CHECK(tracker.paused());
    CHECK(!applyDisplay(tracker, kDisplayOff));
    CHECK(tracker.paused());
}

TEST(clock_gate_lock_with_display_on_pauses_and_unlock_resumes)
{
    ActivityTracker tracker;
    CHECK(applyLock(tracker, kWtsSessionLock));
    CHECK(tracker.paused());
    CHECK(!applyDisplay(tracker, kDisplayOn));
    CHECK(tracker.paused());
    CHECK(applyLock(tracker, kWtsSessionUnlock));
    CHECK(!tracker.paused());
}

TEST(clock_gate_unlock_with_display_off_stays_paused)
{
    ActivityTracker tracker;
    CHECK(applyDisplay(tracker, kDisplayOff));
    CHECK(!applyLock(tracker, kWtsSessionLock));
    CHECK(!applyLock(tracker, kWtsSessionUnlock));
    CHECK(tracker.paused());
    CHECK(applyDisplay(tracker, kDisplayOn));
    CHECK(!tracker.paused());
}

TEST(clock_gate_suspend_holds_until_automatic_resume_even_with_display_on)
{
    ActivityTracker tracker;
    CHECK(applySuspend(tracker, kPbtApmSuspend));
    CHECK(tracker.paused());
    CHECK(!applyDisplay(tracker, kDisplayOn));
    CHECK(tracker.paused());
    CHECK(applySuspend(tracker, kPbtApmResumeAutomatic));
    CHECK(!tracker.paused());
}

TEST(clock_gate_resume_without_suspend_changes_nothing)
{
    ActivityTracker tracker;
    CHECK(!applySuspend(tracker, kPbtApmResumeAutomatic));
    CHECK(!tracker.paused());
}

TEST(clock_gate_logoff_does_not_pause)
{
    ActivityTracker tracker;
    CHECK(!applyLock(tracker, kWtsSessionLogoff));
    CHECK(!applyLock(tracker, kWtsRemoteDisconnect));
    CHECK(!tracker.paused());
}
