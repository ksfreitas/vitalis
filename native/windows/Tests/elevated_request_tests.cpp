#include "TestHarness.h"

#include "Platform/ElevatedMode.h"

#include <map>
#include <optional>
#include <string>
#include <vector>

using namespace vitalis::elevated;

namespace {

// Launcher fake: no UAC prompt, no process. The outcome is set per test; launches counts the calls.
class FakeLauncher : public IElevatedLauncher {
public:
    bool exists = true;
    IElevatedLauncher::Outcome outcome{IElevatedLauncher::Kind::Finished, 0};
    int launches = 0;
    std::wstring lastPath;
    std::wstring lastArguments;
    DWORD lastTimeout = 0;

    bool FileExists(const std::wstring&) override { return exists; }

    IElevatedLauncher::Outcome RunElevated(const std::wstring& exePath, const std::wstring& arguments,
                                           DWORD timeoutMs) override
    {
        ++launches;
        lastPath = exePath;
        lastArguments = arguments;
        lastTimeout = timeoutMs;
        return outcome;
    }
};

// Task store fake: answers TaskOwner from a flag and the principal user it is set to, and records the folder and name
// it was asked for.
class FakeTasks : public ITaskStore {
public:
    bool exists = false;
    std::wstring owner;
    std::wstring askedFolder;
    std::wstring askedName;

    bool TaskOwner(const std::wstring& folder, const std::wstring& name, std::wstring& userId) override
    {
        askedFolder = folder;
        askedName = name;
        if (exists) {
            userId = owner;
        }
        return exists;
    }
    bool RegisterTask(const std::wstring&, const std::wstring&, const std::wstring&, std::wstring&) override { return false; }
    bool DeleteTask(const std::wstring&, const std::wstring&, std::wstring&) override { return false; }
    bool DeleteFolderIfEmpty(const std::wstring&, std::wstring&) override { return false; }
    bool RunTask(const std::wstring&, const std::wstring&, std::wstring&) override { return false; }
};

// Account resolver fake: answers SidOf from a map of account names to SID strings. An account that is not in the map
// fails, as LookupAccountName does for an unknown account. An empty map makes every lookup fail.
class FakeResolver : public IAccountResolver {
public:
    std::map<std::wstring, std::wstring> sids;

    bool SidOf(const std::wstring& account, std::wstring& sidString) override
    {
        const auto found = sids.find(account);
        if (found == sids.end()) {
            return false;
        }
        sidString = found->second;
        return true;
    }
};

// The test user: the account name of this process and its string SID, as the task service may report the owner.
const std::wstring kUserName = L"DESK\\cassio";
const std::wstring kUserSid = L"S-1-5-21-1-2-3-1001";

}  // namespace

// The caller-side and helper exit codes are a contract with the helper and the settings page.
TEST(elevated_exit_codes_match_contract)
{
    CHECK(kExitOk == 0);
    CHECK(kExitUsage == 3);
    CHECK(kExitNotElevated == 10);
    CHECK(kExitRegisterFailed == 11);
    CHECK(kExitDeleteFailed == 12);
    CHECK(kExitStopFailed == 13);
    CHECK(kExitRunFailed == 14);
    CHECK(kExitNotStarted == 20);
    CHECK(kExitTimedOut == 21);
    CHECK(kHelperTimeoutMs == 150000);
    CHECK(kResidentQuitTimeoutMs == 5000);
}

TEST(elevated_request_cancelled_uac_prompt_maps_to_cancelled)
{
    FakeLauncher launcher;
    launcher.outcome = {IElevatedLauncher::Kind::Cancelled, 0};
    const ElevatedResult result = RequestElevatedTask(launcher, L"C:\\Vitalis\\Vitalis.exe", ElevatedTaskVerb::Enable);
    CHECK(result.status == ElevatedResult::Status::Cancelled);
    CHECK_EQ(launcher.launches, 1);
}

TEST(elevated_request_helper_exit_zero_is_ok)
{
    FakeLauncher launcher;
    launcher.outcome = {IElevatedLauncher::Kind::Finished, 0};
    const ElevatedResult result = RequestElevatedTask(launcher, L"C:\\Vitalis\\Vitalis.exe", ElevatedTaskVerb::Disable);
    CHECK(result.status == ElevatedResult::Status::Ok);
    CHECK_EQ(result.exitCode, 0UL);
}

