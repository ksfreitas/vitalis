// Layout diff tests (FR-010, FR-014, US-001). DiffTrayIdentities decides which icons a layout change
// removes and whether every icon must be added again, because Windows orders icons by insertion.
#include "TestHarness.h"

#include "Platform/TrayModel.h"

#include <cstddef>
#include <optional>
#include <vector>

namespace {

// The identity of an indicator. Every key the tests use has one, so a missing GUID fails the check instead of
// becoming the zero GUID.
GUID Id(const char* indicator, std::optional<int> gpu = std::nullopt)
{
    // The slot is an int so call sites pass plain literals; the narrowing to the slot type is explicit here.
    std::optional<std::uint8_t> slot;
    if (gpu.has_value()) {
        slot = static_cast<std::uint8_t>(gpu.value());
    }
    const std::optional<GUID> guid = vitalis::TrayGuidFor(indicator, slot);
    CHECK(guid.has_value());
    return guid.value_or(GUID{});
}

}  // namespace

TEST(layout_diff_identical_sequences_change_nothing)
{
    const std::vector<GUID> ids = {Id("cpu"), Id("mem"), Id("disk:0")};
    const vitalis::TrayIdentityDiff diff = vitalis::DiffTrayIdentities(ids, ids);
    CHECK(diff.removed.empty());
    CHECK(!diff.readdAll);
}

TEST(layout_diff_removal_keeps_the_other_icons)
{
    const vitalis::TrayIdentityDiff diff =
        vitalis::DiffTrayIdentities({Id("cpu"), Id("mem"), Id("disk:0")}, {Id("cpu"), Id("disk:0")});
    CHECK(!diff.readdAll);
    CHECK(diff.removed == std::vector<std::size_t>({1}));
}

TEST(layout_diff_gpu_slots_are_separate_icons)
{
    // Each GPU slot has its own identity, so removing GPU1 removes only its icon and keeps the others in place.
    const std::vector<GUID> four = {Id("gpu", 0), Id("gpu", 1), Id("gpu", 2), Id("gpu", 3)};
    for (std::size_t i = 0; i < four.size(); ++i) {
        for (std::size_t j = i + 1; j < four.size(); ++j) {
            CHECK(!IsEqualGUID(four[i], four[j]));
        }
    }
    const vitalis::TrayIdentityDiff diff = vitalis::DiffTrayIdentities(four, {Id("gpu", 0), Id("gpu", 2), Id("gpu", 3)});
    CHECK(!diff.readdAll);
    CHECK(diff.removed == std::vector<std::size_t>({1}));
}

TEST(layout_diff_removal_with_addition_readds_every_icon)
{
    // mem leaves and disk:0 arrives: the new icon is an insertion, so every icon is added again.
    const vitalis::TrayIdentityDiff diff = vitalis::DiffTrayIdentities({Id("cpu"), Id("mem")}, {Id("cpu"), Id("disk:0")});
    CHECK(diff.readdAll);
    CHECK(diff.removed == std::vector<std::size_t>({1}));
}

TEST(layout_diff_addition_readds_every_icon)
{
    const vitalis::TrayIdentityDiff diff = vitalis::DiffTrayIdentities({Id("cpu")}, {Id("cpu"), Id("mem")});
    CHECK(diff.readdAll);
    CHECK(diff.removed.empty());
}

TEST(layout_diff_reorder_readds_every_icon)
{
    const vitalis::TrayIdentityDiff diff = vitalis::DiffTrayIdentities({Id("cpu"), Id("mem")}, {Id("mem"), Id("cpu")});
    CHECK(diff.readdAll);
    CHECK(diff.removed.empty());
}

TEST(layout_diff_removal_with_reorder_readds_every_icon)
{
    const vitalis::TrayIdentityDiff diff =
        vitalis::DiffTrayIdentities({Id("cpu"), Id("mem"), Id("disk:0")}, {Id("disk:0"), Id("cpu")});
    CHECK(diff.readdAll);
    CHECK(diff.removed == std::vector<std::size_t>({1}));
}

TEST(layout_diff_from_nothing_adds_everything)
{
    const vitalis::TrayIdentityDiff diff = vitalis::DiffTrayIdentities({}, {Id("cpu")});
    CHECK(diff.readdAll);
    CHECK(diff.removed.empty());
}

TEST(layout_diff_removing_everything_readds_nothing)
{
    const vitalis::TrayIdentityDiff diff = vitalis::DiffTrayIdentities({Id("cpu"), Id("mem")}, {});
    CHECK(!diff.readdAll);
    CHECK(diff.removed == std::vector<std::size_t>({0, 1}));
}

TEST(layout_diff_both_empty_changes_nothing)
{
    const vitalis::TrayIdentityDiff diff = vitalis::DiffTrayIdentities({}, {});
    CHECK(!diff.readdAll);
    CHECK(diff.removed.empty());
}
