// Tests of the used share that the Indicators preview shows for a disk (Platform/DiskPreviewUsage): the chain from the slot
// to the disk, to its volume, to the used percent, and the cases that give no reading. No volume is read here.
#include "TestHarness.h"

#include "Platform/CoreJson.h"
#include "Platform/DiskPreviewUsage.h"
#include "Platform/DisksRowModel.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

const std::string kSystemVolume = "volume-system";
const std::string kDataVolume = "volume-data";

vitalis::VolumeCapability Volume(const std::string& id, const std::string& mount, bool system)
{
    vitalis::VolumeCapability volume;
    volume.id = id;
    volume.mount = mount;
    volume.system = system;
    return volume;
}

std::optional<vitalis::Capabilities> Listing(std::vector<vitalis::VolumeCapability> volumes)
{
    vitalis::Capabilities capabilities;
    capabilities.volumes = std::move(volumes);
    return capabilities;
}

vitalis::VolumeUsage Known(std::uint64_t total, std::uint64_t free)
{
    vitalis::VolumeUsage usage;
    usage.known = true;
    usage.totalBytes = total;
    usage.freeBytes = free;
    return usage;
}

}  // namespace

TEST(disk_preview_percent_is_the_used_share_of_the_slot_volume)
{
    const std::optional<vitalis::Capabilities> capabilities =
        Listing({ Volume(kSystemVolume, "C:\\", true), Volume(kDataVolume, "D:\\", false) });
    const std::vector<vitalis::MonitoredDisk> disks = { { 0, "" }, { 1, kDataVolume } };
    const std::map<std::string, vitalis::VolumeUsage> usage = { { kDataVolume, Known(1000, 250) } };

    CHECK_EQ(vitalis::DiskUsedPercentFor(1, disks, capabilities, usage).value_or(-1), 75);
}

TEST(disk_preview_percent_resolves_the_system_disk_to_the_system_volume)
{
    // A disk with the empty id monitors the system volume (the core resolves it at runtime).
    const std::optional<vitalis::Capabilities> capabilities =
        Listing({ Volume(kSystemVolume, "C:\\", true), Volume(kDataVolume, "D:\\", false) });
    const std::vector<vitalis::MonitoredDisk> disks = { { 0, "" } };
    const std::map<std::string, vitalis::VolumeUsage> usage = { { kSystemVolume, Known(1000, 500) } };

    CHECK_EQ(vitalis::DiskUsedPercentFor(0, disks, capabilities, usage).value_or(-1), 50);
}

TEST(disk_preview_percent_is_none_for_an_unknown_slot)
{
    const std::optional<vitalis::Capabilities> capabilities =
        Listing({ Volume(kSystemVolume, "C:\\", true), Volume(kDataVolume, "D:\\", false) });
    const std::vector<vitalis::MonitoredDisk> disks = { { 0, "" }, { 1, kDataVolume } };
    const std::map<std::string, vitalis::VolumeUsage> usage = { { kDataVolume, Known(1000, 250) } };

    CHECK(!vitalis::DiskUsedPercentFor(5, disks, capabilities, usage).has_value());
}

TEST(disk_preview_percent_is_none_for_a_missing_volume)
{
    const std::optional<vitalis::Capabilities> capabilities = Listing({ Volume(kDataVolume, "D:\\", false) });
    const std::map<std::string, vitalis::VolumeUsage> usage = { { kDataVolume, Known(1000, 250) } };

    // The disk monitors a volume that capabilities.json does not list.
    const std::vector<vitalis::MonitoredDisk> gone = { { 1, "volume-gone" } };
    CHECK(!vitalis::DiskUsedPercentFor(1, gone, capabilities, usage).has_value());

    // The system disk has no system volume to resolve to.
    const std::vector<vitalis::MonitoredDisk> systemDisk = { { 0, "" } };
    CHECK(!vitalis::DiskUsedPercentFor(0, systemDisk, capabilities, usage).has_value());

    // capabilities.json could not be read: no volume is known.
    const std::vector<vitalis::MonitoredDisk> data = { { 1, kDataVolume } };
    CHECK(!vitalis::DiskUsedPercentFor(1, data, std::nullopt, usage).has_value());
}

TEST(disk_preview_percent_is_none_for_unknown_usage)
{
    const std::optional<vitalis::Capabilities> capabilities = Listing({ Volume(kDataVolume, "D:\\", false) });
    const std::vector<vitalis::MonitoredDisk> disks = { { 1, kDataVolume } };

    // The volume was not read at all.
    const std::map<std::string, vitalis::VolumeUsage> none;
    CHECK(!vitalis::DiskUsedPercentFor(1, disks, capabilities, none).has_value());

    // The read of the volume failed: the entry is present but not known.
    vitalis::VolumeUsage failed;
    failed.known = false;
    const std::map<std::string, vitalis::VolumeUsage> unknown = { { kDataVolume, failed } };
    CHECK(!vitalis::DiskUsedPercentFor(1, disks, capabilities, unknown).has_value());
}

TEST(disk_canonical_volume_id_resolves_the_empty_id_to_the_system_volume)
{
    const std::optional<vitalis::Capabilities> capabilities =
        Listing({ Volume(kDataVolume, "D:\\", false), Volume(kSystemVolume, "C:\\", true) });

    CHECK_EQ(vitalis::CanonicalVolumeId("", capabilities), kSystemVolume);
    CHECK_EQ(vitalis::CanonicalVolumeId(kDataVolume, capabilities), kDataVolume);
    // No system volume listed, or no capabilities: the empty id stays empty.
    CHECK_EQ(vitalis::CanonicalVolumeId("", Listing({ Volume(kDataVolume, "D:\\", false) })), std::string());
    CHECK_EQ(vitalis::CanonicalVolumeId("", std::nullopt), std::string());
}
