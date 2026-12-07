#include "VolumeUsageReader.h"

#include <windows.h>

namespace vitalis {

VolumeUsage ReadVolumeUsage(const std::wstring& path)
{
    VolumeUsage usage;
    if (path.empty()) {
        return usage;
    }
    ULARGE_INTEGER freeToCaller{};
    ULARGE_INTEGER total{};
    ULARGE_INTEGER freeTotal{};
    if (!GetDiskFreeSpaceExW(path.c_str(), &freeToCaller, &total, &freeTotal)) {
        return usage;
    }
    usage.known = total.QuadPart > 0;
    usage.totalBytes = total.QuadPart;
    usage.freeBytes = freeTotal.QuadPart;
    return usage;
}

}  // namespace vitalis
