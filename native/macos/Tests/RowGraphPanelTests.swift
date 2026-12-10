import AppKit
import SwiftUI
import XCTest

// Tests of the floating row chart window (plan T048): the frame it takes, its window style and level, and its life
// cycle (child of the parent window while shown, nothing kept after hide). The pointer tracking and the real click on
// a range button need a window server and a pointer, so they are checked by hand. The fakes come from PanelsTests.swift.

final class RowGraphPanelTests: XCTestCase {
    private let screen = CGRect(x: 0, y: 0, width: 1_440, height: 900)
    private let panelFrame = CGRect(x: 1_080, y: 300, width: 340, height: 580)

    private func texts() -> PanelTexts {
        let bundle = Bundle(for: RowGraphPanelTests.self)
        return PanelTexts(
            strings: PanelStrings(language: .enUS, bundle: bundle),
            localization: Localization(language: .enUS, bundle: bundle)
        )
    }

    private func makeModel(title: String = "Zone") -> RowGraphModel {
        let history = RowHistory(unit: 4, series: [RowHistorySeries(key: "tmp.zone.die", role: nil)])
        let source = FakePanelSource(details: PanelSamples.details(PanelSamples.cpu))
        return RowGraphModel(title: title, history: history, range: .hour1, source: source, rate: .automatic)
    }

    private func makeParent() -> NSWindow {
        NSWindow(contentRect: panelFrame, styleMask: [.borderless], backing: .buffered, defer: true)
    }

    // MARK: Geometry

    func testTheFrameIsLeftOfThePanelAndCenteredOnTheRow() {
        let row = CGRect(x: 1_092, y: 600, width: 316, height: 18)
        let frame = RowGraphPanelGeometry.frame(rowFrame: row, panelFrame: panelFrame, height: 200, visibleFrame: screen)
        XCTAssertEqual(frame.width, RowGraphLayout.windowWidth)
        XCTAssertEqual(frame.height, 200)
        XCTAssertEqual(frame.maxX, panelFrame.minX - RowGraphPlacement.gap)
        XCTAssertEqual(frame.midY, row.midY)
    }

    func testTheFrameGoesRightWhenTheLeftHasNoRoom() {
        let leftPanel = CGRect(x: 100, y: 300, width: 340, height: 580)
        let row = CGRect(x: 112, y: 600, width: 316, height: 18)
        let frame = RowGraphPanelGeometry.frame(rowFrame: row, panelFrame: leftPanel, height: 200, visibleFrame: screen)
        XCTAssertEqual(frame.minX, leftPanel.maxX + RowGraphPlacement.gap)
    }

    func testTheFrameStaysInsideTheScreenVertically() {
        let row = CGRect(x: 1_092, y: 880, width: 316, height: 18)
        let frame = RowGraphPanelGeometry.frame(rowFrame: row, panelFrame: panelFrame, height: 240, visibleFrame: screen)
        XCTAssertEqual(frame.maxY, screen.maxY)
    }

    func testTheLevelIsOneAboveTheParent() {
        let level = RowGraphPanelGeometry.level(above: .popUpMenu)
        XCTAssertEqual(level.rawValue, NSWindow.Level.popUpMenu.rawValue + 1)
        XCTAssertGreaterThan(level, .popUpMenu)
    }

    // MARK: Window

    func testTheWindowNeverTakesFocus() {
        let panel = RowGraphPanel()
        XCTAssertTrue(panel.styleMask.contains(.nonactivatingPanel))
        XCTAssertTrue(panel.styleMask.contains(.borderless))
        XCTAssertTrue(panel.isFloatingPanel)
        XCTAssertTrue(panel.becomesKeyOnlyIfNeeded)
        XCTAssertFalse(panel.hidesOnDeactivate)
        XCTAssertFalse(panel.canBecomeKey)
        XCTAssertFalse(panel.canBecomeMain)
        XCTAssertFalse(panel.isOpaque)
        XCTAssertFalse(panel.isReleasedWhenClosed)
    }

