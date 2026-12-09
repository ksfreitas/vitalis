#include "TestHarness.h"

#include "Platform/SensorDriverInstall.h"

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

using namespace vitalis;
using namespace vitalis::elevated;

namespace {

const std::wstring kInstaller = L"C:\\Vitalis\\pawnio\\PawnIO_setup.exe";

// One state of the PawnIO uninstall entry: whether it exists, whether its DisplayVersion can be read, and its value.
struct EntryState {
    bool exists = false;
    bool versionReadable = true;
    std::wstring version;
};

// An uninstall entry with a readable DisplayVersion.
EntryState WithVersion(const wchar_t* version)
{
    return EntryState{true, true, version};
}

// The PawnIO uninstall entry and the marker writes. `before` is the state before the installer runs and `after` the state
// the installer leaves behind; the registry reports `after` once FakeRunner has run the installer. The default `after` is
// a 2.2.0 entry, which is what a successful install leaves.
class FakeRegistry : public ISensorDriverRegistry {
public:
    EntryState before;
    EntryState after = WithVersion(L"2.2.0");
    bool installerRan = false;
    bool markerOk = true;
    int markerWrites = 0;

    bool PawnIoEntryExists() override { return current().exists; }

    bool PawnIoVersion(std::wstring& out) override
    {
        const EntryState& state = current();
        if (!state.exists || !state.versionReadable) {
            return false;
        }
        out = state.version;
        return true;
    }

    bool WriteInstalledMarker() override
    {
        ++markerWrites;
        return markerOk;
    }

private:
    const EntryState& current() const { return installerRan ? after : before; }
};

// The installer process: how often it ran, with which arguments, and what it reports. Running it tells the registry that
// the installer ran, so the registry reports the state the installer leaves behind from then on.
class FakeRunner : public IInstallerRunner {
public:
    explicit FakeRunner(FakeRegistry& registry) : registry_(&registry) {}

    int runs = 0;
    std::wstring lastPath;
    std::wstring lastArgs;
    unsigned lastTimeoutMs = 0;
    bool ranToEnd = true;    // the return value of Run
    unsigned long code = 0;  // the exit code, or the reason when the process did not run to its end
    bool throws = false;

    bool Run(const std::wstring& exePath, const std::wstring& args, unsigned timeoutMs,
             unsigned long& exitCode) override
    {
        ++runs;
        registry_->installerRan = true;
        lastPath = exePath;
        lastArgs = args;
        lastTimeoutMs = timeoutMs;
        if (throws) {
            throw std::runtime_error("fake installer failure");
        }
        exitCode = code;
        return ranToEnd;
    }

private:
    FakeRegistry* registry_;
};

// The installer check: the verdict it returns, how often it ran and with which path.
class FakeVerifier : public IInstallerVerifier {
public:
    InstallerTrust verdict = InstallerTrust::Trusted;
    int calls = 0;
    std::wstring lastPath;

    InstallerTrust Verify(const std::wstring& installerPath) override
    {
        ++calls;
        lastPath = installerPath;
        return verdict;
    }
};

// Every line the step writes, in order, with its level.
class FakeLog : public ILog {
public:
    std::vector<LogLevel> levels;
    std::vector<std::string> messages;

    void Record(LogLevel level, const std::string& message) override
    {
        levels.push_back(level);
        messages.push_back(message);
    }

    // True when a line with this level and exactly this text was written.
    bool has(LogLevel level, const std::string& text) const
    {
        for (std::size_t i = 0; i < messages.size(); ++i) {
            if (levels[i] == level && messages[i] == text) {
                return true;
            }
        }
        return false;
    }
};

// The PawnIO SHA256SUMS of the repository, found by walking up from the test executable as ReswValues.h does. Empty when
// the walk finds none, so the test that reads it fails.
std::filesystem::path PawnIoSha256Sums()
{
    namespace fs = std::filesystem;
    std::wstring buffer(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    buffer.resize(length);
    for (fs::path dir = fs::path(buffer).parent_path(); !dir.empty(); dir = dir.parent_path()) {
        const fs::path sums = dir / "native" / "windows" / "third_party" / "pawnio" / "SHA256SUMS";
        std::error_code error;
        if (fs::is_regular_file(sums, error)) {
            return sums;
        }
        if (dir == dir.root_path()) {
            break;
        }
    }
    return {};
}

}  // namespace

// PawnIO 2.2.0 or newer is installed: nothing runs, the installer is not checked and no marker is written.
TEST(sensor_driver_present_2_2_0_runs_nothing)
{
    FakeRegistry registry;
    registry.before = WithVersion(L"2.2.0");
    FakeRunner runner(registry);
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Present);
    CHECK_EQ(runner.runs, 0);
    CHECK_EQ(verifier.calls, 0);
    CHECK_EQ(registry.markerWrites, 0);
    CHECK(log.has(LogLevel::Info, "sensor driver: present 2.2.0"));
}

