#pragma once
// Optional elevated mode (ADR 0010). The mode is on when the Task Scheduler task \Vitalis\Vitalis exists and its
// principal is the current user. That task starts Vitalis.exe elevated at sign-in. Vitalis has no other elevation: no
// service, no driver and no elevated process that stays running. The helper (Vitalis.exe --elevated-task) runs once for
// each change and exits; when start at login is off it starts the resident elevated itself, directly. The elevation is
// needed only for the per-process network list (ADR 0009).
//
// The functions here are UI-free. The settings process calls QueryElevationState and the Request functions; the
// resident calls IsProcessElevated and ResidentQuitMessage; the helper (Vitalis.exe --elevated-task) runs the logic
// of ElevatedTask.h. The Request functions raise a UAC prompt, so tests never call them and use IElevatedLauncher
// fakes instead. Every call that changes the system sits behind an interface.
#include "SettingsIpc.h"

#include <windows.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vitalis::elevated {

// The task is the one named Vitalis in the folder \Vitalis, so its full path is \Vitalis\Vitalis.
inline constexpr wchar_t kTaskFolder[] = L"\\Vitalis";
inline constexpr wchar_t kTaskName[] = L"Vitalis";

// Exit codes of Vitalis.exe --elevated-task enable|disable (the helper). The helper never returns the two caller-side
// codes below; the Request functions report them when the helper cannot be started or does not finish.
inline constexpr DWORD kExitOk = 0;
inline constexpr DWORD kExitUsage = 3;             // the --elevated-task argument is not enable or disable
inline constexpr DWORD kExitNotElevated = 10;      // the helper was not started elevated; nothing changed
inline constexpr DWORD kExitRegisterFailed = 11;   // the task could not be registered
inline constexpr DWORD kExitDeleteFailed = 12;     // the task or its folder could not be deleted
inline constexpr DWORD kExitStopFailed = 13;       // the running Vitalis did not quit in time
inline constexpr DWORD kExitRunFailed = 14;        // Vitalis could not be started (the task run or the direct start)
inline constexpr DWORD kExitNotStarted = 20;       // caller side: the helper file is missing or could not be started
inline constexpr DWORD kExitTimedOut = 21;         // caller side: the helper did not exit within kHelperTimeoutMs

// How long a Request function waits for the helper, and how long the helper waits for a running resident to quit.
// The enable path may first run the bundled sensor driver installer, which has its own 60 s limit (ADR 0018), so the
// helper gets 150 s: the installer limit plus the task registration and the resident restart.
inline constexpr DWORD kHelperTimeoutMs = 150000;
inline constexpr DWORD kResidentQuitTimeoutMs = 5000;

// The verb of --elevated-task.
enum class ElevatedTaskVerb { Enable, Disable };

// "enable" or "disable", exact and lower case. Nullopt for any other text.
std::optional<ElevatedTaskVerb> ParseElevatedTaskVerb(std::wstring_view text);

// The --elevated-task request of a command line. present is false when the flag is absent. verb is empty when the
// flag has no value or an unknown one.
struct ElevatedTaskRequest {
    bool present = false;
    std::optional<ElevatedTaskVerb> verb;
};

// Looks for --elevated-task in the arguments (the command line without the program name).
ElevatedTaskRequest FindElevatedTaskRequest(const std::vector<std::wstring>& arguments);

// Full path of Vitalis.exe in the folder of moduleExecutablePath (VitalisSettings.exe and Vitalis.exe share a folder).
// Empty when the path has no folder part.
std::wstring ResidentPathBeside(const std::wstring& moduleExecutablePath);

// Registered message "Vitalis.Quit": the resident posts WM_QUIT through its normal shutdown when it receives it.
// 0 when the registration fails; the senders then do nothing.
UINT ResidentQuitMessage();

// The two facts the settings page shows. processElevated comes from the token of this process; taskInstalled from
// the Task Scheduler. Both are read when the page opens, never on the tick.
struct ElevationState {
    bool processElevated = false;
    bool taskInstalled = false;
};

// Task Scheduler operations of the elevated mode. Production uses TaskSchedulerStore (COM); tests use a fake.
// The folder is a full path such as \Vitalis; the name is the task name inside that folder.
class ITaskStore {
public:
    virtual ~ITaskStore() = default;

    // The principal user of the task in userId, as the task service reports it: an account name or a SID. True only
    // when the task exists and its principal was read. Read-only, so no elevation is needed. False on any failure.
    virtual bool TaskOwner(const std::wstring& folder, const std::wstring& name, std::wstring& userId) = 0;

    // Creates or replaces the task from its XML (TASK_CREATE_OR_UPDATE). Creates the folder when it is missing.
    virtual bool RegisterTask(const std::wstring& folder, const std::wstring& name, const std::wstring& xml,
                              std::wstring& error) = 0;

    // Deletes the task. A task that does not exist counts as success.
    virtual bool DeleteTask(const std::wstring& folder, const std::wstring& name, std::wstring& error) = 0;

    // Deletes the folder when it holds no tasks and no subfolders. A missing folder, or a folder that still holds
    // something, counts as success: only a real failure is false.
    virtual bool DeleteFolderIfEmpty(const std::wstring& folder, std::wstring& error) = 0;

