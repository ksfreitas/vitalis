import Foundation

// Text rules of the module panels that the core does not apply: the values of the chart (peak, hover readout),
// the limits of the state line, the memory subtitle and the clock of a bucket. The core formats the hero and the
// numbers; these are the same rules (format.rs), with the separators the core was given, so a value reads alike
// in the header and in the chart. Pure functions, so the tests need no window.

enum PanelFormat {
    /// Text of a value that is not available (the same em dash the core and the tray use).
    static let dash = "\u{2014}"

    /// `value` with `decimals` digits (0 to 3) after the decimal mark, rounded half away from zero and grouped
    /// with the group separator. A NaN or infinite value gives the em dash. A negative value that rounds to zero
    /// has no minus sign.
    static func number(_ value: Double, decimals: Int, separators: NumberSeparators) -> String {
        guard value.isFinite else { return dash }
        let places = Swift.min(Swift.max(decimals, 0), 3)
        let factor = pow(10.0, Double(places))
        let rounded = (abs(value) * factor).rounded(.toNearestOrAwayFromZero)
        let negative = value < 0 && rounded > 0
        let whole = UInt64(rounded / factor)
        let fraction = UInt64(rounded.truncatingRemainder(dividingBy: factor))
        var digits = String(whole)
        var grouped = ""
        while digits.count > 3 {
            grouped = separators.group + String(digits.suffix(3)) + grouped
            digits.removeLast(3)
        }
        grouped = digits + grouped
        if places > 0 {
            let padded = String(fraction)
            grouped += separators.decimal + String(repeating: "0", count: places - padded.count) + padded
        }
        return (negative ? "-" : "") + grouped
    }

    /// A chart value with its unit suffix appended as given (the suffix carries its own space: " MiB/s").
    /// A value that is not a number gives the em dash with no suffix.
    static func chartValue(_ value: Float, decimals: Int, suffix: String, separators: NumberSeparators) -> String {
        guard value.isFinite else { return dash }
        return number(Double(value), decimals: decimals, separators: separators) + suffix
    }

    /// A state limit: a whole value has no decimal, any other has one (70, 62,5), then the unit text.
    static func limit(_ value: Double, unitText: String, separators: NumberSeparators) -> String {
        let whole = abs(value - value.rounded()) < 0.05
        return number(value, decimals: whole ? 0 : 1, separators: separators) + unitText
    }

    /// The unit text glued to a limit: `%` for percent, the degree sign for celsius, nothing else.
    static func limitUnit(_ unit: Int?) -> String {
        switch unit {
        case Int(ReadingUnit.percent.rawValue): return "%"
        case Int(ReadingUnit.celsius.rawValue): return "\u{00B0}"
        default: return ""
        }
    }

    /// A byte count with a binary unit and at most one decimal: `1,5 GiB`, `512 B`.
    static func binaryBytes(_ bytes: UInt64, separators: NumberSeparators) -> String {
        let units = ["B", "KiB", "MiB", "GiB", "TiB", "PiB"]
        var scaled = Double(bytes)
        var index = 0
        func decimals(_ unit: Int) -> Int { unit == 0 ? 0 : 1 }
        func rounded(_ value: Double, _ places: Int) -> Double {
            let factor = pow(10.0, Double(places))
            return (value * factor).rounded(.toNearestOrAwayFromZero) / factor
        }
        while index + 1 < units.count && rounded(scaled, decimals(index)) >= 1024 {
            scaled /= 1024
            index += 1
        }
        var places = decimals(index)
        if places > 0 && Int((scaled * 10).rounded(.toNearestOrAwayFromZero)) % 10 == 0 { places = 0 }
        return number(scaled, decimals: places, separators: separators) + " " + units[index]
    }

    /// The installed memory as a number of GiB: no decimal when the size is whole at one decimal place.
    static func installedGiB(_ bytes: UInt64, separators: NumberSeparators) -> String {
        let gib = Double(bytes) / 1_073_741_824
        let tenths = Int((gib * 10).rounded(.toNearestOrAwayFromZero))
        return number(gib, decimals: tenths % 10 == 0 ? 0 : 1, separators: separators)
    }

    /// The local clock of a bucket: `HH:mm`, or with the date (`dd/MM HH:mm` day first, `MM/dd HH:mm` month
    /// first). `wallMs` is Unix milliseconds in UTC, `utcOffsetMinutes` is local time minus UTC.
    static func bucketClock(wallMs: Int64, utcOffsetMinutes: Int, withDate: Bool, dayFirst: Bool) -> String {
        let local = wallMs.floorDivided(by: 1000) + Int64(utcOffsetMinutes) * 60
        let days = local.floorDivided(by: 86_400)
        let secondOfDay = Int(local - days * 86_400)
        let hour = secondOfDay / 3_600
        let minute = secondOfDay % 3_600 / 60
        let time = twoDigits(hour) + ":" + twoDigits(minute)
        guard withDate else { return time }
        let (_, month, day) = civilDate(daysSinceEpoch: days)
        let date = dayFirst ? twoDigits(day) + "/" + twoDigits(month) : twoDigits(month) + "/" + twoDigits(day)
        return date + " " + time
    }

    private static func twoDigits(_ value: Int) -> String {
        value < 10 ? "0\(value)" : "\(value)"
    }

    /// Civil date of a day count since 1970-01-01 (Howard Hinnant's algorithm), valid before 1970 too.
    static func civilDate(daysSinceEpoch days: Int64) -> (year: Int, month: Int, day: Int) {
        let shifted = days + 719_468
        let era = shifted.floorDivided(by: 146_097)
        let dayOfEra = shifted - era * 146_097
        let yearOfEra = (dayOfEra - dayOfEra / 1_460 + dayOfEra / 36_524 - dayOfEra / 146_096) / 365
        let dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100)
        let monthIndex = (5 * dayOfYear + 2) / 153
        let day = Int(dayOfYear - (153 * monthIndex + 2) / 5 + 1)
        let month = Int(monthIndex < 10 ? monthIndex + 3 : monthIndex - 9)
        let year = Int(yearOfEra + era * 400) + (month <= 2 ? 1 : 0)
        return (year, month, day)
    }
}

private extension Int64 {
    /// Division rounded toward negative infinity, so times before 1970 work.
    func floorDivided(by divisor: Int64) -> Int64 {
        let quotient = self / divisor
        return (self % divisor != 0 && (self < 0) != (divisor < 0)) ? quotient - 1 : quotient
    }
}
