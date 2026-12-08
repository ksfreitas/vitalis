import AppKit

/// Entry point of the menu bar app. The app has no window and no Dock icon (`LSUIElement`), so a plain
/// `NSApplication` run loop with `AppDelegate` is all it needs; there is no SwiftUI scene to load.
@main
enum VitalisApp {
    static func main() {
        let application = NSApplication.shared
        let delegate = AppDelegate()
        application.delegate = delegate
        application.setActivationPolicy(.accessory)
        application.run()
        // `application.delegate` is a weak reference, so `delegate` is kept alive by this scope.
        withExtendedLifetime(delegate) {}
    }
}
