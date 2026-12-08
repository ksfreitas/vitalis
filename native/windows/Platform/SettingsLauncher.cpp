#include "SettingsLauncher.h"

#include <windows.h>

#include <cstddef>
#include <string>
#include <utility>

namespace vitalis {
namespace {

// File name of the settings executable, next to Vitalis.exe.
constexpr wchar_t kSettingsExecutableName[] = L"VitalisSettings.exe";

// No console and no window for the settings process; a GUI executable ignores the flag anyway.
constexpr DWORD kStartFlags = CREATE_NO_WINDOW;

// Access of the duplicated primary token of the shell, as CreateProcessWithTokenW needs it.
constexpr DWORD kPrimaryTokenAccess = TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_DUPLICATE | TOKEN_ADJUST_DEFAULT |
                                      TOKEN_ADJUST_SESSIONID;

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

private:
    HANDLE handle_;
};

// Sets error to "<step> failed, error <code>" and returns false. The code is read right after the failing call.
bool StepFailed(std::wstring& error, const wchar_t* step, DWORD code)
{
    error = std::wstring(step) + L" failed, error " + std::to_wstring(code);
    return false;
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

}  // namespace vitalis