TEST(sensor_driver_present_2_3_1_runs_nothing)
{
    FakeRegistry registry;
    registry.before = WithVersion(L"2.3.1");
    FakeRunner runner(registry);
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Present);
    CHECK_EQ(runner.runs, 0);
    CHECK(log.has(LogLevel::Info, "sensor driver: present 2.3.1"));
}

// The four-part form of the same version is equal to 2.2.0.
TEST(sensor_driver_present_2_2_0_0_runs_nothing)
{
    FakeRegistry registry;
    registry.before = WithVersion(L"2.2.0.0");
    FakeRunner runner(registry);
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Present);
    CHECK_EQ(runner.runs, 0);
    CHECK(log.has(LogLevel::Info, "sensor driver: present 2.2.0.0"));
}

// Missing parts count as 0, so 2.2 is 2.2.0.
TEST(sensor_driver_present_2_2_runs_nothing)
{
    FakeRegistry registry;
    registry.before = WithVersion(L"2.2");
    FakeRunner runner(registry);
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Present);
    CHECK_EQ(runner.runs, 0);
}

// The comparison is numeric: 10 is greater than 2, so 2.10.0 is newer than 2.2.0.
TEST(sensor_driver_present_2_10_0_is_newer_than_2_2_0)
{
    FakeRegistry registry;
    registry.before = WithVersion(L"2.10.0");
    FakeRunner runner(registry);
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Present);
    CHECK_EQ(runner.runs, 0);
}

// Text comparison would take 2.1.9 for newer than 2.2.0; the numeric one installs. An entry exists, so no marker.
TEST(sensor_driver_2_1_9_triggers_install)
{
    FakeRegistry registry;
    registry.before = WithVersion(L"2.1.9");
    FakeRunner runner(registry);
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Installed);
    CHECK_EQ(runner.runs, 1);
    CHECK_EQ(registry.markerWrites, 0);
}

// A version that cannot be read as numbers is treated as older, so the bundled installer runs. An entry exists, so no marker.
TEST(sensor_driver_unreadable_version_triggers_install)
{
    FakeRegistry registry;
    registry.before = WithVersion(L"2.2.0-rc1");
    FakeRunner runner(registry);
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Installed);
    CHECK_EQ(runner.runs, 1);
    CHECK_EQ(registry.markerWrites, 0);
}

TEST(sensor_driver_empty_version_triggers_install)
{
    FakeRegistry registry;
    registry.before = WithVersion(L"");
    FakeRunner runner(registry);
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Installed);
    CHECK_EQ(runner.runs, 1);
    CHECK_EQ(registry.markerWrites, 0);
}

// An entry whose DisplayVersion cannot be read still counts as an entry: the installer runs and no marker is written.
TEST(sensor_driver_unreadable_entry_before_run_writes_no_marker)
{
    FakeRegistry registry;
    registry.before = EntryState{true, false, L""};
    FakeRunner runner(registry);
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Installed);
    CHECK_EQ(runner.runs, 1);
    CHECK_EQ(registry.markerWrites, 0);
}

// An older PawnIO (2.1.0) is present before the run: the installer upgrades it, and the install is not Vitalis's own,
// so no marker is written.
TEST(sensor_driver_older_pawnio_2_1_0_runs_installer_and_writes_no_marker)
{
    FakeRegistry registry;
    registry.before = WithVersion(L"2.1.0");
    FakeRunner runner(registry);
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Installed);
    CHECK_EQ(runner.runs, 1);
    CHECK_EQ(registry.markerWrites, 0);
    CHECK(log.has(LogLevel::Info, "sensor driver: installed 2.2.0"));
    CHECK(log.has(LogLevel::Info, "sensor driver: an earlier PawnIO was present, so no marker is written"));
}

