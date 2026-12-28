import AppKit
import SwiftUI
import XCTest

/// Renders of the five sections, the window controller and the real core behind the settings.
@MainActor
final class SettingsWindowTests: XCTestCase {
    private let bundle = Bundle(for: SettingsWindowTests.self)

    private func outputDirectory() -> URL {
        let path = ProcessInfo.processInfo.environment["VITALIS_RENDER_DIR"] ?? NSTemporaryDirectory()
        let url = URL(fileURLWithPath: path, isDirectory: true)
        try? FileManager.default.createDirectory(at: url, withIntermediateDirectories: true)
        return url
    }

    private func makeModel(_ core: SettingsCore, language: AppLanguage = .enUS, login: LoginItemService = FakeLoginItem(), transport: UpdateTransport = FakeTransport()) -> SettingsModel {
        SettingsModel(core: core, localization: Localization(language: language, bundle: bundle),
                      strings: SettingsStrings(language: language, bundle: bundle), loginItem: login, transport: transport)
    }

    /// Draws a view with the real controls of the system (a hosting view in an off-screen window) and returns the bitmap.
    private func snapshot<V: View>(_ view: V, size: CGSize, scheme: NSAppearance.Name) -> NSBitmapImageRep? {
        let host = NSHostingView(rootView: view)
        host.frame = NSRect(origin: .zero, size: size)
        let window = NSWindow(contentRect: host.frame, styleMask: [.titled], backing: .buffered, defer: false)
        window.appearance = NSAppearance(named: scheme)
        window.contentView = host
        window.layoutIfNeeded()
        host.layoutSubtreeIfNeeded()
        RunLoop.current.run(until: Date().addingTimeInterval(0.3))
        host.layoutSubtreeIfNeeded()
        guard let rep = host.bitmapImageRepForCachingDisplay(in: host.bounds) else { return nil }
        host.cacheDisplay(in: host.bounds, to: rep)
        return rep
    }

    private func write(_ rep: NSBitmapImageRep, name: String) throws {
        let png = try XCTUnwrap(rep.representation(using: .png, properties: [:]))
        XCTAssertGreaterThan(png.count, 5_000, "\(name) rendered an empty image")
        try png.write(to: outputDirectory().appendingPathComponent("settings-\(name).png"))
    }

    private func render(_ tab: SettingsTab, language: AppLanguage = .enUS, dark: Bool = false, size: CGSize = SettingsLayout.windowSize, core: FakeSettingsCore = FakeSettingsCore(), login: LoginItemService = FakeLoginItem(), query: String = "", suffix: String = "", prepare: (SettingsModel) -> Void = { _ in }) throws {
        let model = makeModel(core, language: language, login: login)
        prepare(model)
        let navigation = SettingsNavigation(tab: tab)
        navigation.query = query
        let view = SettingsRootView(model: model, navigation: navigation)
            .environment(\.colorScheme, dark ? .dark : .light)
        let rep = try XCTUnwrap(snapshot(view, size: size, scheme: dark ? .darkAqua : .aqua), "\(tab) did not render")
        XCTAssertEqual(rep.pixelsWide >= Int(size.width), true)
        try write(rep, name: "\(tab.rawValue)-\(language.rawValue)-\(dark ? "dark" : "light")\(suffix)")
    }

    func testEverySectionRendersInBothThemesAndLanguages() throws {
        for tab in SettingsTab.allCases {
            try render(tab, language: .enUS, dark: false)
            try render(tab, language: .ptBR, dark: true)
        }
    }

    func testEverySectionRendersAtTheMinimumSize() throws {
        for tab in SettingsTab.allCases {
            try render(tab, size: SettingsLayout.minimumSize, suffix: "-narrow")
        }
    }

    func testTheSearchFiltersTheRowsOfAPage() throws {
        try render(.general, query: "dock", suffix: "-search")
        try render(.indicators, query: "memory", suffix: "-search")
    }

