#pragma once
// Pure rules of the floating row chart of a module panel (spec FR-010 to FR-016, architecture Decision 9): the hover
// state machine, the placement of the chart, the range stepping of one chart, the range last picked in any floating
// chart, and the keys. Port of native/macos/Vitalis/PopoverPanels/RowGraphRules.swift and of RowGraphRangeMemory in
// native/macos/Vitalis/PopoverPanels/RowGraphModel.swift; the macOS tests are native/macos/Tests/RowGraphTests.swift.
// No window, no timer and no clock: the caller passes the monotonic time in milliseconds and arms its own 200 ms timer
// from RowGraphHover::Deadline. No windows.h, so tests.exe checks it.
//
// For the caller:
//   - Row identity: RowId is the index of the row in the panel's list of rows that have a history (the Swift port
//     uses string ids). The caller keeps the index stable while a chart is shown.
//   - Placement works in screen pixels with the origin at the top left and y growing down. The caller converts the
//     chart size and kGap (given in DIPs) to pixels with its DPI scale, and passes the pixel gap to Place.
//   - Range indexes are 0..kRangeCount-1 (RangeSelection.h): 0 is 1 hour, 4 is 7 days.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "CoreJson.h"
#include "RangeSelection.h"

namespace vitalis::rowgraph {

// FR-014: the chart closes 200 ms after the pointer leaves both the row and the chart.
inline constexpr std::int64_t kCloseDelayMs = 200;

// The gap between the panel and the chart, in DIPs (the 8px gap of components/RowHoverGraph/preview.html of the
// design package). The caller multiplies it by its DPI scale before it calls Place.
inline constexpr float kGap = 8.0f;

// A row of the panel: its index in the panel's list of rows that have a history.
using RowId = std::size_t;

// Where the hover machine is: no chart, a chart shown on a row, or a chart on a row that closes at a deadline.
enum class HoverPhase { Closed, Open, Closing };

// An input of the hover machine. The row events carry the row; the other events ignore it.
struct Event {
    enum class Kind {
        PointerEntersRow,
        PointerLeavesRow,
        PointerEntersChart,
        PointerLeavesChart,
        RowFocused,
        RowBlurred,
        // The Esc key closed the chart (see Key and ActionForKey).
        Escape,
        // The row of the shown chart is gone from the panel, has no history any more, or has other series than the chart opened
        // with. The chart closes, and the keyboard focus is forgotten when it was on that row.
        RowVanished,
        // The panel or the popover closed.
        PanelClosed,
        // The clock moved. Does nothing unless a close deadline has passed.
        Tick,
    };

    Kind kind = Kind::Tick;
    RowId row = 0;

    static Event PointerEntersRow(RowId rowId) { return Event{Kind::PointerEntersRow, rowId}; }
    static Event PointerLeavesRow(RowId rowId) { return Event{Kind::PointerLeavesRow, rowId}; }
    static Event PointerEntersChart() { return Event{Kind::PointerEntersChart, 0}; }
    static Event PointerLeavesChart() { return Event{Kind::PointerLeavesChart, 0}; }
    static Event RowFocused(RowId rowId) { return Event{Kind::RowFocused, rowId}; }
    static Event RowBlurred(RowId rowId) { return Event{Kind::RowBlurred, rowId}; }
    static Event Escape() { return Event{Kind::Escape, 0}; }
    static Event RowVanished(RowId rowId) { return Event{Kind::RowVanished, rowId}; }
    static Event PanelClosed() { return Event{Kind::PanelClosed, 0}; }
    static Event Tick() { return Event{Kind::Tick, 0}; }
};

// What the caller must do after an event.
struct Effect {
    enum class Kind {
        // Show the chart on row. Sent when a chart opens or moves to another row: the caller starts the chart range at the
        // last picked range, else at the panel's range (the caller chooses it), and queries the row's series. Not sent when
        // a closing chart on the same row is kept.
        Open,
        // Hide the chart.
        Close,
    };

    Kind kind = Kind::Close;
    // The row of an Open effect; 0 for Close.
    RowId row = 0;

    static Effect Open(RowId rowId) { return Effect{Kind::Open, rowId}; }
    static Effect Close() { return Effect{Kind::Close, 0}; }

    friend bool operator==(const Effect& a, const Effect& b) { return a.kind == b.kind && a.row == b.row; }
};

// The hover state of one floating chart: Closed, Open(row) and Closing(row, deadline). The row and the chart form one
// hover region: the chart closes kCloseDelayMs after the pointer leaves both. One chart at a time. A row that has
// keyboard focus keeps its chart open. Times are monotonic milliseconds, passed in by the caller.
class RowGraphHover {
public:
    // Applies an event at nowMs and returns what the caller must do.
    std::vector<Effect> Handle(Event event, std::int64_t nowMs);

