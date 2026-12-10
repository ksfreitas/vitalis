import Foundation

// The disk read and write samples of the mirrored chart of a disk item (T129 glue).
//
// The frame carries no disk rates, so they come from the core history (`disk.<volume>.read` and
// `disk.<volume>.write`). Lightness: nothing is asked while no visible disk indicator draws the chart. One answer
// serves every such indicator, and every tick that falls in the same bar of the chart (`bucketMs`, 2 s) reuses it, so
// ticks shorter than a bar ask the history less often than once per tick; at the 3 s default each tick asks again.

/// What the provider needs from the core.
protocol DiskIOSource: AnyObject {
    /// The history volume id of each configured disk, by disk slot. The system disk (empty id in the
    /// settings) maps to the system volume of the capabilities document.
    func diskVolumeIDs() throws -> [Int: String]
    func historyQuery(series: [String], rangeSeconds: UInt32, bars: UInt32) throws -> HistoryResult
}

extension CoreBridge: DiskIOSource {
    func diskVolumeIDs() throws -> [Int: String] {
        let disks = try settings().disks
        let systemID = try capabilities()["volumes"]?.arrayValue?
            .first { $0["system"] == .bool(true) }?["id"]?.stringValue
        var ids: [Int: String] = [:]
        for disk in disks {
            if let id = disk.id.isEmpty ? systemID : disk.id { ids[disk.slot] = id }
        }
        return ids
    }
}

final class DiskIOProvider {
    /// The window of the samples and the number of bars.
    static let rangeSeconds: UInt32 = 60
    /// One bar per point of the disk chart.
    static let bars = UInt32(MenuBarItemSpec.chartSamples)
    /// The width of one bar of the chart, in milliseconds (2 s). The answer is kept while the ticks fall in the same bar, so the saving
    /// applies when the tick is shorter than a bar (a popover open at 1 s, or a 1 s interval). At the 3 s default every tick falls in
    /// another bar and asks again.
    static let bucketMs = UInt64(rangeSeconds) * 1000 / UInt64(bars)
    /// The smallest scale, in bytes per second: an idle disk must not fill the bars. The disk panel uses the
    /// same floor.
    static let floorBytesPerSecond: Float = {
        guard let spec = PanelModuleSpec.spec(for: "disk"), spec.historyScale > 0 else { return 1_048_576 }
        return spec.axisFloor / spec.historyScale
    }()

    private let source: () -> DiskIOSource?
    private var layout: Layout?
    private var volumeIDs: [Int: String]?
    /// The answer of the bar of `answeredBucket`, by indicator id. Nil until the next request asks the history again.
    private var answers: [String: MenuBarDiskIO]?
    /// The bar that `answers` belongs to. Nil when the next tick must ask the history again.
    private var answeredBucket: UInt64?
    /// Number of history queries run (for tests).
    private(set) var queryCount = 0

    init(source: @escaping () -> DiskIOSource?) {
        self.source = source
    }

    /// A new layout: the volumes are looked up again and the answer is dropped.
    func setLayout(_ layout: Layout?) {
        self.layout = layout
        volumeIDs = nil
        answers = nil
        answeredBucket = nil
    }

    /// The settings changed (a disk may now be another volume).
    func settingsChanged() {
        volumeIDs = nil
        answers = nil
        answeredBucket = nil
    }

    /// The answer is stale, for example after the Mac wakes: the next request asks the history again, even inside the same bar.
    func invalidate() {
        answers = nil
        answeredBucket = nil
    }

    /// Call once per tick, before the items are drawn, with the monotonic time of the tick. The answer is kept while the tick is in
    /// the same bar of the chart (`bucketMs`). A tick in another bar drops it, so the next request asks the history again.
    func tickBegan(monotonicMs: UInt64) {
        let bucket = monotonicMs / DiskIOProvider.bucketMs
        guard bucket != answeredBucket else { return }
        answeredBucket = bucket
        answers = nil
    }

    /// The samples of a slot, nil when it has none (the renderer draws the flat fallback).
    func io(for slot: LayoutSlot) -> MenuBarDiskIO? {
        guard MenuBarStyle.isDiskChart(slot), DiskIOProvider.diskSlot(of: slot.indicator) != nil else { return nil }
        if answers == nil { answers = load() }
        return answers?[slot.indicator]
    }

