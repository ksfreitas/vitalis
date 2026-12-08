import AppKit
import SwiftUI

// The two preferences that belong to the macOS shell and not to the core: show the app in the Dock, and check for
// updates by itself. They live in UserDefaults, behind a store protocol so the tests never touch the real domain.

// MARK: - Store

enum ShellPreferenceKey {
    /// Show Vitalis in the Dock. Off by default: the app lives in the menu bar.
    static let showInDock = "showInDock"
    /// Check for updates by itself. On by default (ADR 0006, amendment).
    static let autoUpdateCheck = "autoUpdateCheck"
    /// The time of the last automatic attempt, so the next one is at least six hours later.
    static let lastUpdateAttempt = "lastUpdateAttempt"
}

protocol PreferenceStore: AnyObject {
    func bool(forKey key: String) -> Bool
    func set(_ value: Bool, forKey key: String)
    func date(forKey key: String) -> Date?
    func set(_ value: Date?, forKey key: String)
}

/// The store of the app: `UserDefaults`.
final class UserDefaultsPreferenceStore: PreferenceStore {
    private let defaults: UserDefaults

    init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
        // Registered defaults are never written to disk and apply only while the key is unset, so a stored choice wins.
        defaults.register(defaults: [ShellPreferenceKey.autoUpdateCheck: true])
    }

    func bool(forKey key: String) -> Bool { defaults.bool(forKey: key) }
    func set(_ value: Bool, forKey key: String) { defaults.set(value, forKey: key) }
    func date(forKey key: String) -> Date? { defaults.object(forKey: key) as? Date }
    func set(_ value: Date?, forKey key: String) {
        if let value { defaults.set(value, forKey: key) } else { defaults.removeObject(forKey: key) }
    }
}

/// The store of tests and of a window with no shell around it: nothing outside the process changes.
final class InMemoryPreferenceStore: PreferenceStore {
    private var bools: [String: Bool] = [:]
    private var dates: [String: Date] = [:]

    init() {}

    func bool(forKey key: String) -> Bool { bools[key] ?? false }
    func set(_ value: Bool, forKey key: String) { bools[key] = value }
    func date(forKey key: String) -> Date? { dates[key] }
    func set(_ value: Date?, forKey key: String) { dates[key] = value }
}

// MARK: - Dock

/// The part of `NSApplication` the Dock preference uses, so the tests use a fake application.
@MainActor
protocol ActivationPolicyApplying: AnyObject {
    @discardableResult func setActivationPolicy(_ activationPolicy: NSApplication.ActivationPolicy) -> Bool
    var applicationIconImage: NSImage! { get set }
}

extension NSApplication: ActivationPolicyApplying {}

enum DockPolicy {
    /// The activation policy of the preference: a Dock icon (`regular`) or the menu bar only (`accessory`). The bundle keeps
    /// `LSUIElement`, so the app starts as `accessory` and applies the preference at launch.
    static func policy(showInDock: Bool) -> NSApplication.ActivationPolicy {
        showInDock ? .regular : .accessory
    }
}

/// Applies the Dock preference to the application, live.
@MainActor
final class DockPresenter {
    private let application: ActivationPolicyApplying
    private let icon: @MainActor () -> NSImage?

    /// - Parameter icon: the picture of the Dock icon, made only when the icon is shown. The bundle has no icon file.
    init(application: ActivationPolicyApplying, icon: @escaping @MainActor () -> NSImage? = { VitalisAppIcon.image(side: 512) }) {
        self.application = application
        self.icon = icon
    }

    func apply(showInDock: Bool) {
        application.setActivationPolicy(DockPolicy.policy(showInDock: showInDock))
        if showInDock, let image = icon() { application.applicationIconImage = image }
    }
}

// MARK: - Automatic update check

/// When the automatic update check may run.
enum AutoUpdatePolicy {
    /// At most one request in this time (six hours).
    static let minimumInterval: TimeInterval = 6 * 60 * 60

    /// True when the check is on and no attempt was made in the last six hours. A clock that went back counts as due.
    static func isDue(enabled: Bool, lastAttempt: Date?, now: Date) -> Bool {
        guard enabled else { return false }
        guard let lastAttempt else { return true }
        let elapsed = now.timeIntervalSince(lastAttempt)
        return elapsed >= minimumInterval || elapsed < 0
    }
}

/// The automatic update check. The app tick calls `tickIfDue()`; there is no timer of its own. Each pass is one date
/// comparison until a check is due. With the check off nothing is read from the core and nothing is sent. The request itself is
/// the manual flow of `UpdateCheckModel`: the core gives the URL (none while the build has no repository, and then no request).
@MainActor
final class AutoUpdateChecker {
    let model: UpdateCheckModel
    private let store: PreferenceStore
    private let clock: () -> Date
    private(set) var isEnabled: Bool
    private var running = false

