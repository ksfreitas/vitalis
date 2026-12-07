// Tests of the start route of the settings process in an elevated resident (ADR 0010, D3): a resident started
// elevated must not start VitalisSettings.exe elevated, so the start goes through explorer.exe. Two fake launchers
// record which route was taken; no test starts a process.
#include "TestHarness.h"

#include "Platform/SettingsLauncher.h"

#include <string>
#include <vector>

namespace {

class RecordingLauncher final : public vitalis::IProcessLauncher {
public:
    int starts = 0;
    std::wstring lastCommandLine;

    bool Start(const std::wstring&, const std::wstring& commandLine, const std::wstring&, std::wstring&) override
    {
        ++starts;
        lastCommandLine = commandLine;
        return true;
    }
};

const std::wstring kResidentPath = L"C:\\Vitalis\\Vitalis.exe";

}  // namespace

TEST(settings_route_elevated_resident_goes_through_explorer)
{
    CHECK(vitalis::SettingsRouteFor(true) == vitalis::SettingsRoute::ViaExplorer);
}

TEST(settings_route_unelevated_resident_starts_directly)
{
    CHECK(vitalis::SettingsRouteFor(false) == vitalis::SettingsRoute::Direct);
}

TEST(settings_route_launcher_picks_explorer_when_elevated)
{
    RecordingLauncher direct;
    RecordingLauncher viaExplorer;
    vitalis::RouteByElevationLauncher router(direct, viaExplorer, true);
    std::wstring error;
    CHECK(router.Start(L"C:\\Vitalis\\VitalisSettings.exe", L"\"C:\\Vitalis\\VitalisSettings.exe\" --page general",
                       L"C:\\Vitalis\\", error));
    CHECK_EQ(direct.starts, 0);
    CHECK_EQ(viaExplorer.starts, 1);
    // The page argument reaches the route unchanged.
    CHECK(viaExplorer.lastCommandLine == L"\"C:\\Vitalis\\VitalisSettings.exe\" --page general");
}

TEST(settings_route_launcher_picks_direct_start_when_not_elevated)
{
    RecordingLauncher direct;
    RecordingLauncher viaExplorer;
    vitalis::RouteByElevationLauncher router(direct, viaExplorer, false);
    std::wstring error;
    CHECK(router.Start(L"C:\\Vitalis\\VitalisSettings.exe", L"\"C:\\Vitalis\\VitalisSettings.exe\" --page about",
                       L"C:\\Vitalis\\", error));
    CHECK_EQ(direct.starts, 1);
    CHECK_EQ(viaExplorer.starts, 0);
}

// The settings launcher still builds the same command line and folder; only the route changes.
TEST(settings_route_settings_launcher_uses_resident_folder_through_router)
{
    RecordingLauncher direct;
    RecordingLauncher viaExplorer;
    vitalis::RouteByElevationLauncher router(direct, viaExplorer, true);
    vitalis::SettingsLauncher settings(router, kResidentPath);
    std::wstring error;
    CHECK(settings.Open(vitalis::ipc::SettingsPage::Disks, error));
    CHECK_EQ(viaExplorer.starts, 1);
    CHECK(viaExplorer.lastCommandLine == L"\"C:\\Vitalis\\VitalisSettings.exe\" --page disks");
}
