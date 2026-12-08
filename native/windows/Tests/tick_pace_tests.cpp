// Tick pace tests: the clock interval with a panel open and with it closed. They cover the pure function in
// Platform/TickPace.h. The calls that apply it in App (OpenPanel, ClosePanel, ApplyTickPace) are not run here.
#include "TestHarness.h"

#include "Platform/TickPace.h"

using vitalis::TickPaceMs;

TEST(tick_pace_panel_open_is_one_second_whatever_the_setting)
{
    CHECK_EQ(TickPaceMs(1000u, true), 1000u);
    CHECK_EQ(TickPaceMs(3000u, true), 1000u);
    CHECK_EQ(TickPaceMs(10000u, true), 1000u);
}

TEST(tick_pace_panel_closed_uses_the_setting)
{
    CHECK_EQ(TickPaceMs(1000u, false), 1000u);
    CHECK_EQ(TickPaceMs(3000u, false), 3000u);
    CHECK_EQ(TickPaceMs(10000u, false), 10000u);
}