    init(model: UpdateCheckModel, store: PreferenceStore, clock: @escaping () -> Date = Date.init) {
        self.model = model
        self.store = store
        self.clock = clock
        isEnabled = store.bool(forKey: ShellPreferenceKey.autoUpdateCheck)
    }

    var lastAttempt: Date? { store.date(forKey: ShellPreferenceKey.lastUpdateAttempt) }

    func setEnabled(_ enabled: Bool) {
        isEnabled = enabled
        store.set(enabled, forKey: ShellPreferenceKey.autoUpdateCheck)
    }

    /// Called from the tick. Starts the check when it is due and returns its task (the tests wait for it).
    @discardableResult
    func tickIfDue() -> Task<Void, Never>? {
        guard isEnabled, !running, AutoUpdatePolicy.isDue(enabled: isEnabled, lastAttempt: lastAttempt, now: clock()) else { return nil }
        running = true
        // The attempt is recorded before the request, so a failure or a missing repository also waits six hours.
        store.set(clock(), forKey: ShellPreferenceKey.lastUpdateAttempt)
        return Task { @MainActor [weak self] in
            guard let self else { return }
            await self.model.check()
            self.running = false
        }
    }
}

// MARK: - The shell preferences as the window sees them

/// The state of the two shell preferences, and what applying them does. One per app; the window reads and writes it.
@MainActor
final class ShellSettings: ObservableObject {
    @Published private(set) var showInDock: Bool
    @Published private(set) var autoUpdate: Bool
    @Published private(set) var lastAttempt: Date?

    let store: PreferenceStore
    private let dock: DockPresenter
    private(set) var updater: AutoUpdateChecker?

    init(store: PreferenceStore = InMemoryPreferenceStore(), dock: DockPresenter) {
        self.store = store
        self.dock = dock
        showInDock = store.bool(forKey: ShellPreferenceKey.showInDock)
        autoUpdate = store.bool(forKey: ShellPreferenceKey.autoUpdateCheck)
        lastAttempt = store.date(forKey: ShellPreferenceKey.lastUpdateAttempt)
    }

    /// A shell that changes nothing outside the process (tests and a window opened without an app around it).
    static func inert() -> ShellSettings {
        ShellSettings(store: InMemoryPreferenceStore(), dock: DockPresenter(application: InertApplication(), icon: { nil }))
    }

    /// Applies the stored Dock preference. Called once at launch.
    func applyDockAtLaunch() {
        if showInDock { dock.apply(showInDock: true) }
    }

    /// Gives the shell the checker that the app tick drives, once the core handle exists.
    func attach(updater: AutoUpdateChecker) {
        self.updater = updater
    }

    func setShowInDock(_ on: Bool) {
        guard on != showInDock else { return }
        showInDock = on
        store.set(on, forKey: ShellPreferenceKey.showInDock)
        dock.apply(showInDock: on)
    }

    func setAutoUpdate(_ on: Bool) {
        guard on != autoUpdate else { return }
        autoUpdate = on
        if let updater {
            updater.setEnabled(on)
        } else {
            store.set(on, forKey: ShellPreferenceKey.autoUpdateCheck)
        }
    }

    /// Reads the time of the last automatic attempt again (the About page shows it).
    func refreshLastAttempt() {
        lastAttempt = updater?.lastAttempt ?? store.date(forKey: ShellPreferenceKey.lastUpdateAttempt)
    }
}

/// An application that records nothing and changes nothing.
@MainActor
final class InertApplication: ActivationPolicyApplying {
    private(set) var policy: NSApplication.ActivationPolicy = .accessory
    var applicationIconImage: NSImage!

    func setActivationPolicy(_ activationPolicy: NSApplication.ActivationPolicy) -> Bool {
        policy = activationPolicy
        return true
    }
}

// MARK: - Website

/// The page the About page opens. Only an address the build defines: the key `VitalisWebsite` of Info.plist, else the GitHub page
/// of the repository the core checks for updates. A build that defines neither has no website, and the button stays hidden.
enum WebsiteLink {
    static let infoKey = "VitalisWebsite"

    static func url(infoValue: String?, updateRequestURL: URL?) -> URL? {
        if let infoValue, let url = URL(string: infoValue.trimmingCharacters(in: .whitespacesAndNewlines)),
           url.scheme == "https", url.host?.isEmpty == false {
            return url
        }
        // `https://api.github.com/repos/<owner>/<repo>/releases/latest` names the repository page.
        guard let request = updateRequestURL, request.scheme == "https", request.host == "api.github.com" else { return nil }
        let parts = request.pathComponents.filter { $0 != "/" }
        guard parts.count >= 3, parts[0] == "repos" else { return nil }
        return URL(string: "https://github.com/\(parts[1])/\(parts[2])")
    }
}