    func testTheOptionsSheetRendersForAPercentItemARateAndTheTemperature() throws {
        let core = FakeSettingsCore()
        let model = makeModel(core)
        // The sheet is drawn at its cap, so the temperature scale and the footer are both inside the render.
        for id in ["cpu", "net", "tmp"] {
            let rep = try XCTUnwrap(snapshot(IndicatorOptionsSheet(model: model, id: id),
                                             size: CGSize(width: 460, height: IndicatorOptionsSheet.maximumHeight), scheme: .aqua))
            try write(rep, name: "sheet-\(id)")
        }
    }

    func testTheLicensesSheetRenders() throws {
        let strings = SettingsStrings(language: .enUS, bundle: bundle)
        let rep = try XCTUnwrap(snapshot(LicensesSheet(strings: strings), size: CGSize(width: 600, height: 460), scheme: .aqua))
        try write(rep, name: "licenses")
    }

    func testARefusedChangeShowsTheBannerAndUnavailableRowsShowTheirReason() throws {
        let core = FakeSettingsCore()
        try render(.indicators, core: core, suffix: "-refused") { model in
            core.result = .rejected(SettingsError(field: "indicators[0].warn", code: "out_of_range", min: 0, max: 100))
            model.setThreshold("cpu", .warn, text: "150")
        }
    }

    func testApprovalStateRenders() throws {
        try render(.general, login: FakeLoginItem(status: .requiresApproval), suffix: "-approval")
    }

    func testADisconnectedDiskRenders() throws {
        let core = FakeSettingsCore()
        core.settings["disks"] = [["slot": 0, "id": "", "label": "SSD"], ["slot": 1, "id": "GONE-0000", "label": "EXT"]]
        var indicators = (core.settings["indicators"] as? [[String: Any]]) ?? []
        indicators.append(FakeSettingsCore.indicator("disk:1", style: "read_write"))
        core.settings["indicators"] = indicators
        try render(.disks, core: core, suffix: "-disconnected")
    }

    /// Opt-in (VITALIS_RENDER_ONSCREEN=1): shows the real window for a moment, key and in front, and saves what it draws. It
    /// is how the selection color and the focus of the sidebar are checked by eye. It is off by default so a test run does
    /// not flash a window on the screen.
    /// The NSSplitView of the window and the widths of its panes.
    private func splitWidths(in view: NSView) -> [CGFloat]? {
        if let split = view as? NSSplitView { return split.arrangedSubviews.map { $0.frame.width } }
        for sub in view.subviews { if let found = splitWidths(in: sub) { return found } }
        return nil
    }

    func testTheRealWindowOnScreen() throws {
        try XCTSkipUnless(ProcessInfo.processInfo.environment["VITALIS_RENDER_ONSCREEN"] == "1", "opt-in")
        let controller = makeController()
        for tab in SettingsTab.allCases {
            controller.show(tab: tab)
            let window = try XCTUnwrap(controller.currentWindow)
            RunLoop.current.run(until: Date().addingTimeInterval(0.6))
            let view = try XCTUnwrap(window.contentView?.superview)
            try? "\(tab.rawValue) split=\(String(describing: splitWidths(in: view))) min=\(window.contentMinSize)\n".appendLine(to: outputDirectory().appendingPathComponent("split.txt"))
            let rep = try XCTUnwrap(view.bitmapImageRepForCachingDisplay(in: view.bounds))
            view.cacheDisplay(in: view.bounds, to: rep)
            try write(rep, name: "window-\(tab.rawValue)")
            // The sidebar glass does not draw through `cacheDisplay`. A script that watches this file takes the system screenshot of
            // the window (the test process itself may not record the screen).
            try? "\(tab.rawValue) \(window.windowNumber)\n".write(to: outputDirectory().appendingPathComponent("window-id.txt"), atomically: true, encoding: .utf8)
            RunLoop.current.run(until: Date().addingTimeInterval(1.5))
        }
        controller.close()
    }

