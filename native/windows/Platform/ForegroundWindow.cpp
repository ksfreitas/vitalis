// Foreground activation with a fallback. Declaration and rule in ForegroundWindow.h.
#include "ForegroundWindow.h"

namespace vitalis {

bool ForceForeground(HWND window)
{
    const HWND foreground = GetForegroundWindow();
    const DWORD foregroundThread = GetWindowThreadProcessId(foreground, nullptr);
    const DWORD thisThread = GetCurrentThreadId();
    const bool attached = foregroundThread != 0 && foregroundThread != thisThread &&
                          AttachThreadInput(thisThread, foregroundThread, TRUE) != FALSE;
    const BOOL granted = SetForegroundWindow(window);
    if (attached) {
        AttachThreadInput(thisThread, foregroundThread, FALSE);
    }
    return granted != FALSE;
}

}  // namespace vitalis
