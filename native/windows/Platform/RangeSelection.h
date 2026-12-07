#pragma once
// Pure state of the history range selector of a module panel (design ModuleDetails: 1 h default, 6 h, 12 h,
// 24 h, 7 days), of the row group of a module list (for example a disk list) and the focus order of the panel:
// the five range buttons, then the chart, then the rows of the group while the group has rows. No window and no
// Direct2D, so tests.exe checks it. The virtual-key codes are written out so this header needs no windows.h.

#include <cstddef>
#include <cstdint>
#include <string>

namespace vitalis {

inline constexpr std::size_t kRangeCount = 5;
inline constexpr std::size_t kDefaultRangeIndex = 0;  // 1 hour, the period of every panel at each start
inline constexpr std::uint32_t kRangeSeconds[kRangeCount] = {3600, 21600, 43200, 86400, 604800};
inline constexpr std::size_t kChartStop = kRangeCount;             // focus stop of the chart
inline constexpr std::size_t kGroupStop = kRangeCount + 1;         // focus stop of the row group, only while it has rows
inline constexpr std::size_t kNoFocus = kRangeCount + 2;           // no focus stop
inline constexpr std::size_t kNoRow = static_cast<std::size_t>(-1);  // no row

inline constexpr unsigned int kVkTab = 0x09;
inline constexpr unsigned int kVkReturn = 0x0D;
inline constexpr unsigned int kVkSpace = 0x20;
inline constexpr unsigned int kVkEnd = 0x23;
inline constexpr unsigned int kVkHome = 0x24;
inline constexpr unsigned int kVkLeft = 0x25;
inline constexpr unsigned int kVkUp = 0x26;
inline constexpr unsigned int kVkRight = 0x27;
inline constexpr unsigned int kVkDown = 0x28;

class RangeSelection {
public:
    struct KeyOutcome {
        bool handled = false;            // the key was used by the range buttons or the row group
        bool changed = false;            // the selected range changed
        std::size_t selectRow = kNoRow;  // Space or Enter on the row group: the focused row, for the caller to select
    };

    // selected is clamped to 0..kRangeCount-1. The focus starts at kNoFocus. The row group starts without rows.
    explicit RangeSelection(std::size_t selected = kDefaultRangeIndex);

    std::size_t Selected() const { return selected_; }
    std::uint32_t Seconds() const { return kRangeSeconds[selected_]; }
    std::size_t Focus() const { return focus_; }

    // The focused row while the row group has focus, otherwise kNoRow.
    std::size_t FocusedRow() const;

    // Selects a button. An index >= kRangeCount is ignored. Returns true when the selection changed. The focus is not moved.
    bool Select(std::size_t index);

    // Sets the number of rows of the row group (0 means no group) and the row that Tab enters, clamped to rows-1.
    // With no rows the group has no focus stop, so a focus on the group moves to kChartStop. With rows, a focus on
    // the group keeps its row, clamped to rows-1.
    void SetRowGroup(std::size_t rows, std::size_t selectedRow);

    // Focuses the row group on row, clamped to the last row. Does nothing while the group has no rows.
    void FocusRow(std::size_t row);

    // Tab (backward = Shift+Tab). The stops are the buttons 0..kRangeCount-1, kChartStop and, while the group has
    // rows, kGroupStop. From kNoFocus forward goes to 0 and backward to the last stop. From a button forward goes to
    // the next button, after the last button to kChartStop; backward goes to the previous button, before the first to
    // the last stop. From kChartStop forward goes to kGroupStop (or to 0 without rows) and backward to the last
    // button. From kGroupStop forward goes to 0 and backward to kChartStop. Landing on kGroupStop focuses the
    // selected row.
    void MoveFocus(bool backward);

    // Sets the focus stop. kNoFocus clears the focus; any other value above kChartStop (kGroupStop included) is
    // clamped to kChartStop. Use FocusRow to focus the row group.
    void SetFocus(std::size_t stop);

    // Keys while a range button has focus: Left/Right move the focus and the selection together to the
    // previous/next button (clamped at the ends); Home/End select the first/last button; Space/Enter select the
    // focused button. Those keys are handled.
    // Keys while the row group has focus: Up/Down move the focused row (clamped, no wrap); Home/End move it to the
    // first/last row; Space/Enter return it in selectRow for the caller to select. Those keys are handled, and the
    // range selection does not change. Left, Right and any other key are not handled.
    // Any key while the chart or no stop has focus is not handled.
    KeyOutcome OnKey(unsigned int virtualKey);

private:
    std::size_t selected_ = kDefaultRangeIndex;
    std::size_t focus_ = kNoFocus;
    std::size_t rows_ = 0;              // rows of the row group; 0 means the group has no focus stop
    std::size_t selectedRow_ = kNoRow;  // the row that Tab enters, clamped to rows_-1; kNoRow without rows
    std::size_t focusedRow_ = kNoRow;   // the row that has the focus inside the group
};

// The range index a module had when it was last changed in this process (default kDefaultRangeIndex).
// Remembered for the process lifetime only. UI thread only.
std::size_t RememberedRange(const std::string& module);
void RememberRange(const std::string& module, std::size_t index);

}  // namespace vitalis
