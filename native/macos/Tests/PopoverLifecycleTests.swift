import AppKit
import XCTest

/// The popovers themselves: one per opening, kept with its content until it has closed (ADR 0023). These tests open
/// real popovers on real status items; the rules without a window are in `PopoverControllerTests`.
///
/// A close with the transition ends only while the screen is drawn: on a locked screen `popoverDidClose` does not
/// come. So the one test that waits for the end of a transition skips when it does not end; the others wait only
/// after a close without the transition, or not at all.
final class PopoverLifecycleTests: XCTestCase {
    private final class ContentViewController: NSViewController {
        override func loadView() {
            view = NSView()
            preferredContentSize = NSSize(width: PopoverLayout.width, height: 96)
        }
    }

    /// A floating chart window that only records whether it is shown: it draws nothing. The chart's own behavior is
    /// tested in RowGraphHoverHostTests.
    private final class ChartPresenter: RowGraphPresenting {
        private(set) var isShown = false
        var frameOnScreen = CGRect.zero

        func show(model: RowGraphModel, valueText: String, rowFrame: CGRect) { isShown = true }
        func move(model: RowGraphModel, valueText: String, rowFrame: CGRect) {}
        func updateValueText(_ text: String) {}
        func refresh(nowMs: UInt64) {}
        func hide() { isShown = false }
        func announce(_ text: String) {}
        func owns(_ window: NSWindow?) -> Bool { false }
    }

    private final class Factory: PanelContentFactory {
        private(set) var made: [ContentViewController] = []
        /// The chart window of the panels made from now on. Nil, the default, makes panels without a floating chart.
        var chart: ChartPresenter?
        /// The host of the chart of each panel made with one, in order.
        private(set) var rowGraphs: [RowGraphHoverHost] = []

        func makeContent(module: String, indicator: String, core: CoreBridge) -> PanelContent {
            let controller = ContentViewController()
            made.append(controller)
            var content = PanelContent(viewController: controller, refresh: {})
            if let presenter = chart {
                let host = RowGraphHoverHost(
                    resolver: { id in id == "cpu.user" ? PopoverLifecycleTests.userRow : nil },
                    panelRange: { .hour1 },
                    source: FakePanelSource(details: PanelSamples.details(PanelSamples.cpu)),
                    texts: PopoverLifecycleTests.chartTexts(),
                    presenterFactory: { _ in presenter },
                    rangeMemory: RowGraphRangeMemory()
                )
                rowGraphs.append(host)
                content.rowGraph = host
            }
            return content
        }
    }

    /// The row `cpu.user`, the only row with a history in these tests.
    private static let userRow = RowGraphRowInfo(
        id: "cpu.user",
        title: "User",
        valueText: "16%",
        history: RowHistory(unit: 1, series: [RowHistorySeries(key: "cpu.user", role: nil)]),
        colorSlot: 0,
        rate: .automatic
    )

    private static func chartTexts() -> PanelTexts {
        let bundle = Bundle(for: PopoverLifecycleTests.self)
        return PanelTexts(
            strings: PanelStrings(language: .enUS, bundle: bundle),
            localization: Localization(language: .enUS, bundle: bundle)
        )
    }

    private static var sharedStatusItems: StatusItemController?
    private var directory: URL!
    private var core: CoreBridge!
    private var statusItems: StatusItemController!
    private var popovers: PopoverController!
    private var factory: Factory!
    private var visibility: [Bool] = []