TEST(elevated_request_helper_exit_code_is_failed_with_that_code)
{
    FakeLauncher launcher;
    launcher.outcome = {IElevatedLauncher::Kind::Finished, kExitStopFailed};
    const ElevatedResult result = RequestElevatedTask(launcher, L"C:\\Vitalis\\Vitalis.exe", ElevatedTaskVerb::Enable);
    CHECK(result.status == ElevatedResult::Status::Failed);
    CHECK_EQ(result.exitCode, kExitStopFailed);
}

TEST(elevated_request_not_started_is_failed_with_caller_code)
{
    FakeLauncher launcher;
    launcher.outcome = {IElevatedLauncher::Kind::NotStarted, 0};
    const ElevatedResult result = RequestElevatedTask(launcher, L"C:\\Vitalis\\Vitalis.exe", ElevatedTaskVerb::Enable);
    CHECK(result.status == ElevatedResult::Status::Failed);
    CHECK_EQ(result.exitCode, kExitNotStarted);
}

TEST(elevated_request_timeout_is_failed_with_caller_code)
{
    FakeLauncher launcher;
    launcher.outcome = {IElevatedLauncher::Kind::TimedOut, 0};
    const ElevatedResult result = RequestElevatedTask(launcher, L"C:\\Vitalis\\Vitalis.exe", ElevatedTaskVerb::Disable);
    CHECK(result.status == ElevatedResult::Status::Failed);
    CHECK_EQ(result.exitCode, kExitTimedOut);
}

// A missing helper file fails before anything is launched.
TEST(elevated_request_missing_helper_file_launches_nothing)
{
    FakeLauncher launcher;
    launcher.exists = false;
    const ElevatedResult result = RequestElevatedTask(launcher, L"C:\\Vitalis\\Vitalis.exe", ElevatedTaskVerb::Enable);
    CHECK(result.status == ElevatedResult::Status::Failed);
    CHECK_EQ(result.exitCode, kExitNotStarted);
    CHECK_EQ(launcher.launches, 0);
}

TEST(elevated_request_passes_verb_path_and_timeout_to_launcher)
{
    FakeLauncher launcher;
    RequestElevatedTask(launcher, L"C:\\Vitalis\\Vitalis.exe", ElevatedTaskVerb::Enable);
    CHECK(launcher.lastPath == L"C:\\Vitalis\\Vitalis.exe");
    CHECK(launcher.lastArguments == L"--elevated-task enable");
    CHECK_EQ(launcher.lastTimeout, kHelperTimeoutMs);

    RequestElevatedTask(launcher, L"C:\\Vitalis\\Vitalis.exe", ElevatedTaskVerb::Disable);
    CHECK(launcher.lastArguments == L"--elevated-task disable");
}

TEST(elevated_parse_verb_accepts_only_enable_and_disable)
{
    CHECK(ParseElevatedTaskVerb(L"enable") == std::optional<ElevatedTaskVerb>(ElevatedTaskVerb::Enable));
    CHECK(ParseElevatedTaskVerb(L"disable") == std::optional<ElevatedTaskVerb>(ElevatedTaskVerb::Disable));
    CHECK(!ParseElevatedTaskVerb(L"garbage").has_value());
    CHECK(!ParseElevatedTaskVerb(L"Enable").has_value());
    CHECK(!ParseElevatedTaskVerb(L"enable ").has_value());
    CHECK(!ParseElevatedTaskVerb(L"").has_value());
}

TEST(elevated_find_request_absent_flag_is_not_present)
{
    const ElevatedTaskRequest request = FindElevatedTaskRequest({L"--background", L"--exit-after", L"5"});
    CHECK(!request.present);
    CHECK(!request.verb.has_value());
}

TEST(elevated_find_request_reads_enable_and_disable)
{
    const ElevatedTaskRequest enable = FindElevatedTaskRequest({L"--elevated-task", L"enable"});
    CHECK(enable.present);
    CHECK(enable.verb == std::optional<ElevatedTaskVerb>(ElevatedTaskVerb::Enable));

    const ElevatedTaskRequest disable = FindElevatedTaskRequest({L"--elevated-task", L"disable", L"--background"});
    CHECK(disable.present);
    CHECK(disable.verb == std::optional<ElevatedTaskVerb>(ElevatedTaskVerb::Disable));
}

