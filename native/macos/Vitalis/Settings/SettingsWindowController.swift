import AppKit
import Darwin
import SwiftUI

/// The settings window (T136): one window in the style of the macOS System Settings, opened from the right-click menu of an
/// item. It opens at `SettingsLayout.openingSize` on its screen and has no maximum size; it never shrinks below
/// `SettingsLayout.minimumSize`.
///
/// There is one instance. Opening it again brings the open window to the front, on the requested tab. Closing it frees the
/// window, the views and the model, so nothing of the window stays resident while it is closed. The core handle is the one
/// of the app, so every change goes through the app's own handle and no second process is involved.
@MainActor
final class SettingsWindowController: NSObject, NSWindowDelegate {
    private var window: NSWindow?
    private var model: SettingsModel?
    private var navigation: SettingsNavigation?
    private var installedMenu = false

    private let core: () -> SettingsCore?
    private let localization: Localization
    private let loginItem: () -> LoginItemService
    private let transport: () -> UpdateTransport
    private let shell: @MainActor () -> ShellSettings
    private let bundle: Bundle
    private let onApplied: () -> Void

    /// - Parameters:
    ///   - core: the handle of the app, read when the window opens.
    ///   - onApplied: called after an accepted patch (the app reads the layout and the interval again).
    init(core: @escaping () -> SettingsCore?, localization: Localization, bundle: Bundle = .main,
         loginItem: @escaping () -> LoginItemService = { LoginItemServices.make() },
         transport: @escaping () -> UpdateTransport = { URLSessionUpdateTransport() },
         shell: @escaping @MainActor () -> ShellSettings = { ShellSettings.inert() },
         onApplied: @escaping () -> Void = {}) {
        self.core = core
        self.localization = localization
        self.bundle = bundle
        self.loginItem = loginItem
        self.transport = transport
        self.shell = shell
        self.onApplied = onApplied
        super.init()
    }

    /// True while the window exists.
    var isOpen: Bool { window != nil }
    /// The open window (for tests).
    var currentWindow: NSWindow? { window }
    /// The tab on screen, or nil while the window is closed.
    var currentTab: SettingsTab? { navigation?.tab }

    // MARK: Position

    /// The origin that centers a window of `size` on the visible area of a screen.
    nonisolated static func centeredOrigin(size: CGSize, in visibleFrame: CGRect) -> CGPoint {
        CGPoint(x: (visibleFrame.midX - size.width / 2).rounded(), y: (visibleFrame.midY - size.height / 2).rounded())
    }

    // MARK: Show and close

    /// Opens the window on `tab`, centered on `screen` (the screen of the menu bar item that opened it), or brings the
    /// open one to the front. Does nothing when the app has no core handle.
    func show(tab: SettingsTab, on screen: NSScreen? = nil) {
        if let window, let navigation {
            navigation.select(tab)
            bringToFront(window)
            return
        }
        guard let core = core() else {
            DiagnosticLog.error("settings window not opened: no core handle")
            return
        }
        let strings = SettingsStrings(language: localization.language, bundle: bundle)
        let shell = shell()
        let model = SettingsModel(core: core, localization: localization, strings: strings, loginItem: loginItem(),
                                  transport: transport(), shell: shell, updates: shell.updater?.model, onApplied: onApplied)
        let navigation = SettingsNavigation(tab: tab)
        let host = NSHostingController(rootView: SettingsRootView(model: model, navigation: navigation))
        // The minimum size of the window follows the minimum frame of the view (SettingsLayout.minimumSize). Nothing else of the
        // view sizes the window: the user resizes it above that minimum.
        host.sizingOptions = [.minSize]

        // The visible area of the screen is read first, so the window never opens larger than the screen it opens on.
        let visible = (screen ?? NSScreen.main ?? NSScreen.screens.first)?.visibleFrame
        let size = visible.map { SettingsLayout.openingSize(visible: $0.size) } ?? SettingsLayout.windowSize
        // The sidebar runs under the title bar, as in System Settings, so the content extends under the toolbar.
        let window = NSWindow(contentRect: NSRect(origin: .zero, size: size),
                              styleMask: [.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView], backing: .buffered, defer: false)
        window.title = strings.string("settings.window.title")
        window.isReleasedWhenClosed = false
        window.contentViewController = host
        window.setContentSize(size)
        window.contentMinSize = SettingsLayout.minimumSize
        window.collectionBehavior = [.moveToActiveSpace]
        window.delegate = self
        window.setAccessibilityLabel(strings.string("settings.window.title"))
        if let visible {
            window.setFrameOrigin(SettingsWindowController.centeredOrigin(size: window.frame.size, in: visible))
        } else {
            window.center()
        }
        self.window = window
        self.model = model
        self.navigation = navigation
        installMainMenu(strings: strings)
        window.makeKeyAndOrderFront(nil)
        // SwiftUI opens the sidebar at its minimum width; the ideal width is the one the window starts with. The user still drags it
        // between the minimum and the maximum.
        window.contentView?.layoutSubtreeIfNeeded()
        if let split = SettingsWindowController.splitView(in: window.contentView) {
            split.setPosition(SettingsLayout.sidebarWidth.ideal, ofDividerAt: 0)
        }
        bringToFront(window)
    }

