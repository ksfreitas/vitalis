import SwiftUI

// The history card is drawn once and fed by a `HistorySource`: the module panel's `PanelModel` (the card of every
// module panel) or the `RowGraphModel` of the floating row chart (architecture decision 10). The card differs only
// in its size and furniture (`HistoryCardLayout`) and in the footer lines the source writes.

/// One line under the chart axis. The module panel has one (`peak`); the row chart adds the minimum and the
/// average, and a title line per series when the row has several.
struct HistoryFooterLine: Equatable {
    enum Style: Equatable {
        /// The name of a series, in caption type.
        case title
        /// The period peak, in readout type. Hovering a bucket of a one-series row chart replaces it.
        case peak
        /// Labeled values spread across the width (minimum, average), in muted mono type.
        case stat
    }

    var style: Style
    var items: [String]
}

/// The size and the furniture of a history card.
struct HistoryCardLayout: Equatable {
    /// Width and height of the plot in points.
    var plotWidth: CGFloat
    var plotHeight: CGFloat
    /// The section title ("History") above the range selector.
    var showsTitle: Bool
    /// The raised card around the content. The row chart sits on the surface of its own window instead.
    var wrapsInCard: Bool
    /// A hovered bucket of a one-series chart shows its time and value in place of the period peak (FR-012);
    /// without it, and for several series, the box over the chart shows them.
    var hoverReplacesPeak: Bool
    /// Space between the footer lines.
    var footerSpacing: CGFloat

    /// The History card of a module panel (design ModuleDetails): 96 pt plot in the 292 pt text column.
    static let panel = HistoryCardLayout(
        plotWidth: PanelLayout.textWidth, plotHeight: ChartMath.plotHeight, showsTitle: true, wrapsInCard: true,
        hoverReplacesPeak: false, footerSpacing: 0
    )

    /// The chart of the floating row window (design RowHoverGraph): a 300 pt window with 12 pt padding, so a 276 pt
    /// plot of 80 pt.
    static let row = HistoryCardLayout(
        plotWidth: RowGraphLayout.plotWidth, plotHeight: RowGraphLayout.plotHeight, showsTitle: false, wrapsInCard: false,
        hoverReplacesPeak: true, footerSpacing: 2
    )
}

/// The measures of the floating row chart (design RowHoverGraph: `.fg` 300 pt wide, padding 12, plot 80 pt).
enum RowGraphLayout {
    static let windowWidth: CGFloat = 300
    static let padding: CGFloat = 12
    static let plotWidth = windowWidth - 2 * padding
    static let plotHeight: CGFloat = 80
}

/// What the history card needs from the model behind it. Main thread only.
protocol HistorySource: ObservableObject {
    /// The selected range.
    var range: PanelRange { get }
    /// The series of the chart in drawing order: their color slots and, through `legendName`, their names.
    var seriesSpecs: [ChartSeriesSpec] { get }
    /// The chart data; every bucket is a gap while the history is not current.
    var chartSeries: [ChartSeriesData] { get }
    /// True when the stored history answers the selected range.
    var historyIsCurrent: Bool { get }
    /// The start of the history window and the width of a bucket, for the hover clock.
    var bucketTiming: (startWallMs: Int64, stepMs: UInt32)? { get }
    var chartKind: PanelChartKind { get }
    var chartAxisUnit: PanelAxisUnit { get }
    /// The smallest maximum of a rate axis, in the unit of the chart values.
    var chartAxisFloor: Float { get }

    /// Selects a range and asks for its history.
    func selectRange(_ range: PanelRange)
    /// The legend and readout name of series `index`.
    func legendName(at index: Int, texts: PanelTexts) -> String
    /// A chart value with its unit, for the hover readout.
    func valueText(_ value: Float, texts: PanelTexts) -> String
    /// The lines under the axis.
    func footer(texts: PanelTexts) -> [HistoryFooterLine]
    /// The sentence VoiceOver reads for the chart.
    func accessibilitySummary(texts: PanelTexts) -> String
}

