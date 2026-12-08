import AppKit

/// The right-click menu of a menu bar item: Settings, About and Quit (T135 skeleton).
///
/// Settings and About are disabled until the app gives them an action: the app delegate sets
/// `isSettingsEnabled` and `isAboutEnabled` together with `onSettings` and `onAbout` (phase M3).
final class ItemMenu: NSObject {
    /// Off until the app wires the settings window.
    var isSettingsEnabled = false
    /// Off until the app wires the About tab.
    var isAboutEnabled = false

    var onSettings: () -> Void
    var onAbout: () -> Void
    var onQuit: () -> Void

    private let localization: Localization

    init(localization: Localization,
         onSettings: @escaping () -> Void = {},
         onAbout: @escaping () -> Void = {},
         onQuit: @escaping () -> Void = { NSApp.terminate(nil) }) {
        self.localization = localization
        self.onSettings = onSettings
        self.onAbout = onAbout
        self.onQuit = onQuit
        super.init()
    }

    /// Builds a new menu with the current enabled flags.
    func makeMenu() -> NSMenu {
        let menu = NSMenu()
        // Items are enabled by the flags below, not by the responder chain.
        menu.autoenablesItems = false

        let settings = NSMenuItem(title: localization.string("menu.settings"), action: #selector(settingsChosen), keyEquivalent: ",")
        settings.target = self
        settings.isEnabled = isSettingsEnabled
        menu.addItem(settings)

        let about = NSMenuItem(title: localization.string("menu.about"), action: #selector(aboutChosen), keyEquivalent: "")
        about.target = self
        about.isEnabled = isAboutEnabled
        menu.addItem(about)

        menu.addItem(.separator())

        let quit = NSMenuItem(title: localization.string("menu.quit"), action: #selector(quitChosen), keyEquivalent: "q")
        quit.target = self
        quit.isEnabled = true
        menu.addItem(quit)
        return menu
    }

    @objc private func settingsChosen() { onSettings() }
    @objc private func aboutChosen() { onAbout() }
    @objc private func quitChosen() { onQuit() }
}
