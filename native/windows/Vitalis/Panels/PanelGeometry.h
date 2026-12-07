#pragma once
// Card heights of the module panels (DIPs). The process card always reserves kProcessRows rows, whatever the number
// of processes in the data, so the panel does not change height from one tick to the next. A row without a process is
// drawn empty. The numbers are the design's (PanelCommon.h); the functions are free of Direct2D so tests.exe can check
// them.

#include "PanelCommon.h"

#include <cstddef>

namespace vitalis::panel {

// Rows of the process card: the first processes in value order, and empty rows for the rest.
inline constexpr std::size_t kProcessRows = 4;

// The rows the process card lays out for a number of processes: always kProcessRows.
inline constexpr std::size_t ProcessRowsReserved(std::size_t /*processCount*/)
{
    return kProcessRows;
}

// Height of the process card: top padding, the section title, the bottom padding, a gap and the reserved rows. The drawing
// order is different (the bottom padding follows the rows); the sum is the same.
inline constexpr float ProcessCardHeight(std::size_t processCount)
{
    return kPad + kTitleHeight + kPad + kGap + kProcessRowPitch * static_cast<float>(ProcessRowsReserved(processCount));
}

// Edges of a rectangle in DIP.
struct DipEdges {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
};

inline constexpr float kFocusRingWidth = 2.0f;   // stroke width of the focus ring, DIP
inline constexpr float kFocusRingOffset = 1.0f;  // distance from the control edge to the stroke centerline, DIP

// The focus ring is a kFocusRingWidth stroke centered on the centerline, so its inner edge touches the control and its
// outer edge is kFocusRingWidth DIP outside it. The centerline is the control inflated by kFocusRingOffset on each side.
inline constexpr DipEdges FocusRingCenterline(const DipEdges& control)
{
    return DipEdges{control.left - kFocusRingOffset, control.top - kFocusRingOffset, control.right + kFocusRingOffset,
                    control.bottom + kFocusRingOffset};
}

}  // namespace vitalis::panel