// Missing before the run: the installer runs silently with the exact arguments and the 60 s timeout, and after it reads
// back 2.2.0 the marker is written.
TEST(sensor_driver_missing_runs_installer_with_exact_arguments_and_marks_exit_0)
{
    FakeRegistry registry;
    FakeRunner runner(registry);
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Installed);
    CHECK_EQ(verifier.calls, 1);
    CHECK(verifier.lastPath == kInstaller);
    CHECK_EQ(runner.runs, 1);
    CHECK(runner.lastPath == kInstaller);
    CHECK(runner.lastArgs == L"-install -silent");
    CHECK_EQ(runner.lastTimeoutMs, 60000u);
    CHECK_EQ(registry.markerWrites, 1);
    CHECK(log.has(LogLevel::Info, "sensor driver: installed 2.2.0"));
}

// Missing before the run, and the version reads back as 2.2.0 after it: the install is Vitalis's own.
TEST(sensor_driver_missing_before_and_2_2_0_after_writes_marker)
{
    FakeRegistry registry;
    FakeRunner runner(registry);
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Installed);
    CHECK_EQ(registry.markerWrites, 1);
}

// The version cannot be read after a clean exit: no marker, the line says so, and 2.2.0 is not substituted.
TEST(sensor_driver_version_unreadable_after_run_writes_no_marker)
{
    FakeRegistry registry;
    registry.after = EntryState{true, false, L""};
    FakeRunner runner(registry);
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Installed);
    CHECK_EQ(registry.markerWrites, 0);
    CHECK(log.has(LogLevel::Error, "sensor driver: installed, but the version could not be read; no marker is written"));
    CHECK(!log.has(LogLevel::Info, "sensor driver: installed 2.2.0"));
}

// The entry is gone after a clean exit: the same as an unreadable version, no marker and no substitution.
TEST(sensor_driver_entry_missing_after_run_writes_no_marker)
{
    FakeRegistry registry;
    registry.after = EntryState{false, true, L""};
    FakeRunner runner(registry);
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Installed);
    CHECK_EQ(registry.markerWrites, 0);
    CHECK(!log.has(LogLevel::Info, "sensor driver: installed 2.2.0"));
}

// The version after a clean exit is still older than 2.2.0: no marker, and the line names the version it read.
TEST(sensor_driver_version_older_after_run_writes_no_marker)
{
    FakeRegistry registry;
    registry.after = WithVersion(L"2.1.0");
    FakeRunner runner(registry);
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Installed);
    CHECK_EQ(registry.markerWrites, 0);
    CHECK(log.has(LogLevel::Error,
                  "sensor driver: the version after the install is 2.1.0, not 2.2.0 or later; no marker is written"));
}

// Exit 3010 is success too: the marker is written and the reboot is logged.
TEST(sensor_driver_exit_3010_marks_and_logs_reboot_required)
{
    FakeRegistry registry;
    FakeRunner runner(registry);
    runner.code = 3010;
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::RebootRequired);
    CHECK_EQ(registry.markerWrites, 1);
    CHECK(log.has(LogLevel::Info, "sensor driver: reboot required"));
}

// Any other exit code is a failure: no marker, and the code is logged.
TEST(sensor_driver_exit_5_writes_no_marker)
{
    FakeRegistry registry;
    FakeRunner runner(registry);
    runner.code = 5;
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Failed);
    CHECK_EQ(registry.markerWrites, 0);
    CHECK(log.has(LogLevel::Error, "sensor driver: install failed 5"));
}

// The process could not start: the runner reports the Win32 error, which is logged, with no marker.
TEST(sensor_driver_run_failure_writes_no_marker)
{
    FakeRegistry registry;
    FakeRunner runner(registry);
    runner.ranToEnd = false;
    runner.code = 1603;
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Failed);
    CHECK_EQ(registry.markerWrites, 0);
    CHECK(log.has(LogLevel::Error, "sensor driver: install failed 1603"));
}

// The installer did not end in 60 s: the runner reports WAIT_TIMEOUT (258). No marker; the step is not fatal.
TEST(sensor_driver_timeout_writes_no_marker)
{
    FakeRegistry registry;
    FakeRunner runner(registry);
    runner.ranToEnd = false;
    runner.code = 258;
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Failed);
    CHECK_EQ(registry.markerWrites, 0);
    CHECK(log.has(LogLevel::Error, "sensor driver: install failed 258"));
}

