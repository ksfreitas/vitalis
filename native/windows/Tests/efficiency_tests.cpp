// Efficiency policy tests. The policy runs against a deterministic fake of
// IEfficiency; one test at the end exercises Win32Efficiency on the test process only.
#include "TestHarness.h"

#include "Platform/EfficiencyController.h"
#include "Platform/IEfficiency.h"
#include "Platform/Win32Efficiency.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstddef>
#include <string>
#include <vector>

using vitalis::EfficiencyController;
using vitalis::EfficiencyState;
using vitalis::EfficiencyThreadId;
using vitalis::IEfficiency;
using vitalis::ProcessEfficiencyReading;
using vitalis::Win32Efficiency;

namespace {

constexpr EfficiencyThreadId kUiThread = 100;
constexpr EfficiencyThreadId kHookThread = 200;

struct ThreadCall {
    EfficiencyThreadId thread;
    bool exempt;
};

// Records every call and returns scripted results. Default: readable, not
// idle, nothing forced by the user. Not thread-safe; tests drive it from one thread.
class FakeEfficiency final : public IEfficiency {
public:
    ProcessEfficiencyReading currentProcessState() override
    {
        ++queries;
        return reading;
    }

    bool setProcessEcoQoS(bool enabled) override
    {
        processCalls.push_back(enabled);
        return processOk;
    }

    bool setBelowNormalPriority() override
    {
        ++priorityCalls;
        return priorityOk;
    }

    bool setThreadEcoQoS(EfficiencyThreadId thread, bool exempt) override
    {
        threadCalls.push_back(ThreadCall{thread, exempt});
        return threadOk;
    }

    ProcessEfficiencyReading reading{true, false, false, false};
    bool processOk = true;
    bool priorityOk = true;
    bool threadOk = true;
    int queries = 0;
    int priorityCalls = 0;
    std::vector<bool> processCalls;
    std::vector<ThreadCall> threadCalls;
};

}  // namespace

TEST(efficiency_startup_requests_process_ecoqos_once)
{
    FakeEfficiency fake;
    EfficiencyController controller(fake, kUiThread);
    controller.onStartup();
    CHECK_EQ(fake.processCalls.size(), std::size_t{1});
    if (fake.processCalls.size() == 1) {
        CHECK(fake.processCalls[0]);
    }
    CHECK(controller.state() == EfficiencyState::EcoQoSRequested);
}

TEST(efficiency_startup_sets_below_normal_priority_once)
{
    FakeEfficiency fake;
    EfficiencyController controller(fake, kUiThread);
    controller.onStartup();
    CHECK_EQ(fake.priorityCalls, 1);
    controller.onStartup();
    controller.SetPanelOpen(true);
    controller.SetPanelOpen(false);
    CHECK_EQ(fake.priorityCalls, 1);
}

TEST(efficiency_startup_twice_never_reasserts_process_level)
{
    FakeEfficiency fake;
    EfficiencyController controller(fake, kUiThread);
    controller.onStartup();
    controller.onStartup();
    controller.onWindowVisibilityChanged(1);
    controller.onWindowVisibilityChanged(0);
    controller.registerExemptThread(kHookThread);
    controller.onWindowVisibilityChanged(2);
    controller.onStartup();
    CHECK_EQ(fake.processCalls.size(), std::size_t{1});
    CHECK_EQ(fake.queries, 1);
}

TEST(efficiency_forced_efficiency_mode_sets_nothing)
{
    FakeEfficiency fake;
    fake.reading = ProcessEfficiencyReading{true, false, true, true};
    EfficiencyController controller(fake, kUiThread);
    controller.onStartup();
    controller.onWindowVisibilityChanged(1);
    controller.onWindowVisibilityChanged(0);
    controller.registerExemptThread(kHookThread);
    CHECK(fake.processCalls.empty());
    CHECK(fake.threadCalls.empty());
    CHECK_EQ(fake.priorityCalls, 0);
    CHECK(controller.state() == EfficiencyState::UserManaged);
}

TEST(efficiency_idle_priority_class_is_user_managed)
{
    FakeEfficiency fake;
    fake.reading = ProcessEfficiencyReading{true, true, false, false};
    EfficiencyController controller(fake, kUiThread);
    controller.onStartup();
    CHECK(fake.processCalls.empty());
    CHECK_EQ(fake.priorityCalls, 0);
    CHECK(controller.state() == EfficiencyState::UserManaged);
}

