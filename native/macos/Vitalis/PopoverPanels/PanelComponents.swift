import AppKit
import SwiftUI

// Shared pieces of the module panels (design PopoverPanel, ModuleDetails): the theme from the generated tokens,
// the layout numbers, the type styles, the card, the header and the lists. Nothing here animates: values change
// without a transition, which also honors the system "reduce motion" setting (FR-036).
// The popover as a whole opens and closes with the system transition (ADR 0023).

// MARK: - Layout and type

enum PanelLayout {
    /// Width of every panel in points.
    static let width: CGFloat = 340
    /// space-3: padding of a card and of the panel.
    static let pad = CGFloat(VitalisTokens.space3)
    /// space-2: gap between cards.
    static let gap = CGFloat(VitalisTokens.space2)
    /// space-1.
    static let tight = CGFloat(VitalisTokens.space1)
    static let cardRadius = CGFloat(VitalisTokens.radiusMd)
    static let smallRadius = CGFloat(VitalisTokens.radiusSm)
    /// Width of the text column inside a card: 340 - 2 * 12 - 2 * 12.
    static let textWidth = width - 4 * pad
    /// Rows of a list and their pitch.
    static let processRowHeight: CGFloat = 22
    static let numberRowHeight: CGFloat = 18
    static let focusRing: CGFloat = 2
}

enum PanelFont {
    static let hero = Font.system(size: CGFloat(VitalisTokens.metricHeroFontSize), weight: .semibold).monospacedDigit()
    static let title = Font.system(size: CGFloat(VitalisTokens.titleFontSize), weight: .semibold)
    static let body = Font.system(size: CGFloat(VitalisTokens.bodyFontSize))
    static let caption = Font.system(size: CGFloat(VitalisTokens.captionFontSize))
    static let captionMono = Font.system(size: CGFloat(VitalisTokens.captionFontSize), design: .monospaced)
    static let readout = Font.system(size: CGFloat(VitalisTokens.readoutFontSize), design: .monospaced)
    static let label = Font.system(size: CGFloat(VitalisTokens.readoutFontSize))
}

// MARK: - Theme

/// The colors of the design tokens for one appearance.
struct PanelTheme {
    let scheme: ColorScheme

    init(_ scheme: ColorScheme) {
        self.scheme = scheme
    }

    private var tokens: VitalisTokens.ThemeColors { scheme == .dark ? VitalisTokens.dark : VitalisTokens.light }

    static func color(_ rgba: VitalisTokens.Rgba) -> Color {
        Color(.sRGB, red: Double(rgba.r) / 255, green: Double(rgba.g) / 255, blue: Double(rgba.b) / 255, opacity: Double(rgba.a) / 255)
    }

    var surface: Color { PanelTheme.color(tokens.surface) }
    var surfaceRaised: Color { PanelTheme.color(tokens.surfaceRaised) }
    var surfaceSunken: Color { PanelTheme.color(tokens.surfaceSunken) }
    var ink: Color { PanelTheme.color(tokens.ink) }
    var inkMuted: Color { PanelTheme.color(tokens.inkMuted) }
    var border: Color { PanelTheme.color(tokens.border) }
    var borderStrong: Color { PanelTheme.color(tokens.borderStrong) }
    var brand: Color { PanelTheme.color(tokens.brand) }
    var onBrand: Color { PanelTheme.color(tokens.onBrand) }
    var focus: Color { PanelTheme.color(tokens.focus) }

    /// series-a to series-f by slot 0 to 5.
    func series(_ slot: Int) -> Color {
        let colors = [tokens.seriesA, tokens.seriesB, tokens.seriesC, tokens.seriesD, tokens.seriesE, tokens.seriesF]
        return PanelTheme.color(colors[Swift.min(Swift.max(slot, 0), colors.count - 1)])
    }

    /// Normal, warning and critical have their status color; every other state is muted. A state is never
    /// shown by color alone: the word always goes with it.
    func state(_ state: ReadingState) -> Color {
        switch state {
        case .normal: return PanelTheme.color(tokens.statusOk)
        case .warning: return PanelTheme.color(tokens.statusWarn)
        case .critical: return PanelTheme.color(tokens.statusCrit)
        case .unavailable, .noThresholds: return inkMuted
        }
    }

