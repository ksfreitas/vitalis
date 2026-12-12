import AppKit

// The popover of a menu bar item (T132, FR-017).
//
// A click on an item, or Enter or Space on a focused one, opens a transient popover for the module of
// that indicator. A click outside, Esc or a second click on the same item closes it. A click on another
// item switches the module. Hover opens nothing: the item's tooltip is the only hover feedback.
//
// The pieces, from the pure ones to the AppKit ones:
// - `PopoverStateMachine`: the transitions, as a pure value type with explicit effects.
// - `PopoverSession`: runs the effects in order against the core's panel API and a presenter.
// - `PopoverController`: owns the single `NSPopover` and plugs the session into the status items.
// - `PanelContentFactory`: what builds the content of a module (the panels come from another file).

// MARK: - Target

/// The item that the popover belongs to.
struct PopoverTarget: Equatable {
    /// The indicator id of the item, for example `net.down`.
    let indicator: String
    /// The module code of the layout slot, for example `net`. It is what `vt_set_panel` takes.
    let module: String
}

// MARK: - State machine

/// Something that happens to the popover.
enum PopoverEvent: Equatable {
    /// The user activated an item (mouse, Enter or Space).
    case click(PopoverTarget)
    /// The user activated the item that is open. Same as `click` of the open target.
    case clickSame
    /// The system dismissed the transient popover because of a click outside it.
    case clickOutside
    /// The Escape key.
    case esc
    /// Sampling pauses (sleep, screens off, session inactive).
    case pause
    /// The layout changed. `remaining` holds the indicators whose items keep the same button. Pass an
    /// empty set when every item was rebuilt, because the popover's anchor button is gone.
    case layoutRemoved(remaining: Set<String>)
    /// The app quits.
    case terminate
}

/// What the owner must do, in this order.
enum PopoverEffect: Equatable {
    /// `vt_set_panel(module)` or `vt_set_panel(NULL)`.
    case setPanel(String?)
    /// Show the popover of a target.
    case show(PopoverTarget)
    /// Close the popover. `returnFocus` moves the keyboard focus back to the item's button.
    case hide(returnFocus: Bool)
    /// A popover is open (true) or the last one closed (false); drives App Nap.
    case visibility(Bool)
}

/// The open and close rules. Pure: time comes in as a parameter and the answer is a list of effects.
struct PopoverStateMachine {
    enum State: Equatable {
        case closed
        case open(PopoverTarget)
    }

    /// A click on the item that a click outside just closed is that same click: no reopen. Seconds.
    static let reopenGuard: TimeInterval = 0.3

    private(set) var state: State = .closed
    private var dismissed: (indicator: String, at: TimeInterval)?

    var openTarget: PopoverTarget? {
        if case .open(let target) = state { return target }
        return nil
    }

    mutating func handle(_ event: PopoverEvent, now: TimeInterval) -> [PopoverEffect] {
        switch (state, event) {
        case (.closed, .click(let target)):
            if let dismissed, dismissed.indicator == target.indicator, now - dismissed.at <= Self.reopenGuard {
                self.dismissed = nil
                return []
            }
            dismissed = nil
            state = .open(target)
            return [.visibility(true), .setPanel(target.module), .show(target)]

        case (.open(let current), .click(let target)):
            dismissed = nil
            if target.indicator == current.indicator { return closeEffects(returnFocus: true) }
            state = .open(target)
            return [.hide(returnFocus: false), .setPanel(target.module), .show(target)]

        case (.open, .clickSame), (.open, .esc):
            dismissed = nil
            return closeEffects(returnFocus: true)

        case (.open(let current), .clickOutside):
            // AppKit already closed the popover.
            dismissed = (current.indicator, now)
            state = .closed
            return [.setPanel(nil), .visibility(false)]

        case (.open, .pause), (.open, .terminate):
            return closeEffects(returnFocus: false)

        case (.open(let current), .layoutRemoved(let remaining)):
            return remaining.contains(current.indicator) ? [] : closeEffects(returnFocus: false)

        default:
            return []
        }
    }

    /// Back to closed without effects (the owner failed to open).
    mutating func reset() {
        state = .closed
        dismissed = nil
    }

    private mutating func closeEffects(returnFocus: Bool) -> [PopoverEffect] {
        state = .closed
        return [.hide(returnFocus: returnFocus), .setPanel(nil), .visibility(false)]
    }
}

