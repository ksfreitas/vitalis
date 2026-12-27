import AppKit
import XCTest

// The logic behind the view layer of the settings window: search, history, throttle, Dock, automatic update check, drag reorder.

// MARK: - Fakes

/// An application that records the activation policy and the icon it is given.
@MainActor
final class FakeApplication: ActivationPolicyApplying {
    private(set) var policies: [NSApplication.ActivationPolicy] = []
    var applicationIconImage: NSImage!

    func setActivationPolicy(_ activationPolicy: NSApplication.ActivationPolicy) -> Bool {
        policies.append(activationPolicy)
        return true
    }
}

/// A clock the test moves by hand.
final class FakeClock {
    var now: Date

    init(_ now: Date = Date(timeIntervalSince1970: 1_800_000_000)) {
        self.now = now
    }

    func advance(_ seconds: TimeInterval) { now = now.addingTimeInterval(seconds) }
}

private extension ThrottlePolicy.Decision {
    var isSendNow: Bool { self == .sendNow }
}

// MARK: - Search, history, throttle

@MainActor
final class SettingsViewLogicTests: XCTestCase {
    private let bundle = Bundle(for: SettingsViewLogicTests.self)

    private func makeModel(language: AppLanguage = .enUS, core: FakeSettingsCore = FakeSettingsCore()) -> SettingsModel {
        SettingsModel(core: core, localization: Localization(language: language, bundle: bundle),
                      strings: SettingsStrings(language: language, bundle: bundle), loginItem: FakeLoginItem(), transport: FakeTransport())
    }

    // MARK: Search

    func testSearchIgnoresCaseAndAccents() {
        XCTAssertTrue(SettingsSearch.matches(query: "acao", title: "Ação"))
        XCTAssertTrue(SettingsSearch.matches(query: "LATENCIA", title: "Medir latência"))
        XCTAssertTrue(SettingsSearch.matches(query: "  ", title: "anything"), "an empty query keeps everything")
        XCTAssertFalse(SettingsSearch.matches(query: "xyz", title: "Show in Dock"))
    }

    func testTheSearchKeepsTheSectionsWhoseTitleOrRowMatches() {
        for language in AppLanguage.allCases {
            let model = makeModel(language: language)
            let strings = model.strings
            let sections = Dictionary(uniqueKeysWithValues: SettingsTab.allCases.map { ($0, strings.string($0.titleKey)) })
            var rows: [SettingsTab: [String]] = [:]
            for tab in SettingsTab.allCases { rows[tab] = SettingsRowTitles.titles(for: tab, model: model) }
            func found(_ query: String) -> [SettingsTab] {
                SettingsSearch.sections(query: query, sectionTitles: sections, rowTitles: rows)
            }
            XCTAssertEqual(found(""), SettingsTab.allCases)
            XCTAssertEqual(found("dock"), [.general], "\(language)")
            XCTAssertEqual(found(language == .enUS ? "latency" : "latencia"), [.optional], "\(language)")
            XCTAssertEqual(found(language == .enUS ? "processor" : "processador"), [.indicators], "an item name finds its section")
            XCTAssertEqual(found(strings.string("settings.disks.title")), [.disks])
            XCTAssertEqual(found("no section has this text"), [])
        }
    }

    func testARowStaysWhenItsTitleOrTheTitleOfItsSectionMatches() {
        let filter = SettingsFilter(query: "login", sectionTitle: "General")
        XCTAssertTrue(filter.shows("Open at login"))
        XCTAssertFalse(filter.shows("Show in Dock"))
        XCTAssertTrue(filter.isActive)
        let section = SettingsFilter(query: "general", sectionTitle: "General")
        XCTAssertTrue(section.shows("Show in Dock"), "the whole section stays when its own title matches")
        XCTAssertTrue(SettingsFilter(query: "", sectionTitle: "General").shows("Show in Dock"))
        XCTAssertFalse(SettingsFilter(query: "", sectionTitle: "General").isActive)
        XCTAssertFalse(filter.showsAny(["Show in Dock", "Update interval"]))
    }

