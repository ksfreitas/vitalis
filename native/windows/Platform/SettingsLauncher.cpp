#include "SettingsLauncher.h"

#include <windows.h>
#include <tlhelp32.h>

#include <chrono>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace vitalis {
namespace {

// File name of the settings executable, next to Vitalis.exe.
constexpr wchar_t kSettingsExecutableName[] = L"VitalisSettings.exe";

// No console and no window for the settings process; a GUI executable ignores the flag anyway.
constexpr DWORD kStartFlags = CREATE_NO_WINDOW;

// Access of the duplicated primary token of the shell, as CreateProcessWithTokenW needs it.
constexpr DWORD kPrimaryTokenAccess = TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_DUPLICATE | TOKEN_ADJUST_DEFAULT |
                                      TOKEN_ADJUST_SESSIONID;

// Upper bound of a process image path (the extended-length path limit), for QueryFullProcessImageNameW.
constexpr std::size_t kMaxImagePathChars = 32768;

// Access of the handle that Find opens for each settings process. The path is read through it, and the wait and the
// end use it later.
constexpr DWORD kSettingsProcessAccess = PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE;

// Closes a handle when it goes out of scope, so every return path releases it.
class HandleGuard final {
public:
    explicit HandleGuard(HANDLE handle = nullptr) : handle_(handle) {}
    ~HandleGuard()
    {
        if (handle_ != nullptr) {
            CloseHandle(handle_);
        }
    }
    HandleGuard(const HandleGuard&) = delete;
    HandleGuard& operator=(const HandleGuard&) = delete;

    HANDLE get() const { return handle_; }
    // For calls that write a handle into an out parameter. Use it on an empty guard only.
    HANDLE* receive() { return &handle_; }
    // Gives the handle away: the guard no longer closes it, and the caller owns the result.
    HANDLE release()
    {
        const HANDLE handle = handle_;
        handle_ = nullptr;
        return handle;
    }

private:
    HANDLE handle_;
};

// Sets error to "<step> failed, error <code>" and returns false. The code is read right after the failing call.
bool StepFailed(std::wstring& error, const wchar_t* step, DWORD code)
{
    error = std::wstring(step) + L" failed, error " + std::to_wstring(code);
    return false;
}

// Equal strings ignoring case, with the ordinal rules, so the result does not depend on the user's locale.
bool EqualIgnoreCase(std::wstring_view a, std::wstring_view b)
{
    if (a.size() != b.size()) {
        return false;
    }
    return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) ==
           CSTR_EQUAL;
}

// The full image path of a process, read through a handle with PROCESS_QUERY_LIMITED_INFORMATION. Empty when the path
// cannot be read.
std::wstring ProcessImagePath(HANDLE process)
{
    std::wstring path(kMaxImagePathChars, L'\0');
    DWORD size = static_cast<DWORD>(path.size());
    if (!QueryFullProcessImageNameW(process, 0, path.data(), &size)) {
        return {};
    }
    path.resize(size);
    return path;
}

// True when processId runs in the given session. A process whose session cannot be read is not in it.
bool InSession(DWORD processId, DWORD session)
{
    DWORD processSession = 0;
    return ProcessIdToSessionId(processId, &processSession) != FALSE && processSession == session;
}

// The request of Win32SettingsProcessControl::RequestClose, read by the EnumWindows callback.
struct CloseRequest {
    DWORD processId;
};

// EnumWindows callback: posts WM_CLOSE to every top-level window of the process in lParam, visible or not.
BOOL CALLBACK PostCloseToProcessWindows(HWND window, LPARAM lParam)
{
    const CloseRequest* request = reinterpret_cast<const CloseRequest*>(lParam);
    DWORD owner = 0;
    GetWindowThreadProcessId(window, &owner);
    if (owner == request->processId) {
        PostMessageW(window, WM_CLOSE, 0, 0);
    }
    return TRUE;
}

}  // namespace

bool CreateProcessLauncher::Start(const std::wstring& applicationPath, const std::wstring& commandLine,
                                  const std::wstring& workingDirectory, std::wstring& error)
{
    // CreateProcessW may write into the command line, so it gets a writable copy.
    std::wstring command = commandLine;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION info{};
    const BOOL created = CreateProcessW(applicationPath.c_str(), command.data(), nullptr, nullptr, FALSE,
                                        kStartFlags, nullptr, workingDirectory.c_str(), &startup, &info);
    if (!created) {
        // Read the code before anything else can overwrite it.
        const DWORD code = GetLastError();
        error = L"CreateProcessW failed, error " + std::to_wstring(code);
        return false;
    }
    CloseHandle(info.hThread);
    CloseHandle(info.hProcess);
    return true;
}

