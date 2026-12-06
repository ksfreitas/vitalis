#include "RangeSelection.h"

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
    // The group stop exists only while the group has rows. Without rows the order is the one without a group.
    const std::size_t lastStop = rows_ > 0 ? kGroupStop : kChartStop;

    if (focus_ == kNoFocus) {
        focus_ = backward ? lastStop : kFirstButton;
    } else if (focus_ == kChartStop) {
        if (backward) {
            focus_ = kLastButton;
        } else {
            focus_ = rows_ > 0 ? kGroupStop : kFirstButton;
        }
    } else if (focus_ == kGroupStop) {
        focus_ = backward ? kChartStop : kFirstButton;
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

}  // namespace vitalis