TEST(efficiency_unreadable_state_is_unsupported_and_silent)
{
    FakeEfficiency fake;
    fake.reading = ProcessEfficiencyReading{false, false, false, false};
    EfficiencyController controller(fake, kUiThread);
    controller.onStartup();
    controller.onWindowVisibilityChanged(1);
    CHECK(fake.processCalls.empty());
    CHECK(fake.threadCalls.empty());
    CHECK(controller.state() == EfficiencyState::Unsupported);
}

TEST(efficiency_failed_process_request_is_unsupported)
{
    FakeEfficiency fake;
    fake.processOk = false;
    EfficiencyController controller(fake, kUiThread);
    controller.onStartup();
    controller.onWindowVisibilityChanged(1);
    controller.registerExemptThread(kHookThread);
    CHECK_EQ(fake.processCalls.size(), std::size_t{1});
    CHECK(fake.threadCalls.empty());
    CHECK(controller.state() == EfficiencyState::Unsupported);
}

// A refused priority change leaves the Normal class, which is harmless: the process request still goes on.
TEST(efficiency_failed_priority_request_still_requests_ecoqos)
{
    FakeEfficiency fake;
    fake.priorityOk = false;
    EfficiencyController controller(fake, kUiThread);
    controller.onStartup();
    CHECK_EQ(fake.priorityCalls, 1);
    CHECK_EQ(fake.processCalls.size(), std::size_t{1});
    CHECK(controller.state() == EfficiencyState::EcoQoSRequested);
}

// A failed UI exemption is not recorded, so the next visibility change asks again.
TEST(efficiency_failed_ui_exemption_is_retried_on_next_change)
{
    FakeEfficiency fake;
    EfficiencyController controller(fake, kUiThread);
    controller.onStartup();
    fake.threadOk = false;
    controller.onWindowVisibilityChanged(1);
    CHECK_EQ(fake.threadCalls.size(), std::size_t{1});

    fake.threadOk = true;
    controller.onWindowVisibilityChanged(2);
    CHECK_EQ(fake.threadCalls.size(), std::size_t{2});
    // The exemption is now recorded as on, so the release is applied.
    controller.onWindowVisibilityChanged(0);
    CHECK_EQ(fake.threadCalls.size(), std::size_t{3});
    CHECK(controller.state() == EfficiencyState::EcoQoSRequested);
}

// A refused hook exemption changes no state: the process request stays as it was.
TEST(efficiency_failed_hook_exemption_changes_no_state)
{
    FakeEfficiency fake;
    fake.threadOk = false;
    EfficiencyController controller(fake, kUiThread);
    controller.onStartup();
    controller.registerExemptThread(kHookThread);
    CHECK_EQ(fake.threadCalls.size(), std::size_t{1});
    CHECK(controller.state() == EfficiencyState::EcoQoSRequested);
}

// The diagnostics line names each state; the log shows these words.
TEST(efficiency_state_strings_name_each_state)
{
    FakeEfficiency fake;
    EfficiencyController controller(fake, kUiThread);
    CHECK_EQ(controller.stateString(), std::string("efficiency: not-started"));
    controller.onStartup();
    CHECK_EQ(controller.stateString(), std::string("efficiency: ecoqos-requested"));

    FakeEfficiency managed;
    managed.reading = ProcessEfficiencyReading{true, false, true, false};
    EfficiencyController userManaged(managed, kUiThread);
    userManaged.onStartup();
    CHECK_EQ(userManaged.stateString(), std::string("efficiency: user-managed"));

    FakeEfficiency unreadable;
    unreadable.reading = ProcessEfficiencyReading{false, false, false, false};
    EfficiencyController unsupported(unreadable, kUiThread);
    unsupported.onStartup();
    CHECK_EQ(unsupported.stateString(), std::string("efficiency: unsupported"));
}

