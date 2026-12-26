import AppKit
import Combine
import SwiftUI

// The glue between the rows of a panel and the floating row chart (plan T049 and T050, architecture decisions 9
// and 11). The rows (views) only report that the pointer or the keyboard focus entered or left them, with their
// screen frame; `RowGraphHoverHost` runs the hover rules (`RowGraphHover`), keeps the chart's own range
// (`RowGraphRange`), builds the `RowGraphModel` and drives the chart window through `RowGraphPresenting`.
//
// Lightness: the host holds no timer and no window until a row with a history is hovered or focused. One one-shot
// timer exists only while the chart is closing (the 200 ms delay of FR-014) and is cancelled at once otherwise.
// The chart window is created on the first hover of a popover and released when the popover closes.

// MARK: - Row identity and lookup

extension PanelDetails {
    /// The `history` member of the numbers entry `key`; nil when the row has no floating chart.
    func rowHistory(_ key: String) -> RowHistory? {
        numbers.first { $0.key == key }?.history
    }
}

extension GpuEntry {
    /// The id of the chart of a field of this GPU (`gpu0.clock`); nil when the field has no history.
    func graphID(field: String) -> String? {
        history[field] != nil ? "gpu\(slot).\(field)" : nil
    }
}

extension DiskEntry {
    /// The id of the chart of the used space of this disk, the row of the disk list; nil without history.
    var usedGraphID: String? {
        history["used"] != nil ? "disk.\(id).used" : nil
    }
}

extension PanelTexts {
    /// The name of a disk in the list: its label, or the module name when it has none.
    func diskName(_ disk: DiskEntry) -> String {
        disk.label.isEmpty ? localization.moduleName("disk") : disk.label
    }

    /// The used space of a disk row, `63%`, or the em dash.
    func diskUsedText(_ disk: DiskEntry) -> String {
        disk.usedPercent.map { PanelFormat.chartValue(Float($0), decimals: 0, suffix: "%", separators: separators) } ?? PanelFormat.dash
    }
}

/// What the chart needs to know about a row: its name, its current value and the series behind it.
struct RowGraphRowInfo: Equatable {
    let id: String
    let title: String
    let valueText: String
    let history: RowHistory
    /// The color of a series without a role: the color of the row (the panel color, or the GPU color).
    let colorSlot: Int
    /// How a rate (unit 3) of this row is written: the automatic binary rate of the disk rows, or the unit of the
    /// Network panel for a network row.
    let rate: RowRateUnit
}

/// Finds a row by its id in the latest details of a panel. Pure: the same texts the panel draws are used, so the
/// chart's header agrees with the row. It is called only when a row is hovered or focused and, while a chart is
/// open, on each panel refresh.
enum RowGraphRows {
    /// The GPU fields that have a chart: the field of the card, its row label and its text.
    private static let gpuFields: [(field: String, labelKey: String, text: (GpuEntry) -> String?)] = [
        ("usage", "panel.gpu.row.usage", { $0.usageText }),
        ("vram", "panel.gpu.row.vram_used", { $0.vramUsedText }),
        ("temperature", "panel.gpu.row.temperature", { $0.temperatureText }),
        ("clock", "panel.gpu.row.clock", { $0.clockText }),
        ("power", "panel.gpu.row.power", { $0.powerText }),
    ]

    /// The unit of the rates of a row: the Network panel's for the network module, the automatic binary rate for
    /// every other module (the disk read and write rows, like the core's `format_rate`). The two must agree with
    /// the text of the row, because the chart reads like the row (FR-012).
    static func rateUnit(module: String, networkRate: RowRateUnit) -> RowRateUnit {
        module == "net" ? networkRate : .automatic
    }

