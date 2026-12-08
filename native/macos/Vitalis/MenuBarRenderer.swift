import AppKit

// The menu bar renderer (T129): a `StatusItemPresenter` that draws every indicator into a layer of its button.
//
// Every item is drawn with the `tray-ink` token palette of the button's effective appearance (the state colors for warning and
// critical with the alert color on) into a `CGImage` at the backing scale of the button. The image is the `contents` of a sublayer
// of the button. `button.image` is never assigned, because each image assignment makes AppKit redraw the cell with the template
// effects and snapshot the item for every display (ADR 0014). The only image ever assigned is the inset probe of
// `record(of:source:)`, and it is cleared at once. When another display shows a copy of the items, the button is also marked as
// needing display after its contents change, so the copy follows (ADR 0014, amendment).
//
// To use it, set `statusItems.presenter = MenuBarRenderer()` (AppDelegate does this once after it creates the
// `StatusItemController`).
//
// The renderer sets the layer only. The tooltip and the accessibility label stay the controller's (name, value and state word),
// so nothing is conveyed by the image alone.

final class MenuBarRenderer: StatusItemPresenter {
    /// The most images the cache keeps. An item has a handful of looks, so this holds a full layout.
    static let cacheLimit = 64

    /// Gives the disk read and write samples of a disk slot for its chart. Nil, or a nil answer, draws the
    /// chart without data (flat).
    var diskIO: ((LayoutSlot) -> MenuBarDiskIO?)?

    /// Gives the label of an indicator id (`net.down` gives `DWN`), owned by the shell's strings. The
    /// renderer asks for the network indicators only, to write that label on the label line. Nil, or a
    /// nil answer, keeps the label of the slot.
    var indicatorName: ((String) -> String?)?

    /// Tells whether another display can show a copy of the items. With more than one display and a separate menu bar for each, AppKit
    /// keeps a copy of every item on the menu bar of the display without focus, and it refreshes that copy only when the button is displayed
    /// again, not when the layer contents change (ADR 0014, amendment). Injected for tests; the default asks AppKit.
    var showsOnOtherDisplays: () -> Bool = {
        NSScreen.screens.count > 1 && NSScreen.screensHaveSeparateSpaces
    }

    private struct CacheKey: Hashable {
        var spec: MenuBarItemSpec
        /// Every image is drawn in the token ink of the appearance, so the key always carries it.
        var dark: Bool
        /// The scale of the button the image is drawn for: the same item is another image at another scale.
        var scale: CGFloat
    }

    /// What an item shows: one slot with its reading, or the fused network item.
    private enum Source {
        case single(slot: LayoutSlot, reading: Reading?, levels: [Float])
        case fused(FusedNetworkItem)
    }

    /// What a button last showed: the sublayer that shows the item, the key of its image and the observations of its appearance and
    /// of its window.
    private final class Shown {
        var source: Source
        /// Observes the effective appearance (see `observeAppearance`).
        var observation: NSKeyValueObservation?
        /// Observes the window of the button while the button has none (see `observeWindow`).
        var windowObservation: NSKeyValueObservation?
        /// The key of the image the layer shows now. An item whose spec and appearance give the same key is not drawn again.
        var key: CacheKey?
        /// The sublayer of the button that shows the item. It is the only content of the button.
        let contentLayer: CALayer
        /// The padding AppKit gives an image-only button, in total for both sides, measured once for the item.
        let inset: CGFloat
        /// The width of the item in points. Nil until an image is shown.
        var shownWidth: CGFloat?
        /// The signature of the pixels the layer shows (see `signature(of:)`), so the image shown is never hashed again.
        var shownSignature: Int?
        /// Observes the frame of the button, so the layer follows a resize of the button without a redraw.
        var frameObserver: NSObjectProtocol?

        init(source: Source, contentLayer: CALayer, inset: CGFloat) {
            self.source = source
            self.contentLayer = contentLayer
            self.inset = inset
        }

        deinit {
            windowObservation?.invalidate()
            if let frameObserver { NotificationCenter.default.removeObserver(frameObserver) }
            contentLayer.removeFromSuperlayer()
        }
    }

    private var cache: [CacheKey: CGImage] = [:]
    /// Keys from the least to the most recently used.
    private var recency: [CacheKey] = []
    private let shown = NSMapTable<NSStatusBarButton, Shown>(keyOptions: .weakMemory, valueOptions: .strongMemory)
    private var scaleObserver: NSObjectProtocol?