// MARK: - Session

/// The part of the core that the popover needs.
protocol PanelCoreAPI {
    /// `vt_set_panel`: the module whose panel-only sources the planner adds, or nil for none.
    func setPanel(_ module: String?) throws
}

extension CoreBridge: PanelCoreAPI {}

/// What the session asks the user interface to do.
protocol PopoverPresenting: AnyObject {
    func show(_ target: PopoverTarget)
    func hide(returnFocus: Bool)
    func visibilityChanged(_ open: Bool)
}

/// Runs the effects of the state machine in order. Main thread only, like the core handle.
final class PopoverSession {
    private var machine = PopoverStateMachine()
    private let panel: PanelCoreAPI
    private weak var presenter: PopoverPresenting?
    private let clock: () -> TimeInterval
    /// Receives a line when the core refuses a panel change.
    var onError: (String) -> Void = { _ in }

    init(panel: PanelCoreAPI, presenter: PopoverPresenting, clock: @escaping () -> TimeInterval = { ProcessInfo.processInfo.systemUptime }) {
        self.panel = panel
        self.presenter = presenter
        self.clock = clock
    }

    var openTarget: PopoverTarget? { machine.openTarget }
    var isOpen: Bool { machine.openTarget != nil }

    func handle(_ event: PopoverEvent) {
        let effects = machine.handle(event, now: clock())
        for effect in effects {
            switch effect {
            case .setPanel(let module):
                do {
                    try panel.setPanel(module)
                } catch {
                    onError("panel \(module ?? "none") refused: \(error)")
                    // A popover must not stay open on a module the planner does not serve.
                    guard module != nil else { continue }
                    machine.reset()
                    do {
                        try panel.setPanel(nil)
                    } catch {
                        DiagnosticLog.error("panel none refused after a refused panel: \(error)")
                    }
                    presenter?.visibilityChanged(false)
                    return
                }
            case .show(let target):
                presenter?.show(target)
            case .hide(let returnFocus):
                presenter?.hide(returnFocus: returnFocus)
            case .visibility(let open):
                presenter?.visibilityChanged(open)
            }
        }
    }
}

// MARK: - Content

/// The content of one popover: its view controller and what refreshes it.
struct PanelContent {
    let viewController: NSViewController
    /// Called once after the panel opens and after every tick while it stays open. It reads
    /// `core.panelDetails()` or the latest frame and updates the views. Main thread.
    let refresh: () -> Void
    /// The host of the floating row chart, when the panel has rows with a history. The controller gives it the
    /// popover window and tells it when the popover closes.
    var rowGraph: RowGraphHoverHost? = nil
}

/// Builds the content of a module's popover. The real panels implement this protocol.
protocol PanelContentFactory {
    /// - Parameters:
    ///   - module: the module code of the layout slot (`cpu`, `gpu`, `mem`, `disk`, `net`, `tmp`).
    ///   - indicator: the indicator id of the clicked item (for example `net.down`).
    ///   - core: the handle, already told `setPanel(module)`. Use it from the main thread only.
    func makeContent(module: String, indicator: String, core: CoreBridge) -> PanelContent
}

/// The size rules of the popover.
enum PopoverLayout {
    static let width: CGFloat = 340
    static let defaultHeight: CGFloat = 120
    static let heightRange: ClosedRange<CGFloat> = 64...720

    /// The content's own preferred height wins, then the height its layout needs, then a default.
    static func height(preferred: CGFloat, fitting: CGFloat) -> CGFloat {
        let chosen = preferred > 0 ? preferred : (fitting > 0 ? fitting : defaultHeight)
        return min(max(chosen, heightRange.lowerBound), heightRange.upperBound)
    }
}

// MARK: - Host view controller

/// The root view of the popover: takes Escape and gives VoiceOver one element to land on.
final class PanelHostView: NSView {
    var onEscape: () -> Void = {}

    override var acceptsFirstResponder: Bool { true }

    override func keyDown(with event: NSEvent) {
        if event.keyCode == 53 {
            onEscape()
        } else {
            super.keyDown(with: event)
        }
    }

    override func cancelOperation(_ sender: Any?) {
        onEscape()
    }
}

