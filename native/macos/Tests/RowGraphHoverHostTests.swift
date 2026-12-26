import AppKit
import XCTest

// Tests of the controller side of the floating row chart (plan T049 and T050): the hover host that drives the
// chart window from the events of the rows, the one-shot close timer, the key order, the release on popover close
// and the click rule of risk R1. The chart window and the timer are fakes, so no window server is needed. The
// pointer on a real row and the real click in the chart window are checked by hand. The fakes come from PanelsTests.swift.

private final class FakePresenter: RowGraphPresenting {
    private(set) var isShown = false
    var frameOnScreen = CGRect.zero
    private(set) var shows = 0
    private(set) var moves = 0
    private(set) var hides = 0
    private(set) var valueTexts: [String] = []
    private(set) var refreshes = 0
    private(set) var lastRowFrame = CGRect.zero
    /// What the window would have spoken to VoiceOver, in order.
    private(set) var announcements: [String] = []
    var ownedWindow: NSWindow?

    // Like the real window, the fake opens the model it is given and closes the one it replaces.
    private var shownModel: RowGraphModel?

    func show(model: RowGraphModel, valueText: String, rowFrame: CGRect) {
        isShown = true
        shows += 1
        lastRowFrame = rowFrame
        valueTexts.append(valueText)
        adopt(model)
    }

    func move(model: RowGraphModel, valueText: String, rowFrame: CGRect) {
        moves += 1
        lastRowFrame = rowFrame
        valueTexts.append(valueText)
        adopt(model)
    }

    private func adopt(_ model: RowGraphModel) {
        if let old = shownModel, old !== model { old.close() }
        shownModel = model
        model.open()
    }

    func announce(_ text: String) { announcements.append(text) }

    func updateValueText(_ text: String) { valueTexts.append(text) }
    func refresh(nowMs: UInt64) { refreshes += 1 }

    func hide() {
        if isShown { hides += 1 }
        isShown = false
        shownModel?.close()
        shownModel = nil
    }

    func owns(_ window: NSWindow?) -> Bool { window != nil && window === ownedWindow }
}

private final class FakeTimer: RowGraphTimer {
    private(set) var schedules: [Int] = []
    private(set) var cancels = 0
    private(set) var pending: (() -> Void)?

    var isArmed: Bool { pending != nil }

    func schedule(afterMs milliseconds: Int, action: @escaping () -> Void) {
        schedules.append(milliseconds)
        pending = action
    }

    func cancel() {
        if pending != nil { cancels += 1 }
        pending = nil
    }

    /// Fires the pending timer, as the main queue would.
    func fire() {
        let action = pending
        pending = nil
        action?()
    }
}

final class RowGraphHoverHostTests: XCTestCase {
    private var now = 10_000
    private var panelRange = PanelRange.hour1
    private var infos: [String: RowGraphRowInfo] = [:]
    private var presenter = FakePresenter()
    private var timer = FakeTimer()
    private var presenterCount = 0
    private var host: RowGraphHoverHost!
    private var rangeMemory = RowGraphRangeMemory()

    private let history = RowHistory(unit: 1, series: [RowHistorySeries(key: "cpu.user", role: nil)])
    private let rowA = CGRect(x: 1_092, y: 600, width: 316, height: 16)
    private let rowB = CGRect(x: 1_092, y: 560, width: 316, height: 16)

    private func texts() -> PanelTexts {
        let bundle = Bundle(for: RowGraphHoverHostTests.self)
        return PanelTexts(
            strings: PanelStrings(language: .enUS, bundle: bundle),
            localization: Localization(language: .enUS, bundle: bundle)
        )
    }

    private func info(_ id: String, value: String = "16%", title: String? = nil, history: RowHistory? = nil) -> RowGraphRowInfo {
        RowGraphRowInfo(id: id, title: title ?? id, valueText: value, history: history ?? self.history, colorSlot: 0, rate: .automatic)
    }

