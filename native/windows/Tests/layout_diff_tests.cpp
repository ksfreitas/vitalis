// Layout diff tests (FR-010, FR-014, US-001). DiffTrayIdentities decides which icons a layout change
// removes and whether every icon must be added again, because Windows orders icons by insertion.
#include "TestHarness.h"

#include "Platform/TrayModel.h"

#include <cstddef>
#include <optional>
#include <vector>

namespace {

GUID Id(const char* indicator, std::optional<std::uint8_t> gpu = std::nullopt)
{
    const std::optional<GUID> guid = vitalis::TrayGuidFor(indicator, gpu);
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
