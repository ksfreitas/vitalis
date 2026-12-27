#pragma once
// Taskbar widget support: the Windows build check that decides whether the taskbar mode is offered.
// The taskbar widget needs Windows 11, build 22000 or later. IsTaskbarModeSupported is pure (no OS calls).
// CurrentBuild reads the running build from RtlGetVersion, which the compatibility manifest does not change.
// ReadTaskbarRegistryValues reads the two Explorer values of the taskbar (the alignment and the Widgets button) of the
// current user; Vitalis only reads them. IsTaskbarCentered is pure.

#include <optional>

namespace vitalis {

// True when the build number is 22000 (the first Windows 11 build) or later. Build 0 (unknown) is not supported.
bool IsTaskbarModeSupported(unsigned long build);

// The running Windows build number (dwBuildNumber of RtlGetVersion). Returns 0 when the call is unavailable.
unsigned long CurrentBuild();

// The key of the two Explorer values of the taskbar that Vitalis reads and never writes, under HKEY_CURRENT_USER.
inline constexpr wchar_t kExplorerAdvancedKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";

struct TaskbarRegistryValues {
    std::optional<unsigned long> alignment;  // TaskbarAl: 0 is left-aligned
    std::optional<unsigned long> widgets;    // TaskbarDa: only compared, to notice that the Widgets button changed
    bool operator==(const TaskbarRegistryValues&) const = default;
};

// Reads the two values of the current user. A value that is missing or not a DWORD is empty.
TaskbarRegistryValues ReadTaskbarRegistryValues();

// True when the TaskbarAl value means a centered taskbar: every value but 0, and a missing value.
bool IsTaskbarCentered(std::optional<unsigned long> taskbarAl);

}  // namespace vitalis
