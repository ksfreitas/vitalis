import AppKit

// One menu bar item per indicator (T130 skeleton).
//
// `StatusItemController` owns the `NSStatusItem`s, keeps them in layout order and updates only the
// items whose reading changed. It does not draw. A `StatusItemPresenter` puts the content on the
// button: the default presenter writes a title, and the menu bar renderer (T129) plugs in by
// implementing the same protocol and replacing the title with an image in a layer.

// MARK: - Content

/// The texts of one item, built from the layout slot, the reading and the localized strings.
struct StatusItemContent: Equatable {
    /// The indicator name, for example `Processador`.
    var name: String
    /// The text shown in the menu bar: label and tray text, or a dash when there is no value.
    var title: String
    /// `name: long text, state word`.
    var tooltip: String
    /// `name, value, state word`, read by VoiceOver.
    var accessibilityLabel: String
}

/// Builds the content of an item. A pure function of its inputs, so it is easy to test.
enum StatusItemTextBuilder {
    /// The text of an item without a value.
    static let noValueTitle = "–"

    static func content(slot: LayoutSlot, reading: Reading?, localization: Localization) -> StatusItemContent {
        var name = localization.indicatorName(slot.indicator)
        if slot.indicator.hasPrefix("disk:") && !slot.label.isEmpty {
            name += " " + slot.label
        }
        guard let reading else {
            return StatusItemContent(
                name: name,
                title: "\(slot.label) \(noValueTitle)",
                tooltip: localization.string("tooltip.pending.format", name, localization.string("item.pending")),
                accessibilityLabel: localization.string("a11y.item.pending.format", name, localization.string("item.pending"))
            )
        }
        let state = localization.stateWord(reading.state)
        if reading.state == .unavailable {
            let reason = localization.reasonText(code: reading.reasonCode)
            return StatusItemContent(
                name: name,
                title: "\(slot.label) \(noValueTitle)",
                tooltip: localization.string("tooltip.unavailable.format", name, reason, state),
                accessibilityLabel: localization.string("a11y.item.unavailable.format", name, reason, state)
            )
        }
        let longText = reading.longText.isEmpty ? reading.trayTextWithUnit : reading.longText
        return StatusItemContent(
            name: name,
            title: "\(slot.label) \(reading.trayTextWithUnit)",
            tooltip: localization.string("tooltip.format", name, longText, state),
            accessibilityLabel: localization.string("a11y.item.format", name, longText, state)
        )
    }
}

extension StatusItemTextBuilder {
    /// The content of the fused network item: both rates, upload first, each with its own name, as the
    /// single items say them. The name of the item is the module (`Rede`).
    static func fusedContent(_ item: FusedNetworkItem, localization: Localization) -> StatusItemContent {
        let upload = content(slot: item.upload, reading: item.uploadReading, localization: localization)
        let download = content(slot: item.download, reading: item.downloadReading, localization: localization)
        return StatusItemContent(
            name: localization.moduleName("net"),
            title: "\(upload.title) \(download.title)",
            tooltip: localization.string("tooltip.fused.format", upload.tooltip, download.tooltip),
            accessibilityLabel: localization.string("a11y.item.fused.format", upload.accessibilityLabel, download.accessibilityLabel)
        )
    }
}

// MARK: - Presenter

/// Puts the content of an item on its button. The menu bar renderer implements this protocol.
protocol StatusItemPresenter: AnyObject {
    /// Called when the content of an item changes, and when its layout slot changes (style or label).
    /// `reading` is nil until the first frame arrives. The button's tooltip and accessibility label are
    /// set by the controller from `content`.
    func present(content: StatusItemContent, slot: LayoutSlot, reading: Reading?, on button: NSStatusBarButton)
    /// The same, with the recent levels of the reading (0 to 1, oldest first) that the area chart of the item draws. The default
    /// ignores them.
    func present(content: StatusItemContent, slot: LayoutSlot, reading: Reading?, levels: [Float], on button: NSStatusBarButton)
    /// Called for the fused network item (upload and download in one). The default shows the upload alone,
    /// so a presenter that knows nothing of the fused item still shows something.
    func present(fused: FusedNetworkItem, content: StatusItemContent, on button: NSStatusBarButton)
    /// The length the item needs for what it shows, nil when the presenter leaves the item at its variable length.
    func itemLength(of button: NSStatusBarButton) -> CGFloat?
}

extension StatusItemPresenter {
    func present(content: StatusItemContent, slot: LayoutSlot, reading: Reading?, levels: [Float], on button: NSStatusBarButton) {
        present(content: content, slot: slot, reading: reading, on: button)
    }

