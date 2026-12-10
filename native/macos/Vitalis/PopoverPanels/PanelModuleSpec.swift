import Foundation

// What differs between the module panels: the kind of chart, its unit and the history series it asks for. The
// numbers match native/windows/Vitalis/Panels (CpuPanelContent, MemoryPanelContent, DiskPanelContent,
// NetworkPanelContent, GpuPanelContent, TemperaturePanelContent). The module codes are the core's
// (`Module::as_str`: cpu, gpu, mem, disk, net, tmp).

/// One series of a chart, as the panel asks for it.
struct ChartSeriesSpec: Equatable {
    /// The history key, for example `cpu.user`.
    var key: String
    /// Key of the legend name in `Panels.strings`.
    var nameKey: String
    /// Color slot: 0 is series-a, 5 is series-f.
    var colorSlot: Int
    /// Key of the numbers entry that holds the current value of the series, for the accessibility summary.
    var liveKey: String?
    /// True when the hero of the panel is the current value of this series.
    var liveIsHero = false
}

/// The layout facts of one module panel.
struct PanelModuleSpec {
    /// The modules that have a panel, in the order of the menu bar items.
    static let modules = ["cpu", "gpu", "mem", "disk", "net", "tmp"]

    /// The module code.
    let module: String
    let kind: PanelChartKind
    let axisUnit: PanelAxisUnit
    /// Unit text appended to the chart values, with its own space.
    let unitSuffix: String
    let decimals: Int
    /// The history carries bytes per second; the chart shows MiB/s or KiB/s.
    let historyScale: Float
    /// The smallest maximum of the value axis, in the unit of the chart (0 for none).
    let axisFloor: Float
    /// True when bar lengths of the process list are a share of 100 (CPU); false when they are relative to the
    /// largest shown value.
    let percentProcessBars: Bool

    /// The spec of a module code, nil for a code without a panel.
    static func spec(for module: String) -> PanelModuleSpec? {
        switch module {
        case "cpu":
            return PanelModuleSpec(module: module, kind: .stackedBars, axisUnit: .percent, unitSuffix: "%", decimals: 0, historyScale: 1, axisFloor: 0, percentProcessBars: true)
        case "mem":
            return PanelModuleSpec(module: module, kind: .stackedBars, axisUnit: .percent, unitSuffix: "%", decimals: 0, historyScale: 1, axisFloor: 0, percentProcessBars: false)
        case "tmp":
            return PanelModuleSpec(module: module, kind: .stackedBars, axisUnit: .other, unitSuffix: "\u{00B0}", decimals: 0, historyScale: 1, axisFloor: 0, percentProcessBars: false)
        case "disk":
            return PanelModuleSpec(module: module, kind: .mirroredBars, axisUnit: .other, unitSuffix: " MiB/s", decimals: 1, historyScale: 1.0 / 1_048_576, axisFloor: 1, percentProcessBars: false)
        case "net":
            return PanelModuleSpec(module: module, kind: .mirroredBars, axisUnit: .other, unitSuffix: " KiB/s", decimals: 0, historyScale: 1.0 / 1_024, axisFloor: 10, percentProcessBars: false)
        case "gpu":
            return PanelModuleSpec(module: module, kind: .lines, axisUnit: .percent, unitSuffix: "%", decimals: 0, historyScale: 1, axisFloor: 0, percentProcessBars: true)
        default:
            return nil
        }
    }

    /// The series of the chart for the current data. Disk follows the selected disk and GPU has one line per
    /// GPU, so both depend on the details; the others are fixed.
    func series(details: PanelDetails?, selectedDiskID: String?) -> [ChartSeriesSpec] {
        switch module {
        case "cpu":
            return [
                ChartSeriesSpec(key: "cpu.user", nameKey: "panel.number.user", colorSlot: 0, liveKey: "user"),
                ChartSeriesSpec(key: "cpu.system", nameKey: "panel.number.system", colorSlot: 1, liveKey: "system"),
            ]
        case "mem":
            // The cached series stays empty on a platform whose core does not record it; the legend hides a
            // series without data.
            return [
                ChartSeriesSpec(key: "mem.used", nameKey: "panel.number.app", colorSlot: 0, liveIsHero: true),
                ChartSeriesSpec(key: "mem.cached", nameKey: "panel.number.cached", colorSlot: 2, liveKey: "cached"),
            ]
        case "tmp":
            return [ChartSeriesSpec(key: "tmp.max", nameKey: "panel.tmp.max", colorSlot: 4, liveIsHero: true)]
        case "net":
            return [
                ChartSeriesSpec(key: "net.rx", nameKey: "panel.net.series.received", colorSlot: 0, liveKey: "down"),
                ChartSeriesSpec(key: "net.tx", nameKey: "panel.net.series.sent", colorSlot: 1, liveKey: "up"),
            ]
        case "disk":
            guard let disk = PanelModuleSpec.selectedDisk(in: details, id: selectedDiskID), let volume = disk.seriesVolumeID else { return [] }
            // The key the core publishes in `history_<field>` wins; without it the core's own rule builds the key.
            return [
                ChartSeriesSpec(key: disk.seriesKey(field: "read", volumeID: volume), nameKey: "panel.disk.number.read", colorSlot: 4, liveKey: "read"),
                ChartSeriesSpec(key: disk.seriesKey(field: "write", volumeID: volume), nameKey: "panel.disk.number.write", colorSlot: 1, liveKey: "write"),
            ]
        case "gpu":
            var seen = Set<Int>()
            return (details?.gpus ?? []).compactMap { gpu in
                guard (0..<ChartMath.lineSlots.count).contains(gpu.slot), seen.insert(gpu.slot).inserted else { return nil }
                return ChartSeriesSpec(key: "gpu.\(gpu.slot).usage", nameKey: "panel.gpu.slot\(gpu.slot)", colorSlot: ChartMath.lineSlots[gpu.slot], liveKey: nil)
            }
        default:
            return []
        }
    }

    /// The disk with `id`, or the first disk when `id` is nil or unknown.
    static func selectedDisk(in details: PanelDetails?, id: String?) -> DiskEntry? {
        let disks = details?.disks ?? []
        return disks.first { $0.id == id } ?? disks.first
    }
}

extension DiskEntry {
    /// The id the history series of this disk use: the volume id the core sends, else the setting id.
    var seriesVolumeID: String? {
        if let volumeID, !volumeID.isEmpty { return volumeID }
        return id.isEmpty ? nil : id
    }

    /// The history series key of `field`: the first series of the `history_<field>` member the core sent, else the key built
    /// from `volumeID` with the core's sanitizing (`DiskSeriesKey`).
    func seriesKey(field: String, volumeID: String) -> String {
        if let key = history[field]?.series.first?.key, !key.isEmpty { return key }
        return DiskSeriesKey.key(volumeID: volumeID, field: field)
    }
}
