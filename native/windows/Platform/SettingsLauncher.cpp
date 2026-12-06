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

}  // namespace vitalis