    /// Number of images in the cache (for tests).
    var cachedImageCount: Int { cache.count }
    /// Images drawn, and contents assigned to a layer, since the renderer was made (for tests). The one-time inset probe is not counted.
    private(set) var drawCount = 0
    private(set) var assignmentCount = 0
    /// Displays requested for the copies on other displays (for tests).
    private(set) var replicaRefreshCount = 0

    /// Whether the effective appearance of a button is observed now (for tests): every item is.
    func observesAppearance(of button: NSStatusBarButton) -> Bool {
        shown.object(forKey: button)?.observation != nil
    }

    /// Whether the window of a button is observed now (for tests): only while the button has none.
    func observesWindow(of button: NSStatusBarButton) -> Bool {
        shown.object(forKey: button)?.windowObservation != nil
    }

    init(diskIO: ((LayoutSlot) -> MenuBarDiskIO?)? = nil, indicatorName: ((String) -> String?)? = nil) {
        self.diskIO = diskIO
        self.indicatorName = indicatorName
        // The key includes the scale, so an item is drawn again at the new scale when its screen changes the scale. The item is
        // drawn again, so the layer gets the image of the new scale.
        scaleObserver = NotificationCenter.default.addObserver(
            forName: NSWindow.didChangeBackingPropertiesNotification, object: nil, queue: .main
        ) { [weak self] _ in
            self?.redrawAll()
        }
    }

    deinit {
        if let scaleObserver { NotificationCenter.default.removeObserver(scaleObserver) }
    }

    // MARK: StatusItemPresenter

    func present(content: StatusItemContent, slot: LayoutSlot, reading: Reading?, on button: NSStatusBarButton) {
        present(content: content, slot: slot, reading: reading, levels: [], on: button)
    }

    func present(content: StatusItemContent, slot: LayoutSlot, reading: Reading?, levels: [Float], on button: NSStatusBarButton) {
        let source = Source.single(slot: slot, reading: reading, levels: levels)
        apply(record(of: button, source: source), on: button)
    }

    func present(fused: FusedNetworkItem, content: StatusItemContent, on button: NSStatusBarButton) {
        let source = Source.fused(fused)
        apply(record(of: button, source: source), on: button)
    }

    /// The length an item needs: the width it shows plus the inset of its button. Nil when nothing is shown.
    func itemLength(of button: NSStatusBarButton) -> CGFloat? {
        guard let entry = shown.object(forKey: button), let width = entry.shownWidth else { return nil }
        return width + entry.inset
    }

    // MARK: Images

    /// The image of a spec for the given appearance and scale, as the layer of the menu bar shows it. Cached, except an image with a
    /// history series (see `MenuBarItemSpec.hasHistory`): that one is new on every tick, so keeping it would only push out the images
    /// that come back.
    func cgImage(for spec: MenuBarItemSpec, dark: Bool, scale: CGFloat) -> CGImage? {
        let key = CacheKey(spec: spec, dark: dark, scale: scale)
        if let hit = cache[key] {
            if recency.last != key {
                recency.removeAll { $0 == key }
                recency.append(key)
            }
            return hit
        }
        let drawn = MenuBarDrawing.makeCGImage(spec: spec, dark: dark, scale: scale)
        drawCount += 1
        guard let image = drawn else { return nil }
        guard !spec.hasHistory else { return image }
        cache[key] = image
        recency.append(key)
        while recency.count > Self.cacheLimit {
            cache.removeValue(forKey: recency.removeFirst())
        }
        return image
    }

    /// An image of a spec for previews off the tick path (Settings). Not cached and not counted; the menu bar itself uses
    /// `cgImage(for:dark:scale:)`.
    func image(for spec: MenuBarItemSpec, dark: Bool) -> NSImage {
        MenuBarDrawing.makeImage(spec: spec, dark: dark)
    }

    /// The spec of what an item shows now.
    private func makeSpec(of source: Source) -> MenuBarItemSpec {
        switch source {
        case .fused(let item):
            return MenuBarItemSpec(fused: item)
        case .single(let slot, let reading, let levels):
            let networkName = slot.indicator.hasPrefix("net.") ? indicatorName?(slot.indicator) : nil
            return MenuBarItemSpec(slot: slot, reading: reading, io: MenuBarStyle.isDiskChart(slot) ? diskIO?(slot) : nil, networkName: networkName, levels: levels)
        }
    }

