#include "TestHarness.h"

#include "Platform/ElevatedTask.h"

#include <optional>
#include <string>
#include <vector>

using namespace vitalis;
using namespace vitalis::elevated;

namespace {

const std::wstring kExe = L"C:\\Vitalis\\Vitalis.exe";
const std::wstring kUser = L"DESK\\cassio";
const std::wstring kDescription = L"Starts Vitalis with administrator rights when you sign in.";

// Every fake appends the operations it performs to one shared list, so a test can check their order.
class FakeTasks : public ITaskStore {
public:
    std::vector<std::string>* calls = nullptr;
    bool exists = false;
    bool registerOk = true;
    bool deleteOk = true;
    bool folderOk = true;
    bool runOk = true;
    std::wstring registeredXml;

    bool TaskOwner(const std::wstring&, const std::wstring&, std::wstring& userId) override
    {
        userId = kUser;
        return exists;
    }

    bool RegisterTask(const std::wstring&, const std::wstring&, const std::wstring& xml, std::wstring& error) override
    {
        calls->push_back("task-register");
        registeredXml = xml;
        if (!registerOk) {
            error = L"denied";
        }
        return registerOk;
    }

    bool DeleteTask(const std::wstring&, const std::wstring&, std::wstring& error) override
    {
        calls->push_back("task-delete");
        if (!deleteOk) {
            error = L"denied";
        }
        return deleteOk;
    }

    bool DeleteFolderIfEmpty(const std::wstring&, std::wstring& error) override
    {
        calls->push_back("folder-delete");
        if (!folderOk) {
            error = L"denied";
        }
        return folderOk;
    }

    bool RunTask(const std::wstring&, const std::wstring&, std::wstring& error) override
    {
        calls->push_back("task-run");
        if (!runOk) {
            error = L"denied";
        }
        return runOk;
    }
};

class FakeHost : public IElevatedHelperHost {
public:
    bool elevated = true;
    bool quitOk = true;
    std::optional<bool> startAtLogin = true;
    bool runValueOk = true;
    bool directOk = true;
    bool unelevatedOk = true;
    std::wstring exePath = kExe;
    std::wstring user = kUser;
    std::vector<std::string> calls;
    std::vector<std::string> messages;
    std::vector<LogLevel> levels;  // one per entry of messages
    FakeTasks tasks;

    FakeHost() { tasks.calls = &calls; }

    bool ProcessElevated() override { return elevated; }
    std::wstring UserName() override { return user; }
    std::wstring ResidentPath() override { return exePath; }
    std::wstring TaskDescription() override { return kDescription; }
    ITaskStore& Tasks() override { return tasks; }

    bool QuitResident(DWORD timeoutMs) override
    {
        calls.push_back("quit");
        lastQuitTimeout = timeoutMs;
        return quitOk;
    }

    std::optional<bool> StartAtLogin() override { return startAtLogin; }

    bool SetRunValue(bool wanted, std::wstring& error) override
    {
        calls.push_back(wanted ? "run-value:restore" : "run-value:remove");
        if (!runValueOk) {
            error = L"denied";
        }
        return runValueOk;
    }

    bool StartElevatedDirect(const std::wstring&, std::wstring& error) override
    {
        calls.push_back("direct-start");
        if (!directOk) {
            error = L"denied";
        }
        return directOk;
    }

    bool StartUnelevated(const std::wstring&, std::wstring& error) override
    {
        calls.push_back("unelevated-start");
        if (!unelevatedOk) {
            error = L"denied";
        }
        return unelevatedOk;
    }

    void Record(LogLevel level, const std::string& message) override
    {
        levels.push_back(level);
        messages.push_back(message);
    }

    DWORD lastQuitTimeout = 0;
};

bool contains(const std::vector<std::string>& list, const std::string& item)
{
    for (const std::string& entry : list) {
        if (entry == item) {
            return true;
        }
    }
    return false;
}

// True when the host recorded an Error line that contains text.
bool hasErrorMentioning(const FakeHost& host, const std::string& text)
{
    for (std::size_t i = 0; i < host.messages.size(); ++i) {
        if (host.levels[i] == LogLevel::Error && host.messages[i].find(text) != std::string::npos) {
            return true;
        }
    }
    return false;
}

}  // namespace

