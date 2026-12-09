#pragma once
// Card heights of the module panels (DIPs). The process card reserves the rows of the process_rows setting, whatever the
// number of processes in the data, so the panel does not change height from one tick to the next. A row without a process
// is drawn empty. The numbers are the design's (PanelCommon.h); the functions are free of Direct2D so tests.exe can check
// them.

#include "PanelCommon.h"

#include <cstddef>

namespace vitalis::panel {

// The rows the process card lays out: the count of the setting, whatever the processes are. The first processes in value
// order fill the rows, and the rest stay empty.
inline constexpr std::size_t ProcessRowsReserved(std::size_t rows)
{
    return rows;
}

// Height of the process card with rows rows: top padding, the section title, the bottom padding, a gap and the rows. The
// drawing order is different (the bottom padding follows the rows); the sum is the same.
inline constexpr float ProcessCardHeight(std::size_t rows)
{
    return kPad + kTitleHeight + kPad + kGap + kProcessRowPitch * static_cast<float>(ProcessRowsReserved(rows));
}

// The bottom padding of a numbers card, below its last row (design ModuleDetails): 10 DIP. The top padding is kPad.
inline constexpr float kNumbersBottomPad = 10.0f;

// The top of the rows of a card whose top is cardTop: below its padding, and below its title and the gap when the card has
// a title. An untitled card (the zones of the Temperature panel) starts its rows under the padding, as a numbers card.
inline constexpr float RowsTopOf(float cardTop, bool titled)
{
    return cardTop + kPad + (titled ? kTitleHeight + kGap : 0.0f);
}

// The height of rows rows of a numbers grid (one pitch per row).
inline constexpr float RowsHeightOf(std::size_t rows)
{
    return kNumberRowPitch * static_cast<float>(rows);
}

// The height of a dynamic card, titled or untitled, that shows rows rows: the rows top below the card's top, the rows and the
// bottom padding.
inline constexpr float DynamicCardHeight(std::size_t rows, bool titled)
{
    return RowsTopOf(0.0f, titled) + RowsHeightOf(rows) + kNumbersBottomPad;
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
