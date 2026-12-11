#pragma once
// Taskbar widget support: the Windows build check that decides whether the taskbar mode is offered.
// The taskbar widget needs Windows 11, build 22000 or later. IsTaskbarModeSupported is pure (no OS calls).
// CurrentBuild reads the running build from RtlGetVersion, which the compatibility manifest does not change.

namespace vitalis {

// True when the build number is 22000 (the first Windows 11 build) or later. Build 0 (unknown) is not supported.
bool IsTaskbarModeSupported(unsigned long build);

// The running Windows build number (dwBuildNumber of RtlGetVersion). Returns 0 when the call is unavailable.
unsigned long CurrentBuild();

}  // namespace vitalis