    func testTheRowTitlesOfEachSectionAreTheOnesThePageShows() {
        let model = makeModel()
        XCTAssertTrue(SettingsRowTitles.titles(for: .general, model: model).contains("Show in Dock"))
        XCTAssertTrue(SettingsRowTitles.titles(for: .general, model: model).contains("Listed processes"), "the search finds the Panels row")
        XCTAssertTrue(SettingsRowTitles.titles(for: .indicators, model: model).contains("Processor"))
        XCTAssertTrue(SettingsRowTitles.titles(for: .disks, model: model).contains("Macintosh HD"))
        XCTAssertTrue(SettingsRowTitles.titles(for: .optional, model: model).contains("Measure latency"))
        XCTAssertTrue(SettingsRowTitles.titles(for: .about, model: model).contains("Check for updates automatically"))
    }

    // MARK: History

    func testBackAndForwardFollowTheSectionsVisited() {
        var history = NavigationHistory(start: SettingsTab.general)
        XCTAssertFalse(history.canGoBack)
        XCTAssertFalse(history.canGoForward)
        history.visit(.disks)
        history.visit(.about)
        history.visit(.about)
        XCTAssertEqual(history.current, .about)
        history.goBack()
        XCTAssertEqual(history.current, .disks)
        XCTAssertTrue(history.canGoForward)
        history.goBack()
        history.goBack()
        XCTAssertEqual(history.current, .general, "back stops at the first section")
        history.goForward()
        XCTAssertEqual(history.current, .disks)
        history.visit(.optional)
        XCTAssertFalse(history.canGoForward, "a new section clears the forward list")
        history.goBack()
        XCTAssertEqual(history.current, .disks)
    }

    func testTheNavigationObjectKeepsTheHistory() {
        let navigation = SettingsNavigation(tab: .general)
        navigation.select(.about)
        XCTAssertEqual(navigation.tab, .about)
        navigation.goBack()
        XCTAssertEqual(navigation.tab, .general)
        navigation.goForward()
        XCTAssertEqual(navigation.tab, .about)
    }

    // MARK: Throttle

    func testThePolicyWritesAtOnceOnlyWhenTheLastWriteIsOldEnough() {
        let start = Date(timeIntervalSince1970: 1_000)
        XCTAssertEqual(ThrottlePolicy.decide(lastSent: nil, now: start), .sendNow)
        guard case .wait(let delay) = ThrottlePolicy.decide(lastSent: start, now: start.addingTimeInterval(0.1)) else { return XCTFail("too soon") }
        XCTAssertEqual(delay, 0.3, accuracy: 0.001)
        XCTAssertEqual(ThrottlePolicy.decide(lastSent: start, now: start.addingTimeInterval(0.4)), .sendNow)
        XCTAssertEqual(ThrottlePolicy.decide(lastSent: start, now: start.addingTimeInterval(0.2)).isSendNow, false)
        XCTAssertEqual(ThrottlePolicy.decide(lastSent: start, now: start.addingTimeInterval(-5)), .sendNow, "a clock that went back never blocks")
        XCTAssertEqual(ThrottlePolicy.interval, 0.4)
    }

    func testTypingFastSendsAtMostOnePatchEvery400Milliseconds() {
        let clock = FakeClock()
        var sent: [(String, Date)] = []
        var timers: [(delay: TimeInterval, action: @MainActor () -> Void)] = []
        let writer = ThrottledWriter<String>(clock: { clock.now }, schedule: { delay, action in timers.append((delay, action)) },
                                             send: { sent.append(($0, clock.now)) })
        // Ten keystrokes in 180 ms.
        for (index, text) in ["a", "ab", "abc", "abcd", "abce", "abcf", "abcg", "abch", "abci", "abcj"].enumerated() {
            writer.submit(text)
            clock.advance(0.02)
            XCTAssertLessThanOrEqual(sent.count, 1, "keystroke \(index)")
        }
        XCTAssertEqual(sent.map(\.0), ["a"], "the first value goes at once")
        XCTAssertEqual(timers.count, 1, "one timer for the whole burst")
        XCTAssertTrue(writer.hasPending)
        clock.advance(0.3)
        timers.removeFirst().action()
        XCTAssertEqual(sent.map(\.0), ["a", "abcj"], "only the newest value follows")
        XCTAssertFalse(writer.hasPending)
        for pair in zip(sent, sent.dropFirst()) {
            XCTAssertGreaterThanOrEqual(pair.1.1.timeIntervalSince(pair.0.1), 0.4 - 0.0001)
        }
        // A pause longer than the interval writes at once again.
        clock.advance(1)
        writer.submit("z")
        XCTAssertEqual(sent.last?.0, "z")
        XCTAssertTrue(timers.isEmpty)
    }