    func testAPageRendersThroughImageRenderer() {
        // ImageRenderer cannot draw the native controls, but it must still produce an image of the right size.
        let model = makeModel(FakeSettingsCore())
        let renderer = ImageRenderer(content: GeneralPage(model: model).frame(width: 680, height: 640))
        renderer.scale = 1
        let image = renderer.nsImage
        XCTAssertNotNil(image)
        XCTAssertGreaterThan(image?.size.width ?? 0, 600)
    }

    // MARK: Controller

    private func makeController(core: SettingsCore? = FakeSettingsCore(), onApplied: @escaping () -> Void = {}) -> SettingsWindowController {
        let fake = core
        return SettingsWindowController(core: { fake }, localization: Localization(language: .enUS, bundle: bundle), bundle: bundle,
                                        loginItem: { FakeLoginItem() }, transport: { FakeTransport() }, onApplied: onApplied)
    }

    func testThereIsOneWindowAndReopeningFocusesItOnTheRequestedTab() throws {
        let controller = makeController()
        XCTAssertFalse(controller.isOpen)
        controller.show(tab: .general)
        let first = try XCTUnwrap(controller.currentWindow)
        XCTAssertEqual(first.accessibilityLabel(), "Vitalis Settings")
        let content = first.contentRect(forFrameRect: first.frame).size
        let opening = SettingsLayout.openingSize(visible: try XCTUnwrap(NSScreen.main).visibleFrame.size)
        XCTAssertEqual(content.width, opening.width, accuracy: 1)
        XCTAssertEqual(content.height, opening.height, accuracy: 1)
        XCTAssertTrue(first.styleMask.contains(.resizable), "resizable above its minimum")
        XCTAssertTrue(first.styleMask.contains(.fullSizeContentView), "the sidebar runs under the title bar")
        XCTAssertEqual(first.contentMinSize.width, SettingsLayout.minimumSize.width, "the form keeps its readable width")
        XCTAssertGreaterThanOrEqual(first.contentMinSize.height, SettingsLayout.minimumSize.height)
        let sidebar = try XCTUnwrap(controller.sidebarWidth)
        XCTAssertEqual(sidebar, SettingsLayout.sidebarWidth.ideal, accuracy: 1, "the sidebar opens at its ideal width")
        XCTAssertGreaterThan(first.contentMaxSize.width, 5_000, "the window has no maximum size")
        XCTAssertGreaterThan(first.contentMaxSize.height, 5_000, "the window has no maximum size")
        controller.show(tab: .about)
        XCTAssertTrue(controller.currentWindow === first, "the same window")
        XCTAssertEqual(controller.currentTab, .about)
        controller.close()
        XCTAssertFalse(controller.isOpen)
        XCTAssertNil(controller.currentTab)
    }

    func testALiveResizeIsHeldToTheMinimumEvenIfAppKitResetsIt() throws {
        let controller = makeController()
        controller.show(tab: .general)
        let window = try XCTUnwrap(controller.currentWindow)
        let minimum = window.frameRect(forContentRect: NSRect(origin: .zero, size: SettingsLayout.minimumSize)).size
        XCTAssertEqual(controller.windowWillResize(window, to: NSSize(width: 5_000, height: 5_000)), NSSize(width: 5_000, height: 5_000),
                       "a large request is kept, because the window has no maximum")
        XCTAssertEqual(controller.windowWillResize(window, to: NSSize(width: 10, height: 10)), minimum,
                       "a tiny request stops at the smallest frame")
        controller.close()
    }

