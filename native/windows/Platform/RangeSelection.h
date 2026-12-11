#pragma once
// Pure state of the history range selector of a module panel (design ModuleDetails: 1 h default, 6 h, 12 h,
// 24 h, 7 days), of the row group of a module list (for example a disk list) and the focus order of the panel:
// the five range buttons, then the chart, then the rows of the group while the group has rows, then the history
// rows that have a chart. No window and no Direct2D, so tests.exe checks it. The virtual-key codes are written out
// so this header needs no windows.h.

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
inline constexpr std::size_t kHistoryRowStopBase = 8;  // focus stop of history row 0; history row r is base + r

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
        bool handled = false;            // the key was used by the range buttons, the row group or a history row
        bool changed = false;            // the selected range changed
        std::size_t selectRow = kNoRow;  // Space or Enter on the row group: the focused row, for the caller to select
        int rangeStep = 0;               // Left (-1) or Right (+1) on a history row: the caller steps the chart range
    };

    // selected is clamped to 0..kRangeCount-1. The focus starts at kNoFocus. The row group starts without rows.
    explicit RangeSelection(std::size_t selected = kDefaultRangeIndex);

    std::size_t Selected() const { return selected_; }
    std::uint32_t Seconds() const { return kRangeSeconds[selected_]; }
    std::size_t Focus() const { return focus_; }

    // The focused row while the row group has focus, otherwise kNoRow.
    std::size_t FocusedRow() const;

    // The index of the focused history row while a history row has focus, otherwise kNoRow.
    std::size_t FocusedHistoryRow() const;

    // Selects a button. An index >= kRangeCount is ignored. Returns true when the selection changed. The focus is not moved.
    bool Select(std::size_t index);

    // Sets the number of rows of the row group (0 means no group) and the row that Tab enters, clamped to rows-1.
    // With no rows the group has no focus stop, so a focus on the group moves to kChartStop. With rows, a focus on
    // the group keeps its row, clamped to rows-1.
    void SetRowGroup(std::size_t rows, std::size_t selectedRow);

    // Sets the number of history rows, the rows that have a history chart (0 means none). Their focus stops come
    // after the row group. When the count shrinks below the focused history row, the focus moves to kChartStop.
    void SetHistoryRows(std::size_t count);

    // Focuses the row group on row, clamped to the last row. Does nothing while the group has no rows.
    void FocusRow(std::size_t row);

    // Tab (backward = Shift+Tab). The stops, in order, are the buttons 0..kRangeCount-1, kChartStop, kGroupStop while
    // the group has rows, and the history rows kHistoryRowStopBase + row. From kNoFocus forward goes to 0 and backward
    // to the last stop. From a button forward goes to the next button, after the last button to kChartStop; backward
    // goes to the previous button, before the first to the last stop. From kChartStop forward goes to kGroupStop while
    // the group has rows, else to the first history row, else to 0; backward goes to the last button. From kGroupStop
    // forward goes to the first history row, else to 0; backward goes to kChartStop. From a history row forward goes
    // to the next history row, after the last one to 0; backward goes to the previous one, before the first to
    // kGroupStop while the group has rows, else to kChartStop. The last stop is the last history row, else kGroupStop
    // while the group has rows, else kChartStop. Landing on kGroupStop focuses the selected row.
    void MoveFocus(bool backward);

    // Sets the focus stop. kNoFocus clears the focus; any other value above kChartStop (kGroupStop and the history
    // row stops included) is clamped to kChartStop. Use FocusRow to focus the row group; history rows are reached
    // with MoveFocus only.
    void SetFocus(std::size_t stop);

    // Keys while a range button has focus: Left/Right move the focus and the selection together to the
    // previous/next button (clamped at the ends); Home/End select the first/last button; Space/Enter select the
    // focused button. Those keys are handled.
    // Keys while the row group has focus: Up/Down move the focused row (clamped, no wrap); Home/End move it to the
    // first/last row; Space/Enter return it in selectRow for the caller to select. Those keys are handled, and the
    // range selection does not change. Left, Right and any other key are not handled.
    // Keys while a history row has focus: Left and Right are handled and return rangeStep -1 and +1 for the caller to
    // step the range of the chart; the range selection does not change. Up, Down, Home, End, Space, Enter, Escape and
    // any other key are not handled, so the panel keeps them.
    // Any key while the chart or no stop has focus is not handled.
    KeyOutcome OnKey(unsigned int virtualKey);

private:
    std::size_t selected_ = kDefaultRangeIndex;
    std::size_t focus_ = kNoFocus;
    std::size_t rows_ = 0;              // rows of the row group; 0 means the group has no focus stop
    std::size_t selectedRow_ = kNoRow;  // the row that Tab enters, clamped to rows_-1; kNoRow without rows
    std::size_t focusedRow_ = kNoRow;   // the row that has the focus inside the group
    std::size_t historyRows_ = 0;       // rows with a history chart; 0 means none
};

// The range index a module had when it was last changed in this process (default kDefaultRangeIndex).
// Remembered for the process lifetime only. UI thread only.
std::size_t RememberedRange(const std::string& module);
void RememberRange(const std::string& module, std::size_t index);

// Test hook: forgets every remembered range, so that RememberedRange returns kDefaultRangeIndex for each module again.
void ResetRememberedRangesForTests();

// Where a pick of a range is remembered. PerModule: the panel memory of the module (RememberRange). PickedInChart: the
// range last picked in a floating row chart (rowgraph::RememberPickedRange, Platform/RowGraphRules.h). None: nothing.
enum class RangeMemoryKind { PerModule, PickedInChart, None };

// Remembers a pick of the range index in the memory that kind names, and no other. module is used by PerModule only.
void RememberPick(RangeMemoryKind kind, const std::string& module, std::size_t index);

}  // namespace vitalis