    func present(fused: FusedNetworkItem, content: StatusItemContent, on button: NSStatusBarButton) {
        present(content: content, slot: fused.upload, reading: fused.uploadReading, on: button)
    }

    func itemLength(of button: NSStatusBarButton) -> CGFloat? { nil }
}

/// The skeleton presenter: the button shows the title text.
final class TitleStatusItemPresenter: StatusItemPresenter {
    func present(content: StatusItemContent, slot: LayoutSlot, reading: Reading?, on button: NSStatusBarButton) {
        button.image = nil
        button.title = content.title
    }
}

// MARK: - Layout changes

/// How to get from the items on screen to a new layout.
enum StatusItemPlan: Equatable {
    /// Same indicators in the same order.
    case keep
    /// The new list is the old one with some indicators dropped: remove those items only.
    case removeOnly
    /// New indicators or a new order: rebuild every item, so the order on screen is right.
    case rebuild

    static func make(old: [String], new: [String]) -> StatusItemPlan {
        if old == new { return .keep }
        // `new` is a subsequence of `old` when only removals happened.
        var index = old.startIndex
        for id in new {
            guard let found = old[index...].firstIndex(of: id) else { return .rebuild }
            index = old.index(after: found)
        }
        return .removeOnly
    }
}

// MARK: - Controller

/// Owns the status items of the menu bar.
///
/// Order: macOS places a new status item to the left of the ones the app made before it, so the items
/// are created from the last slot to the first, and slot 0 ends up leftmost. Use from the main thread.
///
/// When the layout has both network slots, one item stands for both (`StatusItemFusion`): it is created at the
/// position of the first of the two, takes both readings and is known by the id `net`.
final class StatusItemController: NSObject {
    private struct Entry {
        /// The slot of the item, or the first of the two slots of a fused item.
        var slot: LayoutSlot
        /// The second slot of a fused item. Nil on every other item.
        var partner: LayoutSlot?
        let item: NSStatusItem
        var reading: Reading?
        var partnerReading: Reading?
        /// The recent rates of a fused item. Nil on every other item, so only a visible fused item keeps a buffer.
        var history: NetworkRateHistory?
        /// The rates the fused item drew last, to draw it again when the chart moved.
        var drawnRates: (upload: [Float], download: [Float])?
        /// The recent levels of a single item that draws the area chart. Nil on every other item.
        var levels: ChartLevels?
        /// The levels the item drew last, to draw it again when the chart moved.
        var drawnLevels: [Float]?
        /// False until the item shows the content of a frame, so a new or rebuilt item always draws.
        var displayed = false
        /// The length the item was given, nil while it keeps the variable length. It is set only when the presenter's length changes.
        var shownLength: CGFloat?
        /// The tooltip and the accessibility label the button got last, so they are written only when their text changes.
        var shownTooltip: String?
        var shownLabel: String?

        /// The id of the item: the indicator, or `net` for the fused item.
        var id: String { partner == nil ? slot.indicator : StatusItemFusion.networkID }

        func ownsSlot(_ number: Int) -> Bool { slot.slot == number || partner?.slot == number }

        /// True for a single disk item that draws the mirrored chart. Its rates are read from the core history at each draw, not
        /// from the frame, so it is checked on every tick.
        var drawsDiskChart: Bool { partner == nil && MenuBarStyle.isDiskChart(slot) }
    }

    /// Called with the item id when the user clicks an item, or presses Enter or Space on a focused
    /// one (AppKit sends the same action). It opens, closes or switches the popover.
    var onActivate: (String) -> Void = { _ in }
    /// Builds the right-click menu. Nil means no menu.
    var menuProvider: (() -> NSMenu?)?
    /// The presenter that draws the items. Replace it to change how items look.
    var presenter: StatusItemPresenter
    /// The mouse buttons held down, as `NSEvent.pressedMouseButtons` reports them. A test replaces it.
    var pressedMouseButtons: () -> Int = { NSEvent.pressedMouseButtons }
    /// Attaches `menu` to `item`, clicks its button and removes the menu again. A test replaces it: a real click with a menu attached
    /// blocks in menu tracking.
    var openMenu: (NSStatusItem, NSMenu) -> Void = { item, menu in
        item.menu = menu
        item.button?.performClick(nil)
        item.menu = nil
    }

