#include "SystemMotion.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace vitalis {

bool ClientAreaAnimationEnabled()
{
    BOOL enabled = FALSE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) == FALSE) {
        return false;
    }
    return enabled != FALSE;
}

}  // namespace vitalis
