// Tests of the settings launcher (T106, FR-025, US-007): the settings executable next to the resident one, the
// command line of each page, the page of a Vitalis.OpenSettings request and the start itself. A fake process
// launcher records every start, so no test starts a process.
#include "TestHarness.h"

#include "Platform/SettingsLauncher.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using vitalis::SettingsLauncher;
using vitalis::ipc::SettingsPage;

const std::wstring kResidentPath = L"C:\\Vitalis\\Vitalis.exe";
const std::wstring kSettingsPath = L"C:\\Vitalis\\VitalisSettings.exe";
const std::wstring kFolder = L"C:\\Vitalis\\";

// Records each start. failStart makes the next start fail with startError.
class FakeLauncher final : public vitalis::IProcessLauncher {
public:
    struct StartRecord {
        std::wstring applicationPath;
        std::wstring commandLine;
        std::wstring workingDirectory;
    };

    bool failStart = false;
    std::wstring startError = L"CreateProcessW failed, error 2";
    std::vector<StartRecord> starts;

    bool Start(const std::wstring& applicationPath, const std::wstring& commandLine,
               const std::wstring& workingDirectory, std::wstring& error) override
    {
        starts.push_back(StartRecord{applicationPath, commandLine, workingDirectory});
        if (failStart) {
            error = startError;
            return false;
        }
        return true;
    }
};

}  // namespace

TEST(settings_folder_keeps_the_trailing_separator)
{
    CHECK(vitalis::SettingsFolder(kResidentPath) == kFolder);
    CHECK(vitalis::SettingsFolder(L"C:\\Vitalis\\sub\\Vitalis.exe") == L"C:\\Vitalis\\sub\\");
}

TEST(settings_folder_is_empty_without_a_folder_part)
{
    CHECK(vitalis::SettingsFolder(L"").empty());
    CHECK(vitalis::SettingsFolder(L"Vitalis.exe").empty());
}

TEST(settings_executable_path_is_next_to_the_resident_one)
{
    CHECK(vitalis::SettingsExecutablePath(kResidentPath) == kSettingsPath);
    CHECK(vitalis::SettingsExecutablePath(L"D:\\Apps\\Vitalis\\Vitalis.exe") == L"D:\\Apps\\Vitalis\\VitalisSettings.exe");
}

TEST(settings_executable_path_keeps_spaces_in_the_folder)
{
    CHECK(vitalis::SettingsExecutablePath(L"C:\\Program Files\\Vitalis\\Vitalis.exe") ==
          L"C:\\Program Files\\Vitalis\\VitalisSettings.exe");
}

TEST(settings_executable_path_is_empty_without_a_folder_part)
{
    CHECK(vitalis::SettingsExecutablePath(L"").empty());
    CHECK(vitalis::SettingsExecutablePath(L"Vitalis.exe").empty());
}

TEST(settings_command_line_quotes_the_path_and_names_the_page)
{
    CHECK(vitalis::SettingsCommandLine(kSettingsPath, SettingsPage::General) ==
          L"\"C:\\Vitalis\\VitalisSettings.exe\" --page general");
    CHECK(vitalis::SettingsCommandLine(kSettingsPath, SettingsPage::Indicators) ==
          L"\"C:\\Vitalis\\VitalisSettings.exe\" --page indicators");
    CHECK(vitalis::SettingsCommandLine(kSettingsPath, SettingsPage::Disks) ==
          L"\"C:\\Vitalis\\VitalisSettings.exe\" --page disks");
    CHECK(vitalis::SettingsCommandLine(kSettingsPath, SettingsPage::Optional) ==
          L"\"C:\\Vitalis\\VitalisSettings.exe\" --page optional");
    CHECK(vitalis::SettingsCommandLine(kSettingsPath, SettingsPage::About) ==
          L"\"C:\\Vitalis\\VitalisSettings.exe\" --page about");
}

TEST(settings_command_line_keeps_spaces_in_the_path)
{
    CHECK(vitalis::SettingsCommandLine(L"C:\\Program Files\\Vitalis\\VitalisSettings.exe", SettingsPage::About) ==
          L"\"C:\\Program Files\\Vitalis\\VitalisSettings.exe\" --page about");
}

TEST(settings_page_for_request_reads_the_index)
{
    CHECK(vitalis::SettingsPageForRequest(0) == SettingsPage::General);
    CHECK(vitalis::SettingsPageForRequest(2) == SettingsPage::Disks);
    CHECK(vitalis::SettingsPageForRequest(4) == SettingsPage::About);
}

TEST(settings_page_for_request_defaults_to_general_outside_the_pages)
{
    CHECK(vitalis::SettingsPageForRequest(5) == SettingsPage::General);
    CHECK(vitalis::SettingsPageForRequest(~WPARAM{0}) == SettingsPage::General);
}

TEST(settings_open_starts_the_settings_executable_on_the_page)
{
    FakeLauncher launcher;
    SettingsLauncher settings(launcher, kResidentPath);
    std::wstring error;
    CHECK(settings.Open(SettingsPage::About, error));
    CHECK(error.empty());
    CHECK_EQ(launcher.starts.size(), std::size_t{1});
    if (launcher.starts.size() == 1) {
        CHECK(launcher.starts[0].applicationPath == kSettingsPath);
        CHECK(launcher.starts[0].commandLine == L"\"C:\\Vitalis\\VitalisSettings.exe\" --page about");
        CHECK(launcher.starts[0].workingDirectory == kFolder);
    }
}

TEST(settings_open_reports_a_failed_start)
{
    FakeLauncher launcher;
    launcher.failStart = true;
    SettingsLauncher settings(launcher, kResidentPath);
    std::wstring error;
    CHECK(!settings.Open(SettingsPage::General, error));
    CHECK(error == L"CreateProcessW failed, error 2");
    CHECK_EQ(launcher.starts.size(), std::size_t{1});
}

TEST(settings_open_without_an_executable_path_starts_nothing)
{
    FakeLauncher launcher;
    SettingsLauncher settings(launcher, L"Vitalis.exe");
    std::wstring error;
    CHECK(!settings.Open(SettingsPage::General, error));
    CHECK(!error.empty());
    CHECK(launcher.starts.empty());
}