    func testANewWindowHoldsNoContent() {
        let panel = RowGraphPanel()
        // An NSPanel always has a default empty content view; the chart content is built on the first show.
        XCTAssertTrue(panel.contentView?.subviews.isEmpty ?? true, "the hosting view is built on the first show")
        XCTAssertNil(panel.model)
        XCTAssertFalse(panel.isShown)
        XCTAssertEqual(panel.frameOnScreen, .zero)
        XCTAssertFalse(panel.frameOnScreen.contains(CGPoint(x: 0, y: 0)))
    }

    func testShowMakesTheWindowAChildAndHideReleasesEverything() {
        let parent = makeParent()
        let panel = RowGraphPanel()
        let model = makeModel()
        let row = CGRect(x: 1_092, y: 600, width: 316, height: 18)
        panel.show(
            model: model, valueText: "46\u{00B0}", texts: texts(),
            rowFrameOnScreen: row, panelFrameOnScreen: panelFrame, parent: parent
        )
        XCTAssertTrue(panel.isShown)
        XCTAssertTrue(model.isOpen, "showing opens the model")
        XCTAssertTrue(parent.childWindows?.contains(panel) ?? false)
        XCTAssertGreaterThan(panel.level, parent.level)
        XCTAssertEqual(panel.frame.width, RowGraphLayout.windowWidth)
        XCTAssertFalse(panel.contentView?.subviews.isEmpty ?? true, "the chart content is built on show")
        XCTAssertTrue(panel.frameOnScreen.contains(CGPoint(x: panel.frame.midX, y: panel.frame.midY)))
        XCTAssertFalse(panel.frameOnScreen.contains(CGPoint(x: panel.frame.maxX + 50, y: panel.frame.midY)))

        panel.hide()
        XCTAssertFalse(panel.isShown)
        XCTAssertFalse(model.isOpen, "hiding closes the model")
        XCTAssertFalse(parent.childWindows?.contains(panel) ?? false)
        XCTAssertTrue(panel.contentView?.subviews.isEmpty ?? true, "the hosting view is freed")
        XCTAssertNil(panel.model)
        XCTAssertEqual(panel.frameOnScreen, .zero)
        panel.hide()
    }

    func testMovingToAnotherRowKeepsTheWindowAndClosesTheOldModel() {
        let parent = makeParent()
        let panel = RowGraphPanel()
        let first = makeModel(title: "First")
        let second = makeModel(title: "Second")
        panel.show(
            model: first, valueText: "10", texts: texts(),
            rowFrameOnScreen: CGRect(x: 1_092, y: 700, width: 316, height: 18), panelFrameOnScreen: panelFrame, parent: parent
        )
        let before = panel.frame.midY
        panel.move(
            model: second, valueText: "20",
            rowFrameOnScreen: CGRect(x: 1_092, y: 500, width: 316, height: 18), panelFrameOnScreen: panelFrame
        )
        XCTAssertTrue(panel.model === second)
        XCTAssertFalse(first.isOpen)
        XCTAssertTrue(second.isOpen)
        XCTAssertLessThan(panel.frame.midY, before, "the window follows the row")
        XCTAssertEqual(parent.childWindows?.filter { $0 === panel }.count, 1, "still one child, not two")
        panel.hide()
    }

    func testMovingWhileHiddenDoesNothing() {
        let panel = RowGraphPanel()
        panel.move(model: makeModel(), valueText: "1", rowFrameOnScreen: .zero, panelFrameOnScreen: panelFrame)
        XCTAssertFalse(panel.isShown)
        XCTAssertTrue(panel.contentView?.subviews.isEmpty ?? true)
    }
}

// MARK: - Window height

@MainActor
final class RowGraphPanelHeightTests: XCTestCase {
    private let panelFrame = CGRect(x: 1_080, y: 300, width: 340, height: 580)
    private let row = CGRect(x: 1_092, y: 600, width: 316, height: 18)