    /// The row `id`, or nil when it does not exist or has no history (a row that lost its chart).
    /// - Parameter networkRate: the unit of the Network panel, used by the rows of the network module only.
    static func info(
        for id: String, module: String, details: PanelDetails, disk: DiskEntry?, texts: PanelTexts, panelColorSlot: Int,
        networkRate: RowRateUnit
    ) -> RowGraphRowInfo? {
        let rate = rateUnit(module: module, networkRate: networkRate)
        var rows = texts.numberRows(module: module, details: details, disk: disk)
        if module == "tmp" { rows += texts.fanRows(details: details) + texts.powerRows(details: details) }
        if let row = rows.first(where: { $0.graphID == id }), let history = row.history {
            return RowGraphRowInfo(id: id, title: row.label, valueText: row.value, history: history, colorSlot: panelColorSlot, rate: rate)
        }
        if module == "gpu" {
            for gpu in details.gpus {
                for item in gpuFields where gpu.graphID(field: item.field) == id {
                    guard let history = gpu.history[item.field] else { continue }
                    let slot = ChartMath.lineSlots[Swift.min(Swift.max(gpu.slot, 0), ChartMath.lineSlots.count - 1)]
                    return RowGraphRowInfo(
                        id: id,
                        title: "\(texts.gpuLabel(gpu.slot)), \(texts.strings.string(item.labelKey))",
                        valueText: item.text(gpu) ?? PanelFormat.dash,
                        history: history,
                        colorSlot: slot,
                        rate: rate
                    )
                }
            }
        }
        if module == "disk", let found = details.disks.first(where: { $0.usedGraphID == id }), let history = found.history["used"] {
            return RowGraphRowInfo(
                id: id, title: texts.diskName(found), valueText: texts.diskUsedText(found), history: history, colorSlot: panelColorSlot, rate: rate
            )
        }
        return nil
    }
}

// MARK: - Ports

/// The chart window as the host sees it. `RowGraphPanelPresenter` is the real one; tests use a fake.
protocol RowGraphPresenting: AnyObject {
    var isShown: Bool { get }
    /// The window frame on screen; `.zero` while hidden.
    var frameOnScreen: CGRect { get }
    func show(model: RowGraphModel, valueText: String, rowFrame: CGRect)
    func move(model: RowGraphModel, valueText: String, rowFrame: CGRect)
    func updateValueText(_ text: String)
    func refresh(nowMs: UInt64)
    func hide()
    /// Speaks `text` to VoiceOver. The chart window never becomes key, so a focused row cannot read the chart's
    /// figures from the window; the host announces the summary when the chart opens and when its range changes.
    func announce(_ text: String)
    /// True when `window` is the chart window.
    func owns(_ window: NSWindow?) -> Bool
}

/// The one-shot timer of the close delay. At most one is pending.
protocol RowGraphTimer: AnyObject {
    /// Fires `action` once after `milliseconds`, replacing a pending one.
    func schedule(afterMs milliseconds: Int, action: @escaping () -> Void)
    /// Drops the pending timer, if any.
    func cancel()
}

/// A `DispatchSourceTimer` that fires once on the main queue. It exists only between `schedule` and its firing or
/// `cancel`.
final class DispatchRowGraphTimer: RowGraphTimer {
    private var source: DispatchSourceTimer?

    func schedule(afterMs milliseconds: Int, action: @escaping () -> Void) {
        cancel()
        let timer = DispatchSource.makeTimerSource(queue: .main)
        timer.schedule(deadline: .now() + .milliseconds(Swift.max(milliseconds, 0)), leeway: .milliseconds(5))
        timer.setEventHandler { [weak self] in
            self?.source = nil
            timer.cancel()
            action()
        }
        source = timer
        timer.resume()
    }

    func cancel() {
        source?.cancel()
        source = nil
    }

    deinit { cancel() }
}

/// The real chart window: a `RowGraphPanel` that is the child of the popover's window.
final class RowGraphPanelPresenter: RowGraphPresenting {
    private let panel = RowGraphPanel()
    private let texts: PanelTexts
    private let parent: () -> NSWindow?

    init(texts: PanelTexts, parent: @escaping () -> NSWindow?, onPointer: @escaping (_ entered: Bool) -> Void) {
        self.texts = texts
        self.parent = parent
        panel.onPointerEntered = { onPointer(true) }
        panel.onPointerExited = { onPointer(false) }
    }

    var isShown: Bool { panel.isShown }
    var frameOnScreen: CGRect { panel.frameOnScreen }

    func show(model: RowGraphModel, valueText: String, rowFrame: CGRect) {
        guard let window = parent() else { return }
        panel.show(model: model, valueText: valueText, texts: texts, rowFrameOnScreen: rowFrame, panelFrameOnScreen: window.frame, parent: window)
    }

