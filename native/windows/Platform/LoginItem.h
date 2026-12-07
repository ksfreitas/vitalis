#pragma once
#include <optional>
#include <string>

namespace vitalis {

// Storage for the start-at-login command. Production uses the per-user Run key
// (RunKeyLoginItemStore below); tests substitute a fake so the real registry is never touched.
class ILoginItemStore {
public:
    virtual ~ILoginItemStore() = default;
    // Current Run value, nullopt when absent.
    virtual std::optional<std::wstring> Read() = 0;
    virtual bool Write(const std::wstring& value, std::wstring& error) = 0;
    // Absent already counts as success.
    virtual bool Remove(std::wstring& error) = 0;
};

struct LoginItemResult {
    bool ok = false;
    bool enabled = false;  // the verified state after the call
    std::wstring error;
    // True when the elevated mode task (ADR 0010) owns the start at login, so the Run value is never written.
    bool controlledByTask = false;
};

class LoginItem {
public:
    LoginItem(ILoginItemStore& store, std::wstring executablePath);

    // True only when the stored value equals the expected command.
    bool IsEnabled() const;

    // Writes or removes the value. Reports success only after the stored value has been read back.
    LoginItemResult SetEnabled(bool enable);

    // Writes only when the stored value differs from the wanted state. Enabling needs exactly the
    // expected command, so a stale value that points at another path is rewritten. Disabling needs
    // no value at all, so a stale value is removed.
    LoginItemResult Apply(bool wanted);

    // Apply with the elevated mode task (ADR 0010). When the task is installed it starts Vitalis at sign-in, so the Run
    // value must stay absent: a stale value is removed and the result reports controlledByTask, and nothing is written.
    // Without the task this is Apply(wanted).
    LoginItemResult ApplyForTask(bool wanted, bool elevatedTaskInstalled);

    // "<path>" --background, with the path quoted so spaces survive the shell split.
    static std::wstring ExpectedCommand(const std::wstring& executablePath);

private:
    ILoginItemStore& store_;
    std::wstring executablePath_;
};

// HKCU\Software\Microsoft\Windows\CurrentVersion\Run, value "Vitalis", REG_SZ.
// Per-user, so no elevation is needed.
class RunKeyLoginItemStore : public ILoginItemStore {
public:
    std::optional<std::wstring> Read() override;
    bool Write(const std::wstring& value, std::wstring& error) override;
    bool Remove(std::wstring& error) override;
};

}  // namespace vitalis
