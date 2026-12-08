import AppKit

// MARK: - Launch options

/// Command line and environment of a launch.
struct LaunchOptions: Equatable {
    /// Terminate cleanly after this many seconds (`--exit-after <seconds>`). Used by tests.
    var exitAfter: TimeInterval?
    /// The data folder from `VITALIS_DATA_DIR`, when set and not empty.
    var dataDirectoryOverride: URL?

    static let dataDirectoryVariable = "VITALIS_DATA_DIR"

    /// Reads the options. An `--exit-after` without a positive number is ignored.
    static func parse(arguments: [String], environment: [String: String]) -> LaunchOptions {
        var options = LaunchOptions()
        if let flag = arguments.firstIndex(of: "--exit-after"), flag + 1 < arguments.count,
           let seconds = TimeInterval(arguments[flag + 1]), seconds > 0 {
            options.exitAfter = seconds
        }
        if let path = environment[dataDirectoryVariable], !path.isEmpty {
            options.dataDirectoryOverride = URL(fileURLWithPath: path, isDirectory: true)
        }
        return options
    }
}

/// Where the core keeps `settings.json`, `state.json` and `history.vtr`.
enum DataLocation {
    /// The override when there is one, else `~/Library/Application Support/Vitalis`. The folder is
    /// created when it does not exist.
    static func resolve(override: URL?, fileManager: FileManager = .default) throws -> URL {
        let directory: URL
        if let override {
            directory = override
        } else {
            let support = try fileManager.url(for: .applicationSupportDirectory, in: .userDomainMask, appropriateFor: nil, create: true)
            directory = support.appendingPathComponent("Vitalis", isDirectory: true)
        }
        try fileManager.createDirectory(at: directory, withIntermediateDirectories: true)
        return directory
    }
}

// MARK: - App delegate

/// The resident app: owns the core handle, the clock and the menu bar items (T131).
///
/// Everything here runs on the main thread, which is also the thread of the core handle. The timer
/// fires on the main queue, workspace notifications are delivered there, and the item clicks come from
/// AppKit on the same thread.
///
/// Public hooks for the phases built on top of this foundation:
/// - `core`: the handle, for popovers and settings (same thread only).
/// - `statusItems`: draws with `MenuBarRenderer`. `onActivate` is wired to `popover`.
/// - `popover`: the popover lifecycle (T132). The panels come from `makePanelFactory()`.
/// - `itemMenu`: Settings and About are enabled and open `settingsWindow` (M3).
/// - `reloadAfterSettingsChange()`: call after a settings patch is applied.
/// - `popoverVisibilityChanged(_:)`: called by `popover` when it opens and when it closes.
final class AppDelegate: NSObject, NSApplicationDelegate {
    private(set) var core: CoreBridge?
    let localization = Localization()
    private(set) var statusItems: StatusItemController!
    private(set) var itemMenu: ItemMenu!
    private(set) var popover: PopoverController!
    /// The disk rates of the mirrored disk chart, from the core history.
    private(set) var diskIO: DiskIOProvider!
    /// The settings window (M3). It uses the handle of this app and is freed when it closes.
    private(set) var settingsWindow: SettingsWindowController!
    /// The shell preferences: show in the Dock and the automatic update check (UserDefaults, never the core).
    private(set) var shell: ShellSettings!
    /// The screen of the menu bar item that was right-clicked last, where the settings window opens.
    private var menuScreen: NSScreen?
    /// The one item of an app whose core cannot open. It has Quit only.
    private var quitOnlyItem: NSStatusItem?

    private let launch: LaunchOptions
    private let timer = TickTimer()
    private let appNap = AppNapGate()
    private var activity = ActivityTracker()
    private var activityObserver: ActivityObserver?
    private var localeObserver: NSObjectProtocol?
    /// True when the handle can sample (the resident role). False when only the settings role exists.
    private var canSample = false
    private var intervalSeconds = IntervalRule.defaultValue
    /// True while a popover is open. The timer then runs at 1 s, whatever the update interval is.
    private var popoverOpen = false
    private var tickCount: UInt64 = 0
    private var lastTickFailed = false

    /// Drain the core's diagnostic lines every this many ticks. They are rare, so this is cheap.
    private static let diagnosticsEvery: UInt64 = 30

    override init() {
        launch = LaunchOptions.parse(arguments: CommandLine.arguments, environment: ProcessInfo.processInfo.environment)
        super.init()
    }

    // MARK: Lifecycle

