// Hover lifecycle of the panels (T089). The controller is UI-free, so the tests drive it with events
// and check the commands it returns. A fake clock and a fake close timer stand in for the one-shot
// SetTimer of the window: the timer starts from StartCloseTimer and fires when the fake clock reaches it.
#include "TestHarness.h"

#include "Platform/PanelController.h"

#include <cstdint>
#include <string>
#include <vector>

using vitalis::PanelCommand;
using vitalis::PanelController;

namespace {

// One line per command, for CHECK_EQ messages. "none" for an empty list.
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
            text += "Open(" + command.module + "," + std::to_string(command.slot) + "," +
                    (command.activate ? "activate" : "hover") + ")";
            break;
        case vitalis::PanelCommandKind::Switch:
            text += "Switch(" + command.module + "," + std::to_string(command.slot) + ")";
            break;
        case vitalis::PanelCommandKind::Activate:
            text += "Activate";
            break;
        case vitalis::PanelCommandKind::StartCloseTimer:
            text += "StartCloseTimer(" + std::to_string(command.delayMs) + ")";
            break;
        case vitalis::PanelCommandKind::CancelCloseTimer:
            text += "CancelCloseTimer";
            break;
        case vitalis::PanelCommandKind::Close:
            text += "Close";
            break;
        }
    }
    return text;
}

// Fake clock in milliseconds. Tests move it forward by hand.
struct FakeClock {
    std::uint64_t now = 0;
};

// Fake of the one-shot close timer. It takes the StartCloseTimer and CancelCloseTimer commands,
// and reports when the delay has passed on the fake clock. The window calls TimerFired for it.
class FakeCloseTimer {
public:
    void Apply(const std::vector<PanelCommand>& commands, std::uint64_t now)
    {
        for (const PanelCommand& command : commands) {
            if (command.kind == vitalis::PanelCommandKind::StartCloseTimer) {
                pending_ = true;
                due_ = now + command.delayMs;
            } else if (command.kind == vitalis::PanelCommandKind::CancelCloseTimer) {
                pending_ = false;
            }
        }
    }

    bool Due(std::uint64_t now) const { return pending_ && now >= due_; }
    bool Pending() const { return pending_; }
    void Consume() { pending_ = false; }

private:
    bool pending_ = false;
    std::uint64_t due_ = 0;
};

}  // namespace

TEST(panel_hover_open_does_not_activate)
{
    PanelController controller;
    CHECK_EQ(Describe(controller.IconPopupOpen("cpu", 0)), std::string("Open(cpu,0,hover)"));
    CHECK(controller.IsOpen());
    CHECK_EQ(controller.Module(), std::string("cpu"));
    CHECK_EQ(controller.Slot(), std::uint16_t{0});
    CHECK(!controller.Activated());
}

TEST(panel_close_delay_is_200_ms)
{
    CHECK_EQ(PanelController::kCloseDelayMs, std::uint32_t{200});
}

TEST(panel_icon_leave_starts_close_timer)
{
    PanelController controller;
    controller.IconPopupOpen("cpu", 0);
    CHECK_EQ(Describe(controller.IconPopupClose()), std::string("StartCloseTimer(200)"));
    CHECK(controller.CloseTimerPending());
    CHECK(controller.IsOpen());
}

TEST(panel_timer_closes_when_nothing_is_hovered)
{
    PanelController controller;
    controller.IconPopupOpen("cpu", 0);
    controller.IconPopupClose();
    CHECK_EQ(Describe(controller.TimerFired()), std::string("Close"));
    CHECK(!controller.IsOpen());
    CHECK(!controller.CloseTimerPending());
}

TEST(panel_entering_panel_cancels_close_timer)
{
    PanelController controller;
    controller.IconPopupOpen("cpu", 0);
    controller.IconPopupClose();
    CHECK_EQ(Describe(controller.PanelMouseEnter()), std::string("CancelCloseTimer"));
    CHECK(!controller.CloseTimerPending());
    // A timer that fires after the cancel (a race) must not close the panel.
    CHECK_EQ(Describe(controller.TimerFired()), std::string("none"));
    CHECK(controller.IsOpen());
}

TEST(panel_leaving_panel_after_icon_starts_close_timer)
{
    PanelController controller;
    controller.IconPopupOpen("cpu", 0);
    CHECK_EQ(Describe(controller.PanelMouseEnter()), std::string("none"));
    CHECK_EQ(Describe(controller.IconPopupClose()), std::string("none"));
    CHECK_EQ(Describe(controller.PanelMouseLeave()), std::string("StartCloseTimer(200)"));
    CHECK_EQ(Describe(controller.TimerFired()), std::string("Close"));
    CHECK(!controller.IsOpen());
}