    private func makeHost(
        panelRange: @escaping () -> PanelRange,
        source: PanelDataSource? = nil,
        rangeMemory: RowGraphRangeMemory? = nil
    ) -> RowGraphHoverHost {
        RowGraphHoverHost(
            resolver: { [unowned self] id in infos[id] },
            panelRange: panelRange,
            source: source ?? FakePanelSource(details: PanelSamples.details(PanelSamples.cpu)),
            texts: texts(),
            clock: { [unowned self] in now },
            timer: timer,
            presenterFactory: { [unowned self] _ in
                presenterCount += 1
                return presenter
            },
            rangeMemory: rangeMemory ?? self.rangeMemory
        )
    }

    override func setUp() {
        super.setUp()
        now = 10_000
        panelRange = .hour1
        infos = ["cpu.user": info("cpu.user"), "cpu.system": info("cpu.system", value: "37%")]
        presenter = FakePresenter()
        timer = FakeTimer()
        presenterCount = 0
        rangeMemory = RowGraphRangeMemory()
        host = makeHost(panelRange: { [unowned self] in panelRange })
    }

    // MARK: Hover

    func testHoveringARowWithHistoryOpensTheChartOnThePanelRange() {
        panelRange = .hours12
        host.rowHovered("cpu.user", frame: rowA, entered: true)
        XCTAssertTrue(presenter.isShown)
        XCTAssertEqual(presenter.shows, 1)
        XCTAssertEqual(presenter.lastRowFrame, rowA)
        XCTAssertEqual(host.model?.range, .hours12)
        XCTAssertEqual(host.model?.title, "cpu.user")
        XCTAssertEqual(host.activeRow, "cpu.user")
        XCTAssertFalse(timer.isArmed, "no timer while the chart is open")
    }

    func testARowWithoutHistoryNeverOpensAChart() {
        host.rowHovered("cpu.uptime", frame: rowA, entered: true)
        host.rowFocused("cpu.uptime", frame: rowA, entered: true)
        XCTAssertFalse(presenter.isShown)
        XCTAssertEqual(presenterCount, 0, "the chart window is not even made")
        XCTAssertNil(host.model)
        XCTAssertNil(host.activeRow)
        XCTAssertTrue(timer.schedules.isEmpty)
    }

    func testLeavingRowAndChartClosesAfterTheDelayNotBefore() {
        host.rowHovered("cpu.user", frame: rowA, entered: true)
        now += 50
        host.rowHovered("cpu.user", frame: .zero, entered: false)
        XCTAssertEqual(timer.schedules, [RowGraphHover.closeDelayMs])
        XCTAssertTrue(presenter.isShown, "still shown before the deadline")

        // The timer fires 1 ms early: the rules keep the chart and the timer is armed again for the rest.
        now += RowGraphHover.closeDelayMs - 1
        timer.fire()
        XCTAssertTrue(presenter.isShown)
        XCTAssertEqual(timer.schedules, [RowGraphHover.closeDelayMs, 1])

        // A firing at the deadline closes it and leaves no timer behind.
        now += 1
        timer.fire()
        XCTAssertFalse(presenter.isShown)
        XCTAssertNil(host.activeRow)
        XCTAssertFalse(timer.isArmed)
    }

    func testReenteringTheRowBeforeTheDeadlineKeepsTheChartAndCancelsTheTimer() {
        host.rowHovered("cpu.user", frame: rowA, entered: true)
        host.rowHovered("cpu.user", frame: .zero, entered: false)
        XCTAssertTrue(timer.isArmed)
        now += 100
        host.rowHovered("cpu.user", frame: rowA, entered: true)
        XCTAssertFalse(timer.isArmed)
        XCTAssertTrue(presenter.isShown)
        XCTAssertEqual(presenter.shows, 1, "the same row does not open twice")
        XCTAssertEqual(presenter.moves, 0)
    }

    func testThePointerOnTheChartKeepsItOpen() {
        host.rowHovered("cpu.user", frame: rowA, entered: true)
        host.rowHovered("cpu.user", frame: .zero, entered: false)
        host.chartPointer(entered: true)
        XCTAssertFalse(timer.isArmed)
        now += 1_000
        XCTAssertTrue(presenter.isShown)
        host.chartPointer(entered: false)
        XCTAssertTrue(timer.isArmed)
        XCTAssertEqual(timer.schedules.last, RowGraphHover.closeDelayMs)
    }

