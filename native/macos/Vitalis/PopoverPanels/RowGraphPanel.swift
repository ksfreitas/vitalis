import AppKit
import Combine
import SwiftUI

// The window of the floating row chart (architecture decision 9, FR-010 to FR-016, plan T048). It is a
// non-activating panel, a child of the popover's window, that hosts `RowGraphCard`. It owns no timer: the 200 ms
// close delay and the hover rules belong to the controller (`RowGraphHover`). While no chart is shown it holds no
// content: no hosting view, no model and no texts.

/// Placement of the chart window, apart from AppKit windows so that tests need no window server.
enum RowGraphPanelGeometry {
    /// The window frame for a card of `height` points: `RowGraphPlacement.frame` with the design width.
    static func frame(rowFrame: CGRect, panelFrame: CGRect, height: CGFloat, visibleFrame: CGRect) -> CGRect {
        RowGraphPlacement.frame(
            rowFrame: rowFrame,
            panelFrame: panelFrame,
            chartSize: CGSize(width: RowGraphLayout.windowWidth, height: height),
            screenFrame: visibleFrame
        )
    }

    /// The window level of the chart: one above the level of the window it is a child of (the popover).
    static func level(above parentLevel: NSWindow.Level) -> NSWindow.Level {
        NSWindow.Level(rawValue: parentLevel.rawValue + 1)
    }

    /// Used when no screen is known (a window that is not on a screen yet): large enough to never clamp.
    static let unboundedScreen = CGRect(x: -100_000, y: -100_000, width: 200_000, height: 200_000)
}

/// The content view of the chart window. It reports the pointer entering and leaving the window and takes the
/// first click, so the range buttons work although the window never becomes key.
private final class RowGraphContentView: NSView {
    var onPointerEntered: (() -> Void)?
    var onPointerExited: (() -> Void)?

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        // The area follows the visible rect, so it needs no update when the window changes size.
        addTrackingArea(NSTrackingArea(
            rect: .zero,
            options: [.activeAlways, .mouseEnteredAndExited, .inVisibleRect],
            owner: self,
            userInfo: nil
        ))
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("init(coder:) is not used")
    }

    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

    override func mouseEntered(with event: NSEvent) {
        onPointerEntered?()
    }

    override func mouseExited(with event: NSEvent) {
        onPointerExited?()
    }
}

/// The SwiftUI host. It takes the first click like its container: a click on a range button in a window that is
/// not key counts at once. It also tells the window when the card changes height.
private final class RowGraphHostingView: NSHostingView<RowGraphCard> {
    /// The ideal size of the card changed (the footer grows when the history reply arrives).
    var onContentSizeChange: (() -> Void)?

    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

    // SwiftUI calls this after it updated the content, whenever the ideal size of the card changed, so the
    // window needs no timer and no preference report to follow the card.
    override func invalidateIntrinsicContentSize() {
        super.invalidateIntrinsicContentSize()
        onContentSizeChange?()
    }
}

/// The floating chart window. Main thread only.
final class RowGraphPanel: NSPanel {
    /// The pointer entered the window.
    var onPointerEntered: (() -> Void)?
    /// The pointer left the window.
    var onPointerExited: (() -> Void)?

    /// The model of the chart that is shown; nil while hidden.
    private(set) var model: RowGraphModel?

    private var value: RowGraphValue?
    private var texts: PanelTexts?
    private var container: RowGraphContentView?
    private var hosting: RowGraphHostingView?
    private weak var anchorWindow: NSWindow?
    private var rowFrame = CGRect.zero
    private var panelFrame = CGRect.zero
    private var cardHeight: CGFloat = 0
    private var remeasureScheduled = false
    /// Follows the shown model: the card changes height when its history reply, range or footer change.
    private var modelChanges: AnyCancellable?

    // A chart never takes the keys: they stay with the panel (decision 11).
    override var canBecomeKey: Bool { false }
    override var canBecomeMain: Bool { false }

    /// A cheap window: it has no content until the first `show`.
    init() {
        super.init(
            contentRect: .zero,
            styleMask: [.nonactivatingPanel, .borderless],
            backing: .buffered,
            defer: true
        )
        isFloatingPanel = true
        becomesKeyOnlyIfNeeded = true
        hidesOnDeactivate = false
        isReleasedWhenClosed = false
        isOpaque = false
        backgroundColor = .clear
        // The system shadow follows the opaque shape of the card, so the window needs no padding for a drawn one.
        hasShadow = true
        animationBehavior = .none
        isMovable = false
        collectionBehavior = [.transient, .ignoresCycle]
    }

    // MARK: State

    /// True while the chart is on screen.
    var isShown: Bool { model != nil }

    /// The window frame on screen; `.zero` while hidden.
    var frameOnScreen: CGRect { isShown ? frame : .zero }

    // MARK: Show, move, hide

    /// Shows the chart of a row beside the panel, without activating the app. The window opens `model` and is the
    /// child of `parent` (the popover's window) one level above it.
    /// - Parameters:
    ///   - model: the chart of the row. A model for another row replaces the one shown, which is closed.
    ///   - valueText: the current value of the row for the header; `updateValueText` follows it.
    ///   - rowFrameOnScreen: the frame of the hovered or focused row, in screen coordinates.
    ///   - panelFrameOnScreen: the frame of the panel, in screen coordinates.
    func show(
        model: RowGraphModel,
        valueText: String,
        texts: PanelTexts,
        rowFrameOnScreen: CGRect,
        panelFrameOnScreen: CGRect,
        parent: NSWindow
    ) {
        if let current = anchorWindow, current !== parent { current.removeChildWindow(self) }
        anchorWindow = parent
        rowFrame = rowFrameOnScreen
        panelFrame = panelFrameOnScreen
        adopt(model: model, valueText: valueText, texts: texts)
        appearance = parent.effectiveAppearance
        place()
        if !(parent.childWindows ?? []).contains(self) {
            parent.addChildWindow(self, ordered: .above)
        }
        // After `addChildWindow`, which gives the child the level of its parent: the chart must sit above it.
        level = RowGraphPanelGeometry.level(above: parent.level)
        // Never `makeKeyAndOrderFront`: the app and the popover keep the focus.
        orderFront(nil)
    }

