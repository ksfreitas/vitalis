// Tests of the Disks rules for an unknown volume list (Platform/DisksRowModel.h): with no readable capabilities.json the page
// must not claim that a volume is missing or that every volume is monitored. A list that says there are no volumes is a
// different case, and it keeps the same unavailable reason.
#include "TestHarness.h"

#include "Platform/DisksRowModel.h"

TEST(disks_add_without_listed_volumes_is_volumes_unavailable)
{
    // Unknown (no document) and an empty list are the same here: the reason is that the volumes are unavailable.
    CHECK(vitalis::AddAvailabilityOf(0, false, false) == vitalis::AddState::NoVolumes);
    CHECK(vitalis::AddAvailabilityOf(3, false, false) == vitalis::AddState::NoVolumes);
    CHECK(vitalis::AddAvailabilityOf(3, false, true) == vitalis::AddState::NoVolumes);
}

TEST(disks_add_with_listed_volumes_depends_on_a_free_one)
{
    CHECK(vitalis::AddAvailabilityOf(2, true, false) == vitalis::AddState::NoFreeVolume);
    CHECK(vitalis::AddAvailabilityOf(2, true, true) == vitalis::AddState::Enabled);
    CHECK(vitalis::AddAvailabilityOf(0, true, true) == vitalis::AddState::Enabled);
}

TEST(disks_add_limit_is_checked_first)
{
    CHECK(vitalis::AddAvailabilityOf(8, false, false) == vitalis::AddState::LimitReached);
    CHECK(vitalis::AddAvailabilityOf(8, true, true) == vitalis::AddState::LimitReached);
}

TEST(disks_row_is_disconnected_only_when_the_list_is_known)
{
    // A volume that is not in the list is disconnected only when the list was read.
    CHECK(vitalis::DiskVolumeDisconnected(true, false, false));
    CHECK(!vitalis::DiskVolumeDisconnected(false, false, false));
    CHECK(!vitalis::DiskVolumeDisconnected(true, true, false));
    // The system disk has no volume id: it is never disconnected.
    CHECK(!vitalis::DiskVolumeDisconnected(true, false, true));
    CHECK(!vitalis::DiskVolumeDisconnected(false, false, true));
}