extension HistorySource {
    /// The hover readout of bucket `index`. `omitSingleName` drops the series name of a one-series chart, whose
    /// name is the row title that the window already shows.
    func readout(at index: Int, series: [ChartSeriesData], texts: PanelTexts, omitSingleName: Bool = false) -> HoverReadoutContent? {
        var names = seriesSpecs.indices.map { legendName(at: $0, texts: texts) }
        if omitSingleName && series.count == 1 { names = [""] }
        return HoverReadoutBuilder.content(
            index: index,
            series: series,
            names: names,
            timing: bucketTiming,
            range: range,
            dayFirst: texts.strings.dayFirstDates,
            format: { valueText($0, texts: texts) }
        )
    }
}

extension PanelModel: HistorySource {
    var chartKind: PanelChartKind { spec.kind }
    var chartAxisUnit: PanelAxisUnit { spec.axisUnit }
    var chartAxisFloor: Float { spec.axisFloor }

    func selectRange(_ newRange: PanelRange) {
        select(range: newRange)
    }

    func legendName(at index: Int, texts: PanelTexts) -> String {
        texts.seriesName(seriesSpecs[index])
    }

    func valueText(_ value: Float, texts: PanelTexts) -> String {
        PanelFormat.chartValue(value, decimals: spec.decimals, suffix: spec.unitSuffix, separators: texts.separators)
    }

    func footer(texts: PanelTexts) -> [HistoryFooterLine] {
        let line = historyIsCurrent
            ? texts.strings.string("panel.peak") + ": " + texts.peakText(chartPeak, spec: spec)
            : texts.strings.string("panel.history.empty")
        return [HistoryFooterLine(style: .peak, items: [line])]
    }

    /// The summary of the chart: the time window, the latest values and the peak.
    func accessibilitySummary(texts: PanelTexts) -> String {
        let live = seriesSpecs.map { texts.liveText(for: $0, details: details, disk: selectedDisk) }
        return texts.chartSummary(
            range: range,
            series: seriesSpecs,
            liveTexts: live,
            peak: texts.peakText(chartPeak, spec: spec),
            hasData: historyIsCurrent
        )
    }
}

/// The history card shared by every module (design ModuleDetails) and by the floating row chart (design
/// RowHoverGraph): the section title, the range selector, the legend, the chart with its hover readout, the axis
/// words and the footer lines (the period peak, and for a row the minimum and the average).
struct HistoryCard<Model: HistorySource>: View {
    @Environment(\.colorScheme) private var scheme
    @ObservedObject var model: Model
    let texts: PanelTexts
    let layout: HistoryCardLayout
    /// The bucket under the pointer or the keyboard cursor, kept here only when the hover replaces the peak.
    @State private var activeBucket: Int?

    init(model: Model, texts: PanelTexts, layout: HistoryCardLayout = .panel) {
        self.model = model
        self.texts = texts
        self.layout = layout
    }

    var body: some View {
        if layout.wrapsInCard {
            PanelCard { content }
        } else {
            VStack(alignment: .leading, spacing: PanelLayout.gap) { content }
                .frame(width: layout.plotWidth, alignment: .leading)
        }
    }

    @ViewBuilder private var content: some View {
        let theme = PanelTheme(scheme)
        let series = model.chartSeries
        if layout.showsTitle {
            SectionTitle(text: texts.strings.string("panel.title.history"))
        }
        RangeSelectorView(selected: model.range, strings: texts.strings) { model.selectRange($0) }
        legend(series: series, theme: theme)
        ChartInteractionView(
            model: model,
            texts: texts,
            series: series,
            layout: layout,
            onActiveChange: layout.hoverReplacesPeak ? { activeBucket = $0 } : nil
        )
        HStack {
            Text(texts.strings.string(model.range.sinceKey))
            Spacer(minLength: 0)
            Text(texts.strings.string("panel.axis.now"))
        }
        .font(PanelFont.caption)
        .foregroundStyle(theme.inkMuted)
        .accessibilityHidden(true)
        footer(series: series, theme: theme)
    }

