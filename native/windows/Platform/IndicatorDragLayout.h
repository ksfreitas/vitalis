#pragma once
// Pure geometry of the drag of an indicator row on the Indicators page of VitalisSettings. The dragged row follows the
// pointer, the other rows slide by one pitch to open a gap where the row will be dropped, and the dragged row stays inside
// the list. No WinUI: the page measures the rows and passes their centers and heights in DIP, in list order. The drop
// itself is settings::MovedOrderTo (IndicatorsRowModel.h), and it writes the order that these offsets show.

#include <cstddef>
#include <vector>

namespace vitalis::settings {

// The position the dragged row takes among the other rows, from 0 to the number of rows minus one. centers holds the
// center of every row in list order, the dragged row included at its layout place: the offsets do not change the layout,
// so the centers stay the same during the drag. The position is the number of other rows whose center lies above
// draggedCenterY, so a center equal to draggedCenterY is not above it. This is the rule of a drop: the row goes before
// the first row whose center lies below the pointer.
std::size_t DragTargetIndex(const std::vector<double>& centers, std::size_t draggedIndex, double draggedCenterY);

// The vertical offset of a row while the dragged row is dropped at targetIndex. The rows between the place the dragged row
// left and its target move into the gap: up by pitch when it moves down, down by pitch when it moves up. pitch is the
// height of the dragged row plus the gap between two rows. Every other row, and the dragged row, gets 0.
double DragRowOffset(std::size_t rowIndex, std::size_t draggedIndex, std::size_t targetIndex, double pitch);

// The offset of the dragged row, clamped so that the row stays inside the list from 0 to listHeight (its edges may touch
// them). draggedTop and draggedHeight are the top and the height of the row in the list's coordinates. A row taller than
// the list does not fit: it is put at the top of the list.
double ClampDragOffset(double offset, double draggedTop, double draggedHeight, double listHeight);

}  // namespace vitalis::settings
