#include "SettingsActivation.h"

namespace vitalis {

bool ActivateSettingsWindow(IWindowOps& ops)
{
    // A minimized window is restored first, so that the foreground request reaches a visible window.
    if (ops.IsMinimized()) {
        ops.Restore();
    }
    if (ops.SetForeground()) {
        return true;
    }
    return ops.ForceForeground();
}

}  // namespace vitalis