    /// Closing frees the window: the controller lets go of it, and nothing keeps it once the autorelease pool of the close has
    /// drained, so the weak reference is nil.
    func testClosingTheWindowFreesTheViewsAndTheMainMenu() {
        weak var weakWindow: NSWindow? = nil
        autoreleasepool {
            let controller = makeController()
            controller.show(tab: .indicators)
            weakWindow = controller.currentWindow
            XCTAssertNotNil(NSApp.mainMenu, "Cmd-comma and Cmd-W need a menu while the window is open")
            XCTAssertEqual(NSApp.mainMenu?.items.first?.submenu?.items.first?.keyEquivalent, ",")
            XCTAssertEqual(NSApp.mainMenu?.items.first?.submenu?.items.first?.keyEquivalentModifierMask, .command)
            controller.close()
            XCTAssertNil(NSApp.mainMenu)
            XCTAssertNil(controller.currentWindow, "the controller lets go of the window")
        }
        XCTAssertNil(weakWindow, "the window is freed when it closes")
    }

    func testNoCoreHandleOpensNothing() {
        let controller = makeController(core: nil)
        controller.show(tab: .general)
        XCTAssertFalse(controller.isOpen)
    }

    /// The window floats from the moment it opens, so that when the system refuses the activation it is not ordered below the
    /// windows of the front app.
    func testTheWindowFloatsWhenItOpens() throws {
        let controller = makeController()
        controller.show(tab: .general)
        XCTAssertEqual(try XCTUnwrap(controller.currentWindow).level, .floating)
        controller.close()
    }

    /// Another app coming to the front ends the floating, so that app covers the window like any other window.
    func testTheWindowStopsFloatingWhenAnotherAppIsActivated() throws {
        let controller = makeController()
        controller.show(tab: .general)
        let window = try XCTUnwrap(controller.currentWindow)
        XCTAssertEqual(window.level, .floating, "the window floats before another app is activated")
        postActivation(of: try anotherRunningApplication())
        XCTAssertEqual(window.level, .normal)
        controller.close()
    }

    /// The activation of this app itself does not end the floating.
    func testTheWindowKeepsFloatingWhenTheAppItselfIsActivated() throws {
        let controller = makeController()
        controller.show(tab: .general)
        let window = try XCTUnwrap(controller.currentWindow)
        postActivation(of: NSRunningApplication.current)
        XCTAssertEqual(window.level, .floating)
        controller.close()
    }

    /// Choosing Settings again while the window is open floats it again, after another app had taken the front.
    func testShowingTheOpenWindowAgainFloatsItAgain() throws {
        let controller = makeController()
        controller.show(tab: .general)
        let window = try XCTUnwrap(controller.currentWindow)
        postActivation(of: try anotherRunningApplication())
        XCTAssertEqual(window.level, .normal, "another app took the front, so the window is at the normal level")
        controller.show(tab: .about)
        XCTAssertEqual(window.level, .floating)
        controller.close()
    }

    /// The first running application that is not this process.
    private func anotherRunningApplication() throws -> NSRunningApplication {
        let own = ProcessInfo.processInfo.processIdentifier
        return try XCTUnwrap(NSWorkspace.shared.runningApplications.first { $0.processIdentifier != own })
    }

    /// Posts the notification the system posts when `app` becomes the active application.
    private func postActivation(of app: NSRunningApplication) {
        NSWorkspace.shared.notificationCenter.post(name: NSWorkspace.didActivateApplicationNotification, object: NSWorkspace.shared,
                                                   userInfo: [NSWorkspace.applicationUserInfoKey: app])
    }

    func testTheWindowOpensOnTheGivenScreenCentered() throws {
        let controller = makeController()
        try XCTSkipUnless(!NSScreen.screens.isEmpty, "no screen is attached")
        let screen = try XCTUnwrap(NSScreen.screens.first)
        controller.show(tab: .general, on: screen)
        let window = try XCTUnwrap(controller.currentWindow)
        let expected = SettingsWindowController.centeredOrigin(size: window.frame.size, in: screen.visibleFrame)
        XCTAssertEqual(window.frame.origin.x, expected.x, accuracy: 1)
        XCTAssertEqual(window.frame.origin.y, expected.y, accuracy: 1)
        controller.close()
    }

