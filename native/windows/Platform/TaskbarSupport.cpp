#include "TaskbarSupport.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace vitalis {
namespace {

// Windows 11 is build 22000. The taskbar widget is offered from that build on.
constexpr unsigned long kFirstTaskbarBuild = 22000;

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

}  // namespace vitalis
