#pragma once
// Delay of the --exit-after diagnostic timer (Host/App). The option is given in seconds; the timer takes milliseconds.
// Pure arithmetic, so the clamp is tested without a window.

#include <cstdint>

namespace vitalis {

// Seconds to milliseconds, clamped to 2147483647 ms (USER_TIMER_MAXIMUM), the longest delay SetTimer accepts.
std::uint32_t ExitAfterDelayMs(std::uint32_t seconds);

}  // namespace vitalis