    /// Choosing Settings again brings a minimized window back on the first try. A minimized window needs a real window on the
    /// screen, so the test is opt-in like the on-screen test above.
    func testReopeningBringsAMinimizedWindowBackOnTheFirstTry() throws {
        try XCTSkipUnless(ProcessInfo.processInfo.environment["VITALIS_RENDER_ONSCREEN"] == "1", "opt-in")
        let controller = makeController()
        controller.show(tab: .general)
        let window = try XCTUnwrap(controller.currentWindow)
        window.miniaturize(nil)
        RunLoop.current.run(until: Date().addingTimeInterval(0.6))
        XCTAssertTrue(window.isMiniaturized, "the window is minimized before the second show")
        controller.show(tab: .about)
        XCTAssertFalse(window.isMiniaturized, "the second show deminiaturizes the window")
        XCTAssertTrue(controller.currentWindow === window, "the same window")
        XCTAssertEqual(controller.currentTab, .about)
        controller.close()
    }

    func testAnAcceptedChangeTellsTheApp() throws {
        var told = 0
        let core = FakeSettingsCore()
        let model = SettingsModel(core: core, localization: Localization(language: .enUS, bundle: bundle),
                                  strings: SettingsStrings(language: .enUS, bundle: bundle), loginItem: FakeLoginItem(), onApplied: { told += 1 })
        model.setInterval(2)
        XCTAssertEqual(told, 1)
    }

    // MARK: Real core

    private func realCore(_ directory: URL) throws -> CoreBridge {
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        return try CoreBridge(options: CoreOptions(dataDirectory: directory, role: .resident))
    }

    private func temporaryDirectory() -> URL {
        FileManager.default.temporaryDirectory.appendingPathComponent("vitalis-settings-\(UUID().uuidString)", isDirectory: true)
    }

    func testAnIntervalPatchOnTheResidentHandleReadsBack() throws {
        let directory = temporaryDirectory()
        defer { try? FileManager.default.removeItem(at: directory) }
        let core = try realCore(directory)
        defer { core.close() }
        var told = 0
        let model = SettingsModel(core: core, localization: Localization(language: .enUS, bundle: bundle),
                                  strings: SettingsStrings(language: .enUS, bundle: bundle), loginItem: FakeLoginItem(), onApplied: { told += 1 })
        model.setInterval(5)
        XCTAssertEqual(told, 1)
        XCTAssertEqual(model.settings?.updateIntervalS, 5)
        XCTAssertEqual(try core.settings().updateIntervalS, 5)
        let file = try String(contentsOf: directory.appendingPathComponent("settings.json"), encoding: .utf8)
        XCTAssertTrue(file.contains("\"update_interval_s\": 5"), "the core wrote the file")
        model.restoreGeneral()
        XCTAssertEqual(model.settings?.updateIntervalS, 3, "the null patch gives back the default, 3 s on macOS")
    }

