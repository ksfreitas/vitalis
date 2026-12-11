// Tests of the row ids of the floating charts (Platform/HistoryRowIds.h): the numbers rows come first, then the dynamic card
// rows, then the extra rows; the total is the sum of the groups, and the group of an id follows the same order. The expected
// values are literal, so a change of the numbering shows here and not only in the panels.
#include "TestHarness.h"

#include "Platform/HistoryRowIds.h"

#include <cstddef>

namespace {

using vitalis::HistoryRowCounts;
using vitalis::RowGroup;

// Numbers rows 0 to 2, dynamic rows 3 and 4, extra rows 5 to 8: nine rows with a history in all.
HistoryRowCounts MixedCounts()
{
    HistoryRowCounts counts;
    counts.numbers = std::size_t{3};
    counts.dynamic = std::size_t{2};
    counts.extra = std::size_t{4};
    return counts;
}

TEST(history_row_ids_numbers_rows_take_their_index)
{
    CHECK_EQ(vitalis::NumberRowId(std::size_t{0}), std::size_t{0});
    CHECK_EQ(vitalis::NumberRowId(std::size_t{1}), std::size_t{1});
    CHECK_EQ(vitalis::NumberRowId(std::size_t{2}), std::size_t{2});
}

TEST(history_row_ids_dynamic_rows_follow_the_numbers_rows)
{
    const HistoryRowCounts counts = MixedCounts();
    CHECK_EQ(vitalis::DynamicRowId(counts, std::size_t{0}), std::size_t{3});
    CHECK_EQ(vitalis::DynamicRowId(counts, std::size_t{1}), std::size_t{4});
}

TEST(history_row_ids_extra_rows_follow_the_numbers_and_dynamic_rows)
{
    const HistoryRowCounts counts = MixedCounts();
    CHECK_EQ(vitalis::ExtraRowId(counts, std::size_t{0}), std::size_t{5});
    CHECK_EQ(vitalis::ExtraRowId(counts, std::size_t{1}), std::size_t{6});
    CHECK_EQ(vitalis::ExtraRowId(counts, std::size_t{3}), std::size_t{8});
}

TEST(history_row_ids_total_is_the_sum_of_the_groups)
{
    CHECK_EQ(vitalis::TotalRows(MixedCounts()), std::size_t{9});
}

TEST(history_row_ids_group_of_each_id)
{
    const HistoryRowCounts counts = MixedCounts();
    CHECK(vitalis::GroupOf(counts, std::size_t{0}) == RowGroup::Numbers);
    CHECK(vitalis::GroupOf(counts, std::size_t{2}) == RowGroup::Numbers);
    CHECK(vitalis::GroupOf(counts, std::size_t{3}) == RowGroup::Dynamic);
    CHECK(vitalis::GroupOf(counts, std::size_t{4}) == RowGroup::Dynamic);
    CHECK(vitalis::GroupOf(counts, std::size_t{5}) == RowGroup::Extra);
    CHECK(vitalis::GroupOf(counts, std::size_t{8}) == RowGroup::Extra);
    CHECK(vitalis::GroupOf(counts, std::size_t{9}) == RowGroup::None);
    CHECK(vitalis::GroupOf(counts, std::size_t{100}) == RowGroup::None);
}

TEST(history_row_ids_no_rows_with_history)
{
    const HistoryRowCounts none{};
    CHECK_EQ(vitalis::TotalRows(none), std::size_t{0});
    CHECK(vitalis::GroupOf(none, std::size_t{0}) == RowGroup::None);
}

// A dynamic group with no row: the extra rows start right after the numbers rows.
TEST(history_row_ids_empty_dynamic_group_takes_no_ids)
{
    HistoryRowCounts counts;
    counts.numbers = std::size_t{2};
    counts.extra = std::size_t{1};
    CHECK_EQ(vitalis::ExtraRowId(counts, std::size_t{0}), std::size_t{2});
    CHECK(vitalis::GroupOf(counts, std::size_t{1}) == RowGroup::Numbers);
    CHECK(vitalis::GroupOf(counts, std::size_t{2}) == RowGroup::Extra);
    CHECK_EQ(vitalis::TotalRows(counts), std::size_t{3});
}

// Only extra rows, with no numbers rows and no dynamic rows: the first extra row is id 0.
TEST(history_row_ids_only_extra_rows)
{
    HistoryRowCounts counts;
    counts.extra = std::size_t{2};
    CHECK_EQ(vitalis::ExtraRowId(counts, std::size_t{0}), std::size_t{0});
    CHECK(vitalis::GroupOf(counts, std::size_t{0}) == RowGroup::Extra);
    CHECK(vitalis::GroupOf(counts, std::size_t{1}) == RowGroup::Extra);
    CHECK(vitalis::GroupOf(counts, std::size_t{2}) == RowGroup::None);
}

// Numbers and extra rows with no dynamic card: the dynamic group is empty and the extra rows follow the numbers rows.
TEST(history_row_ids_numbers_and_extra_without_dynamic_rows)
{
    HistoryRowCounts counts;
    counts.numbers = std::size_t{3};
    counts.extra = std::size_t{2};
    CHECK_EQ(vitalis::DynamicRowId(counts, std::size_t{0}), std::size_t{3});
    CHECK_EQ(vitalis::ExtraRowId(counts, std::size_t{0}), std::size_t{3});
    CHECK_EQ(vitalis::TotalRows(counts), std::size_t{5});
    CHECK(vitalis::GroupOf(counts, std::size_t{3}) == RowGroup::Extra);
    CHECK(vitalis::GroupOf(counts, std::size_t{5}) == RowGroup::None);
}

}  // namespace