TEST(panel_leaving_panel_while_icon_is_hovered_keeps_panel_open)
{
    PanelController controller;
    controller.IconPopupOpen("cpu", 0);
    CHECK_EQ(Describe(controller.PanelMouseEnter()), std::string("none"));
    CHECK_EQ(Describe(controller.PanelMouseLeave()), std::string("none"));
    CHECK_EQ(Describe(controller.TimerFired()), std::string("none"));
    CHECK(controller.IsOpen());
}

TEST(panel_icon_reentry_cancels_close_timer)
{
    PanelController controller;
    controller.IconPopupOpen("cpu", 0);
    controller.IconPopupClose();
    CHECK_EQ(Describe(controller.IconPopupOpen("cpu", 0)), std::string("CancelCloseTimer"));
    CHECK(controller.IsOpen());
    CHECK_EQ(Describe(controller.TimerFired()), std::string("none"));
    CHECK(controller.IsOpen());
}

TEST(panel_hover_on_other_indicator_switches_without_closing)
{
    PanelController controller;
    controller.IconPopupOpen("cpu", 0);
    CHECK_EQ(Describe(controller.IconPopupClose()), std::string("StartCloseTimer(200)"));
    CHECK_EQ(Describe(controller.IconPopupOpen("mem", 2)), std::string("CancelCloseTimer Switch(mem,2)"));
    CHECK(controller.IsOpen());
    CHECK_EQ(controller.Module(), std::string("mem"));
    CHECK_EQ(controller.Slot(), std::uint16_t{2});
    CHECK(!controller.CloseTimerPending());
    CHECK_EQ(Describe(controller.TimerFired()), std::string("none"));
    CHECK(controller.IsOpen());
}

TEST(panel_keyboard_select_opens_activated)
{
    PanelController controller;
    CHECK_EQ(Describe(controller.KeySelect("gpu", 1)), std::string("Open(gpu,1,activate)"));
    CHECK(controller.IsOpen());
    CHECK(controller.Activated());
}

TEST(panel_keyboard_select_of_other_indicator_switches_and_activates)
{
    PanelController controller;
    controller.IconPopupOpen("cpu", 0);
    CHECK_EQ(Describe(controller.KeySelect("mem", 2)), std::string("Switch(mem,2) Activate"));
    CHECK(controller.Activated());
    CHECK_EQ(controller.Module(), std::string("mem"));
}

TEST(panel_keyboard_select_of_same_indicator_only_activates)
{
    PanelController controller;
    controller.IconPopupOpen("cpu", 0);
    CHECK_EQ(Describe(controller.KeySelect("cpu", 0)), std::string("Activate"));
    CHECK(controller.Activated());
    CHECK_EQ(Describe(controller.KeySelect("cpu", 0)), std::string("none"));
}

TEST(panel_keyboard_select_cancels_pending_close)
{
    PanelController controller;
    controller.IconPopupOpen("cpu", 0);
    controller.IconPopupClose();
    CHECK_EQ(Describe(controller.KeySelect("cpu", 0)), std::string("CancelCloseTimer Activate"));
    CHECK(controller.IsOpen());
    CHECK_EQ(Describe(controller.TimerFired()), std::string("none"));
}

TEST(panel_escape_closes_immediately)
{
    PanelController controller;
    controller.IconPopupOpen("cpu", 0);
    CHECK_EQ(Describe(controller.Escape()), std::string("Close"));
    CHECK(!controller.IsOpen());
    CHECK(!controller.CloseTimerPending());
}

TEST(panel_escape_clears_hover_state)
{
    PanelController controller;
    controller.IconPopupOpen("cpu", 0);
    controller.PanelMouseEnter();
    CHECK_EQ(Describe(controller.Escape()), std::string("Close"));
    CHECK_EQ(Describe(controller.PanelMouseLeave()), std::string("none"));
    CHECK_EQ(Describe(controller.IconPopupClose()), std::string("none"));
    CHECK(!controller.IsOpen());
}

TEST(panel_escape_when_closed_does_nothing)
{
    PanelController controller;
    CHECK_EQ(Describe(controller.Escape()), std::string("none"));
    CHECK(!controller.IsOpen());
}

TEST(panel_timer_never_opens_the_panel)
{
    PanelController controller;
    CHECK_EQ(Describe(controller.TimerFired()), std::string("none"));
    CHECK(!controller.IsOpen());
    controller.IconPopupOpen("cpu", 0);
    controller.IconPopupClose();
    controller.TimerFired();
    CHECK_EQ(Describe(controller.TimerFired()), std::string("none"));
    CHECK(!controller.IsOpen());
}

TEST(panel_timer_without_pending_close_is_ignored)
{
    PanelController controller;
    controller.IconPopupOpen("cpu", 0);
    CHECK_EQ(Describe(controller.TimerFired()), std::string("none"));
    CHECK(controller.IsOpen());
}

