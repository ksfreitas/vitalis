import Foundation

// The macOS menu bar styles of the shell, and how the style strings of the core map to them.
//
// The core still stores and accepts `bars`, `columns` and `read_write` (its catalog is not touched), but
// the Mac draws and offers four styles only: `chart`, `ring`, `glyph` and `text`. The three old tokens are
// aliases of the chart: a layout or a stored setting that carries one of them is drawn as the chart, and
// Settings shows it as "Label and chart". The chart of a disk is the mirrored write and read chart.

enum MenuBarStyle {
    /// The styles the shell draws and offers, in the order of the Settings menus.
    static let drawn = ["chart", "ring", "glyph", "text"]

    /// The stored tokens that are drawn as the chart. The core accepts `bars` and `read_write` per
    /// module; `columns` is in no core list and is kept here only so an old value still draws.
    static let chartAliases: Set<String> = ["bars", "columns", "read_write"]

    /// The style that draws a stored or layout `style` string. A string the shell does not know stays as
    /// it is (the renderer draws it as `text`).
    static func drawn(_ stored: String) -> String {
        chartAliases.contains(stored) ? "chart" : stored
    }

    /// The string to store for a style the user picked, in a module whose core list is `coreStyles`.
    /// The chart is stored with the first token the core accepts for it: `chart`, or `read_write` (the disk). `bars`
    /// is the last fallback, for a core list that has neither. `columns` is never stored. Nil when the core
    /// accepts no token for the style.
    static func stored(_ style: String, coreStyles: [String]) -> String? {
        guard style == "chart" else { return coreStyles.contains(style) ? style : nil }
        return ["chart", "read_write", "bars"].first { coreStyles.contains($0) }
    }

    /// True when `slot` draws the mirrored disk chart (write above, read below): a disk indicator whose
    /// style is the chart or one of its aliases.
    static func isDiskChart(_ slot: LayoutSlot) -> Bool {
        slot.indicator.hasPrefix("disk:") && drawn(slot.style) == "chart"
    }
}