    private let localization: Localization
    private let statusBar: NSStatusBar
    private var entries: [Entry] = []
    private(set) var layout: Layout?
    /// The tooltip and accessibility label writes made since the controller was made (for tests).
    private(set) var labelWriteCount = 0
    /// The item length writes made since the controller was made (for tests).
    private(set) var lengthWriteCount = 0
    /// How often a waiting menu looks for the release. The poll exists only while a button is held.
    private static let releasePollInterval: TimeInterval = 0.02
    /// The poll that waits for the release; nil when nothing waits.
    private var releaseTimer: Timer?

    init(localization: Localization, presenter: StatusItemPresenter = TitleStatusItemPresenter(), statusBar: NSStatusBar = .system) {
        self.localization = localization
        self.presenter = presenter
        self.statusBar = statusBar
        super.init()
    }

    deinit {
        for entry in entries { statusBar.removeStatusItem(entry.item) }
    }

    /// The ids of the items on screen, in layout order (`net` for the fused network item).
    var indicatorIDs: [String] { entries.map(\.id) }

    /// The content shown for each item, in layout order (for tests and for the accessibility audit).
    var contents: [StatusItemContent] {
        entries.map { content(of: $0, fused: fused(of: $0, rates: normalizedRates(of: $0))) }
    }

    // MARK: Layout

    /// Applies a layout: adds, removes and orders the items. Call it when the frame's layout revision
    /// differs from `layout?.layoutRevision`.
    func apply(layout newLayout: Layout) {
        let items = StatusItemFusion.fuse(slots: newLayout.slots)
        let plan = StatusItemPlan.make(old: indicatorIDs, new: items.map(\.id))
        switch plan {
        case .keep:
            for index in entries.indices {
                set(items[index], in: &entries[index])
            }
        case .removeOnly:
            var kept: [Entry] = []
            var cursor = 0
            for entry in entries {
                if cursor < items.count, entry.id == items[cursor].id {
                    var next = entry
                    set(items[cursor], in: &next)
                    kept.append(next)
                    cursor += 1
                } else {
                    statusBar.removeStatusItem(entry.item)
                }
            }
            entries = kept
        case .rebuild:
            for entry in entries { statusBar.removeStatusItem(entry.item) }
            entries = Array(items.reversed().map { makeEntry(for: $0) }.reversed())
        }
        // Slot numbers and `changed` flags refer to the old layout, so every item draws again with the
        // next frame, and the readings of the old layout are dropped.
        for index in entries.indices {
            entries[index].reading = nil
            entries[index].partnerReading = nil
            entries[index].displayed = false
            render(index)
        }
        layout = newLayout
    }

    private func set(_ item: StatusItemFusion.Item, in entry: inout Entry) {
        let slots = item.slots
        entry.slot = slots[0]
        entry.partner = slots.count > 1 ? slots[1] : nil
        // A fused item keeps its rates while it stays on the bar and draws a chart; any other item, and a fused item in text
        // style, has none.
        if Self.keepsRates(slots) { if entry.history == nil { entry.history = NetworkRateHistory() } } else { entry.history = nil }
        entry.drawnRates = nil
        // A single item keeps its levels while it stays on the bar with the area chart.
        if Self.drawsAreaChart(slots) { if entry.levels == nil { entry.levels = ChartLevels() } } else { entry.levels = nil }
        entry.drawnLevels = nil
    }

    /// True for a fused network item whose style draws the chart: the one item that needs the rate history.
    private static func keepsRates(_ slots: [LayoutSlot]) -> Bool {
        guard slots.count > 1 else { return false }
        let lead = slots[0].slot <= slots[1].slot ? slots[0] : slots[1]
        return MenuBarStyle.drawn(lead.style) != "text"
    }

    /// True for a single item that draws the area chart: a chart style on anything but the disk, whose mirrored chart reads the
    /// core history, and not the fused network item.
    private static func drawsAreaChart(_ slots: [LayoutSlot]) -> Bool {
        guard slots.count == 1, let slot = slots.first else { return false }
        return MenuBarStyle.drawn(slot.style) == "chart" && !slot.indicator.hasPrefix("disk:")
    }

    /// The module code of the item with id `indicator`, from its layout slot.
    func module(forIndicator indicator: String) -> String? {
        entries.first(where: { $0.id == indicator })?.slot.module
    }

    /// The button of the item with id `indicator`, where its popover anchors.
    func button(forIndicator indicator: String) -> NSStatusBarButton? {
        entries.first(where: { $0.id == indicator })?.item.button
    }

