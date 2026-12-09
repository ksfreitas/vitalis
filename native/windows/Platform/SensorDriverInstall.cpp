#include "SensorDriverInstall.h"

#include <windows.h>
#include <bcrypt.h>
#include <wintrust.h>
#include <softpub.h>

#include <cstddef>
#include <string>
#include <vector>

#pragma comment(lib, "Bcrypt.lib")
#pragma comment(lib, "wintrust.lib")

namespace vitalis::elevated {
namespace {

// The uninstall entry that the PawnIO installer writes.
constexpr wchar_t kPawnIoUninstallKey[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\PawnIO";
constexpr wchar_t kDisplayVersionValue[] = L"DisplayVersion";

// The Vitalis marker that Uninstall-Vitalis.ps1 reads before it removes PawnIO.
constexpr wchar_t kVitalisKey[] = L"SOFTWARE\\Vitalis";
constexpr wchar_t kInstalledMarkerValue[] = L"PawnIOInstalledByVitalis";

// Digits allowed in one part of a version. Nine digits always fit an unsigned long.
constexpr std::size_t kMaxPartDigits = 9;

// Bytes read per call while the installer is hashed.
constexpr DWORD kHashReadBytes = 64 * 1024;

// Length of the system folder buffer in characters. The system folder is far shorter than this.
constexpr std::size_t kSystemFolderChars = 1024;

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

// Splits "a.b.c.d" into its numbers. False for empty text, an empty part, any character other than a digit or a dot,
// or a part with more than kMaxPartDigits digits.
bool ParseVersion(const std::wstring& text, std::vector<unsigned long>& parts)
{
    parts.clear();
    std::size_t digits = 0;
    unsigned long value = 0;
    for (const wchar_t c : text) {
        if (c >= L'0' && c <= L'9') {
            if (digits == kMaxPartDigits) {
                return false;
            }
            value = value * 10UL + static_cast<unsigned long>(c - L'0');
            ++digits;
        } else if (c == L'.' && digits > 0) {
            parts.push_back(value);
            value = 0;
            digits = 0;
        } else {
            return false;
        }
    }
    if (digits == 0) {
        return false;
    }
    parts.push_back(value);
    return true;
}

// True when version is 2.2.0 or newer. The parts are compared as numbers, so 2.10.0 is newer than 2.2.0, and missing
// parts count as 0, so 2.2 and 2.2.0.0 equal 2.2.0. Text that is not a version counts as older.
bool AtLeastRequired(const std::wstring& version)
{
    std::vector<unsigned long> parts;
    if (!ParseVersion(version, parts)) {
        return false;
    }
    const std::vector<unsigned long> required = {2UL, 2UL, 0UL};
    const std::size_t count = parts.size() > required.size() ? parts.size() : required.size();
    for (std::size_t i = 0; i < count; ++i) {
        const unsigned long part = i < parts.size() ? parts[i] : 0UL;
        const unsigned long need = i < required.size() ? required[i] : 0UL;
        if (part != need) {
            return part > need;
        }
    }
    return true;
}

// The log line of a refused installer. Only called for a verdict other than Trusted.
const char* RefusalMessage(InstallerTrust trust)
{
    if (trust == InstallerTrust::Unreadable) {
        return "sensor driver: installer refused, the file could not be read";
    }
    if (trust == InstallerTrust::HashMismatch) {
        return "sensor driver: installer refused, SHA-256 does not match the pinned value";
    }
    if (trust == InstallerTrust::SignatureInvalid) {
        return "sensor driver: installer refused, the Authenticode signature is not valid";
    }
    return "sensor driver: installer refused";
}

// True when a BCrypt status is a success: NTSTATUS values from zero up are success.
bool NtSucceeded(NTSTATUS status)
{
    return status >= 0;
}

// Handle owners of the installer check: each releases its handle on every path out of the function that holds it.
struct FileGuard {
    HANDLE handle = INVALID_HANDLE_VALUE;

    ~FileGuard()
    {
        if (handle != INVALID_HANDLE_VALUE) {
            CloseHandle(handle);
        }
    }
};

struct AlgorithmGuard {
    BCRYPT_ALG_HANDLE handle = nullptr;

    ~AlgorithmGuard()
    {
        if (handle != nullptr) {
            BCryptCloseAlgorithmProvider(handle, 0);
        }
    }
};

struct HashGuard {
    BCRYPT_HASH_HANDLE handle = nullptr;

    ~HashGuard()
    {
        if (handle != nullptr) {
            BCryptDestroyHash(handle);
        }
    }
};

// SHA-256 of the file as 64 lowercase hex digits. False when the file cannot be opened or read, or a BCrypt call fails.
bool Sha256Hex(const std::wstring& path, std::string& hex)
{
    FileGuard file;
    file.handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file.handle == INVALID_HANDLE_VALUE) {
        return false;
    }

    AlgorithmGuard algorithm;
    if (!NtSucceeded(BCryptOpenAlgorithmProvider(&algorithm.handle, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) {
        return false;
    }
    DWORD objectLength = 0;
    DWORD digestLength = 0;
    ULONG resultBytes = 0;
    if (!NtSucceeded(BCryptGetProperty(algorithm.handle, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectLength),
                                       static_cast<ULONG>(sizeof(objectLength)), &resultBytes, 0))) {
        return false;
    }
    if (!NtSucceeded(BCryptGetProperty(algorithm.handle, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&digestLength),
                                       static_cast<ULONG>(sizeof(digestLength)), &resultBytes, 0))) {
        return false;
    }

    // The hash object outlives the hash handle: it is declared first, so the handle is destroyed before it.
    std::vector<UCHAR> hashObject(objectLength);
    std::vector<UCHAR> digest(digestLength);
    HashGuard hash;
    if (!NtSucceeded(BCryptCreateHash(algorithm.handle, &hash.handle, hashObject.data(), objectLength, nullptr, 0,
                                      0))) {
        return false;
    }

    std::vector<UCHAR> chunk(kHashReadBytes);
    for (;;) {
        DWORD read = 0;
        if (!ReadFile(file.handle, chunk.data(), static_cast<DWORD>(chunk.size()), &read, nullptr)) {
            return false;
        }
        if (read == 0) {
            break;
        }
        if (!NtSucceeded(BCryptHashData(hash.handle, chunk.data(), read, 0))) {
            return false;
        }
    }
    if (!NtSucceeded(BCryptFinishHash(hash.handle, digest.data(), digestLength, 0))) {
        return false;
    }

    constexpr char digits[] = "0123456789abcdef";
    hex.clear();
    for (const UCHAR unit : digest) {
        hex.push_back(digits[unit >> 4]);
        hex.push_back(digits[unit & 0x0F]);
    }
    return true;
}

// WinVerifyTrust on the Authenticode signature of the file. No UI, no revocation check, and URL retrieval only from the
// cache, so the check makes no network call.
bool SignatureTrusted(const std::wstring& path)
{
    WINTRUST_FILE_INFO fileInfo{};
    fileInfo.cbStruct = static_cast<DWORD>(sizeof(fileInfo));
    fileInfo.pcwszFilePath = path.c_str();

    WINTRUST_DATA data{};
    data.cbStruct = static_cast<DWORD>(sizeof(data));
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &fileInfo;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;

    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const LONG status = WinVerifyTrust(nullptr, &action, &data);
    // The verification state is released by a second call with WTD_STATEACTION_CLOSE.
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(nullptr, &action, &data);
    return status == ERROR_SUCCESS;
}

}  // namespace

SensorDriverOutcome EnsureSensorDriver(ISensorDriverRegistry& registry, IInstallerRunner& runner,
                                       IInstallerVerifier& verifier, const std::wstring& installerPath, ILog& log)
{
    try {
        // Any PawnIO entry counts, whatever its version: a driver that another tool installed is never marked as ours.
        const bool existedBefore = registry.PawnIoEntryExists();
        std::wstring version;
        if (registry.PawnIoVersion(version) && AtLeastRequired(version)) {
            log.Record(LogLevel::Info, "sensor driver: present " + ToUtf8(version));
            return SensorDriverOutcome::Present;
        }

        // The installer is checked right before it runs. A refusal runs nothing and writes no marker.
        const InstallerTrust trust = verifier.Verify(installerPath);
        if (trust != InstallerTrust::Trusted) {
            log.Record(LogLevel::Error, RefusalMessage(trust));
            return SensorDriverOutcome::Refused;
        }

        unsigned long exitCode = 0;
        const bool ran = runner.Run(installerPath, kPawnIoInstallArguments, kPawnIoInstallTimeoutMs, exitCode);
        if (!ran || (exitCode != kPawnIoExitSuccess && exitCode != kPawnIoExitRebootRequired)) {
            // When the process did not run to its end, exitCode holds the reason (the runner's contract).
            log.Record(LogLevel::Error, "sensor driver: install failed " + std::to_string(exitCode));
            return SensorDriverOutcome::Failed;
        }
        const bool rebootRequired = exitCode == kPawnIoExitRebootRequired;

        // The version the registry reports after the run. Only a readable 2.2.0 or later earns the marker, and only when no
        // PawnIO existed before. Every other result is logged as it is; the bundled version is never substituted.
        std::wstring installed;
        if (!registry.PawnIoVersion(installed) || installed.empty()) {
            log.Record(LogLevel::Error,
                       "sensor driver: installed, but the version could not be read; no marker is written");
        } else if (!AtLeastRequired(installed)) {
            log.Record(LogLevel::Error, "sensor driver: the version after the install is " + ToUtf8(installed) + ", not " +
                                            ToUtf8(kPawnIoRequiredVersion) + " or later; no marker is written");
        } else {
            log.Record(LogLevel::Info, "sensor driver: installed " + ToUtf8(installed));
            if (existedBefore) {
                log.Record(LogLevel::Info, "sensor driver: an earlier PawnIO was present, so no marker is written");
            } else if (!registry.WriteInstalledMarker()) {
                // A marker that cannot be written does not undo the install; the line says so.
                log.Record(LogLevel::Error, "sensor driver: the install marker could not be written");
            }
        }
        if (rebootRequired) {
            log.Record(LogLevel::Info, "sensor driver: reboot required");
        }
        return rebootRequired ? SensorDriverOutcome::RebootRequired : SensorDriverOutcome::Installed;
    } catch (...) {
        // The step never fails the enable: any unexpected error is a failed install.
        log.Record(LogLevel::Error, "sensor driver: install failed, unexpected error");
        return SensorDriverOutcome::Failed;
    }
}

bool RegistrySensorDriver::PawnIoEntryExists()
{
    // The 64-bit view of HKLM, the same view as the version read below.
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kPawnIoUninstallKey, 0, KEY_READ | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS) {
        return false;
    }
    RegCloseKey(key);
    return true;
}