/// Wraps the content of a module: fixed width, Esc handling and the accessibility label.
final class PanelHostViewController: NSViewController {
    private let content: NSViewController
    private let onEscape: () -> Void
    private let label: String
    private let roleDescription: String
    private var sizeObservation: NSKeyValueObservation?
    /// Called when the content asks for another height (a list grew or shrank) while it is shown.
    var onWantedHeightChange: ((CGFloat) -> Void)?

    init(content: NSViewController, label: String, roleDescription: String, onEscape: @escaping () -> Void) {
        self.content = content
        self.label = label
        self.roleDescription = roleDescription
        self.onEscape = onEscape
        super.init(nibName: nil, bundle: nil)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    override func loadView() {
        let host = PanelHostView()
        host.onEscape = onEscape
        host.setAccessibilityElement(true)
        host.setAccessibilityRole(.group)
        host.setAccessibilityLabel(label)
        host.setAccessibilityRoleDescription(roleDescription)
        view = host

        addChild(content)
        let inner = content.view
        inner.translatesAutoresizingMaskIntoConstraints = false
        host.addSubview(inner)
        let width = inner.widthAnchor.constraint(equalToConstant: PopoverLayout.width)
        width.priority = NSLayoutConstraint.Priority(999)
        NSLayoutConstraint.activate([
            width,
            inner.leadingAnchor.constraint(equalTo: host.leadingAnchor),
            inner.trailingAnchor.constraint(equalTo: host.trailingAnchor),
            inner.topAnchor.constraint(equalTo: host.topAnchor),
            inner.bottomAnchor.constraint(equalTo: host.bottomAnchor),
        ])
        // A SwiftUI panel (`sizingOptions = [.preferredContentSize]`) updates this size as its content changes.
        sizeObservation = content.observe(\.preferredContentSize, options: []) { [weak self] _, _ in
            guard let self else { return }
            self.onWantedHeightChange?(self.wantedHeight)
        }
    }

    /// The height the content wants at the popover width.
    var wantedHeight: CGFloat {
        // The content reports its size once its view exists.
        loadViewIfNeeded()
        return PopoverLayout.height(preferred: content.preferredContentSize.height, fitting: view.fittingSize.height)
    }

    override func cancelOperation(_ sender: Any?) {
        onEscape()
    }
}

// MARK: - Controller

/// Owns the single `NSPopover` of the app. Main thread only.
final class PopoverController: NSObject, NSPopoverDelegate, PopoverPresenting {
    private struct Shown {
        let target: PopoverTarget
        let content: PanelContent
    }

    /// Builds the content of a module. Replace it to plug in the real panels.
    var factory: PanelContentFactory

    private let statusItems: StatusItemController
    private let localization: Localization
    private let coreProvider: () -> CoreBridge?
    private let onVisibilityChanged: (Bool) -> Void
    private let popover = NSPopover()
    private var session: PopoverSession!
    private var shown: Shown?
    /// Closes that this controller started and whose `popoverDidClose` has not arrived yet.
    private var pendingOwnCloses = 0

    /// - Parameters:
    ///   - coreProvider: the current handle. Nil while the core is not open (no popover then).
    ///   - onVisibilityChanged: true when a popover opens, false when it closes (App Nap gate).
    init(statusItems: StatusItemController,
         localization: Localization,
         factory: PanelContentFactory,
         coreProvider: @escaping () -> CoreBridge?,
         onVisibilityChanged: @escaping (Bool) -> Void) {
        self.statusItems = statusItems
        self.localization = localization
        self.factory = factory
        self.coreProvider = coreProvider
        self.onVisibilityChanged = onVisibilityChanged
        super.init()
        popover.behavior = .transient
        popover.animates = false
        popover.delegate = self
        session = PopoverSession(panel: LazyCorePanel(provider: coreProvider), presenter: self)
        session.onError = { DiagnosticLog.error($0) }
    }

    /// True while the popover is open.
    var isOpen: Bool { session.isOpen }

    // MARK: Entry points

    /// An item was activated by mouse, Enter or Space.
    func activate(indicator: String) {
        guard let module = statusItems.module(forIndicator: indicator) else { return }
        session.handle(.click(PopoverTarget(indicator: indicator, module: module)))
    }

    /// Refreshes the open content. Call after each tick. Free when no popover is open.
    func refreshIfOpen() {
        guard session.isOpen else { return }
        shown?.content.refresh()
    }

    /// Closes the popover on pause and sleep, and at quit (`forQuit`).
    func closeIfOpen(forQuit: Bool = false) {
        session.handle(forQuit ? .terminate : .pause)
    }

