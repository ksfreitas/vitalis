#include "TaskbarSupport.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace vitalis {
namespace {

// Windows 11 is build 22000. The taskbar widget is offered from that build on.
constexpr unsigned long kFirstTaskbarBuild = 22000;

// Reads one DWORD value of the Explorer key of the current user. Empty when the value is missing or is not a DWORD.
std::optional<unsigned long> ReadExplorerDword(const wchar_t* name)
{
    DWORD value = 0;
    DWORD size = static_cast<DWORD>(sizeof(value));
    const LSTATUS status =
        RegGetValueW(HKEY_CURRENT_USER, kExplorerAdvancedKey, name, RRF_RT_REG_DWORD, nullptr, &value, &size);
    if (status != ERROR_SUCCESS) {
        return std::nullopt;
    }
    return value;
}

}  // namespace

bool IsTaskbarModeSupported(unsigned long build)
{
    return build >= kFirstTaskbarBuild;
}

unsigned long CurrentBuild()
{
    // ntdll.dll is loaded in every process, so its handle is taken without loading it again. RtlGetVersion is
    // looked up at run time; when it is missing, the build is reported as 0 (unknown).
    using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
    static const unsigned long build = [] {
        const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        if (ntdll == nullptr) {
            return 0UL;
        }
        const auto rtlGetVersion = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"));
        if (rtlGetVersion == nullptr) {
            return 0UL;
        }
        RTL_OSVERSIONINFOW info{};
        info.dwOSVersionInfoSize = static_cast<DWORD>(sizeof(info));
        // A zero status is STATUS_SUCCESS.
        if (rtlGetVersion(&info) != 0) {
            return 0UL;
        }
        return info.dwBuildNumber;
    }();
    return build;
}

TaskbarRegistryValues ReadTaskbarRegistryValues()
{
    TaskbarRegistryValues values;
    values.alignment = ReadExplorerDword(L"TaskbarAl");
    values.widgets = ReadExplorerDword(L"TaskbarDa");
    return values;
}

bool IsTaskbarCentered(std::optional<unsigned long> taskbarAl)
{
    return taskbarAl.value_or(1) != 0;
}

}  // namespace vitalis