    private func texts() -> PanelTexts {
        let bundle = Bundle(for: RowGraphPanelHeightTests.self)
        return PanelTexts(
            strings: PanelStrings(language: .ptBR, bundle: bundle),
            localization: Localization(language: .ptBR, bundle: bundle),
            separators: NumberSeparators(decimal: ",", group: ".")
        )
    }

    private func reply(bars: Int = 60) -> HistoryResult {
        let series = HistorySeries(
            average: Array(repeating: 42, count: bars),
            maximum: Array(repeating: 53, count: bars),
            periodPeak: 53,
            periodMin: 31,
            periodAvg: 42
        )
        return HistoryResult(bars: bars, startWallMs: 1_765_000_000_000, stepMs: 60_000, series: [series])
    }

    private func makeModel(failing: Bool = false) -> (RowGraphModel, FakePanelSource) {
        let rowHistory = RowHistory(unit: 4, series: [RowHistorySeries(key: "tmp.zone.die", role: nil)])
        let source = FakePanelSource(details: PanelSamples.details(PanelSamples.cpu), history: reply())
        source.failHistory = failing
        let model = RowGraphModel(
            title: "GPU0, Temperatura", history: rowHistory, range: .hour1, source: source, rate: .automatic,
            historyPeriodMs: 10_000
        )
        return (model, source)
    }

    /// Lets the window lay out and display as the display cycle does, then runs the main queue so the card's report
    /// reaches the window.
    private func settle(_ panel: RowGraphPanel) {
        for _ in 0..<3 {
            panel.contentView?.layoutSubtreeIfNeeded()
            panel.displayIfNeeded()
            RunLoop.main.run(until: Date().addingTimeInterval(0.1))
        }
    }

    /// The height of the card as SwiftUI lays it out with the stats on screen, read from a second, detached host.
    private func referenceHeight(model: RowGraphModel, value: RowGraphValue, texts: PanelTexts) -> CGFloat {
        let reference = NSHostingView(rootView: RowGraphCard(model: model, value: value, texts: texts))
        reference.frame = CGRect(x: 0, y: 0, width: RowGraphLayout.windowWidth, height: 1_000)
        reference.layoutSubtreeIfNeeded()
        return reference.fittingSize.height
    }

    func testTheWindowIsAsTallAsTheCardOnceTheStatsArrive() throws {
        let parent = NSWindow(contentRect: panelFrame, styleMask: [.borderless], backing: .buffered, defer: true)
        parent.orderFrontRegardless()
        let panel = RowGraphPanel()
        let (model, _) = makeModel()
        let texts = texts()
        panel.show(
            model: model, valueText: "43\u{00B0}", texts: texts,
            rowFrameOnScreen: row, panelFrameOnScreen: panelFrame, parent: parent
        )
        settle(panel)
        XCTAssertEqual(model.footer(texts: texts).count, 2, "the reply carries the stats, so the footer has two lines")
        let expected = referenceHeight(model: model, value: RowGraphValue("43\u{00B0}"), texts: texts)
        XCTAssertGreaterThan(expected, 0)
        XCTAssertGreaterThanOrEqual(panel.frame.height, expected - 0.5, "the window must show the whole card")
        XCTAssertEqual(panel.contentView?.frame.height ?? 0, panel.frame.height, accuracy: 0.5)
        let rendered = try XCTUnwrap(ImageRenderer(content: RowGraphCard(model: model, value: RowGraphValue("43\u{00B0}"), texts: texts)).nsImage)
        XCTAssertGreaterThanOrEqual(panel.frame.height, rendered.size.height - 0.5, "the drawn card fits the window")
        panel.hide()
    }

