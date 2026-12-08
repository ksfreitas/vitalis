#pragma once
// Starts VitalisSettings.exe for the resident process (T106, FR-025, US-007). The executable path, the command
// line and the page choice are built here without any UI. The process start itself is behind IProcessLauncher,
// so the tests substitute a fake and never start a process.
#include "SettingsIpc.h"

#include <windows.h>

#include <string>

namespace vitalis {

// Starts a program without a shell, a console or a window. Production uses CreateProcessLauncher; tests use a fake.
class IProcessLauncher {
public:
    virtual ~IProcessLauncher() = default;

    // Starts applicationPath with commandLine (quoted, as CreateProcessW takes it) and workingDirectory as the
    // current directory. Returns false when the process cannot be started; error then holds the reason. The reason
    // never contains a path or a command line, because the log must not hold them.
    virtual bool Start(const std::wstring& applicationPath, const std::wstring& commandLine,
                       const std::wstring& workingDirectory, std::wstring& error) = 0;
};

// CreateProcessW with no shell, no console and the environment of this process, so VITALIS_DATA_DIR reaches the
// settings process. The process and thread handles are closed at once; nothing waits for the child.
class CreateProcessLauncher final : public IProcessLauncher {
public:
    bool Start(const std::wstring& applicationPath, const std::wstring& commandLine,
               const std::wstring& workingDirectory, std::wstring& error) override;
};

// The folder of the given executable path with its trailing separator, for example "C:\Vitalis\". Empty when the
// path has no folder part.
std::wstring SettingsFolder(const std::wstring& residentExecutablePath);

// Full path of VitalisSettings.exe in the same folder as the resident executable. Empty when the path has no folder.
std::wstring SettingsExecutablePath(const std::wstring& residentExecutablePath);

// The command line of the settings process: "<path>" --page <name>. The path is quoted, so spaces survive.
std::wstring SettingsCommandLine(const std::wstring& settingsExecutablePath, ipc::SettingsPage page);

// The page of a Vitalis.OpenSettings request. The index in wParam is the page; 0 and any index outside the pages
// give the general page.
ipc::SettingsPage SettingsPageForRequest(WPARAM index);

// Starts the settings process on a page (the context menu, or a second start of Vitalis.exe).
class SettingsLauncher {
public:
    // launcher must outlive this object. residentExecutablePath is the full path of Vitalis.exe.
    SettingsLauncher(IProcessLauncher& launcher, std::wstring residentExecutablePath);

    // Starts VitalisSettings.exe --page <name> with the settings folder as the current directory. Returns false and
    // sets error when the executable path is unknown or the process cannot be started. Nothing is started then.
    bool Open(ipc::SettingsPage page, std::wstring& error);

private:
    IProcessLauncher& launcher_;
    std::wstring residentExecutablePath_;
};

// The start route of the settings process (ADR 0010, D3). Direct is CreateProcess in this process; ViaShellToken starts
// the settings process with the token of the shell, so it runs unelevated and not with this process's elevation.
enum class SettingsRoute { Direct, ViaShellToken };

// An elevated resident must not start the settings window elevated: that window would run with the administrator
// token. Only an elevated resident takes the shell-token route.
SettingsRoute SettingsRouteFor(bool residentElevated);

// Starts a program with the duplicated primary token of the shell (explorer.exe) through CreateProcessWithTokenW.
// commandLine is the argument string ('"<path>" --page <name>') and reaches the program; the path is in commandLine too.
// explorer.exe is not used for this, because it does not pass arguments to a program: it opens a folder for the text.
// The call needs SeImpersonatePrivilege, which an elevated administrator token has.
class ShellTokenProcessLauncher final : public IProcessLauncher {
public:
    bool Start(const std::wstring& applicationPath, const std::wstring& commandLine,
               const std::wstring& workingDirectory, std::wstring& error) override;
};

// Picks the route for each start: the direct launcher, or the shell-token launcher when the resident is elevated.
// Both launchers must outlive this object.
class RouteByElevationLauncher final : public IProcessLauncher {
public:
    RouteByElevationLauncher(IProcessLauncher& direct, IProcessLauncher& viaShellToken, bool residentElevated);

    bool Start(const std::wstring& applicationPath, const std::wstring& commandLine,
               const std::wstring& workingDirectory, std::wstring& error) override;

private:
    IProcessLauncher& direct_;
    IProcessLauncher& viaShellToken_;
    bool residentElevated_;
};

}  // namespace vitalis
