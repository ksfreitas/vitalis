import Foundation

// What the settings window knows about the catalog of the core (catalog.rs, settings.rs): the indicators, the
// styles each module allows on macOS, the limits of thresholds and disks, and the sample readings of the preview.
//
// The tray labels and the unit letters of the rates are literals that mirror the icon labels of the core catalog.
// They are the accepted exception of AGENTS.md to the rule that user-visible strings come from the resource files.

/// How one indicator is treated by the window.
struct IndicatorPolicy: Equatable {
    /// Catalog id (`cpu`, `net.down`, ...). Every `disk:<slot>` shares the disk policy, whose id is `disk`.
    var id: String
    /// Module code: `cpu`, `gpu`, `mem`, `disk`, `net` or `tmp`.
    var module: String
    /// Tray label of the catalog (a literal that mirrors the core).
    var label: String
    /// True when the indicator has a warning and a critical threshold.
    var hasThresholds: Bool
    /// Highest threshold: 100 for percentages, 120 for temperatures.
    var maxThreshold: Double
    /// True for the rates, which have a unit option instead of thresholds.
    var isRate: Bool { module == "net" }
}

/// A unit choice of a network rate (`unit` of `net.down` and `net.up`): automatic (KiB/s, MiB/s or GiB/s by the rate), a fixed
/// binary unit (KiB/s or MiB/s) or bit/s, a decimal unit whose tray letters are the lowercase `k`, `m`, `g` and `t`.
enum NetUnitChoice: String, CaseIterable, Equatable {
    case auto
    case kib
    case mib
    case bit

    /// The member written to settings. `auto` is the absent member and is never written.
    var memberValue: String? { self == .auto ? nil : rawValue }

    /// The choice of a stored member. An absent or unknown value is automatic.
    init(member: String?) {
        self = member.flatMap(NetUnitChoice.init(rawValue:)) ?? .auto
    }
}

enum SettingsCatalog {
    /// The indicators of the catalog, in catalog order (without the disks).
    static let policies: [IndicatorPolicy] = [
        IndicatorPolicy(id: "cpu", module: "cpu", label: "CPU", hasThresholds: true, maxThreshold: 100),
        IndicatorPolicy(id: "gpu", module: "gpu", label: "GPU", hasThresholds: true, maxThreshold: 100),
        IndicatorPolicy(id: "gtp", module: "gpu", label: "GTP", hasThresholds: true, maxThreshold: 120),
        IndicatorPolicy(id: "vram", module: "gpu", label: "VRAM", hasThresholds: true, maxThreshold: 100),
        IndicatorPolicy(id: "mem", module: "mem", label: "MEM", hasThresholds: true, maxThreshold: 100),
        IndicatorPolicy(id: "net.down", module: "net", label: "DN", hasThresholds: false, maxThreshold: 0),
        IndicatorPolicy(id: "net.up", module: "net", label: "UP", hasThresholds: false, maxThreshold: 0),
        IndicatorPolicy(id: "tmp", module: "tmp", label: "TMP", hasThresholds: true, maxThreshold: 120),
    ]

    /// The policy of the one network row of the window. The core keeps two indicators (`net.down` and `net.up`), and the bar
    /// shows them as one item when both are visible, so the window has one row for the pair (id `net`).
    static let networkPolicy = IndicatorPolicy(id: StatusItemFusion.networkID, module: "net", label: "NET", hasThresholds: false, maxThreshold: 0)

    /// The two indicators of the network row, in the order of the catalog.
    static let networkMembers = [StatusItemFusion.downloadIndicator, StatusItemFusion.uploadIndicator]

    /// The unit a network rate has by default, as the core writes it for a new file: bit/s. Restore default goes back to it.
    static let defaultRateUnit = NetUnitChoice.bit

    /// The ids a row stands for: the two network indicators for the network row, the row's own id for any other.
    static func members(of id: String) -> [String] {
        id == StatusItemFusion.networkID ? networkMembers : [id]
    }

    /// The policy shared by every `disk:<slot>` indicator.
    static let diskPolicy = IndicatorPolicy(id: "disk", module: "disk", label: "SSD", hasThresholds: true, maxThreshold: 100)

    /// The policy of an indicator id, or nil for an id the catalog does not know.
    static func policy(for id: String) -> IndicatorPolicy? {
        if diskSlot(of: id) != nil { return diskPolicy }
        return policies.first { $0.id == id }
    }

    // MARK: Styles

