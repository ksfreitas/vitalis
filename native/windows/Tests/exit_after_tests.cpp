// --exit-after delay tests: seconds become milliseconds, clamped to the longest timer SetTimer accepts.
#include "TestHarness.h"

#include "Platform/ExitAfter.h"

#include <cstdint>

using vitalis::ExitAfterDelayMs;

TEST(exit_after_delay_is_seconds_in_milliseconds)
{
    CHECK_EQ(ExitAfterDelayMs(0), static_cast<std::uint32_t>(0));
    CHECK_EQ(ExitAfterDelayMs(1), static_cast<std::uint32_t>(1000));
    CHECK_EQ(ExitAfterDelayMs(108), static_cast<std::uint32_t>(108000));
}

TEST(exit_after_delay_is_clamped_to_the_longest_timer)
{
    // USER_TIMER_MAXIMUM is 2147483647 ms; the largest whole second below it is 2147483 s.
    CHECK_EQ(ExitAfterDelayMs(2147483), static_cast<std::uint32_t>(2147483000));
    CHECK_EQ(ExitAfterDelayMs(2147484), static_cast<std::uint32_t>(2147483647));
    CHECK_EQ(ExitAfterDelayMs(0xFFFFFFFFu), static_cast<std::uint32_t>(2147483647));
}