    func testTheRealCoreAcceptsExactlyTheStylesTheWindowOffers() throws {
        let directory = temporaryDirectory()
        defer { try? FileManager.default.removeItem(at: directory) }
        let core = try realCore(directory)
        defer { core.close() }
        let model = SettingsModel(core: core, localization: Localization(language: .enUS, bundle: bundle),
                                  strings: SettingsStrings(language: .enUS, bundle: bundle), loginItem: FakeLoginItem())
        for row in model.entryRows {
            // The shell offers the drawn styles and sends, for each, the string the core stores.
            for style in SettingsCatalog.everyStyle {
                let allowed = SettingsCatalog.isStyleAllowed(style, module: row.policy.module)
                let stored = SettingsCatalog.storedStyle(for: style, module: row.policy.module)
                XCTAssertEqual(stored != nil, allowed, "\(row.id) \(style): a stored string exists for each offered style")
                let sent = stored ?? style
                let list = SettingsPatch.setting("style_macos", to: sent, ofIndicator: row.id, in: rawIndicators(core))
                let result = try core.updateSettings(patch: SettingsPatch.indicators(list))
                if allowed {
                    XCTAssertEqual(result, .applied, "\(row.id) \(style) (stored as \(sent)) must be accepted")
                    XCTAssertNotEqual(sent, "columns", "columns is never sent")
                } else {
                    guard case .rejected(let error) = result else { return XCTFail("\(row.id) \(style) must be refused") }
                    XCTAssertEqual(error?.code, "invalid_value")
                }
            }
            // Every string the core stores for the module is accepted by the core and shown as one of the offered styles.
            for stored in SettingsCatalog.coreStyles(module: row.policy.module) {
                let list = SettingsPatch.setting("style_macos", to: stored, ofIndicator: row.id, in: rawIndicators(core))
                XCTAssertEqual(try core.updateSettings(patch: SettingsPatch.indicators(list)), .applied, "\(row.id) \(stored)")
                model.reload()
                XCTAssertEqual(model.entryRows.first { $0.id == row.id }?.style, MenuBarStyle.drawn(stored), "\(row.id) \(stored) is shown as its drawn style")
                XCTAssertTrue(SettingsCatalog.isStyleAllowed(MenuBarStyle.drawn(stored), module: row.policy.module), "\(row.id) \(stored)")
            }
        }
    }

    /// A ring on the SSD and a chart on the temperature are written to the file and read back by a new handle.
    func testARingOnTheSsdAndAChartOnTheTemperatureSurviveASaveAndAReload() throws {
        let directory = temporaryDirectory()
        defer { try? FileManager.default.removeItem(at: directory) }
        let core = try realCore(directory)
        let model = SettingsModel(core: core, localization: Localization(language: .enUS, bundle: bundle),
                                  strings: SettingsStrings(language: .enUS, bundle: bundle), loginItem: FakeLoginItem())
        model.setStyle("disk:0", "ring")
        model.setStyle("tmp", "chart")
        XCTAssertEqual(model.row("disk:0")?.style, "ring")
        XCTAssertEqual(model.row("tmp")?.style, "chart")
        core.close()

        let file = try JSONSerialization.jsonObject(with: Data(contentsOf: directory.appendingPathComponent("settings.json"))) as? [String: Any]
        let stored = (file?["indicators"] as? [[String: Any]]) ?? []
        XCTAssertEqual(stored.first { $0["id"] as? String == "disk:0" }?["style_macos"] as? String, "ring", "the file stores the ring")
        XCTAssertEqual(stored.first { $0["id"] as? String == "tmp" }?["style_macos"] as? String, "chart", "the file stores the chart")

        let reopened = try realCore(directory)
        defer { reopened.close() }
        let reloaded = SettingsModel(core: reopened, localization: Localization(language: .enUS, bundle: bundle),
                                     strings: SettingsStrings(language: .enUS, bundle: bundle), loginItem: FakeLoginItem())
        XCTAssertEqual(reloaded.row("disk:0")?.style, "ring")
        XCTAssertEqual(reloaded.row("tmp")?.style, "chart")
    }

    /// A file written before the memory lost `bars` still loads, and the memory shows its default, the chart.
    func testAStoredBarsOfTheMemoryLoadsAsTheChart() throws {
        let directory = temporaryDirectory()
        defer { try? FileManager.default.removeItem(at: directory) }
        let seed = try realCore(directory)
        var object = try XCTUnwrap(JSONSerialization.jsonObject(with: try seed.settingsJSON()) as? [String: Any])
        var indicators = try XCTUnwrap(object["indicators"] as? [[String: Any]])
        for index in indicators.indices where indicators[index]["id"] as? String == "mem" {
            indicators[index]["style_macos"] = "bars"
        }
        object["indicators"] = indicators
        seed.close()
        try JSONSerialization.data(withJSONObject: object).write(to: directory.appendingPathComponent("settings.json"))

        let core = try realCore(directory)
        defer { core.close() }
        let model = SettingsModel(core: core, localization: Localization(language: .enUS, bundle: bundle),
                                  strings: SettingsStrings(language: .enUS, bundle: bundle), loginItem: FakeLoginItem())
        XCTAssertEqual(model.row("mem")?.style, "chart", "a stored bars is shown as the chart")
        XCTAssertEqual(rawIndicators(core).first { $0["id"] as? String == "mem" }?["style_macos"] as? String, "chart", "the core falls back to the memory default on load")
    }

