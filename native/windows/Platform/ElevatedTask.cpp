#include "ElevatedTask.h"

#include <windows.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace vitalis::elevated {
namespace {

// The five XML-special characters, escaped so that a path or a user name cannot break the document.
std::wstring XmlEscape(std::wstring_view text)
{
    std::wstring out;
    out.reserve(text.size());
    for (const wchar_t c : text) {
        switch (c) {
        case L'&':
            out += L"&amp;";
            break;
        case L'<':
            out += L"&lt;";
            break;
        case L'>':
            out += L"&gt;";
            break;
        case L'"':
            out += L"&quot;";
            break;
        case L'\'':
            out += L"&apos;";
            break;
        default:
            out.push_back(c);
            break;
        }
    }
    return out;
}

// The folder part of a path, without the separator. Empty when the path has none.
std::wstring FolderOf(const std::wstring& path)
{
    const std::size_t separator = path.find_last_of(L"\\/");
    if (separator == std::wstring::npos) {
        return {};
    }
    return path.substr(0, separator);
}

// UTF-16 to UTF-8 for the log lines. Empty for empty or invalid input.
std::string ToUtf8(const std::wstring& text)
{
    if (text.empty()) {
        return {};
    }
    const int length = static_cast<int>(text.size());
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        return {};
    }
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), length, out.data(), size, nullptr, nullptr);
    return out;
}

// Undoes the registration: the task is deleted and, when the start at login setting is on, the Run value is restored,
// so the state matches the running copy again.
void RollBackRegistration(IElevatedHelperHost& host, bool startAtLogin)
{
    std::wstring error;
    if (!host.Tasks().DeleteTask(kTaskFolder, kTaskName, error)) {
        host.Record(LogLevel::Error, "elevated mode: the task could not be removed while rolling back: " + ToUtf8(error));
    }
    if (startAtLogin && !host.SetRunValue(true, error)) {
        host.Record(LogLevel::Error,
                    "elevated mode: the Run value could not be restored while rolling back: " + ToUtf8(error));
    }
}

// The sensor driver step logs through the host's diagnostics, so its lines land in the same vitalis.log.
class HostLog final : public ILog {
public:
    explicit HostLog(IElevatedHelperHost& host) : host_(host) {}

    void Record(LogLevel level, const std::string& message) override { host_.Record(level, message); }

private:
    IElevatedHelperHost& host_;
};

// The bundled PawnIO installer, in the pawnio folder beside Vitalis.exe (architecture Decision 14).
std::wstring SensorInstallerPath(const std::wstring& exePath)
{
    return FolderOf(exePath) + L"\\pawnio\\PawnIO_setup.exe";
}

