import XCTest

final class StatusItemsTests: XCTestCase {
    private let strings = Localization(language: .ptBR, bundle: Bundle(for: StatusItemsTests.self))
    private let english = Localization(language: .enUS, bundle: Bundle(for: StatusItemsTests.self))

    private func slot(_ indicator: String, label: String = "CPU", number: Int = 0) -> LayoutSlot {
        LayoutSlot(slot: number, indicator: indicator, label: label, style: "text", module: "cpu", gpuSlot: nil, alertColor: true)
    }

    private func reading(state: ReadingState = .normal, tray: String = "53", long: String = "53%", letter: Character? = nil, reason: UInt8 = 0) -> Reading {
        Reading(slot: 0, state: state, unit: .percent, changed: true, unitLetter: letter, reasonCode: reason, value: 53, level: 0.53, columns: [0, 0, 0, 0, 0], trayText: tray, longText: long)
    }

    // MARK: Item under a point

    func testNoItemIsUnderAPointWithoutItemsOrFarFromTheMenuBar() {
        let controller = StatusItemController(localization: english)
        defer { controller.removeAll() }
        XCTAssertNil(controller.indicator(atScreenPoint: NSPoint(x: -100_000, y: -100_000)))
        controller.apply(layout: Layout(layoutRevision: 1, slots: [slot("cpu")]))
        XCTAssertNil(controller.indicator(atScreenPoint: NSPoint(x: -100_000, y: -100_000)))
    }

    // MARK: Chart history

    private final class LevelSpy: StatusItemPresenter {
        /// The levels of each presentation, oldest first. A presentation without a chart records none.
        var levels: [[Float]] = []
        /// The slot number of each presentation, in the same order as `levels`.
        var slots: [Int] = []
        func present(content: StatusItemContent, slot: LayoutSlot, reading: Reading?, on button: NSStatusBarButton) {
            slots.append(slot.slot)
            levels.append([])
        }
        func present(content: StatusItemContent, slot: LayoutSlot, reading: Reading?, levels: [Float], on button: NSStatusBarButton) {
            slots.append(slot.slot)
            self.levels.append(levels)
        }
    }

    /// A chart item keeps a bounded history of its levels and draws again every tick; a text item keeps none.
    func testAChartItemKeepsABoundedLevelHistoryAndAnItemInTextStyleKeepsNone() {
        let spy = LevelSpy()
        let controller = StatusItemController(localization: english, presenter: spy)
        defer { controller.removeAll() }
        let chart = LayoutSlot(slot: 0, indicator: "cpu", label: "CPU", style: "chart", module: "cpu", gpuSlot: nil, alertColor: true)
        let text = LayoutSlot(slot: 1, indicator: "mem", label: "MEM", style: "text", module: "mem", gpuSlot: nil, alertColor: true)
        controller.apply(layout: Layout(layoutRevision: 1, slots: [chart, text]))
        spy.levels.removeAll()
        spy.slots.removeAll()
        func frame(_ level: Float, changed: Bool) -> Frame {
            func make(_ slot: Int) -> Reading {
                Reading(slot: slot, state: .normal, unit: .percent, changed: changed, unitLetter: nil, reasonCode: 0, value: 0, level: level, columns: [0.1, 0.2, 0.3, 0.4, 0.5], trayText: "5", longText: "5%")
            }
            return Frame(revision: 1, layoutRevision: 1, flags: [], readings: [make(0), make(1)])
        }
        controller.apply(frame: frame(0.5, changed: true))
        XCTAssertEqual(spy.levels.first(where: { !$0.isEmpty }), [0.1, 0.2, 0.3, 0.4, 0.5], "the first reading seeds the history with its five samples")
        for step in 0..<100 { controller.apply(frame: frame(Float(step % 10) / 10, changed: false)) }
        let last = spy.levels.last ?? []
        XCTAssertEqual(last.count, MenuBarItemSpec.chartSamples, "the history never grows past the chart")
        XCTAssertGreaterThan(spy.levels.count, 50, "the chart draws again each tick even when the text did not change")
        let chartPresentations = spy.slots.indices.filter { spy.slots[$0] == 0 }
        XCTAssertEqual(chartPresentations.count, 101, "the chart slot presents on the first frame and on each of the hundred after it")
        XCTAssertTrue(chartPresentations.allSatisfy { !spy.levels[$0].isEmpty }, "the chart slot presents its levels every time")
        let textPresentations = spy.slots.indices.filter { spy.slots[$0] == 1 }
        XCTAssertEqual(textPresentations.count, 1, "the text slot presents once, on its first frame, and not again while its text is unchanged")
        XCTAssertTrue(textPresentations.allSatisfy { spy.levels[$0].isEmpty }, "the item in text style presents no levels")
    }