// A flag without a value, or with an unknown one, is present but has no verb, so the caller reports a usage error.
TEST(elevated_find_request_garbage_or_missing_verb_is_present_without_verb)
{
    const ElevatedTaskRequest missing = FindElevatedTaskRequest({L"--elevated-task"});
    CHECK(missing.present);
    CHECK(!missing.verb.has_value());

    const ElevatedTaskRequest garbage = FindElevatedTaskRequest({L"--elevated-task", L"garbage"});
    CHECK(garbage.present);
    CHECK(!garbage.verb.has_value());
}

TEST(elevated_resident_path_is_beside_the_module)
{
    CHECK(ResidentPathBeside(L"C:\\Program Files\\Vitalis\\VitalisSettings.exe") ==
          L"C:\\Program Files\\Vitalis\\Vitalis.exe");
    CHECK(ResidentPathBeside(L"C:\\Vitalis\\Vitalis.exe") == L"C:\\Vitalis\\Vitalis.exe");
    CHECK(ResidentPathBeside(L"Vitalis.exe").empty());
}

// The settings page reads the state through the task store, with the fixed task path. A failing service is false.
TEST(elevated_query_state_reports_installed_task_and_process_token)
{
    FakeTasks tasks;
    FakeResolver resolver;
    tasks.exists = true;
    tasks.owner = L"DESK\\cassio";
    const ElevationState state = QueryElevationState(tasks, resolver, true, kUserName, kUserSid);
    CHECK(state.taskInstalled);
    CHECK(state.processElevated);
    CHECK(tasks.askedFolder == L"\\Vitalis");
    CHECK(tasks.askedName == L"Vitalis");
}

TEST(elevated_query_state_absent_task_is_not_installed)
{
    FakeTasks tasks;
    FakeResolver resolver;
    tasks.exists = false;
    const ElevationState state = QueryElevationState(tasks, resolver, false, kUserName, kUserSid);
    CHECK(!state.taskInstalled);
    CHECK(!state.processElevated);
}

// Task Scheduler names are machine-wide: the task of another account is not this user's elevated mode.
TEST(elevated_query_state_task_of_another_account_is_not_installed)
{
    FakeTasks tasks;
    FakeResolver resolver;
    tasks.exists = true;
    tasks.owner = L"DESK\\other";
    CHECK(!QueryElevationState(tasks, resolver, true, kUserName, kUserSid).taskInstalled);
}

// Account names are compared without case, as Windows compares them.
TEST(elevated_query_state_owner_is_compared_ignoring_case)
{
    FakeTasks tasks;
    FakeResolver resolver;
    tasks.exists = true;
    tasks.owner = L"DESK\\Cassio";
    CHECK(QueryElevationState(tasks, resolver, true, L"desk\\cassio", kUserSid).taskInstalled);
}

// Without a readable account name or SID the task cannot be matched to this user, so it is not reported as installed.
TEST(elevated_query_state_unknown_user_name_is_not_installed)
{
    FakeTasks tasks;
    FakeResolver resolver;
    tasks.exists = true;
    tasks.owner = L"DESK\\cassio";
    CHECK(!QueryElevationState(tasks, resolver, true, L"", L"").taskInstalled);
}

// The task service may report the owner as a SID instead of an account name. The SID of this user is this user.
TEST(elevated_query_state_owner_sid_of_current_user_is_installed)
{
    FakeTasks tasks;
    FakeResolver resolver;
    tasks.exists = true;
    tasks.owner = L"S-1-5-21-1-2-3-1001";
    CHECK(QueryElevationState(tasks, resolver, true, kUserName, kUserSid).taskInstalled);
}

// The SID of another account is not this user's task, even though this user's SID is passed.
TEST(elevated_query_state_owner_sid_of_another_account_is_not_installed)
{
    FakeTasks tasks;
    FakeResolver resolver;
    tasks.exists = true;
    tasks.owner = L"S-1-5-21-1-2-3-1002";
    CHECK(!QueryElevationState(tasks, resolver, true, kUserName, kUserSid).taskInstalled);
}

// The owner SID is compared without case, as the account name is.
TEST(elevated_query_state_owner_sid_is_compared_ignoring_case)
{
    FakeTasks tasks;
    FakeResolver resolver;
    tasks.exists = true;
    tasks.owner = L"s-1-5-21-1-2-3-1001";
    CHECK(QueryElevationState(tasks, resolver, true, kUserName, kUserSid).taskInstalled);
}

// The SID alone identifies the user: an empty account name never matches, and a matching SID does.
TEST(elevated_query_state_owner_sid_alone_is_installed)
{
    FakeTasks tasks;
    FakeResolver resolver;
    tasks.exists = true;
    tasks.owner = L"S-1-5-21-1-2-3-1001";
    CHECK(QueryElevationState(tasks, resolver, true, L"", kUserSid).taskInstalled);
}