    func testFlushWritesTheWaitingValueAndTheOldTimerDoesNotWriteTwice() {
        let clock = FakeClock()
        var sent: [String] = []
        var timers: [@MainActor () -> Void] = []
        let writer = ThrottledWriter<String>(clock: { clock.now }, schedule: { _, action in timers.append(action) }, send: { sent.append($0) })
        writer.submit("a")
        clock.advance(0.1)
        writer.submit("ab")
        writer.flush()
        XCTAssertEqual(sent, ["a", "ab"])
        writer.flush()
        XCTAssertEqual(sent, ["a", "ab"], "nothing is waiting")
        clock.advance(0.1)
        writer.submit("abc")
        clock.advance(0.25)
        timers.removeFirst()()
        XCTAssertEqual(sent, ["a", "ab"], "the timer is early for the write that flush made, so it waits again")
        XCTAssertEqual(timers.count, 1)
        clock.advance(0.2)
        timers.removeFirst()()
        XCTAssertEqual(sent, ["a", "ab", "abc"])
    }

    // MARK: Dock

    func testTheDockPreferenceMapsToTheActivationPolicy() {
        XCTAssertEqual(DockPolicy.policy(showInDock: true), .regular)
        XCTAssertEqual(DockPolicy.policy(showInDock: false), .accessory)
    }

    func testTheDockIsOffByDefaultAndTheChoiceIsAppliedLiveAndStored() {
        let app = FakeApplication()
        let store = InMemoryPreferenceStore()
        let icon = NSImage(size: NSSize(width: 8, height: 8))
        let shell = ShellSettings(store: store, dock: DockPresenter(application: app, icon: { icon }))
        XCTAssertFalse(shell.showInDock)
        shell.applyDockAtLaunch()
        XCTAssertTrue(app.policies.isEmpty, "off by default: the bundle's accessory policy is left alone")
        shell.setShowInDock(true)
        XCTAssertEqual(app.policies, [.regular])
        XCTAssertTrue(app.applicationIconImage === icon, "the Dock shows the Vitalis icon")
        XCTAssertTrue(store.bool(forKey: "showInDock"))
        shell.setShowInDock(true)
        XCTAssertEqual(app.policies, [.regular], "no change, no call")
        shell.setShowInDock(false)
        XCTAssertEqual(app.policies, [.regular, .accessory])
        XCTAssertFalse(store.bool(forKey: "showInDock"))
    }

    func testTheStoredDockChoiceIsAppliedAtLaunch() {
        let app = FakeApplication()
        let store = InMemoryPreferenceStore()
        store.set(true, forKey: "showInDock")
        let shell = ShellSettings(store: store, dock: DockPresenter(application: app, icon: { nil }))
        XCTAssertTrue(shell.showInDock)
        shell.applyDockAtLaunch()
        XCTAssertEqual(app.policies, [.regular])
    }

