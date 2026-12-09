#pragma once
// The sensor driver step of the elevated helper (ADR 0010 amendment of 2026-12-08, ADR 0018). EnsureSensorDriver runs as
// the first step of RunEnable. When PawnIO 2.2.0 or later is not installed, it checks the bundled installer (SHA-256 and
// Authenticode), runs it silently, and marks the install as Vitalis's own only when no PawnIO entry existed before the run
// and the registry reads 2.2.0 or later after it. Its outcome is only logged. No failure here changes the exit code of the
// enable. The registry, the installer check and the installer process sit behind interfaces, so the tests run every
// branch with fakes.
#include "Log.h"

#include <string>

namespace vitalis::elevated {

// The PawnIO version the sensor readings need, the installer arguments and its timeout (contracts.md).
inline constexpr wchar_t kPawnIoRequiredVersion[] = L"2.2.0";
inline constexpr wchar_t kPawnIoInstallArguments[] = L"-install -silent";
inline constexpr unsigned kPawnIoInstallTimeoutMs = 60000;

// SHA-256 of the bundled PawnIO_setup.exe 2.2.0 as lowercase hex: the line of native/windows/third_party/pawnio/SHA256SUMS
// for that file. sensor_driver_install_tests.cpp checks that the two agree.
inline constexpr char kPawnIoInstallerSha256[] = "1f519a22e47187f70a1379a48ca604981c4fcf694f4e65b734aaa74a9fba3032";

// Installer exit codes that count as success: 0, and 3010 (reboot required).
inline constexpr unsigned long kPawnIoExitSuccess = 0;
inline constexpr unsigned long kPawnIoExitRebootRequired = 3010;

// The diagnostics of the sensor driver step: IElevatedHelperHost::Record in production. Messages never hold a command
// line or a user name.
class ILog {
public:
    virtual ~ILog() = default;

    virtual void Record(LogLevel level, const std::string& message) = 0;
};

// The PawnIO uninstall entry (64-bit view of HKLM) and the marker that Vitalis writes after its own install.
class ISensorDriverRegistry {
public:
    virtual ~ISensorDriverRegistry() = default;

    // True when the PawnIO uninstall entry exists, whatever its version. False when it is missing or cannot be opened.
    virtual bool PawnIoEntryExists() = 0;

    // DisplayVersion of the PawnIO uninstall entry. False when the entry or the value is missing or cannot be read.
    virtual bool PawnIoVersion(std::wstring& version) = 0;

    // Writes HKLM\SOFTWARE\Vitalis, value PawnIOInstalledByVitalis = 1 (REG_DWORD). False on failure.
    virtual bool WriteInstalledMarker() = 0;
};

// Runs an installer process and waits for it. True when the process ran to its end, and exitCode is its exit code.
// False when it could not run or did not end in time, and exitCode is then the reason: a Win32 error code, or
// WAIT_TIMEOUT (258) when the wait ran out.
class IInstallerRunner {
public:
    virtual ~IInstallerRunner() = default;

    virtual bool Run(const std::wstring& exePath, const std::wstring& args, unsigned timeoutMs,
                     unsigned long& exitCode) = 0;
};

// The verdict of the installer check. Anything but Trusted refuses the installer.
enum class InstallerTrust {
    Trusted,           // the SHA-256 matches kPawnIoInstallerSha256 and the Authenticode signature is valid
    Unreadable,        // the file cannot be opened or read to hash it
    HashMismatch,      // the SHA-256 differs from kPawnIoInstallerSha256
    SignatureInvalid,  // WinVerifyTrust does not accept the Authenticode signature
};

// Checks the bundled installer right before it is launched: its SHA-256 first, then its Authenticode signature. Both
// checks stay offline (no revocation check and no URL retrieval outside the cache).
class IInstallerVerifier {
public:
    virtual ~IInstallerVerifier() = default;

    virtual InstallerTrust Verify(const std::wstring& installerPath) = 0;
};

enum class SensorDriverOutcome {
    Present,         // PawnIO 2.2.0 or later was installed already; nothing ran
    Installed,       // the installer exited 0
    RebootRequired,  // the installer exited 3010
    Failed,          // the installer could not run, timed out or exited with another code; no marker
    Refused,         // the installer check refused the file; nothing ran, no marker
};

// Ensures PawnIO 2.2.0 or later. installerPath is the bundled PawnIO_setup.exe, and verifier checks it right before the
// installer runs. Logs one line per outcome (contracts.md) and never throws. The result is informational: the caller does
// not change its own result by it.
SensorDriverOutcome EnsureSensorDriver(ISensorDriverRegistry& registry, IInstallerRunner& runner,
                                       IInstallerVerifier& verifier, const std::wstring& installerPath, ILog& log);

// Production registry: RegOpenKeyExW and RegGetValueW on the uninstall entry in the 64-bit view, and RegSetKeyValueW for
// the marker.
class RegistrySensorDriver final : public ISensorDriverRegistry {
public:
    bool PawnIoEntryExists() override;
    bool PawnIoVersion(std::wstring& version) override;
    bool WriteInstalledMarker() override;
};

// Production verifier: a BCrypt SHA-256 of the file, then WinVerifyTrust with WINTRUST_ACTION_GENERIC_VERIFY_V2, no UI,
// no revocation check and cache-only URL retrieval.
class WinInstallerVerifier final : public IInstallerVerifier {
public:
    InstallerTrust Verify(const std::wstring& installerPath) override;
};

// The installer check of the production host: the default of IElevatedHelperHost::InstallerVerifier (ElevatedTask.h).
IInstallerVerifier& ProductionInstallerVerifier();

// Production runner: CreateProcessW without a console window, started in the system folder, a wait with the timeout, and
// TerminateProcess when the timeout runs out. The command line is "<exePath>" followed by args.
class ProcessInstallerRunner final : public IInstallerRunner {
public:
    bool Run(const std::wstring& exePath, const std::wstring& args, unsigned timeoutMs,
             unsigned long& exitCode) override;
};

}  // namespace vitalis::elevated