// An owner that is the account name still matches when the SID is passed as well.
TEST(elevated_query_state_owner_name_is_installed_with_sid_passed)
{
    FakeTasks tasks;
    FakeResolver resolver;
    tasks.exists = true;
    tasks.owner = L"DESK\\cassio";
    CHECK(QueryElevationState(tasks, resolver, true, kUserName, kUserSid).taskInstalled);
}

// An empty owner must not match an empty SID: an empty identity is no identity.
TEST(elevated_query_state_empty_owner_does_not_match_empty_sid)
{
    FakeTasks tasks;
    FakeResolver resolver;
    tasks.exists = true;
    tasks.owner = L"";
    CHECK(!QueryElevationState(tasks, resolver, true, kUserName, L"").taskInstalled);
}

// Likewise an empty owner must not match an empty account name.
TEST(elevated_query_state_empty_owner_does_not_match_empty_name)
{
    FakeTasks tasks;
    FakeResolver resolver;
    tasks.exists = true;
    tasks.owner = L"";
    CHECK(!QueryElevationState(tasks, resolver, true, L"", kUserSid).taskInstalled);
}

// The task service reports the owner as a bare user name. The resolver maps it to the SID of this user: installed.
TEST(elevated_query_state_bare_owner_resolving_to_current_sid_is_installed)
{
    FakeTasks tasks;
    FakeResolver resolver;
    tasks.exists = true;
    tasks.owner = L"cassio";
    resolver.sids[L"cassio"] = L"S-1-5-21-1";
    CHECK(QueryElevationState(tasks, resolver, true, L"DESK\\cassio", L"S-1-5-21-1").taskInstalled);
}

// The resolver fails, so the bare owner is compared with the user part of the account name.
TEST(elevated_query_state_bare_owner_matches_user_part_when_unresolved)
{
    FakeTasks tasks;
    FakeResolver resolver;
    tasks.exists = true;
    tasks.owner = L"cassio";
    CHECK(QueryElevationState(tasks, resolver, true, L"DESK\\cassio", L"S-1-5-21-1").taskInstalled);
}

// The owner resolves to the SID of another account, so it is not this user's task, even though the name is the same.
TEST(elevated_query_state_owner_resolving_to_another_sid_is_not_installed)
{
    FakeTasks tasks;
    FakeResolver resolver;
    tasks.exists = true;
    tasks.owner = L"other";
    resolver.sids[L"other"] = L"S-1-5-21-9";
    CHECK(!QueryElevationState(tasks, resolver, true, L"DESK\\cassio", L"S-1-5-21-1").taskInstalled);
}

// The resolver fails, so the owner with a domain is compared with the account name without case.
TEST(elevated_query_state_owner_with_domain_is_compared_ignoring_case_when_unresolved)
{
    FakeTasks tasks;
    FakeResolver resolver;
    tasks.exists = true;
    tasks.owner = L"DESK\\cassio";
    CHECK(QueryElevationState(tasks, resolver, true, L"desk\\CASSIO", kUserSid).taskInstalled);
}

// A bare owner is compared with the whole user part, so a longer name is another user.
TEST(elevated_query_state_bare_owner_with_other_name_is_not_installed)
{
    FakeTasks tasks;
    FakeResolver resolver;
    tasks.exists = true;
    tasks.owner = L"cassio2";
    CHECK(!QueryElevationState(tasks, resolver, true, kUserName, kUserSid).taskInstalled);
}

// The user part fallback applies only to a bare owner: an owner with a domain is compared as a whole.
TEST(elevated_query_state_owner_with_domain_is_not_matched_by_user_part)
{
    FakeTasks tasks;
    FakeResolver resolver;
    tasks.exists = true;
    tasks.owner = L"DESK\\cassio";
    CHECK(!QueryElevationState(tasks, resolver, true, L"OTHER\\cassio", kUserSid).taskInstalled);
}

// An empty helper path fails before anything is launched, as a missing file does.
TEST(elevated_request_empty_path_launches_nothing)
{
    FakeLauncher launcher;
    const ElevatedResult result = RequestElevatedTask(launcher, L"", ElevatedTaskVerb::Disable);
    CHECK(result.status == ElevatedResult::Status::Failed);
    CHECK_EQ(result.exitCode, kExitNotStarted);
    CHECK_EQ(launcher.launches, 0);
}