    func testOneChartAtATime() {
        host.rowHovered("cpu.user", frame: rowA, entered: true)
        host.rowHovered("cpu.user", frame: .zero, entered: false)
        host.rowHovered("cpu.system", frame: rowB, entered: true)
        XCTAssertEqual(presenter.shows, 1)
        XCTAssertEqual(presenter.moves, 1, "the same window moves to the other row")
        XCTAssertEqual(presenter.lastRowFrame, rowB)
        XCTAssertEqual(host.model?.title, "cpu.system")
        XCTAssertEqual(host.activeRow, "cpu.system")
        XCTAssertFalse(timer.isArmed)
        // A late leave of the first row changes nothing.
        host.rowHovered("cpu.user", frame: .zero, entered: false)
        XCTAssertFalse(timer.isArmed)
        XCTAssertTrue(presenter.isShown)
    }

    func testWithoutAPickEachOpenStartsOnThePanelsCurrentRange() {
        host.rowHovered("cpu.user", frame: rowA, entered: true)
        XCTAssertEqual(host.model?.range, .hour1)
        panelRange = .days7
        host.rowHovered("cpu.system", frame: rowB, entered: true)
        XCTAssertEqual(host.model?.range, .days7, "nothing was picked: another row starts on the panel's range")
        XCTAssertNil(rangeMemory.range)
    }

    func testAPickedRangeSurvivesClosingAndReopeningAndOtherRows() {
        host.rowFocused("cpu.user", frame: rowA, entered: true)
        XCTAssertTrue(presenter.isShown)
        host.model?.select(range: .hours6)
        XCTAssertEqual(rangeMemory.range, .hours6)
        // The pointer leaves and comes back: the chart opens on the pick, not on the panel's hour.
        host.rowFocused("cpu.user", frame: .zero, entered: false)
        XCTAssertFalse(presenter.isShown)
        host.rowHovered("cpu.user", frame: rowA, entered: true)
        XCTAssertEqual(host.model?.range, .hours6)
        // Another row opens on it too, although the panel itself stays on 1 hour.
        host.rowHovered("cpu.system", frame: rowB, entered: true)
        XCTAssertEqual(host.model?.range, .hours6)
        XCTAssertEqual(panelRange, .hour1)
    }

    func testAKeyStepIsRememberedToo() {
        host.rowFocused("cpu.user", frame: rowA, entered: true)
        XCTAssertTrue(host.handleKey(.right))
        XCTAssertEqual(rangeMemory.range, .hours6)
        host.rowFocused("cpu.user", frame: .zero, entered: false)
        panelRange = .days7
        host.rowFocused("cpu.system", frame: rowB, entered: true)
        XCTAssertEqual(host.model?.range, .hours6)
    }

    func testTheRememberedRangeIsTheOneTheChartQueriesAndHighlights() throws {
        let source = FakePanelSource(details: PanelSamples.details(PanelSamples.cpu), history: HistoryResult(
            bars: 60, startWallMs: 1_765_000_000_000, stepMs: 60_000,
            series: [HistorySeries(average: Array(repeating: 1, count: 60), maximum: Array(repeating: 2, count: 60), periodPeak: 2, periodMin: 1, periodAvg: 1)]
        ))
        let wired = makeHost(panelRange: { [unowned self] in panelRange }, source: source)
        wired.rowHovered("cpu.user", frame: rowA, entered: true)
        wired.model?.select(range: .hours6)
        wired.rowHovered("cpu.user", frame: .zero, entered: false)
        now += RowGraphHover.closeDelayMs
        timer.fire()
        XCTAssertFalse(presenter.isShown, "the chart closed")
        wired.rowHovered("cpu.user", frame: rowA, entered: true)
        let model = try XCTUnwrap(wired.model)
        // The buttons highlight the model's range (the card reads `range` from the model).
        XCTAssertEqual(model.range, .hours6)
        XCTAssertEqual(source.historyRequests.last?.range, 21_600, "the history query uses the remembered range")
    }

    // MARK: Popover close