TEST(panel_reopens_after_close)
{
    PanelController controller;
    controller.IconPopupOpen("cpu", 0);
    controller.Escape();
    CHECK_EQ(Describe(controller.IconPopupOpen("net", 3)), std::string("Open(net,3,hover)"));
    CHECK(controller.IsOpen());
}

TEST(panel_mouse_leave_when_closed_is_ignored)
{
    PanelController controller;
    CHECK_EQ(Describe(controller.PanelMouseLeave()), std::string("none"));
    CHECK(!controller.CloseTimerPending());
    CHECK(!controller.IsOpen());
}

TEST(panel_fake_clock_closes_200_ms_after_leaving_both)
{
    PanelController controller;
    FakeClock clock;
    FakeCloseTimer timer;
    timer.Apply(controller.IconPopupOpen("cpu", 0), clock.now);
    timer.Apply(controller.IconPopupClose(), clock.now);
    clock.now += 199;
    CHECK(!timer.Due(clock.now));
    clock.now += 1;
    CHECK(timer.Due(clock.now));
    timer.Consume();
    CHECK_EQ(Describe(controller.TimerFired()), std::string("Close"));
    CHECK(!controller.IsOpen());
}

TEST(panel_fake_clock_pointer_back_within_200_ms_keeps_panel_open)
{
    PanelController controller;
    FakeClock clock;
    FakeCloseTimer timer;
    timer.Apply(controller.IconPopupOpen("cpu", 0), clock.now);
    timer.Apply(controller.IconPopupClose(), clock.now);
    clock.now += 150;
    timer.Apply(controller.PanelMouseEnter(), clock.now);
    CHECK(!timer.Pending());
    clock.now += 500;
    CHECK(!timer.Due(clock.now));
    CHECK(controller.IsOpen());
}

TEST(panel_fake_clock_without_pointer_never_opens)
{
    PanelController controller;
    FakeClock clock;
    FakeCloseTimer timer;
    clock.now += 10000;
    timer.Apply(controller.TimerFired(), clock.now);
    CHECK(!timer.Pending());
    CHECK(!controller.IsOpen());
}

// Select is the shell NIN_SELECT notification (a click or tap on an indicator). It behaves like KeySelect.

TEST(panel_controller_select_opens_and_activates)
{
    PanelController controller;
    CHECK_EQ(Describe(controller.Select("cpu", 1)), std::string("Open(cpu,1,activate)"));
    CHECK(controller.IsOpen());
    CHECK(controller.Activated());
}

TEST(panel_controller_select_after_hover_activates)
{
    PanelController controller;
    controller.IconPopupOpen("cpu", 1);
    CHECK_EQ(Describe(controller.Select("cpu", 1)), std::string("Activate"));
    CHECK(controller.Activated());
    CHECK(controller.IsOpen());
    CHECK_EQ(controller.Module(), std::string("cpu"));
}

TEST(panel_controller_select_same_as_key_select)
{
    PanelController byKey;
    PanelController bySelect;

    const std::vector<PanelCommand> keyOpen = byKey.KeySelect("cpu", 1);
    const std::vector<PanelCommand> selectOpen = bySelect.Select("cpu", 1);
    CHECK_EQ(Describe(keyOpen), std::string("Open(cpu,1,activate)"));
    CHECK(keyOpen == selectOpen);

    const std::vector<PanelCommand> keyEnter = byKey.PanelMouseEnter();
    const std::vector<PanelCommand> selectEnter = bySelect.PanelMouseEnter();
    CHECK(keyEnter == selectEnter);

    const std::vector<PanelCommand> keyEscape = byKey.Escape();
    const std::vector<PanelCommand> selectEscape = bySelect.Escape();
    CHECK_EQ(Describe(keyEscape), std::string("Close"));
    CHECK(keyEscape == selectEscape);
}

TEST(panel_controller_select_switches_module)
{
    PanelController controller;
    controller.IconPopupOpen("cpu", 1);
    CHECK_EQ(Describe(controller.Select("disk", 2)), std::string("Switch(disk,2) Activate"));
    CHECK(controller.Activated());
    CHECK_EQ(controller.Module(), std::string("disk"));
}

// Moving from one indicator to another, the shell may report the close of the first icon after the open of the second.
// NIN_POPUPCLOSE carries no icon identity, so the host passes pointerOnIndicator: whether the pointer is on an indicator
// now. A close made while the pointer is on an indicator never starts the close timer; the open of that indicator
// decides which panel shows.

