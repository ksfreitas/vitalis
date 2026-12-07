// Layout rules of the settings window controls. See SettingsLayout.h for the metrics and their sources.
#include "SettingsLayout.h"

namespace vitalis {

bool ShouldWrapControl(int widthDip)
{
    return widthDip < kWrapBelowDip;
}

bool ShouldUseCompactNav(int widthDip)
{
    return widthDip < kNavCompactBelowDip;
}

int NestedIndentDip(int iconColumnWidthDip, int gapDip)
{
    return kCardPaddingXDip + iconColumnWidthDip + gapDip;
}

}  // namespace vitalis