    /// A disk chart draws on every tick, even when its reading did not change: its rates come from the core history at each draw.
    func testADiskChartDrawsOnEveryTickEvenWhenItsReadingDidNotChange() {
        let spy = LevelSpy()
        let controller = StatusItemController(localization: english, presenter: spy)
        defer { controller.removeAll() }
        let disk = LayoutSlot(slot: 0, indicator: "disk:0", label: "SSD", style: "chart", module: "disk", gpuSlot: nil, alertColor: true)
        controller.apply(layout: Layout(layoutRevision: 1, slots: [disk]))
        func frame(changed: Bool) -> Frame {
            let reading = Reading(slot: 0, state: .normal, unit: .bytesPerSecond, changed: changed, unitLetter: "K", reasonCode: 0, value: 0,
                                  level: 0, columns: [0, 0, 0, 0, 0], trayText: "3", longText: "3 KiB/s")
            return Frame(revision: 1, layoutRevision: 1, flags: [], readings: [reading])
        }
        controller.apply(frame: frame(changed: true))
        spy.slots.removeAll()
        controller.apply(frame: frame(changed: false))
        controller.apply(frame: frame(changed: false))
        XCTAssertEqual(spy.slots, [0, 0], "the disk chart presents once per frame, though its text did not change")
    }

    // MARK: Item length

    /// An item with an image is as long as the image plus the inset of its button, and follows a new image width. An item without
    /// an image (the title presenter) keeps the variable length.
    func testAnItemWithAnImageIsAsLongAsTheImagePlusTheButtonInset() throws {
        let renderer = MenuBarRenderer()
        let controller = StatusItemController(localization: english, presenter: renderer)
        defer { controller.removeAll() }
        let chart = LayoutSlot(slot: 0, indicator: "cpu", label: "CPU", style: "chart", module: "cpu", gpuSlot: nil, alertColor: true)
        controller.apply(layout: Layout(layoutRevision: 1, slots: [chart]))
        controller.apply(frame: Frame(revision: 1, layoutRevision: 1, flags: [], readings: [reading(state: .normal)]))
        let button = try XCTUnwrap(controller.button(forIndicator: "cpu"))
        let width = try XCTUnwrap(renderer.shownWidth(of: button))
        let length = try XCTUnwrap(controller.length(forIndicator: "cpu"))
        XCTAssertNotEqual(length, NSStatusItem.variableLength)
        let itemLength = try XCTUnwrap(renderer.itemLength(of: button))
        XCTAssertEqual(length, itemLength, accuracy: 0.01, "the length is the length the renderer gives")
        let inset = length - width
        XCTAssertGreaterThanOrEqual(inset, 0)

        let wide = LayoutSlot(slot: 0, indicator: "cpu", label: "PROCESSOR", style: "chart", module: "cpu", gpuSlot: nil, alertColor: true)
        controller.apply(layout: Layout(layoutRevision: 2, slots: [wide]))
        let widerWidth = try XCTUnwrap(renderer.shownWidth(of: try XCTUnwrap(controller.button(forIndicator: "cpu"))))
        XCTAssertGreaterThan(widerWidth, width, "the longer label widens the image")
        let widerLength = try XCTUnwrap(controller.length(forIndicator: "cpu"))
        XCTAssertEqual(widerLength, widerWidth + inset, accuracy: 0.01, "the length follows the new width with the same inset")

        let plain = StatusItemController(localization: english)
        defer { plain.removeAll() }
        plain.apply(layout: Layout(layoutRevision: 1, slots: [chart]))
        plain.apply(frame: Frame(revision: 1, layoutRevision: 1, flags: [], readings: [reading(state: .normal)]))
        XCTAssertEqual(plain.length(forIndicator: "cpu"), NSStatusItem.variableLength, "a title item keeps the variable length")
    }

    /// The presenter that gives every item a fixed length (`nil` keeps the variable length).
    private final class LengthPresenter: StatusItemPresenter {
        var length: CGFloat?
        func present(content: StatusItemContent, slot: LayoutSlot, reading: Reading?, on button: NSStatusBarButton) {}
        func itemLength(of button: NSStatusBarButton) -> CGFloat? { length }
    }