    /// The macOS styles the core accepts for a module (its catalog's `macos_styles`), as it stores them. A
    /// patch carries one of these strings, so it stays valid.
    static func coreStyles(module: String) -> [String] {
        switch module {
        case "cpu", "gpu": return ["chart", "bars", "ring", "glyph", "text"]
        case "mem": return ["chart", "ring", "glyph", "text"]
        case "disk": return ["read_write", "ring", "glyph", "text"]
        case "net": return ["chart", "text"]
        case "tmp": return ["chart", "ring", "glyph", "text"]
        default: return []
        }
    }

    /// The style a new indicator of a module gets (the core's `macos_default_style`), as it stores it. It is one of
    /// `coreStyles(module:)`, but not always the first: the temperature keeps `glyph`. Nil for an unknown module.
    static func defaultStyle(module: String) -> String? {
        switch module {
        case "cpu", "gpu", "mem", "net": return "chart"
        case "disk": return "read_write"
        case "tmp": return "glyph"
        default: return nil
        }
    }

    /// The styles the window offers for a module and the Mac draws: the core's list with the bar charts gone
    /// (`bars`, `columns` and `read_write` are the chart, `MenuBarStyle`), in the core's order. The default is `defaultStyle(module:)`.
    static func allowedStyles(module: String) -> [String] {
        var styles: [String] = []
        for stored in coreStyles(module: module) {
            let style = MenuBarStyle.drawn(stored)
            if !styles.contains(style) { styles.append(style) }
        }
        return styles
    }

    /// Every style the window offers for some module (used by tests).
    static let everyStyle = MenuBarStyle.drawn

    static func isStyleAllowed(_ style: String, module: String) -> Bool {
        allowedStyles(module: module).contains(style)
    }

    /// The string a patch carries for `style` in `module`, one the core accepts. Nil when the module does not offer it.
    static func storedStyle(for style: String, module: String) -> String? {
        guard isStyleAllowed(style, module: module) else { return nil }
        return MenuBarStyle.stored(style, coreStyles: coreStyles(module: module))
    }

    /// The key of the name of a style in `Settings.strings`.
    static func styleNameKey(_ style: String) -> String { "settings.style.\(style)" }

    // MARK: Temperature scale

    /// Lowest and highest value of the minimum of the temperature scale, in degrees Celsius (the core's `SCALE_MIN_RANGE`).
    static let scaleMinRange = -20...100
    /// Lowest and highest value of the maximum of the temperature scale (the core's `SCALE_MAX_RANGE`).
    static let scaleMaxRange = 20...150
    /// Least number of degrees between the minimum and the maximum (the core's `SCALE_MIN_SPAN_C`).
    static let scaleMinimumSpan = 20
    /// The minimum and the maximum when the settings have no member for them (the core's defaults).
    static let defaultScaleMin = 0
    static let defaultScaleMax = 95

    /// `true` for the indicators with a temperature scale: the temperature (`tmp`) and the GPU temperature (`gtp`), as the
    /// core's `is_temperature_indicator`. Every scale rule of the window goes through this one predicate.
    static func hasScale(_ id: String) -> Bool { id == "tmp" || id == "gtp" }

    /// The 0 to 1 level of a temperature on its scale, the core's formula: `(value - min) / (max - min)`, clamped. A scale
    /// without a span gives 0.
    static func temperatureLevel(_ value: Double, minC: Int, maxC: Int) -> Float {
        let span = Double(maxC - minC)
        guard span > 0, value.isFinite else { return 0 }
        return Float(Swift.min(Swift.max((value - Double(minC)) / span, 0), 1))
    }

    /// The default warning and critical thresholds of an indicator (the core's `default_warn` and `default_crit`), or nil for
    /// the rates, which have none. A contract test compares them with the real core.
    static func defaultThresholds(for policy: IndicatorPolicy, id: String) -> (warn: Double, crit: Double)? {
        guard policy.hasThresholds else { return nil }
        switch id {
        case "gtp": return (80, 90)
        case "tmp": return (80, 95)
        default: return (70, 90)
        }
    }

    // MARK: Disks

    /// Most disks the settings list (the core's `MAX_DISKS`). Slots run from 0 to 7.
    static let maxDisks = 8
    /// The system disk slot. It is never removed.
    static let systemDiskSlot = 0
    /// Longest tray label of a disk, in characters.
    static let maxDiskLabelChars = 4

    /// The id of the indicator of a disk slot.
    static func diskIndicatorID(slot: Int) -> String { "disk:\(slot)" }

    /// The slot of a `disk:<slot>` id, or nil for any other id.
    static func diskSlot(of id: String) -> Int? {
        guard id.hasPrefix("disk:") else { return nil }
        let digits = id.dropFirst(5)
        guard digits.count == 1, let slot = Int(digits), (0..<maxDisks).contains(slot) else { return nil }
        return slot
    }