// The helper refuses to change anything unless it runs elevated.
TEST(elevated_helper_enable_not_elevated_exits_10_and_changes_nothing)
{
    FakeHost host;
    host.elevated = false;
    CHECK_EQ(RunElevatedTask(ElevatedTaskVerb::Enable, host), kExitNotElevated);
    CHECK(host.calls.empty());
}

TEST(elevated_helper_disable_not_elevated_exits_10_and_changes_nothing)
{
    FakeHost host;
    host.elevated = false;
    CHECK_EQ(RunElevatedTask(ElevatedTaskVerb::Disable, host), kExitNotElevated);
    CHECK(host.calls.empty());
}

// Enable with the setting on: register, remove the Run value, quit the running copy, run the task. The XML is the
// one BuildLogonTaskXml gives for this executable and user.
TEST(elevated_helper_enable_with_setting_on_registers_then_runs_task)
{
    FakeHost host;
    CHECK_EQ(RunElevatedTask(ElevatedTaskVerb::Enable, host), kExitOk);
    const std::vector<std::string> expected = {"task-register", "run-value:remove", "quit", "task-run"};
    CHECK(host.calls == expected);
    CHECK(host.tasks.registeredXml == BuildLogonTaskXml(kExe, kUser, kDescription));
    CHECK(host.tasks.registeredXml.find(L"<Description>" + kDescription + L"</Description>") != std::wstring::npos);
    CHECK_EQ(host.lastQuitTimeout, kResidentQuitTimeoutMs);
}

// Without the executable path or the user name nothing is registered, and the error says so.
TEST(elevated_helper_enable_empty_exe_path_registers_nothing)
{
    FakeHost host;
    host.exePath = L"";
    CHECK_EQ(RunElevatedTask(ElevatedTaskVerb::Enable, host), kExitRegisterFailed);
    CHECK(host.calls.empty());
    CHECK(hasErrorMentioning(host, "executable path"));
}

TEST(elevated_helper_enable_empty_user_name_registers_nothing)
{
    FakeHost host;
    host.user = L"";
    CHECK_EQ(RunElevatedTask(ElevatedTaskVerb::Enable, host), kExitRegisterFailed);
    CHECK(host.calls.empty());
    CHECK(hasErrorMentioning(host, "user name"));
}

TEST(elevated_helper_enable_registration_failure_exits_11_and_starts_nothing)
{
    FakeHost host;
    host.tasks.registerOk = false;
    CHECK_EQ(RunElevatedTask(ElevatedTaskVerb::Enable, host), kExitRegisterFailed);
    const std::vector<std::string> expected = {"task-register"};
    CHECK(host.calls == expected);
}

// Start at login off: the task is registered but the copy is started directly, without --background, so the mode
// has an effect now even though the logon start is off.
TEST(elevated_helper_enable_with_setting_off_starts_directly_not_by_task)
{
    FakeHost host;
    host.startAtLogin = false;
    CHECK_EQ(RunElevatedTask(ElevatedTaskVerb::Enable, host), kExitOk);
    CHECK(contains(host.calls, "direct-start"));
    CHECK(!contains(host.calls, "task-run"));
}

// An unreadable setting counts as the default, which is on.
TEST(elevated_helper_enable_unreadable_setting_uses_task_run)
{
    FakeHost host;
    host.startAtLogin = std::nullopt;
    CHECK_EQ(RunElevatedTask(ElevatedTaskVerb::Enable, host), kExitOk);
    CHECK(contains(host.calls, "task-run"));
}

// The running copy does not quit: nothing starts, and the registration is undone so the state matches the running
// process again.
TEST(elevated_helper_enable_quit_failure_rolls_back_and_exits_13)
{
    FakeHost host;
    host.quitOk = false;
    CHECK_EQ(RunElevatedTask(ElevatedTaskVerb::Enable, host), kExitStopFailed);
    CHECK(contains(host.calls, "task-delete"));
    CHECK(contains(host.calls, "run-value:restore"));
    CHECK(!contains(host.calls, "task-run"));
    CHECK(!contains(host.calls, "unelevated-start"));
}

// The task cannot run: the registration is undone and Vitalis is started without elevation, so the user keeps the
// tray icons.
TEST(elevated_helper_enable_run_failure_rolls_back_and_starts_unelevated)
{
    FakeHost host;
    host.tasks.runOk = false;
    CHECK_EQ(RunElevatedTask(ElevatedTaskVerb::Enable, host), kExitRunFailed);
    CHECK(contains(host.calls, "task-delete"));
    CHECK(contains(host.calls, "unelevated-start"));
    CHECK(!contains(host.calls, "direct-start"));
}