    /// The length of an item is the length its presenter gives, and it is set only when that length changes.
    func testTheItemLengthIsThePresentersLengthAndIsSetOnlyWhenItChanges() throws {
        let presenter = LengthPresenter()
        presenter.length = 40
        let controller = StatusItemController(localization: english, presenter: presenter)
        defer { controller.removeAll() }
        let chart = LayoutSlot(slot: 0, indicator: "cpu", label: "CPU", style: "chart", module: "cpu", gpuSlot: nil, alertColor: true)
        controller.apply(layout: Layout(layoutRevision: 1, slots: [chart]))
        controller.apply(frame: Frame(revision: 1, layoutRevision: 1, flags: [], readings: [reading(state: .normal)]))
        XCTAssertEqual(controller.length(forIndicator: "cpu"), 40)
        let writes = controller.lengthWriteCount

        controller.apply(frame: Frame(revision: 1, layoutRevision: 1, flags: [], readings: [reading(state: .normal)]))
        XCTAssertEqual(controller.lengthWriteCount, writes, "an unchanged length is not set again")
        XCTAssertEqual(controller.length(forIndicator: "cpu"), 40)

        presenter.length = 52
        controller.apply(frame: Frame(revision: 1, layoutRevision: 1, flags: [], readings: [reading(state: .normal)]))
        XCTAssertEqual(controller.length(forIndicator: "cpu"), 52, "a new length is set")
        XCTAssertEqual(controller.lengthWriteCount, writes + 1, "once")
    }

    // MARK: Text writes

    /// The tooltip and the accessibility label are written only when their text changes, while the chart is presented on every tick.
    func testTheTooltipAndTheLabelAreWrittenOnlyWhenTheirTextChanges() {
        let spy = LevelSpy()
        let controller = StatusItemController(localization: english, presenter: spy)
        defer { controller.removeAll() }
        let chart = LayoutSlot(slot: 0, indicator: "cpu", label: "CPU", style: "chart", module: "cpu", gpuSlot: nil, alertColor: true)
        controller.apply(layout: Layout(layoutRevision: 1, slots: [chart]))
        let pending = controller.labelWriteCount
        func frame(level: Float, changed: Bool, text: String) -> Frame {
            let sample = Reading(slot: 0, state: .normal, unit: .percent, changed: changed, unitLetter: nil, reasonCode: 0, value: 0, level: level,
                                 columns: [0.1, 0.2, 0.3, 0.4, 0.5], trayText: text, longText: "\(text)%")
            return Frame(revision: 1, layoutRevision: 1, flags: [], readings: [sample])
        }
        controller.apply(frame: frame(level: 0.5, changed: true, text: "5"))
        let written = controller.labelWriteCount
        XCTAssertEqual(written, pending + 2, "the first reading writes its tooltip and its label, once each")

        let presented = spy.levels.count
        for step in 0..<10 { controller.apply(frame: frame(level: Float(step) / 10, changed: false, text: "5")) }
        XCTAssertEqual(spy.levels.count, presented + 10, "the chart is presented on every tick")
        XCTAssertEqual(controller.labelWriteCount, written, "the same text is not written again")

        controller.apply(frame: frame(level: 0.5, changed: true, text: "6"))
        XCTAssertEqual(controller.labelWriteCount, written + 2, "a new text is written")
    }

    // MARK: Menu after release

    func testTheMenuActionRunsAtOnceWhenNoButtonIsHeld() {
        let controller = StatusItemController(localization: english)
        defer { controller.removeAll() }
        controller.pressedMouseButtons = { 0 }
        var runs = 0
        controller.runAfterMouseRelease { runs += 1 }
        XCTAssertEqual(runs, 1, "with no button held the action runs synchronously, exactly once")
    }