    /// The color of a hero value by its role: the ink, the warning or critical status color, or the muted ink. The
    /// hero never uses the normal status color (the blue of the old state dot).
    func hero(_ tone: PanelHeroTone) -> Color {
        switch tone {
        case .ink: return ink
        case .warning: return state(.warning)
        case .critical: return state(.critical)
        case .muted: return inkMuted
        }
    }
}

/// True when the system asks for less motion. The panel content never animates. The popover that holds it does, and
/// reads this to turn its transition off (ADR 0023).
enum PanelMotion {
    static var reduceMotionRequested: Bool {
        NSWorkspace.shared.accessibilityDisplayShouldReduceMotion
    }
}

extension View {
    /// Removes every implicit animation below this view. Panel values change in place, with no transition.
    func panelNoAnimation() -> some View {
        transaction { $0.animation = nil }
    }
}

// MARK: - Card and text pieces

/// A card on `surface-raised` with the design padding and radius.
struct PanelCard<Content: View>: View {
    @Environment(\.colorScheme) private var scheme
    private let spacing: CGFloat
    private let content: Content

    init(spacing: CGFloat = PanelLayout.gap, @ViewBuilder content: () -> Content) {
        self.spacing = spacing
        self.content = content()
    }

    var body: some View {
        VStack(alignment: .leading, spacing: spacing) {
            content
        }
        .padding(PanelLayout.pad)
        .frame(width: PanelLayout.width - 2 * PanelLayout.pad, alignment: .leading)
        .background(PanelTheme(scheme).surfaceRaised, in: RoundedRectangle(cornerRadius: PanelLayout.cardRadius))
    }
}

/// The title of a section of a card.
struct SectionTitle: View {
    @Environment(\.colorScheme) private var scheme
    let text: String

    var body: some View {
        Text(text)
            .font(PanelFont.title)
            .foregroundStyle(PanelTheme(scheme).ink)
            .accessibilityAddTraits(.isHeader)
    }
}

/// A 2 pt focus ring in the `focus` token, drawn outside the control it surrounds.
struct PanelFocusRing: ViewModifier {
    @Environment(\.colorScheme) private var scheme
    let active: Bool
    var cornerRadius = PanelLayout.smallRadius

    func body(content: Content) -> some View {
        content.overlay {
            if active {
                RoundedRectangle(cornerRadius: cornerRadius + PanelLayout.focusRing)
                    .strokeBorder(PanelTheme(scheme).focus, lineWidth: PanelLayout.focusRing)
                    .padding(-PanelLayout.focusRing)
                    .allowsHitTesting(false)
            }
        }
    }
}

extension View {
    func panelFocusRing(_ active: Bool, cornerRadius: CGFloat = PanelLayout.smallRadius) -> some View {
        modifier(PanelFocusRing(active: active, cornerRadius: cornerRadius))
    }
}

/// A filled bar on a sunken track, for a share of a whole. A nil share is a missing value: the bar draws nothing, not
/// even the track, so it never reads as an empty bar (0 %). Its frame stays, so the row layout does not move.
struct ShareBar: View {
    @Environment(\.colorScheme) private var scheme
    let fraction: Double?
    var fill: Color?
    var width: CGFloat
    var height: CGFloat = 6

    /// The width of the fill of a bar `width` points wide for `fraction`, clamped to 0 to 1; nil for a missing value,
    /// which draws no track either.
    static func fillWidth(fraction: Double?, width: CGFloat) -> CGFloat? {
        guard let fraction else { return nil }
        return width * CGFloat(Swift.min(Swift.max(fraction, 0), 1))
    }

    var body: some View {
        let theme = PanelTheme(scheme)
        ZStack(alignment: .leading) {
            if let fillWidth = Self.fillWidth(fraction: fraction, width: width) {
                RoundedRectangle(cornerRadius: PanelLayout.smallRadius).fill(theme.surfaceSunken)
                RoundedRectangle(cornerRadius: PanelLayout.smallRadius)
                    .fill(fill ?? theme.series(0))
                    .frame(width: fillWidth)
            }
        }
        .frame(width: width, height: height)
        .accessibilityHidden(true)
    }
}

