import AppKit

// The menu bar renderer (T129): a `StatusItemPresenter` that draws every indicator as an image.
//
// To use it, set `statusItems.presenter = MenuBarRenderer()` (AppDelegate does this once after it
// creates the `StatusItemController`). The image is a template, tinted by the system for light, dark
// and wallpaper-tinted menu bars, except while the indicator is in a warning or critical state with
// the alert color on: then it is drawn with the token colors of the effective appearance.
//
// The renderer sets the image only. The tooltip and the accessibility label stay the controller's
// (name, value and state word), so nothing is conveyed by the image alone.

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

    private struct CacheKey: Hashable {
        var spec: MenuBarItemSpec
        /// Only colored images depend on the appearance; a template is the same in light and dark.
        var dark: Bool?
    }

    /// What an item shows: one slot with its reading, or the fused network item.
    private enum Source {
        case single(slot: LayoutSlot, reading: Reading?, levels: [Float])
        case fused(FusedNetworkItem)
    }

    /// What a button last showed, and the observation of its appearance while the item is colored.
    private final class Shown {
        var source: Source
        /// Observes the effective appearance. Only a colored item has one (see `observeAppearance`).
        var observation: NSKeyValueObservation?
        /// The key of the image the button shows now. An item whose spec and appearance give the same key is not drawn again.
        var key: CacheKey?
        /// The image the button shows, and the signature of its pixels (see `signature(of:)`). The button holds the image, so the
        /// reference is weak; the signature is kept so the image shown is never hashed again.
        weak var shownImage: NSImage?
        var shownSignature: Int?
        init(source: Source) {
            self.source = source
        }
    }

    private var cache: [CacheKey: NSImage] = [:]
    /// Keys from the least to the most recently used.
    private var recency: [CacheKey] = []
    private let shown = NSMapTable<NSStatusBarButton, Shown>(keyOptions: .weakMemory, valueOptions: .strongMemory)
    private var scaleObserver: NSObjectProtocol?

    /// Number of images in the cache (for tests).
    var cachedImageCount: Int { cache.count }
    /// Images drawn, and images assigned to a button, since the renderer was made (for tests).
    private(set) var drawCount = 0
    private(set) var assignmentCount = 0

    /// Whether the effective appearance of a button is observed now (for tests): only a colored item is.
    func observesAppearance(of button: NSStatusBarButton) -> Bool {
        shown.object(forKey: button)?.observation != nil
    }

    init(diskIO: ((LayoutSlot) -> MenuBarDiskIO?)? = nil, indicatorName: ((String) -> String?)? = nil) {
        self.diskIO = diskIO
        self.indicatorName = indicatorName
        // A move to a screen with another scale needs no new image (every image carries 1x and 2x), but
        // the item is shown again so the system picks the representation of the new screen.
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

    // MARK: Images

    /// The image of a spec for the given appearance. Cached, except an image with a history series (see `MenuBarItemSpec.hasHistory`):
    /// that one is new on every tick, so keeping it would only push out the images that come back.
    func image(for spec: MenuBarItemSpec, dark: Bool) -> NSImage {
        let key = CacheKey(spec: spec, dark: spec.isColored ? dark : nil)
        if let hit = cache[key] {
            if recency.last != key {
                recency.removeAll { $0 == key }
                recency.append(key)
            }
            return hit
        }
        let image = MenuBarDrawing.makeImage(spec: spec, dark: dark)
        drawCount += 1
        guard !spec.hasHistory else { return image }
        cache[key] = image
        recency.append(key)
        while recency.count > Self.cacheLimit {
            cache.removeValue(forKey: recency.removeFirst())
        }
        return image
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

    /// Puts the spec of the item on its button. An item that already shows this spec in this appearance is left alone: nothing is
    /// drawn and nothing is assigned, so an unchanged tick costs no drawing and no layout of the bar.
    private func apply(_ entry: Shown, on button: NSStatusBarButton) {
        let spec = makeSpec(of: entry.source)
        let dark = MenuBarRenderer.isDark(button.effectiveAppearance)
        let key = CacheKey(spec: spec, dark: spec.isColored ? dark : nil)
        guard key != entry.key else { return }
        show(image(for: spec, dark: dark), in: entry, on: button)
        entry.key = key
        observeAppearance(of: entry, on: button, colored: key.dark != nil)
        if !button.title.isEmpty { button.title = "" }
        if button.imagePosition != .imageOnly { button.imagePosition = .imageOnly }
    }

    /// Assigns `image` to the button, unless the button already shows the same pixels. The image shown is known by its signature,
    /// so only the new image is hashed. An image with the same pixels as the one shown is not assigned, so AppKit does not snapshot
    /// the item again. The image is drawn either way (see `image(for:dark:)`).
    private func show(_ image: NSImage, in entry: Shown, on button: NSStatusBarButton) {
        // The same image object means the same pixels: leave the button alone, so an unchanged item costs nothing.
        guard button.image !== image else { return }
        let signature = MenuBarRenderer.signature(of: image)
        if let shownImage = entry.shownImage, shownImage === button.image, signature == entry.shownSignature { return }
        button.image = image
        entry.shownImage = image
        entry.shownSignature = signature
        assignmentCount += 1
    }

    /// Observes the effective appearance of a colored item, and only that: a template is the same in every appearance, so it keeps
    /// no observer. The observer is removed when the item becomes a template, and it ends with the record of the button.
    private func observeAppearance(of entry: Shown, on button: NSStatusBarButton, colored: Bool) {
        guard colored else {
            entry.observation?.invalidate()
            entry.observation = nil
            return
        }
        guard entry.observation == nil else { return }
        entry.observation = button.observe(\.effectiveAppearance, options: []) { [weak self, weak button, weak entry] _, _ in
            guard let self, let button, let entry else { return }
            // Nothing to draw unless the image shown was drawn for the other appearance.
            guard let shownDark = entry.key?.dark, shownDark != MenuBarRenderer.isDark(button.effectiveAppearance) else { return }
            self.apply(entry, on: button)
        }
    }

    static func isDark(_ appearance: NSAppearance) -> Bool {
        appearance.bestMatch(from: [.aqua, .darkAqua]) == .darkAqua
    }

    /// A hash of what an image draws: its size, whether it is a template, and the pixels of each representation. Two images with
    /// the same signature show the same pixels. The hash is 64 bits, so a collision is practically impossible.
    static func signature(of image: NSImage) -> Int {
        var hasher = Hasher()
        hasher.combine(image.size.width)
        hasher.combine(image.size.height)
        hasher.combine(image.isTemplate)
        for case let rep as NSBitmapImageRep in image.representations {
            hasher.combine(rep.pixelsWide)
            hasher.combine(rep.pixelsHigh)
            guard let pixels = rep.cgImage?.dataProvider?.data, let bytes = CFDataGetBytePtr(pixels) else { continue }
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
        let entry = Shown(source: source)
        shown.setObject(entry, forKey: button)
        return entry
    }

    /// Draws every observed item again, from the cache when it can. Each item forgets the key it shows first, so it is looked up
    /// again even when its spec did not change (the screen changed its scale).
    func redrawAll() {
        for button in shown.keyEnumerator().allObjects.compactMap({ $0 as? NSStatusBarButton }) {
            guard let entry = shown.object(forKey: button) else { continue }
            entry.key = nil
            apply(entry, on: button)
        }
    }
}
