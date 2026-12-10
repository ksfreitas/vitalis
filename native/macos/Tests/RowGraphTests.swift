import CoreGraphics
import XCTest

// The pure rules of the floating row chart: hover state machine, placement, range state and keys.

final class RowGraphHoverTests: XCTestCase {
    private func hover(on row: String = "a") -> RowGraphHover {
        var hover = RowGraphHover()
        _ = hover.handle(.pointerEntersRow(row), now: 0)
        return hover
    }

    func testStartsClosed() {
        let hover = RowGraphHover()
        XCTAssertEqual(hover.state, .closed)
        XCTAssertNil(hover.shownRow)
        XCTAssertNil(hover.deadline)
        XCTAssertFalse(hover.isShown)
    }

    func testPointerOnRowOpens() {
        var hover = RowGraphHover()
        XCTAssertEqual(hover.handle(.pointerEntersRow("a"), now: 5), [.open("a")])
        XCTAssertEqual(hover.state, .open("a"))
        XCTAssertEqual(hover.shownRow, "a")
    }

    func testFocusOnRowOpens() {
        var hover = RowGraphHover()
        XCTAssertEqual(hover.handle(.rowFocused("a"), now: 0), [.open("a")])
        XCTAssertEqual(hover.state, .open("a"))
        XCTAssertTrue(hover.shownRowIsFocused)
    }

    func testEnteringTheShownRowAgainChangesNothing() {
        var hover = hover()
        XCTAssertEqual(hover.handle(.pointerEntersRow("a"), now: 1), [])
        XCTAssertEqual(hover.state, .open("a"))
    }

    func testRowToChartIsOneRegion() {
        var hover = hover()
        XCTAssertEqual(hover.handle(.pointerEntersChart, now: 10), [])
        XCTAssertEqual(hover.handle(.pointerLeavesRow("a"), now: 10), [])
        XCTAssertEqual(hover.state, .open("a"), "leaving the row into the chart does not start closing")
        XCTAssertNil(hover.deadline)
    }

    func testChartToRowIsOneRegion() {
        var hover = hover()
        _ = hover.handle(.pointerEntersChart, now: 1)
        _ = hover.handle(.pointerLeavesRow("a"), now: 1)
        _ = hover.handle(.pointerEntersRow("a"), now: 2)
        XCTAssertEqual(hover.handle(.pointerLeavesChart, now: 2), [])
        XCTAssertEqual(hover.state, .open("a"))
    }

    func testLeavingBothStartsClosingWith200Ms() {
        var hover = hover()
        XCTAssertEqual(hover.handle(.pointerLeavesRow("a"), now: 1_000), [])
        XCTAssertEqual(hover.state, .closing("a", deadline: 1_200))
        XCTAssertEqual(hover.deadline, 1_200)
        XCTAssertTrue(hover.isShown, "a closing chart is still shown")
    }

    func testLeavingTheChartLastStartsClosing() {
        var hover = hover()
        _ = hover.handle(.pointerEntersChart, now: 0)
        _ = hover.handle(.pointerLeavesRow("a"), now: 0)
        _ = hover.handle(.pointerLeavesChart, now: 50)
        XCTAssertEqual(hover.state, .closing("a", deadline: 250))
    }

    func testDeadlineBoundary() {
        var hover = hover()
        _ = hover.handle(.pointerLeavesRow("a"), now: 1_000)
        XCTAssertEqual(hover.handle(.tick, now: 1_199), [])
        XCTAssertEqual(hover.state, .closing("a", deadline: 1_200), "199 ms does not close")
        XCTAssertEqual(hover.handle(.tick, now: 1_200), [.close])
        XCTAssertEqual(hover.state, .closed, "exactly 200 ms closes")
        XCTAssertNil(hover.deadline)
    }

    func testTickDoesNothingWhileOpenOrClosed() {
        var hover = RowGraphHover()
        XCTAssertEqual(hover.handle(.tick, now: 10_000), [])
        _ = hover.handle(.pointerEntersRow("a"), now: 0)
        XCTAssertEqual(hover.handle(.tick, now: 10_000), [])
        XCTAssertEqual(hover.state, .open("a"))
    }

