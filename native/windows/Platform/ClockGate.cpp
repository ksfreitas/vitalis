#include "ClockGate.h"

namespace vitalis {
namespace {

// WTS_SESSION_LOCK and WTS_SESSION_UNLOCK from wtsapi32.h.
constexpr std::uint32_t kWtsSessionLock = 7;
constexpr std::uint32_t kWtsSessionUnlock = 8;

// GUID_SESSION_DISPLAY_STATUS values: 0 off, 1 on, 2 dimmed.
constexpr std::uint32_t kDisplayOff = 0;
constexpr std::uint32_t kDisplayOn = 1;
constexpr std::uint32_t kDisplayDimmed = 2;

// PBT_APMSUSPEND and PBT_APMRESUMEAUTOMATIC from winuser.h.
constexpr std::uint32_t kPbtApmSuspend = 4;
constexpr std::uint32_t kPbtApmResumeAutomatic = 18;

}  // namespace

std::optional<bool> LockedForSessionEvent(std::uint32_t wtsEvent)
{
    if (wtsEvent == kWtsSessionLock) {
        return true;
    }
    if (wtsEvent == kWtsSessionUnlock) {
        return false;
    }
    return std::nullopt;
}

std::optional<bool> DisplayOffForStatus(std::uint32_t status)
{
    if (status == kDisplayOff) {
        return true;
    }
    if (status == kDisplayOn || status == kDisplayDimmed) {
        return false;
    }
    return std::nullopt;
}

std::optional<bool> SuspendedForPowerEvent(std::uint32_t pbt)
{
    if (pbt == kPbtApmSuspend) {
        return true;
    }
    if (pbt == kPbtApmResumeAutomatic) {
        return false;
    }
    return std::nullopt;
}

}  // namespace vitalis