TEST(elevated_helper_enable_direct_start_failure_exits_14_and_starts_unelevated)
{
    FakeHost host;
    host.startAtLogin = false;
    host.directOk = false;
    CHECK_EQ(RunElevatedTask(ElevatedTaskVerb::Enable, host), kExitRunFailed);
    CHECK(contains(host.calls, "unelevated-start"));
}

// A Run value that cannot be removed is logged as an error; the flow goes on, because the mutex keeps one resident per
// session.
TEST(elevated_helper_enable_run_value_failure_is_logged_and_flow_continues)
{
    FakeHost host;
    host.runValueOk = false;
    CHECK_EQ(RunElevatedTask(ElevatedTaskVerb::Enable, host), kExitOk);
    CHECK(contains(host.calls, "task-run"));
    CHECK(hasErrorMentioning(host, "Run value"));
}

// Disable: quit the elevated copy, delete the task and its folder, restore the Run value when the setting is on, and
// start Vitalis without elevation.
TEST(elevated_helper_disable_deletes_task_restores_run_value_and_starts_unelevated)
{
    FakeHost host;
    CHECK_EQ(RunElevatedTask(ElevatedTaskVerb::Disable, host), kExitOk);
    const std::vector<std::string> expected = {"quit", "task-delete", "folder-delete", "run-value:restore",
                                               "unelevated-start"};
    CHECK(host.calls == expected);
}

TEST(elevated_helper_disable_with_setting_off_keeps_run_value_absent)
{
    FakeHost host;
    host.startAtLogin = false;
    CHECK_EQ(RunElevatedTask(ElevatedTaskVerb::Disable, host), kExitOk);
    CHECK(!contains(host.calls, "run-value:restore"));
    CHECK(contains(host.calls, "unelevated-start"));
}

TEST(elevated_helper_disable_quit_failure_exits_13_and_deletes_nothing)
{
    FakeHost host;
    host.quitOk = false;
    CHECK_EQ(RunElevatedTask(ElevatedTaskVerb::Disable, host), kExitStopFailed);
    CHECK(!contains(host.calls, "task-delete"));
    CHECK(!contains(host.calls, "unelevated-start"));
}

// The task could not be deleted: Vitalis is still started without elevation, and the helper reports 12.
TEST(elevated_helper_disable_delete_failure_exits_12_and_starts_unelevated)
{
    FakeHost host;
    host.tasks.deleteOk = false;
    CHECK_EQ(RunElevatedTask(ElevatedTaskVerb::Disable, host), kExitDeleteFailed);
    CHECK(contains(host.calls, "unelevated-start"));
    CHECK(!contains(host.calls, "run-value:restore"));
}

// The task is gone, so the logon start is restored and Vitalis starts without elevation; the folder failure is still
// reported as 12.
TEST(elevated_helper_disable_folder_failure_exits_12)
{
    FakeHost host;
    host.tasks.folderOk = false;
    CHECK_EQ(RunElevatedTask(ElevatedTaskVerb::Disable, host), kExitDeleteFailed);
    const std::vector<std::string> expected = {"quit", "task-delete", "folder-delete", "run-value:restore",
                                               "unelevated-start"};
    CHECK(host.calls == expected);
    CHECK(hasErrorMentioning(host, "task folder"));
}

TEST(elevated_helper_disable_start_failure_exits_14)
{
    FakeHost host;
    host.unelevatedOk = false;
    CHECK_EQ(RunElevatedTask(ElevatedTaskVerb::Disable, host), kExitRunFailed);
}

// A single-instance mutex decision: a valid handle is the first instance unless it already existed; a denied open of
// the guarded mutex means another instance of this user holds it.
TEST(elevated_first_instance_created_mutex_is_first)
{
    CHECK(FirstInstanceFromMutex(true, ERROR_SUCCESS));
}

TEST(elevated_first_instance_existing_mutex_is_not_first)
{
    CHECK(!FirstInstanceFromMutex(true, ERROR_ALREADY_EXISTS));
}

TEST(elevated_first_instance_access_denied_is_not_first)
{
    CHECK(!FirstInstanceFromMutex(false, ERROR_ACCESS_DENIED));
}

TEST(elevated_first_instance_other_failure_runs_as_first)
{
    CHECK(FirstInstanceFromMutex(false, ERROR_INVALID_HANDLE));
}