bool RegistrySensorDriver::PawnIoVersion(std::wstring& version)
{
    // RegGetValueW takes no access mask. RRF_SUBKEY_WOW6464KEY reads the subkey in the 64-bit view (KEY_WOW64_64KEY).
    constexpr DWORD flags = RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY;
    DWORD bytes = 0;
    const LSTATUS sizeStatus = RegGetValueW(HKEY_LOCAL_MACHINE, kPawnIoUninstallKey, kDisplayVersionValue, flags,
                                            nullptr, nullptr, &bytes);
    if (sizeStatus != ERROR_SUCCESS || bytes < sizeof(wchar_t)) {
        return false;
    }
    std::wstring buffer(bytes / sizeof(wchar_t), L'\0');
    // The size of the buffer in bytes is the size the second call may fill.
    bytes = static_cast<DWORD>(buffer.size() * sizeof(wchar_t));
    const LSTATUS status = RegGetValueW(HKEY_LOCAL_MACHINE, kPawnIoUninstallKey, kDisplayVersionValue, flags, nullptr,
                                        buffer.data(), &bytes);
    if (status != ERROR_SUCCESS) {
        return false;
    }
    version = buffer.c_str();
    return true;
}

bool RegistrySensorDriver::WriteInstalledMarker()
{
    const DWORD marker = 1;
    return RegSetKeyValueW(HKEY_LOCAL_MACHINE, kVitalisKey, kInstalledMarkerValue, REG_DWORD, &marker,
                           static_cast<DWORD>(sizeof(marker))) == ERROR_SUCCESS;
}

