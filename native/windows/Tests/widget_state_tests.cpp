// Widget state tests: every row of the widget state table in specs/archived/taskbar-widget/contracts.md, the 3 s probe
// failure, the 1 s restore of an item, and the priority between the hidden phases and the live phase.
// The machine has no OS calls; time is passed in as integer milliseconds, so each rule is driven directly.
#include "TestHarness.h"

#include "Platform/WidgetLayout.h"
#include "Platform/WidgetState.h"

#include <cstdint>

using vitalis::WidgetPhase;
using vitalis::WidgetState;

namespace {

// A machine whose probe reported ok at time zero: Shown.
WidgetState shownState()
{
    WidgetState state;
    state.OnProbeOk(0);
    return state;
}

// A shown machine whose span fits zero items: Empty.
WidgetState emptyState()
{
    WidgetState state = shownState();
    state.OnItemsFit(0, 0);
    return state;
}

// A machine that found no taskbar rectangle: Unavailable at once.
WidgetState unavailableState()
{
    WidgetState state;
    state.OnTaskbarRectMissing();
    return state;
}

}  // namespace

TEST(widget_state_starts_in_starting_and_hidden)
{
    WidgetState state;
    CHECK(state.Phase() == WidgetPhase::Starting);
    CHECK(!state.WidgetVisible());
    CHECK(!state.ShowsApplicationIcon());
}

// Table row: starting --[taskbar rect read and probe ok]--> shown
TEST(widget_state_starting_to_shown_on_probe_ok)
{
    WidgetState state;
    state.OnProbeOk(0);
    CHECK(state.Phase() == WidgetPhase::Shown);
    CHECK(state.WidgetVisible());
    CHECK(!state.ShowsApplicationIcon());
}

// Table row: starting --[probe not ok for 3 s]--> unavailable. Not before 3 s.
TEST(widget_state_starting_probe_failure_unavailable_after_3s)
{
    WidgetState state;
    state.OnProbeFailed(0);
    state.Tick(2999);
    CHECK(state.Phase() == WidgetPhase::Starting);
    state.Tick(3000);
    CHECK(state.Phase() == WidgetPhase::Unavailable);
    CHECK(state.ShowsApplicationIcon());
    CHECK(!state.WidgetVisible());
}

// Repeated failed reports do not restart the 3 s: the count starts at the first one.
TEST(widget_state_repeated_probe_failures_do_not_restart_the_3s)
{
    WidgetState state;
    state.OnProbeFailed(0);
    state.OnProbeFailed(1000);
    state.OnProbeFailed(2000);
    state.Tick(2999);
    CHECK(state.Phase() == WidgetPhase::Starting);
    state.Tick(3000);
    CHECK(state.Phase() == WidgetPhase::Unavailable);
}

// Architecture, Decision 9: the same 3 s rule holds while the widget is shown.
TEST(widget_state_shown_probe_failure_unavailable_after_3s)
{
    WidgetState state = shownState();
    state.OnProbeFailed(1000);
    state.Tick(3999);
    CHECK(state.Phase() == WidgetPhase::Shown);
    state.Tick(4000);
    CHECK(state.Phase() == WidgetPhase::Unavailable);
}

// A probe ok inside the 3 s cancels the count, and a new failure starts a new one.
TEST(widget_state_probe_ok_inside_3s_cancels_the_failure)
{
    WidgetState state = shownState();
    state.OnProbeFailed(1000);
    state.OnProbeOk(3500);
    state.OnProbeFailed(4000);
    state.Tick(6999);
    CHECK(state.Phase() == WidgetPhase::Shown);
    state.Tick(7000);
    CHECK(state.Phase() == WidgetPhase::Unavailable);
}

// Architecture, Decision 9: a taskbar rectangle that cannot be read is unavailable at once, with no 3 s wait.
TEST(widget_state_starting_without_taskbar_rect_is_unavailable_at_once)
{
    WidgetState state;
    state.OnTaskbarRectMissing();
    CHECK(state.Phase() == WidgetPhase::Unavailable);
    CHECK(state.ShowsApplicationIcon());
}