    /// Brings `window` to the front on the first try, also when the app is hidden, the window is miniaturized or another app is
    /// active. A menu bar app is not active when its menu item runs, and `makeKeyAndOrderFront` alone neither deminiaturizes the
    /// window nor raises it above the windows of other apps, so the order is: unhide, deminiaturize, float (ADR 0025), activate,
    /// order front regardless, make key. A click on a menu item can arrive while the status item menu is still closing, and an
    /// activation requested at that moment can be lost, so a second attempt runs on the next turn of the main queue, unless the
    /// first one already made the window key in an active app.
    func bringToFront(_ window: NSWindow) {
        if NSApp.isHidden { NSApp.unhide(nil) }
        if window.isMiniaturized { window.deminiaturize(nil) }
        // Floats until another app is activated (ADR 0025): when the system refuses the activation, a window at the normal level is
        // ordered below the windows of the front app.
        window.level = .floating
        startObservingActivations()
        NSApp.activate()
        window.orderFrontRegardless()
        window.makeKeyAndOrderFront(nil)
        // The explicit @MainActor keeps the closure on the isolation of this class, as ShellSettings does for its deferred work.
        Task { @MainActor [weak window] in
            guard let window, window.isVisible, !(NSApp.isActive && window.isKeyWindow) else { return }
            NSApp.activate()
            window.orderFrontRegardless()
            window.makeKeyAndOrderFront(nil)
        }
    }

    /// The split view that holds the sidebar and the page.
    static func splitView(in view: NSView?) -> NSSplitView? {
        guard let view else { return nil }
        if let split = view as? NSSplitView { return split }
        for sub in view.subviews { if let found = splitView(in: sub) { return found } }
        return nil
    }

    /// The width of the sidebar column now (for tests), or nil while the window is closed.
    var sidebarWidth: CGFloat? {
        SettingsWindowController.splitView(in: window?.contentView)?.arrangedSubviews.first?.frame.width
    }

    /// Closes the window, if it is open.
    func close() {
        window?.close()
    }

    func windowWillClose(_ notification: Notification) {
        guard let closing = notification.object as? NSWindow, closing === window else { return }
        stopObservingActivations()
        removeMainMenu()
        // Frees the views and the model: nothing stays resident while the window is closed.
        closing.delegate = nil
        closing.contentViewController = nil
        window = nil
        model = nil
        navigation = nil
        // After the autorelease pool of this event has drained, return the freed pages. Skipped if the window opened again.
        Task { @MainActor [weak self] in
            guard let self, self.window == nil else { return }
            MemoryRelief.trim()
        }
    }

    /// Watches for another app coming to the front, only while the window floats.
    private func startObservingActivations() {
        stopObservingActivations()
        NSWorkspace.shared.notificationCenter.addObserver(self, selector: #selector(applicationActivated(_:)),
                                                          name: NSWorkspace.didActivateApplicationNotification, object: nil)
    }

    private func stopObservingActivations() {
        NSWorkspace.shared.notificationCenter.removeObserver(self, name: NSWorkspace.didActivateApplicationNotification, object: nil)
    }

    /// The user went to another app: the window goes back to the normal level, so that app covers it.
    @objc private func applicationActivated(_ notification: Notification) {
        let activated = notification.userInfo?[NSWorkspace.applicationUserInfoKey] as? NSRunningApplication
        guard let activated, activated.processIdentifier != ProcessInfo.processInfo.processIdentifier else { return }
        window?.level = .normal
        stopObservingActivations()
    }

    /// Holds a live resize to the frame size of `SettingsLayout.minimumSize`. AppKit applies the content minimum too, but the content
    /// minimum can be reset, so the frame is held to it here as well. The window has no maximum, so a larger request is kept.
    func windowWillResize(_ sender: NSWindow, to frameSize: NSSize) -> NSSize {
        let minimum = sender.frameRect(forContentRect: NSRect(origin: .zero, size: SettingsLayout.minimumSize)).size
        return NSSize(width: max(frameSize.width, minimum.width), height: max(frameSize.height, minimum.height))
    }

    // MARK: Main menu

    /// A small main menu while the window is open, so Cmd-comma and Cmd-W work in an app that has no menu of its own.
    private func installMainMenu(strings: SettingsStrings) {
        guard NSApp.mainMenu == nil else { return }
        let mainMenu = NSMenu()
        let appItem = NSMenuItem()
        let appMenu = NSMenu()
        let settings = NSMenuItem(title: localization.string("menu.settings"), action: #selector(openGeneral), keyEquivalent: ",")
        settings.target = self
        appMenu.addItem(settings)
        let close = NSMenuItem(title: strings.string("settings.window.close"), action: #selector(NSWindow.performClose(_:)), keyEquivalent: "w")
        appMenu.addItem(close)
        appItem.submenu = appMenu
        mainMenu.addItem(appItem)
        NSApp.mainMenu = mainMenu
        installedMenu = true
    }

    private func removeMainMenu() {
        guard installedMenu else { return }
        NSApp.mainMenu = nil
        installedMenu = false
    }

    @objc private func openGeneral() {
        show(tab: .general)
    }
}

/// Returns the free pages of the default malloc zone to the system, after a window or a popover and its views have been released.
enum MemoryRelief {
    /// Asks the default zone to release its free pages. It has no visible output. Call it once per close, on the main thread,
    /// and never while a window is open.
    static func trim() {
        _ = malloc_zone_pressure_relief(nil, 0)
    }
}