    /// The slot number of a `disk:<n>` indicator.
    static func diskSlot(of indicator: String) -> Int? {
        guard indicator.hasPrefix("disk:") else { return nil }
        return Int(indicator.dropFirst("disk:".count))
    }

    private func load() -> [String: MenuBarDiskIO] {
        let wanted = (layout?.slots ?? []).filter { MenuBarStyle.isDiskChart($0) && DiskIOProvider.diskSlot(of: $0.indicator) != nil }
        guard !wanted.isEmpty, let source = source() else { return [:] }
        do {
            if volumeIDs == nil { volumeIDs = try source.diskVolumeIDs() }
            let ids = volumeIDs ?? [:]
            // The pairs of series keys, in the order of the request: read then write for each indicator.
            var items: [(indicator: String, read: Int, write: Int)] = []
            var keys: [String] = []
            for slot in wanted {
                guard let number = DiskIOProvider.diskSlot(of: slot.indicator), let volume = ids[number],
                      DiskIOProvider.canNameSeries(volume) else { continue }
                items.append((slot.indicator, keys.count, keys.count + 1))
                keys.append(DiskSeriesKey.key(volumeID: volume, field: "read"))
                keys.append(DiskSeriesKey.key(volumeID: volume, field: "write"))
            }
            guard !keys.isEmpty else { return [:] }
            queryCount += 1
            let result = try source.historyQuery(series: keys, rangeSeconds: DiskIOProvider.rangeSeconds, bars: DiskIOProvider.bars)
            // The core answers one series per name, in the order of the request. Any other count means the names do not match the
            // answer, so no item draws a chart from it.
            guard result.series.count == keys.count else { return [:] }
            var answers: [String: MenuBarDiskIO] = [:]
            for item in items {
                if let io = DiskIOProvider.normalize(read: result.series[item.read].average, write: result.series[item.write].average) {
                    answers[item.indicator] = io
                }
            }
            return answers
        } catch {
            // The volumes are kept, so a failing history does not decode the settings and the capabilities again on every tick. The
            // items draw without data meanwhile.
            return [:]
        }
    }

    /// True when a volume id can name the series of its volume. Only an empty id cannot: a comma or a control character is
    /// replaced by `DiskSeriesKey`, as the core does, so the key still matches the one the core stores.
    static func canNameSeries(_ volume: String) -> Bool {
        !volume.isEmpty
    }

    /// Scales bytes per second to 0...1 by the largest value of both series (at least `floor`). A gap (NaN)
    /// counts as zero. Nil when neither series has a single value.
    static func normalize(read: [Float], write: [Float], floor: Float = floorBytesPerSecond) -> MenuBarDiskIO? {
        let known = (read + write).filter { $0.isFinite }
        guard !known.isEmpty else { return nil }
        let scale = max(known.max() ?? 0, floor)
        func scaled(_ values: [Float]) -> [Float] {
            values.suffix(Int(bars)).map { $0.isFinite ? min(max($0 / scale, 0), 1) : 0 }
        }
        return MenuBarDiskIO(read: scaled(read), write: scaled(write))
    }
}

/// The history series key of a disk field, `disk.<id>.<field>`, as the core builds it (`series_disk` and `series_disk_id`
/// in `crates/vitalis-core/src/catalog.rs`). The history query splits its list on commas, so the core replaces each comma
/// and each control character (Unicode category Cc, as Rust `char::is_control`) of the volume id with `_`. A shell that has
/// the panel data reads the key from the `history_<field>` member of the disk card instead; this helper is for the places
/// that have only the volume id.
enum DiskSeriesKey {
    /// The volume id as it is part of a series key.
    static func sanitizedID(_ volumeID: String) -> String {
        guard volumeID.unicodeScalars.contains(where: isReplaced) else { return volumeID }
        var result = String.UnicodeScalarView()
        for scalar in volumeID.unicodeScalars { result.append(isReplaced(scalar) ? "_" : scalar) }
        return String(result)
    }

    /// The series key of `field` (`read`, `write`, `used`, `temp`) of the volume `volumeID`.
    static func key(volumeID: String, field: String) -> String {
        "disk.\(sanitizedID(volumeID)).\(field)"
    }

    private static func isReplaced(_ scalar: Unicode.Scalar) -> Bool {
        scalar == "," || scalar.properties.generalCategory == .control
    }
}