    /// The style a new indicator gets is the core's default, and the window's default is the same for every row.
    func testTheDefaultStylesOfTheWindowAreTheCoreDefaults() throws {
        let directory = temporaryDirectory()
        defer { try? FileManager.default.removeItem(at: directory) }
        let core = try realCore(directory)
        defer { core.close() }
        let model = SettingsModel(core: core, localization: Localization(language: .enUS, bundle: bundle),
                                  strings: SettingsStrings(language: .enUS, bundle: bundle), loginItem: FakeLoginItem())
        let stored = rawIndicators(core)
        for row in model.entryRows {
            let style = stored.first { $0["id"] as? String == row.id }?["style_macos"] as? String
            XCTAssertEqual(style, SettingsCatalog.defaultStyle(module: row.policy.module), row.id)
        }
    }

    private func rawIndicators(_ core: CoreBridge) -> [[String: Any]] {
        let object = try? JSONSerialization.jsonObject(with: core.settingsJSON()) as? [String: Any]
        return (object?["indicators"] as? [[String: Any]]) ?? []
    }

    func testTheRealCoreRefusesBadThresholdsAndTheWindowShowsTheError() throws {
        let directory = temporaryDirectory()
        defer { try? FileManager.default.removeItem(at: directory) }
        let core = try realCore(directory)
        defer { core.close() }
        let model = SettingsModel(core: core, localization: Localization(language: .enUS, bundle: bundle),
                                  strings: SettingsStrings(language: .enUS, bundle: bundle), loginItem: FakeLoginItem())
        XCTAssertFalse(model.setThreshold("cpu", .warn, text: "150"))
        XCTAssertEqual(model.failure?.message, "The warning threshold of Processor must be between 0 and 100.")
        XCTAssertEqual(model.row("cpu")?.warn, 70, "nothing changed")
        XCTAssertFalse(model.setThreshold("cpu", .crit, text: "10"))
        XCTAssertEqual(model.failure?.message, "The critical threshold of Processor must be at or above the warning threshold.")
        XCTAssertTrue(model.setThreshold("tmp", .warn, text: "90"), "temperatures go up to 120")
        XCTAssertNil(model.failure)
        XCTAssertFalse(model.setThreshold("tmp", .crit, text: "130"))
        XCTAssertEqual(model.failure?.message, "The critical threshold of Temperature must be between 0 and 120.")
    }

    func testTheRealCoreDisksFlowAndLatencyTarget() throws {
        let directory = temporaryDirectory()
        defer { try? FileManager.default.removeItem(at: directory) }
        let core = try realCore(directory)
        defer { core.close() }
        let model = SettingsModel(core: core, localization: Localization(language: .enUS, bundle: bundle),
                                  strings: SettingsStrings(language: .enUS, bundle: bundle), loginItem: FakeLoginItem())
        XCTAssertEqual(model.disks.count, 1)
        if model.addDiskState == .enabled {
            model.addDisk()
            XCTAssertNil(model.failure, model.failure?.message ?? "")
            XCTAssertEqual(model.disks.count, 2)
            XCTAssertNotNil(model.row("disk:1"))
            model.removeDisk(slot: 1)
            XCTAssertEqual(model.disks.count, 1)
            XCTAssertNil(model.row("disk:1"))
        }
        XCTAssertEqual(model.setLatencyHost("example.com"), .ok)
        XCTAssertEqual(model.latencyTarget, "example.com")
        model.setLatencyEnabled(true)
        XCTAssertTrue(model.latencyEnabled)
        model.setLatencyEnabled(false)
        model.setLatencyGateway()
        XCTAssertEqual(model.latencyTarget, "gateway")
        XCTAssertTrue(model.setDiskLabel(slot: 0, text: "Mac"))
        XCTAssertEqual(model.row("disk:0")?.label, "Mac")
        model.restoreIndicators()
        XCTAssertNil(model.failure)
        XCTAssertEqual(model.rows.map(\.id).first, "cpu")
    }