TEST(widget_state_shown_without_taskbar_rect_is_unavailable_at_once)
{
    WidgetState state = shownState();
    state.OnTaskbarRectMissing();
    CHECK(state.Phase() == WidgetPhase::Unavailable);
}

// Table row: unavailable --[probe ok again]--> shown
TEST(widget_state_unavailable_recovers_to_shown_on_probe_ok)
{
    WidgetState state;
    state.OnProbeFailed(0);
    state.Tick(3000);
    CHECK(state.Phase() == WidgetPhase::Unavailable);
    state.OnProbeOk(3100);
    CHECK(state.Phase() == WidgetPhase::Shown);
    CHECK(state.WidgetVisible());
}

TEST(widget_state_unavailable_ignores_item_counts)
{
    WidgetState state = unavailableState();
    state.OnItemsFit(3, 100);
    CHECK(state.Phase() == WidgetPhase::Unavailable);
    state.OnItemsFit(0, 200);
    CHECK(state.Phase() == WidgetPhase::Unavailable);
    state.Tick(5000);
    CHECK(state.Phase() == WidgetPhase::Unavailable);
}

// Table row: shown --[span fits fewer items]--> shown
TEST(widget_state_shown_fewer_items_stays_shown)
{
    WidgetState state = shownState();
    state.OnItemsFit(3, 10);
    CHECK(state.Phase() == WidgetPhase::Shown);
    state.OnItemsFit(1, 20);
    CHECK(state.Phase() == WidgetPhase::Shown);
    CHECK(!state.ShowsApplicationIcon());
}

// Table row: shown --[span fits zero items]--> empty (application icon), at once.
TEST(widget_state_shown_zero_items_goes_to_empty_at_once)
{
    WidgetState state = shownState();
    state.OnItemsFit(0, 10);
    CHECK(state.Phase() == WidgetPhase::Empty);
    CHECK(state.ShowsApplicationIcon());
    CHECK(!state.WidgetVisible());
}

// The restore is a time rule: a probe ok does not skip the 1 s.
TEST(widget_state_empty_keeps_phase_on_probe_ok)
{
    WidgetState state = emptyState();
    state.OnProbeOk(10);
    CHECK(state.Phase() == WidgetPhase::Empty);
}

TEST(widget_state_empty_stays_empty_while_no_item_fits)
{
    WidgetState state = emptyState();
    state.OnItemsFit(0, 500);
    state.Tick(5000);
    CHECK(state.Phase() == WidgetPhase::Empty);
    CHECK(state.ShowsApplicationIcon());
}

// Table row: empty --[span fits one item for 1 s]--> shown
TEST(widget_state_empty_back_to_shown_after_1s_of_one_item)
{
    WidgetState state = emptyState();
    state.OnItemsFit(1, 100);
    state.Tick(1099);
    CHECK(state.Phase() == WidgetPhase::Empty);
    state.Tick(1100);
    CHECK(state.Phase() == WidgetPhase::Shown);
    CHECK(!state.ShowsApplicationIcon());
}

// The 1 s must be continuous: a span that drops to zero starts the count again.
TEST(widget_state_empty_restore_timer_restarts_when_span_drops_to_zero)
{
    WidgetState state = emptyState();
    state.OnItemsFit(1, 100);
    state.OnItemsFit(0, 600);
    state.OnItemsFit(1, 700);
    state.Tick(1699);
    CHECK(state.Phase() == WidgetPhase::Empty);
    state.Tick(1700);
    CHECK(state.Phase() == WidgetPhase::Shown);
}

// The restore is also checked on the next items report (the probe snapshot), not only on a tick.
TEST(widget_state_empty_restore_checked_on_items_report)
{
    WidgetState state = emptyState();
    state.OnItemsFit(1, 100);
    state.OnItemsFit(1, 1099);
    CHECK(state.Phase() == WidgetPhase::Empty);
    state.OnItemsFit(2, 1100);
    CHECK(state.Phase() == WidgetPhase::Shown);
}

