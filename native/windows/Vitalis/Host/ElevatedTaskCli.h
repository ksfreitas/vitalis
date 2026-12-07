#pragma once
// The helper of the optional elevated mode (ADR 0010): Vitalis.exe --elevated-task enable|disable. Main.cpp runs it
// before any window and before the single-instance check. It creates no window and no tray icon, and it exits with
// the codes of Platform/ElevatedMode.h.
#include "Platform/ElevatedMode.h"

#include <windows.h>

namespace vitalis::host {

// Runs the helper for the verb and returns its exit code. It logs to the same vitalis.log as the resident.
DWORD RunElevatedTaskCli(elevated::ElevatedTaskVerb verb);

}  // namespace vitalis::host
