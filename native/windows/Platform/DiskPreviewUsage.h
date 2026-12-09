#pragma once
// The used share of the volume behind a disk indicator (disk:N), for the Indicators preview of the settings window. Pure: no
// WinRT and no Win32, so tests.exe checks the rule. The volume of a disk is resolved as the Disks page resolves it: an empty
// volume id is the system volume of capabilities.json. The usage itself is read by the caller (VolumeUsageReader), off the UI
// thread, and passed in here.

#include "CoreJson.h"
#include "DisksRowModel.h"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace vitalis {

// One entry of the "disks" array of settings.json, as the rule needs it: its slot and its volume id (empty for the system disk).
struct MonitoredDisk {
    int slot = 0;
    std::string id;
};

// The canonical volume id of a disk id: the id itself, or for the empty id the system volume of the capabilities (the first
// volume with system set). Empty when the id is empty and there is no system volume, or when the capabilities are unknown.
// This mirrors DiskSnapshot::Canonical of the Disks page, which is not in Platform.
std::string CanonicalVolumeId(const std::string& id, const std::optional<Capabilities>& capabilities);

// The used share in whole percent (UsedPercent) of the volume that the disk of slot monitors. usageByVolume is keyed by the
// canonical volume id. Nullopt when no disk has the slot, the volume is not listed in the capabilities, or its usage is not
// known. A caller keeps its sample for a nullopt.
std::optional<int> DiskUsedPercentFor(int slot, const std::vector<MonitoredDisk>& disks,
                                      const std::optional<Capabilities>& capabilities,
                                      const std::map<std::string, VolumeUsage>& usageByVolume);

}  // namespace vitalis