    /// Tells the controller that the layout is about to change. Pass the indicators that keep their
    /// button, or an empty set when every item is rebuilt.
    func layoutChanged(remaining: Set<String>) {
        session.handle(.layoutRemoved(remaining: remaining))
    }

    // MARK: PopoverPresenting

    func show(_ target: PopoverTarget) {
        guard let core = coreProvider(), let button = statusItems.button(forIndicator: target.indicator) else {
            session.handle(.clickSame)
            return
        }
        let content = factory.makeContent(module: target.module, indicator: target.indicator, core: core)
        let name = localization.panelTitle(module: target.module, indicator: target.indicator)
        let host = PanelHostViewController(
            content: content.viewController,
            label: name,
            roleDescription: NSLocalizedString("popover.role", tableName: "Popover", bundle: .main, comment: ""),
            onEscape: { [weak self] in self?.escapePressed() }
        )
        popover.contentViewController = host
        popover.contentSize = NSSize(width: PopoverLayout.width, height: host.wantedHeight)
        host.onWantedHeightChange = { [weak self, weak host] height in
            guard let self, let host, self.popover.contentViewController === host else { return }
            self.popover.contentSize = NSSize(width: PopoverLayout.width, height: height)
        }
        shown = Shown(target: target, content: content)
        // The chart is a child window of the popover's window (RowGraphPanel).
        content.rowGraph?.parentWindow = { [weak self] in self?.popover.contentViewController?.view.window }

        // The app is an agent app: it must be active for the popover to take keys (Esc).
        NSApp.activate()
        popover.show(relativeTo: button.bounds, of: button, preferredEdge: .minY)
        if let window = host.view.window {
            window.setAccessibilityLabel(name)
            window.makeFirstResponder(host.view)
        }
        NSAccessibility.post(element: host.view, notification: .focusedUIElementChanged)
        content.refresh()
    }

    func hide(returnFocus: Bool) {
        let target = shown?.target
        if popover.isShown {
            pendingOwnCloses += 1
            popover.close()
        }
        releaseContent()
        if returnFocus, let target {
            statusItems.focusButton(forIndicator: target.indicator)
        }
    }

    func visibilityChanged(_ open: Bool) {
        onVisibilityChanged(open)
    }

    /// Esc closes the floating chart first and the key is consumed; a second Esc closes the popover as before.
    private func escapePressed() {
        if shown?.content.rowGraph?.handleKey(.escape) == true { return }
        session.handle(.esc)
    }

    // MARK: NSPopoverDelegate

    /// Risk R1 (ADR 0020, specs/archived/popup-history-storage/architecture.md): the floating chart is a non-activating
    /// child window of the transient popover, and AppKit may count a click in it as a click outside the popover,
    /// which would close both and make the range buttons of the chart unusable. While a chart is shown, a click
    /// whose event window is the chart window, or whose pointer is inside the chart's frame, keeps the popover
    /// open. Every other click closes it as before. The popover stays `.transient`.
    func popoverShouldClose(_ popover: NSPopover) -> Bool {
        guard let graph = shown?.content.rowGraph else { return true }
        return graph.shouldClosePopover(eventWindow: NSApp.currentEvent?.window, mouseOnScreen: NSEvent.mouseLocation)
    }

    func popoverDidClose(_ notification: Notification) {
        if pendingOwnCloses > 0 {
            pendingOwnCloses -= 1
            return
        }
        // The system closed it: a click outside.
        releaseContent()
        session.handle(.clickOutside)
    }

    private func releaseContent() {
        // The chart goes with the popover: its window, its timer and its model are released.
        shown?.content.rowGraph?.popoverClosed()
        shown = nil
        // Free the panel views now; the popover builds new ones on the next open.
        DispatchQueue.main.async { [weak self] in
            guard let self, !self.popover.isShown else { return }
            self.popover.contentViewController = nil
            // The views are gone: return their pages to the system. Skipped above if the popover opened again.
            MemoryRelief.trim()
        }
    }
}

/// Reaches the core handle at call time, so the controller never keeps a closed handle.
private struct LazyCorePanel: PanelCoreAPI {
    let provider: () -> CoreBridge?

    func setPanel(_ module: String?) throws {
        guard let core = provider() else { throw CoreError.closed }
        try core.setPanel(module)
    }
}
