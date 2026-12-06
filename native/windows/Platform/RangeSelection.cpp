#include "RangeSelection.h"

#include <cstddef>
#include <map>
#include <string>

namespace vitalis {
namespace {

constexpr std::size_t kFirstButton = 0;
constexpr std::size_t kLastButton = kRangeCount - 1;

// Brings an index into 0..kLastButton.
std::size_t ClampRange(std::size_t index)
{
    return index < kRangeCount ? index : kLastButton;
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

void RangeSelection::MoveFocus(bool backward)
{
    if (focus_ == kNoFocus) {
        if (backward) {
            focus_ = kChartStop;
        } else {
            focus_ = kFirstButton;
        }
        return;
    }
    if (focus_ == kChartStop) {
        if (backward) {
            focus_ = kLastButton;
        } else {
            focus_ = kFirstButton;
        }
        return;
    }

    // A range button: the stops run 0 .. kLastButton, then the chart, then the order wraps.
    if (backward) {
        if (focus_ > kFirstButton) {
            focus_ = focus_ - 1;
        } else {
            focus_ = kChartStop;
        }
    } else {
        if (focus_ < kLastButton) {
            focus_ = focus_ + 1;
        } else {
            focus_ = kChartStop;
        }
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