    func move(model: RowGraphModel, valueText: String, rowFrame: CGRect) {
        guard let window = parent() else { return }
        panel.move(model: model, valueText: valueText, rowFrameOnScreen: rowFrame, panelFrameOnScreen: window.frame)
    }

    func updateValueText(_ text: String) { panel.updateValueText(text) }
    func refresh(nowMs: UInt64) { panel.refresh(nowMs: nowMs) }
    func hide() { panel.hide() }

    func announce(_ text: String) {
        // At the default priority, so it queues after the speech of the focus change that opened the chart.
        NSAccessibility.post(element: NSApplication.shared, notification: .announcementRequested, userInfo: [.announcement: text])
    }

    func owns(_ window: NSWindow?) -> Bool { window != nil && window === panel }
}

// MARK: - Host

/// Runs the floating chart of one popover. Main thread only, like the core handle.
final class RowGraphHoverHost: ObservableObject {
    /// The row whose chart is shown (open or closing), for the rows to highlight.
    @Published private(set) var activeRow: String?

    /// The VoiceOver hint of a row that opens a chart.
    let accessibilityHint: String
    /// The window of the popover; the chart is its child. Set by the controller.
    var parentWindow: () -> NSWindow? = { nil }

    private let resolver: (String) -> RowGraphRowInfo?
    private let panelRange: () -> PanelRange
    private let source: PanelDataSource
    private let clock: () -> Int
    private let timer: RowGraphTimer
    private let presenterFactory: ((RowGraphHoverHost) -> RowGraphPresenting)?
    private let texts: PanelTexts
    private let rangeMemory: RowGraphRangeMemory

    private(set) var hover = RowGraphHover()
    private(set) var model: RowGraphModel?
    private var range: RowGraphRange
    private var presenter: RowGraphPresenting?
    private var anchors: [String: RowGraphAnchor] = [:]
    private var pendingFrame: CGRect?
    /// The frame of the row the chart was placed for, kept to reopen on the same row when its meaning changes.
    private var shownFrame = CGRect.zero
    private var armedDeadline: Int?
    /// True once the popover started to close for good: no event opens a chart after that.
    private var isClosing = false

    /// - Parameters:
    ///   - resolver: finds a row of the open panel by id; nil when it has no history.
    ///   - panelRange: the range of the panel right now. Read once each time a chart opens on a row.
    ///   - source: the core, for the chart's history queries.
    ///   - texts: the panel texts, for the chart window and the hint.
    ///   - clock: monotonic milliseconds; tests drive it by hand.
    ///   - presenterFactory: makes the chart window on the first hover; nil for the real one.
    ///   - rangeMemory: the range last picked in a floating chart, shared by all charts of the app run; tests
    ///     pass their own.
    init(
        resolver: @escaping (String) -> RowGraphRowInfo?,
        panelRange: @escaping () -> PanelRange,
        source: PanelDataSource,
        texts: PanelTexts,
        clock: @escaping () -> Int = { Int(PanelClock.nowMs()) },
        timer: RowGraphTimer = DispatchRowGraphTimer(),
        presenterFactory: ((RowGraphHoverHost) -> RowGraphPresenting)? = nil,
        rangeMemory: RowGraphRangeMemory = .shared
    ) {
        self.resolver = resolver
        self.panelRange = panelRange
        self.source = source
        self.texts = texts
        self.clock = clock
        self.timer = timer
        self.presenterFactory = presenterFactory
        self.rangeMemory = rangeMemory
        self.accessibilityHint = texts.strings.string("panel.rowgraph.a11y.hint")
        self.range = RowGraphRange(panelRange: panelRange())
    }

    // MARK: Pure rule (risk R1)

    /// Whether a click that AppKit counts as "outside" must close the transient popover. A click in the chart
    /// window (a child window of the popover) must not: the range buttons live there (ADR 0020, risk R1).
    static func shouldCloseForClick(chartShown: Bool, eventInsideChart: Bool) -> Bool {
        !(chartShown && eventInsideChart)
    }

    // MARK: State

