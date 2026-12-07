#pragma once
// Foreground activation with a fallback, shared by the hover panels and the tray context menu (FR-025, FR-033).

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace vitalis {

// Foreground for a window that SetForegroundWindow refused. The calling thread shares the input queue of the current
// foreground thread for the duration of the call (AttachThreadInput), which lets the call succeed. True when Windows
// granted it.
bool ForceForeground(HWND window);

}  // namespace vitalis