    /// The id of the item whose button contains `point`, in screen coordinates; nil when there is none.
    func indicator(atScreenPoint point: NSPoint) -> String? {
        entries.first { entry in
            guard let button = entry.item.button, let window = button.window else { return false }
            let frame = window.convertToScreen(button.convert(button.bounds, to: nil))
            // NSMouseInRect counts the top edge, where the pointer sits when it is pushed against the menu bar.
            return NSMouseInRect(point, frame, false)
        }?.id
    }

    /// The length of the status item with id `indicator` (for tests).
    func length(forIndicator indicator: String) -> CGFloat? {
        entries.first(where: { $0.id == indicator })?.item.length
    }

    /// Gives the keyboard focus back to the button of `indicator` (after its popover closes).
    func focusButton(forIndicator indicator: String) {
        guard let button = button(forIndicator: indicator) else { return }
        button.window?.makeFirstResponder(button)
    }

    /// Removes every item (at quit).
    func removeAll() {
        cancelWaitingMenu()
        for entry in entries { statusBar.removeStatusItem(entry.item) }
        entries = []
        layout = nil
    }

    // MARK: Frames

    /// Applies a frame: only the items whose reading changed (or that have not drawn yet) update, and a disk chart
    /// is checked on every tick. A fused item draws once per frame, however many of its two readings arrived.
    func apply(frame: Frame) {
        var dirty: [Int] = []
        for reading in frame.readings {
            guard let index = entries.firstIndex(where: { $0.ownsSlot(reading.slot) }) else { continue }
            let isPartner = entries[index].partner?.slot == reading.slot
            if isPartner { entries[index].partnerReading = reading } else { entries[index].reading = reading }
            // One rate per tick for the chart of a fused item, whether or not the text changed.
            if entries[index].history != nil {
                let owner = isPartner ? entries[index].partner : entries[index].slot
                entries[index].history?.push(reading.value, upload: owner?.indicator == StatusItemFusion.uploadIndicator)
            }
            if !isPartner { entries[index].levels?.add(reading) }
            // Without a change the text did not change, but the latest numbers are kept for the next popover or style.
            guard reading.changed || !entries[index].displayed else { continue }
            entries[index].displayed = true
            if !dirty.contains(index) { dirty.append(index) }
        }
        // A disk chart is checked on every tick and drawn only when its spec changed, and a fused item whose chart moved draws again,
        // even when no text changed.
        for index in entries.indices where entries[index].displayed && !dirty.contains(index) {
            if entries[index].drawsDiskChart {
                dirty.append(index)
                continue
            }
            if let levels = entries[index].levels?.values, let drawn = entries[index].drawnLevels, levels != drawn {
                dirty.append(index)
                continue
            }
            guard let rates = entries[index].history?.normalized(), let drawn = entries[index].drawnRates else { continue }
            if rates.upload != drawn.upload || rates.download != drawn.download { dirty.append(index) }
        }
        for index in dirty { render(index) }
    }

    // MARK: Items

    private func makeEntry(for item: StatusItemFusion.Item) -> Entry {
        let statusItem = statusBar.statusItem(withLength: NSStatusItem.variableLength)
        if let button = statusItem.button {
            button.target = self
            button.action = #selector(itemClicked(_:))
            button.sendAction(on: [.leftMouseUp, .rightMouseUp])
        }
        let slots = item.slots
        let partner = slots.count > 1 ? slots[1] : nil
        var entry = Entry(slot: slots[0], partner: partner, item: statusItem, reading: nil, history: Self.keepsRates(slots) ? NetworkRateHistory() : nil)
        if Self.drawsAreaChart(slots) { entry.levels = ChartLevels() }
        return entry
    }

    /// The fused item of an entry that has a partner, with the normalized `rates` the caller read from its history. The upload is the
    /// slot with `net.up`.
    private func fused(of entry: Entry, rates: (upload: [Float], download: [Float])) -> FusedNetworkItem? {
        guard let partner = entry.partner else { return nil }
        if entry.slot.indicator == StatusItemFusion.uploadIndicator {
            return FusedNetworkItem(upload: entry.slot, uploadReading: entry.reading, download: partner, downloadReading: entry.partnerReading,
                                    uploadSamples: rates.upload, downloadSamples: rates.download)
        }
        return FusedNetworkItem(upload: partner, uploadReading: entry.partnerReading, download: entry.slot, downloadReading: entry.reading,
                                uploadSamples: rates.upload, downloadSamples: rates.download)
    }