DWORD RunEnable(IElevatedHelperHost& host)
{
    const std::wstring exePath = host.ResidentPath();
    const std::wstring user = host.UserName();
    std::wstring error;
    if (exePath.empty() || user.empty()) {
        host.Record(LogLevel::Error, "elevated mode: the executable path or the user name is unknown; nothing changed");
        return kExitRegisterFailed;
    }
    // The sensor driver step (ADR 0018, ADR 0010 amendment of 2026-12-08) runs before anything else changes. It only
    // logs its outcome, so a failed install never fails the enable.
    HostLog hostLog(host);
    EnsureSensorDriver(host.SensorDriverRegistry(), host.InstallerRunner(), host.InstallerVerifier(),
                       SensorInstallerPath(exePath), hostLog);

    const std::wstring xml = BuildLogonTaskXml(exePath, user, host.TaskDescription());
    if (!host.Tasks().RegisterTask(kTaskFolder, kTaskName, xml, error)) {
        host.Record(LogLevel::Error, "elevated mode: the task could not be registered: " + ToUtf8(error));
        return kExitRegisterFailed;
    }
    host.Record(LogLevel::Info, "elevated mode: task registered");

    // The Run value of this user would start a second copy at sign-in, without elevation. A failure is logged only:
    // the single-instance mutex keeps one resident per session.
    if (!host.SetRunValue(false, error)) {
        host.Record(LogLevel::Error, "elevated mode: the Run value could not be removed: " + ToUtf8(error));
    }
    const bool startAtLogin = host.StartAtLogin().value_or(true);

    if (!host.QuitResident(kResidentQuitTimeoutMs)) {
        host.Record(LogLevel::Error, "elevated mode: the running Vitalis did not quit in time; rolled back");
        RollBackRegistration(host, startAtLogin);
        return kExitStopFailed;
    }
    host.Record(LogLevel::Info, "elevated mode: running copy quit");

    // With the setting on, the task starts the copy with --background, which runs because the setting is on. With the
    // setting off that start would exit at once, so the copy is started directly, without --background.
    const bool started = startAtLogin ? host.Tasks().RunTask(kTaskFolder, kTaskName, error)
                                      : host.StartElevatedDirect(exePath, error);
    if (!started) {
        host.Record(LogLevel::Error, "elevated mode: Vitalis could not be started elevated: " + ToUtf8(error));
        RollBackRegistration(host, startAtLogin);
        std::wstring unelevatedError;
        if (!host.StartUnelevated(exePath, unelevatedError)) {
            host.Record(LogLevel::Error, "elevated mode: Vitalis could not be started without elevation: " +
                                             ToUtf8(unelevatedError));
        }
        return kExitRunFailed;
    }
    host.Record(LogLevel::Info, startAtLogin ? "elevated mode: on; the task started Vitalis"
                                             : "elevated mode: on; Vitalis started directly");
    return kExitOk;
}

DWORD RunDisable(IElevatedHelperHost& host)
{
    const std::wstring exePath = host.ResidentPath();
    std::wstring error;
    // Nothing has changed yet, so a copy that does not quit leaves the state as it was.
    if (!host.QuitResident(kResidentQuitTimeoutMs)) {
        host.Record(LogLevel::Error, "elevated mode: the running Vitalis did not quit in time; nothing changed");
        return kExitStopFailed;
    }
    host.Record(LogLevel::Info, "elevated mode: running copy quit");

    if (!host.Tasks().DeleteTask(kTaskFolder, kTaskName, error)) {
        host.Record(LogLevel::Error, "elevated mode: the task could not be deleted: " + ToUtf8(error));
        // The user still gets the tray icons; the task stays and the mode stays on.
        std::wstring startError;
        if (!host.StartUnelevated(exePath, startError)) {
            host.Record(LogLevel::Error, "elevated mode: Vitalis could not be started: " + ToUtf8(startError));
        }
        return kExitDeleteFailed;
    }
    // The task is gone, so the mode is off whatever happens to its folder. A folder that cannot be deleted is logged
    // and reported as kExitDeleteFailed, but only after the logon start and the start without elevation have run.
    const bool folderDeleted = host.Tasks().DeleteFolderIfEmpty(kTaskFolder, error);
    if (!folderDeleted) {
        host.Record(LogLevel::Error, "elevated mode: the task folder could not be deleted: " + ToUtf8(error));
    }
    host.Record(LogLevel::Info, "elevated mode: task deleted");

    // The logon start returns to the Run value when the setting asks for it.
    if (host.StartAtLogin().value_or(true) && !host.SetRunValue(true, error)) {
        host.Record(LogLevel::Error, "elevated mode: the Run value could not be restored: " + ToUtf8(error));
    }

    if (!host.StartUnelevated(exePath, error)) {
        host.Record(LogLevel::Error, "elevated mode: Vitalis could not be started without elevation: " + ToUtf8(error));
        return kExitRunFailed;
    }
    host.Record(LogLevel::Info, "elevated mode: off; Vitalis started without elevation");
    return folderDeleted ? kExitOk : kExitDeleteFailed;
}

}  // namespace

