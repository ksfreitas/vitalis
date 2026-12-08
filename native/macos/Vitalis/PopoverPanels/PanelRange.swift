import Foundation

// The history range of a module panel (FR-018): 1 hour (default), 6 hours, 12 hours, 24 hours and 7 days.
// The seconds are the ranges `vt_history_query` serves (tier 0 up to 1 h, tier 1 up to 24 h, tier 2 up to 7 days).

/// A history range of the selector.
enum PanelRange: Int, CaseIterable, Equatable {
    case hour1
    case hours6
    case hours12
    case hours24
    case days7

    /// Every panel opens at 1 hour at each start (spec decision 7).
    static let `default` = PanelRange.hour1

    /// The range in seconds, as `vt_history_query` takes it.
    var seconds: UInt32 {
        switch self {
        case .hour1: return 3_600
        case .hours6: return 21_600
        case .hours12: return 43_200
        case .hours24: return 86_400
        case .days7: return 604_800
        }
    }

    /// Key of the button label in the Panels table.
    var labelKey: String {
        switch self {
        case .hour1: return "panel.range.h1"
        case .hours6: return "panel.range.h6"
        case .hours12: return "panel.range.h12"
        case .hours24: return "panel.range.h24"
        case .days7: return "panel.range.d7"
        }
    }

    /// Key of the axis text "since" in the Panels table.
    var sinceKey: String {
        switch self {
        case .hour1: return "panel.axis.since.h1"
        case .hours6: return "panel.axis.since.h6"
        case .hours12: return "panel.axis.since.h12"
        case .hours24: return "panel.axis.since.h24"
        case .days7: return "panel.axis.since.d7"
        }
    }

    /// Ranges longer than a day show the date in the hover readout.
    var showsDate: Bool { seconds > 86_400 }
}

/// A key of the range selector.
enum RangeKey: Equatable {
    case left
    case right
    case up
    case down
    case home
    case end
}

/// Keyboard rules of the selector. It is one radio group with one tab stop: the arrow keys move the focus and
/// the selection together (clamped at the ends, no wrap), Home and End select the first and the last range.
enum RangeSelectorLogic {
    /// The range after `key`, or nil when the key does not change the selection (an end was reached, or the
    /// key is not a selector key).
    static func selection(after key: RangeKey, from current: PanelRange) -> PanelRange? {
        let all = PanelRange.allCases
        let index = current.rawValue
        let target: Int
        switch key {
        case .left, .up: target = Swift.max(index - 1, 0)
        case .right, .down: target = Swift.min(index + 1, all.count - 1)
        case .home: target = 0
        case .end: target = all.count - 1
        }
        return target == index ? nil : all[target]
    }

    /// The segment of a row of `count` segments that holds `x`, from the left edge of a row `width` points
    /// wide with `gap` points between the segments; nil outside. The left edge belongs to a segment, the
    /// right edge does not.
    static func segment(at x: CGFloat, width: CGFloat, count: Int, gap: CGFloat) -> Int? {
        guard count > 0, width > 0, x >= 0, x < width else { return nil }
        let segmentWidth = (width - CGFloat(count - 1) * gap) / CGFloat(count)
        for index in 0..<count {
            let left = CGFloat(index) * (segmentWidth + gap)
            if x >= left && x < left + segmentWidth { return index }
        }
        return nil
    }
}

/// The range each module had when it was last changed in this process. Nothing is written to disk, so each
/// start begins at 1 hour (spec decision 7). Main thread only.
final class PanelRangeMemory {
    static let shared = PanelRangeMemory()

    private var ranges: [String: PanelRange] = [:]

    func range(for module: String) -> PanelRange {
        ranges[module] ?? .default
    }

    func remember(_ range: PanelRange, for module: String) {
        ranges[module] = range
    }
}