    /// The rates of the history of an entry, normalized; none when the entry keeps no history.
    private func normalizedRates(of entry: Entry) -> (upload: [Float], download: [Float]) {
        entry.history?.normalized() ?? (upload: [], download: [])
    }

    /// The content of an entry, from its fused item when it has one (`fused`) and from its slot otherwise.
    private func content(of entry: Entry, fused: FusedNetworkItem?) -> StatusItemContent {
        if let fused { return StatusItemTextBuilder.fusedContent(fused, localization: localization) }
        return StatusItemTextBuilder.content(slot: entry.slot, reading: entry.reading, localization: localization)
    }

    private func render(_ index: Int) {
        // The rates are normalized once per render: the chart the item keeps and the rates of its fused item are the same copy.
        let normalized = entries[index].history?.normalized()
        entries[index].drawnRates = normalized
        entries[index].drawnLevels = entries[index].levels?.values
        let entry = entries[index]
        guard let button = entry.item.button else { return }
        let fusedItem = fused(of: entry, rates: normalized ?? (upload: [], download: []))
        let content = content(of: entry, fused: fusedItem)
        if let fusedItem {
            presenter.present(fused: fusedItem, content: content, on: button)
        } else {
            presenter.present(content: content, slot: entry.slot, reading: entry.reading, levels: entry.levels?.values ?? [], on: button)
        }
        // The tooltip and the label are written only when their text differs from the one the item got last. The chart above is drawn
        // on every render either way.
        if entries[index].shownTooltip != content.tooltip {
            button.toolTip = content.tooltip
            entries[index].shownTooltip = content.tooltip
            labelWriteCount += 1
        }
        if entries[index].shownLabel != content.accessibilityLabel {
            button.setAccessibilityLabel(content.accessibilityLabel)
            entries[index].shownLabel = content.accessibilityLabel
            labelWriteCount += 1
        }
        updateLength(of: index)
    }

    /// Gives the item the length its presenter needs for what it shows (`StatusItemPresenter.itemLength`), so AppKit does not solve the
    /// layout of the bar again on every render. The length is set only when it changes, and `lengthWriteCount` counts the writes. An item
    /// the presenter gives no length (the title presenter) keeps the variable length.
    private func updateLength(of index: Int) {
        let item = entries[index].item
        guard let button = item.button, let length = presenter.itemLength(of: button) else {
            if entries[index].shownLength != nil {
                item.length = NSStatusItem.variableLength
                entries[index].shownLength = nil
                lengthWriteCount += 1
            }
            return
        }
        guard entries[index].shownLength != length else { return }
        item.length = length
        entries[index].shownLength = length
        lengthWriteCount += 1
    }

    @objc private func itemClicked(_ sender: NSStatusBarButton) {
        guard let entry = entries.first(where: { $0.item.button === sender }) else { return }
        let event = NSApp.currentEvent
        let isMenuClick = event?.type == .rightMouseUp || event?.modifierFlags.contains(.control) == true
        if isMenuClick {
            showMenu(on: entry.item)
        } else {
            // A left click drops a menu that still waits for its release.
            cancelWaitingMenu()
            onActivate(entry.id)
        }
    }

    /// Drops the action that waits for the release, if one waits.
    private func cancelWaitingMenu() {
        releaseTimer?.invalidate()
        releaseTimer = nil
    }

    /// Runs `action` once no mouse button is held: at once when none is, else after the release. A newer call replaces a waiting one.
    func runAfterMouseRelease(_ action: @escaping () -> Void) {
        cancelWaitingMenu()
        guard pressedMouseButtons() != 0 else {
            action()
            return
        }
        let timer = Timer(timeInterval: Self.releasePollInterval, repeats: true) { [weak self] timer in
            guard let self else {
                timer.invalidate()
                return
            }
            guard self.pressedMouseButtons() == 0 else { return }
            timer.invalidate()
            self.releaseTimer = nil
            action()
        }
        RunLoop.main.add(timer, forMode: .common)
        releaseTimer = timer
    }

    /// Shows the right-click menu. A status item shows its menu only while `menu` is set, so the menu
    /// is attached for the click and removed again, which keeps the plain left click free for the popover.
    ///
    /// On macOS 27 the action arrives while the button is still held, and a menu opened then is closed by the release, so the menu
    /// opens after it (ADR 0024). The provider is still asked at once, while the click is the current event.
    func showMenu(on item: NSStatusItem) {
        guard let menu = menuProvider?() else { return }
        runAfterMouseRelease { [weak self, weak item] in
            guard let self, let item else { return }
            self.openMenu(item, menu)
        }
    }
}
