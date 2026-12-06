#pragma once
// Raw Windows values that pause or resume the clock (FR-030, Decision 4). Pure mapping: no OS calls
// and no UI. The shell passes the raw wParam or setting value; the result is the state the value asks for,
// or std::nullopt when the value does not change the clock. ActivityTracker keeps the three reasons.

#include <cstdint>
#include <optional>

namespace vitalis {

// The three reasons that pause the clock. The log names them lock, display and suspend.
enum class ClockReason : std::uint8_t { Lock, Display, Suspend };

// WM_WTSSESSION_CHANGE wParam. WTS_SESSION_LOCK (7) gives true (locked) and WTS_SESSION_UNLOCK (8) gives false.
// Logon, logoff, connect and disconnect events are not lock state and give std::nullopt.
std::optional<bool> LockedForSessionEvent(std::uint32_t wtsEvent);

// GUID_SESSION_DISPLAY_STATUS value. 0 (off) gives true (display off). 1 (on) and 2 (dimmed) give false:
// a dimmed screen is still a running machine. Any other value gives std::nullopt and is ignored.
std::optional<bool> DisplayOffForStatus(std::uint32_t status);

// WM_POWERBROADCAST wParam. PBT_APMSUSPEND (4) gives true (suspended) and PBT_APMRESUMEAUTOMATIC (18) gives false.
// Other values, including PBT_APMRESUMESUSPEND (7), give std::nullopt; the automatic resume follows every resume.
std::optional<bool> SuspendedForPowerEvent(std::uint32_t pbt);

}  // namespace vitalis