    /// True while a chart is on screen (open or closing).
    var isChartShown: Bool { hover.isShown && (presenter?.isShown ?? false) }

    /// The answer of `popoverShouldClose`: false for a click in the chart window, true for any other click.
    func shouldClosePopover(eventWindow: NSWindow?, mouseOnScreen: CGPoint) -> Bool {
        let inside = presenter.map { $0.owns(eventWindow) || $0.frameOnScreen.contains(mouseOnScreen) } ?? false
        return Self.shouldCloseForClick(chartShown: isChartShown, eventInsideChart: inside)
    }

    // MARK: Events from the rows

    /// The pointer entered or left a row. `frame` is the row's frame on screen when it entered.
    func rowHovered(_ id: String, frame: CGRect, entered: Bool) {
        if entered {
            // A row without history never opens a chart (FR-011).
            guard resolver(id) != nil else { return }
            send(.pointerEntersRow(id), frame: frame)
        } else {
            send(.pointerLeavesRow(id))
        }
    }

    /// A row got or lost the keyboard focus.
    func rowFocused(_ id: String, frame: CGRect, entered: Bool) {
        if entered {
            guard resolver(id) != nil else { return }
            send(.rowFocused(id), frame: frame)
        } else {
            send(.rowBlurred(id))
        }
    }

    /// The same, with the frame of the row read from the row's registered anchor (the disk list, where the list
    /// holds the focus and the selected row stands for the focused one).
    func rowFocused(_ id: String, entered: Bool) {
        rowFocused(id, frame: entered ? (anchors[id]?.screenFrame() ?? .zero) : .zero, entered: entered)
    }

    /// The pointer entered or left the chart window.
    func chartPointer(entered: Bool) {
        send(entered ? .pointerEntersChart : .pointerLeavesChart)
    }

    /// A key reached the panel. Returns true when the chart consumed it: Left and Right change the chart's range
    /// on a focused row with an open chart, and Esc closes the chart first (a second Esc closes the popover).
    @discardableResult
    func handleKey(_ key: RowGraphKey) -> Bool {
        switch RowGraphKeys.action(for: key, chartOpen: isChartShown, rowFocused: hover.shownRowIsFocused) {
        case .stepRange(let direction):
            // The chart's own range buttons may have moved it since: step from the range the chart shows.
            var next = RowGraphRange(panelRange: model?.range ?? range.current)
            if next.step(direction) { model?.select(range: next.current) }
            range = next
            return true
        case .closeChart:
            send(.escape)
            return true
        case .passThrough:
            return false
        }
    }

    /// The panel refreshed (every tick while the popover is open). Free while no chart is shown. A row that no
    /// longer has a history closes the chart. A row whose id now means another thing (`zone_<n>` and `fan_<n>` are
    /// numbered after sorting by value, so two rows can swap) reopens the chart on the new series, with the range
    /// the chart has. Otherwise the header value and the history follow the panel.
    func panelRefreshed(nowMs: UInt64 = PanelClock.nowMs()) {
        guard let row = hover.shownRow, let presenter, presenter.isShown else { return }
        guard let info = resolver(row) else {
            send(.escape)
            return
        }
        if let shown = model, info.title != shown.title || info.history != shown.rowHistory {
            let anchored = anchors[row]?.screenFrame() ?? .zero
            present(info, frame: anchored == .zero ? shownFrame : anchored, chartRange: shown.range)
            return
        }
        presenter.updateValueText(info.valueText)
        presenter.refresh(nowMs: nowMs)
    }

    /// The popover closed (any path): the chart goes, the timer goes and the window is released.
    func popoverClosed() {
        send(.panelClosed)
        hidePresenter()
        presenter = nil
        anchors.removeAll()
        pendingFrame = nil
    }

    /// The popover started to close and goes for good: the chart goes as in `popoverClosed`, and no row can open one
    /// again while the popover is still on screen.
    func popoverClosing() {
        popoverClosed()
        isClosing = true
    }

    // MARK: Anchors

    func register(_ id: String, anchor: RowGraphAnchor) {
        anchors[id] = anchor
    }

    func unregister(_ id: String, anchor: RowGraphAnchor) {
        if anchors[id] === anchor { anchors[id] = nil }
    }