    func testEnteringTheRowWhileClosingReopensWithoutNewOpen() {
        var hover = hover()
        _ = hover.handle(.pointerLeavesRow("a"), now: 0)
        XCTAssertEqual(hover.handle(.pointerEntersRow("a"), now: 100), [], "the chart stays; no range reset")
        XCTAssertEqual(hover.state, .open("a"))
        XCTAssertEqual(hover.handle(.tick, now: 500), [])
    }

    func testEnteringTheChartWhileClosingReopens() {
        var hover = hover()
        _ = hover.handle(.pointerLeavesRow("a"), now: 0)
        XCTAssertEqual(hover.handle(.pointerEntersChart, now: 199), [])
        XCTAssertEqual(hover.state, .open("a"))
        XCTAssertEqual(hover.handle(.tick, now: 400), [])
    }

    func testEnteringAnotherRowWhileOpenSwitches() {
        var hover = hover()
        _ = hover.handle(.pointerLeavesRow("a"), now: 10)
        XCTAssertEqual(hover.handle(.pointerEntersRow("b"), now: 10), [.open("b")])
        XCTAssertEqual(hover.state, .open("b"))
    }

    func testEnteringAnotherRowBeforeTheLeaveArrivesStillSwitches() {
        var hover = hover()
        XCTAssertEqual(hover.handle(.pointerEntersRow("b"), now: 10), [.open("b")])
        XCTAssertEqual(hover.handle(.pointerLeavesRow("a"), now: 10), [], "a late leave of the old row is ignored")
        XCTAssertEqual(hover.state, .open("b"))
    }

    func testEnteringAnotherRowWhileClosingSwitches() {
        var hover = hover()
        _ = hover.handle(.pointerLeavesRow("a"), now: 0)
        XCTAssertEqual(hover.handle(.pointerEntersRow("b"), now: 100), [.open("b")])
        XCTAssertEqual(hover.state, .open("b"))
        XCTAssertNil(hover.deadline)
    }

    func testEscapeClosesImmediatelyFromOpenAndClosing() {
        var open = hover()
        XCTAssertEqual(open.handle(.escape, now: 1), [.close])
        XCTAssertEqual(open.state, .closed)
        var closing = hover()
        _ = closing.handle(.pointerLeavesRow("a"), now: 1)
        XCTAssertEqual(closing.handle(.escape, now: 2), [.close])
        XCTAssertEqual(closing.state, .closed)
    }

    func testEscapeWhenClosedDoesNothing() {
        var hover = RowGraphHover()
        XCTAssertEqual(hover.handle(.escape, now: 0), [])
    }

    func testPanelClosedClosesImmediately() {
        var hover = hover()
        _ = hover.handle(.rowFocused("a"), now: 1)
        XCTAssertEqual(hover.handle(.panelClosed, now: 2), [.close])
        XCTAssertEqual(hover.state, .closed)
        XCTAssertFalse(hover.shownRowIsFocused)
        XCTAssertEqual(hover.handle(.pointerEntersRow("a"), now: 3), [.open("a")], "a new panel starts clean")
    }

    func testFocusKeepsTheChartOpenWhenThePointerLeaves() {
        var hover = RowGraphHover()
        _ = hover.handle(.rowFocused("a"), now: 0)
        _ = hover.handle(.pointerEntersRow("a"), now: 1)
        XCTAssertEqual(hover.handle(.pointerLeavesRow("a"), now: 2), [])
        XCTAssertEqual(hover.state, .open("a"), "a focused row does not start closing")
        _ = hover.handle(.pointerEntersChart, now: 3)
        _ = hover.handle(.pointerLeavesChart, now: 4)
        XCTAssertEqual(hover.state, .open("a"))
        XCTAssertEqual(hover.handle(.tick, now: 10_000), [])
    }

    func testBlurWithThePointerOutsideCloses() {
        var hover = RowGraphHover()
        _ = hover.handle(.rowFocused("a"), now: 0)
        XCTAssertEqual(hover.handle(.rowBlurred("a"), now: 1), [.close])
        XCTAssertEqual(hover.state, .closed)
    }

