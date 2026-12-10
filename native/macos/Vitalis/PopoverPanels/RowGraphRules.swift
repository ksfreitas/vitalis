import CoreGraphics
import Foundation

// The rules of the floating row chart (spec FR-010 to FR-016, architecture Decision 9). Pure logic: no AppKit
// views or windows, no timers and no clock. The caller passes monotonic milliseconds in and arms its own 200 ms
// timer from `RowGraphHover.deadline`. The same rules exist in `native/windows/Platform/RowGraphRules.{h,cpp}`.

// MARK: - Hover state machine

/// What the caller must do after an event.
enum RowGraphEffect: Equatable {
    /// Show the chart on this row. Sent when a chart opens or moves to another row: the caller resets the
    /// chart range to the panel's range (`RowGraphRange.reset`) and queries the row's series. It is not sent
    /// when a closing chart on the same row is kept.
    case open(String)
    /// Hide the chart.
    case close
}

/// An input of the hover state machine. Row ids are the ids of rows that have a history.
enum RowGraphEvent: Equatable {
    case pointerEntersRow(String)
    case pointerLeavesRow(String)
    case pointerEntersChart
    case pointerLeavesChart
    case rowFocused(String)
    case rowBlurred(String)
    /// The Esc key closed the chart (see `RowGraphKeys`).
    case escape
    /// The panel or the popover closed.
    case panelClosed
    /// The clock moved. Does nothing unless a close deadline has passed.
    case tick
}

/// Closed, Open(row) and Closing(row, deadline). The row and the chart form one hover region: the chart
/// closes `closeDelayMs` after the pointer leaves both. One chart at a time. A row that has keyboard focus
/// keeps its chart open. Time in milliseconds on a monotonic clock, injected by the caller.
struct RowGraphHover: Equatable {
    enum State: Equatable {
        case closed
        case open(String)
        case closing(String, deadline: Int)
    }

    /// FR-014: the chart closes 200 ms after the pointer leaves both the row and the chart.
    static let closeDelayMs = 200

    private(set) var state: State = .closed
    private var pointerRow: String?
    private var pointerOnChart = false
    private var focusedRow: String?

    /// The row of the chart that is shown (open or closing), if any.
    var shownRow: String? {
        switch state {
        case .closed: return nil
        case .open(let row), .closing(let row, _): return row
        }
    }

    /// True while a chart is shown. A closing chart is still shown.
    var isShown: Bool { shownRow != nil }

    /// The time at which a closing chart closes, for the caller to arm its timer; nil unless closing.
    var deadline: Int? {
        if case .closing(_, let deadline) = state { return deadline }
        return nil
    }

    /// True when the keyboard focus is on the row of the shown chart.
    var shownRowIsFocused: Bool {
        guard let row = shownRow else { return false }
        return focusedRow == row
    }

    /// Applies an event at `now` (milliseconds) and returns what the caller must do.
    mutating func handle(_ event: RowGraphEvent, now: Int) -> [RowGraphEffect] {
        switch event {
        case .pointerEntersRow(let row):
            pointerRow = row
            return show(row)

        case .pointerLeavesRow(let row):
            // A late leave of a row the pointer already left for another one changes nothing.
            guard pointerRow == row else { return [] }
            pointerRow = nil
            startClosingIfIdle(now: now)
            return []

        case .pointerEntersChart:
            guard let row = shownRow else { return [] }
            pointerOnChart = true
            state = .open(row)
            return []

        case .pointerLeavesChart:
            pointerOnChart = false
            startClosingIfIdle(now: now)
            return []

        case .rowFocused(let row):
            focusedRow = row
            return show(row)

        case .rowBlurred(let row):
            guard focusedRow == row else { return [] }
            focusedRow = nil
            // Contracts "State Transitions": the row loses focus and the pointer is outside, so it closes.
            if shownRow == row, pointerRow != row, !pointerOnChart { return closeNow() }
            return []

        case .escape:
            // The focus stays where it is; the pointer must enter a row again to open a chart.
            return closeNow()

        case .panelClosed:
            focusedRow = nil
            return closeNow()

        case .tick:
            if case .closing(_, let deadline) = state, now >= deadline { return closeNow() }
            return []
        }
    }

    /// Opens the chart on `row`, or keeps it when it is already shown on that row.
    private mutating func show(_ row: String) -> [RowGraphEffect] {
        let wasShownOnRow = shownRow == row
        state = .open(row)
        return wasShownOnRow ? [] : [.open(row)]
    }