    HoverPhase Phase() const { return phase_; }

    // The row of the chart that is shown (open or closing), if any.
    std::optional<RowId> ShownRow() const;

    // True while a chart is shown. A closing chart is still shown.
    bool IsShown() const { return phase_ != HoverPhase::Closed; }

    // The time at which a closing chart closes, for the caller to arm its timer; nothing unless closing.
    std::optional<std::int64_t> Deadline() const;

    // True when the keyboard focus is on the row of the shown chart.
    bool ShownRowIsFocused() const;

private:
    // Opens the chart on row, or keeps it when it is already shown on that row.
    std::vector<Effect> Show(RowId row);

    // Starts the close delay when the pointer is on neither the row nor the chart and the row has no focus.
    void StartClosingIfIdle(std::int64_t nowMs);

    std::vector<Effect> CloseNow();

    HoverPhase phase_ = HoverPhase::Closed;
    // The shown row while a chart is shown (Open or Closing).
    RowId row_ = 0;
    // The close deadline while Closing.
    std::int64_t deadlineMs_ = 0;
    std::optional<RowId> pointerRow_;
    bool pointerOnChart_ = false;
    std::optional<RowId> focusedRow_;
};

// A rectangle in screen pixels: left and top are the top-left corner, right and bottom the bottom-right corner, with
// y growing down.
struct RectF {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;

    float Width() const { return right - left; }
    float Height() const { return bottom - top; }
    float MidY() const { return (top + bottom) / 2.0f; }
};

// Where the chart goes, in pixels. The chart is left of the panel and centred on the row, inside the screen. When the
// left has no room for the whole width it goes right of the panel. When neither side fits whole, it takes the side with
// more room (a tie goes left) and is clamped inside the screen. The gap is in pixels (the caller scales kGap).
// width and height are the chart size in pixels. Clamping to an empty range (a chart larger than the screen) keeps the
// low edge.
RectF Place(RectF row, RectF panel, RectF screen, float width, float height, float gap);

// The range stepping of one chart (FR-013). It starts at the range index it is given and never writes back: it holds
// no reference to the panel's range, so a change cannot reach the panel by construction.
class RowGraphRange {
public:
    // A chart that opens on the panel's range index. The index is clamped to 0..kRangeCount-1.
    explicit RowGraphRange(std::size_t panelRange);

    std::size_t Current() const { return current_; }

    // Moves one range toward the shorter (delta below 0) or the longer (delta above 0) ranges, clamped at the ends (no
    // wrap). Only the sign of delta matters: one step per call, and 0 does nothing. Returns true when the range changed.
    bool Step(int delta);

private:
    std::size_t current_ = 0;
};

// The range last picked in any floating row chart, kept for the rest of the process. It is one value shared by every
// floating chart and separate from the panel's per-module range (RememberRange in RangeSelection.h): a pick here never
// reaches a panel. Nil until the first pick, and never persisted. UI thread only.
std::optional<std::size_t> LastPickedRange();

// Remembers the range picked in a floating chart. The index is clamped to 0..kRangeCount-1.
void RememberPickedRange(std::size_t index);

// Test hook: forgets the picked range, so that LastPickedRange is nil again.
void ResetPickedRangeForTests();

// True when two rows have the same series: the same keys in the same order, and the same unit. The roles do not count. A chart
// keeps the series it opened with, since the row ids are positions in the panel's list and another row can take the id.
bool SameRowSeries(const RowHistory& a, const RowHistory& b);

// The keys the chart reacts to. The chart window never takes focus, so the panel receives the keys.
enum class Key { Left, Right, Escape };

// What the panel does with a key.
struct KeyAction {
    enum class Kind {
        // Move the chart range by delta (-1 or +1).
        StepRange,
        // Close the chart, and keep the panel open.
        CloseChart,
        // Not for the chart: the panel handles the key as usual (a second Esc closes the popover).
        PassThrough,
    };

    Kind kind = Kind::PassThrough;
    // StepRange only: -1 (shorter range) or +1 (longer range). 0 otherwise.
    int delta = 0;

    static KeyAction StepRange(int step) { return KeyAction{Kind::StepRange, step}; }
    static KeyAction CloseChart() { return KeyAction{Kind::CloseChart, 0}; }
    static KeyAction PassThrough() { return KeyAction{Kind::PassThrough, 0}; }

    friend bool operator==(const KeyAction& a, const KeyAction& b) {
        return a.kind == b.kind && a.delta == b.delta;
    }
};

// Left and Right change the range only while a chart is open on the focused row. Escape closes an open chart; with no
// chart open it passes through, so a second Escape closes the popover.
KeyAction ActionForKey(Key key, bool chartOpen, bool rowFocused);

}  // namespace vitalis::rowgraph