// Table row: shown --[fullscreen on the widget's monitor]--> fullscreen_hidden (no drawing, no icon)
// Table row: fullscreen_hidden --[fullscreen ends]--> shown
TEST(widget_state_fullscreen_hides_shown_widget_and_shows_it_again)
{
    WidgetState state = shownState();
    state.OnFullscreen(true);
    CHECK(state.Phase() == WidgetPhase::FullscreenHidden);
    CHECK(!state.WidgetVisible());
    CHECK(!state.ShowsApplicationIcon());
    state.OnFullscreen(false);
    CHECK(state.Phase() == WidgetPhase::Shown);
    CHECK(state.WidgetVisible());
}

// The icon is never shown while the widget is hidden for fullscreen, so an empty widget hides its icon too.
TEST(widget_state_fullscreen_hides_empty_without_icon)
{
    WidgetState state = emptyState();
    state.OnFullscreen(true);
    CHECK(state.Phase() == WidgetPhase::FullscreenHidden);
    CHECK(!state.ShowsApplicationIcon());
    state.OnFullscreen(false);
    CHECK(state.Phase() == WidgetPhase::Empty);
    CHECK(state.ShowsApplicationIcon());
}

TEST(widget_state_fullscreen_hides_unavailable_without_icon)
{
    WidgetState state = unavailableState();
    state.OnFullscreen(true);
    CHECK(state.Phase() == WidgetPhase::FullscreenHidden);
    CHECK(!state.ShowsApplicationIcon());
    state.OnFullscreen(false);
    CHECK(state.Phase() == WidgetPhase::Unavailable);
    CHECK(state.ShowsApplicationIcon());
}

TEST(widget_state_fullscreen_from_starting_returns_to_starting)
{
    WidgetState state;
    state.OnFullscreen(true);
    CHECK(state.Phase() == WidgetPhase::FullscreenHidden);
    state.OnFullscreen(false);
    CHECK(state.Phase() == WidgetPhase::Starting);
}

// Table row: shown --[auto-hide hides the taskbar]--> taskbar_hidden
// Table row: taskbar_hidden --[taskbar shows]--> shown
TEST(widget_state_taskbar_hidden_and_back_to_shown)
{
    WidgetState state = shownState();
    state.OnTaskbarHidden(true);
    CHECK(state.Phase() == WidgetPhase::TaskbarHidden);
    CHECK(!state.WidgetVisible());
    CHECK(!state.ShowsApplicationIcon());
    state.OnTaskbarHidden(false);
    CHECK(state.Phase() == WidgetPhase::Shown);
    CHECK(state.WidgetVisible());
}

// The taskbar shows again: the widget returns to the phase it had (empty here) and the icon comes back with it.
TEST(widget_state_taskbar_hidden_returns_to_empty)
{
    WidgetState state = emptyState();
    state.OnTaskbarHidden(true);
    CHECK(state.Phase() == WidgetPhase::TaskbarHidden);
    CHECK(!state.ShowsApplicationIcon());
    state.OnTaskbarHidden(false);
    CHECK(state.Phase() == WidgetPhase::Empty);
    CHECK(state.ShowsApplicationIcon());
}

// Simultaneous inputs: fullscreen is the outer rule, so both orders give fullscreen_hidden.
TEST(widget_state_fullscreen_takes_priority_over_taskbar_hidden)
{
    WidgetState taskbarFirst = shownState();
    taskbarFirst.OnTaskbarHidden(true);
    taskbarFirst.OnFullscreen(true);
    CHECK(taskbarFirst.Phase() == WidgetPhase::FullscreenHidden);

    WidgetState fullscreenFirst = shownState();
    fullscreenFirst.OnFullscreen(true);
    fullscreenFirst.OnTaskbarHidden(true);
    CHECK(fullscreenFirst.Phase() == WidgetPhase::FullscreenHidden);
}

// Fullscreen ends while the taskbar is still hidden: the widget stays out of the way as taskbar_hidden.
TEST(widget_state_fullscreen_end_with_taskbar_still_hidden_gives_taskbar_hidden)
{
    WidgetState state = shownState();
    state.OnTaskbarHidden(true);
    state.OnFullscreen(true);
    state.OnFullscreen(false);
    CHECK(state.Phase() == WidgetPhase::TaskbarHidden);
    state.OnTaskbarHidden(false);
    CHECK(state.Phase() == WidgetPhase::Shown);
}