    // MARK: Sample readings of the preview

    /// A sample of the preview. It is not a measurement: it shows how an item looks with a value in the middle of its
    /// range.
    struct Sample {
        var value: Double
        /// The same rate in MiB/s, for a rate whose unit is fixed to MiB/s.
        var mibValue: Double
        var columns: [Float]
    }

    static func sample(for id: String) -> Sample {
        if diskSlot(of: id) != nil { return Sample(value: 88, mibValue: 0, columns: [0.80, 0.84, 0.86, 0.90, 0.88]) }
        switch id {
        case "cpu": return Sample(value: 53, mibValue: 0, columns: [0.31, 0.42, 0.38, 0.47, 0.53])
        case "gpu": return Sample(value: 29, mibValue: 0, columns: [0.18, 0.24, 0.22, 0.33, 0.29])
        case "gtp": return Sample(value: 62, mibValue: 0, columns: [0.45, 0.50, 0.48, 0.55, 0.52])
        case "vram": return Sample(value: 45, mibValue: 0, columns: [0.40, 0.42, 0.41, 0.44, 0.45])
        case "mem": return Sample(value: 71, mibValue: 0, columns: [0.60, 0.64, 0.66, 0.70, 0.71])
        case "net.down": return Sample(value: 25, mibValue: 2, columns: [0.10, 0.30, 0.20, 0.40, 0.25])
        case "net.up": return Sample(value: 181, mibValue: 0.5, columns: [0.20, 0.50, 0.30, 0.60, 0.45])
        case "tmp": return Sample(value: 67, mibValue: 0, columns: [0.50, 0.55, 0.52, 0.60, 0.56])
        default: return Sample(value: 0, mibValue: 0, columns: [0, 0, 0, 0, 0])
        }
    }

    /// A smooth, repeatable sample series of `count` points in 0...1 (a sum of two waves). Not a measurement.
    private static func wave(_ count: Int, base: Float, first: Float, second: Float, phase: Float) -> [Float] {
        (0..<count).map { index in
            let t = Float(index) / Float(max(count - 1, 1))
            return min(max(base + first * sin(t * 6.3 + phase) + second * sin(t * 17.0 + phase * 2), 0.02), 1)
        }
    }

    /// The sample levels of the area chart of an indicator in the preview, 0 to 1, newest last, `chartSamples` of them: a repeatable wave
    /// around the mean of the indicator's sample that ends on its last value. Not a measurement.
    static func sampleLevels(for id: String) -> [Float] {
        let columns = sample(for: id).columns
        guard let last = columns.last else { return [] }
        let mean = columns.reduce(0, +) / Float(columns.count)
        var levels = wave(MenuBarItemSpec.chartSamples, base: mean, first: 0.14, second: 0.06, phase: Float(id.utf8.reduce(0) { ($0 + Int($1)) % 7 }) * 0.5)
        levels[levels.count - 1] = last
        return levels
    }

    /// The sample rates of the fused network item in the preview, 0 to 1, newest last: the upload above the axis and the download
    /// below it. One value per point of the chart.
    static let sampleNetworkHistory: (upload: [Float], download: [Float]) = (
        wave(MenuBarItemSpec.chartSamples, base: 0.40, first: 0.25, second: 0.10, phase: 0.4),
        wave(MenuBarItemSpec.chartSamples, base: 0.30, first: 0.18, second: 0.12, phase: 2.0)
    )

    /// The sample disk rates of the disk chart: the write goes above the axis and the read below it.
    static let sampleDiskIO = MenuBarDiskIO(
        read: wave(MenuBarItemSpec.chartSamples, base: 0.30, first: 0.22, second: 0.10, phase: 1.1),
        write: wave(MenuBarItemSpec.chartSamples, base: 0.22, first: 0.15, second: 0.12, phase: 3.0)
    )
}

/// One row of the Indicators tab: the stored setting joined with the catalog and the capabilities.
struct IndicatorRow: Identifiable, Equatable {
    var id: String
    var visible: Bool
    var style: String
    var warn: Double?
    var crit: Double?
    var alertColor: Bool
    var keepHistoryHidden: Bool
    var unit: NetUnitChoice
    /// The minimum and the maximum of the temperature scale as stored; nil when the member is absent (the default).
    var scaleMinC: Int? = nil
    var scaleMaxC: Int? = nil
    var policy: IndicatorPolicy
    /// The tray label: the catalog label, or the label the user gave a disk.
    var label: String
    /// The reason code when the module of the indicator is unavailable on this Mac, else nil.
    var unavailableReason: UInt8?

