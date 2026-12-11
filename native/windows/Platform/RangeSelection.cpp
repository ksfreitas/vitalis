#include "RangeSelection.h"

#include "RowGraphRules.h"

#include <cstddef>
#include <map>
#include <string>

namespace vitalis {
namespace {

constexpr std::size_t kFirstButton = 0;
constexpr std::size_t kLastButton = kRangeCount - 1;
constexpr std::size_t kFirstRow = 0;

// Brings an index into 0..kLastButton.
std::size_t ClampRange(std::size_t index)
{
    return index < kRangeCount ? index : kLastButton;
}

// Brings a row into 0..rows-1. The caller guarantees rows > 0.
std::size_t ClampRow(std::size_t row, std::size_t rows)
{
    return row < rows ? row : rows - 1;
}

// Remembered range per module name. A function-local static, so it exists before the first use.
std::map<std::string, std::size_t>& RememberedRanges()
{
    static std::map<std::string, std::size_t> ranges;
    return ranges;
}

}  // namespace

RangeSelection::RangeSelection(std::size_t selected)
    : selected_(ClampRange(selected))
{
}

bool RangeSelection::Select(std::size_t index)
{
    if (index >= kRangeCount || index == selected_) {
        return false;
    }
    selected_ = index;
    return true;
}

std::size_t RangeSelection::FocusedRow() const
{
    return focus_ == kGroupStop ? focusedRow_ : kNoRow;
}

std::size_t RangeSelection::FocusedHistoryRow() const
{
    if (focus_ < kHistoryRowStopBase || focus_ - kHistoryRowStopBase >= historyRows_) {
        return kNoRow;
    }
    return focus_ - kHistoryRowStopBase;
}

void RangeSelection::SetRowGroup(std::size_t rows, std::size_t selectedRow)
{
    rows_ = rows;
    if (rows_ == 0) {
        selectedRow_ = kNoRow;
        focusedRow_ = kNoRow;
        if (focus_ == kGroupStop) {
            focus_ = kChartStop;
        }
        return;
    }

    selectedRow_ = ClampRow(selectedRow, rows_);
    if (focus_ == kGroupStop) {
        focusedRow_ = ClampRow(focusedRow_, rows_);
    }
}

void RangeSelection::SetHistoryRows(std::size_t count)
{
    historyRows_ = count;
    // A focused history row that the count no longer covers moves to the chart.
    if (focus_ >= kHistoryRowStopBase && focus_ - kHistoryRowStopBase >= historyRows_) {
        focus_ = kChartStop;
    }
}

void RangeSelection::FocusRow(std::size_t row)
{
    if (rows_ == 0) {
        return;
    }
    focus_ = kGroupStop;
    focusedRow_ = ClampRow(row, rows_);
}

void RangeSelection::MoveFocus(bool backward)
{
    // The last stop is the last history row, else the group while it has rows, else the chart.
    std::size_t lastStop = kChartStop;
    if (rows_ > 0) {
        lastStop = kGroupStop;
    }
    if (historyRows_ > 0) {
        lastStop = kHistoryRowStopBase + historyRows_ - 1;
    }
    // The stop after the group: the first history row while there are history rows, else the first button.
    const std::size_t firstAfterGroup = historyRows_ > 0 ? kHistoryRowStopBase : kFirstButton;
    const std::size_t historyRow = FocusedHistoryRow();

    if (focus_ == kNoFocus) {
        focus_ = backward ? lastStop : kFirstButton;
    } else if (focus_ == kChartStop) {
        if (backward) {
            focus_ = kLastButton;
        } else {
            // The group comes first while it has rows; without rows the order skips it.
            focus_ = rows_ > 0 ? kGroupStop : firstAfterGroup;
        }
    } else if (focus_ == kGroupStop) {
        focus_ = backward ? kChartStop : firstAfterGroup;
    } else if (historyRow != kNoRow) {
        // A history row: forward goes to the next row and, after the last row, to the first button. Backward goes to
        // the previous row and, before the first row, to the group, or to the chart without rows.
        if (backward) {
            if (historyRow > kFirstRow) {
                focus_ = focus_ - 1;
            } else {
                focus_ = rows_ > 0 ? kGroupStop : kChartStop;
            }
        } else {
            focus_ = historyRow + 1 < historyRows_ ? focus_ + 1 : kFirstButton;
        }
    } else if (backward) {
        // A range button: backward goes to the previous button and, before the first button, to the last stop.
        focus_ = focus_ > kFirstButton ? focus_ - 1 : lastStop;
    } else {
        // A range button: forward goes to the next button and, after the last button, to the chart.
        focus_ = focus_ < kLastButton ? focus_ + 1 : kChartStop;
    }

    // Entering the row group focuses the row that Tab enters.
    if (focus_ == kGroupStop) {
        focusedRow_ = selectedRow_;
    }
}

void RangeSelection::SetFocus(std::size_t stop)
{
    if (stop == kNoFocus) {
        focus_ = kNoFocus;
        return;
    }
    focus_ = stop > kChartStop ? kChartStop : stop;
}

RangeSelection::KeyOutcome RangeSelection::OnKey(unsigned int virtualKey)
{
    KeyOutcome outcome;

    // The row group has focus: Up, Down, Home and End move the focused row; Space and Enter return it for the
    // caller to select. The range selection does not change.
    if (focus_ == kGroupStop) {
        switch (virtualKey) {
        case kVkUp:
            focusedRow_ = focusedRow_ > kFirstRow ? focusedRow_ - 1 : kFirstRow;
            break;
        case kVkDown:
            focusedRow_ = ClampRow(focusedRow_ + 1, rows_);
            break;
        case kVkHome:
            focusedRow_ = kFirstRow;
            break;
        case kVkEnd:
            focusedRow_ = rows_ - 1;
            break;
        case kVkSpace:
        case kVkReturn:
            outcome.handled = true;
            outcome.selectRow = focusedRow_;
            return outcome;
        default:
            return outcome;
        }
        outcome.handled = true;
        return outcome;
    }

    // A history row has focus: Left and Right ask the caller to step the range of the chart. The selection does not
    // change here. Every other key is left to the panel, which scrolls the body.
    if (FocusedHistoryRow() != kNoRow) {
        if (virtualKey == kVkLeft) {
            outcome.handled = true;
            outcome.rangeStep = -1;
        } else if (virtualKey == kVkRight) {
            outcome.handled = true;
            outcome.rangeStep = 1;
        }
        return outcome;
    }

    // The chart or no stop has focus: the range buttons do not handle keys.
    if (focus_ >= kRangeCount) {
        return outcome;
    }

    std::size_t target = focus_;
    switch (virtualKey) {
    case kVkLeft:
        target = focus_ > kFirstButton ? focus_ - 1 : kFirstButton;
        break;
    case kVkRight:
        target = focus_ < kLastButton ? focus_ + 1 : kLastButton;
        break;
    case kVkHome:
        target = kFirstButton;
        break;
    case kVkEnd:
        target = kLastButton;
        break;
    case kVkSpace:
    case kVkReturn:
        target = focus_;
        break;
    default:
        return outcome;
    }

    outcome.handled = true;
    outcome.changed = target != selected_;
    selected_ = target;
    focus_ = target;
    return outcome;
}

std::size_t RememberedRange(const std::string& module)
{
    const std::map<std::string, std::size_t>& ranges = RememberedRanges();
    const auto found = ranges.find(module);
    if (found == ranges.end()) {
        return kDefaultRangeIndex;
    }
    return found->second;
}

void RememberRange(const std::string& module, std::size_t index)
{
    RememberedRanges()[module] = ClampRange(index);
}

void ResetRememberedRangesForTests()
{
    RememberedRanges().clear();
}

void RememberPick(RangeMemoryKind kind, const std::string& module, std::size_t index)
{
    switch (kind) {
    case RangeMemoryKind::PerModule:
        RememberRange(module, index);
        break;
    case RangeMemoryKind::PickedInChart:
        rowgraph::RememberPickedRange(index);
        break;
    case RangeMemoryKind::None:
        break;
    }
}

}  // namespace vitalis
