#include "ElevatedTaskCli.h"

#include "CoreBridge.h"
#include "StringIds.h"
#include "Platform/AppPaths.h"
#include "Platform/ElevatedTask.h"
#include "Platform/Log.h"
#include "Platform/LoginItem.h"
#include "Platform/SettingsIpc.h"
#include "Platform/SettingsLauncher.h"
#include "Platform/Strings.h"

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <exception>
#include <optional>
#include <string>

namespace vitalis::host {
namespace {

// The helper's own failure before any step ran (the data folder cannot be resolved). It is not a contract code.
constexpr DWORD kExitCannotStart = 1;

// Upper bound of an executable path (the extended-length path limit).
constexpr std::size_t kMaxPathChars = 32768;

// Full path of the running executable. Empty when the system does not report one.
std::wstring ModulePath()
{
    std::wstring path(MAX_PATH, L'\0');
    while (true) {
        const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (length == 0) {
            return {};
        }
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

// UTF-16 to UTF-8 for the log lines. Empty for empty or invalid input.
std::string ToUtf8(const std::wstring& text)
{
    if (text.empty()) {
        return {};
    }
    const int length = static_cast<int>(text.size());
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        return {};
    }
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), length, out.data(), size, nullptr, nullptr);
    return out;
}

// The executable path as one quoted command-line argument.
std::wstring Quoted(const std::wstring& path)
{
    return L"\"" + path + L"\"";
}

// The production side of the helper: the Win32 calls behind IElevatedHelperHost.
class ProductionHelperHost final : public elevated::IElevatedHelperHost {
public:
    ProductionHelperHost(AppPaths& paths, Log& log) : paths_(paths), log_(log) {}

    bool ProcessElevated() override { return elevated::IsProcessElevated(); }

    std::wstring UserName() override { return elevated::CurrentUserSamName(); }

    std::wstring ResidentPath() override { return elevated::ResidentPathBeside(ModulePath()); }

    // The Description of the logon task, in the language of the system; pt-BR when that language has no text.
    std::wstring TaskDescription() override
    {
        std::wstring text = LoadStringForLanguage(strings::IDS_ELEVATED_TASK_DESCRIPTION, SystemLanguage());
        if (text.empty()) {
            text = LoadStringForLanguage(strings::IDS_ELEVATED_TASK_DESCRIPTION, kLangPtBr);
        }
        return text;
    }

    elevated::ITaskStore& Tasks() override { return tasks_; }

    elevated::ISensorDriverRegistry& SensorDriverRegistry() override { return sensorRegistry_; }

    elevated::IInstallerRunner& InstallerRunner() override { return installerRunner_; }

    bool QuitResident(DWORD timeoutMs) override
    {
        return elevated::QuitResidentProcess(ipc::SystemTransport(), timeoutMs);
    }

    // The same setting the resident reads at its start. The settings role reads settings.json only: no sampling, no
    // capabilities rewrite and no history file, because the resident may still run while the helper works.
    std::optional<bool> StartAtLogin() override
    {
        std::optional<CoreBridge> core =
            CoreBridge::Create(CoreBridgeOptions{paths_.root(), CoreRole::Settings}, &log_);
        if (!core) {
            return std::nullopt;
        }
        const std::optional<SettingsSummary> settings = core->Settings();
        if (!settings) {
            return std::nullopt;
        }
        return settings->startAtLogin;
    }

    bool SetRunValue(bool wanted, std::wstring& error) override
    {
        const std::wstring path = ResidentPath();
        if (path.empty()) {
            error = L"the executable path is unknown";
            return false;
        }
        RunKeyLoginItemStore store;
        LoginItem item(store, path);
        const LoginItemResult result = item.Apply(wanted);
        error = result.error;
        return result.ok;
    }

    bool StartElevatedDirect(const std::wstring& exePath, std::wstring& error) override
    {
        CreateProcessLauncher launcher;
        return launcher.Start(exePath, Quoted(exePath), SettingsFolder(exePath), error);
    }

    bool StartUnelevated(const std::wstring& exePath, std::wstring& error) override
    {
        ShellTokenProcessLauncher launcher;
        return launcher.Start(exePath, Quoted(exePath), SettingsFolder(exePath), error);
    }

    void Record(LogLevel level, const std::string& message) override { log_.log(level, message); }

private:
    AppPaths& paths_;
    Log& log_;
    elevated::TaskSchedulerStore tasks_;
    elevated::RegistrySensorDriver sensorRegistry_;
    elevated::ProcessInstallerRunner installerRunner_;
};

}  // namespace

DWORD RunElevatedTaskCli(elevated::ElevatedTaskVerb verb)
{
    try {
        // The default constructor applies VITALIS_DATA_DIR, as the resident does.
        AppPaths paths;
        if (!paths.ensureCreated()) {
            return kExitCannotStart;
        }
        Log log(paths.logFile(), LogLevel::Info);
        ProductionHelperHost host(paths, log);
        return elevated::RunElevatedTask(verb, host);
    } catch (const std::exception&) {
        // AppPaths throws when the local application data folder cannot be resolved; there is no log to write to.
        return kExitCannotStart;
    }
}

}  // namespace vitalis::host
