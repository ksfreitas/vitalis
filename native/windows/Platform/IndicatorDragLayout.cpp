#include "IndicatorDragLayout.h"

#include <algorithm>

namespace vitalis::settings {

std::size_t DragTargetIndex(const std::vector<double>& centers, std::size_t draggedIndex, double draggedCenterY)
{
    std::size_t above = 0;
    for (std::size_t i = 0; i < centers.size(); ++i) {
        if (i != draggedIndex && centers[i] < draggedCenterY) {
            ++above;
        }
    }
    return above;
}

double DragRowOffset(std::size_t rowIndex, std::size_t draggedIndex, std::size_t targetIndex, double pitch)
{
    // Dragged down: the rows after its old place up to its target move up into the gap.
    if (targetIndex > draggedIndex && rowIndex > draggedIndex && rowIndex <= targetIndex) {
        return -pitch;
    }
    // Dragged up: the rows from its target up to its old place move down.
    if (targetIndex < draggedIndex && rowIndex >= targetIndex && rowIndex < draggedIndex) {
        return pitch;
    }
    return 0.0;
}

double ClampDragOffset(double offset, double draggedTop, double draggedHeight, double listHeight)
{
    const double lowest = -draggedTop;
    const double highest = listHeight - draggedHeight - draggedTop;
    if (highest < lowest) {
        // A row taller than the list: std::clamp needs lowest <= highest, so the row stays at the top.
        return lowest;
    }
    return std::min(std::max(offset, lowest), highest);
}

}  // namespace vitalis::settings