// The taskbar shows during fullscreen: fullscreen still hides the widget, and shown comes back when it ends.
TEST(widget_state_taskbar_shows_during_fullscreen_then_fullscreen_ends_gives_shown)
{
    WidgetState state = shownState();
    state.OnTaskbarHidden(true);
    state.OnFullscreen(true);
    state.OnTaskbarHidden(false);
    CHECK(state.Phase() == WidgetPhase::FullscreenHidden);
    state.OnFullscreen(false);
    CHECK(state.Phase() == WidgetPhase::Shown);
}

// Table row: any --[TaskbarCreated]--> starting (every visible phase)
TEST(widget_state_taskbar_created_goes_to_starting_from_visible_phases)
{
    WidgetState fromShown = shownState();
    fromShown.OnTaskbarCreated();
    CHECK(fromShown.Phase() == WidgetPhase::Starting);

    WidgetState fromEmpty = emptyState();
    fromEmpty.OnTaskbarCreated();
    CHECK(fromEmpty.Phase() == WidgetPhase::Starting);
    CHECK(!fromEmpty.ShowsApplicationIcon());

    WidgetState fromUnavailable = unavailableState();
    fromUnavailable.OnTaskbarCreated();
    CHECK(fromUnavailable.Phase() == WidgetPhase::Starting);
}

// TaskbarCreated clears the running count: a failure before it does not make the next Starting unavailable early.
TEST(widget_state_taskbar_created_cancels_running_timers)
{
    WidgetState state = shownState();
    state.OnProbeFailed(100);
    state.OnTaskbarCreated();
    state.Tick(5000);
    CHECK(state.Phase() == WidgetPhase::Starting);
    state.OnProbeFailed(5000);
    state.Tick(7999);
    CHECK(state.Phase() == WidgetPhase::Starting);
    state.Tick(8000);
    CHECK(state.Phase() == WidgetPhase::Unavailable);
}

// Explorer restarts during fullscreen: the live phase is starting, and the fullscreen fact still hides the widget.
TEST(widget_state_taskbar_created_keeps_fullscreen_hidden)
{
    WidgetState state = shownState();
    state.OnFullscreen(true);
    state.OnTaskbarCreated();
    CHECK(state.Phase() == WidgetPhase::FullscreenHidden);
    state.OnFullscreen(false);
    CHECK(state.Phase() == WidgetPhase::Starting);
}

// The icon flag is on in unavailable and empty only; the widget is visible in shown only. Every phase is checked.
TEST(widget_state_icon_and_visibility_flags_per_phase)
{
    WidgetState starting;
    CHECK(!starting.WidgetVisible());
    CHECK(!starting.ShowsApplicationIcon());

    WidgetState shown = shownState();
    CHECK(shown.WidgetVisible());
    CHECK(!shown.ShowsApplicationIcon());

    WidgetState empty = emptyState();
    CHECK(!empty.WidgetVisible());
    CHECK(empty.ShowsApplicationIcon());

    WidgetState unavailable = unavailableState();
    CHECK(!unavailable.WidgetVisible());
    CHECK(unavailable.ShowsApplicationIcon());

    WidgetState fullscreen = shownState();
    fullscreen.OnFullscreen(true);
    CHECK(fullscreen.Phase() == WidgetPhase::FullscreenHidden);
    CHECK(!fullscreen.WidgetVisible());
    CHECK(!fullscreen.ShowsApplicationIcon());

    WidgetState taskbarHidden = shownState();
    taskbarHidden.OnTaskbarHidden(true);
    CHECK(taskbarHidden.Phase() == WidgetPhase::TaskbarHidden);
    CHECK(!taskbarHidden.WidgetVisible());
    CHECK(!taskbarHidden.ShowsApplicationIcon());
}

