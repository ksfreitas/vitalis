// Tests for the memory of a picked range (RememberPick in Platform/RangeSelection.h): a pick in a module panel writes
// that module's panel memory only, a pick in a floating chart writes the picked range only, and a pick with no memory
// writes nothing.
//
// Pure state: no window and no Direct2D. Both memories are process-wide, so each test resets them first and uses
// module keys that no other test names.

#include "TestHarness.h"

#include "Platform/RangeSelection.h"
#include "Platform/RowGraphRules.h"

#include <cstddef>

namespace {

using vitalis::kDefaultRangeIndex;
using vitalis::RangeMemoryKind;
using vitalis::RememberedRange;
using vitalis::RememberPick;
using vitalis::ResetRememberedRangesForTests;
using vitalis::rowgraph::LastPickedRange;
using vitalis::rowgraph::ResetPickedRangeForTests;

// Private module keys, used by these tests only.
constexpr const char* kPickedModule = "test.policy.picked.module";
constexpr const char* kOtherModule = "test.policy.picked.other";

// Forgets the panel memory and the picked range, so that each test starts from the defaults.
void ResetBothMemories()
{
    ResetRememberedRangesForTests();
    ResetPickedRangeForTests();
}

}  // namespace

TEST(range_memory_per_module_pick_writes_only_the_module_memory)
{
    ResetBothMemories();

    RememberPick(RangeMemoryKind::PerModule, kPickedModule, 3);

    CHECK_EQ(RememberedRange(kPickedModule), std::size_t{3});
    CHECK_EQ(RememberedRange(kOtherModule), kDefaultRangeIndex);
    CHECK(!LastPickedRange().has_value());
}

TEST(range_memory_picked_in_chart_pick_writes_only_the_picked_range)
{
    ResetBothMemories();
    const std::size_t cpuBefore = RememberedRange("cpu");

    RememberPick(RangeMemoryKind::PickedInChart, kPickedModule, 4);

    CHECK(LastPickedRange() == std::size_t{4});
    CHECK_EQ(RememberedRange(kPickedModule), kDefaultRangeIndex);
    CHECK_EQ(RememberedRange("cpu"), cpuBefore);
}

TEST(range_memory_none_pick_writes_nothing)
{
    ResetBothMemories();
    // Both memories hold a value first, so that a write by the None pick would show.
    RememberPick(RangeMemoryKind::PerModule, kPickedModule, 3);
    RememberPick(RangeMemoryKind::PickedInChart, kPickedModule, 1);

    RememberPick(RangeMemoryKind::None, kPickedModule, 2);

    CHECK_EQ(RememberedRange(kPickedModule), std::size_t{3});
    CHECK(LastPickedRange() == std::size_t{1});
}
