// Log file tests (level filter, line shape, 1 MiB rotation, shortId) and AppPaths
// file names and the VITALIS_DATA_DIR override. Log files go to a unique temp directory
// that each test removes.
#include "TestHarness.h"

#include "Platform/AppPaths.h"
#include "Platform/Log.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>

namespace fs = std::filesystem;
using vitalis::AppPaths;
using vitalis::Log;
using vitalis::LogLevel;
using vitalis::shortId;

namespace {

fs::path uniqueTempDir()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    return fs::temp_directory_path() /
           ("vitalis-log-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(stamp));
}

std::string readAll(const fs::path& file)
{
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

void removeDir(const fs::path& dir)
{
    std::error_code ec;
    static_cast<void>(fs::remove_all(dir, ec));
}

// Sets VITALIS_DATA_DIR for one test (nullptr or an empty value removes it) and puts the
// previous state back when the test ends, so the owner's environment is never left changed.
class ScopedDataDirVariable {
public:
    explicit ScopedDataDirVariable(const wchar_t* value)
    {
        std::wstring previous(32768, L'\0');
        const DWORD length = GetEnvironmentVariableW(kName, previous.data(), static_cast<DWORD>(previous.size()));
        hadPrevious_ = length > 0 && length < previous.size();
        if (hadPrevious_) {
            previous.resize(length);
            previous_ = previous;
        }
        static_cast<void>(SetEnvironmentVariableW(kName, value));
    }

    ~ScopedDataDirVariable()
    {
        static_cast<void>(SetEnvironmentVariableW(kName, hadPrevious_ ? previous_.c_str() : nullptr));
    }

    ScopedDataDirVariable(const ScopedDataDirVariable&) = delete;
    ScopedDataDirVariable& operator=(const ScopedDataDirVariable&) = delete;

private:
    static constexpr const wchar_t* kName = L"VITALIS_DATA_DIR";
    bool hadPrevious_ = false;
    std::wstring previous_;
};

}  // namespace

TEST(log_skips_messages_above_configured_level)
{
    const fs::path dir = uniqueTempDir();
    static_cast<void>(fs::create_directories(dir));
    const fs::path file = dir / "vitalis.log";
    {
        Log log(file, LogLevel::Info);
        log.log(LogLevel::Error, "error-line");
        log.log(LogLevel::Info, "info-line");
        log.log(LogLevel::Debug, "debug-line");
    }
    const std::string text = readAll(file);
    CHECK(text.find("error-line") != std::string::npos);
    CHECK(text.find("info-line") != std::string::npos);
    CHECK(text.find("debug-line") == std::string::npos);
    removeDir(dir);
}

TEST(log_default_level_is_notice_and_setLevel_changes_it)
{
    const fs::path dir = uniqueTempDir();
    static_cast<void>(fs::create_directories(dir));
    const fs::path file = dir / "vitalis.log";
    {
        Log log(file);
        log.log(LogLevel::Info, "default-info");
        log.setLevel(LogLevel::Debug);
        log.log(LogLevel::Debug, "after-debug");
    }
    const std::string text = readAll(file);
    CHECK(text.find("default-info") == std::string::npos);
    CHECK(text.find("after-debug") != std::string::npos);
    removeDir(dir);
}

TEST(log_default_level_writes_notice_and_skips_info)
{
    const fs::path dir = uniqueTempDir();
    static_cast<void>(fs::create_directories(dir));
    const fs::path file = dir / "vitalis.log";
    {
        Log log(file);
        log.log(LogLevel::Notice, "notice-line");
        log.log(LogLevel::Info, "info-line");
    }
    const std::string text = readAll(file);
    CHECK(text.find("[NOTICE] notice-line\n") != std::string::npos);
    CHECK(text.find("info-line") == std::string::npos);
    removeDir(dir);
}

TEST(log_line_has_iso_utc_timestamp_and_level)
{
    const fs::path dir = uniqueTempDir();
    static_cast<void>(fs::create_directories(dir));
    const fs::path file = dir / "vitalis.log";
    {
        Log log(file, LogLevel::Error);
        log.log(LogLevel::Error, "stamped");
    }
    const std::string text = readAll(file);
    // Shape: 2026-10-17T12:34:56.789Z [ERROR] stamped
    CHECK(text.size() > 24);
    if (text.size() > 24) {
        CHECK(text[4] == '-');
        CHECK(text[10] == 'T');
        CHECK(text[13] == ':');
        CHECK(text[19] == '.');
        CHECK(text[23] == 'Z');
    }
    CHECK(text.find("[ERROR] stamped\n") != std::string::npos);
    removeDir(dir);
}

TEST(log_rolls_file_over_at_1_mib_keeping_one_generation)
{
    const fs::path dir = uniqueTempDir();
    static_cast<void>(fs::create_directories(dir));
    const fs::path file = dir / "vitalis.log";
    const fs::path backup = dir / "vitalis.log.1";

    // A stale backup must be replaced, not kept.
    {
        std::ofstream stale(backup, std::ios::binary);
        stale << "stale";
    }

    // Below the limit nothing rotates, so the stale backup is left untouched.
    {
        Log log(file, LogLevel::Info);
        log.log(LogLevel::Info, "small");
    }
    CHECK_EQ(readAll(backup), std::string("stale"));

    const std::string message(1000, 'x');
    {
        Log log(file, LogLevel::Info);
        // About 1 KB per line, so 1200 lines is well past one 1 MiB file.
        for (int i = 0; i < 1200; ++i) {
            log.log(LogLevel::Info, message);
        }
    }
    CHECK(fs::exists(backup));
    if (fs::exists(backup)) {
        CHECK(fs::file_size(backup) > std::uintmax_t{1024} * 1024);
    }
    CHECK(fs::exists(file));
    if (fs::exists(file)) {
        CHECK(fs::file_size(file) <= std::uintmax_t{1024} * 1024);
    }
    removeDir(dir);
}

TEST(log_never_throws_when_directory_is_missing)
{
    const fs::path file = uniqueTempDir() / "missing" / "vitalis.log";
    bool threw = false;
    try {
        Log log(file, LogLevel::Debug);
        log.log(LogLevel::Error, "dropped");
    } catch (...) {
        threw = true;
    }
    CHECK(!threw);
}

TEST(log_short_id_is_deterministic_and_eleven_characters)
{
    const std::string first = shortId("USB\\VID_1234&PID_5678\\SERIAL0001");
    const std::string second = shortId("USB\\VID_1234&PID_5678\\SERIAL0001");
    CHECK_EQ(first.size(), std::size_t{11});
    CHECK(first.rfind("id-", 0) == 0);
    CHECK_EQ(first, second);
}

TEST(log_short_id_matches_fnv1a_vectors)
{
    CHECK_EQ(shortId(""), std::string("id-811c9dc5"));
    CHECK_EQ(shortId("a"), std::string("id-e40c292c"));
}

// Shared vector: the core's short_id uses the same FNV-1a hash, so core and shell lines correlate.
TEST(log_short_id_matches_shared_abc_vector)
{
    CHECK_EQ(shortId("abc"), std::string("id-1a47e90b"));
}

TEST(log_short_id_never_contains_input)
{
    const std::string secret = "device-serial-ABC123";
    const std::string id = shortId(secret);
    CHECK(id.find(secret) == std::string::npos);
    CHECK(id.find("ABC123") == std::string::npos);
    CHECK(id.find("serial") == std::string::npos);
}

TEST(app_paths_file_names_under_root)
{
    const fs::path root = uniqueTempDir() / "Vitalis";
    const AppPaths paths(root);
    CHECK(paths.root() == root);
    CHECK(paths.settingsFile() == root / "settings.json");
    CHECK(paths.stateFile() == root / "state.json");
    CHECK(paths.historyFile() == root / "history.vtr");
    CHECK(paths.capabilitiesFile() == root / "capabilities.json");
    CHECK(paths.logFile() == root / "vitalis.log");
}

TEST(app_paths_default_root_is_vitalis_folder)
{
    CHECK(AppPaths::defaultRoot().filename() == fs::path(L"Vitalis"));
}

TEST(app_paths_ensure_created_creates_root_and_is_idempotent)
{
    const fs::path base = uniqueTempDir();
    const AppPaths paths(base / "Vitalis");
    CHECK(paths.ensureCreated());
    CHECK(fs::is_directory(base / "Vitalis"));
    CHECK(paths.ensureCreated());
    removeDir(base);
}

// The override only builds paths; no test here creates the folder, so the owner's data is never touched.
TEST(app_paths_override_is_respected_when_set)
{
    const fs::path dir = uniqueTempDir();
    const ScopedDataDirVariable guard(dir.c_str());
    const AppPaths paths;
    CHECK(paths.IsOverridden());
    CHECK(paths.root() == dir);
}

TEST(app_paths_empty_override_is_ignored)
{
    const ScopedDataDirVariable guard(L"");
    const AppPaths paths;
    CHECK(!paths.IsOverridden());
    CHECK(paths.root() == AppPaths::defaultRoot());
}

TEST(app_paths_relative_override_is_ignored)
{
    const ScopedDataDirVariable guard(L"relative\\vitalis-data");
    const AppPaths paths;
    CHECK(!paths.IsOverridden());
    CHECK(paths.root() == AppPaths::defaultRoot());
}

TEST(app_paths_file_names_under_override)
{
    const fs::path dir = uniqueTempDir() / "Vitalis";
    const ScopedDataDirVariable guard(dir.c_str());
    const AppPaths paths;
    CHECK(paths.root() == dir);
    CHECK(paths.settingsFile() == dir / "settings.json");
    CHECK(paths.stateFile() == dir / "state.json");
    CHECK(paths.historyFile() == dir / "history.vtr");
    CHECK(paths.capabilitiesFile() == dir / "capabilities.json");
    CHECK(paths.logFile() == dir / "vitalis.log");
}
