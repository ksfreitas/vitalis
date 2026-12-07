#pragma once
// The tray icon of a disk row of the Disks page: the bar style at 32 px, with the label and the used share of the volume.
// Pure: the page renders the spec with TrayRenderer and shows the picture in the row's chip. The state follows the
// thresholds of the disk's indicator (disk:<slot>), as the core does for a value, so the chip matches the tray.

#include "DisksRowModel.h"
#include "TrayRenderer.h"

#include <cstdint>
#include <optional>
#include <string>

namespace vitalis {

// Edge of the chip's icon in pixels. The chip is 40 DIP and the icon is 32 px, as the tray icon rows of the Indicators page.
inline constexpr std::uint32_t kDiskChipIconPx = 32;

// The spec of the chip. warn and crit are the warn and crit members of the disk's indicator, empty when it has none.
// State 3 (unavailable, a dash and no bar) when the usage is unknown or the volume has no size; otherwise 2 at or above
// crit, 1 at or above warn, and 0
// below, or without thresholds. alertColor and lightTaskbar go to the spec unchanged.
TrayIconSpec DiskChipSpec(const std::wstring& label, const VolumeUsage& usage, std::optional<double> warn,
                          std::optional<double> crit, bool alertColor, bool lightTaskbar);

// True when the taskbar uses the light theme (SystemUsesLightTheme). A missing value reads as light, as the tray does.
bool TaskbarUsesLightTheme();

}  // namespace vitalis
