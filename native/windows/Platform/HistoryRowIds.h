#pragma once
// The row ids of the floating charts (FR-010, ADR 0020). A row with a history is named by its id, its index in the list of
// the rows with a history, and the list has one order: the numbers rows with a history, then the dynamic card rows with a
// history, then the extra rows of a subclass (the disk list, the GPU table cells). The functions take the counts of the
// groups and give the ids, so the numbering lives in one place. Pure: no Win32 and no Direct2D, so tests.exe checks them.

#include <cstddef>

namespace vitalis {

// The number of rows with a history in each group, in the order above.
struct HistoryRowCounts {
    std::size_t numbers = 0;  // numbers rows with a history
    std::size_t dynamic = 0;  // dynamic card rows with a history
    std::size_t extra = 0;    // extra rows with a history (the disk list, the GPU table)
};

// The group of a row id. None is returned for an id past the last row.
enum class RowGroup { Numbers, Dynamic, Extra, None };

// The id of the numbers row with a history at indexAmongNumbersWithHistory. The numbers rows come first, so the id is the index.
std::size_t NumberRowId(std::size_t indexAmongNumbersWithHistory);

// The id of the dynamic card row with a history at indexAmongDynamicWithHistory: after the numbers rows.
std::size_t DynamicRowId(const HistoryRowCounts& counts, std::size_t indexAmongDynamicWithHistory);

// The id of the extra row at indexAmongExtra: after the numbers rows and the dynamic card rows.
std::size_t ExtraRowId(const HistoryRowCounts& counts, std::size_t indexAmongExtra);

// The number of rows with a history: the ids run from 0 to TotalRows - 1.
std::size_t TotalRows(const HistoryRowCounts& counts);

// The group that row id belongs to: Numbers below counts.numbers, Dynamic below counts.numbers + counts.dynamic, Extra below
// TotalRows, and None from TotalRows on.
RowGroup GroupOf(const HistoryRowCounts& counts, std::size_t id);

}  // namespace vitalis