    // MARK: Private

    private func send(_ event: RowGraphEvent, frame: CGRect? = nil) {
        guard !isClosing else { return }
        pendingFrame = frame
        let effects = hover.handle(event, now: clock())
        for effect in effects { apply(effect) }
        if activeRow != hover.shownRow { activeRow = hover.shownRow }
        rearmTimer()
    }

    private func apply(_ effect: RowGraphEffect) {
        switch effect {
        case .close:
            hidePresenter()
        case .open(let id):
            guard let info = resolver(id) else {
                _ = hover.handle(.escape, now: clock())
                hidePresenter()
                return
            }
            // Each row opens on the range last picked in a floating chart, or on the panel's range while nothing was
            // picked (the model decides). The chart's range never writes back to the panel (FR-013).
            range.reset(to: panelRange())
            present(info, frame: pendingFrame ?? anchors[id]?.screenFrame() ?? .zero, chartRange: range.current)
            announceSummary()
        }
    }

    /// Builds the model of a row and shows it in the chart window: it opens the window, or moves it to this row.
    private func present(_ info: RowGraphRowInfo, frame: CGRect, chartRange: PanelRange) {
        let opened = RowGraphModel(
            title: info.title, history: info.history, range: chartRange, source: source,
            colorSlot: info.colorSlot, rate: info.rate, rangeMemory: rangeMemory
        )
        // A range change of the open chart, from the keys or from its own buttons, speaks the new summary.
        opened.onRangeChanged = { [weak self, weak opened] in
            guard let self, let opened, self.model === opened else { return }
            self.announceSummary()
        }
        model = opened
        shownFrame = frame
        let window = presenter ?? makePresenter()
        presenter = window
        if window.isShown {
            window.move(model: opened, valueText: info.valueText, rowFrame: frame)
        } else {
            window.show(model: opened, valueText: info.valueText, rowFrame: frame)
        }
    }

    /// Speaks the summary of the shown chart (row, range, peak, minimum and average) through the presenter.
    private func announceSummary() {
        guard let model, let presenter, presenter.isShown else { return }
        presenter.announce(model.accessibilitySummary(texts: texts))
    }

    private func makePresenter() -> RowGraphPresenting {
        if let presenterFactory { return presenterFactory(self) }
        return RowGraphPanelPresenter(
            texts: texts,
            parent: { [weak self] in self?.parentWindow() },
            onPointer: { [weak self] entered in self?.chartPointer(entered: entered) }
        )
    }

    private func hidePresenter() {
        presenter?.hide()
        model = nil
    }

    /// Arms the single one-shot timer only while the chart is closing; cancels it in every other state.
    private func rearmTimer() {
        guard let deadline = hover.deadline else {
            if armedDeadline != nil {
                timer.cancel()
                armedDeadline = nil
            }
            return
        }
        guard armedDeadline != deadline else { return }
        armedDeadline = deadline
        timer.schedule(afterMs: Swift.max(deadline - clock(), 0)) { [weak self] in
            self?.armedDeadline = nil
            self?.send(.tick)
        }
    }
}

// MARK: - Row anchor

/// Reads the frame of a row on screen at the moment it is asked for. It holds the row's background view weakly.
final class RowGraphAnchor {
    fileprivate weak var view: NSView?

    /// The row's frame in screen coordinates (AppKit origin at the bottom left); `.zero` when the row has no window.
    func screenFrame() -> CGRect {
        guard let view, let window = view.window else { return .zero }
        return window.convertToScreen(view.convert(view.bounds, to: nil))
    }
}

/// A view that never takes a click and has no accessibility presence; it only knows where the row is.
private final class RowGraphAnchorNSView: NSView {
    override func hitTest(_ point: NSPoint) -> NSView? { nil }
}

private struct RowGraphAnchorView: NSViewRepresentable {
    let anchor: RowGraphAnchor

    func makeNSView(context: Context) -> NSView {
        let view = RowGraphAnchorNSView()
        view.setAccessibilityElement(false)
        anchor.view = view
        return view
    }

    func updateNSView(_ view: NSView, context: Context) {
        anchor.view = view
    }
}

// MARK: - Row decoration