    func testPopoverCloseHidesTheChartCancelsTheTimerAndReleasesTheWindow() {
        host.rowHovered("cpu.user", frame: rowA, entered: true)
        host.rowHovered("cpu.user", frame: .zero, entered: false)
        XCTAssertTrue(timer.isArmed)
        host.popoverClosed()
        XCTAssertFalse(presenter.isShown)
        XCTAssertFalse(timer.isArmed)
        XCTAssertNil(host.model)
        XCTAssertNil(host.activeRow)
        XCTAssertEqual(presenterCount, 1)
        // The next hover builds a new window: the old one was released.
        host.rowHovered("cpu.user", frame: rowA, entered: true)
        XCTAssertEqual(presenterCount, 2)
    }

    func testAClosingPopoverOpensNoChartAgain() {
        host.rowHovered("cpu.user", frame: rowA, entered: true)
        host.popoverClosing()
        XCTAssertFalse(presenter.isShown)

        host.rowHovered("cpu.system", frame: rowA, entered: true)
        host.rowFocused("cpu.user", frame: rowA, entered: true)
        XCTAssertFalse(presenter.isShown)
        XCTAssertEqual(presenterCount, 1)
        XCTAssertNil(host.model)
    }

    func testTheWindowIsMadeOnlyOnTheFirstHover() {
        XCTAssertEqual(presenterCount, 0)
        host.rowHovered("cpu.user", frame: rowA, entered: true)
        host.rowHovered("cpu.user", frame: .zero, entered: false)
        now += 300
        timer.fire()
        host.rowHovered("cpu.user", frame: rowA, entered: true)
        XCTAssertEqual(presenterCount, 1, "kept while the popover is open")
    }

    // MARK: Keys

    func testEscClosesTheChartFirstAndASecondEscPassesThrough() {
        host.rowHovered("cpu.user", frame: rowA, entered: true)
        XCTAssertTrue(host.handleKey(.escape), "the first Esc is consumed by the chart")
        XCTAssertFalse(presenter.isShown)
        XCTAssertFalse(host.handleKey(.escape), "the second Esc is for the popover")
    }

    func testEscWithNoChartPassesThrough() {
        XCTAssertFalse(host.handleKey(.escape))
    }

    func testLeftAndRightStepTheChartRangeOnlyForAFocusedRow() {
        host.rowFocused("cpu.user", frame: rowA, entered: true)
        XCTAssertTrue(host.handleKey(.right))
        XCTAssertEqual(host.model?.range, .hours6)
        XCTAssertTrue(host.handleKey(.right))
        XCTAssertEqual(host.model?.range, .hours12)
        XCTAssertTrue(host.handleKey(.left))
        XCTAssertEqual(host.model?.range, .hours6)
        // Blurring the row (the pointer is not on it) closes the chart and frees the keys.
        host.rowFocused("cpu.user", frame: .zero, entered: false)
        XCTAssertFalse(presenter.isShown)
        XCTAssertFalse(host.handleKey(.right))
    }

    func testStepsStartFromTheRangeTheChartShowsAfterAClickOnItsButtons() {
        host.rowFocused("cpu.user", frame: rowA, entered: true)
        host.model?.select(range: .hours24)
        XCTAssertTrue(host.handleKey(.left))
        XCTAssertEqual(host.model?.range, .hours12)
    }

    func testTheChartRangeNeverWritesBackToThePanel() {
        // The host reads the range of a real panel model that remembers 12 hours. Every way of moving the chart's
        // range is exercised; the panel's range, its memory and its history must not move, so a write-back of any
        // kind fails this test.
        let memory = PanelRangeMemory()
        memory.remember(.hours12, for: "cpu")
        let panelSource = FakePanelSource(details: PanelSamples.details(PanelSamples.cpu))
        let panel = PanelModel(module: "cpu", source: panelSource, memory: memory)
        let wired = makeHost(panelRange: { panel.range })

        wired.rowFocused("cpu.user", frame: rowA, entered: true)
        XCTAssertEqual(wired.model?.range, .hours12, "the chart starts on the panel's range")
        XCTAssertTrue(wired.handleKey(.right))
        XCTAssertEqual(wired.model?.range, .hours24)
        wired.model?.select(range: .days7)
        XCTAssertEqual(wired.model?.range, .days7)
        wired.model?.selectRange(.hours6)
        XCTAssertEqual(wired.model?.range, .hours6)
        XCTAssertTrue(wired.handleKey(.left), "a step from the range the chart shows")
        XCTAssertEqual(wired.model?.range, .hour1)

        XCTAssertEqual(panel.range, .hours12, "the panel keeps its range")
        XCTAssertEqual(memory.range(for: "cpu"), .hours12, "nothing is remembered for the module")
        XCTAssertEqual(panelSource.historyRequests.count, 0, "the panel's history is not asked")
        XCTAssertEqual(panelSource.detailsCalls, 0)
        XCTAssertEqual(rangeMemory.range, .hour1, "the floating pick is kept in its own memory")
    }