std::wstring BuildLogonTaskXml(const std::wstring& exePath, const std::wstring& userName,
                               const std::wstring& description)
{
    const std::wstring user = XmlEscape(userName);
    const std::wstring command = XmlEscape(exePath);
    const std::wstring folder = XmlEscape(FolderOf(exePath));
    const std::wstring text = XmlEscape(description);

    std::wstring xml;
    xml += L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\n";
    xml += L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\n";
    xml += L"  <RegistrationInfo>\n";
    xml += L"    <Description>" + text + L"</Description>\n";
    xml += L"  </RegistrationInfo>\n";
    xml += L"  <Triggers>\n";
    xml += L"    <LogonTrigger>\n";
    xml += L"      <Enabled>true</Enabled>\n";
    xml += L"      <UserId>" + user + L"</UserId>\n";
    xml += L"    </LogonTrigger>\n";
    xml += L"  </Triggers>\n";
    xml += L"  <Principals>\n";
    xml += L"    <Principal id=\"Author\">\n";
    xml += L"      <UserId>" + user + L"</UserId>\n";
    xml += L"      <LogonType>InteractiveToken</LogonType>\n";
    xml += L"      <RunLevel>HighestAvailable</RunLevel>\n";
    xml += L"    </Principal>\n";
    xml += L"  </Principals>\n";
    xml += L"  <Settings>\n";
    xml += L"    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>\n";
    xml += L"    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>\n";
    xml += L"    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>\n";
    xml += L"    <AllowHardTerminate>true</AllowHardTerminate>\n";
    xml += L"    <StartWhenAvailable>true</StartWhenAvailable>\n";
    xml += L"    <Enabled>true</Enabled>\n";
    xml += L"    <Hidden>false</Hidden>\n";
    xml += L"    <ExecutionTimeLimit>PT0S</ExecutionTimeLimit>\n";
    xml += L"    <Priority>7</Priority>\n";
    xml += L"  </Settings>\n";
    xml += L"  <Actions Context=\"Author\">\n";
    xml += L"    <Exec>\n";
    xml += L"      <Command>" + command + L"</Command>\n";
    xml += L"      <Arguments>--background</Arguments>\n";
    xml += L"      <WorkingDirectory>" + folder + L"</WorkingDirectory>\n";
    xml += L"    </Exec>\n";
    xml += L"  </Actions>\n";
    xml += L"</Task>\n";
    return xml;
}

StartPlan PlanStart(const StartInputs& inputs)
{
    StartPlan plan;
    if (!inputs.taskInstalled) {
        // Unchanged behavior: the Run value follows the setting, and the background flag is accepted and ignored.
        plan.action = StartAction::Run;
        plan.runValue = inputs.startAtLogin ? RunValueAction::Write : RunValueAction::Remove;
        return plan;
    }
    // The task owns the Run value: it stays absent.
    plan.runValue = RunValueAction::Remove;
    // The logon start of the task is the background start. It runs only when it is elevated and the setting is on;
    // a non-elevated background start would be a second copy, so it leaves the start to the task.
    const bool background = inputs.launchedWithBackground;
    plan.action = (background && (!inputs.processElevated || !inputs.startAtLogin)) ? StartAction::ExitSilently
                                                                                      : StartAction::Run;
    return plan;
}

bool FirstInstanceFromMutex(bool created, DWORD lastError)
{
    if (created) {
        return lastError != ERROR_ALREADY_EXISTS;
    }
    // The mutex exists and its security descriptor does not let this process open it: an instance of this user holds it.
    if (lastError == ERROR_ACCESS_DENIED) {
        return false;
    }
    // No guard could be made at all, so this process runs as the first one, as before the guard was tightened.
    return true;
}

DWORD RunElevatedTask(ElevatedTaskVerb verb, IElevatedHelperHost& host)
{
    if (!host.ProcessElevated()) {
        host.Record(LogLevel::Error, "elevated mode: the helper is not elevated; nothing changed");
        return kExitNotElevated;
    }
    return verb == ElevatedTaskVerb::Enable ? RunEnable(host) : RunDisable(host);
}

}  // namespace vitalis::elevated