std::wstring SettingsFolder(const std::wstring& residentExecutablePath)
{
    const std::size_t separator = residentExecutablePath.find_last_of(L"\\/");
    if (separator == std::wstring::npos) {
        return {};
    }
    return residentExecutablePath.substr(0, separator + 1);
}

std::wstring SettingsExecutablePath(const std::wstring& residentExecutablePath)
{
    const std::wstring folder = SettingsFolder(residentExecutablePath);
    if (folder.empty()) {
        return {};
    }
    return folder + kSettingsExecutableName;
}

std::wstring SettingsCommandLine(const std::wstring& settingsExecutablePath, ipc::SettingsPage page)
{
    std::wstring line = L"\"";
    line += settingsExecutablePath;
    line += L"\" --page ";
    line += ipc::SettingsPageName(page);
    return line;
}

ipc::SettingsPage SettingsPageForRequest(WPARAM index)
{
    return ipc::SettingsPageFromIndex(index).value_or(ipc::SettingsPage::General);
}

SettingsLauncher::SettingsLauncher(IProcessLauncher& launcher, std::wstring residentExecutablePath)
    : launcher_(launcher), residentExecutablePath_(std::move(residentExecutablePath))
{
}

bool SettingsLauncher::Open(ipc::SettingsPage page, std::wstring& error)
{
    const std::wstring settingsPath = SettingsExecutablePath(residentExecutablePath_);
    if (settingsPath.empty()) {
        // The path itself is not logged; the caller writes this text as it is.
        error = L"the executable path is unknown";
        return false;
    }
    return launcher_.Start(settingsPath, SettingsCommandLine(settingsPath, page), SettingsFolder(residentExecutablePath_), error);
}

SettingsRoute SettingsRouteFor(bool residentElevated)
{
    return residentElevated ? SettingsRoute::ViaShellToken : SettingsRoute::Direct;
}

bool ShellTokenProcessLauncher::Start(const std::wstring& applicationPath, const std::wstring& commandLine,
                                      const std::wstring& workingDirectory, std::wstring& error)
{
    // The shell runs unelevated, so its primary token is an unelevated token of the same user. The new process gets
    // that token and never the administrator token of this process.
    const HWND shellWindow = GetShellWindow();
    if (shellWindow == nullptr) {
        error = L"no shell window";
        return false;
    }
    DWORD shellProcessId = 0;
    if (GetWindowThreadProcessId(shellWindow, &shellProcessId) == 0 || shellProcessId == 0) {
        return StepFailed(error, L"GetWindowThreadProcessId", GetLastError());
    }
    const HandleGuard shellProcess(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, shellProcessId));
    if (shellProcess.get() == nullptr) {
        return StepFailed(error, L"OpenProcess", GetLastError());
    }
    HandleGuard shellToken;
    if (!OpenProcessToken(shellProcess.get(), TOKEN_DUPLICATE, shellToken.receive())) {
        return StepFailed(error, L"OpenProcessToken", GetLastError());
    }
    HandleGuard primaryToken;
    if (!DuplicateTokenEx(shellToken.get(), kPrimaryTokenAccess, nullptr, SecurityImpersonation, TokenPrimary,
                          primaryToken.receive())) {
        return StepFailed(error, L"DuplicateTokenEx", GetLastError());
    }
    // CreateProcessWithTokenW may write into the command line, so it gets a writable copy.
    std::wstring command = commandLine;
    STARTUPINFOW startupInfo{};
    startupInfo.cb = sizeof(startupInfo);
    // The settings window belongs on the interactive desktop of the user.
    startupInfo.lpDesktop = const_cast<wchar_t*>(L"winsta0\\default");
    PROCESS_INFORMATION processInfo{};
    if (!CreateProcessWithTokenW(primaryToken.get(), 0, applicationPath.c_str(), command.data(), 0, nullptr,
                                 workingDirectory.c_str(), &startupInfo, &processInfo)) {
        return StepFailed(error, L"CreateProcessWithTokenW", GetLastError());
    }
    CloseHandle(processInfo.hThread);
    CloseHandle(processInfo.hProcess);
    return true;
}

RouteByElevationLauncher::RouteByElevationLauncher(IProcessLauncher& direct, IProcessLauncher& viaShellToken,
                                                   bool residentElevated)
    : direct_(direct), viaShellToken_(viaShellToken), residentElevated_(residentElevated)
{
}