private struct RowGraphHostKey: EnvironmentKey {
    static let defaultValue: RowGraphHoverHost? = nil
}

extension EnvironmentValues {
    /// The host of the floating chart of the open panel; nil outside a popover (tests, previews), where rows stay plain.
    var rowGraphHost: RowGraphHoverHost? {
        get { self[RowGraphHostKey.self] }
        set { self[RowGraphHostKey.self] = newValue }
    }
}

/// The measures of the chart icon of a row.
enum RowGraphChrome {
    static let iconSize: CGFloat = 10
    /// The room a numbers row keeps right of its value for the icon, so the values of a card line up.
    static let iconSlot: CGFloat = 14
    static let iconName = "chart.xyaxis.line"
}

extension View {
    /// Makes a row that has a history open the floating chart: a hover highlight, a chart icon while the row is
    /// active, a keyboard focus stop and the VoiceOver hint. A nil `id` (a row without history, a process row, a
    /// text row) and a missing host leave the row exactly as it was.
    /// - Parameters:
    ///   - focusable: false when the owner of the row holds the focus (the disk list) and reports it itself.
    ///   - isActive: true while the owner shows the row as the focused one.
    func rowGraphRow(id: String?, iconAlignment: Alignment = .trailing, focusable: Bool = true, isActive: Bool = false) -> some View {
        modifier(RowGraphRowModifier(id: id, iconAlignment: iconAlignment, focusable: focusable, isActive: isActive))
    }
}

private struct RowGraphRowModifier: ViewModifier {
    @Environment(\.rowGraphHost) private var host
    let id: String?
    let iconAlignment: Alignment
    let focusable: Bool
    let isActive: Bool

    @ViewBuilder
    func body(content: Content) -> some View {
        if let id, let host {
            RowGraphHoverable(host: host, id: id, iconAlignment: iconAlignment, focusable: focusable, isActive: isActive, content: content)
        } else {
            content
        }
    }
}

private struct RowGraphHoverable<Inner: View>: View {
    @Environment(\.colorScheme) private var scheme
    @ObservedObject var host: RowGraphHoverHost
    @FocusState private var focused: Bool
    @State private var hovered = false
    @State private var anchor = RowGraphAnchor()

    let id: String
    let iconAlignment: Alignment
    let focusable: Bool
    let isActive: Bool
    let content: Inner

    var body: some View {
        let theme = PanelTheme(scheme)
        let active = hovered || focused || isActive || host.activeRow == id
        let row = content
            .background { RowGraphAnchorView(anchor: anchor) }
            .background {
                if active {
                    RoundedRectangle(cornerRadius: PanelLayout.smallRadius)
                        .fill(theme.surfaceSunken)
                        .padding(.horizontal, -PanelLayout.tight)
                }
            }
            .overlay(alignment: iconAlignment) {
                if active {
                    Image(systemName: RowGraphChrome.iconName)
                        .font(.system(size: RowGraphChrome.iconSize))
                        .foregroundStyle(theme.inkMuted)
                        .frame(width: RowGraphChrome.iconSize)
                        .accessibilityHidden(true)
                        .allowsHitTesting(false)
                }
            }
            .contentShape(Rectangle())
            .onHover { inside in
                hovered = inside
                host.rowHovered(id, frame: inside ? anchor.screenFrame() : .zero, entered: inside)
            }
            .onAppear { host.register(id, anchor: anchor) }
            .onDisappear { host.unregister(id, anchor: anchor) }
            .accessibilityHint(host.accessibilityHint)
        if focusable {
            row
                .focusable()
                .focused($focused)
                .focusEffectDisabled()
                .panelFocusRing(focused)
                .onChange(of: focused) { _, now in
                    host.rowFocused(id, frame: now ? anchor.screenFrame() : .zero, entered: now)
                }
                .onKeyPress(phases: [.down, .repeat]) { press in
                    switch press.key {
                    case .leftArrow: return host.handleKey(.left) ? .handled : .ignored
                    case .rightArrow: return host.handleKey(.right) ? .handled : .ignored
                    case .escape: return host.handleKey(.escape) ? .handled : .ignored
                    default: return .ignored
                    }
                }
        } else {
            row
        }
    }
}