    // MARK: Announcement (T011)

    func testOpeningTheChartAnnouncesTheSummary() throws {
        host.rowFocused("cpu.user", frame: rowA, entered: true)
        let model = try XCTUnwrap(host.model)
        XCTAssertEqual(presenter.announcements.count, 1)
        XCTAssertEqual(presenter.announcements.first, model.accessibilitySummary(texts: texts()))
        let spoken = presenter.announcements.first ?? ""
        XCTAssertTrue(spoken.contains("cpu.user"), spoken)
        XCTAssertTrue(spoken.contains("1 hour"), spoken)
        XCTAssertTrue(spoken.contains("peak"), "the figures are in the sentence: \(spoken)")
    }

    func testChangingTheRangeAnnouncesTheNewSummary() {
        host.rowFocused("cpu.user", frame: rowA, entered: true)
        XCTAssertTrue(host.handleKey(.right))
        XCTAssertEqual(presenter.announcements.count, 2)
        XCTAssertTrue(presenter.announcements[1].contains("6 hours"), presenter.announcements[1])
        // The chart's own buttons count too.
        host.model?.selectRange(.hours12)
        XCTAssertEqual(presenter.announcements.count, 3)
        XCTAssertTrue(presenter.announcements[2].contains("12 hours"), presenter.announcements[2])
        // A step that changes nothing (the same range) says nothing.
        host.model?.select(range: .hours12)
        XCTAssertEqual(presenter.announcements.count, 3)
    }

    func testMovingTheChartToAnotherRowAnnouncesIt() {
        host.rowHovered("cpu.user", frame: rowA, entered: true)
        host.rowHovered("cpu.system", frame: rowB, entered: true)
        XCTAssertEqual(presenter.announcements.count, 2)
        XCTAssertTrue(presenter.announcements[1].contains("cpu.system"), presenter.announcements[1])
    }

    func testNothingIsAnnouncedWithoutAChart() {
        host.rowHovered("cpu.uptime", frame: rowA, entered: true)
        XCTAssertTrue(presenter.announcements.isEmpty)
        host.rowHovered("cpu.user", frame: rowA, entered: true)
        let closing = host.model
        host.handleKey(.escape)
        let spoken = presenter.announcements.count
        closing?.selectRange(.hours6)
        XCTAssertEqual(presenter.announcements.count, spoken, "a closed chart is silent")
    }

    // MARK: Refresh

    func testARefreshFollowsTheValueAndAsksForHistory() {
        host.rowHovered("cpu.user", frame: rowA, entered: true)
        infos["cpu.user"] = info("cpu.user", value: "20%")
        host.panelRefreshed()
        XCTAssertEqual(presenter.valueTexts.last, "20%")
        XCTAssertEqual(presenter.refreshes, 1)
    }

    func testARefreshThatOnlyChangesTheValueKeepsTheSameChart() {
        host.rowHovered("cpu.user", frame: rowA, entered: true)
        let opened = host.model
        infos["cpu.user"] = info("cpu.user", value: "21%")
        host.panelRefreshed()
        XCTAssertTrue(host.model === opened)
        XCTAssertEqual(presenter.moves, 0)
        XCTAssertEqual(presenter.shows, 1)
    }

