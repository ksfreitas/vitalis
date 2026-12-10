import Foundation

// The text of the floating row chart: the values with their unit and the stats lines under the chart (period peak,
// minimum and average, per series). Pure functions of numbers, strings and separators, so the tests need no window.
// The unit is the `VtUnit` code of the row's `history` member (contracts.md, section 1), and the rules are the
// core's (`format.rs`), so a value reads alike in the row, in the header of the chart and in its stats.

/// How a byte rate (unit 3) reads in the row chart. Each row chooses its own: a disk row reads like the core's
/// automatic binary rate, and a network row reads like the Network panel, which follows the network unit of the
/// visible indicator (ADR 0015, amendment). There is no default, so a caller cannot forget to choose.
enum RowRateUnit: Equatable {
    /// Decimal bit/s: `850 kbit/s`, `12,4 Mbit/s`.
    case bitsPerSecond
    /// Binary bytes, the unit chosen by the size: `25 KiB/s`, `1,5 MiB/s`.
    case automatic
    case kibPerSecond
    case mibPerSecond
}

extension RowRateUnit {
    /// The unit of the network rows: the rule of the core's Network panel (`network_unit` in `panel.rs`). The unit
    /// of the visible `net.down` indicator counts, or the one of `net.up` when `net.down` is hidden and `net.up` is
    /// shown; with neither visible it is the unit of `net.down` as stored. Only `bit` writes bit/s; `auto`, `kib`,
    /// `mib` and a missing member write the automatic binary rate, as the core's `network_rate_text` does.
    static func forNetwork(indicators: [IndicatorSetting]) -> RowRateUnit {
        func visible(_ id: String) -> Bool { indicators.contains { $0.visible && $0.id == id } }
        let id = !visible("net.down") && visible("net.up") ? "net.up" : "net.down"
        let unit = NetUnitChoice(member: indicators.first { $0.id == id }?.unit)
        return unit == .bit ? .bitsPerSecond : .automatic
    }
}

/// A value with its unit, by the `VtUnit` code of the row.
enum RowValueFormat {
    /// The bit rate where the core stops: 999.9 Tbit/s.
    static let maxBitsPerSecond = 999.9e12
    private static let bitUnits = ["bit/s", "kbit/s", "Mbit/s", "Gbit/s", "Tbit/s"]

    /// `value` in the unit of `unit` (0 none, 1 percent, 2 bytes, 3 bytes per second, 4 degrees Celsius, 5 hertz,
    /// 6 watts, 7 rpm, 8 frames per second, 9 milliseconds, 10 seconds). A value that is not a number gives the em
    /// dash. A unit the table does not know reads as a plain number.
    static func text(_ value: Float, unit: Int, rate: RowRateUnit, separators: NumberSeparators) -> String {
        guard value.isFinite else { return PanelFormat.dash }
        let number = Double(value)
        switch unit {
        case 1: return PanelFormat.number(number, decimals: 0, separators: separators) + "%"
        case 2: return PanelFormat.binaryBytes(wholeBytes(number), separators: separators)
        case 3: return rateText(number, rate: rate, separators: separators)
        case 4: return PanelFormat.number(number, decimals: 0, separators: separators) + "\u{00B0}"
        case 5: return frequency(number, separators: separators)
        case 6: return trimmed(number, decimals: 1, separators: separators) + " W"
        case 7: return PanelFormat.number(number, decimals: 0, separators: separators) + " rpm"
        case 8: return PanelFormat.number(number, decimals: 0, separators: separators) + " fps"
        case 9: return trimmed(number, decimals: 1, separators: separators) + " ms"
        case 10: return duration(number)
        default: return trimmed(number, decimals: 1, separators: separators)
        }
    }

    /// `value` with `decimals` places and the trailing zeros of the fraction dropped, with the decimal mark when
    /// nothing is left: `3,5`, `3`.
    static func trimmed(_ value: Double, decimals: Int, separators: NumberSeparators) -> String {
        var text = PanelFormat.number(value, decimals: decimals, separators: separators)
        guard decimals > 0, text.contains(separators.decimal) else { return text }
        while text.hasSuffix("0") { text.removeLast() }
        if text.hasSuffix(separators.decimal) { text.removeLast(separators.decimal.count) }
        return text
    }

    private static func wholeBytes(_ value: Double) -> UInt64 {
        let clamped = Swift.min(Swift.max(value, 0), 1.8e19)
        return UInt64(clamped)
    }

