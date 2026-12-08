#include "GpuPreference.h"

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>

#pragma comment(lib, "Advapi32.lib")

namespace vitalis {

namespace {

constexpr wchar_t kUserGpuPreferencesPath[] = L"Software\\Microsoft\\DirectX\\UserGpuPreferences";
constexpr wchar_t kPowerSavingValue[] = L"GpuPreference=1;";
// Upper bound of an executable path (the extended-length path limit).
constexpr std::size_t kMaxPathChars = 32768;

// Closes the key on scope exit so every early return releases it.
class RegistryKey {
public:
    RegistryKey() = default;
    ~RegistryKey()
    {
        if (key_ != nullptr) {
            RegCloseKey(key_);
        }
    }
    RegistryKey(const RegistryKey&) = delete;
    RegistryKey& operator=(const RegistryKey&) = delete;

    HKEY get() const { return key_; }
    HKEY* receive() { return &key_; }

private:
    HKEY key_ = nullptr;
};

// Reads the entry named name into existing. existing stays nullopt when the entry is absent. The data is only copied,
// never interpreted, because an entry of any content counts as present. False on any other registry error.
bool ReadExisting(HKEY key, const std::wstring& name, std::optional<std::wstring>& existing)
{
    DWORD type = 0;
    DWORD bytes = 0;
    LONG status = RegQueryValueExW(key, name.c_str(), nullptr, &type, nullptr, &bytes);
    if (status == ERROR_FILE_NOT_FOUND) {
        existing = std::nullopt;
        return true;
    }
    if (status != ERROR_SUCCESS) {
        return false;
    }
    // Whole wide characters that cover every byte of the data.
    std::wstring data((static_cast<std::size_t>(bytes) + sizeof(wchar_t) - 1) / sizeof(wchar_t), L'\0');
    DWORD size = bytes;
    status = RegQueryValueExW(key, name.c_str(), nullptr, &type, reinterpret_cast<LPBYTE>(data.data()), &size);
    if (status != ERROR_SUCCESS) {
        return false;
    }
    // REG_SZ data is stored with a terminating NUL that is not part of the value.
    while (!data.empty() && data.back() == L'\0') {
        data.pop_back();
    }
    existing = std::move(data);
    return true;
}

// Writes data as REG_SZ, with the terminating NUL counted. False on any registry error.
bool WriteValue(HKEY key, const std::wstring& name, const std::wstring& data)
{
    const DWORD bytes = static_cast<DWORD>((data.size() + 1) * sizeof(wchar_t));
    return RegSetValueExW(key, name.c_str(), 0, REG_SZ, reinterpret_cast<const BYTE*>(data.c_str()), bytes) ==
           ERROR_SUCCESS;
}

}  // namespace

std::wstring PowerSavingGpuPreferenceValue()
{
    return kPowerSavingValue;
}

bool ShouldWriteGpuPreference(const std::optional<std::wstring>& existing)
{
    return !existing.has_value();
}

GpuPreferenceResult EnsurePowerSavingGpuPreference(const std::wstring& executablePath)
{
    // An empty name would address the default value of the key, which is never the entry of an executable.
    if (executablePath.empty()) {
        return GpuPreferenceResult::Failed;
    }

    RegistryKey key;
    const LONG created = RegCreateKeyExW(HKEY_CURRENT_USER, kUserGpuPreferencesPath, 0, nullptr,
                                         REG_OPTION_NON_VOLATILE, KEY_QUERY_VALUE | KEY_SET_VALUE, nullptr,
                                         key.receive(), nullptr);
    if (created != ERROR_SUCCESS) {
        return GpuPreferenceResult::Failed;
    }

    std::optional<std::wstring> existing;
    if (!ReadExisting(key.get(), executablePath, existing)) {
        return GpuPreferenceResult::Failed;
    }
    if (!ShouldWriteGpuPreference(existing)) {
        return GpuPreferenceResult::AlreadySet;
    }
    return WriteValue(key.get(), executablePath, PowerSavingGpuPreferenceValue()) ? GpuPreferenceResult::Written
                                                                                   : GpuPreferenceResult::Failed;
}

std::wstring CurrentExecutablePath()
{
    std::wstring path(MAX_PATH, L'\0');
    while (true) {
        const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (length == 0) {
            return {};
        }
        // A length below the buffer size means the whole path fitted.
        if (length < path.size()) {
            path.resize(length);
            return path;
        }
        if (path.size() >= kMaxPathChars) {
            return {};
        }
        path.resize(std::min(path.size() * 2, kMaxPathChars), L'\0');
    }
}

}  // namespace vitalis
