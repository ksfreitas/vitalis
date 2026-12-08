import AppKit
import SwiftUI

/// How the subtitle of a panel header is laid out. The head (for example the processor model) is never cut
/// with an ellipsis, and the tail (the processor clock, or the reason of an unavailable disk) is never cut either: when the two do not
/// share one line, the tail goes to a second line, and a head that is longer than the line takes two lines.
enum SubtitleLayout: Equatable {
    /// Head, separator and tail on one line.
    case oneLine
    /// The head on the first line and the tail, without the separator, on the second.
    case tailBelow
    /// The head wraps to two lines (scaled down as a last resort) and the tail goes below it.
    case headWraps

    /// Decides the layout from the widths of the head, the separator and the tail, and the line width.
    static func decide(headWidth: CGFloat, tailWidth: CGFloat, separatorWidth: CGFloat = 0, available: CGFloat) -> SubtitleLayout {
        if headWidth <= 0 || tailWidth <= 0 {
            // A lone part has nothing to share the line with.
            return Swift.max(headWidth, tailWidth) <= available ? .oneLine : (headWidth > 0 ? .headWraps : .oneLine)
        }
        if headWidth + separatorWidth + tailWidth <= available { return .oneLine }
        return headWidth <= available ? .tailBelow : .headWraps
    }
}

/// Measures the subtitle text with the font of the panels, so the layout can be decided before the text is drawn.
struct SubtitleMetrics {
    static let font = NSFont.monospacedSystemFont(ofSize: CGFloat(VitalisTokens.captionFontSize), weight: .regular)
    /// The head never takes more than this many lines.
    static let maxHeadLines = 2
    /// Added to a measured width so rounding never makes SwiftUI break a line that fits.
    static let slack: CGFloat = 1

    let head: String
    let tail: String

    var lineHeight: CGFloat { ceil(NSLayoutManager().defaultLineHeight(for: Self.font)) }
    var headWidth: CGFloat { Self.width(head) }
    var tailWidth: CGFloat { Self.width(tail) }
    var separatorWidth: CGFloat { Self.width(PanelTexts.separator) }

    /// The width of everything on one line.
    var idealWidth: CGFloat {
        guard !head.isEmpty, !tail.isEmpty else { return Swift.max(headWidth, tailWidth) }
        return headWidth + separatorWidth + tailWidth
    }

    /// The lines the head takes at `width`, at most `maxHeadLines`.
    func headLines(at width: CGFloat) -> Int {
        guard !head.isEmpty, width > 0 else { return 1 }
        let box = (head as NSString).boundingRect(
            with: NSSize(width: width, height: .greatestFiniteMagnitude),
            options: [.usesLineFragmentOrigin],
            attributes: [.font: Self.font]
        )
        let lines = Int((box.height / lineHeight).rounded())
        return Swift.min(Swift.max(lines, 1), Self.maxHeadLines)
    }

    static func width(_ text: String) -> CGFloat {
        guard !text.isEmpty else { return 0 }
        return ceil((text as NSString).size(withAttributes: [.font: font]).width) + slack
    }
}
