import Foundation

// One menu bar item for the network upload and download (macOS only).
//
// When the layout shows both `net.up` and `net.down`, the menu bar draws them as one item, placed where the
// first of the two is. With only one of them visible, that one stays a single item with its own label. This
// file holds the pure function that decides it. The status item controller and the preview of the Settings
// window both call it, so the preview never differs from the real bar.

/// What the fused network item shows: the two slots with their readings, and the recent rates of its chart.
struct FusedNetworkItem: Equatable {
    var upload: LayoutSlot
    var uploadReading: Reading?
    var download: LayoutSlot
    var downloadReading: Reading?
    /// The recent rates of each direction, 0 to 1, oldest first, on one scale (see `NetworkRateHistory`). The chart draws them
    /// above and below its axis. Empty draws a flat chart.
    var uploadSamples: [Float] = []
    var downloadSamples: [Float] = []
}

/// A fixed-capacity ring of recent samples, oldest first when read. It allocates its storage once (`capacity` values, 4 bytes each)
/// and never grows: a push overwrites the oldest value.
struct SampleRing: Equatable {
    let capacity: Int
    private var storage: [Float]
    private var head = 0
    private(set) var count = 0

    init(capacity: Int = MenuBarItemSpec.chartSamples) {
        self.capacity = max(1, capacity)
        storage = [Float](repeating: 0, count: self.capacity)
    }

    var isEmpty: Bool { count == 0 }

    /// Adds the newest value. A value that is not a finite number counts as zero, and a negative one as zero.
    mutating func push(_ value: Float) {
        let kept = value.isFinite ? max(0, value) : 0
        storage[(head + count) % capacity] = kept
        if count < capacity { count += 1 } else { head = (head + 1) % capacity }
    }

    /// The values, oldest first.
    var values: [Float] { (0..<count).map { storage[(head + $0) % capacity] } }

    /// The largest value, or nil while empty.
    var maximum: Float? { count == 0 ? nil : values.max() }

    static func == (left: SampleRing, right: SampleRing) -> Bool { left.values == right.values }
}

/// The recent levels (0 to 1) of an item with an area chart, kept by the shell because a reading carries five samples only. One
/// ring of `MenuBarItemSpec.chartSamples` floats per visible chart item, fed from the readings of each frame (no sampling of its
/// own, no timer). It lives in the entry of its item, so it exists only while the item is on the bar with the chart style.
struct ChartLevels: Equatable {
    private var ring = SampleRing()

    var values: [Float] { ring.values }

    /// Adds a reading: the first one seeds the ring with the five samples of the reading, a later one adds its level.
    mutating func add(_ reading: Reading) {
        guard reading.state != .unavailable else { return }
        if ring.isEmpty {
            for column in reading.columns { ring.push(min(column, 1)) }
        } else {
            ring.push(min(reading.level, 1))
        }
    }
}

/// The last rates of the two network indicators of a fused item, kept by the shell because a reading carries five samples only.
///
/// It is fed from the readings of each frame (no sampling of its own, no timer), holds at most `capacity` values per direction and
/// lives in the entry of a fused item, so it exists only while that item is on the bar. Both directions are drawn on one scale: the
/// largest rate of both windows, or the floor when every rate is below it, so an idle connection does not fill the chart.
struct NetworkRateHistory: Equatable {
    /// The smallest scale, in bytes per second.
    static let floorBytesPerSecond: Float = 8 * 1024

    let capacity: Int
    private var uploadRing: SampleRing
    private var downloadRing: SampleRing

    init(capacity: Int = MenuBarItemSpec.chartSamples) {
        self.capacity = max(1, capacity)
        uploadRing = SampleRing(capacity: self.capacity)
        downloadRing = SampleRing(capacity: self.capacity)
    }

    var upload: [Float] { uploadRing.values }
    var download: [Float] { downloadRing.values }

    /// Adds the newest rate of a direction, in bytes per second. A value that is not a finite number counts as zero.
    mutating func push(_ bytesPerSecond: Float, upload isUpload: Bool) {
        if isUpload { uploadRing.push(bytesPerSecond) } else { downloadRing.push(bytesPerSecond) }
    }

    /// The two windows scaled to 0 to 1 by the common scale, oldest first.
    func normalized() -> (upload: [Float], download: [Float]) {
        let up = upload
        let down = download
        let scale = max(up.max() ?? 0, down.max() ?? 0, Self.floorBytesPerSecond)
        return (up.map { min($0 / scale, 1) }, down.map { min($0 / scale, 1) })
    }
}

enum StatusItemFusion {
    /// The id of the fused item. It is the module code of the network, so the popover of the item has the
    /// title of the module alone (`Rede`), and the lookups of its button and its module use this id.
    static let networkID = "net"

    static let uploadIndicator = "net.up"
    static let downloadIndicator = "net.down"

    /// One item of the bar: a slot of the layout, or the fused network item.
    enum Item: Equatable {
        case single(LayoutSlot)
        /// The upload and download slots, in the place of the first of the two in the layout.
        case network(upload: LayoutSlot, download: LayoutSlot)

        /// The id the controller and the popover know the item by.
        var id: String {
            switch self {
            case .single(let slot): return slot.indicator
            case .network: return StatusItemFusion.networkID
            }
        }

        /// The layout slots the item stands for: the upload, then the download.
        var slots: [LayoutSlot] {
            switch self {
            case .single(let slot): return [slot]
            case .network(let upload, let download): return [upload, download]
            }
        }
    }

    /// The items of the bar for the visible slots of a layout, in layout order. The first `net.up` and the
    /// first `net.down` become one `network` item at the position of the earlier of the two; a missing one,
    /// a repeated one and every other slot stay single, in their place.
    static func fuse(slots: [LayoutSlot]) -> [Item] {
        guard let uploadIndex = slots.firstIndex(where: { $0.indicator == uploadIndicator }),
              let downloadIndex = slots.firstIndex(where: { $0.indicator == downloadIndicator })
        else { return slots.map(Item.single) }
        let first = min(uploadIndex, downloadIndex)
        var items: [Item] = []
        for (index, slot) in slots.enumerated() {
            if index == first {
                items.append(.network(upload: slots[uploadIndex], download: slots[downloadIndex]))
            } else if index != uploadIndex && index != downloadIndex {
                items.append(.single(slot))
            }
        }
        return items
    }
}