// A missing installer file: CreateProcessW reports ERROR_FILE_NOT_FOUND (2). Logged as code 2, no marker.
TEST(sensor_driver_installer_missing_fails_with_code_2)
{
    FakeRegistry registry;
    FakeRunner runner(registry);
    runner.ranToEnd = false;
    runner.code = 2;
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Failed);
    CHECK_EQ(registry.markerWrites, 0);
    CHECK(log.has(LogLevel::Error, "sensor driver: install failed 2"));
}

// The step never throws: a failing runner gives Failed, and the enable that calls the step goes on.
TEST(sensor_driver_never_throws)
{
    FakeRegistry registry;
    FakeRunner runner(registry);
    runner.throws = true;
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Failed);
    CHECK_EQ(registry.markerWrites, 0);
    CHECK(log.has(LogLevel::Error, "sensor driver: install failed, unexpected error"));
}

// A marker that cannot be written is logged; the install itself succeeded, so the outcome stays Installed.
TEST(sensor_driver_marker_failure_is_logged_and_outcome_stays_installed)
{
    FakeRegistry registry;
    registry.markerOk = false;
    FakeRunner runner(registry);
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Installed);
    CHECK_EQ(registry.markerWrites, 1);
    CHECK(log.has(LogLevel::Error, "sensor driver: the install marker could not be written"));
}

// A tampered installer (SHA-256 differs from the pinned value) is refused: nothing runs, no marker, one log line.
TEST(sensor_driver_tampered_hash_is_refused_and_nothing_runs)
{
    FakeRegistry registry;
    FakeRunner runner(registry);
    FakeVerifier verifier;
    verifier.verdict = InstallerTrust::HashMismatch;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Refused);
    CHECK_EQ(verifier.calls, 1);
    CHECK_EQ(runner.runs, 0);
    CHECK_EQ(registry.markerWrites, 0);
    CHECK_EQ(log.messages.size(), static_cast<std::size_t>(1));
    CHECK(log.has(LogLevel::Error, "sensor driver: installer refused, SHA-256 does not match the pinned value"));
}

// A bad Authenticode signature is refused the same way.
TEST(sensor_driver_bad_signature_is_refused_and_nothing_runs)
{
    FakeRegistry registry;
    FakeRunner runner(registry);
    FakeVerifier verifier;
    verifier.verdict = InstallerTrust::SignatureInvalid;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Refused);
    CHECK_EQ(runner.runs, 0);
    CHECK_EQ(registry.markerWrites, 0);
    CHECK_EQ(log.messages.size(), static_cast<std::size_t>(1));
    CHECK(log.has(LogLevel::Error, "sensor driver: installer refused, the Authenticode signature is not valid"));
}

// A file that cannot be read to hash it is refused too.
TEST(sensor_driver_unreadable_installer_is_refused_and_nothing_runs)
{
    FakeRegistry registry;
    FakeRunner runner(registry);
    FakeVerifier verifier;
    verifier.verdict = InstallerTrust::Unreadable;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Refused);
    CHECK_EQ(runner.runs, 0);
    CHECK_EQ(registry.markerWrites, 0);
    CHECK(log.has(LogLevel::Error, "sensor driver: installer refused, the file could not be read"));
}

// A trusted installer runs as before and the marker follows the version check.
TEST(sensor_driver_trusted_installer_runs)
{
    FakeRegistry registry;
    FakeRunner runner(registry);
    FakeVerifier verifier;
    FakeLog log;
    CHECK(EnsureSensorDriver(registry, runner, verifier, kInstaller, log) == SensorDriverOutcome::Installed);
    CHECK_EQ(verifier.calls, 1);
    CHECK_EQ(runner.runs, 1);
}

// The compiled hash is the SHA256SUMS line of PawnIO_setup.exe: the same 64 hex digits, two spaces and the file name.
TEST(sensor_driver_installer_hash_matches_sha256sums_line)
{
    const std::filesystem::path sums = PawnIoSha256Sums();
    std::ifstream in(sums, std::ios::binary);
    CHECK(static_cast<bool>(in));
    const std::string suffix = "  PawnIO_setup.exe";
    std::string pinned;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.size() == 64 + suffix.size() && line.compare(64, suffix.size(), suffix) == 0) {
            pinned = line.substr(0, 64);
            break;
        }
    }
    CHECK(!pinned.empty());
    CHECK_EQ(std::string(kPawnIoInstallerSha256), pinned);
}