// MARK: - Header

/// The layout of the header. The left column holds the title, with the subtitle under it, and the right column holds
/// the hero alone, its top aligned with the title. The subtitle is laid out in the left column, so it gets the width
/// that is left beside the hero and never the whole header.
enum PanelHeaderLayout {
    /// Width of the header: the panel without its padding.
    static let width = PanelLayout.width - 2 * PanelLayout.pad
    /// The gap between the title and the subtitle under it, in points.
    static let subtitleGap: CGFloat = 2

    /// The hero font, as `PanelFont.hero` draws it.
    private static let heroFont = NSFont.monospacedDigitSystemFont(ofSize: CGFloat(VitalisTokens.metricHeroFontSize), weight: .semibold)

    /// The width of the hero column for `hero`: the text as it is drawn, and at least the width of `100%`, so a
    /// percentage whose digits change does not move the title column from one tick to the next.
    static func heroColumnWidth(hero: String) -> CGFloat {
        max(heroTextWidth(hero), heroTextWidth("100%"))
    }

    /// What is left of the first row for the title beside a hero column of `heroColumnWidth`.
    static func titleColumnWidth(heroColumnWidth: CGFloat) -> CGFloat {
        width - heroColumnWidth - PanelLayout.gap
    }

    /// The width of the left column, where the subtitle is laid out, beside the hero `hero`.
    static func subtitleColumnWidth(hero: String) -> CGFloat {
        titleColumnWidth(heroColumnWidth: heroColumnWidth(hero: hero))
    }

    /// The width of `text` in the hero font, with the slack of `SubtitleMetrics` so the text is not cut.
    private static func heroTextWidth(_ text: String) -> CGFloat {
        ceil((text as NSString).size(withAttributes: [.font: heroFont]).width) + SubtitleMetrics.slack
    }
}

/// The header of a panel: the title with the subtitle under it in the left column, and the hero alone in the right
/// column. The state word is not drawn: VoiceOver speaks it with the rest (`accessibilityName`).
struct PanelHeaderView: View {
    @Environment(\.colorScheme) private var scheme
    let header: PanelHeaderText

    var body: some View {
        let theme = PanelTheme(scheme)
        let heroColumn = PanelHeaderLayout.heroColumnWidth(hero: header.hero)
        HStack(alignment: .top, spacing: PanelLayout.gap) {
            VStack(alignment: .leading, spacing: PanelHeaderLayout.subtitleGap) {
                Text(header.title)
                    .font(PanelFont.title)
                    .foregroundStyle(theme.ink)
                    .lineLimit(1)
                if !header.subtitleHead.isEmpty || !header.subtitleTail.isEmpty {
                    PanelSubtitle(head: header.subtitleHead, tail: header.subtitleTail)
                        .foregroundStyle(theme.inkMuted)
                }
                if let reason = header.reasonLine {
                    Text(reason)
                        .font(PanelFont.caption)
                        .foregroundStyle(theme.inkMuted)
                        .lineLimit(2)
                }
            }
            .frame(width: PanelHeaderLayout.titleColumnWidth(heroColumnWidth: heroColumn), alignment: .leading)
            Text(header.hero)
                .font(PanelFont.hero)
                .foregroundStyle(theme.hero(header.heroTone))
                .lineLimit(1)
                .fixedSize(horizontal: true, vertical: false)
                .frame(width: heroColumn, alignment: .trailing)
        }
        .frame(width: PanelHeaderLayout.width, alignment: .leading)
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(accessibilityName)
    }

    /// `Processor, <subtitle>, 53%, Normal`: the title, the subtitle, the hero and the state word.
    var accessibilityName: String {
        var parts = [header.title]
        let subtitle = header.subtitleHead + (header.subtitleTail.isEmpty || header.subtitleHead.isEmpty ? "" : PanelTexts.separator) + header.subtitleTail
        if !subtitle.isEmpty { parts.append(subtitle) }
        parts.append(header.hero)
        parts.append(header.state == .unavailable && !header.reason.isEmpty ? header.reason : header.stateLine)
        return parts.filter { !$0.isEmpty }.joined(separator: ", ")
    }
}