    func applicationDidFinishLaunching(_ notification: Notification) {
        itemMenu = ItemMenu(localization: localization)
        diskIO = DiskIOProvider(source: { [weak self] in self?.core })
        statusItems = StatusItemController(localization: localization)
        let renderer = MenuBarRenderer(diskIO: { [weak diskIO] slot in diskIO?.io(for: slot) }, indicatorName: { [localization = self.localization] in localization.menuBarNetworkLabel($0) })
        statusItems.presenter = renderer
        statusItems.menuProvider = { [weak self] in
            // The click that opens the menu belongs to the item's window, so its screen is where the window opens.
            self?.menuScreen = NSApp.currentEvent?.window?.screen
            return self?.itemMenu.makeMenu()
        }
        MainActor.assumeIsolated {
            shell = ShellSettings(store: UserDefaultsPreferenceStore(), dock: DockPresenter(application: NSApp))
        }
        settingsWindow = SettingsWindowController(
            core: { [weak self] in self?.core },
            localization: localization,
            shell: { [unowned self] in self.shell },
            onApplied: { [weak self] in self?.reloadAfterSettingsChange() }
        )
        itemMenu.isSettingsEnabled = true
        itemMenu.isAboutEnabled = true
        itemMenu.onSettings = { [weak self] in self?.showSettings(tab: .general) }
        itemMenu.onAbout = { [weak self] in self?.showSettings(tab: .about) }
        popover = PopoverController(
            statusItems: statusItems,
            localization: localization,
            factory: makePanelFactory(),
            coreProvider: { [weak self] in self?.core },
            onVisibilityChanged: { [weak self] open in self?.popoverVisibilityChanged(open) }
        )
        statusItems.onActivate = { [weak self] indicator in self?.popover.activate(indicator: indicator) }

        openCore()
        reloadLayout()
        reloadInterval()
        MainActor.assumeIsolated {
            // The automatic update check runs from the tick below: no timer of its own, and no request while it is off.
            if let core { shell.attach(updater: AutoUpdateChecker(model: UpdateCheckModel(core: core), store: shell.store)) }
            // The bundle starts as an accessory app (LSUIElement); the Dock preference is applied here.
            shell.applyDockAtLaunch()
        }

        activityObserver = ActivityObserver(
            onBegin: { [weak self] reason in self?.activityBegan(reason) },
            onEnd: { [weak self] reason in self?.activityEnded(reason) }
        )
        localeObserver = NotificationCenter.default.addObserver(forName: NSLocale.currentLocaleDidChangeNotification, object: nil, queue: .main) { [weak self] _ in
            guard let core = self?.core else { return }
            do {
                try core.setLocale(NumberSeparators())
            } catch {
                DiagnosticLog.error("locale not set in the core: \(error)")
            }
        }

        if canSample {
            tick()
            startTimer()
        }
        if let seconds = launch.exitAfter {
            DispatchQueue.main.asyncAfter(deadline: .now() + seconds) {
                NSApp.terminate(nil)
            }
        }
    }

