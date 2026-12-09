#pragma once
// Pure part of the optional elevated mode (ADR 0010): the logon task XML, the start decision of the resident, the
// single-instance decision and the flows of the helper (Vitalis.exe --elevated-task). No Win32 call that changes the
// system is made here; every such call goes through IElevatedHelperHost or ITaskStore, so the tests run each branch
// with fakes.
#include "ElevatedMode.h"
#include "Log.h"
#include "SensorDriverInstall.h"

#include <windows.h>

#include <optional>
#include <string>

namespace vitalis::elevated {

// The Task Scheduler XML of the logon task (schema 1.2). The task starts "<exePath>" --background at the sign-in of
// userName, elevated (RunLevel HighestAvailable). description is the Description the Task Scheduler shows; the shell
// passes its localized text. XML-special characters in the paths, the user name and the description are escaped.
// Lines end with LF. The working folder is the folder of exePath without its trailing separator.
std::wstring BuildLogonTaskXml(const std::wstring& exePath, const std::wstring& userName,
                               const std::wstring& description);

// What the resident does at its start, given the task, the setting and the command line (ADR 0010, table C).
struct StartInputs {
    bool taskInstalled = false;
    bool startAtLogin = true;          // the settings value; true when the settings cannot be read
    bool launchedWithBackground = false;
    bool processElevated = false;
};

enum class StartAction { Run, ExitSilently };
// Write: the Run value must hold the expected command. Remove: the Run value must be absent.
enum class RunValueAction { Write, Remove };

struct StartPlan {
    StartAction action = StartAction::Run;
    RunValueAction runValue = RunValueAction::Remove;
};

// Without the task: Run, and the Run value follows the setting (the background flag is accepted and ignored, as before).
// With the task: the Run value stays absent. A --background start runs only when it is elevated and the setting is on;
// the task starts the elevated copy at sign-in, so a non-elevated or switched-off background start exits silently.
// A start without --background always runs.
StartPlan PlanStart(const StartInputs& inputs);

// Single-instance decision from the result of CreateMutexW on Local\Vitalis.Resident (ADR 0010, mutex ACL). created is
// true when the handle is valid; lastError is GetLastError() read right after the call. ERROR_ALREADY_EXISTS and
// ERROR_ACCESS_DENIED both mean another instance of this user holds the mutex. Any other failure runs as the first.
bool FirstInstanceFromMutex(bool created, DWORD lastError);

// What the helper needs from the system. The production implementation is in Host/ElevatedTaskCli.cpp.
class IElevatedHelperHost {
public:
    virtual ~IElevatedHelperHost() = default;

    virtual bool ProcessElevated() = 0;
    // "DOMAIN\user" of the invoking user, empty when unknown.
    virtual std::wstring UserName() = 0;
    // Full path of Vitalis.exe.
    virtual std::wstring ResidentPath() = 0;
    // The Description of the logon task in the language of the system (a shell string).
    virtual std::wstring TaskDescription() = 0;
    virtual ITaskStore& Tasks() = 0;
    // The PawnIO registry and installer runner of the sensor driver step (SensorDriverInstall.h). Production
    // implementations are in Host/ElevatedTaskCli.cpp.
    virtual ISensorDriverRegistry& SensorDriverRegistry() = 0;
    virtual IInstallerRunner& InstallerRunner() = 0;
    // The installer check of the sensor driver step. The production check is the default, so the production host
    // needs no override; the tests override it with a fake.
    virtual IInstallerVerifier& InstallerVerifier() { return ProductionInstallerVerifier(); }
    // Quits the running resident, if any, and waits up to timeoutMs. True when none runs or it exited.
    virtual bool QuitResident(DWORD timeoutMs) = 0;
    // The start-at-login setting; nullopt when the settings cannot be read.
    virtual std::optional<bool> StartAtLogin() = 0;
    // true: the Run value holds the expected command for exePath. false: the Run value is removed.
    virtual bool SetRunValue(bool wanted, std::wstring& error) = 0;
    // Starts exePath without --background, as an elevated child of this helper.
    virtual bool StartElevatedDirect(const std::wstring& exePath, std::wstring& error) = 0;
    // Starts exePath without --background and without elevation, with the token of the shell.
    virtual bool StartUnelevated(const std::wstring& exePath, std::wstring& error) = 0;
    // Diagnostics for Vitalis.log. Messages never hold a command line or a user name.
    virtual void Record(LogLevel level, const std::string& message) = 0;
};

// Runs the helper for enable or disable and returns its exit code (the kExit values of ElevatedMode.h).
//   enable:  not elevated -> 10. Ensure the PawnIO sensor driver first (EnsureSensorDriver; logged only, it never changes
//            the code). Register the task (11). Remove the Run value. Quit the running resident (13). Run the
//            task when start at login is on, else start Vitalis directly (14). On 13 or 14 the registration is rolled
//            back, and on 14 Vitalis is started without elevation. Otherwise 0.
//   disable: not elevated -> 10. Quit the running resident (13). Delete the task (12). An empty folder that cannot be
//            deleted is logged and gives 12 after the rest: restore the Run value when start at login is on, and start
//            Vitalis without elevation (14). Otherwise 0.
DWORD RunElevatedTask(ElevatedTaskVerb verb, IElevatedHelperHost& host);

}  // namespace vitalis::elevated
