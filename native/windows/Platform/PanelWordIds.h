#pragma once
// String ids of the state words and of the range labels of the module panels: the mapping from a VtState code or a range
// index to the generated string id. Header only and pure (no window, no Direct2D). It needs the generated string ids, so
// it is included by tests.exe and by the shell only; the Platform library has no Generated folder on its include path.
// The shell maps an id to its text with panel::Text.

#include "StringIds.h"

#include <cstddef>
#include <cstdint>

namespace vitalis::panel {

// The word of a VtState: 0 normal, 1 warning, 2 critical, 3 unavailable, 4 no thresholds (state.* strings). Unknown
// states give the unavailable word.
inline unsigned StateWordId(std::uint8_t state)
{
    switch (state) {
    case 0:
        return strings::IDS_STATE_NORMAL;
    case 1:
        return strings::IDS_STATE_WARNING;
    case 2:
        return strings::IDS_STATE_CRITICAL;
    case 3:
        return strings::IDS_STATE_UNAVAILABLE;
    case 4:
        return strings::IDS_STATE_NO_THRESHOLDS;
    default:
        return strings::IDS_STATE_UNAVAILABLE;
    }
}

// The label of a range button by its index: 1 h, 6 h, 12 h, 24 h and 7 days. Index outside 0..4 gives the 12 h label.
inline unsigned RangeLabelId(std::size_t index)
{
    switch (index) {
    case 0:
        return strings::IDS_PANEL_RANGE_H1;
    case 1:
        return strings::IDS_PANEL_RANGE_H6;
    case 2:
        return strings::IDS_PANEL_RANGE_H12;
    case 3:
        return strings::IDS_PANEL_RANGE_H24;
    case 4:
        return strings::IDS_PANEL_RANGE_D7;
    default:
        return strings::IDS_PANEL_RANGE_H12;
    }
}

// The axis text "since" of a range by its index, in the same order as RangeLabelId. Index outside 0..4 gives the 12 h text.
inline unsigned RangeSinceLabelId(std::size_t index)
{
    switch (index) {
    case 0:
        return strings::IDS_PANEL_AXIS_SINCE_H1;
    case 1:
        return strings::IDS_PANEL_AXIS_SINCE_H6;
    case 2:
        return strings::IDS_PANEL_AXIS_SINCE_H12;
    case 3:
        return strings::IDS_PANEL_AXIS_SINCE_H24;
    case 4:
        return strings::IDS_PANEL_AXIS_SINCE_D7;
    default:
        return strings::IDS_PANEL_AXIS_SINCE_H12;
    }
}

}  // namespace vitalis::panel