    func testTheMenuActionWaitsForTheReleaseWhileAButtonIsHeld() {
        let controller = StatusItemController(localization: english)
        defer { controller.removeAll() }
        var held = 1
        controller.pressedMouseButtons = { held }
        var runs = 0
        let ran = expectation(description: "the menu action runs after the release")
        controller.runAfterMouseRelease {
            runs += 1
            ran.fulfill()
        }
        RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.1))
        XCTAssertEqual(runs, 0, "the action does not run while a button is held")
        held = 0
        wait(for: [ran], timeout: 1)
        RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.1))
        XCTAssertEqual(runs, 1, "the action runs exactly once after the release")
    }

    func testANewerMenuCallReplacesTheWaitingOne() {
        let controller = StatusItemController(localization: english)
        defer { controller.removeAll() }
        var held = 1
        controller.pressedMouseButtons = { held }
        var ranA = 0
        var ranB = 0
        let ran = expectation(description: "the newer menu action runs after the release")
        controller.runAfterMouseRelease { ranA += 1 }
        controller.runAfterMouseRelease {
            ranB += 1
            ran.fulfill()
        }
        held = 0
        wait(for: [ran], timeout: 1)
        RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.1))
        XCTAssertEqual(ranB, 1, "the newer action runs exactly once after the release")
        XCTAssertEqual(ranA, 0, "the waiting action is replaced and never runs")
    }

    /// The right-click menu opens once the release comes, with the menu of the provider on the item that was clicked.
    func testTheRightClickMenuOpensOnceTheReleaseComesWithItsMenuAndItem() {
        let controller = StatusItemController(localization: english)
        defer { controller.removeAll() }
        var held = 1
        controller.pressedMouseButtons = { held }
        let menu = NSMenu()
        controller.menuProvider = { menu }
        var opened: [(item: NSStatusItem, menu: NSMenu)] = []
        let ran = expectation(description: "the menu opens after the release")
        controller.openMenu = { item, shown in
            opened.append((item: item, menu: shown))
            ran.fulfill()
        }
        let item = NSStatusBar.system.statusItem(withLength: NSStatusItem.variableLength)
        defer { NSStatusBar.system.removeStatusItem(item) }
        controller.showMenu(on: item)
        RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.1))
        XCTAssertEqual(opened.count, 0, "the menu does not open while a button is held")
        held = 0
        wait(for: [ran], timeout: 1)
        RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.1))
        XCTAssertEqual(opened.count, 1, "the menu opens exactly once after the release")
        XCTAssertTrue(opened.first?.menu === menu, "with the menu of the provider")
        XCTAssertTrue(opened.first?.item === item, "on the item that was clicked")
    }

    /// An action still waiting for the release is dropped when the items are removed, so it never runs after that.
    func testRemovingTheItemsDropsAnActionWaitingForTheRelease() {
        let controller = StatusItemController(localization: english)
        var held = 1
        controller.pressedMouseButtons = { held }
        var runs = 0
        controller.runAfterMouseRelease { runs += 1 }
        controller.removeAll()
        held = 0
        RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.1))
        XCTAssertEqual(runs, 0, "the waiting action never runs once the items are removed")
    }

    // MARK: Plan

    func testPlanKeepsRemovesOrRebuilds() {
        XCTAssertEqual(StatusItemPlan.make(old: ["cpu", "mem"], new: ["cpu", "mem"]), .keep)
        XCTAssertEqual(StatusItemPlan.make(old: ["cpu", "gpu", "mem"], new: ["cpu", "mem"]), .removeOnly)
        XCTAssertEqual(StatusItemPlan.make(old: ["cpu", "gpu", "mem"], new: []), .removeOnly)
        XCTAssertEqual(StatusItemPlan.make(old: ["cpu", "mem"], new: ["cpu", "gpu", "mem"]), .rebuild, "a new indicator needs its place in order")
        XCTAssertEqual(StatusItemPlan.make(old: ["cpu", "mem"], new: ["mem", "cpu"]), .rebuild, "a new order rebuilds")
        XCTAssertEqual(StatusItemPlan.make(old: [], new: ["cpu"]), .rebuild)
    }

    // MARK: Content

    func testAvailableReadingContent() {
        let content = StatusItemTextBuilder.content(slot: slot("cpu"), reading: reading(), localization: strings)
        XCTAssertEqual(content.name, "Processador")
        XCTAssertEqual(content.title, "CPU 53")
        XCTAssertEqual(content.tooltip, "Processador: 53%, Normal")
        XCTAssertEqual(content.accessibilityLabel, "Processador, 53%, Normal")
    }

    func testStateWordFollowsTheReading() {
        let content = StatusItemTextBuilder.content(slot: slot("mem", label: "MEM"), reading: reading(state: .critical, tray: "93", long: "14,9 GiB"), localization: english)
        XCTAssertEqual(content.tooltip, "Memory: 14,9 GiB, Critical")
        XCTAssertEqual(content.accessibilityLabel, "Memory, 14,9 GiB, Critical")
    }

    func testNetworkTitleGluesTheUnitLetter() {
        let content = StatusItemTextBuilder.content(slot: slot("net.down", label: "DN"), reading: reading(state: .noThresholds, tray: "25", long: "25 KiB/s", letter: "K"), localization: english)
        XCTAssertEqual(content.title, "DN 25K")
        XCTAssertEqual(content.tooltip, "Download: 25 KiB/s, No alert")
    }

    func testUnavailableReadingUsesTheReasonWord() {
        let content = StatusItemTextBuilder.content(slot: slot("tmp", label: "TMP"), reading: reading(state: .unavailable, tray: "", long: "", reason: 2), localization: english)
        XCTAssertEqual(content.title, "TMP –")
        XCTAssertEqual(content.tooltip, "Temperature: Sensor not available, Unavailable")
        XCTAssertEqual(content.accessibilityLabel, "Temperature, Sensor not available, Unavailable")
    }

    func testItemWithoutReading() {
        let content = StatusItemTextBuilder.content(slot: slot("cpu"), reading: nil, localization: english)
        XCTAssertEqual(content.title, "CPU –")
        XCTAssertEqual(content.tooltip, "Processor: No reading")
        XCTAssertEqual(content.accessibilityLabel, "Processor, No reading")
    }

    func testDiskNameCarriesTheLabel() {
        let content = StatusItemTextBuilder.content(slot: slot("disk:0", label: "SSD"), reading: reading(), localization: english)
        XCTAssertEqual(content.name, "Disk SSD")
    }

    // MARK: Fused network item

    private func netSlot(_ indicator: String, number: Int) -> LayoutSlot {
        LayoutSlot(slot: number, indicator: indicator, label: indicator == "net.up" ? "UP" : "DN", style: "chart", module: "net", gpuSlot: nil, alertColor: true)
    }

    private func rate(slot: Int, tray: String, long: String, letter: Character = "K") -> Reading {
        Reading(slot: slot, state: .noThresholds, unit: .bytesPerSecond, changed: true, unitLetter: letter, reasonCode: 0, value: 0, level: 0.1, columns: [0, 0, 0, 0, 0], trayText: tray, longText: long)
    }

    func testTheFusedItemNamesBothRatesForTheTooltipAndVoiceOver() {
        let item = FusedNetworkItem(upload: netSlot("net.up", number: 0), uploadReading: rate(slot: 0, tray: "25", long: "25 KiB/s"),
                                    download: netSlot("net.down", number: 1), downloadReading: rate(slot: 1, tray: "3", long: "3 KiB/s"))
        let english = StatusItemTextBuilder.fusedContent(item, localization: self.english)
        XCTAssertEqual(english.name, "Network")
        XCTAssertEqual(english.title, "UP 25K DN 3K")
        XCTAssertEqual(english.tooltip, "Upload: 25 KiB/s, No alert\nDownload: 3 KiB/s, No alert")
        XCTAssertEqual(english.accessibilityLabel, "Upload, 25 KiB/s, No alert; Download, 3 KiB/s, No alert")
        let portuguese = StatusItemTextBuilder.fusedContent(item, localization: strings)
        XCTAssertEqual(portuguese.name, "Rede")
        XCTAssertEqual(portuguese.accessibilityLabel, "Upload, 25 KiB/s, Sem alerta; Download, 3 KiB/s, Sem alerta")
    }

    func testTheFusedItemWithoutReadingsStillNamesBoth() {
        let item = FusedNetworkItem(upload: netSlot("net.up", number: 0), uploadReading: nil, download: netSlot("net.down", number: 1), downloadReading: nil)
        let content = StatusItemTextBuilder.fusedContent(item, localization: english)
        XCTAssertEqual(content.accessibilityLabel, "Upload, No reading; Download, No reading")
        XCTAssertEqual(content.title, "UP – DN –")
    }

    func testAPresenterThatKnowsNothingOfTheFusedItemShowsItsTitle() {
        let item = FusedNetworkItem(upload: netSlot("net.up", number: 0), uploadReading: nil, download: netSlot("net.down", number: 1), downloadReading: nil)
        let content = StatusItemTextBuilder.fusedContent(item, localization: english)
        let button = NSStatusBarButton()
        TitleStatusItemPresenter().present(fused: item, content: content, on: button)
        XCTAssertEqual(button.title, "UP – DN –")
    }

    func testItemMenuIsSettingsAboutQuitWithTheFirstTwoDisabled() {
        let menu = ItemMenu(localization: english)
        let built = menu.makeMenu()
        let actionable = built.items.filter { !$0.isSeparatorItem }
        XCTAssertEqual(actionable.map(\.title), ["Settings…", "About Vitalis", "Quit Vitalis"])
        XCTAssertEqual(actionable.map(\.isEnabled), [false, false, true])
        menu.isSettingsEnabled = true
        XCTAssertTrue(menu.makeMenu().items[0].isEnabled)
    }

    func testQuitMenuItemCallsItsAction() {
        var quit = 0
        let menu = ItemMenu(localization: strings, onQuit: { quit += 1 })
        let item = menu.makeMenu().items.last!
        XCTAssertEqual(item.title, "Encerrar o Vitalis")
        _ = item.target?.perform(item.action, with: item)
        XCTAssertEqual(quit, 1)
    }
}