    func testThePreferencesUseTheDocumentedKeysInAThrowawaySuite() throws {
        let name = "vitalis.tests.\(UUID().uuidString)"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: name))
        defer { defaults.removePersistentDomain(forName: name) }
        let store = UserDefaultsPreferenceStore(defaults: defaults)
        XCTAssertFalse(store.bool(forKey: ShellPreferenceKey.showInDock))
        XCTAssertTrue(store.bool(forKey: ShellPreferenceKey.autoUpdateCheck))
        XCTAssertNil(store.date(forKey: ShellPreferenceKey.lastUpdateAttempt))
        let shell = ShellSettings(store: store, dock: DockPresenter(application: FakeApplication(), icon: { nil }))
        shell.setShowInDock(true)
        shell.setAutoUpdate(false)
        XCTAssertEqual(ShellPreferenceKey.showInDock, "showInDock")
        XCTAssertEqual(ShellPreferenceKey.autoUpdateCheck, "autoUpdateCheck")
        XCTAssertTrue(defaults.bool(forKey: "showInDock"))
        XCTAssertFalse(defaults.bool(forKey: "autoUpdateCheck"))
        let when = Date(timeIntervalSince1970: 1_800_000_000)
        store.set(when, forKey: ShellPreferenceKey.lastUpdateAttempt)
        XCTAssertEqual(store.date(forKey: ShellPreferenceKey.lastUpdateAttempt), when)
        store.set(nil, forKey: ShellPreferenceKey.lastUpdateAttempt)
        XCTAssertNil(store.date(forKey: ShellPreferenceKey.lastUpdateAttempt))
    }

    func testTheDockIconIsDrawnInCode() throws {
        let image = try XCTUnwrap(VitalisAppIcon.image(side: 128))
        XCTAssertGreaterThan(image.size.width, 100)
    }

    // MARK: Automatic update check

    private let repository = URL(string: "https://api.github.com/repos/owner/repo/releases/latest")!

    private func makeChecker(core: FakeSettingsCore, transport: FakeTransport, store: PreferenceStore, clock: FakeClock) -> AutoUpdateChecker {
        let model = UpdateCheckModel(core: core, transport: transport, version: "1.0.0", clock: { clock.now })
        return AutoUpdateChecker(model: model, store: store, clock: { clock.now })
    }

    func testTheDueRule() {
        let now = Date(timeIntervalSince1970: 1_800_000_000)
        XCTAssertFalse(AutoUpdatePolicy.isDue(enabled: false, lastAttempt: nil, now: now))
        XCTAssertTrue(AutoUpdatePolicy.isDue(enabled: true, lastAttempt: nil, now: now))
        XCTAssertFalse(AutoUpdatePolicy.isDue(enabled: true, lastAttempt: now.addingTimeInterval(-3600), now: now))
        XCTAssertFalse(AutoUpdatePolicy.isDue(enabled: true, lastAttempt: now.addingTimeInterval(-6 * 3600 + 1), now: now))
        XCTAssertTrue(AutoUpdatePolicy.isDue(enabled: true, lastAttempt: now.addingTimeInterval(-6 * 3600), now: now))
        XCTAssertTrue(AutoUpdatePolicy.isDue(enabled: true, lastAttempt: now.addingTimeInterval(3600), now: now), "a clock that went back is due")
        XCTAssertEqual(AutoUpdatePolicy.minimumInterval, 21_600)
    }

    func testOffMeansNoCallAtAll() async {
        let core = FakeSettingsCore()
        core.updateURL = repository
        let transport = FakeTransport()
        let clock = FakeClock()
        let checker = makeChecker(core: core, transport: transport, store: InMemoryPreferenceStore(), clock: clock)
        XCTAssertFalse(checker.isEnabled)
        for _ in 0..<5 {
            XCTAssertNil(checker.tickIfDue())
            clock.advance(10 * 3600)
        }
        XCTAssertEqual(core.urlCalls, 0, "the core is not even asked")
        XCTAssertTrue(transport.requests.isEmpty)
    }

    func testAnEmptyRepositoryMakesNoRequestAndWaitsSixHoursToAsk() async {
        let core = FakeSettingsCore()
        core.updateURL = nil
        let transport = FakeTransport()
        let clock = FakeClock()
        let checker = makeChecker(core: core, transport: transport, store: InMemoryPreferenceStore(), clock: clock)
        checker.setEnabled(true)
        await checker.tickIfDue()?.value
        XCTAssertEqual(core.urlCalls, 1)
        XCTAssertTrue(transport.requests.isEmpty, "no repository, no network use")
        XCTAssertEqual(checker.model.status, .notConfigured)
        XCTAssertEqual(checker.lastAttempt, clock.now, "the attempt is recorded")
        clock.advance(3600)
        XCTAssertNil(checker.tickIfDue(), "not asked again within six hours")
        XCTAssertEqual(core.urlCalls, 1)
    }

    func testDueMeansOneRequestAndNotDueMeansNone() async {
        let core = FakeSettingsCore()
        core.updateURL = repository
        core.outcome = .make(.upToDate)
        let transport = FakeTransport()
        let clock = FakeClock()
        let store = InMemoryPreferenceStore()
        let checker = makeChecker(core: core, transport: transport, store: store, clock: clock)
        checker.setEnabled(true)
        XCTAssertTrue(store.bool(forKey: "autoUpdateCheck"))
        await checker.tickIfDue()?.value
        XCTAssertEqual(transport.requests.count, 1, "due: one request")
        XCTAssertEqual(transport.requests.first?.url, repository)
        XCTAssertEqual(core.evaluated.count, 1)
        XCTAssertEqual(checker.model.status, .upToDate)
        // Many ticks over the next five hours: none.
        for _ in 0..<5 {
            clock.advance(3600)
            XCTAssertNil(checker.tickIfDue())
        }
        XCTAssertEqual(transport.requests.count, 1, "not due: no request")
        clock.advance(3600 + 1)
        await checker.tickIfDue()?.value
        XCTAssertEqual(transport.requests.count, 2, "six hours later: one more")
    }

    func testAFailedCheckAlsoWaitsSixHoursAndTwoTicksDoNotOverlap() async {
        let core = FakeSettingsCore()
        core.updateURL = repository
        core.outcome = .make(.error)
        let transport = FakeTransport()
        transport.error = FakeTransportError()
        let clock = FakeClock()
        let checker = makeChecker(core: core, transport: transport, store: InMemoryPreferenceStore(), clock: clock)
        checker.setEnabled(true)
        let first = checker.tickIfDue()
        XCTAssertNotNil(first)
        XCTAssertNil(checker.tickIfDue(), "one check runs at a time")
        await first?.value
        XCTAssertEqual(transport.requests.count, 1)
        XCTAssertEqual(checker.model.status, .failed)
        XCTAssertNil(checker.tickIfDue(), "a failure does not retry on the next tick")
    }

    func testTheShellSendsTheToggleToTheCheckerAndKeepsItOffByDefault() {
        let core = FakeSettingsCore()
        let clock = FakeClock()
        let store = InMemoryPreferenceStore()
        let shell = ShellSettings(store: store, dock: DockPresenter(application: FakeApplication(), icon: { nil }))
        XCTAssertFalse(shell.autoUpdate)
        let checker = makeChecker(core: core, transport: FakeTransport(), store: store, clock: clock)
        shell.attach(updater: checker)
        shell.setAutoUpdate(true)
        XCTAssertTrue(checker.isEnabled)
        shell.setAutoUpdate(false)
        XCTAssertFalse(checker.isEnabled)
        XCTAssertFalse(store.bool(forKey: "autoUpdateCheck"))
    }

    func testTheAutomaticUpdateCheckIsOnByDefaultInTheDefaultsStoreAndTheDockIsNot() throws {
        let name = "vitalis.tests.\(UUID().uuidString)"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: name))
        defer { defaults.removePersistentDomain(forName: name) }
        let store = UserDefaultsPreferenceStore(defaults: defaults)
        XCTAssertTrue(store.bool(forKey: ShellPreferenceKey.autoUpdateCheck), "never set: the registered default is on")
        XCTAssertFalse(store.bool(forKey: ShellPreferenceKey.showInDock), "never set: the Dock stays off")
    }

    func testAStoredAutomaticUpdateChoiceOffWinsOverTheDefault() throws {
        let name = "vitalis.tests.\(UUID().uuidString)"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: name))
        defer { defaults.removePersistentDomain(forName: name) }
        let store = UserDefaultsPreferenceStore(defaults: defaults)
        store.set(false, forKey: ShellPreferenceKey.autoUpdateCheck)
        XCTAssertFalse(store.bool(forKey: ShellPreferenceKey.autoUpdateCheck), "the stored choice wins over the default")
    }

    func testTheModelSharesTheUpdateCheckOfTheApp() {
        let core = FakeSettingsCore()
        let shared = UpdateCheckModel(core: core, transport: FakeTransport())
        let model = SettingsModel(core: core, localization: Localization(language: .enUS, bundle: bundle),
                                  strings: SettingsStrings(language: .enUS, bundle: bundle), loginItem: FakeLoginItem(), updates: shared)
        XCTAssertTrue(model.updates === shared)
    }

    // MARK: Website

    func testTheWebsiteIsOnlyWhatTheBuildDefines() {
        XCTAssertNil(WebsiteLink.url(infoValue: nil, updateRequestURL: nil), "no repository and no key: no button, no invented address")
        XCTAssertEqual(WebsiteLink.url(infoValue: "https://example.org/vitalis", updateRequestURL: nil)?.absoluteString, "https://example.org/vitalis")
        XCTAssertNil(WebsiteLink.url(infoValue: "http://example.org", updateRequestURL: nil), "https only")
        XCTAssertNil(WebsiteLink.url(infoValue: "javascript:alert(1)", updateRequestURL: nil))
        XCTAssertEqual(WebsiteLink.url(infoValue: nil, updateRequestURL: repository)?.absoluteString, "https://github.com/owner/repo")
        XCTAssertNil(WebsiteLink.url(infoValue: nil, updateRequestURL: URL(string: "https://evil.example/repos/owner/repo/releases/latest")))
        let model = makeModel()
        XCTAssertNil(model.websiteURL(bundle: Bundle(for: NSObject.self)), "this build has no repository")
    }

    // MARK: Reorder by drag

    private func entries(_ ids: [String]) -> [[String: Any]] { ids.map { ["id": $0, "visible": true] } }
    private func ids(_ list: [[String: Any]]) -> [String] { list.compactMap { $0["id"] as? String } }

    func testAMoveByDragProducesTheOrderOfTheOnMoveModifier() throws {
        let list = entries(["a", "b", "c", "d"])
        let shown = ["a", "b", "c", "d"]
        XCTAssertEqual(ids(try XCTUnwrap(SettingsPatch.reordering(displayed: shown, from: IndexSet(integer: 0), to: 3, in: list))), ["b", "c", "a", "d"])
        XCTAssertEqual(ids(try XCTUnwrap(SettingsPatch.reordering(displayed: shown, from: IndexSet(integer: 3), to: 0, in: list))), ["d", "a", "b", "c"])
        XCTAssertEqual(ids(try XCTUnwrap(SettingsPatch.reordering(displayed: shown, from: IndexSet(integer: 1), to: 4, in: list))), ["a", "c", "d", "b"])
        XCTAssertEqual(ids(try XCTUnwrap(SettingsPatch.reordering(displayed: shown, from: IndexSet(integer: 2), to: 1, in: list))), ["a", "c", "b", "d"])
        XCTAssertEqual(ids(try XCTUnwrap(SettingsPatch.reordering(displayed: shown, from: IndexSet(integer: 1), to: 2, in: list))), ["a", "b", "c", "d"], "dropped where it was")
        XCTAssertNil(SettingsPatch.reordering(displayed: shown, from: IndexSet(integer: 9), to: 0, in: list))
        XCTAssertNil(SettingsPatch.reordering(displayed: shown, from: IndexSet(integer: 0), to: 9, in: list))
    }

    func testEntriesTheWindowDoesNotShowKeepTheirPlacesInAMove() throws {
        let list = entries(["a", "x-unknown", "b", "c"])
        let moved = try XCTUnwrap(SettingsPatch.reordering(displayed: ["a", "b", "c"], from: IndexSet(integer: 2), to: 0, in: list))
        XCTAssertEqual(ids(moved), ["c", "x-unknown", "a", "b"])
    }

    func testDraggingARowSendsTheWholeListInOnePatch() {
        let core = FakeSettingsCore()
        let model = makeModel(core: core)
        model.moveIndicators(from: IndexSet(integer: 0), to: 2)
        XCTAssertEqual(core.patches.count, 1)
        let sent = (core.patches.last?["indicators"] as? [[String: Any]]) ?? []
        XCTAssertEqual(ids(sent).prefix(3), ["gpu", "cpu", "gtp"])
        XCTAssertEqual(sent.count, 9, "the whole list travels")
        XCTAssertEqual(model.rows.map(\.id).prefix(2), ["gpu", "cpu"])
        model.moveIndicators(from: IndexSet(integer: 1), to: 2)
        XCTAssertEqual(core.patches.count, 1, "dropping a row where it was sends nothing")
        model.moveIndicators(from: IndexSet(integer: 20), to: 0)
        XCTAssertEqual(core.patches.count, 1, "an offset out of range sends nothing")
    }

    func testTheKeyboardMoveAndTheDragMoveAgree() {
        let drag = FakeSettingsCore()
        let key = FakeSettingsCore()
        let byDrag = makeModel(core: drag)
        let byKey = makeModel(core: key)
        byDrag.moveIndicators(from: IndexSet(integer: 4), to: 3)
        byKey.move("mem", by: -1)
        XCTAssertEqual(byDrag.rows.map(\.id), byKey.rows.map(\.id))
    }

    // MARK: Restore one item

    func testRestoringOneItemBringsBackItsThresholdsColorAndHistoryOnly() {
        let core = FakeSettingsCore()
        let model = makeModel(core: core)
        model.setThreshold("cpu", .warn, text: "50")
        model.setAlertColor("cpu", false)
        model.setKeepHistory("cpu", false)
        model.setStyle("cpu", "ring")
        model.restoreIndicator("cpu")
        let cpu = model.row("cpu")
        XCTAssertEqual(cpu?.warn, 70)
        XCTAssertEqual(cpu?.crit, 90)
        XCTAssertEqual(cpu?.alertColor, true)
        XCTAssertEqual(cpu?.keepHistoryHidden, true)
        XCTAssertEqual(cpu?.style, "ring", "the format is not one of the options of the sheet")
        model.setUnit("net", .mib)
        model.restoreIndicator("net")
        XCTAssertEqual(model.row("net")?.unit, .bit, "the catalog default of a rate is bit/s")
    }

    func testTheCatalogDefaultsMatchTheRealCore() throws {
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("vitalis-defaults-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: directory) }
        let core = try CoreBridge(options: CoreOptions(dataDirectory: directory, role: .resident))
        defer { core.close() }
        let model = SettingsModel(core: core, localization: Localization(language: .enUS, bundle: bundle),
                                  strings: SettingsStrings(language: .enUS, bundle: bundle), loginItem: FakeLoginItem())
        XCTAssertFalse(model.rows.isEmpty)
        for row in model.rows {
            let defaults = SettingsCatalog.defaultThresholds(for: row.policy, id: row.id)
            XCTAssertEqual(row.warn, defaults?.warn, "warn of \(row.id)")
            XCTAssertEqual(row.crit, defaults?.crit, "crit of \(row.id)")
            XCTAssertTrue(row.alertColor, row.id)
            XCTAssertTrue(row.keepHistoryHidden, row.id)
            if row.policy.isRate { XCTAssertEqual(row.unit, .bit, "the core's default unit of a rate is bit/s: \(row.id)") }
        }
        // Breaking one item and restoring it brings back what the core calls the default.
        XCTAssertTrue(model.setThreshold("mem", .warn, text: "10"))
        model.restoreIndicator("mem")
        XCTAssertEqual(model.row("mem")?.warn, 70)
    }

    // MARK: Disks

    func testTheUsedShareOfAVolume() {
        XCTAssertEqual(VolumeUsage.fraction(total: 1000, available: 250), 0.75)
        XCTAssertEqual(VolumeUsage.fraction(total: 1000, available: 2000), 0)
        XCTAssertEqual(VolumeUsage.fraction(total: 1000, available: -5), 1)
        XCTAssertNil(VolumeUsage.fraction(total: 0, available: 0))
        let model = makeModel()
        XCTAssertNotNil(SystemVolumeUsage().usedFraction(mount: "/"), "the system volume can be read")
        XCTAssertNil(model.usedFraction(of: SettingsCapabilities.Volume(id: "y", mount: "", name: "y", system: false, totalBytes: 1)))
    }

    // MARK: Layout

    func testTheWindowOpensAt1100By800AndNeverShrinksBelowItsMinimum() {
        XCTAssertEqual(SettingsLayout.windowSize, CGSize(width: 1100, height: 800))
        XCTAssertEqual(SettingsLayout.minimumSize, CGSize(width: 760, height: 560))
        XCTAssertLessThan(SettingsLayout.minimumSize.width, SettingsLayout.windowSize.width)
        XCTAssertEqual(SettingsLayout.formWidth(for: .general), 560)
        XCTAssertEqual(SettingsLayout.formWidth(for: .indicators), 640)
        XCTAssertEqual(SettingsLayout.formWidth(for: .about), 560)
        XCTAssertEqual(SettingsLayout.rowMinHeight, 40)
    }

    func testTheOpeningSizeIsCutDownToASmallScreen() {
        XCTAssertEqual(SettingsLayout.openingSize(visible: CGSize(width: 3000, height: 1600)), CGSize(width: 1100, height: 800))
        XCTAssertEqual(SettingsLayout.openingSize(visible: CGSize(width: 1280, height: 775)), CGSize(width: 1100, height: 775))
        XCTAssertEqual(SettingsLayout.openingSize(visible: CGSize(width: 1000, height: 700)), CGSize(width: 1000, height: 700))
    }

    // MARK: Options sheet height

    func testTheOptionsSheetFitsTheSmallestWindow() {
        XCTAssertEqual(IndicatorOptionsSheet.maximumHeight, SettingsLayout.minimumSize.height - 40)
        XCTAssertLessThan(IndicatorOptionsSheet.maximumHeight, SettingsLayout.minimumSize.height, "the sheet is shorter than the smallest window")
    }

    func testTheSheetIsAsTallAsItsContentWhenTheContentFits() {
        // A percent item with thresholds: four rows, no scale and no error message.
        let natural = IndicatorOptionsSheet.naturalFormHeight(rowCount: 4, showsError: false, showsScale: false)
        let height = IndicatorOptionsSheet.formHeight(rowCount: 4, showsError: false, showsScale: false)
        XCTAssertEqual(height, natural, "the form takes its natural height and does not scroll")
        XCTAssertLessThan(natural, IndicatorOptionsSheet.maximumHeight - IndicatorOptionsSheet.chromeHeight)
    }

    func testTheFormScrollsWhenTheTemperatureContentIsTallerThanTheCap() {
        // A temperature item: four rows, the two scale rows, the scale section and an error message.
        let natural = IndicatorOptionsSheet.naturalFormHeight(rowCount: 6, showsError: true, showsScale: true)
        let height = IndicatorOptionsSheet.formHeight(rowCount: 6, showsError: true, showsScale: true)
        XCTAssertGreaterThan(natural, height, "the content is taller than the sheet allows, so the form scrolls")
        XCTAssertEqual(height, IndicatorOptionsSheet.maximumHeight - IndicatorOptionsSheet.chromeHeight, "the form takes what is left of the cap")
    }

    func testTheFormHeightNeverExceedsTheCap() {
        for rows in 0...12 {
            for showsError in [false, true] {
                for showsScale in [false, true] {
                    let height = IndicatorOptionsSheet.formHeight(rowCount: rows, showsError: showsError, showsScale: showsScale)
                    XCTAssertLessThanOrEqual(height, IndicatorOptionsSheet.maximumHeight - IndicatorOptionsSheet.chromeHeight,
                                             "\(rows) rows, error \(showsError), scale \(showsScale)")
                    XCTAssertLessThanOrEqual(IndicatorOptionsSheet.chromeHeight + height, IndicatorOptionsSheet.maximumHeight)
                }
            }
        }
    }

    func testTheMinimumSheetStillShowsARowBetweenTheHeaderAndTheFooter() {
        // Without rows the form keeps its minimum, so the sheet never collapses to the header and the footer alone.
        XCTAssertEqual(IndicatorOptionsSheet.formHeight(rowCount: 0, showsError: false, showsScale: false), IndicatorOptionsSheet.minimumFormHeight)
        XCTAssertGreaterThanOrEqual(IndicatorOptionsSheet.minimumFormHeight, IndicatorOptionsSheet.rowHeight, "one row is visible")
        XCTAssertLessThanOrEqual(IndicatorOptionsSheet.chromeHeight + IndicatorOptionsSheet.minimumFormHeight, IndicatorOptionsSheet.maximumHeight)
    }

    /// The width of a sidebar title in the font of the sidebar (13 points, the system font).
    private func titleWidth(_ text: String) -> CGFloat {
        (text as NSString).size(withAttributes: [.font: NSFont.systemFont(ofSize: 13)]).width.rounded(.up)
    }

    func testTheSidebarIsWideEnoughForTheLongestTitleInBothLanguages() {
        var longest: CGFloat = 0
        for language in AppLanguage.allCases {
            let strings = SettingsStrings(language: language, bundle: bundle)
            for tab in SettingsTab.allCases {
                longest = max(longest, titleWidth(strings.string(tab.titleKey)))
            }
        }
        XCTAssertGreaterThan(longest, 60, "the titles were measured")
        let needed = longest + SettingsLayout.sidebarRowChrome
        XCTAssertGreaterThanOrEqual(SettingsLayout.sidebarWidth.ideal, needed, "the ideal width holds the longest title, the icon and the padding")
        XCTAssertGreaterThanOrEqual(SettingsLayout.sidebarWidth.min, needed, "the minimum width never truncates a title")
        XCTAssertGreaterThanOrEqual(SettingsLayout.sidebarWidth.ideal, 240)
        XCTAssertLessThanOrEqual(SettingsLayout.sidebarWidth.ideal, 260)
        XCTAssertGreaterThan(SettingsLayout.sidebarWidth.max, SettingsLayout.sidebarWidth.ideal, "the user can resize it")
        XCTAssertLessThan(SettingsLayout.sidebarWidth.min, SettingsLayout.sidebarWidth.ideal)
    }

    func testEverySectionHasAGlyphAndTheTilesFollowTheReference() {
        XCTAssertEqual(SettingsTab.allCases.map(\.glyph), [.gear, .menuBar, .disk, .sliders, .info])
        XCTAssertEqual(SettingsTab.allCases.count, 5)
    }
}
