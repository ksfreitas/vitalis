#pragma once
#include <optional>
#include <string>

namespace vitalis {

// The per-app GPU preference of Windows (Settings > System > Display > Graphics). Windows keeps it per user under
// HKCU\Software\Microsoft\DirectX\UserGpuPreferences: the value name is the full path of the executable, and the data
// is a REG_SZ such as "GpuPreference=1;" (0 = system decides, 1 = power saving, 2 = high performance).
// Vitalis asks for power saving, so its panels, tray menu and settings window draw on the integrated GPU. An entry
// that already exists is never overwritten, whatever it says, so a choice made in Windows Settings is kept
// (ADR 0001, amendment of 2026-12-07).
//
// The two pure functions need no registry. The other functions touch the registry of the current user only.

// The data of the power saving preference: "GpuPreference=1;".
std::wstring PowerSavingGpuPreferenceValue();

// True only when no entry exists for the executable. An entry of any content, an empty one included, is the user's
// choice or already ours, and stays as it is.
bool ShouldWriteGpuPreference(const std::optional<std::wstring>& existing);

// Written: the power saving entry was created. AlreadySet: an entry existed and was left alone. Failed: the registry
// refused an operation, or the path was empty.
enum class GpuPreferenceResult { Written, AlreadySet, Failed };

// Creates the power saving entry for executablePath when no entry exists yet. Never throws and never shows UI.
GpuPreferenceResult EnsurePowerSavingGpuPreference(const std::wstring& executablePath);

// Full path of the running executable, or an empty string when the system does not report one.
std::wstring CurrentExecutablePath();

}  // namespace vitalis