TEST(panel_late_close_of_previous_icon_keeps_the_switched_panel)
{
    PanelController controller;
    controller.IconPopupOpen("cpu", 0);
    CHECK_EQ(Describe(controller.IconPopupOpen("mem", 2)), std::string("Switch(mem,2)"));
    // The late close of cpu arrives while the pointer is on mem.
    CHECK_EQ(Describe(controller.IconPopupClose(true)), std::string("none"));
    CHECK(!controller.CloseTimerPending());
    CHECK_EQ(Describe(controller.TimerFired()), std::string("none"));
    CHECK(controller.IsOpen());
    CHECK_EQ(controller.Module(), std::string("mem"));
    CHECK_EQ(controller.Slot(), std::uint16_t{2});
}

TEST(panel_close_while_pointer_is_on_an_indicator_keeps_the_panel)
{
    // The panel of cpu stays open when a close of another indicator arrives while the pointer is on an indicator.
    PanelController controller;
    controller.IconPopupOpen("cpu", 0);
    CHECK_EQ(Describe(controller.IconPopupClose(true)), std::string("none"));
    CHECK_EQ(Describe(controller.TimerFired()), std::string("none"));
    CHECK(controller.IsOpen());
    CHECK_EQ(controller.Module(), std::string("cpu"));
}

TEST(panel_close_while_pointer_is_on_an_indicator_cancels_a_pending_close)
{
    PanelController controller;
    controller.IconPopupOpen("cpu", 0);
    CHECK_EQ(Describe(controller.IconPopupClose(false)), std::string("StartCloseTimer(200)"));
    CHECK_EQ(Describe(controller.IconPopupClose(true)), std::string("CancelCloseTimer"));
    CHECK(!controller.CloseTimerPending());
    CHECK_EQ(Describe(controller.TimerFired()), std::string("none"));
    CHECK(controller.IsOpen());
}

TEST(panel_open_close_then_open_other_before_timer_shows_the_new_icon)
{
    // The timer of the first icon is still running when the second icon is hovered: the new panel shows, and the old
    // timer, which the cancel stopped, never closes it.
    PanelController controller;
    FakeClock clock;
    FakeCloseTimer timer;
    timer.Apply(controller.IconPopupOpen("cpu", 0), clock.now);
    timer.Apply(controller.IconPopupClose(false), clock.now);
    clock.now += 100;
    const std::vector<PanelCommand> opened = controller.IconPopupOpen("mem", 2);
    CHECK_EQ(Describe(opened), std::string("CancelCloseTimer Switch(mem,2)"));
    timer.Apply(opened, clock.now);
    CHECK(!timer.Pending());
    clock.now += 500;
    CHECK(!timer.Due(clock.now));
    CHECK_EQ(Describe(controller.TimerFired()), std::string("none"));
    CHECK(controller.IsOpen());
    CHECK_EQ(controller.Module(), std::string("mem"));
}

TEST(panel_pointer_leaving_the_switched_icon_closes_after_200_ms)
{
    // After a late close of the first icon, the pointer leaves the second one: the panel closes 200 ms later.
    PanelController controller;
    FakeClock clock;
    FakeCloseTimer timer;
    timer.Apply(controller.IconPopupOpen("cpu", 0), clock.now);
    timer.Apply(controller.IconPopupOpen("mem", 2), clock.now);
    timer.Apply(controller.IconPopupClose(true), clock.now);
    CHECK(!timer.Pending());
    timer.Apply(controller.IconPopupClose(false), clock.now);
    CHECK(timer.Pending());
    clock.now += 199;
    CHECK(!timer.Due(clock.now));
    clock.now += 1;
    CHECK(timer.Due(clock.now));
    timer.Consume();
    CHECK_EQ(Describe(controller.TimerFired()), std::string("Close"));
    CHECK(!controller.IsOpen());
}

TEST(panel_unmatched_hover_is_a_leave_and_closes_after_200_ms)
{
    // A hover whose anchor matches no indicator (FindSlot found none) is handled by the host as a leave: the panel of
    // the previous icon must not stay open for ever.
    PanelController controller;
    FakeClock clock;
    FakeCloseTimer timer;
    timer.Apply(controller.IconPopupOpen("cpu", 0), clock.now);
    timer.Apply(controller.IconPopupClose(false), clock.now);
    clock.now += 200;
    CHECK(timer.Due(clock.now));
    timer.Consume();
    CHECK_EQ(Describe(controller.TimerFired()), std::string("Close"));
    CHECK(!controller.IsOpen());
}

TEST(panel_close_while_closed_is_ignored)
{
    PanelController controller;
    CHECK_EQ(Describe(controller.IconPopupClose(true)), std::string("none"));
    CHECK_EQ(Describe(controller.IconPopupClose(false)), std::string("none"));
    CHECK(!controller.IsOpen());
    CHECK(!controller.CloseTimerPending());
}
