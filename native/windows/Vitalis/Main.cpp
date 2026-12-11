// Entry point of the resident process, Vitalis.exe (T080).
//
// Command line:
//   --background        accepted for the start-at-login entry; there is no main window, so nothing changes. With the
//                       elevated mode task present (ADR 0010) the start exits at once unless it is elevated and the
//                       start-at-login setting is on.
//   --elevated-task enable|disable  helper of the optional elevated mode (ADR 0010). It needs elevation, creates no
//                       window and no tray icon, and runs before the single-instance check. Exit codes: see
//                       Platform/ElevatedMode.h; 3 for any other argument.
//   --exit-after <s>    diagnostic for automated runs: the process exits after that many seconds.
//   --debug-open-panel <module>  diagnostic: opens the panel of that module (cpu, gpu, mem, disk, net, tmp)
//                       at start, anchored to the first tray icon, and keeps it open until
//                       --exit-after or quit. Used to check the panel window without a click on the tray icon.
//   --debug-open-menu   diagnostic: opens the tray context menu at start, above the primary taskbar, until it
//                       closes (Escape, a click outside, an item) or --exit-after ends the run.
//   --render-panel <module> --out <file.png> [--dpi N] [--theme dark|light] [--fixture <name|file.json>]
//                       [--range 0..4] [--locale pt-BR|en-US] [--lang pt-BR|en-US]  offscreen panel renderer: writes one
//                       PNG of a panel and exits. It needs no window, display, core or data folder, and it runs
//                       before the single-instance check. Options and exit codes: Host/PanelSnapshotOptions.h (3 for a
//                       command line error, 1 when the render fails).
//   --render-row-graph <module> --row <n> --out <file.png> [--dpi N] [--theme dark|light] [--fixture <name|file.json>]
//                       [--locale pt-BR|en-US] [--lang pt-BR|en-US]  offscreen floating row chart: writes the PNG of one
//                       row of the panel (the rows with a history, numbers first) with a synthetic history, and exits.
//                       The same rules and exit codes as --render-panel: Host/PanelSnapshotOptions.h.
//
// Environment:
//   VITALIS_NO_LOGIN_ITEM=1  the Run value HKCU\Software\Microsoft\Windows\CurrentVersion\Run\Vitalis is
//                            never read or written. Set it in every automated run and test, so that no
//                            start-at-login entry is left behind on the developer's machine.
//   VITALIS_DATA_DIR=<folder>  diagnostic: the data folder (settings, state, history, log) is this folder
//                            instead of %LOCALAPPDATA%\Vitalis. Automated runs use a temporary folder.
//                            The known-folder API ignores the LOCALAPPDATA variable, so this is the override.
//
// Exit codes: 0 for a normal exit and for a second start; 1 for a window, tray or message loop failure;
// 2 when the data folder or the core could not start (no tray, no message boxes).
#include "Host/App.h"
#include "Host/ElevatedTaskCli.h"
#include "Host/MessageWindow.h"
#include "Host/PanelSnapshot.h"
#include "Platform/AppPaths.h"
#include "Platform/ElevatedMode.h"

#include <windows.h>
#include <shellapi.h>

#include <cstdint>
#include <cwchar>
#include <exception>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

// A plain decimal number of seconds. Signs, spaces, fractions and trailing text give nullopt.
std::optional<std::uint32_t> ParseSeconds(const wchar_t* text)
{
    if (text == nullptr || text[0] < L'0' || text[0] > L'9') {
        return std::nullopt;
    }
    wchar_t* end = nullptr;
    const unsigned long value = std::wcstoul(text, &end, 10);
    if (end == text || *end != L'\0') {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(value);
}

// A module code: ASCII lowercase letters, 1 to 16 characters (cpu, gpu, mem, ...). Anything else gives nullopt.
std::optional<std::string> ParseModuleCode(const wchar_t* text)
{
    if (text == nullptr) {
        return std::nullopt;
    }
    std::string code;
    for (const wchar_t* c = text; *c != L'\0'; ++c) {
        if (*c < L'a' || *c > L'z' || code.size() >= 16) {
            return std::nullopt;
        }
        code.push_back(static_cast<char>(*c));
    }
    if (code.empty()) {
        return std::nullopt;
    }
    return code;
}

vitalis::host::AppOptions ParseCommandLine()
{
    vitalis::host::AppOptions options;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == nullptr) {
        return options;
    }
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view arg = argv[i];
        if (arg == L"--background") {
            options.background = true;
        } else if (arg == L"--exit-after" && i + 1 < argc) {
            ++i;
            options.exitAfterSeconds = ParseSeconds(argv[i]);
        } else if (arg == L"--debug-open-panel" && i + 1 < argc) {
            ++i;
            options.debugOpenPanel = ParseModuleCode(argv[i]);
        } else if (arg == L"--debug-open-menu") {
            options.debugOpenMenu = true;
        }
    }
    LocalFree(argv);
    return options;
}

// The arguments after the program name, as text.
std::vector<std::wstring> CommandLineArguments()
{
    std::vector<std::wstring> arguments;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == nullptr) {
        return arguments;
    }
    for (int i = 1; i < argc; ++i) {
        arguments.emplace_back(argv[i]);
    }
    LocalFree(argv);
    return arguments;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    // The helper of the optional elevated mode (ADR 0010) runs first: it creates no window, no tray icon and no
    // single-instance guard, so it can replace the running resident. Its exit code is returned as it is.
    const vitalis::elevated::ElevatedTaskRequest elevatedTask =
        vitalis::elevated::FindElevatedTaskRequest(CommandLineArguments());
    if (elevatedTask.present) {
        if (!elevatedTask.verb) {
            return static_cast<int>(vitalis::elevated::kExitUsage);
        }
        return static_cast<int>(vitalis::host::RunElevatedTaskCli(*elevatedTask.verb));
    }

    // The offscreen panel renderer (Host/PanelSnapshot.h): one PNG of a panel, then exit. It runs before the single-instance check
    // and before the core, so it creates no window, tray icon, mutex or event session.
    const vitalis::snapshot::PanelSnapshotRequest snapshot =
        vitalis::snapshot::ParsePanelSnapshotArguments(CommandLineArguments());
    if (snapshot.present) {
        return vitalis::snapshot::RunPanelSnapshot(snapshot);
    }

    const vitalis::host::AppOptions options = ParseCommandLine();

    // One resident process per session. A second start only asks the running one to open Settings (T106).
    vitalis::host::SingleInstance instance;
    if (!instance.IsFirst()) {
        vitalis::host::SingleInstance::NotifyFirstInstance();
        return vitalis::host::kExitOk;
    }

    try {
        // The default constructor applies VITALIS_DATA_DIR; it throws when the default folder cannot be resolved.
        vitalis::host::App app(vitalis::AppPaths{}, options);
        return app.Run();
    } catch (const std::exception&) {
        // AppPaths throws when the local application data folder cannot be resolved.
        return vitalis::host::kExitStartupFailed;
    }
}
