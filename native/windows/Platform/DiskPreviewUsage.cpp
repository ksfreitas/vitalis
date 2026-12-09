#include "DiskPreviewUsage.h"

#include <algorithm>

namespace vitalis {

std::string CanonicalVolumeId(const std::string& id, const std::optional<Capabilities>& capabilities)
{
    if (!id.empty()) {
        return id;
    }
    if (!capabilities) {
        return std::string();
    }
    const auto systemVolume = std::find_if(capabilities->volumes.begin(), capabilities->volumes.end(),
                                           [](const VolumeCapability& volume) { return volume.system; });
    return systemVolume == capabilities->volumes.end() ? std::string() : systemVolume->id;
}

std::optional<int> DiskUsedPercentFor(int slot, const std::vector<MonitoredDisk>& disks,
                                      const std::optional<Capabilities>& capabilities,
                                      const std::map<std::string, VolumeUsage>& usageByVolume)
{
    const auto disk = std::find_if(disks.begin(), disks.end(),
                                   [slot](const MonitoredDisk& entry) { return entry.slot == slot; });
    if (disk == disks.end() || !capabilities) {
        return std::nullopt;
    }

    // The volume must be listed in capabilities.json: a disk on a volume that is gone has no reading.
    const std::string volumeId = CanonicalVolumeId(disk->id, capabilities);
    const bool listed = !volumeId.empty() &&
                        std::any_of(capabilities->volumes.begin(), capabilities->volumes.end(),
                                    [&volumeId](const VolumeCapability& volume) { return volume.id == volumeId; });
    if (!listed) {
        return std::nullopt;
    }

    // The usage of the volume: a volume that was not read, or whose read failed, has no reading.
    const auto usage = usageByVolume.find(volumeId);
    if (usage == usageByVolume.end() || !usage->second.known) {
        return std::nullopt;
    }
    return UsedPercent(usage->second);
}

}  // namespace vitalis
