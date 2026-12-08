import AppKit

// The data a menu bar item draws (T129).
//
// `MenuBarItemSpec` is a pure value built from a layout slot and a reading. It holds everything the
// drawing needs and nothing else, in a form that is cheap to hash, so it doubles as the cache key of
// the rendered image. The numbers are quantized to 1/64, which is below one pixel in an 18 pt item.

/// The last samples of the disk read and write rates, 0 to 1, newest last. The frame carries no
/// rates (a disk reading holds the used space), so a shell that has them hands them to the renderer
/// through `MenuBarRenderer.diskIO`. The disk chart draws the write above its axis and the read below.
struct MenuBarDiskIO: Equatable {
    var read: [Float]
    var write: [Float]
}

struct MenuBarItemSpec: Hashable {
    /// The macOS display styles the shell draws. An unknown style draws as `text`; `bars`, `columns` and
    /// `read_write` (stored tokens of the core) draw as `chart` (see `MenuBarStyle`).
    enum Style: String {
        case chart
        case ring
        case glyph
        case text

        init(stored: String) {
            self = Style(rawValue: MenuBarStyle.drawn(stored)) ?? .text
        }
    }

    /// What the chart of a `chart` item draws.
    enum Chart {
        /// One series: the area of the recent history.
        case area
        /// Two series around a central axis: the first above it, the second below it (the disk write and
        /// read, the network upload and download).
        case mirrored
    }

    /// The glyph of a module, from `design/vitalis-design-system/assets/Icons`.
    enum Glyph: CaseIterable {
        case cpu
        case gpu
        case memory
        case disk
        case network
        case sensors
    }

    /// What the item looks like. The state colors apply to `warning` and `critical` only.
    enum Look {
        case normal
        case warning
        case critical
        case unavailable
    }

    enum Direction {
        case down
        case up
    }

    /// The unit family of an indicator. The room that the value reserves is the same for every unit, so
    /// the width of an item never depends on the value, only on what the indicator can show.
    enum ValueUnit: CaseIterable {
        case percent
        case celsius
        case rate
    }

    /// Points per series of every chart of the menu bar (the area chart of CPU, GPU, memory, temperature and a single network
    /// rate, and each series of the mirrored chart of the SSD and of the fused network item). Six times the five samples the
    /// first chart version drew, at the same 32 pt width. It is the one number: every history buffer, every query and every
    /// drawing reads it. A short history is padded with zeros on the left, so a chart always has this many points.
    static let chartSamples = 30

    var style: Style
    var chart: Chart
    /// True for the one item that stands for the network upload and download together: two lines (an
    /// arrow and a value each) and the mirrored chart, with no label line.
    var fused: Bool
    var glyph: Glyph
    var look: Look
    /// The label on the first line of a stacked item, for example `CPU`. Empty on a fused item.
    var label: String
    /// The value text with its unit, or a dash when there is no value. On a fused item it is the upload.
    var value: String
    /// The download value of a fused item, empty on every other item.
    var secondValue: String
    /// The unit family of the indicator (from its id, so it is the same before the first reading and
    /// while the reading is unavailable).
    var unit: ValueUnit
    /// Set for the network indicators: draws an arrow with the label.
    var direction: Direction?
    /// 0 to 64.
    var level: UInt8
    /// The samples of the area chart, 0 to 64, oldest first: `chartSamples` of them on a chart item, zeros on any other
    /// (so an item that draws no chart has one key whatever the history).
    var columns: [UInt8]
    /// The series of the mirrored chart, 0 to 64, oldest first: above and below the axis. The disk has the
    /// write above and the read below; a fused network item has the upload above and the download below.
    var above: [UInt8]
    var below: [UInt8]

    /// True when the image carries a color of the state, so it cannot be a template.
    var isColored: Bool { look == .warning || look == .critical }

    /// True when the image of the spec draws a history series: a chart with a sample above zero. Such an image is new on every
    /// tick, so the renderer does not keep it. A flat chart (no sample above zero) has the same key on every tick and is kept.
    var hasHistory: Bool { columns.contains { $0 > 0 } || above.contains { $0 > 0 } || below.contains { $0 > 0 } }

    /// Builds the spec of an item. `reading` is nil until the first frame arrives. `networkName` is the
    /// label the shell gives a network indicator (`DWN`, `UPL`); it replaces the catalog
    /// abbreviation (`DN`, `UP`) of the slot on the label line, in upper case like the other labels.
    /// `io` holds the disk samples of a disk chart; any other item ignores it.
    /// `levels` is the recent history of the reading, 0 to 1, oldest first, that the shell keeps for an area chart; without
    /// it the chart draws the five samples of the reading.
    init(slot: LayoutSlot, reading: Reading?, io: MenuBarDiskIO? = nil, networkName: String? = nil, levels: [Float] = []) {
        style = Style(stored: slot.style)
        chart = style == .chart && slot.indicator.hasPrefix("disk:") ? .mirrored : .area
        fused = false
        glyph = MenuBarItemSpec.glyph(of: slot)
        label = slot.label
        secondValue = ""
        unit = MenuBarItemSpec.unit(of: slot)
        switch slot.indicator {
        case "net.down": direction = .down
        case "net.up": direction = .up
        default: direction = nil
        }
        if direction != nil, let networkName, !networkName.isEmpty {
            label = networkName.uppercased()
        }
        // The disk draws the write above the axis and the read below it.
        let samples = chart == .mirrored ? io : nil
        above = MenuBarItemSpec.series(samples?.write ?? [], count: MenuBarItemSpec.chartSamples)
        below = MenuBarItemSpec.series(samples?.read ?? [], count: MenuBarItemSpec.chartSamples)

        look = MenuBarItemSpec.look(of: slot, reading: reading)
        guard look != .unavailable, let reading else {
            value = StatusItemTextBuilder.noValueTitle
            level = 0
            columns = MenuBarItemSpec.noSamples
            return
        }
        value = MenuBarItemSpec.valueText(of: reading, unit: unit)
        level = MenuBarItemSpec.quantize(reading.level)
        let areaChart = style == .chart && chart == .area
        columns = areaChart ? MenuBarItemSpec.series(levels.isEmpty ? reading.columns : levels, count: MenuBarItemSpec.chartSamples, padEmpty: true) : MenuBarItemSpec.noSamples
    }

