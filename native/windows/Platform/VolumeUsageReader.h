#pragma once
// The used space of one volume, read once from the file system (GetDiskFreeSpaceExW). path is a drive root such as "D:\" or a
// volume GUID path ending in a backslash. The settings process calls it off the UI thread and keeps no handle to the volume.

#include "DisksRowModel.h"

#include <string>

namespace vitalis {

// The usage of path. known is false when the call fails (the volume is not mounted, or the path is not a volume). Never throws.
VolumeUsage ReadVolumeUsage(const std::wstring& path);

}  // namespace vitalis
