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

// Height of the process card: top padding, the section title, a gap and the reserved rows, then the bottom padding.
inline constexpr float ProcessCardHeight(std::size_t processCount)
{
    return kPad + kTitleHeight + kPad + kGap + kProcessRowPitch * static_cast<float>(ProcessRowsReserved(processCount));
}

}  // namespace vitalis::panel