    // Starts the task once, now, with the action it has (the task's own arguments).
    virtual bool RunTask(const std::wstring& folder, const std::wstring& name, std::wstring& error) = 0;
};

// ITaskStore over the Task Scheduler 2.0 service of the local machine, as the current user. Each call connects,
// does its work and releases everything; nothing is kept between calls.
class TaskSchedulerStore final : public ITaskStore {
public:
    bool TaskOwner(const std::wstring& folder, const std::wstring& name, std::wstring& userId) override;
    bool RegisterTask(const std::wstring& folder, const std::wstring& name, const std::wstring& xml,
                      std::wstring& error) override;
    bool DeleteTask(const std::wstring& folder, const std::wstring& name, std::wstring& error) override;
    bool DeleteFolderIfEmpty(const std::wstring& folder, std::wstring& error) override;
    bool RunTask(const std::wstring& folder, const std::wstring& name, std::wstring& error) override;
};

// Resolves an account name to its string SID. Production uses LookupAccountResolver; tests use a fake.
// The task service may report the owner as a bare user name, so the owner is resolved before it is compared.
class IAccountResolver {
public:
    virtual ~IAccountResolver() = default;

    // The string SID ("S-1-5-...") of account: an account name such as "DOMAIN\user" or "user", or a SID, which is
    // returned as it is. True only when the SID is known. False on any failure.
    virtual bool SidOf(const std::wstring& account, std::wstring& sidString) = 0;
};

// IAccountResolver over LookupAccountNameW and ConvertSidToStringSidW. Nothing is kept between calls.
class LookupAccountResolver final : public IAccountResolver {
public:
    bool SidOf(const std::wstring& account, std::wstring& sidString) override;
};

// The state of the elevated mode: the token of this process and the task. The test overload takes the facts as inputs:
// userName is the account of this process ("DOMAIN\user") and userSid its string SID ("S-1-5-..."). The task counts as
// installed when the current user owns it. The owner is resolved to a SID through resolver and compared with userSid.
// When it does not resolve, the owner is compared with userName, with userSid and, for a bare owner, with the
// user part of userName (all without case). An empty userName or userSid matches no owner; with both empty
// taskInstalled is false. The production overload reads the facts. A failing task service gives taskInstalled false.
ElevationState QueryElevationState(ITaskStore& tasks, IAccountResolver& resolver, bool processElevated,
                                   const std::wstring& userName, const std::wstring& userSid);
ElevationState QueryElevationState();

// True when the token of this process is elevated (TokenElevation).
bool IsProcessElevated();

// The user name of this process as "DOMAIN\user" (NameSamCompatible). Empty when it cannot be read.
std::wstring CurrentUserSamName();

// The string SID ("S-1-5-...") of the user of this process, read from its token. Empty when it cannot be read.
std::wstring CurrentUserSidString();

// Posts the quit message to the running resident and waits up to timeoutMs for its process to exit. True when no
// resident window exists or the process exited in time; false otherwise.
bool QuitResidentProcess(ipc::IIpcTransport& transport, DWORD timeoutMs);

// Starts a program elevated through the runas verb and waits for it. Production uses ShellElevatedLauncher.
class IElevatedLauncher {
public:
    virtual ~IElevatedLauncher() = default;

    enum class Kind { Finished, Cancelled, NotStarted, TimedOut };
    struct Outcome {
        Kind kind = Kind::NotStarted;
        DWORD exitCode = 0;  // only for Finished
    };

    virtual bool FileExists(const std::wstring& path) = 0;

    // Starts exePath with arguments elevated and waits up to timeoutMs for its exit. Cancelled means the user
    // declined the UAC prompt.
    virtual Outcome RunElevated(const std::wstring& exePath, const std::wstring& arguments, DWORD timeoutMs) = 0;
};

// ShellExecuteExW with the runas verb, SEE_MASK_NOCLOSEPROCESS and a wait on the process handle.
class ShellElevatedLauncher final : public IElevatedLauncher {
public:
    bool FileExists(const std::wstring& path) override;
    Outcome RunElevated(const std::wstring& exePath, const std::wstring& arguments, DWORD timeoutMs) override;
};

// The result of a Request function. exitCode is the helper's exit code, or kExitNotStarted or kExitTimedOut when the
// helper did not run to its end. A cancelled prompt has exitCode 0.
struct ElevatedResult {
    enum class Status { Ok, Cancelled, Failed };
    Status status = Status::Failed;
    DWORD exitCode = 0;
};

// Runs "<residentPath> --elevated-task enable|disable" elevated and maps the outcome to a result. A missing file
// fails before anything is launched.
ElevatedResult RequestElevatedTask(IElevatedLauncher& launcher, const std::wstring& residentPath, ElevatedTaskVerb verb);

// Turns the elevated mode on: the helper registers the task and starts Vitalis elevated. One UAC prompt.
ElevatedResult RequestEnableElevatedMode();

// Turns the elevated mode off: the helper deletes the task and starts Vitalis without elevation. One UAC prompt.
ElevatedResult RequestDisableElevatedMode();

}  // namespace vitalis::elevated