TEST(efficiency_ui_exemption_follows_window_visibility)
{
    FakeEfficiency fake;
    EfficiencyController controller(fake, kUiThread);
    controller.onStartup();
    controller.onWindowVisibilityChanged(1);
    controller.onWindowVisibilityChanged(2);
    controller.onWindowVisibilityChanged(0);
    controller.onWindowVisibilityChanged(0);
    CHECK_EQ(fake.threadCalls.size(), std::size_t{2});
    if (fake.threadCalls.size() == 2) {
        CHECK_EQ(fake.threadCalls[0].thread, kUiThread);
        CHECK(fake.threadCalls[0].exempt);
        CHECK_EQ(fake.threadCalls[1].thread, kUiThread);
        CHECK(!fake.threadCalls[1].exempt);
    }
    CHECK(controller.state() == EfficiencyState::EcoQoSRequested);
}

TEST(efficiency_ui_exemption_never_applies_in_user_managed_state)
{
    FakeEfficiency fake;
    fake.reading = ProcessEfficiencyReading{true, false, true, false};
    EfficiencyController controller(fake, kUiThread);
    controller.onStartup();
    controller.onWindowVisibilityChanged(1);
    controller.onWindowVisibilityChanged(0);
    CHECK(fake.threadCalls.empty());
}

TEST(efficiency_ui_exemption_never_applies_when_unsupported)
{
    FakeEfficiency fake;
    fake.processOk = false;
    EfficiencyController controller(fake, kUiThread);
    controller.onStartup();
    controller.onWindowVisibilityChanged(1);
    CHECK(fake.threadCalls.empty());
}

TEST(efficiency_hook_thread_exempt_when_it_registers)
{
    FakeEfficiency fake;
    EfficiencyController controller(fake, kUiThread);
    controller.onStartup();
    controller.registerExemptThread(kHookThread);
    CHECK_EQ(fake.threadCalls.size(), std::size_t{1});
    if (fake.threadCalls.size() == 1) {
        CHECK_EQ(fake.threadCalls[0].thread, kHookThread);
        CHECK(fake.threadCalls[0].exempt);
    }
    CHECK_EQ(fake.processCalls.size(), std::size_t{1});
}

TEST(efficiency_hook_thread_not_exempt_in_user_managed_state)
{
    FakeEfficiency fake;
    fake.reading = ProcessEfficiencyReading{true, true, false, false};
    EfficiencyController controller(fake, kUiThread);
    controller.onStartup();
    CHECK(controller.state() == EfficiencyState::UserManaged);
    controller.registerExemptThread(kHookThread);
    CHECK(fake.threadCalls.empty());
}

TEST(efficiency_events_before_startup_do_nothing_until_started)
{
    FakeEfficiency fake;
    EfficiencyController controller(fake, kUiThread);
    controller.onWindowVisibilityChanged(1);
    controller.registerExemptThread(kHookThread);
    CHECK(fake.threadCalls.empty());
    CHECK(fake.processCalls.empty());
    CHECK(controller.state() == EfficiencyState::NotStarted);

    // A window already visible at startup gets its exemption right away.
    controller.onStartup();
    CHECK_EQ(fake.processCalls.size(), std::size_t{1});
    CHECK_EQ(fake.threadCalls.size(), std::size_t{1});
    if (fake.threadCalls.size() == 1) {
        CHECK_EQ(fake.threadCalls[0].thread, kUiThread);
        CHECK(fake.threadCalls[0].exempt);
    }
}

TEST(efficiency_eco_qos_on_at_start_and_off_while_panel_open)
{
    FakeEfficiency fake;
    EfficiencyController controller(fake, kUiThread);
    controller.onStartup();
    controller.SetPanelOpen(true);
    CHECK_EQ(fake.processCalls.size(), std::size_t{2});
    if (fake.processCalls.size() == 2) {
        CHECK(fake.processCalls[0]);
        CHECK(!fake.processCalls[1]);
    }
    controller.SetPanelOpen(false);
    CHECK_EQ(fake.processCalls.size(), std::size_t{3});
    if (fake.processCalls.size() == 3) {
        CHECK(fake.processCalls[2]);
    }
    CHECK(controller.state() == EfficiencyState::EcoQoSRequested);
}