    func testBlurWithThePointerOnTheRowKeepsTheChart() {
        var hover = RowGraphHover()
        _ = hover.handle(.pointerEntersRow("a"), now: 0)
        _ = hover.handle(.rowFocused("a"), now: 0)
        XCTAssertEqual(hover.handle(.rowBlurred("a"), now: 1), [])
        XCTAssertEqual(hover.state, .open("a"))
        _ = hover.handle(.pointerLeavesRow("a"), now: 2)
        XCTAssertEqual(hover.state, .closing("a", deadline: 202), "without focus the pointer rule applies again")
    }

    func testBlurWithThePointerOnTheChartKeepsTheChart() {
        var hover = RowGraphHover()
        _ = hover.handle(.rowFocused("a"), now: 0)
        _ = hover.handle(.pointerEntersChart, now: 0)
        XCTAssertEqual(hover.handle(.rowBlurred("a"), now: 1), [])
        XCTAssertEqual(hover.state, .open("a"))
        _ = hover.handle(.pointerLeavesChart, now: 2)
        XCTAssertEqual(hover.state, .closing("a", deadline: 202))
    }

    func testBlurOfAnotherRowDoesNotCloseTheChart() {
        var hover = hover(on: "b")
        _ = hover.handle(.rowFocused("a"), now: 0)       // focus on a switches the chart to a
        _ = hover.handle(.pointerEntersRow("b"), now: 1) // the pointer moves the chart to b
        XCTAssertEqual(hover.handle(.rowBlurred("a"), now: 2), [], "the chart on b is held by the pointer")
        XCTAssertEqual(hover.state, .open("b"))
    }

    func testFocusMovesTheChartToTheFocusedRow() {
        var hover = hover()
        XCTAssertEqual(hover.handle(.rowFocused("b"), now: 1), [.open("b")])
        XCTAssertEqual(hover.state, .open("b"))
    }

    func testTabFromOneRowToAnotherSwitches() {
        var hover = RowGraphHover()
        _ = hover.handle(.rowFocused("a"), now: 0)
        XCTAssertEqual(hover.handle(.rowBlurred("a"), now: 1), [.close])
        XCTAssertEqual(hover.handle(.rowFocused("b"), now: 1), [.open("b")])
    }

    func testPointerEnteringTheChartWhenClosedDoesNothing() {
        var hover = RowGraphHover()
        XCTAssertEqual(hover.handle(.pointerEntersChart, now: 0), [])
        XCTAssertEqual(hover.state, .closed)
    }

    func testAfterEscapeThePointerMustEnterARowAgain() {
        var hover = hover()
        _ = hover.handle(.escape, now: 1)
        XCTAssertEqual(hover.handle(.pointerLeavesRow("a"), now: 2), [])
        XCTAssertEqual(hover.state, .closed)
        XCTAssertEqual(hover.handle(.pointerEntersRow("a"), now: 3), [.open("a")])
    }
}

final class RowGraphPlacementTests: XCTestCase {
    private let screen = CGRect(x: 0, y: 25, width: 1_440, height: 850)
    private let chart = CGSize(width: 300, height: 200)
    private let gap = RowGraphPlacement.gap

    func testGapIsTheDesignPackageGap() {
        XCTAssertEqual(gap, 8)
    }

    func testLeftOfThePanelCentredOnTheRow() {
        let panel = CGRect(x: 1_000, y: 300, width: 340, height: 500)
        let row = CGRect(x: 1_014, y: 600, width: 312, height: 20)
        let frame = RowGraphPlacement.frame(rowFrame: row, panelFrame: panel, chartSize: chart, screenFrame: screen)
        XCTAssertEqual(frame.maxX, panel.minX - gap)
        XCTAssertEqual(frame.midY, row.midY)
        XCTAssertEqual(frame.size, chart)
    }

    func testLeftFitsExactlyAtTheScreenEdge() {
        let panel = CGRect(x: 308, y: 300, width: 340, height: 500)
        let row = CGRect(x: 322, y: 600, width: 312, height: 20)
        let frame = RowGraphPlacement.frame(rowFrame: row, panelFrame: panel, chartSize: chart, screenFrame: screen)
        XCTAssertEqual(frame.minX, 0)
        XCTAssertEqual(frame.maxX, panel.minX - gap)
    }