/// The subtitle of a header, under the title: the head (for example the processor model) and the tail (the processor
/// clock, or the reason of an unavailable disk). The head takes up to two lines; see `SubtitleLayout` for where the tail goes.
struct PanelSubtitle: View {
    let head: String
    let tail: String

    var body: some View {
        // Three texts, and the layout shows the ones the decision needs: the head, the tail after a separator
        // (one line) and the tail alone (below the head). The others get no room and are clipped.
        SubtitleFlow(metrics: SubtitleMetrics(head: head, tail: tail)) {
            SubtitleSlot { Text(head).lineLimit(SubtitleMetrics.maxHeadLines).minimumScaleFactor(0.8) }
            SubtitleSlot { Text(head.isEmpty || tail.isEmpty ? tail : PanelTexts.separator + tail).lineLimit(1).fixedSize(horizontal: true, vertical: false) }
            SubtitleSlot { Text(tail).lineLimit(1).fixedSize(horizontal: true, vertical: false) }
        }
        .font(PanelFont.captionMono)
    }
}

/// A box that takes exactly the size it is proposed and clips its text, so a slot with no room draws nothing.
private struct SubtitleSlot<Content: View>: View {
    @ViewBuilder let content: Content

    var body: some View {
        Color.clear.overlay(alignment: .topLeading) { content }.clipped()
    }
}

/// Lays out the three slots of `PanelSubtitle` from the decision of `SubtitleLayout`.
private struct SubtitleFlow: SwiftUI.Layout {
    let metrics: SubtitleMetrics

    private struct Plan {
        var size: CGSize
        var head: CGRect
        var inline: CGRect
        var below: CGRect
    }

    private func plan(available proposed: CGFloat?) -> Plan {
        let ideal = metrics.idealWidth
        let available = Swift.min(proposed ?? ideal, ideal)
        let line = metrics.lineHeight
        let zero = CGRect.zero
        guard ideal > 0 else { return Plan(size: .zero, head: zero, inline: zero, below: zero) }
        switch SubtitleLayout.decide(headWidth: metrics.headWidth, tailWidth: metrics.tailWidth, separatorWidth: metrics.separatorWidth, available: available) {
        case .oneLine:
            // A lone tail shows its inline text, which has no separator.
            let headWidth = metrics.headWidth
            return Plan(
                size: CGSize(width: ideal, height: line),
                head: CGRect(x: 0, y: 0, width: headWidth, height: line),
                inline: CGRect(x: headWidth, y: 0, width: ideal - headWidth, height: line),
                below: zero
            )
        case .tailBelow:
            return Plan(
                size: CGSize(width: Swift.max(metrics.headWidth, metrics.tailWidth), height: 2 * line),
                head: CGRect(x: 0, y: 0, width: metrics.headWidth, height: line),
                inline: zero,
                below: CGRect(x: 0, y: line, width: metrics.tailWidth, height: line)
            )
        case .headWraps:
            let lines = CGFloat(metrics.headLines(at: available))
            let below = metrics.tailWidth > 0
            return Plan(
                size: CGSize(width: available, height: (lines + (below ? 1 : 0)) * line),
                head: CGRect(x: 0, y: 0, width: available, height: lines * line),
                inline: zero,
                below: below ? CGRect(x: 0, y: lines * line, width: metrics.tailWidth, height: line) : zero
            )
        }
    }

    func sizeThatFits(proposal: ProposedViewSize, subviews: LayoutSubviews, cache: inout ()) -> CGSize {
        let width = proposal.width.flatMap { $0.isFinite ? $0 : nil }
        return plan(available: width).size
    }

    func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize, subviews: LayoutSubviews, cache: inout ()) {
        guard subviews.count == 3 else { return }
        let plan = plan(available: bounds.width)
        for (subview, frame) in zip(subviews, [plan.head, plan.inline, plan.below]) {
            subview.place(
                at: CGPoint(x: bounds.minX + frame.minX, y: bounds.minY + frame.minY),
                anchor: .topLeading,
                proposal: ProposedViewSize(width: frame.width, height: frame.height)
            )
        }
    }
}