    var allowedStyles: [String] { SettingsCatalog.allowedStyles(module: policy.module) }
}

/// The preview reading of a row: a sample value in the middle of the range, in the state the row's thresholds give.
enum PreviewReading {
    /// `strings` gives the decimal mark of the long text of a bit/s rate; the window passes its own. Without it that text rounds to
    /// whole numbers.
    ///
    /// `usedPercent` is the real used share of a disk volume, 0 to 100, which replaces the placeholder of a disk row.
    static func make(for row: IndicatorRow, slot: Int, strings: SettingsStrings? = nil, usedPercent: Double? = nil) -> Reading {
        guard row.unavailableReason == nil else {
            return Reading(slot: slot, state: .unavailable, unit: .none, changed: true, unitLetter: nil, reasonCode: row.unavailableReason ?? 0,
                           value: .nan, level: 0, columns: [0, 0, 0, 0, 0], trayText: "", longText: "")
        }
        var sample = SettingsCatalog.sample(for: row.id)
        if let usedPercent, usedPercent.isFinite {
            sample.value = usedPercent
            if !sample.columns.isEmpty {
                sample.columns[sample.columns.count - 1] = Float(Swift.min(Swift.max(usedPercent / 100, 0), 1))
            }
        }
        if row.policy.isRate {
            let rate = rateText(sample, unit: row.unit, strings: strings)
            let value = row.unit == .mib ? sample.mibValue : sample.value
            return Reading(slot: slot, state: .noThresholds, unit: .bytesPerSecond, changed: true, unitLetter: rate.letter, reasonCode: 0,
                           value: Float(value), level: Float(sample.columns.last ?? 0), columns: sample.columns,
                           trayText: rate.text, longText: rate.longText)
        }
        let isCelsius = row.policy.maxThreshold > 100
        var state = ReadingState.normal
        if let crit = row.crit, sample.value >= crit {
            state = .critical
        } else if let warn = row.warn, sample.value >= warn {
            state = .warning
        }
        let text = String(Int(sample.value))
        // A temperature is placed on its own scale, as the core places it; a percentage is its value over 100.
        let level = isCelsius
            ? SettingsCatalog.temperatureLevel(sample.value, minC: row.scaleMinC ?? SettingsCatalog.defaultScaleMin,
                                               maxC: row.scaleMaxC ?? SettingsCatalog.defaultScaleMax)
            : Float(sample.value / row.policy.maxThreshold)
        return Reading(slot: slot, state: state, unit: isCelsius ? .celsius : .percent, changed: true, unitLetter: nil, reasonCode: 0,
                       value: Float(sample.value), level: level, columns: sample.columns,
                       trayText: text, longText: text + (isCelsius ? "°" : "%"))
    }

    /// The tray number, its unit letter and the long text of a rate sample in the unit of the rate. The bytes are binary (`K`,
    /// `M`, KiB/s, MiB/s). bit/s is decimal: a KiB/s sample is 8.192 kbit/s, and every step of 1000 moves to the next unit, up to
    /// Tbit/s, as the core writes it. The letters `k`, `m`, `g` and `t` are lowercase, so they do not read as bytes. From Mbit/s
    /// up the long text has one decimal, with the decimal mark of the window's language (`strings`), as the core writes it.
    private static func rateText(_ sample: SettingsCatalog.Sample, unit: NetUnitChoice, strings: SettingsStrings?) -> (text: String, letter: Character, longText: String) {
        switch unit {
        case .bit:
            let steps: [(letter: Character, name: String)] = [("k", "kbit/s"), ("m", "Mbit/s"), ("g", "Gbit/s"), ("t", "Tbit/s")]
            var value = sample.value * 8.192
            var step = 0
            while step + 1 < steps.count && Int(value.rounded()) >= 1000 {
                value /= 1000
                step += 1
            }
            let text = String(Int(value.rounded()))
            let number = step == 0 ? text : (strings?.number(value) ?? text)
            return (text, steps[step].letter, "\(number) \(steps[step].name)")
        case .mib:
            let text = String(Int(sample.mibValue.rounded()))
            return (text, "M", "\(text) MiB/s")
        case .auto, .kib:
            let text = String(Int(sample.value.rounded()))
            return (text, "K", "\(text) KiB/s")
        }
    }

    /// The layout slot the renderer draws for a row.
    static func slot(for row: IndicatorRow, index: Int) -> LayoutSlot {
        LayoutSlot(slot: index, indicator: row.id, label: row.label, style: row.style, module: row.policy.module,
                   gpuSlot: nil, alertColor: row.alertColor)
    }
}
