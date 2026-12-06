#include "AppPaths.h"

#include <windows.h>
#include <shlobj.h>

#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

#pragma comment(lib, "Shell32.lib")
#pragma comment(lib, "Ole32.lib")

namespace vitalis {

namespace {

// The folder named by VITALIS_DATA_DIR. Nullopt when the variable is unset, empty, longer than the
// extended-length path limit, or not an absolute path, so the caller uses the default folder instead.
// The known-folder API ignores the LOCALAPPDATA variable, so the override must be read here.
std::optional<std::filesystem::path> OverrideFromEnvironment()
{
    constexpr wchar_t kDataDirVariable[] = L"VITALIS_DATA_DIR";
    constexpr DWORD kMaxChars = 32768;  // the extended-length path limit
    std::wstring value(kMaxChars, L'\0');
    const DWORD length = GetEnvironmentVariableW(kDataDirVariable, value.data(), kMaxChars);
    if (length == 0 || length >= kMaxChars) {
        return std::nullopt;
    }
    value.resize(length);
    std::filesystem::path folder(value);
    if (!folder.is_absolute()) {
        return std::nullopt;
    }
    return folder;
}

}  // namespace

AppPaths::AppPaths()
{
    if (std::optional<std::filesystem::path> folder = OverrideFromEnvironment()) {
        root_ = std::move(*folder);
        overridden_ = true;
    } else {
        root_ = defaultRoot();
    }
}

AppPaths::AppPaths(std::filesystem::path root) : root_(std::move(root)) {}

bool AppPaths::IsOverridden() const
{
    return overridden_;
}

std::filesystem::path AppPaths::defaultRoot()
{
    PWSTR raw = nullptr;
    const HRESULT hr = SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &raw);
    if (FAILED(hr)) {
        throw std::system_error(static_cast<int>(hr), std::system_category(),
                                "SHGetKnownFolderPath(FOLDERID_LocalAppData) failed");
    }
    // The shell allocates the path, so it must be released with CoTaskMemFree.
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> guard(raw, &CoTaskMemFree);
    return std::filesystem::path(raw) / L"Vitalis";
}

const std::filesystem::path& AppPaths::root() const
{
    return root_;
}

std::filesystem::path AppPaths::settingsFile() const
{
    return root_ / L"settings.json";
}

std::filesystem::path AppPaths::stateFile() const
{
    return root_ / L"state.json";
}

std::filesystem::path AppPaths::historyFile() const
{
    return root_ / L"history.vtr";
}

std::filesystem::path AppPaths::capabilitiesFile() const
{
    return root_ / L"capabilities.json";
}

std::filesystem::path AppPaths::logFile() const
{
    return root_ / L"vitalis.log";
}

bool AppPaths::ensureCreated() const
{
    if (root_.empty()) {
        return false;
    }
    std::error_code ec;
    static_cast<void>(std::filesystem::create_directories(root_, ec));
    if (ec) {
        return false;
    }
    return std::filesystem::is_directory(root_, ec) && !ec;
}

}  // namespace vitalis