// MARK: - Numbers

/// A card of label and value rows.
struct NumbersCard: View {
    @Environment(\.colorScheme) private var scheme
    let title: String?
    let rows: [NumberRowText]
    /// More rows than this scroll inside the card, so a long list (the temperature zones) cannot push the
    /// popover past its maximum height. Nil never scrolls.
    var maxVisibleRows: Int? = nil

    private static let rowHeight: CGFloat = 16
    private static let rowSpacing: CGFloat = 2

    var body: some View {
        let theme = PanelTheme(scheme)
        PanelCard(spacing: PanelLayout.gap) {
            if let title { SectionTitle(text: title) }
            if let limit = maxVisibleRows, rows.count > limit {
                ScrollView(.vertical) { rowList(theme) }
                    .frame(height: CGFloat(limit) * (Self.rowHeight + Self.rowSpacing) - Self.rowSpacing)
            } else {
                rowList(theme)
            }
        }
    }

    private func rowList(_ theme: PanelTheme) -> some View {
        // A card with a chart row keeps the room of the chart icon on every row, so the values line up.
        let iconRoom = rows.contains { $0.hasGraph } ? RowGraphChrome.iconSlot : 0
        return VStack(spacing: Self.rowSpacing) {
            ForEach(Array(rows.enumerated()), id: \.offset) { _, row in
                HStack(spacing: PanelLayout.gap) {
                    Text(row.label)
                        .font(PanelFont.label)
                        .foregroundStyle(theme.inkMuted)
                        .lineLimit(1)
                        // The friendly name keeps its room; the raw sensor name after it gives way first.
                        .layoutPriority(1)
                    if let detail = row.detail {
                        Text(detail)
                            .font(PanelFont.caption)
                            .foregroundStyle(theme.inkMuted)
                            .lineLimit(1)
                            .minimumScaleFactor(0.8)
                    }
                    Spacer(minLength: 0)
                    Text(row.value)
                        .font(PanelFont.readout)
                        .foregroundStyle(row.state.map { theme.state($0) } ?? theme.ink)
                        .lineLimit(1)
                        // The longest Wi-Fi link text (802.11a/b/g, 2,4 GHz, canal 11) shrinks a little instead of being cut.
                        .minimumScaleFactor(0.8)
                        .padding(.trailing, iconRoom)
                        .layoutPriority(2)
                }
                .frame(height: Self.rowHeight)
                .accessibilityElement(children: .ignore)
                .accessibilityLabel(row.spokenLabel)
                .accessibilityValue(row.spokenValue)
                // Rows with a history open the floating chart; the others stay plain (FR-010a, FR-011).
                .rowGraphRow(id: row.hasGraph ? row.graphID : nil)
            }
        }
    }
}

// MARK: - Processes

/// The layout of a process card. It shows `PanelTexts.processRows` rows at a fixed height, and a list with more rows
/// scrolls inside that height, as the numbers cards do. Pure, so the tests check it without a view.
enum ProcessListLayout {
    /// The height of the visible rows, whatever the number of rows the list holds.
    static var height: CGFloat { CGFloat(PanelTexts.processRows) * PanelLayout.processRowHeight }

    /// True when the list has more rows than the card shows, so it scrolls.
    static func scrolls(rowCount: Int) -> Bool { rowCount > PanelTexts.processRows }
}

/// The process card: the rows of the module, with empty rows so the card keeps its height. A longer list scrolls inside
/// the same height; the rows keep the order the core sends them in.
struct ProcessesCard: View {
    @Environment(\.colorScheme) private var scheme
    let title: String
    let rows: [ProcessRowText]
    let emptyText: String
    /// Shows a GPU badge between the name and the value.
    var showsBadge = false

