#include "LoginItem.h"

#include <windows.h>

#include <utility>

#pragma comment(lib, "Advapi32.lib")

namespace vitalis {

namespace {

constexpr wchar_t kRunKeyPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kValueName[] = L"Vitalis";
constexpr wchar_t kBackgroundArgument[] = L" --background";

// Closes the handle on scope exit so every early return releases it.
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

std::wstring DescribeError(LONG code)
{
    LPWSTR buffer = nullptr;
    const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                            FORMAT_MESSAGE_IGNORE_INSERTS,
                                        nullptr, static_cast<DWORD>(code),
                                        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                                        reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::wstring text;
    if (length != 0 && buffer != nullptr) {
        text.assign(buffer, length);
        LocalFree(buffer);
    }
    // System messages end with CR/LF, which would break the one-line error text.
    while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n' || text.back() == L' ')) {
        text.pop_back();
    }
    std::wstring message = L"Windows error " + std::to_wstring(code);
    if (!text.empty()) {
        message += L": " + text;
    }
    return message;
}

// Puts the previous Run value back when the stored value no longer matches it,
// so a failed enable does not leave a half-written entry behind.
void RestoreIfChanged(ILoginItemStore& store, const std::optional<std::wstring>& previous, std::wstring& error)
{
    if (store.Read() == previous) {
        return;
    }
    std::wstring restoreError;
    const bool restored = previous ? store.Write(*previous, restoreError) : store.Remove(restoreError);
    if (!restored) {
        error += L" (restoring the previous value failed: " + restoreError + L")";
    }
}

}  // namespace

LoginItem::LoginItem(ILoginItemStore& store, std::wstring executablePath)
    : store_(store), executablePath_(std::move(executablePath))
{
}

bool LoginItem::IsEnabled() const
{
    const std::optional<std::wstring> stored = store_.Read();
    return stored.has_value() && *stored == ExpectedCommand(executablePath_);
}

LoginItemResult LoginItem::SetEnabled(bool enable)
{
    LoginItemResult result;
    const std::optional<std::wstring> previous = store_.Read();

    if (enable) {
        const std::wstring expected = ExpectedCommand(executablePath_);
        std::wstring writeError;
        const bool wrote = store_.Write(expected, writeError);
        // A successful write call is not proof on its own; the read-back decides.
        const bool verified = wrote && store_.Read() == std::optional<std::wstring>(expected);
        if (verified) {
            result.ok = true;
            result.enabled = true;
            return result;
        }
        if (wrote) {
            result.error = L"The Run value did not match after writing";
        } else {
            result.error = writeError.empty() ? L"The Run value could not be written" : writeError;
        }
        RestoreIfChanged(store_, previous, result.error);
    } else {
        std::wstring removeError;
        const bool removed = store_.Remove(removeError);
        if (!store_.Read().has_value()) {
            result.ok = true;
            result.enabled = false;
            return result;
        }
        if (removed) {
            result.error = L"The Run value is still present after removal";
        } else {
            result.error = removeError.empty() ? L"The Run value could not be removed" : removeError;
        }
    }

    result.ok = false;
    result.enabled = IsEnabled();
    return result;
}

LoginItemResult LoginItem::Apply(bool wanted)
{
    const std::optional<std::wstring> stored = store_.Read();
    const bool matches = wanted ? (stored.has_value() && *stored == ExpectedCommand(executablePath_))
                                : !stored.has_value();
    if (matches) {
        LoginItemResult result;
        result.ok = true;
        result.enabled = wanted;
        return result;
    }
    return SetEnabled(wanted);
}

LoginItemResult LoginItem::ApplyForTask(bool wanted, bool elevatedTaskInstalled)
{
    if (!elevatedTaskInstalled) {
        return Apply(wanted);
    }
    // The task starts Vitalis at sign-in. A Run value would start a second copy without elevation, so only a stale
    // value is removed. "wanted" does not write anything here: the task's own logon trigger carries the setting.
    LoginItemResult result;
    result.controlledByTask = true;
    if (!store_.Read().has_value()) {
        result.ok = true;
        return result;
    }
    std::wstring removeError;
    const bool removed = store_.Remove(removeError);
    if (!store_.Read().has_value()) {
        result.ok = true;
        return result;
    }
    result.error = removed ? L"The Run value is still present after removal" : removeError;
    if (result.error.empty()) {
        result.error = L"The Run value could not be removed";
    }
    return result;
}

std::wstring LoginItem::ExpectedCommand(const std::wstring& executablePath)
{
    return L"\"" + executablePath + L"\"" + kBackgroundArgument;
}

std::optional<std::wstring> RunKeyLoginItemStore::Read()
{
    RegistryKey key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_QUERY_VALUE, key.receive()) != ERROR_SUCCESS) {
        return std::nullopt;
    }

    DWORD type = 0;
    DWORD bytes = 0;
    if (RegQueryValueExW(key.get(), kValueName, nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS ||
        (type != REG_SZ && type != REG_EXPAND_SZ)) {
        return std::nullopt;
    }

    std::wstring value(bytes / sizeof(wchar_t), L'\0');
    const LONG status = RegQueryValueExW(key.get(), kValueName, nullptr, &type,
                                         reinterpret_cast<LPBYTE>(value.data()), &bytes);
    if (status != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) {
        return std::nullopt;
    }

    value.resize(bytes / sizeof(wchar_t));
    // REG_SZ data is stored with a terminating NUL that is not part of the command.
    while (!value.empty() && value.back() == L'\0') {
        value.pop_back();
    }
    return value;
}

bool RunKeyLoginItemStore::Write(const std::wstring& value, std::wstring& error)
{
    RegistryKey key;
    LONG status = RegCreateKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, nullptr, REG_OPTION_NON_VOLATILE,
                                  KEY_SET_VALUE, nullptr, key.receive(), nullptr);
    if (status != ERROR_SUCCESS) {
        error = DescribeError(status);
        return false;
    }

    const DWORD bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
    status = RegSetValueExW(key.get(), kValueName, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                            bytes);
    if (status != ERROR_SUCCESS) {
        error = DescribeError(status);
        return false;
    }
    return true;
}

bool RunKeyLoginItemStore::Remove(std::wstring& error)
{
    RegistryKey key;
    LONG status = RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_SET_VALUE, key.receive());
    if (status == ERROR_FILE_NOT_FOUND) {
        return true;
    }
    if (status != ERROR_SUCCESS) {
        error = DescribeError(status);
        return false;
    }

    status = RegDeleteValueW(key.get(), kValueName);
    if (status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND) {
        return true;
    }
    error = DescribeError(status);
    return false;
}

}  // namespace vitalis
