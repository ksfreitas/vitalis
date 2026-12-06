#include "ActivityTracker.h"

namespace vitalis {

bool ActivityTracker::setLocked(bool locked)
{
    const bool before = paused();
    locked_ = locked;
    return paused() != before;
}

bool ActivityTracker::setDisplayOff(bool displayOff)
{
    const bool before = paused();
    displayOff_ = displayOff;
    return paused() != before;
}

bool ActivityTracker::setSuspended(bool suspended)
{
    const bool before = paused();
    suspended_ = suspended;
    return paused() != before;
}

bool ActivityTracker::paused() const
{
    return locked_ || displayOff_ || suspended_;
}

}  // namespace vitalis