    func testLeftTooNarrowGoesRight() {
        let panel = CGRect(x: 100, y: 300, width: 340, height: 500)
        let row = CGRect(x: 114, y: 600, width: 312, height: 20)
        let frame = RowGraphPlacement.frame(rowFrame: row, panelFrame: panel, chartSize: chart, screenFrame: screen)
        XCTAssertEqual(frame.minX, panel.maxX + gap)
        XCTAssertEqual(frame.midY, row.midY)
    }

    func testVerticalClampingAtTheTop() {
        let panel = CGRect(x: 1_000, y: 300, width: 340, height: 570)
        let row = CGRect(x: 1_014, y: 860, width: 312, height: 20)
        let frame = RowGraphPlacement.frame(rowFrame: row, panelFrame: panel, chartSize: chart, screenFrame: screen)
        XCTAssertEqual(frame.maxY, screen.maxY)
        XCTAssertEqual(frame.maxX, panel.minX - gap, "the side does not change")
    }

    func testVerticalClampingAtTheBottom() {
        let panel = CGRect(x: 1_000, y: 30, width: 340, height: 500)
        let row = CGRect(x: 1_014, y: 40, width: 312, height: 20)
        let frame = RowGraphPlacement.frame(rowFrame: row, panelFrame: panel, chartSize: chart, screenFrame: screen)
        XCTAssertEqual(frame.minY, screen.minY)
    }

    func testNeitherSideFitsTakesTheSideWithMoreRoomLeft() {
        let narrow = CGRect(x: 0, y: 25, width: 600, height: 850)
        let panel = CGRect(x: 290, y: 100, width: 340, height: 500) // left room 282 - 8 and right room negative
        let wide = CGSize(width: 400, height: 200)
        let row = CGRect(x: 304, y: 400, width: 312, height: 20)
        let frame = RowGraphPlacement.frame(rowFrame: row, panelFrame: panel, chartSize: wide, screenFrame: narrow)
        XCTAssertEqual(frame.minX, narrow.minX, "clamped to the left edge of the screen")
        XCTAssertTrue(narrow.contains(frame))
    }

    func testNeitherSideFitsTakesTheSideWithMoreRoomRight() {
        let narrow = CGRect(x: 0, y: 25, width: 700, height: 850)
        let panel = CGRect(x: 150, y: 100, width: 340, height: 500) // left room 142, right room 202
        let wide = CGSize(width: 400, height: 200)
        let row = CGRect(x: 164, y: 400, width: 312, height: 20)
        let frame = RowGraphPlacement.frame(rowFrame: row, panelFrame: panel, chartSize: wide, screenFrame: narrow)
        XCTAssertEqual(frame.maxX, narrow.maxX, "clamped to the right edge of the screen")
        XCTAssertTrue(narrow.contains(frame))
    }

    func testRightFitsExactlyAtTheScreenEdge() {
        // The left has no room (-8), and the right edge of the chart lands exactly on the right edge of the screen.
        let panel = CGRect(x: 300, y: 300, width: 340, height: 500)
        let row = CGRect(x: 314, y: 600, width: 312, height: 20)
        let exact = CGRect(x: 0, y: 25, width: panel.maxX + gap + chart.width, height: 850)
        let frame = RowGraphPlacement.frame(rowFrame: row, panelFrame: panel, chartSize: chart, screenFrame: exact)
        XCTAssertEqual(frame.minX, panel.maxX + gap, "it fits on the right, so it is not moved")
        XCTAssertEqual(frame.maxX, exact.maxX)
        XCTAssertEqual(frame.midY, row.midY)

        // One point narrower: neither side fits whole. The right has more room, so the chart is clamped inside.
        let narrower = CGRect(x: 0, y: 25, width: exact.width - 1, height: 850)
        let clamped = RowGraphPlacement.frame(rowFrame: row, panelFrame: panel, chartSize: chart, screenFrame: narrower)
        XCTAssertEqual(clamped.maxX, narrower.maxX)
        XCTAssertEqual(clamped.minX, panel.maxX + gap - 1, "moved by the one point that did not fit")
    }