bool RouteByElevationLauncher::Start(const std::wstring& applicationPath, const std::wstring& commandLine,
                                     const std::wstring& workingDirectory, std::wstring& error)
{
    if (SettingsRouteFor(residentElevated_) == SettingsRoute::ViaShellToken) {
        return viaShellToken_.Start(applicationPath, commandLine, workingDirectory, error);
    }
    return direct_.Start(applicationPath, commandLine, workingDirectory, error);
}

SettingsStopResult StopSettingsProcesses(ISettingsProcessControl& control, const std::wstring& residentExecutablePath,
                                         DWORD graceMs)
{
    SettingsStopResult result;
    const std::wstring settingsPath = SettingsExecutablePath(residentExecutablePath);
    if (settingsPath.empty()) {
        return result;
    }
    const std::vector<DWORD> ids = control.Find(settingsPath);
    result.found = ids.size();
    // Every process gets its request before the first wait, so the windows of all of them close at the same time.
    for (const DWORD id : ids) {
        control.RequestClose(id);
    }
    // One grace period for all of them: each wait gets what is left of it, so the stop takes at most graceMs.
    const auto start = std::chrono::steady_clock::now();
    for (const DWORD id : ids) {
        const auto elapsed = std::chrono::steady_clock::now() - start;
        const long long elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
        DWORD remaining = 0;
        if (elapsedMs < static_cast<long long>(graceMs)) {
            remaining = graceMs - static_cast<DWORD>(elapsedMs);
        }
        if (control.WaitForExit(id, remaining)) {
            ++result.closed;
        } else if (control.Terminate(id)) {
            ++result.terminated;
        } else {
            ++result.failed;
        }
    }
    return result;
}

void Win32SettingsProcessControl::HeldProcesses::Clear()
{
    for (const Entry& entry : entries_) {
        CloseHandle(entry.handle);
    }
    entries_.clear();
}

Win32SettingsProcessControl::HeldProcesses::~HeldProcesses()
{
    Clear();
}

void Win32SettingsProcessControl::HeldProcesses::Add(DWORD processId, HANDLE handle)
{
    entries_.push_back(Entry{processId, handle});
}

HANDLE Win32SettingsProcessControl::HeldProcesses::Get(DWORD processId) const
{
    for (const Entry& entry : entries_) {
        if (entry.id == processId) {
            return entry.handle;
        }
    }
    return nullptr;
}

std::vector<DWORD> Win32SettingsProcessControl::Find(const std::wstring& settingsExecutablePath)
{
    // The handles of an earlier Find are released first, so the list holds only the processes of this call.
    held_.Clear();
    std::vector<DWORD> ids;
    const HANDLE snapshotHandle = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshotHandle == INVALID_HANDLE_VALUE) {
        return ids;
    }
    const HandleGuard snapshot(snapshotHandle);
    // Only the processes of the session of this process match. Without that session, none does.
    DWORD ownSession = 0;
    const bool ownSessionKnown = ProcessIdToSessionId(GetCurrentProcessId(), &ownSession) != FALSE;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot.get(), &entry); more != FALSE;
         more = Process32NextW(snapshot.get(), &entry)) {
        if (!EqualIgnoreCase(std::wstring_view(entry.szExeFile), kSettingsExecutableName)) {
            continue;
        }
        // Opened once: this handle reads the path and, when the process matches, is kept for the wait and the end.
        HandleGuard process(OpenProcess(kSettingsProcessAccess, FALSE, entry.th32ProcessID));
        if (process.get() == nullptr) {
            continue;
        }
        if (!EqualIgnoreCase(ProcessImagePath(process.get()), settingsExecutablePath) || !ownSessionKnown ||
            !InSession(entry.th32ProcessID, ownSession)) {
            continue;
        }
        held_.Add(entry.th32ProcessID, process.release());
        ids.push_back(entry.th32ProcessID);
    }
    return ids;
}

void Win32SettingsProcessControl::RequestClose(DWORD processId)
{
    CloseRequest request{processId};
    EnumWindows(PostCloseToProcessWindows, reinterpret_cast<LPARAM>(&request));
}

bool Win32SettingsProcessControl::WaitForExit(DWORD processId, DWORD timeoutMs)
{
    const HANDLE process = held_.Get(processId);
    if (process == nullptr) {
        // No handle is held for this id, so there is nothing to wait for.
        return true;
    }
    return WaitForSingleObject(process, timeoutMs) == WAIT_OBJECT_0;
}

bool Win32SettingsProcessControl::Terminate(DWORD processId)
{
    const HANDLE process = held_.Get(processId);
    if (process == nullptr) {
        return false;
    }
    return TerminateProcess(process, 0) != FALSE;
}

}  // namespace vitalis
