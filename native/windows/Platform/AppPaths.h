#pragma once
#include <filesystem>

namespace vitalis {

// File locations under the per-user data folder shared with the Rust core. The folder is
// %LOCALAPPDATA%\Vitalis, or the diagnostic override VITALIS_DATA_DIR when that variable is set.
// File names follow specs/archived/vitalis-system-monitor/contracts.md.
class AppPaths {
public:
    // The data folder of this process: VITALIS_DATA_DIR when it is set to a non-empty absolute path,
    // else defaultRoot(). Throws std::system_error only when defaultRoot() is needed and fails.
    // Never falls back to a relative path. Every construction of the process data folder uses this.
    AppPaths();

    // A given root, used as is. VITALIS_DATA_DIR does not apply.
    explicit AppPaths(std::filesystem::path root);

    // %LOCALAPPDATA%\Vitalis. Ignores VITALIS_DATA_DIR. Throws std::system_error if the Local AppData
    // folder cannot be resolved.
    static std::filesystem::path defaultRoot();

    // True when the root comes from a valid VITALIS_DATA_DIR (see the default constructor).
    bool IsOverridden() const;

    const std::filesystem::path& root() const;
    std::filesystem::path settingsFile() const;
    std::filesystem::path stateFile() const;
    std::filesystem::path historyFile() const;
    std::filesystem::path capabilitiesFile() const;
    std::filesystem::path logFile() const;

    // Returns true when the root directory exists after the call.
    bool ensureCreated() const;

private:
    std::filesystem::path root_;
    bool overridden_ = false;
};

}  // namespace vitalis