// The restore is one second in total. The placer waits 1 s of room before it reports the count, and OnItemsFitSettled
// takes that count at once, so the state does not wait a second time.
TEST(widget_state_restore_waits_one_second_in_total_with_the_placer)
{
    vitalis::WidgetPlacer placer;
    vitalis::PlacementInput input;
    input.spanBegin = 0.0f;
    input.spanEnd = 50.0f;
    input.thickness = 48.0f;
    input.itemCount = 1;
    input.items[0].width = 100.0f;
    input.items[0].height = 18.0f;
    input.items[0].compactWidth = 100.0f;
    input.items[0].compactHeight = 18.0f;

    WidgetState state = shownState();
    state.OnItemsFitSettled(static_cast<std::uint32_t>(placer.Place(input, 0).count), 0);
    CHECK(state.Phase() == WidgetPhase::Empty);

    // Room for one item appears at 100 ms. The placer keeps the count at zero until that room has lasted 1 s.
    input.spanEnd = 150.0f;
    state.OnItemsFitSettled(static_cast<std::uint32_t>(placer.Place(input, 100).count), 100);
    state.OnItemsFitSettled(static_cast<std::uint32_t>(placer.Place(input, 1099).count), 1099);
    CHECK(state.Phase() == WidgetPhase::Empty);

    // At 1100 ms the placer reports one item, and the state shows the widget at once, with no tick needed.
    state.OnItemsFitSettled(static_cast<std::uint32_t>(placer.Place(input, 1100).count), 1100);
    CHECK(state.Phase() == WidgetPhase::Shown);
    CHECK(state.WidgetVisible());
}

// The settled input gives Shown from Empty at once when items fit, and it does not change the other rules.
TEST(widget_state_items_fit_settled_shows_empty_at_once_with_items)
{
    WidgetState state = emptyState();
    state.OnItemsFitSettled(2, 500);
    CHECK(state.Phase() == WidgetPhase::Shown);
    CHECK(!state.ShowsApplicationIcon());
}

TEST(widget_state_items_fit_settled_zero_still_empties_shown_at_once)
{
    WidgetState state = shownState();
    state.OnItemsFitSettled(0, 10);
    CHECK(state.Phase() == WidgetPhase::Empty);
    CHECK(state.ShowsApplicationIcon());
}

TEST(widget_state_items_fit_settled_ignores_starting_and_unavailable)
{
    WidgetState starting;
    starting.OnItemsFitSettled(3, 0);
    CHECK(starting.Phase() == WidgetPhase::Starting);

    WidgetState unavailable = unavailableState();
    unavailable.OnItemsFitSettled(3, 0);
    CHECK(unavailable.Phase() == WidgetPhase::Unavailable);
}

// Auto-hide pauses and clears the probe-failure count. A failure seen before the hide does not finish the 3 s while the
// taskbar is hidden, and the count starts again only from failures reported after the taskbar shows.
TEST(widget_state_taskbar_hidden_pauses_the_probe_failure_count)
{
    WidgetState state = shownState();
    state.OnProbeFailed(1000);
    state.OnTaskbarHidden(true);
    state.Tick(5000);
    CHECK(state.Phase() == WidgetPhase::TaskbarHidden);

    state.OnTaskbarHidden(false);
    state.Tick(5000);
    CHECK(state.Phase() == WidgetPhase::Shown);

    // A failure after the show starts a new 3 s count.
    state.OnProbeFailed(5000);
    state.Tick(7999);
    CHECK(state.Phase() == WidgetPhase::Shown);
    state.Tick(8000);
    CHECK(state.Phase() == WidgetPhase::Unavailable);
}

// A failure reported while the taskbar is hidden does not start the count.
TEST(widget_state_probe_failure_while_taskbar_hidden_is_not_counted)
{
    WidgetState state = shownState();
    state.OnTaskbarHidden(true);
    state.OnProbeFailed(1000);
    state.Tick(6000);
    CHECK(state.Phase() == WidgetPhase::TaskbarHidden);

    state.OnTaskbarHidden(false);
    state.Tick(6000);
    CHECK(state.Phase() == WidgetPhase::Shown);
}