TEST(efficiency_panel_calls_are_idempotent)
{
    FakeEfficiency fake;
    EfficiencyController controller(fake, kUiThread);
    controller.onStartup();
    // Already on: closing a panel that never opened changes nothing.
    controller.SetPanelOpen(false);
    controller.SetPanelOpen(true);
    controller.SetPanelOpen(true);
    controller.SetPanelOpen(false);
    controller.SetPanelOpen(false);
    CHECK_EQ(fake.processCalls.size(), std::size_t{3});
    if (fake.processCalls.size() == 3) {
        CHECK(fake.processCalls[0]);
        CHECK(!fake.processCalls[1]);
        CHECK(fake.processCalls[2]);
    }
}

TEST(efficiency_panel_open_before_startup_starts_with_ecoqos_off)
{
    FakeEfficiency fake;
    EfficiencyController controller(fake, kUiThread);
    controller.SetPanelOpen(true);
    CHECK(fake.processCalls.empty());
    CHECK_EQ(fake.priorityCalls, 0);

    controller.onStartup();
    CHECK_EQ(fake.processCalls.size(), std::size_t{1});
    if (fake.processCalls.size() == 1) {
        CHECK(!fake.processCalls[0]);
    }
    CHECK_EQ(fake.priorityCalls, 1);

    controller.SetPanelOpen(false);
    CHECK_EQ(fake.processCalls.size(), std::size_t{2});
    if (fake.processCalls.size() == 2) {
        CHECK(fake.processCalls[1]);
    }
}

TEST(efficiency_panel_failed_ecoqos_change_is_retried_on_next_open)
{
    FakeEfficiency fake;
    EfficiencyController controller(fake, kUiThread);
    controller.onStartup();

    // The OS refuses to turn EcoQoS off, so the process is still on.
    fake.processOk = false;
    controller.SetPanelOpen(true);
    CHECK_EQ(fake.processCalls.size(), std::size_t{2});

    // Closing the panel must not send "on" again: the last applied state is still on.
    controller.SetPanelOpen(false);
    CHECK_EQ(fake.processCalls.size(), std::size_t{2});

    // The next open retries the failed "off" request.
    fake.processOk = true;
    controller.SetPanelOpen(true);
    CHECK_EQ(fake.processCalls.size(), std::size_t{3});
    if (fake.processCalls.size() == 3) {
        CHECK(!fake.processCalls[2]);
    }
}

TEST(efficiency_panel_open_never_touches_user_managed_process)
{
    FakeEfficiency fake;
    fake.reading = ProcessEfficiencyReading{true, false, true, true};
    EfficiencyController controller(fake, kUiThread);
    controller.onStartup();
    controller.SetPanelOpen(true);
    controller.SetPanelOpen(false);
    CHECK(fake.processCalls.empty());
    CHECK_EQ(fake.priorityCalls, 0);
    CHECK(controller.state() == EfficiencyState::UserManaged);
}

TEST(efficiency_panel_open_does_nothing_when_unsupported)
{
    FakeEfficiency fake;
    fake.processOk = false;
    EfficiencyController controller(fake, kUiThread);
    controller.onStartup();
    controller.SetPanelOpen(true);
    controller.SetPanelOpen(false);
    CHECK_EQ(fake.processCalls.size(), std::size_t{1});
    CHECK(controller.state() == EfficiencyState::Unsupported);
}

// Real OS round trip on the test process only. Puts the EcoQoS state and the priority class back as they were. Where the
// OS refuses process EcoQoS, the test prints a skip line and checks nothing.
TEST(win32_efficiency_round_trip_on_test_process)
{
    const DWORD priorityBefore = GetPriorityClass(GetCurrentProcess());
    Win32Efficiency win32;
    const bool throttledBefore = win32.IsThrottled();

    if (!win32.setProcessEcoQoS(true)) {
        std::printf("skipped: the OS refuses process EcoQoS on this machine\n");
        return;
    }
    CHECK(win32.IsThrottled());
    CHECK(win32.setProcessEcoQoS(false));
    CHECK(!win32.IsThrottled());
    CHECK(win32.setProcessEcoQoS(true));
    CHECK(win32.IsThrottled());

    CHECK(win32.setBelowNormalPriority());
    CHECK_EQ(GetPriorityClass(GetCurrentProcess()), static_cast<DWORD>(BELOW_NORMAL_PRIORITY_CLASS));

    CHECK(win32.setProcessEcoQoS(throttledBefore));
    if (priorityBefore != 0) {
        static_cast<void>(SetPriorityClass(GetCurrentProcess(), priorityBefore));
    }
}
