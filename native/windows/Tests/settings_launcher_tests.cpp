// Tests of the settings launcher (T106, FR-025, US-007): the settings executable next to the resident one, the
// command line of each page, the page of a Vitalis.OpenSettings request and the start itself. A fake process
// launcher records every start, so no test starts a process. It also covers the stop routine with a fake process
// control.
#include "TestHarness.h"

#include "Platform/SettingsLauncher.h"

#include <algorithm>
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

// Records each call in order. findIds is what Find returns; exitingIds are the processes that end within the wait;
// failingIds are the processes whose Terminate fails. waits holds the timeout of each WaitForExit call.
class FakeProcessControl final : public vitalis::ISettingsProcessControl {
public:
    std::vector<DWORD> findIds;
    std::vector<DWORD> exitingIds;
    std::vector<DWORD> failingIds;
    std::vector<DWORD> waits;
    std::vector<std::string> calls;
    std::wstring findPath;

    std::vector<DWORD> Find(const std::wstring& settingsExecutablePath) override
    {
        calls.push_back("find");
        findPath = settingsExecutablePath;
        return findIds;
    }

    void RequestClose(DWORD processId) override
    {
        calls.push_back("close:" + std::to_string(processId));
    }

    bool WaitForExit(DWORD processId, DWORD timeoutMs) override
    {
        calls.push_back("wait:" + std::to_string(processId));
        waits.push_back(timeoutMs);
        return std::find(exitingIds.begin(), exitingIds.end(), processId) != exitingIds.end();
    }

    bool Terminate(DWORD processId) override
    {
        calls.push_back("terminate:" + std::to_string(processId));
        return std::find(failingIds.begin(), failingIds.end(), processId) == failingIds.end();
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

TEST(settings_stop_without_a_folder_part_does_nothing)
{
    FakeProcessControl control;
    control.findIds = {1};
    const vitalis::SettingsStopResult result = vitalis::StopSettingsProcesses(control, L"Vitalis.exe", 2000);
    CHECK(control.calls.empty());
    CHECK_EQ(result.found, std::size_t{0});
    CHECK_EQ(result.closed, std::size_t{0});
    CHECK_EQ(result.terminated, std::size_t{0});
}

TEST(settings_stop_finds_the_settings_executable_next_to_the_resident_one)
{
    FakeProcessControl control;
    vitalis::StopSettingsProcesses(control, kResidentPath, 2000);
    CHECK(control.findPath == L"C:\\Vitalis\\VitalisSettings.exe");
}

TEST(settings_stop_closes_a_process_that_exits_after_the_request)
{
    FakeProcessControl control;
    control.findIds = {1};
    control.exitingIds = {1};
    const vitalis::SettingsStopResult result = vitalis::StopSettingsProcesses(control, kResidentPath, 2000);
    CHECK_EQ(result.found, std::size_t{1});
    CHECK_EQ(result.closed, std::size_t{1});
    CHECK_EQ(result.terminated, std::size_t{0});
    const std::vector<std::string> expected = {"find", "close:1", "wait:1"};
    CHECK(control.calls == expected);
}

TEST(settings_stop_ends_a_process_that_ignores_the_request)
{
    FakeProcessControl control;
    control.findIds = {1};
    const vitalis::SettingsStopResult result = vitalis::StopSettingsProcesses(control, kResidentPath, 2000);
    CHECK_EQ(result.found, std::size_t{1});
    CHECK_EQ(result.closed, std::size_t{0});
    CHECK_EQ(result.terminated, std::size_t{1});
    const std::vector<std::string> expected = {"find", "close:1", "wait:1", "terminate:1"};
    CHECK(control.calls == expected);
}

TEST(settings_stop_asks_every_process_before_waiting)
{
    FakeProcessControl control;
    control.findIds = {1, 2};
    control.exitingIds = {1, 2};
    const vitalis::SettingsStopResult result = vitalis::StopSettingsProcesses(control, kResidentPath, 2000);
    CHECK_EQ(result.found, std::size_t{2});
    CHECK_EQ(result.closed, std::size_t{2});
    CHECK_EQ(result.terminated, std::size_t{0});
    const std::vector<std::string> expected = {"find", "close:1", "close:2", "wait:1", "wait:2"};
    CHECK(control.calls == expected);
}

TEST(settings_stop_with_no_process_does_nothing_more)
{
    FakeProcessControl control;
    const vitalis::SettingsStopResult result = vitalis::StopSettingsProcesses(control, kResidentPath, 2000);
    const std::vector<std::string> expected = {"find"};
    CHECK(control.calls == expected);
    CHECK_EQ(result.found, std::size_t{0});
    CHECK_EQ(result.closed, std::size_t{0});
    CHECK_EQ(result.terminated, std::size_t{0});
}

TEST(settings_stop_gives_the_first_wait_the_whole_grace_period)
{
    FakeProcessControl control;
    control.findIds = {1, 2};
    control.exitingIds = {1};
    vitalis::StopSettingsProcesses(control, kResidentPath, 2000);
    CHECK_EQ(control.waits.size(), std::size_t{2});
    // The first wait gets the grace period minus the few milliseconds that passed before it. The fake does not sleep,
    // so that is at most a few milliseconds of real time.
    if (control.waits.size() == 2) {
        CHECK(control.waits[0] <= 2000 && control.waits[0] >= 1900);
    }
    for (const DWORD wait : control.waits) {
        CHECK(wait <= 2000);
    }
}

TEST(settings_stop_mixed_outcome_closes_one_and_ends_the_other)
{
    FakeProcessControl control;
    control.findIds = {1, 2};
    control.exitingIds = {1};
    const vitalis::SettingsStopResult result = vitalis::StopSettingsProcesses(control, kResidentPath, 2000);
    CHECK_EQ(result.found, std::size_t{2});
    CHECK_EQ(result.closed, std::size_t{1});
    CHECK_EQ(result.terminated, std::size_t{1});
    CHECK_EQ(result.failed, std::size_t{0});
    const std::vector<std::string> expected = {"find", "close:1", "close:2", "wait:1", "wait:2", "terminate:2"};
    CHECK(control.calls == expected);
}

TEST(settings_stop_counts_a_failed_end)
{
    FakeProcessControl control;
    control.findIds = {1};
    control.failingIds = {1};
    const vitalis::SettingsStopResult result = vitalis::StopSettingsProcesses(control, kResidentPath, 2000);
    CHECK_EQ(result.found, std::size_t{1});
    CHECK_EQ(result.closed, std::size_t{0});
    CHECK_EQ(result.terminated, std::size_t{0});
    CHECK_EQ(result.failed, std::size_t{1});
}

TEST(settings_stop_never_waits_longer_than_the_grace_period_for_any_process)
{
    FakeProcessControl control;
    control.findIds = {1, 2};
    vitalis::StopSettingsProcesses(control, kResidentPath, 2000);
    CHECK_EQ(control.waits.size(), std::size_t{2});
    for (const DWORD wait : control.waits) {
        CHECK(wait <= 2000);
    }
}