    func testTheWindowGrowsWhenTheStatsArriveAfterTheFirstLayout() throws {
        let parent = NSWindow(contentRect: panelFrame, styleMask: [.borderless], backing: .buffered, defer: true)
        parent.orderFrontRegardless()
        let panel = RowGraphPanel()
        let (model, source) = makeModel(failing: true)
        let texts = texts()
        panel.show(
            model: model, valueText: "43\u{00B0}", texts: texts,
            rowFrameOnScreen: row, panelFrameOnScreen: panelFrame, parent: parent
        )
        settle(panel)
        let before = panel.frame.height
        XCTAssertEqual(model.footer(texts: texts).count, 1, "without a reply the footer has one line")
        // The reply arrives later, as it does on the 10 s cadence.
        source.failHistory = false
        panel.refresh(nowMs: PanelClock.nowMs() + 60_000)
        settle(panel)
        XCTAssertEqual(model.footer(texts: texts).count, 2)
        let expected = referenceHeight(model: model, value: RowGraphValue("43\u{00B0}"), texts: texts)
        XCTAssertGreaterThan(panel.frame.height, before, "the second footer line adds height")
        XCTAssertGreaterThanOrEqual(panel.frame.height, expected - 0.5)
        panel.hide()
    }

    func testTheWindowFollowsTheCardWhenTheRangeChangesAndWhenTheRowChanges() throws {
        let parent = NSWindow(contentRect: panelFrame, styleMask: [.borderless], backing: .buffered, defer: true)
        parent.orderFrontRegardless()
        let panel = RowGraphPanel()
        let (model, source) = makeModel()
        let texts = texts()
        panel.show(
            model: model, valueText: "43\u{00B0}", texts: texts,
            rowFrameOnScreen: row, panelFrameOnScreen: panelFrame, parent: parent
        )
        settle(panel)
        let full = panel.frame.height

        // A range whose reply fails leaves the card with the "no data" footer, one line shorter.
        source.failHistory = true
        model.selectRange(.hours6)
        settle(panel)
        XCTAssertLessThan(panel.frame.height, full, "the footer lost a line")
        XCTAssertGreaterThanOrEqual(panel.frame.height, referenceHeight(model: model, value: RowGraphValue("43"), texts: texts) - 0.5)

        // The next range answers: the window grows back to the whole card.
        source.failHistory = false
        model.selectRange(.hours12)
        settle(panel)
        XCTAssertEqual(panel.frame.height, full, accuracy: 0.5)

        // Another row with two series has a title line, a peak line and a stats line for each.
        let two = RowGraphModel(
            title: "Frequency",
            history: RowHistory(unit: 5, series: [
                RowHistorySeries(key: "cpu.freq.p", role: RowHistoryRole.performanceCores),
                RowHistorySeries(key: "cpu.freq.e", role: RowHistoryRole.efficiencyCores),
            ]),
            range: .hour1,
            source: FakePanelSource(details: PanelSamples.details(PanelSamples.cpu), history: twoSeriesReply()),
            rate: .automatic
        )
        panel.move(model: two, valueText: "3,20 GHz", rowFrameOnScreen: row, panelFrameOnScreen: panelFrame)
        settle(panel)
        let expected = referenceHeight(model: two, value: RowGraphValue("3,20 GHz"), texts: texts)
        XCTAssertGreaterThan(expected, full)
        XCTAssertGreaterThanOrEqual(panel.frame.height, expected - 0.5)

        // And back to one series: the window shrinks to the card again.
        panel.move(model: model, valueText: "43\u{00B0}", rowFrameOnScreen: row, panelFrameOnScreen: panelFrame)
        settle(panel)
        XCTAssertEqual(panel.frame.height, full, accuracy: 0.5)
        panel.hide()
    }

    private func twoSeriesReply() -> HistoryResult {
        let bars = 60
        let all = [Float(3_700_000_000), 2_000_000_000].map { peak in
            HistorySeries(
                average: Array(repeating: peak / 2, count: bars),
                maximum: Array(repeating: peak, count: bars),
                periodPeak: peak,
                periodMin: peak / 4,
                periodAvg: peak / 2
            )
        }
        return HistoryResult(bars: bars, startWallMs: 1_765_000_000_000, stepMs: 60_000, series: all)
    }
}