    private func legend(series: [ChartSeriesData], theme: PanelTheme) -> some View {
        // A series without any data (the cached memory on a platform that does not record it) has no legend entry.
        let visible = visibleSeriesIndexes(series)
        return HStack(spacing: PanelLayout.gap + PanelLayout.tight) {
            ForEach(visible, id: \.self) { index in
                HStack(spacing: PanelLayout.tight) {
                    RoundedRectangle(cornerRadius: 2)
                        .fill(theme.series(model.seriesSpecs[index].colorSlot))
                        .frame(width: 8, height: 8)
                    Text(model.legendName(at: index, texts: texts))
                        .font(PanelFont.caption)
                        .foregroundStyle(theme.inkMuted)
                        .lineLimit(1)
                }
            }
            Spacer(minLength: 0)
        }
        .frame(height: 14)
        .accessibilityHidden(true)
    }

    private func visibleSeriesIndexes(_ series: [ChartSeriesData]) -> [Int] {
        let all = Array(model.seriesSpecs.indices)
        guard model.historyIsCurrent else { return all }
        let withData = all.filter { $0 < series.count && ChartMath.hasData(series[$0]) }
        return withData.isEmpty ? all : withData
    }

    private func footer(series: [ChartSeriesData], theme: PanelTheme) -> some View {
        let lines = model.footer(texts: texts)
        let replacement: String? = layout.hoverReplacesPeak && series.count == 1
            ? activeBucket.flatMap { model.readout(at: $0, series: series, texts: texts, omitSingleName: true) }?.inline
            : nil
        return VStack(alignment: .leading, spacing: layout.footerSpacing) {
            ForEach(Array(lines.enumerated()), id: \.offset) { position, line in
                footerLine(line, replacement: position == 0 ? replacement : nil, theme: theme)
            }
        }
        .accessibilityHidden(true)
    }

    @ViewBuilder private func footerLine(_ line: HistoryFooterLine, replacement: String?, theme: PanelTheme) -> some View {
        switch line.style {
        case .title:
            Text(line.items.first ?? "")
                .font(PanelFont.caption)
                .foregroundStyle(theme.inkMuted)
                .lineLimit(1)
        case .peak:
            Text(replacement ?? line.items.first ?? "")
                .font(PanelFont.readout)
                .foregroundStyle(theme.ink)
                .lineLimit(1)
        case .stat:
            HStack(spacing: PanelLayout.gap) {
                ForEach(Array(line.items.enumerated()), id: \.offset) { index, item in
                    Text(item)
                        .font(PanelFont.captionMono)
                        .foregroundStyle(theme.inkMuted)
                        .lineLimit(1)
                    if index < line.items.count - 1 { Spacer(minLength: 0) }
                }
            }
        }
    }
}

/// The chart with its pointer and keyboard behavior: hovering a bucket shows the readout box and the crosshair; the
/// chart is a focus stop where Left and Right move a cursor bucket by bucket and Home and End go to the oldest and the
/// newest. VoiceOver reads the summary (time window, latest values, peak) and can move the cursor with the adjust
/// gesture.
struct ChartInteractionView<Model: HistorySource>: View {
    @ObservedObject var model: Model
    let texts: PanelTexts
    let series: [ChartSeriesData]
    let layout: HistoryCardLayout
    /// Called with the hovered or focused bucket whenever it changes; nil when nobody listens.
    let onActiveChange: ((Int?) -> Void)?

    @State private var hover: Int?
    @State private var cursor: Int?
    @FocusState private var isFocused: Bool

