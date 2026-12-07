// Lifecycle of the panels (owner decision, 2026-12-06): a panel opens only by a click (or Enter or Space on a focused
// indicator), and closes only when it is deactivated (a click outside it), on Esc, or on a second click on the same
// indicator. The controller is UI-free, so the tests drive it with events and check the commands it returns.
#include "TestHarness.h"

#include "Platform/PanelController.h"

#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>

using vitalis::PanelCommand;
using vitalis::PanelController;

namespace {

// One item per command, for CHECK_EQ messages. "none" for an empty list.
std::string Describe(const std::vector<PanelCommand>& commands)
{
    if (commands.empty()) {
        return "none";
    }
    std::string text;
    for (const PanelCommand& command : commands) {
        if (!text.empty()) {
            text += " ";
        }
        switch (command.kind) {
        case vitalis::PanelCommandKind::Open:
            text += "Open(" + command.module + "," + std::to_string(command.slot) + ")";
            break;
        case vitalis::PanelCommandKind::Switch:
            text += "Switch(" + command.module + "," + std::to_string(command.slot) + ")";
            break;
        case vitalis::PanelCommandKind::Activate:
            text += "Activate";
            break;
        case vitalis::PanelCommandKind::Close:
            text += "Close";
            break;
        }
    }
    return text;
}

// Compile-time check: hover events, the close timer and its delay are not part of the controller API.
// Each trait is true only when the member exists.
template <typename T, typename = void>
struct HasIconPopupOpen : std::false_type {};
template <typename T>
struct HasIconPopupOpen<T, std::void_t<decltype(&T::IconPopupOpen)>> : std::true_type {};

template <typename T, typename = void>
struct HasIconPopupClose : std::false_type {};
template <typename T>
struct HasIconPopupClose<T, std::void_t<decltype(&T::IconPopupClose)>> : std::true_type {};

template <typename T, typename = void>
struct HasPanelMouseEnter : std::false_type {};
template <typename T>
struct HasPanelMouseEnter<T, std::void_t<decltype(&T::PanelMouseEnter)>> : std::true_type {};

template <typename T, typename = void>
struct HasPanelMouseLeave : std::false_type {};
template <typename T>
struct HasPanelMouseLeave<T, std::void_t<decltype(&T::PanelMouseLeave)>> : std::true_type {};

template <typename T, typename = void>
struct HasKeySelect : std::false_type {};
template <typename T>
struct HasKeySelect<T, std::void_t<decltype(&T::KeySelect)>> : std::true_type {};

template <typename T, typename = void>
struct HasTimerFired : std::false_type {};
template <typename T>
struct HasTimerFired<T, std::void_t<decltype(&T::TimerFired)>> : std::true_type {};

template <typename T, typename = void>
struct HasCloseDelay : std::false_type {};
template <typename T>
struct HasCloseDelay<T, std::void_t<decltype(&T::kCloseDelayMs)>> : std::true_type {};

static_assert(!HasIconPopupOpen<PanelController>::value, "hover open is not part of PanelController");
static_assert(!HasIconPopupClose<PanelController>::value, "hover close is not part of PanelController");
static_assert(!HasPanelMouseEnter<PanelController>::value, "pointer enter is not part of PanelController");
static_assert(!HasPanelMouseLeave<PanelController>::value, "pointer leave is not part of PanelController");
static_assert(!HasKeySelect<PanelController>::value, "NIN_KEYSELECT goes through Select");
static_assert(!HasTimerFired<PanelController>::value, "there is no close timer");
static_assert(!HasCloseDelay<PanelController>::value, "there is no 200 ms close delay");

}  // namespace

TEST(panel_select_opens_activated)
{
    // Open is the command that creates the panel with the keyboard (the window is activated).
    PanelController controller;
    CHECK_EQ(Describe(controller.Select("cpu", 1, 0)), std::string("Open(cpu,1)"));
    CHECK(controller.IsOpen());
    CHECK_EQ(controller.Module(), std::string("cpu"));
    CHECK_EQ(controller.Slot(), std::uint16_t{1});
}

TEST(panel_select_other_indicator_switches_and_activates)
{
    PanelController controller;
    controller.Select("cpu", 0, 0);
    CHECK_EQ(Describe(controller.Select("mem", 2, 100)), std::string("Switch(mem,2) Activate"));
    CHECK(controller.IsOpen());
    CHECK_EQ(controller.Module(), std::string("mem"));
    CHECK_EQ(controller.Slot(), std::uint16_t{2});
}

TEST(panel_select_same_indicator_while_open_closes_it)
{
    PanelController controller;
    controller.Select("cpu", 0, 0);
    CHECK_EQ(Describe(controller.Select("cpu", 0, 100)), std::string("Close"));
    CHECK(!controller.IsOpen());
}