    /// Opens the settings window on `tab`, on the screen of the item that was clicked.
    func showSettings(tab: SettingsTab) {
        // AppKit calls the menu actions on the main thread.
        MainActor.assumeIsolated { settingsWindow.show(tab: tab, on: menuScreen) }
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { false }

    func applicationWillTerminate(_ notification: Notification) {
        // Before the handle closes, so `setPanel(none)` still reaches the core, and the window never outlives it.
        MainActor.assumeIsolated { settingsWindow?.close() }
        popover?.closeIfOpen(forQuit: true)
        timer.stop()
        appNap.setPopoverOpen(false)
        if let localeObserver { NotificationCenter.default.removeObserver(localeObserver) }
        activityObserver = nil
        statusItems?.removeAll()
        if let quitOnlyItem { NSStatusBar.system.removeStatusItem(quitOnlyItem) }
        if let core {
            drainDiagnostics(core)
            // Destroying the handle flushes history and state.
            core.close()
        }
        core = nil
    }

    // MARK: Core

    /// Creates the resident handle. When the core has no sampler on this platform, a settings-role
    /// handle still gives the layout, and the app shows its items without values. When neither role opens,
    /// the app shows one item whose menu has Quit only. Nothing retries: the next launch tries again.
    private func openCore() {
        let directory: URL
        do {
            directory = try DataLocation.resolve(override: launch.dataDirectoryOverride)
        } catch {
            DiagnosticLog.error("data folder unavailable: \(error)")
            showQuitOnlyItem()
            return
        }
        for role in [CoreRole.resident, .settings] {
            do {
                core = try CoreBridge(options: CoreOptions(dataDirectory: directory, role: role))
                canSample = role == .resident
                DiagnosticLog.app("core \(CoreBridge.coreVersion) opened as \(role.rawValue)")
                return
            } catch {
                DiagnosticLog.error("core \(role.rawValue) not available: \(error)")
            }
        }
        DiagnosticLog.error("no core role opened; the menu bar shows Quit only")
        showQuitOnlyItem()
    }

    /// The item of an app without a core: its menu has Quit only, so the app can still be closed from the menu bar.
    private func showQuitOnlyItem() {
        let item = NSStatusBar.system.statusItem(withLength: NSStatusItem.variableLength)
        item.button?.title = localization.string("app.name")
        let menu = NSMenu()
        let quit = NSMenuItem(title: localization.string("menu.quit"), action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        quit.target = NSApp
        menu.addItem(quit)
        item.menu = menu
        quitOnlyItem = item
    }

    /// The factory of the popover contents.
    private func makePanelFactory() -> PanelContentFactory {
        ModulePanelFactory(localization: localization)
    }

    private func reloadLayout() {
        guard let core else { return }
        do {
            let layout = try core.layout()
            diskIO.setLayout(layout)
            // An open popover closes when its item goes away or when every item is rebuilt (its anchor
            // button is replaced).
            let ids = StatusItemFusion.fuse(slots: layout.slots).map(\.id)
            let plan = StatusItemPlan.make(old: statusItems.indicatorIDs, new: ids)
            popover?.layoutChanged(remaining: plan == .rebuild ? [] : Set(ids))
            statusItems.apply(layout: layout)
        } catch {
            DiagnosticLog.error("layout not available: \(error)")
        }
    }

    private func reloadInterval() {
        guard let core else { return }
        do {
            let settings = try core.settings()
            intervalSeconds = Int(TickTimerRule.interval(forSettingsSeconds: settings.updateIntervalS))
        } catch {
            DiagnosticLog.error("settings not read for the interval: \(error)")
        }
    }

    /// Reads the settings again after a patch was applied: new layout, new interval, and the timer is
    /// armed again when the interval changed.
    func reloadAfterSettingsChange() {
        let before = intervalSeconds
        diskIO.settingsChanged()
        reloadLayout()
        reloadInterval()
        if canSample, !activity.isPaused, intervalSeconds != before {
            startTimer()
        }
    }

    /// Tells the app that a popover is open (true) or that the last one closed (false). While one is
    /// open the app asks the system to keep it responsive, and the timer runs at 1 s; otherwise App Nap
    /// may run and the timer uses the update interval setting.
    func popoverVisibilityChanged(_ open: Bool) {
        appNap.setPopoverOpen(open)
        guard open != popoverOpen else { return }
        popoverOpen = open
        // Only a running clock changes pace: a paused app or a settings-only handle has no timer.
        guard canSample, !activity.isPaused else { return }
        startTimer()
        if open {
            // The popover shows the last frame; take a fresh sample right after it appears instead of waiting one interval.
            DispatchQueue.main.async { [weak self] in
                guard let self, self.popoverOpen else { return }
                self.tick()
            }
        }
    }

    // MARK: Clock

    private func startTimer() {
        timer.start(interval: TickTimerRule.interval(forSettingsSeconds: intervalSeconds, popoverOpen: popoverOpen)) { [weak self] in
            self?.tick()
        }
    }

    private func tick() {
        guard let core, canSample, !activity.isPaused else { return }
        do {
            let frame = try core.tick()
            if lastTickFailed { DiagnosticLog.app("tick works again") }
            lastTickFailed = false
            if frame.layoutRevision != statusItems.layout?.layoutRevision {
                reloadLayout()
            }
            diskIO.tickBegan(monotonicMs: UInt64(ProcessInfo.processInfo.systemUptime * 1000))
            statusItems.apply(frame: frame)
            popover.refreshIfOpen()
        } catch {
            if !lastTickFailed { DiagnosticLog.error("tick failed: \(error)") }
            lastTickFailed = true
        }
        tickCount &+= 1
        MainActor.assumeIsolated { _ = shell.updater?.tickIfDue() }
        if tickCount % AppDelegate.diagnosticsEvery == 0 { drainDiagnostics(core) }
    }

    private func drainDiagnostics(_ core: CoreBridge) {
        guard core.isOpen else { return }
        do {
            for line in try core.drainDiagnostics() { DiagnosticLog.core(line) }
        } catch {
            DiagnosticLog.error("core diagnostics not drained: \(error)")
        }
    }

    // MARK: Activity

    private func activityBegan(_ reason: PauseReason) {
        guard activity.begin(reason) == .pause else { return }
        // Close first, so `setPanel(none)` reaches the core before it is told `PAUSED`.
        popover.closeIfOpen()
        timer.stop()
        do {
            try core?.setActivity(.paused)
        } catch {
            DiagnosticLog.error("pause not set in the core: \(error)")
        }
    }

    private func activityEnded(_ reason: PauseReason) {
        guard activity.end(reason) == .resume else { return }
        do {
            try core?.setActivity(.active)
        } catch {
            DiagnosticLog.error("resume not set in the core: \(error)")
        }
        // The disk answer may have been loaded before the pause, and the Mac may have slept since, so it is dropped before the first tick.
        // This comes before the guard, so the answer is dropped even when no tick runs now.
        diskIO.invalidate()
        guard canSample else { return }
        // A fresh deadline and one tick; the missed ticks are not replayed.
        tick()
        startTimer()
    }
}