    /// Starts the close delay when the pointer is on neither the row nor the chart and the row has no focus.
    private mutating func startClosingIfIdle(now: Int) {
        guard case .open(let row) = state else { return }
        guard pointerRow != row, !pointerOnChart, focusedRow != row else { return }
        state = .closing(row, deadline: now + Self.closeDelayMs)
    }

    private mutating func closeNow() -> [RowGraphEffect] {
        pointerRow = nil
        pointerOnChart = false
        guard state != .closed else { return [] }
        state = .closed
        return [.close]
    }
}

// MARK: - Placement

/// Where the chart goes. Screen coordinates with the AppKit origin at the bottom left.
enum RowGraphPlacement {
    /// Points between the panel and the chart (the `8px` gap of `components/RowHoverGraph/preview.html`).
    static let gap: CGFloat = 8

    /// The chart frame: left of the panel and centred on the row, inside the screen's visible frame. When the
    /// left has no room for the whole width it goes right of the panel; when neither side fits it takes the
    /// side with more room and is clamped inside the screen.
    static func frame(rowFrame: CGRect, panelFrame: CGRect, chartSize: CGSize, screenFrame: CGRect) -> CGRect {
        let leftX = panelFrame.minX - gap - chartSize.width
        let rightX = panelFrame.maxX + gap
        let fitsLeft = leftX >= screenFrame.minX
        let fitsRight = rightX + chartSize.width <= screenFrame.maxX

        let x: CGFloat
        if fitsLeft {
            x = leftX
        } else if fitsRight {
            x = rightX
        } else {
            let roomLeft = panelFrame.minX - gap - screenFrame.minX
            let roomRight = screenFrame.maxX - (panelFrame.maxX + gap)
            x = clamp(roomLeft >= roomRight ? leftX : rightX, low: screenFrame.minX, high: screenFrame.maxX - chartSize.width)
        }

        let y = clamp(rowFrame.midY - chartSize.height / 2, low: screenFrame.minY, high: screenFrame.maxY - chartSize.height)
        return CGRect(x: x, y: y, width: chartSize.width, height: chartSize.height)
    }

    /// `value` inside `low...high`; when the range is empty (the chart is larger than the screen) `low` wins.
    private static func clamp(_ value: CGFloat, low: CGFloat, high: CGFloat) -> CGFloat {
        Swift.max(low, Swift.min(value, high))
    }
}

// MARK: - Range

/// The range stepping of one chart (FR-013). It starts at the range it is given (the panel's, or the one last picked
/// in a floating chart, which `RowGraphModel` decides), changes on its own and never writes back: it holds no
/// reference to `PanelRangeMemory` or to the panel's range, so a change cannot reach the panel by construction.
struct RowGraphRange: Equatable {
    private(set) var current: PanelRange

    /// A chart that opens on the panel's current range.
    init(panelRange: PanelRange) {
        current = panelRange
    }

    /// Moves one range toward the shorter (`direction` below 0) or the longer (above 0) ranges, in the order of
    /// `PanelRange.allCases`, clamped at the ends (no wrap). Returns true when the range changed.
    @discardableResult
    mutating func step(_ direction: Int) -> Bool {
        guard direction != 0 else { return false }
        guard let next = RangeSelectorLogic.selection(after: direction < 0 ? .left : .right, from: current) else { return false }
        current = next
        return true
    }

    /// Back to the panel's current range, each time a chart opens on a row (on `RowGraphEffect.open`). The model
    /// then replaces it with the remembered floating range when there is one.
    mutating func reset(to panelRange: PanelRange) {
        current = panelRange
    }
}

// MARK: - Keys

/// The keys the chart reacts to. The chart window never takes focus, so the panel receives the keys.
enum RowGraphKey: Equatable {
    case left
    case right
    case escape
}

/// What the panel does with a key.
enum RowGraphKeyAction: Equatable {
    /// Move the chart range by -1 or +1.
    case stepRange(Int)
    /// Close the chart, and keep the panel open.
    case closeChart
    /// Not for the chart: the panel handles the key as usual (a second Esc closes the popover).
    case passThrough
}

enum RowGraphKeys {
    /// Left and Right change the range only while a chart is open on the focused row. Esc closes an open chart;
    /// with no chart open it passes through, so a second Esc closes the popover.
    static func action(for key: RowGraphKey, chartOpen: Bool, rowFocused: Bool) -> RowGraphKeyAction {
        switch key {
        case .left: return chartOpen && rowFocused ? .stepRange(-1) : .passThrough
        case .right: return chartOpen && rowFocused ? .stepRange(1) : .passThrough
        case .escape: return chartOpen ? .closeChart : .passThrough
        }
    }
}
