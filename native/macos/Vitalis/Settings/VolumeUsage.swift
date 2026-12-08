import Foundation

/// How full a volume is, for the thin bar of the Disks page. Behind a protocol so the tests need no real volume.
protocol VolumeUsageReading {
    /// The used share of the volume mounted at `mount`, 0 to 1, or nil when the system does not say.
    func usedFraction(mount: String) -> Double?
}

enum VolumeUsage {
    /// The used share of a volume of `total` bytes with `available` bytes free, clamped to 0 to 1. Nil for an empty volume.
    static func fraction(total: Int64, available: Int64) -> Double? {
        guard total > 0 else { return nil }
        return min(max(Double(total - available) / Double(total), 0), 1)
    }
}

/// Reads the capacity of the mount point once, when the Disks page opens. Nothing runs on a tick.
struct SystemVolumeUsage: VolumeUsageReading {
    func usedFraction(mount: String) -> Double? {
        let keys: Set<URLResourceKey> = [.volumeTotalCapacityKey, .volumeAvailableCapacityKey, .volumeAvailableCapacityForImportantUsageKey]
        guard let values = try? URL(fileURLWithPath: mount).resourceValues(forKeys: keys), let total = values.volumeTotalCapacity else { return nil }
        // The share Finder shows counts purgeable space as free.
        guard let available = values.volumeAvailableCapacityForImportantUsage ?? values.volumeAvailableCapacity.map(Int64.init) else { return nil }
        return VolumeUsage.fraction(total: Int64(total), available: available)
    }
}