    /// Puts the spec of the item on its button. An item that already shows this spec in this appearance and at this scale is left
    /// alone: nothing is drawn and nothing is assigned, so an unchanged tick costs no drawing and no layout of the bar.
    private func apply(_ entry: Shown, on button: NSStatusBarButton) {
        let spec = makeSpec(of: entry.source)
        let dark = MenuBarRenderer.isDark(button.effectiveAppearance)
        let scale = MenuBarRenderer.scale(of: button)
        let key = CacheKey(spec: spec, dark: dark, scale: scale)
        guard key != entry.key else { return }
        guard let image = cgImage(for: spec, dark: dark, scale: scale) else { return }
        let changed = show(image, scale: scale, width: MenuBarDrawing.width(of: spec), in: entry, on: button)
        entry.key = key
        observeAppearance(of: entry, on: button)
        observeWindow(of: entry, on: button)
        MenuBarRenderer.showImageOnly(button)
        // The copy of the item on the other display is refreshed only when the button is displayed again.
        if changed, showsOnOtherDisplays() {
            button.needsDisplay = true
            replicaRefreshCount += 1
        }
    }

    /// Shows `image` in the layer of the item, unless the layer already shows the same pixels at the same scale and width. The signature
    /// of the shown image is kept, so only the new image is hashed. The change is made without implicit animation, and the layer is laid
    /// out at once. `assignmentCount` counts these content assignments (for tests). It returns whether the contents were assigned.
    @discardableResult
    private func show(_ image: CGImage, scale: CGFloat, width: CGFloat, in entry: Shown, on button: NSStatusBarButton) -> Bool {
        let signature = MenuBarRenderer.signature(of: image)
        if signature == entry.shownSignature, entry.contentLayer.contentsScale == scale, entry.shownWidth == width { return false }
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        entry.contentLayer.contentsScale = scale
        entry.contentLayer.contents = image
        CATransaction.commit()
        entry.shownSignature = signature
        entry.shownWidth = width
        layOut(entry, on: button)
        assignmentCount += 1
        return true
    }

    /// Places the layer of the item where its image goes: starting at half of the inset from the left edge (`x = inset / 2`), centered
    /// vertically in the button, and as wide as the item. The frame is set without implicit animation, so a resize of the button moves
    /// the layer at once, without a redraw.
    private func layOut(_ entry: Shown, on button: NSStatusBarButton) {
        guard let width = entry.shownWidth else { return }
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        entry.contentLayer.frame = CGRect(
            x: entry.inset / 2, y: ((button.bounds.height - MenuBarDrawing.height) / 2).rounded(), width: width, height: MenuBarDrawing.height
        )
        CATransaction.commit()
    }

    /// Observes the effective appearance of an item. Every item observes it, because every item draws the ink of its appearance. The
    /// callback draws the item again only when the appearance differs from the one its image was drawn for.
    private func observeAppearance(of entry: Shown, on button: NSStatusBarButton) {
        guard entry.observation == nil else { return }
        entry.observation = button.observe(\.effectiveAppearance, options: []) { [weak self, weak button, weak entry] _, _ in
            guard let self, let button, let entry else { return }
            // Nothing to draw unless the image shown was drawn for the other appearance.
            guard let shownDark = entry.key?.dark, shownDark != MenuBarRenderer.isDark(button.effectiveAppearance) else { return }
            self.apply(entry, on: button)
        }
    }

    /// Observes the window of a button that has none. An item drawn while the button has no window uses the scale of the main screen,
    /// which is not final: once the button gets a window, the item is drawn again at the scale of that window. The observation is kept
    /// only while the window is nil, and it ends when the window is set.
    private func observeWindow(of entry: Shown, on button: NSStatusBarButton) {
        guard button.window == nil else {
            entry.windowObservation?.invalidate()
            entry.windowObservation = nil
            return
        }
        guard entry.windowObservation == nil else { return }
        entry.windowObservation = button.observe(\.window, options: []) { [weak self, weak button, weak entry] _, _ in
            guard let self, let button, let entry, button.window != nil else { return }
            entry.windowObservation?.invalidate()
            entry.windowObservation = nil
            // The image drawn at the fallback scale is not the image of the window, so the item is looked up again.
            entry.key = nil
            self.apply(entry, on: button)
        }
    }