    func testSecondaryScreenWithAnOffsetOrigin() {
        let second = CGRect(x: 1_440, y: -200, width: 1_920, height: 1_080)
        let panel = CGRect(x: 1_460, y: 300, width: 340, height: 500)
        let row = CGRect(x: 1_474, y: 500, width: 312, height: 20)
        let frame = RowGraphPlacement.frame(rowFrame: row, panelFrame: panel, chartSize: chart, screenFrame: second)
        XCTAssertEqual(frame.minX, panel.maxX + gap, "the left would leave this screen")
    }
}

final class RowGraphRangeTests: XCTestCase {
    func testStartsAtThePanelRange() {
        for range in PanelRange.allCases {
            XCTAssertEqual(RowGraphRange(panelRange: range).current, range)
        }
    }

    func testStepChangesOnlyTheChartRange() {
        let memory = PanelRangeMemory()
        memory.remember(.hours6, for: "cpu")
        var range = RowGraphRange(panelRange: memory.range(for: "cpu"))
        XCTAssertTrue(range.step(1))
        XCTAssertEqual(range.current, .hours12)
        XCTAssertEqual(memory.range(for: "cpu"), .hours6, "the panel range is untouched")
    }

    func testStepWalksTheRangesInOrder() {
        var range = RowGraphRange(panelRange: .hour1)
        XCTAssertTrue(range.step(1))
        XCTAssertEqual(range.current, .hours6)
        XCTAssertTrue(range.step(1))
        XCTAssertEqual(range.current, .hours12)
        XCTAssertTrue(range.step(1))
        XCTAssertEqual(range.current, .hours24)
        XCTAssertTrue(range.step(1))
        XCTAssertEqual(range.current, .days7)
        XCTAssertTrue(range.step(-1))
        XCTAssertEqual(range.current, .hours24)
    }

    func testStepClampsAtTheEnds() {
        var shortest = RowGraphRange(panelRange: .hour1)
        XCTAssertFalse(shortest.step(-1))
        XCTAssertEqual(shortest.current, .hour1)
        var longest = RowGraphRange(panelRange: .days7)
        XCTAssertFalse(longest.step(1))
        XCTAssertEqual(longest.current, .days7)
    }

    func testStepIgnoresZero() {
        var range = RowGraphRange(panelRange: .hours12)
        XCTAssertFalse(range.step(0))
        XCTAssertEqual(range.current, .hours12)
    }

    func testResetReturnsToThePanelRange() {
        var range = RowGraphRange(panelRange: .hours6)
        range.step(1)
        XCTAssertEqual(range.current, .hours12)
        range.reset(to: .hours6)
        XCTAssertEqual(range.current, .hours6)
        range.step(1)
        range.reset(to: .hour1)
        XCTAssertEqual(range.current, .hour1)
    }
}

final class RowGraphKeysTests: XCTestCase {
    func testArrowsStepOnlyWithAnOpenChartOnAFocusedRow() {
        XCTAssertEqual(RowGraphKeys.action(for: .left, chartOpen: true, rowFocused: true), .stepRange(-1))
        XCTAssertEqual(RowGraphKeys.action(for: .right, chartOpen: true, rowFocused: true), .stepRange(1))
        XCTAssertEqual(RowGraphKeys.action(for: .left, chartOpen: false, rowFocused: true), .passThrough)
        XCTAssertEqual(RowGraphKeys.action(for: .right, chartOpen: false, rowFocused: true), .passThrough)
        XCTAssertEqual(RowGraphKeys.action(for: .left, chartOpen: true, rowFocused: false), .passThrough)
        XCTAssertEqual(RowGraphKeys.action(for: .right, chartOpen: true, rowFocused: false), .passThrough)
        XCTAssertEqual(RowGraphKeys.action(for: .left, chartOpen: false, rowFocused: false), .passThrough)
    }

    func testEscapeClosesTheChartThenPassesThrough() {
        XCTAssertEqual(RowGraphKeys.action(for: .escape, chartOpen: true, rowFocused: true), .closeChart)
        XCTAssertEqual(RowGraphKeys.action(for: .escape, chartOpen: true, rowFocused: false), .closeChart)
        XCTAssertEqual(RowGraphKeys.action(for: .escape, chartOpen: false, rowFocused: true), .passThrough)
        XCTAssertEqual(RowGraphKeys.action(for: .escape, chartOpen: false, rowFocused: false), .passThrough)
    }
}