    /// `zone_<n>` and `fan_<n>` are numbered after sorting by value, so the same id can come to mean another row.
    func testARowThatChangesMeaningReopensTheChartOnTheNewSeries() {
        let zoneA = RowHistory(unit: 4, series: [RowHistorySeries(key: "tmp.zone.a", role: nil)])
        let zoneB = RowHistory(unit: 4, series: [RowHistorySeries(key: "tmp.zone.b", role: nil)])
        infos["tmp.zone_0"] = info("tmp.zone_0", value: "70\u{00B0}", title: "Zone A", history: zoneA)
        host.rowFocused("tmp.zone_0", frame: rowA, entered: true)
        host.model?.selectRange(.hours6)
        let before = host.model

        // On the next refresh the zones swapped rank: the same id resolves to the other zone.
        infos["tmp.zone_0"] = info("tmp.zone_0", value: "72\u{00B0}", title: "Zone B", history: zoneB)
        host.panelRefreshed()
        XCTAssertFalse(host.model === before, "a new model is made")
        XCTAssertEqual(host.model?.title, "Zone B")
        XCTAssertEqual(host.model?.rowHistory.series.map(\.key), ["tmp.zone.b"])
        XCTAssertEqual(host.model?.range, .hours6, "the range the chart had is kept")
        XCTAssertEqual(presenter.moves, 1, "the same window is reused")
        XCTAssertEqual(presenter.lastRowFrame, rowA, "on the same row")
        XCTAssertTrue(presenter.isShown)
        XCTAssertEqual(presenter.valueTexts.last, "72\u{00B0}")
        XCTAssertFalse(before?.isOpen ?? true, "the old model is closed")

        // The same series under another title is also another row.
        infos["tmp.zone_0"] = info("tmp.zone_0", value: "72\u{00B0}", title: "Zone C", history: zoneB)
        host.panelRefreshed()
        XCTAssertEqual(host.model?.title, "Zone C")
        XCTAssertEqual(presenter.moves, 2)
    }

    func testARefreshIsFreeWhileNoChartIsShown() {
        host.panelRefreshed()
        XCTAssertEqual(presenter.refreshes, 0)
        XCTAssertEqual(presenterCount, 0)
    }

    func testARowThatLostItsHistoryClosesTheChartOnRefresh() {
        host.rowHovered("cpu.user", frame: rowA, entered: true)
        infos["cpu.user"] = nil
        host.panelRefreshed()
        XCTAssertFalse(presenter.isShown)
        XCTAssertNil(host.model)
        XCTAssertNil(host.activeRow)
    }

    // MARK: Click rule (risk R1)

    func testShouldCloseForClickTruthTable() {
        XCTAssertTrue(RowGraphHoverHost.shouldCloseForClick(chartShown: false, eventInsideChart: false))
        XCTAssertTrue(RowGraphHoverHost.shouldCloseForClick(chartShown: false, eventInsideChart: true))
        XCTAssertTrue(RowGraphHoverHost.shouldCloseForClick(chartShown: true, eventInsideChart: false))
        XCTAssertFalse(RowGraphHoverHost.shouldCloseForClick(chartShown: true, eventInsideChart: true))
    }

    func testAClickInTheChartWindowKeepsThePopoverOpen() {
        let window = NSWindow(contentRect: .zero, styleMask: [.borderless], backing: .buffered, defer: true)
        presenter.ownedWindow = window
        presenter.frameOnScreen = CGRect(x: 700, y: 500, width: 316, height: 240)
        host.rowHovered("cpu.user", frame: rowA, entered: true)

        XCTAssertFalse(host.shouldClosePopover(eventWindow: window, mouseOnScreen: CGPoint(x: 10, y: 10)), "the event belongs to the chart window")
        XCTAssertFalse(host.shouldClosePopover(eventWindow: nil, mouseOnScreen: CGPoint(x: 800, y: 600)), "the pointer is inside the chart frame")
        XCTAssertTrue(host.shouldClosePopover(eventWindow: nil, mouseOnScreen: CGPoint(x: 10, y: 10)), "a click elsewhere closes it")
    }

    func testAnyClickClosesThePopoverWhileNoChartIsShown() {
        presenter.frameOnScreen = CGRect(x: 700, y: 500, width: 316, height: 240)
        XCTAssertTrue(host.shouldClosePopover(eventWindow: nil, mouseOnScreen: CGPoint(x: 800, y: 600)))
        host.rowHovered("cpu.user", frame: rowA, entered: true)
        host.popoverClosed()
        XCTAssertTrue(host.shouldClosePopover(eventWindow: nil, mouseOnScreen: CGPoint(x: 800, y: 600)))
    }

    // MARK: Rows of the panel

