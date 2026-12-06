#include "ExitAfter.h"

namespace vitalis {
namespace {

// USER_TIMER_MAXIMUM from winuser.h.
constexpr std::uint32_t kMaxTimerMs = 2147483647u;

}  // namespace

std::uint32_t ExitAfterDelayMs(std::uint32_t seconds)
{
    // Checked before the multiplication, so the product cannot overflow 32 bits.
    if (seconds > kMaxTimerMs / 1000u) {
        return kMaxTimerMs;
    }
    return seconds * 1000u;
}

}  // namespace vitalis