    init(model: Model, texts: PanelTexts, series: [ChartSeriesData], layout: HistoryCardLayout = .panel, onActiveChange: ((Int?) -> Void)? = nil) {
        self.model = model
        self.texts = texts
        self.series = series
        self.layout = layout
        self.onActiveChange = onActiveChange
    }

    var body: some View {
        let width = layout.plotWidth
        let count = series.map(\.samples.count).max() ?? 0
        let axisMax = ChartMath.axisMax(kind: model.chartKind, unit: model.chartAxisUnit, series: series, floor: model.chartAxisFloor)
        let active = hover ?? cursor
        // A one-series row chart writes the readout in place of the peak, so it has no box over the chart.
        let showsBox = !(layout.hoverReplacesPeak && series.count == 1)
        let readout = showsBox ? active.flatMap { readoutContent(at: $0) } : nil
        ChartCanvas(kind: model.chartKind, series: series, axisMax: axisMax, activeIndex: active, height: layout.plotHeight)
            .frame(width: width)
            .overlay(alignment: .topLeading) {
                if let active, let readout {
                    HoverReadout(
                        content: readout,
                        anchorX: ChartMath.bucketCenterX(index: active, sampleCount: count, width: width),
                        plotWidth: width,
                        plotHeight: layout.plotHeight
                    )
                }
            }
            .contentShape(Rectangle())
            .onContinuousHover { phase in
                switch phase {
                case .active(let point):
                    let index = ChartMath.bucketIndex(at: point.x, sampleCount: count, width: width)
                    if index != hover { hover = index }
                case .ended:
                    if hover != nil { hover = nil }
                }
            }
            .focusable()
            .focused($isFocused)
            .focusEffectDisabled()
            .panelFocusRing(isFocused)
            .onKeyPress(phases: [.down, .repeat]) { press in
                guard let key = ChartCursor.key(for: press.key), count > 0 else { return .ignored }
                cursor = ChartCursor.move(cursor, key: key, count: count)
                return .handled
            }
            .onChange(of: isFocused) { _, focused in
                if !focused { cursor = nil }
            }
            .onChange(of: active) { _, bucket in
                onActiveChange?(bucket)
            }
            .accessibilityElement(children: .ignore)
            .accessibilityLabel(texts.strings.string("panel.title.history"))
            .accessibilityValue(accessibilityValue(cursorReadout: cursor.flatMap { readoutContent(at: $0) }))
            .accessibilityAdjustableAction { direction in
                guard count > 0 else { return }
                cursor = ChartCursor.move(cursor, key: direction == .increment ? .right : .left, count: count)
            }
    }

    private func readoutContent(at index: Int) -> HoverReadoutContent? {
        model.readout(at: index, series: series, texts: texts)
    }

    /// The summary of the chart. While the keyboard cursor is on a bucket, that bucket's readout leads.
    private func accessibilityValue(cursorReadout: HoverReadoutContent?) -> String {
        let summary = model.accessibilitySummary(texts: texts)
        guard let cursorReadout else { return summary }
        return cursorReadout.spoken + ". " + summary
    }
}

/// Keyboard cursor of the chart: Left and Right move it one bucket, Home and End go to the oldest and the newest.
enum ChartCursor {
    static func key(for key: KeyEquivalent) -> RangeKey? {
        switch key {
        case .leftArrow: return .left
        case .rightArrow: return .right
        case .home: return .home
        case .end: return .end
        default: return nil
        }
    }

    /// The cursor after `key`. With no cursor yet, an arrow lands on the newest bucket.
    static func move(_ current: Int?, key: RangeKey, count: Int) -> Int? {
        guard count > 0 else { return nil }
        switch key {
        case .left, .up: return current.map { Swift.max($0 - 1, 0) } ?? count - 1
        case .right, .down: return current.map { Swift.min($0 + 1, count - 1) } ?? count - 1
        case .home: return 0
        case .end: return count - 1
        }
    }
}