    private func cpuDetailsWithHistory() -> PanelDetails {
        PanelSamples.details("""
        {"module":"cpu","hero":{"value":53.0,"unit":1,"text":"53%","state":0},"subtitle":[],
         "numbers":[{"key":"user","text":"16%","history":{"unit":1,"series":[{"key":"cpu.user"}]}},
                    {"key":"frequency","text":"3,2 GHz","history":{"unit":5,"series":[{"key":"cpu.freq.p","role":1},{"key":"cpu.freq.e","role":2}]}},
                    {"key":"uptime","text":"2 d 4 h"}],
         "processes":[{"name":"Xcode","value":22.5,"text":"22,5%"}]}
        """)
    }

    func testOnlyRowsWithHistoryCarryAChart() {
        let rows = texts().numberRows(module: "cpu", details: cpuDetailsWithHistory(), disk: nil)
        XCTAssertEqual(rows.map(\.graphID), ["cpu.user", "cpu.frequency", nil])
        XCTAssertEqual(rows.map(\.hasGraph), [true, true, false])
    }

    func testRowsWithoutHistoryAreUnchanged() {
        let details = PanelSamples.details(PanelSamples.cpu)
        let rows = texts().numberRows(module: "cpu", details: details, disk: nil)
        XCTAssertTrue(rows.allSatisfy { !$0.hasGraph && $0.graphID == nil && $0.history == nil })
    }

    func testTheResolverFindsARowByIdAndNeverAProcess() {
        let details = cpuDetailsWithHistory()
        let found = RowGraphRows.info(for: "cpu.frequency", module: "cpu", details: details, disk: nil, texts: texts(), panelColorSlot: 3, networkRate: .bitsPerSecond)
        XCTAssertEqual(found?.valueText, "3,2 GHz")
        XCTAssertEqual(found?.history.series.count, 2)
        XCTAssertEqual(found?.colorSlot, 3)
        XCTAssertNil(RowGraphRows.info(for: "cpu.uptime", module: "cpu", details: details, disk: nil, texts: texts(), panelColorSlot: 0, networkRate: .bitsPerSecond))
        XCTAssertNil(RowGraphRows.info(for: "cpu.Xcode", module: "cpu", details: details, disk: nil, texts: texts(), panelColorSlot: 0, networkRate: .bitsPerSecond))
    }

    func testTheResolverFindsAGpuFieldAndADiskUsedRow() {
        let gpuJSON = """
        {"module":"gpu","hero":{"value":10.0,"unit":1,"text":"10%","state":0},"subtitle":[],"numbers":[],"processes":[],
         "gpus":[{"slot":1,"name":"Apple GPU","kind":"integrated","usage":10.0,"usage_text":"10%","clock_text":"1,2 GHz",
                  "history_clock":{"unit":5,"series":[{"key":"gpu.1.clock"}]}}]}
        """
        let gpu = RowGraphRows.info(for: "gpu1.clock", module: "gpu", details: PanelSamples.details(gpuJSON), disk: nil, texts: texts(), panelColorSlot: 0, networkRate: .bitsPerSecond)
        XCTAssertEqual(gpu?.valueText, "1,2 GHz")
        XCTAssertEqual(gpu?.history.unit, 5)
        XCTAssertNil(RowGraphRows.info(for: "gpu1.power", module: "gpu", details: PanelSamples.details(gpuJSON), disk: nil, texts: texts(), panelColorSlot: 0, networkRate: .bitsPerSecond))

        let diskJSON = """
        {"module":"disk","hero":{"value":63.0,"unit":1,"text":"63%","state":0},"subtitle":[],"numbers":[],"processes":[],
         "disks":[{"id":"d2","label":"Backup","volume_id":"d2","used_pct":93.0,"state":2,
                   "history_used":{"unit":1,"series":[{"key":"disk.d2.used"}]}}]}
        """
        let disk = RowGraphRows.info(for: "disk.d2.used", module: "disk", details: PanelSamples.details(diskJSON), disk: nil, texts: texts(), panelColorSlot: 4, networkRate: .bitsPerSecond)
        XCTAssertEqual(disk?.title, "Backup")
        XCTAssertEqual(disk?.valueText, "93%")
    }
}