TEST(panel_deactivation_closes_the_panel)
{
    PanelController controller;
    controller.Select("cpu", 0, 0);
    CHECK_EQ(Describe(controller.Deactivate(100)), std::string("Close"));
    CHECK(!controller.IsOpen());
}

TEST(panel_deactivation_when_closed_is_ignored)
{
    PanelController controller;
    CHECK_EQ(Describe(controller.Deactivate(0)), std::string("none"));
    CHECK(!controller.IsOpen());
    // The ignored close is not recorded: the next click on the same indicator opens the panel at once.
    CHECK_EQ(Describe(controller.Select("cpu", 0, 10)), std::string("Open(cpu,0)"));
    CHECK(controller.IsOpen());
}

TEST(panel_escape_closes_the_panel)
{
    PanelController controller;
    controller.Select("cpu", 0, 0);
    CHECK_EQ(Describe(controller.Escape()), std::string("Close"));
    CHECK(!controller.IsOpen());
    CHECK_EQ(Describe(controller.Escape()), std::string("none"));
}

TEST(panel_escape_then_same_indicator_opens_at_once)
{
    // Esc is not a deactivation, so the toggle window does not apply.
    PanelController controller;
    controller.Select("cpu", 0, 0);
    controller.Escape();
    CHECK_EQ(Describe(controller.Select("cpu", 0, 10)), std::string("Open(cpu,0)"));
}

TEST(panel_toggle_race_same_indicator_right_after_deactivation_is_consumed)
{
    // The click on the icon deactivates the panel (Close), then NIN_SELECT arrives for the same icon: no reopen.
    PanelController controller;
    controller.Select("cpu", 0, 1000);
    CHECK_EQ(Describe(controller.Deactivate(2000)), std::string("Close"));
    CHECK_EQ(Describe(controller.Select("cpu", 0, 2000)), std::string("none"));
    CHECK(!controller.IsOpen());
}

TEST(panel_toggle_race_is_consumed_up_to_299_ms)
{
    PanelController controller;
    controller.Select("cpu", 0, 0);
    controller.Deactivate(1000);
    CHECK_EQ(Describe(controller.Select("cpu", 0, 1299)), std::string("none"));
    CHECK(!controller.IsOpen());
}

TEST(panel_same_indicator_opens_again_after_300_ms)
{
    PanelController controller;
    controller.Select("cpu", 0, 0);
    controller.Deactivate(1000);
    CHECK_EQ(Describe(controller.Select("cpu", 0, 1300)), std::string("Open(cpu,0)"));
    CHECK(controller.IsOpen());
}

TEST(panel_other_indicator_after_deactivation_opens_at_once)
{
    PanelController controller;
    controller.Select("cpu", 0, 0);
    controller.Deactivate(1000);
    CHECK_EQ(Describe(controller.Select("mem", 2, 1001)), std::string("Open(mem,2)"));
    CHECK(controller.IsOpen());
}

TEST(panel_toggle_record_is_cleared_by_an_open)
{
    // After the open of mem, the close of cpu is no longer the click being waited for.
    PanelController controller;
    controller.Select("cpu", 0, 0);
    controller.Deactivate(1000);
    CHECK_EQ(Describe(controller.Select("mem", 2, 1010)), std::string("Open(mem,2)"));
    controller.Escape();
    CHECK_EQ(Describe(controller.Select("cpu", 0, 1020)), std::string("Open(cpu,0)"));
}

TEST(panel_switch_then_deactivation_records_the_new_indicator)
{
    PanelController controller;
    controller.Select("cpu", 0, 0);
    CHECK_EQ(Describe(controller.Select("mem", 2, 100)), std::string("Switch(mem,2) Activate"));
    CHECK_EQ(Describe(controller.Deactivate(200)), std::string("Close"));
    CHECK_EQ(Describe(controller.Select("mem", 2, 250)), std::string("none"));
    CHECK_EQ(Describe(controller.Select("cpu", 0, 250)), std::string("Open(cpu,0)"));
}

TEST(panel_no_timer_closes_the_panel)
{
    // Ten seconds pass with no event: the panel is still open.
    PanelController controller;
    controller.Select("cpu", 0, 0);
    CHECK(controller.IsOpen());
    CHECK_EQ(Describe(controller.Select("mem", 2, 10000)), std::string("Switch(mem,2) Activate"));
    CHECK(controller.IsOpen());
}

TEST(panel_abandoned_open_can_be_retried)
{
    // The window of the open could not be created: the controller forgets it, so the next click opens again.
    PanelController controller;
    CHECK_EQ(Describe(controller.Select("cpu", 0, 0)), std::string("Open(cpu,0)"));
    controller.AbandonOpen();
    CHECK(!controller.IsOpen());
    CHECK_EQ(Describe(controller.Select("cpu", 0, 1)), std::string("Open(cpu,0)"));
}

TEST(panel_toggle_window_is_300_ms)
{
    CHECK_EQ(PanelController::kToggleWindowMs, std::uint64_t{300});
}