InstallerTrust WinInstallerVerifier::Verify(const std::wstring& installerPath)
{
    std::string hex;
    if (!Sha256Hex(installerPath, hex)) {
        return InstallerTrust::Unreadable;
    }
    if (hex != kPawnIoInstallerSha256) {
        return InstallerTrust::HashMismatch;
    }
    return SignatureTrusted(installerPath) ? InstallerTrust::Trusted : InstallerTrust::SignatureInvalid;
}

IInstallerVerifier& ProductionInstallerVerifier()
{
    static WinInstallerVerifier verifier;
    return verifier;
}

bool ProcessInstallerRunner::Run(const std::wstring& exePath, const std::wstring& args, unsigned timeoutMs,
                                 unsigned long& exitCode)
{
    // The installer starts in the system folder (System32), not in the folder of the bundled file.
    std::wstring systemFolder(kSystemFolderChars, L'\0');
    const UINT folderLength = GetSystemDirectoryW(systemFolder.data(), static_cast<UINT>(systemFolder.size()));
    if (folderLength == 0 || folderLength >= systemFolder.size()) {
        exitCode = folderLength == 0 ? GetLastError() : ERROR_INSUFFICIENT_BUFFER;
        return false;
    }
    systemFolder.resize(folderLength);

    // CreateProcessW may change its command line, so the text lives in a buffer of its own.
    std::wstring commandLine = L"\"" + exePath + L"\" " + args;
    STARTUPINFOW startup{};
    startup.cb = static_cast<DWORD>(sizeof(startup));
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exePath.c_str(), commandLine.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        systemFolder.c_str(), &startup, &process)) {
        // A missing file gives ERROR_FILE_NOT_FOUND (2) here.
        exitCode = GetLastError();
        return false;
    }

    bool ran = false;
    const DWORD wait = WaitForSingleObject(process.hProcess, static_cast<DWORD>(timeoutMs));
    if (wait == WAIT_OBJECT_0) {
        DWORD code = 0;
        if (GetExitCodeProcess(process.hProcess, &code) != FALSE) {
            exitCode = code;
            ran = true;
        } else {
            exitCode = GetLastError();
        }
    } else if (wait == WAIT_TIMEOUT) {
        // The installer is killed, so a stuck run cannot hold the enable.
        TerminateProcess(process.hProcess, 1);
        exitCode = static_cast<DWORD>(WAIT_TIMEOUT);
    } else {
        exitCode = GetLastError();
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return ran;
}

}  // namespace vitalis::elevated
