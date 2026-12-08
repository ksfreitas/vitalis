import SwiftUI

/// The history card shared by every module (design ModuleDetails): the section title, the range selector, the
/// legend, the chart with its hover readout, the axis words and the period peak.
struct HistoryCard: View {
    @Environment(\.colorScheme) private var scheme
    @ObservedObject var model: PanelModel
    let texts: PanelTexts

    var body: some View {
        let theme = PanelTheme(scheme)
        let series = model.chartSeries
        PanelCard {
            SectionTitle(text: texts.strings.string("panel.title.history"))
            RangeSelectorView(selected: model.range, strings: texts.strings) { model.select(range: $0) }
            legend(series: series, theme: theme)
            ChartInteractionView(model: model, texts: texts, series: series)
            HStack {
                Text(texts.strings.string(model.range.sinceKey))
                Spacer(minLength: 0)
                Text(texts.strings.string("panel.axis.now"))
            }
            .font(PanelFont.caption)
            .foregroundStyle(theme.inkMuted)
            .accessibilityHidden(true)
            Text(peakLine)
                .font(PanelFont.readout)
                .foregroundStyle(theme.ink)
                .lineLimit(1)
                .accessibilityHidden(true)
        }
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
                    Text(texts.seriesName(model.seriesSpecs[index]))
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

    private var peakLine: String {
        guard model.historyIsCurrent else { return texts.strings.string("panel.history.empty") }
        return texts.strings.string("panel.peak") + ": " + texts.peakText(model.chartPeak, spec: model.spec)
    }
}

/// The chart with its pointer and keyboard behavior: hovering a bucket shows the readout box and the crosshair; the
/// chart is a focus stop where Left and Right move a cursor bucket by bucket and Home and End go to the oldest and the
/// newest. VoiceOver reads the summary (time window, latest values, peak) and can move the cursor with the adjust
/// gesture.
struct ChartInteractionView: View {
    @ObservedObject var model: PanelModel
    let texts: PanelTexts
    let series: [ChartSeriesData]

    @State private var hover: Int?
    @State private var cursor: Int?
    @FocusState private var isFocused: Bool

    var body: some View {
        let width = PanelLayout.textWidth
        let count = series.map(\.samples.count).max() ?? 0
        let axisMax = ChartMath.axisMax(kind: model.spec.kind, unit: model.spec.axisUnit, series: series, floor: model.spec.axisFloor)
        let active = hover ?? cursor
        let readout = active.flatMap { readoutContent(at: $0) }
        ChartCanvas(kind: model.spec.kind, series: series, axisMax: axisMax, activeIndex: active)
            .frame(width: width)
            .overlay(alignment: .topLeading) {
                if let active, let readout {
                    HoverReadout(content: readout, anchorX: ChartMath.bucketCenterX(index: active, sampleCount: count, width: width), plotWidth: width)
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
            .accessibilityElement(children: .ignore)
            .accessibilityLabel(texts.strings.string("panel.title.history"))
            .accessibilityValue(accessibilityValue(cursorReadout: cursor.flatMap { readoutContent(at: $0) }))
            .accessibilityAdjustableAction { direction in
                guard count > 0 else { return }
                cursor = ChartCursor.move(cursor, key: direction == .increment ? .right : .left, count: count)
            }
    }

    private func readoutContent(at index: Int) -> HoverReadoutContent? {
        HoverReadoutBuilder.content(
            index: index,
            series: series,
            names: model.seriesSpecs.map { texts.seriesName($0) },
            timing: model.bucketTiming,
            range: model.range,
            spec: model.spec,
            separators: texts.separators,
            dayFirst: texts.strings.dayFirstDates
        )
    }

    /// The summary of the chart: the time window, the latest values and the peak. While the keyboard cursor is on a
    /// bucket, that bucket's readout leads.
    private func accessibilityValue(cursorReadout: HoverReadoutContent?) -> String {
        let live = model.seriesSpecs.map { texts.liveText(for: $0, details: model.details, disk: model.selectedDisk) }
        let summary = texts.chartSummary(
            range: model.range,
            series: model.seriesSpecs,
            liveTexts: live,
            peak: texts.peakText(model.chartPeak, spec: model.spec),
            hasData: model.historyIsCurrent
        )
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
