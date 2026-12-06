#pragma once
// Pause bookkeeping for the resident process (FR-030, Decision 10). Session lock,
// display off and system suspend each pause the clock. The clock resumes only
// when none of the three reasons is still active. Pure logic: no OS calls and
// no UI, so the state machine is tested with plain calls.

namespace vitalis {

class ActivityTracker {
public:
    // Each setter records one reason. It returns true only when the paused state
    // changed, so a repeated event is a no-op for the caller.
    bool setLocked(bool locked);
    bool setDisplayOff(bool displayOff);
    bool setSuspended(bool suspended);

    // True while at least one reason is active.
    bool paused() const;

private:
    bool locked_ = false;
    bool displayOff_ = false;
    bool suspended_ = false;
};

}  // namespace vitalis