    private static func rateText(_ bytesPerSecond: Double, rate: RowRateUnit, separators: NumberSeparators) -> String {
        let bytes = Swift.max(bytesPerSecond, 0)
        switch rate {
        case .bitsPerSecond: return bitRate(bytes, separators: separators)
        case .automatic: return PanelFormat.binaryBytes(wholeBytes(bytes), separators: separators) + "/s"
        case .kibPerSecond: return trimmed(bytes / 1_024, decimals: 1, separators: separators) + " KiB/s"
        case .mibPerSecond: return trimmed(bytes / 1_048_576, decimals: 1, separators: separators) + " MiB/s"
        }
    }

    /// Bit/s with decimal steps: whole bit/s and kbit/s, one decimal from Mbit/s up. A number that rounds to 1000
    /// moves up to the next unit.
    private static func bitRate(_ bytesPerSecond: Double, separators: NumberSeparators) -> String {
        var scaled = Swift.min(bytesPerSecond * 8, maxBitsPerSecond)
        var index = 0
        func decimals(_ unit: Int) -> Int { unit < 2 ? 0 : 1 }
        func rounded(_ value: Double, _ places: Int) -> Double {
            let factor = pow(10.0, Double(places))
            return (value * factor).rounded(.toNearestOrAwayFromZero) / factor
        }
        while index + 1 < bitUnits.count && rounded(scaled, decimals(index)) >= 1000 {
            scaled /= 1000
            index += 1
        }
        return trimmed(scaled, decimals: decimals(index), separators: separators) + " " + bitUnits[index]
    }

    /// Hertz as GHz with two decimals from 999.5 MHz, else MHz, kHz or Hz without decimals.
    private static func frequency(_ hertz: Double, separators: NumberSeparators) -> String {
        let hz = Swift.max(hertz, 0)
        if hz >= 999.5e6 { return PanelFormat.number(hz / 1e9, decimals: 2, separators: separators) + " GHz" }
        if hz >= 1e6 { return PanelFormat.number(hz / 1e6, decimals: 0, separators: separators) + " MHz" }
        if hz >= 1e3 { return PanelFormat.number(hz / 1e3, decimals: 0, separators: separators) + " kHz" }
        return PanelFormat.number(hz, decimals: 0, separators: separators) + " Hz"
    }

    /// Seconds as `H:MM`, the seconds dropped.
    private static func duration(_ seconds: Double) -> String {
        let minutes = Int(Swift.min(Swift.max(seconds, 0), 1e9)) / 60
        let rest = minutes % 60
        return "\(minutes / 60):" + (rest < 10 ? "0\(rest)" : "\(rest)")
    }
}

/// The period figures of one series of a row chart, in the unit of the row. A NaN is a period without data.
struct RowGraphStatsEntry: Equatable {
    /// The series name, set only when the chart has several series (the role name: performance cores, download).
    var name: String?
    var peak: Float
    var minimum: Float
    var average: Float
}

enum RowGraphStats {
    /// The footer lines of the row chart. For each entry: its name (several series only), the period peak, and the
    /// minimum and the average. Without entries (no history yet) there is one line, "No data yet".
    static func footer(entries: [RowGraphStatsEntry], unit: Int, rate: RowRateUnit, strings: PanelStrings, separators: NumberSeparators) -> [HistoryFooterLine] {
        guard !entries.isEmpty else {
            return [HistoryFooterLine(style: .peak, items: [strings.string("panel.history.empty")])]
        }
        func value(_ number: Float) -> String {
            RowValueFormat.text(number, unit: unit, rate: rate, separators: separators)
        }
        var lines: [HistoryFooterLine] = []
        for entry in entries {
            if let name = entry.name { lines.append(HistoryFooterLine(style: .title, items: [name])) }
            lines.append(HistoryFooterLine(style: .peak, items: [strings.string("panel.peak") + ": " + value(entry.peak)]))
            lines.append(HistoryFooterLine(style: .stat, items: [
                strings.string("panel.rowgraph.min") + " " + value(entry.minimum),
                strings.string("panel.rowgraph.avg") + " " + value(entry.average),
            ]))
        }
        return lines
    }

    /// The sentence VoiceOver reads for the chart: the row, the range, and the peak, minimum and average. With
    /// several series each figure is listed by series name.
    static func summary(title: String, range: PanelRange, entries: [RowGraphStatsEntry], unit: Int, rate: RowRateUnit, strings: PanelStrings, separators: NumberSeparators) -> String {
        guard !entries.isEmpty else { return title + ": " + strings.string("panel.history.empty") }
        func joined(_ pick: (RowGraphStatsEntry) -> Float) -> String {
            entries.map { entry in
                let value = RowValueFormat.text(pick(entry), unit: unit, rate: rate, separators: separators)
                return entry.name.map { $0 + " " + value } ?? value
            }.joined(separator: ", ")
        }
        return strings.string(
            "panel.rowgraph.a11y.summary", title, strings.string(range.labelKey), joined(\.peak), joined(\.minimum), joined(\.average)
        )
    }
}