    static func isDark(_ appearance: NSAppearance) -> Bool {
        appearance.bestMatch(from: [.aqua, .darkAqua]) == .darkAqua
    }

    /// The backing scale of a button: the scale of its window, else the scale of the main screen, else 2.
    private static func scale(of button: NSStatusBarButton) -> CGFloat {
        button.window?.backingScaleFactor ?? NSScreen.main?.backingScaleFactor ?? 2
    }

    /// Makes a button show no title and lay out its image alone, as an image-only item does. The assignments are made only when they
    /// differ, so a button that already holds them is left alone.
    private static func showImageOnly(_ button: NSStatusBarButton) {
        if !button.title.isEmpty { button.title = "" }
        if button.imagePosition != .imageOnly { button.imagePosition = .imageOnly }
    }

    /// A hash of what an image draws: its size and its pixels. Two images with the same signature show the same pixels. The hash is 64
    /// bits, so a collision is practically impossible.
    static func signature(of image: CGImage) -> Int {
        var hasher = Hasher()
        hasher.combine(image.width)
        hasher.combine(image.height)
        if let pixels = image.dataProvider?.data, let bytes = CFDataGetBytePtr(pixels) {
            hasher.combine(bytes: UnsafeRawBufferPointer(start: bytes, count: CFDataGetLength(pixels)))
        }
        return hasher.finalize()
    }

    // MARK: Redraw

    /// The record of a button, made at its first presentation. It keeps what the button shows, so `apply` can tell whether it changed.
    private func record(of button: NSStatusBarButton, source: Source) -> Shown {
        if let known = shown.object(forKey: button) {
            known.source = source
            return known
        }
        // The padding AppKit gives an image-only button, measured once per item. The probe is the only image ever assigned to a button,
        // and it is cleared at once: the item is drawn in its layer. The button is made image-only first, so the probe measures that layout.
        MenuBarRenderer.showImageOnly(button)
        let probeWidth: CGFloat = 10
        button.image = NSImage(size: NSSize(width: probeWidth, height: MenuBarDrawing.height))
        let inset = max(0, button.fittingSize.width - probeWidth)
        button.image = nil

        button.wantsLayer = true
        let contentLayer = CALayer()
        contentLayer.contentsGravity = .resize
        // No implicit animation: the contents, the frame and the scale change at once, as the item changes on every tick.
        contentLayer.actions = ["contents": NSNull(), "bounds": NSNull(), "position": NSNull(), "frame": NSNull(), "contentsScale": NSNull()]
        button.layer?.addSublayer(contentLayer)

        let entry = Shown(source: source, contentLayer: contentLayer, inset: inset)
        button.postsFrameChangedNotifications = true
        entry.frameObserver = NotificationCenter.default.addObserver(forName: NSView.frameDidChangeNotification, object: button, queue: .main) {
            [weak self, weak button, weak entry] _ in
            guard let self, let button, let entry else { return }
            self.layOut(entry, on: button)
        }
        shown.setObject(entry, forKey: button)
        return entry
    }

    /// Draws every observed item again, from the cache when it can. Each item forgets the key it shows first, so it is looked up
    /// again even when its spec did not change (the screen changed its scale, or the appearance changed).
    func redrawAll() {
        for button in shown.keyEnumerator().allObjects.compactMap({ $0 as? NSStatusBarButton }) {
            guard let entry = shown.object(forKey: button) else { continue }
            entry.key = nil
            apply(entry, on: button)
        }
    }

    // MARK: Test hooks

    /// The width of the item a button shows, in points, or nil when nothing is shown (for tests).
    func shownWidth(of button: NSStatusBarButton) -> CGFloat? {
        shown.object(forKey: button)?.shownWidth
    }

    /// The image the layer of a button shows (for tests).
    func shownContents(of button: NSStatusBarButton) -> CGImage? {
        guard let contents = shown.object(forKey: button)?.contentLayer.contents,
              CFGetTypeID(contents as CFTypeRef) == CGImage.typeID else { return nil }
        // `CALayer.contents` is `Any?`; a CGImage cannot be cast with `as?` (the compiler says it always succeeds), so the type id is checked first.
        return unsafeBitCast(contents as AnyObject, to: CGImage.self)
    }

    /// The sublayer of a button that shows the item (for tests).
    func contentLayer(of button: NSStatusBarButton) -> CALayer? {
        shown.object(forKey: button)?.contentLayer
    }
}
