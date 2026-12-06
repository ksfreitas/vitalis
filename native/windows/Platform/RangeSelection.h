#pragma once
// Pure state of the history range selector of a module panel (design ModuleDetails: 1 h, 6 h, 12 h default,
// 24 h, 7 days) and the focus order of the panel: the five range buttons, then the chart. No window and no
// Direct2D, so tests.exe checks it. The virtual-key codes are written out so this header needs no windows.h.

#include <cstddef>
#include <cstdint>
#include <string>

namespace vitalis {

inline constexpr std::size_t kRangeCount = 5;
inline constexpr std::size_t kDefaultRangeIndex = 2;  // 12 hours
inline constexpr std::uint32_t kRangeSeconds[kRangeCount] = {3600, 21600, 43200, 86400, 604800};
inline constexpr std::size_t kChartStop = kRangeCount;      // focus stop of the chart
inline constexpr std::size_t kNoFocus = kRangeCount + 1;    // no focus stop

inline constexpr unsigned int kVkTab = 0x09;
inline constexpr unsigned int kVkReturn = 0x0D;
inline constexpr unsigned int kVkSpace = 0x20;
inline constexpr unsigned int kVkEnd = 0x23;
inline constexpr unsigned int kVkHome = 0x24;
inline constexpr unsigned int kVkLeft = 0x25;
inline constexpr unsigned int kVkRight = 0x27;

class RangeSelection {
public:
    struct KeyOutcome {
        bool handled = false;  // the key was used by the range buttons
        bool changed = false;  // the selected range changed
    };

    // selected is clamped to 0..kRangeCount-1. The focus starts at kNoFocus.
    explicit RangeSelection(std::size_t selected = kDefaultRangeIndex);

    std::size_t Selected() const { return selected_; }
    std::uint32_t Seconds() const { return kRangeSeconds[selected_]; }
    std::size_t Focus() const { return focus_; }

    // Selects a button. An index >= kRangeCount is ignored. Returns true when the selection changed. The focus is not moved.
    bool Select(std::size_t index);

    // Tab (backward = Shift+Tab): from kNoFocus forward goes to 0 and backward to kChartStop; from a button
    // forward goes to the next button, after the last button to kChartStop, and backward goes to the previous
    // button, before the first to kChartStop; from kChartStop forward goes to 0 and backward to kRangeCount-1.
    void MoveFocus(bool backward);

    // Sets the focus stop. kNoFocus clears the focus; any other value is clamped to kChartStop.
    void SetFocus(std::size_t stop);

    // Keys while a range button has focus: Left/Right move the focus and the selection together to the
    // previous/next button (clamped at the ends); Home/End select the first/last button; Space/Enter select the
    // focused button. Those keys are handled. Any other key, and any key while the chart or no stop has focus, is not handled.
    KeyOutcome OnKey(unsigned int virtualKey);

private:
    std::size_t selected_ = kDefaultRangeIndex;
    std::size_t focus_ = kNoFocus;
};

// The range index a module had when it was last changed in this process (default kDefaultRangeIndex).
// Remembered for the process lifetime only. UI thread only.
std::size_t RememberedRange(const std::string& module);
void RememberRange(const std::string& module, std::size_t index);

}  // namespace vitalis