    // MARK: Size limits and content width (pure computations, no window)

    /// The window opens at or above its minimum size, and the page margin is the one the design gives. The window has no maximum
    /// size, so nothing caps it from above.
    func testTheWindowOpensInsideItsLimits() {
        let minimum = SettingsLayout.minimumSize
        let opening = SettingsLayout.windowSize
        XCTAssertLessThanOrEqual(minimum.width, opening.width)
        XCTAssertLessThanOrEqual(minimum.height, opening.height)
        XCTAssertEqual(SettingsLayout.pageSideMargin, 24, "the design's page padding")
    }

    /// At the opening width every page shows its full column and at least the page margin on each side. The window opens at its
    /// design size, so the columns are complete there, and a narrower window is covered by the width tests above.
    func testAtTheOpeningWidthEveryPageShowsItsFullColumn() {
        let pane = SettingsLayout.windowSize.width - SettingsLayout.sidebarWidth.ideal
        for tab in SettingsTab.allCases {
            XCTAssertEqual(SettingsLayout.contentWidth(forPaneWidth: pane, for: tab), SettingsLayout.formWidth(for: tab), accuracy: 1,
                           "\(tab) keeps its column")
            XCTAssertGreaterThanOrEqual(SettingsLayout.sideMargin(width: pane, for: tab), SettingsLayout.pageSideMargin, "\(tab) margins")
        }
    }

    /// The column is capped at the form's maximum width and is all of a narrower pane; the general pages stop at 560 pt and the
    /// Barra de menus page at 640 pt, however wide the window is.
    func testTheContentColumnIsCappedAndCenteredInTheDetailPane() {
        XCTAssertEqual(SettingsLayout.contentWidth(forPaneWidth: 500, for: .general), 500, "a narrow pane is all column")
        XCTAssertEqual(SettingsLayout.contentWidth(forPaneWidth: 1130, for: .general), 560, "the general column stops at 560 pt")
        XCTAssertEqual(SettingsLayout.contentWidth(forPaneWidth: 1130, for: .indicators), 640, "the menu bar column stops at 640 pt")
        XCTAssertEqual(SettingsLayout.contentWidth(forPaneWidth: -5, for: .general), 0, "never negative")
        for tab in SettingsTab.allCases {
            for width in stride(from: 300, through: 1400, by: 37) {
                let pane = CGFloat(width)
                let column = SettingsLayout.contentWidth(forPaneWidth: pane, for: tab)
                let margin = SettingsLayout.sideMargin(width: pane, for: tab)
                XCTAssertLessThanOrEqual(column, SettingsLayout.formWidth(for: tab), "\(tab) at \(width)")
                XCTAssertGreaterThanOrEqual(margin, 0, "\(tab) at \(width)")
                XCTAssertEqual(column + 2 * margin, pane, accuracy: 1, "the column and its margins fill the pane, \(tab) at \(width)")
            }
        }
    }

    /// The memory relief after a close returns normally and can run again; it has no output to check.
    func testMemoryReliefReturnsNormallyAfterAClose() {
        MemoryRelief.trim()
        MemoryRelief.trim()
    }
}

private extension String {
    func appendLine(to url: URL) throws {
        if let handle = try? FileHandle(forWritingTo: url) {
            handle.seekToEndOfFile()
            handle.write(Data(utf8))
            try handle.close()
        } else {
            try write(to: url, atomically: true, encoding: .utf8)
        }
    }
}