    /// Moves the chart to another row of the same panel without making a new window.
    func move(
        model: RowGraphModel,
        valueText: String,
        rowFrameOnScreen: CGRect,
        panelFrameOnScreen: CGRect
    ) {
        guard let texts, anchorWindow != nil else { return }
        rowFrame = rowFrameOnScreen
        panelFrame = panelFrameOnScreen
        adopt(model: model, valueText: valueText, texts: texts)
        place()
    }

    /// Changes the current value in the header.
    func updateValueText(_ text: String) {
        if value?.text != text { value?.text = text }
    }

    /// Asks the shown model for its history when it is due (the model keeps its own 10 s cadence). Call it on each
    /// tick while the chart is shown.
    func refresh(nowMs: UInt64 = PanelClock.nowMs()) {
        model?.refresh(nowMs: nowMs)
    }

    /// Hides the chart and frees its content: the window leaves its parent, the model is closed and the hosting
    /// view, the model and the texts are released. Calling it while hidden does nothing.
    func hide() {
        guard model != nil || contentView != nil else { return }
        model?.close()
        model = nil
        anchorWindow?.removeChildWindow(self)
        anchorWindow = nil
        orderOut(nil)
        contentView = nil
        hosting?.removeFromSuperview()
        hosting = nil
        container = nil
        value = nil
        texts = nil
        cardHeight = 0
        remeasureScheduled = false
        modelChanges = nil
        rowFrame = .zero
        panelFrame = .zero
    }

    // MARK: Private

    /// Puts the model in the card: opens it, closes the one it replaces and builds the content on first use.
    private func adopt(model newModel: RowGraphModel, valueText: String, texts newTexts: PanelTexts) {
        if let old = model, old !== newModel { old.close() }
        model = newModel
        texts = newTexts
        let headerValue = value ?? RowGraphValue(valueText)
        headerValue.text = valueText
        value = headerValue
        newModel.open()
        // The history reply decides the footer (one line without it, two lines with the minimum and the average),
        // so a change of the model is a reason to measure the card again. The measure runs after the change, on
        // the next turn of the main queue, once for any number of changes.
        modelChanges = newModel.objectWillChange.sink { [weak self] _ in self?.scheduleRemeasure() }

        let card = RowGraphCard(model: newModel, value: headerValue, texts: newTexts)
        if let hosting {
            hosting.rootView = card
        } else {
            let view = RowGraphHostingView(rootView: card)
            // The window sets the size of the view, but the ideal size of the card is the source of the window
            // height: with no intrinsic size the view has no fitting size and the first height would be a guess.
            view.sizingOptions = [.intrinsicContentSize]
            view.onContentSizeChange = { [weak self] in self?.scheduleRemeasure() }
            let box = RowGraphContentView(frame: .zero)
            box.onPointerEntered = { [weak self] in self?.onPointerEntered?() }
            box.onPointerExited = { [weak self] in self?.onPointerExited?() }
            view.autoresizingMask = [.width, .height]
            box.addSubview(view)
            hosting = view
            container = box
            contentView = box
        }
        // The first height is the fitting height of the card with the history it already has.
        measureCard()
        setAccessibilityLabel(newModel.title)
    }

    /// Reads the fitting height of the card. True when it changed.
    @discardableResult
    private func measureCard() -> Bool {
        let fitted = hosting?.fittingSize.height ?? 0
        guard fitted > 0, abs(fitted - cardHeight) >= 0.5 else { return false }
        cardHeight = fitted
        return true
    }

    /// Measures the card again on the next turn of the main queue and changes the window height when it differs,
    /// once for any number of requests before then. It does not rely on a SwiftUI size report: those come only from
    /// a display pass of SwiftUI, and a window that stays shorter than its card clips the footer.
    private func scheduleRemeasure() {
        guard isShown, !remeasureScheduled else { return }
        remeasureScheduled = true
        DispatchQueue.main.async { [weak self] in
            guard let self else { return }
            remeasureScheduled = false
            if isShown, measureCard() { place() }
        }
    }

    /// Sets the window frame from the row, the panel and the height of the card.
    private func place() {
        // Until the card has a height the window takes a plausible one; the next measure corrects it.
        let height = cardHeight > 0 ? cardHeight : 220
        let target = RowGraphPanelGeometry.frame(
            rowFrame: rowFrame,
            panelFrame: panelFrame,
            height: height,
            visibleFrame: visibleFrame()
        )
        if frame != target {
            setFrame(target, display: isVisible)
            container?.frame = CGRect(origin: .zero, size: target.size)
            hosting?.frame = CGRect(origin: .zero, size: target.size)
            invalidateShadow()
        }
    }

    /// The visible frame of the screen the panel is on.
    private func visibleFrame() -> CGRect {
        if let screen = anchorWindow?.screen { return screen.visibleFrame }
        if let screen = NSScreen.screens.first(where: { $0.frame.intersects(panelFrame) }) { return screen.visibleFrame }
        return NSScreen.main?.visibleFrame ?? RowGraphPanelGeometry.unboundedScreen
    }
}