    var body: some View {
        let theme = PanelTheme(scheme)
        PanelCard {
            SectionTitle(text: title)
            if ProcessListLayout.scrolls(rowCount: rows.count) {
                ScrollView(.vertical) {
                    VStack(spacing: 0) {
                        ForEach(Array(rows.enumerated()), id: \.offset) { _, item in
                            row(item, theme: theme)
                        }
                    }
                }
                .frame(height: ProcessListLayout.height)
            } else {
                VStack(spacing: 0) {
                    ForEach(0..<PanelTexts.processRows, id: \.self) { index in
                        if index < rows.count {
                            row(rows[index], theme: theme)
                        } else if index == 0 && rows.isEmpty && !emptyText.isEmpty {
                            Text(emptyText)
                                .font(PanelFont.body)
                                .foregroundStyle(theme.inkMuted)
                                .lineLimit(1)
                                .frame(maxWidth: .infinity, minHeight: PanelLayout.processRowHeight, alignment: .leading)
                        } else {
                            Color.clear.frame(height: PanelLayout.processRowHeight).accessibilityHidden(true)
                        }
                    }
                }
            }
        }
    }

    private func row(_ row: ProcessRowText, theme: PanelTheme) -> some View {
        HStack(spacing: PanelLayout.gap) {
            Text(row.name)
                .font(PanelFont.body)
                .foregroundStyle(theme.ink)
                .lineLimit(1)
                .truncationMode(.middle)
                .frame(maxWidth: .infinity, alignment: .leading)
            if showsBadge, let badge = row.badge {
                Text(badge)
                    .font(PanelFont.caption)
                    .foregroundStyle(theme.ink)
                    .padding(.horizontal, 6)
                    .frame(height: 16)
                    .background(theme.surfaceSunken, in: RoundedRectangle(cornerRadius: PanelLayout.smallRadius))
            }
            ShareBar(fraction: row.fraction, width: 48)
            Text(row.value)
                .font(PanelFont.readout)
                .foregroundStyle(theme.ink)
                .lineLimit(1)
                .frame(width: showsBadge ? 64 : 88, alignment: .trailing)
        }
        .frame(height: PanelLayout.processRowHeight)
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(row.badge.map { "\(row.name), \($0)" } ?? row.name)
        .accessibilityValue(row.value)
    }
}

// MARK: - Scaffold

/// The tallest a panel may be, in points: the popover's maximum height. The tests raise it to measure the natural
/// height of a panel, which the cap would otherwise hide.
private struct PanelMaxHeightKey: EnvironmentKey {
    static let defaultValue: CGFloat = PopoverLayout.heightRange.upperBound
}

extension EnvironmentValues {
    /// The tallest a panel may be; see `PanelMaxHeightKey`.
    var panelMaxHeight: CGFloat {
        get { self[PanelMaxHeightKey.self] }
        set { self[PanelMaxHeightKey.self] = newValue }
    }
}

/// The vertical stack that every module panel uses: 12 pt of padding, 8 pt between cards, 340 pt wide. A panel taller
/// than the popover's maximum height scrolls inside it, so its bottom is never cut. A panel that fits keeps its
/// natural height: the frame only caps the height, and the scroll view takes the height its content needs. Nothing is
/// measured while the panel draws, so the scroll costs nothing per tick.
struct PanelScaffold<Content: View>: View {
    @Environment(\.colorScheme) private var scheme
    @Environment(\.panelMaxHeight) private var maxHeight
    private let content: Content

    init(@ViewBuilder content: () -> Content) {
        self.content = content()
    }

    /// True when a panel whose content is `contentHeight` points tall scrolls at `cap`. `body` follows the same rule
    /// through its frame; this function states it for the tests.
    static func needsScroll(contentHeight: CGFloat, cap: CGFloat = PopoverLayout.heightRange.upperBound) -> Bool {
        contentHeight > cap
    }

    var body: some View {
        ScrollView(.vertical) {
            VStack(alignment: .leading, spacing: PanelLayout.gap) {
                content
            }
            .padding(PanelLayout.pad)
            .frame(width: PanelLayout.width, alignment: .topLeading)
        }
        // The indicators show only while the content overflows the cap, which is the system behavior of a scroll view.
        .scrollBounceBehavior(.basedOnSize)
        .frame(width: PanelLayout.width)
        .frame(maxHeight: maxHeight)
        .background(PanelTheme(scheme).surface)
        .panelNoAnimation()
    }
}