    override func setUpWithError() throws {
        // A hostless test has no application object until something asks for it.
        _ = NSApplication.shared
        directory = FileManager.default.temporaryDirectory.appendingPathComponent("vitalis-tests-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        core = try CoreBridge(options: CoreOptions(dataDirectory: directory, role: .resident))
        let localization = Localization(language: .enUS, bundle: Bundle(for: PopoverLifecycleTests.self))
        if Self.sharedStatusItems == nil {
            let items = StatusItemController(localization: localization)
            items.apply(layout: Layout(layoutRevision: 1, slots: [slot(0, "cpu"), slot(1, "mem")]))
            Self.sharedStatusItems = items
        }
        statusItems = try XCTUnwrap(Self.sharedStatusItems)
        visibility = []
        factory = Factory()
        popovers = PopoverController(
            statusItems: statusItems,
            localization: localization,
            factory: factory,
            coreProvider: { [weak self] in self?.core },
            onVisibilityChanged: { [weak self] in self?.visibility.append($0) }
        )
        popovers.reduceMotion = { false }
        // Away from the menu bar, so a system close does not depend on where the real pointer is.
        popovers.pointerLocation = { NSPoint(x: -100_000, y: -100_000) }
        // A popover opens only from an item the menu bar has placed, which takes a turn of the run loop.
        let end = Date(timeIntervalSinceNow: 3)
        while !itemsArePlaced, Date() < end {
            RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.02))
        }
        try XCTSkipUnless(itemsArePlaced, "this session places no status item in a menu bar")
    }

    override func tearDownWithError() throws {
        popovers?.closeIfOpen(forQuit: true)
        popovers = nil
        core?.close()
        if let directory { try? FileManager.default.removeItem(at: directory) }
    }

    /// The items stay for the whole class, as they do in the app: a session may refuse a popover while items come and go.
    override class func tearDown() {
        sharedStatusItems?.removeAll()
        sharedStatusItems = nil
        super.tearDown()
    }

    private func slot(_ number: Int, _ indicator: String) -> LayoutSlot {
        LayoutSlot(slot: number, indicator: indicator, label: indicator.uppercased(), style: "text", module: indicator, gpuSlot: nil, alertColor: true)
    }

    /// The frame of an item's button in screen coordinates, once the menu bar shows it: nil before that.
    private func placedFrame(_ indicator: String) -> NSRect? {
        guard let button = statusItems.button(forIndicator: indicator), let window = button.window else { return nil }
        let frame = window.convertToScreen(button.convert(button.bounds, to: nil))
        let center = NSPoint(x: frame.midX, y: frame.midY)
        return NSScreen.screens.contains { $0.frame.contains(center) } ? frame : nil
    }

    /// Both items side by side on a screen: on their way there they sit off screen, one over the other.
    private var itemsArePlaced: Bool {
        guard let cpu = placedFrame("cpu"), let mem = placedFrame("mem") else { return false }
        return !cpu.intersects(mem)
    }

    /// The frame of an item's button in screen coordinates.
    private func buttonFrame(_ indicator: String) throws -> NSRect {
        try XCTUnwrap(placedFrame(indicator))
    }

    /// Runs the main run loop until `condition` holds, for at most three seconds.
    private func wait(until condition: () -> Bool, file: StaticString = #filePath, line: UInt = #line) {
        let end = Date(timeIntervalSinceNow: 3)
        while !condition(), Date() < end {
            RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.02))
        }
        XCTAssertTrue(condition(), "timed out", file: file, line: line)
    }

    /// Opens the popover of `indicator` and returns it. The session may refuse one now and then, so a refused popover is
    /// dropped and asked for again; five refusals are a failure.
    private func open(_ indicator: String, file: StaticString = #filePath, line: UInt = #line) throws -> NSPopover {
        let reported = visibility
        for _ in 0..<5 {
            popovers.activate(indicator: indicator)
            if let popover = popovers.shownPopover, popover.isShown { return popover }
            popovers.closeIfOpen()
            RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.2))
            visibility = reported
        }
        XCTFail("no popover was shown", file: file, line: line)
        return try XCTUnwrap(popovers.shownPopover, file: file, line: line)
    }

    /// Gives the panels opened from now on a floating row chart, drawn by a fake window that is returned.
    private func attachChart() -> ChartPresenter {
        let presenter = ChartPresenter()
        factory.chart = presenter
        return presenter
    }

    /// Hovers the row `cpu.user` of the open panel, as the pointer entering it does, and checks that its chart shows.
    private func showChart(_ chart: ChartPresenter) throws {
        let host = try XCTUnwrap(factory.rowGraphs.last)
        host.rowHovered("cpu.user", frame: CGRect(x: 100, y: 100, width: 300, height: 20), entered: true)
        XCTAssertTrue(chart.isShown, "the row with a history shows its chart")
    }

    func testAClosingPopoverKeepsItsContent() throws {
        let first = try open("cpu")

        popovers.activate(indicator: "cpu")
        XCTAssertFalse(popovers.isOpen, "the popup is closed for the app at once")
        XCTAssertNil(popovers.shownPopover)
        XCTAssertTrue(first.animates)
        XCTAssertEqual(popovers.closingCount, 1)
        XCTAssertNotNil(first.contentViewController, "it stays drawn while it closes")
    }

    func testAfterTheTransitionAClosedPopoverIsReleased() throws {
        let first = try open("cpu")
        let closed = XCTNSNotificationExpectation(name: NSPopover.didCloseNotification, object: first)

        popovers.activate(indicator: "cpu")
        // The system may not finish a transition in this session; that is not a failure of the app.
        let result = XCTWaiter.wait(for: [closed], timeout: 3)
        try XCTSkipUnless(result == .completed, "no transition ends in this session, for example on a locked screen")

        wait { popovers.closingCount == 0 }
        XCTAssertNil(first.contentViewController)
    }

    func testAClickWhileThePopoverClosesOpensANewOne() throws {
        let first = try open("cpu")
        popovers.activate(indicator: "cpu")
        popovers.activate(indicator: "cpu")
        let second = try XCTUnwrap(popovers.shownPopover)
        XCTAssertFalse(second === first)
        XCTAssertTrue(second.isShown)
        XCTAssertTrue(popovers.isOpen)
    }

    func testAnotherItemReplacesThePopoverAtOnce() throws {
        let first = try open("cpu")
        popovers.activate(indicator: "mem")
        let second = try XCTUnwrap(popovers.shownPopover)
        XCTAssertFalse(second === first)
        XCTAssertTrue(second.isShown)
        XCTAssertFalse(first.animates, "the old popup leaves at once")

        wait { popovers.closingCount == 0 }
        XCTAssertNil(first.contentViewController)
        XCTAssertNotNil(second.contentViewController)
        XCTAssertEqual(visibility, [true], "a switch never reports that no popup is open")
    }

    func testWithLessMotionAClosedPopoverIsReleased() throws {
        popovers.reduceMotion = { true }
        let first = try open("cpu")
        XCTAssertFalse(first.animates)

        popovers.activate(indicator: "cpu")
        wait { popovers.closingCount == 0 }
        XCTAssertFalse(first.isShown)
        XCTAssertNil(first.contentViewController)
    }

    func testACloseBySystemEndsTheSessionWhenItStarts() throws {
        let first = try open("cpu")

        first.performClose(nil)
        XCTAssertFalse(popovers.isOpen, "popoverWillClose ends the session, before the transition ends")
        XCTAssertEqual(visibility, [true, false])
        XCTAssertNil(popovers.shownPopover)
        XCTAssertNotNil(first.contentViewController)
    }

    func testAClosingPopoverTakesNoPointerInput() throws {
        let first = try open("cpu")
        let window = try XCTUnwrap(first.contentViewController?.view.window)
        XCTAssertFalse(window.ignoresMouseEvents)

        popovers.activate(indicator: "cpu")
        XCTAssertTrue(window.ignoresMouseEvents)
    }

    func testAPauseReleasesThePopoversStillClosing() throws {
        let first = try open("cpu")
        popovers.activate(indicator: "cpu")
        XCTAssertEqual(popovers.closingCount, 1)

        popovers.closeIfOpen()
        // Much shorter than the transition: the release must not wait for its end.
        RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.05))
        XCTAssertEqual(popovers.closingCount, 0)
        XCTAssertNil(first.contentViewController)
    }

    func testLessMotionTurnedOnWhileOpenClosesAtOnce() throws {
        let first = try open("cpu")
        XCTAssertTrue(first.animates)

        popovers.reduceMotion = { true }
        popovers.activate(indicator: "cpu")
        XCTAssertFalse(first.animates)
    }

    func testADismissalOverAnotherItemIsNotAnimated() throws {
        let first = try open("cpu")
        let other = try buttonFrame("mem")
        popovers.pointerLocation = { NSPoint(x: other.midX, y: other.midY) }

        XCTAssertTrue(popovers.popoverShouldClose(first))
        XCTAssertFalse(first.animates)
    }

    func testADismissalElsewhereOrOverTheOpenItemIsAnimated() throws {
        let first = try open("cpu")
        first.animates = false
        XCTAssertTrue(popovers.popoverShouldClose(first))
        XCTAssertTrue(first.animates)

        let own = try buttonFrame("cpu")
        popovers.pointerLocation = { NSPoint(x: own.midX, y: own.midY) }
        first.animates = false
        XCTAssertTrue(popovers.popoverShouldClose(first))
        XCTAssertTrue(first.animates)
    }

    func testWithLessMotionNoDismissalIsAnimated() throws {
        let first = try open("cpu")
        popovers.reduceMotion = { true }

        XCTAssertTrue(popovers.popoverShouldClose(first))
        XCTAssertFalse(first.animates)
    }

    func testAPointInsideAButtonGivesItsIndicator() throws {
        let frame = try buttonFrame("mem")
        XCTAssertEqual(statusItems.indicator(atScreenPoint: NSPoint(x: frame.midX, y: frame.midY)), "mem")
        XCTAssertEqual(statusItems.indicator(atScreenPoint: NSPoint(x: frame.midX, y: frame.maxY)), "mem", "the top edge counts")
    }

    func testTheClickThatDismissedDoesNotReopen() throws {
        let first = try open("cpu")
        first.performClose(nil)

        popovers.activate(indicator: "cpu")
        XCTAssertFalse(popovers.isOpen)
        XCTAssertNil(popovers.shownPopover)
    }

    func testDidCloseAloneEndsTheSession() throws {
        let first = try open("cpu")

        popovers.popoverDidClose(Notification(name: NSPopover.didCloseNotification, object: first))
        XCTAssertFalse(popovers.isOpen)
        XCTAssertNil(popovers.shownPopover)
        XCTAssertEqual(visibility, [true, false])
        // The notice was made up, so the popover is still on screen.
        first.animates = false
        first.close()
    }

    func testAHeightChangeWhileOpenKeepsTheTransition() throws {
        let first = try open("cpu")
        let content = try XCTUnwrap(factory.made.last)

        content.preferredContentSize = NSSize(width: PopoverLayout.width, height: 200)
        XCTAssertEqual(first.contentSize.height, 200)
        XCTAssertTrue(first.animates)
    }

    func testAClosingPopoverKeepsItsSize() throws {
        let first = try open("cpu")
        let content = try XCTUnwrap(factory.made.last)
        popovers.activate(indicator: "cpu")

        content.preferredContentSize = NSSize(width: PopoverLayout.width, height: 200)
        XCTAssertEqual(first.contentSize.height, 96)
    }

    // The chart tests activate the item or ask the popover to close (`performClose`), with a chart that has no window.
    // How macOS delivers a real click, with the real chart as a child window of the popover, is not covered here: it
    // is checked by hand (specs/archived/popup-open-transition/validation/macos.md, rows 7, 8 and 10).
    func testASecondClickWithAChartShownClosesThePopoverAndTheChart() throws {
        let chart = attachChart()
        _ = try open("cpu")
        try showChart(chart)

        popovers.activate(indicator: "cpu")
        XCTAssertFalse(popovers.isOpen)
        XCTAssertNil(popovers.shownPopover)
        XCTAssertFalse(chart.isShown, "the chart goes with the popover")
    }

    func testACloseRequestWithAChartShownClosesThePopoverAndTheChart() throws {
        let chart = attachChart()
        let first = try open("cpu")
        try showChart(chart)
        chart.frameOnScreen = CGRect(x: 700, y: 500, width: 316, height: 240)

        first.performClose(nil)
        XCTAssertFalse(popovers.isOpen)
        XCTAssertFalse(chart.isShown, "the chart goes with the popover")
    }

    func testACloseRequestWithThePointerOnTheChartKeepsThePopoverOpen() throws {
        let chart = attachChart()
        let first = try open("cpu")
        try showChart(chart)
        chart.frameOnScreen = CGRect(x: 700, y: 500, width: 316, height: 240)
        // The pointer is on the chart, so the click does not close the popover (risk R1).
        popovers.pointerLocation = { NSPoint(x: 800, y: 600) }

        first.performClose(nil)
        XCTAssertTrue(popovers.isOpen)
        XCTAssertTrue(chart.isShown)
        XCTAssertTrue(popovers.shownPopover === first)

        // The control: off the chart, the same request closes both.
        popovers.pointerLocation = { NSPoint(x: -100_000, y: -100_000) }
        first.performClose(nil)
        XCTAssertFalse(popovers.isOpen)
        XCTAssertFalse(chart.isShown)
    }
}