    /// Builds the spec of the fused network item: the upload on the first line and above the axis, the
    /// download on the second line and below it. The look follows the worse of the two readings; the rates
    /// have no thresholds, so in practice it is `normal` or `unavailable`.
    init(fused item: FusedNetworkItem) {
        // The item takes the style of the first of its two slots, the one the Settings row shows. `text` draws the two lines
        // alone, with no chart and no room for one; every other style is the chart.
        let lead = item.upload.slot <= item.download.slot ? item.upload : item.download
        style = Style(stored: lead.style) == .text ? .text : .chart
        chart = style == .text ? .area : .mirrored
        fused = true
        glyph = .network
        label = ""
        unit = .rate
        direction = nil
        level = 0
        columns = MenuBarItemSpec.noSamples
        let upLook = MenuBarItemSpec.look(of: item.upload, reading: item.uploadReading)
        let downLook = MenuBarItemSpec.look(of: item.download, reading: item.downloadReading)
        look = MenuBarItemSpec.worse(upLook, downLook)
        func text(_ reading: Reading?, _ look: Look) -> String {
            guard look != .unavailable, let reading else { return StatusItemTextBuilder.noValueTitle }
            return MenuBarItemSpec.valueText(of: reading, unit: .rate)
        }
        value = text(item.uploadReading, upLook)
        secondValue = text(item.downloadReading, downLook)
        // The chart draws the rates the shell kept tick by tick; with none yet it is flat.
        if style == .text {
            above = []
            below = []
        } else {
            above = MenuBarItemSpec.series(upLook == .unavailable ? [] : item.uploadSamples, count: MenuBarItemSpec.chartSamples, padEmpty: true)
            below = MenuBarItemSpec.series(downLook == .unavailable ? [] : item.downloadSamples, count: MenuBarItemSpec.chartSamples, padEmpty: true)
        }
    }

    /// The last `count` samples quantized, padded with zeros on the left. Without samples the series stays empty, unless
    /// `padEmpty` asks for `count` zeros.
    private static func series(_ samples: [Float], count: Int, padEmpty: Bool = false) -> [UInt8] {
        guard !samples.isEmpty || padEmpty else { return [] }
        let kept = samples.suffix(count).map(quantize)
        return [UInt8](repeating: 0, count: count - kept.count) + kept
    }

    /// The look of a reading in a slot: the state colors apply while the slot has the alert color on.
    private static func look(of slot: LayoutSlot, reading: Reading?) -> Look {
        guard let reading, reading.state != .unavailable else { return .unavailable }
        switch reading.state {
        case .warning where slot.alertColor: return .warning
        case .critical where slot.alertColor: return .critical
        default: return .normal
        }
    }

    /// The look of two readings shown as one item. An unavailable reading does not hide the other one: the
    /// item is unavailable only when both are.
    private static func worse(_ first: Look, _ second: Look) -> Look {
        func rank(_ look: Look) -> Int {
            switch look {
            case .unavailable: return -1
            case .normal: return 0
            case .warning: return 1
            case .critical: return 2
            }
        }
        return rank(first) >= rank(second) ? first : second
    }

    /// The samples of an item that draws no area chart.
    private static let noSamples = [UInt8](repeating: 0, count: chartSamples)

    static func quantize(_ value: Float) -> UInt8 {
        guard value.isFinite else { return 0 }
        return UInt8(max(0, min(64, (value * 64).rounded())))
    }

    /// The text of the item. A rate is the compact tray text with its unit letter glued (`25K`, `999M`),
    /// which is at most 3 digits and a letter, so it fits the column of a percent. The other units are
    /// the long text of the core (`53%`, `79°`), or the tray text with the unit that the reading's unit
    /// implies when the core sent none. The detail panels keep the long text of a rate.
    private static func valueText(of reading: Reading, unit: ValueUnit) -> String {
        if unit == .rate, !reading.trayText.isEmpty { return reading.trayTextWithUnit }
        if !reading.longText.isEmpty { return reading.longText }
        switch reading.unit {
        case .percent: return reading.trayText + "%"
        case .celsius: return reading.trayText + "°"
        default: return reading.trayTextWithUnit
        }
    }

    /// The catalog unit of an indicator id: rates for the network, degrees for the temperatures
    /// (`tmp` and the GPU temperature `gtp`), percent for the rest.
    private static func unit(of slot: LayoutSlot) -> ValueUnit {
        if slot.indicator.hasPrefix("net.") { return .rate }
        if slot.indicator == "tmp" || slot.indicator == "gtp" { return .celsius }
        return .percent
    }

    private static func glyph(of slot: LayoutSlot) -> Glyph {
        switch slot.module {
        case "gpu": return .gpu
        case "mem": return .memory
        case "disk": return .disk
        case "net": return .network
        case "tmp": return .sensors
        default: return .cpu
        }
    }
}
