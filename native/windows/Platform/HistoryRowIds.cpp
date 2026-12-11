#include "HistoryRowIds.h"

#include <cstddef>

namespace vitalis {

std::size_t NumberRowId(std::size_t indexAmongNumbersWithHistory)
{
    return indexAmongNumbersWithHistory;
}

std::size_t DynamicRowId(const HistoryRowCounts& counts, std::size_t indexAmongDynamicWithHistory)
{
    return counts.numbers + indexAmongDynamicWithHistory;
}

std::size_t ExtraRowId(const HistoryRowCounts& counts, std::size_t indexAmongExtra)
{
    return counts.numbers + counts.dynamic + indexAmongExtra;
}

std::size_t TotalRows(const HistoryRowCounts& counts)
{
    return counts.numbers + counts.dynamic + counts.extra;
}

RowGroup GroupOf(const HistoryRowCounts& counts, std::size_t id)
{
    if (id < counts.numbers) {
        return RowGroup::Numbers;
    }
    if (id < counts.numbers + counts.dynamic) {
        return RowGroup::Dynamic;
    }
    if (id < TotalRows(counts)) {
        return RowGroup::Extra;
    }
    return RowGroup::None;
}

}  // namespace vitalis
