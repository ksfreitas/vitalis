#include "TestHarness.h"

#include "Platform/ElevatedTask.h"

using vitalis::elevated::PlanStart;
using vitalis::elevated::RunValueAction;
using vitalis::elevated::StartAction;
using vitalis::elevated::StartInputs;
using vitalis::elevated::StartPlan;

namespace {

// Inputs in the order of ADR 0010, table C: task, background flag, elevated process, start at login.
StartPlan Plan(bool task, bool background, bool elevated, bool startAtLogin)
{
    StartInputs inputs;
    inputs.taskInstalled = task;
    inputs.launchedWithBackground = background;
    inputs.processElevated = elevated;
    inputs.startAtLogin = startAtLogin;
    return PlanStart(inputs);
}

}  // namespace

// Without the task the behavior is the one before the elevated mode: run, and the Run value follows the setting.
TEST(elevated_start_plan_without_task_writes_run_value_when_setting_on)
{
    const StartPlan foreground = Plan(false, false, false, true);
    CHECK(foreground.action == StartAction::Run);
    CHECK(foreground.runValue == RunValueAction::Write);

    // The background flag does not change anything without the task.
    const StartPlan background = Plan(false, true, false, true);
    CHECK(background.action == StartAction::Run);
    CHECK(background.runValue == RunValueAction::Write);
}

TEST(elevated_start_plan_without_task_removes_run_value_when_setting_off)
{
    const StartPlan plan = Plan(false, false, true, false);
    CHECK(plan.action == StartAction::Run);
    CHECK(plan.runValue == RunValueAction::Remove);

    const StartPlan background = Plan(false, true, false, false);
    CHECK(background.action == StartAction::Run);
    CHECK(background.runValue == RunValueAction::Remove);
}

// With the task, a start without --background always runs, and the Run value stays absent.
TEST(elevated_start_plan_task_foreground_start_always_runs)
{
    const StartPlan elevated = Plan(true, false, true, true);
    CHECK(elevated.action == StartAction::Run);
    CHECK(elevated.runValue == RunValueAction::Remove);

    const StartPlan notElevated = Plan(true, false, false, false);
    CHECK(notElevated.action == StartAction::Run);
    CHECK(notElevated.runValue == RunValueAction::Remove);
}

// The task starts the elevated copy at sign-in with --background; with the setting on it runs.
TEST(elevated_start_plan_task_background_elevated_and_setting_on_runs)
{
    const StartPlan plan = Plan(true, true, true, true);
    CHECK(plan.action == StartAction::Run);
    CHECK(plan.runValue == RunValueAction::Remove);
}

// The toggle in Settings keeps working without elevation: with the setting off, the background start exits.
TEST(elevated_start_plan_task_background_setting_off_exits_silently)
{
    const StartPlan plan = Plan(true, true, true, false);
    CHECK(plan.action == StartAction::ExitSilently);
    CHECK(plan.runValue == RunValueAction::Remove);
}

// A non-elevated background start while the task exists would be a second copy without elevation; it exits, and the
// task's elevated copy takes over.
TEST(elevated_start_plan_task_background_not_elevated_exits_silently)
{
    const StartPlan plan = Plan(true, true, false, true);
    CHECK(plan.action == StartAction::ExitSilently);
    CHECK(plan.runValue == RunValueAction::Remove);
}
