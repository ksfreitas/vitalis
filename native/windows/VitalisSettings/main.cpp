// Entry point of VitalisSettings.exe. It replaces the XAML-generated wWinMain (DISABLE_XAML_GENERATED_MAIN is defined).
// Usage: VitalisSettings.exe [--page general|indicators|disks|optional|about]
//        VitalisSettings.exe --render-page <page> --out <file.png> [...]   (offscreen render, RenderPageMode.h)
#include "pch.h"

#include "App.xaml.h"
#include "Platform/ForegroundWindow.h"
#include "Platform/GpuPreference.h"
#include "Platform/SettingsActivation.h"
#include "Platform/SettingsIpc.h"
#include "RenderPageMode.h"
#include "StringIds.h"
#include "Strings.h"

#include <shellapi.h>

#include <string>
#include <string_view>

namespace {

using vitalis::ipc::SettingsPage;

// The Local\ namespace limits the single instance to the current user session.
constexpr wchar_t kInstanceMutexName[] = L"Local\\Vitalis.Settings";

// Reads the value after --page. A missing or unknown value gives the general page.
SettingsPage pageFromArguments(int argc, LPWSTR* argv)
{
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::wstring_view{ argv[i] } == L"--page") {
            return vitalis::ipc::SettingsPageFromName(argv[i + 1]).value_or(SettingsPage::General);
        }
    }
    return SettingsPage::General;
}

// The page of this start, read before the single-instance check so that a second start can pass it on.
SettingsPage pageFromCommandLine()
{
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == nullptr) {
        return SettingsPage::General;
    }
    const SettingsPage page = pageFromArguments(argc, argv);
    LocalFree(argv);
    return page;
}

// Full image path of a process, or an empty string when it cannot be read.
std::wstring executablePathOf(DWORD processId)
{
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (process == nullptr) {
        return {};
    }
    std::wstring path(32768, L'\0');  // The longest path the extended API can return.
    DWORD size = static_cast<DWORD>(path.size());
    const BOOL ok = QueryFullProcessImageNameW(process, 0, path.data(), &size);
    CloseHandle(process);
    if (!ok) {
        return {};
    }
    path.resize(size);
    return path;
}

bool sameText(std::wstring const& a, std::wstring const& b)
{
    return CompareStringOrdinal(a.c_str(), static_cast<int>(a.size()), b.c_str(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

struct WindowSearch {
    std::wstring title;
    std::wstring executable;
    HWND found = nullptr;
};

// Stops at the first top-level window that has the title and belongs to a process running this executable,
// so a window of another application with the same title is never activated.
BOOL CALLBACK findSettingsWindow(HWND window, LPARAM param)
{
    auto& search = *reinterpret_cast<WindowSearch*>(param);

    const int length = GetWindowTextLengthW(window);
    if (length != static_cast<int>(search.title.size())) {
        return TRUE;
    }
    std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
    GetWindowTextW(window, text.data(), length + 1);
    text.resize(static_cast<std::size_t>(length));
    if (!sameText(text, search.title)) {
        return TRUE;
    }

    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);
    if (!sameText(executablePathOf(processId), search.executable)) {
        return TRUE;
    }

    search.found = window;
    return FALSE;
}

// The window operations of a second start over the window that the search found (SettingsActivation.h).
class SettingsWindowOps final : public vitalis::IWindowOps {
public:
    explicit SettingsWindowOps(HWND window) : window_(window) {}

    bool IsMinimized() const override
    {
        return IsIconic(window_) != FALSE;
    }

    void Restore() override
    {
        ShowWindow(window_, SW_RESTORE);
    }

    bool SetForeground() override
    {
        return SetForegroundWindow(window_) != FALSE;
    }

    bool ForceForeground() override
    {
        return vitalis::ForceForeground(window_);
    }

private:
    HWND window_;
};

// A second start asks the running settings window to come forward and to show its page: Vitalis.OpenSettings with
// the page index in wParam. The first instance may still be creating its window, so the search retries for about two
// seconds before giving up.
void activateRunningWindow(SettingsPage page)
{
    WindowSearch search;
    search.title = vitalis::settings::Str(vitalis::strings::IDS_MENU_SETTINGS);
    search.executable = executablePathOf(GetCurrentProcessId());

    for (int attempt = 0; attempt < 20 && search.found == nullptr; ++attempt) {
        if (attempt > 0) {
            Sleep(100);
        }
        EnumWindows(findSettingsWindow, reinterpret_cast<LPARAM>(&search));
    }
    if (search.found == nullptr) {
        return;
    }
    vitalis::ipc::PostOpenSettings(search.found, page);
    SettingsWindowOps ops(search.found);
    vitalis::ActivateSettingsWindow(ops);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    // --render-page renders one page to a PNG and returns its exit code (RenderPageMode.h). It takes no single-instance
    // mutex and never asks a running instance, so it works while the settings window is open.
    if (vitalis::settings::render::RenderPageRequested()) {
        return vitalis::settings::render::RunRenderPage();
    }

    const SettingsPage page = pageFromCommandLine();

    // The mutex is taken before any XAML work, so a second start never loads the framework.
    // The handle stays open for the whole run, which keeps this instance owning the name.
    const HANDLE instanceMutex = CreateMutexW(nullptr, TRUE, kInstanceMutexName);
    if (instanceMutex == nullptr) {
        return 1;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(instanceMutex);
        activateRunningWindow(page);
        return 0;
    }

    // The per-app GPU preference asks Windows for the integrated GPU before XAML starts (ADR 0001, amendment of
    // 2026-12-07). Only the first instance gets here, and an entry that is already set is never overwritten. The
    // result is not logged: the settings process has no log file.
    vitalis::EnsurePowerSavingGpuPreference(vitalis::CurrentExecutablePath());

    winrt::init_apartment(winrt::apartment_type::single_threaded);
    winrt::Microsoft::UI::Xaml::Application::Start([page](auto&&) {
        winrt::make<winrt::VitalisSettings::implementation::App>(page);
    });

    CloseHandle(instanceMutex);
    return 0;
}
