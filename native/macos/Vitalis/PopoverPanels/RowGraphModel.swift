import Combine
import Foundation

/// The range the user chose last in a floating row chart, kept in memory for the rest of the app run. It is one
/// value shared by every floating chart, not one per row, and it is separate from `PanelRangeMemory`: a pick here
/// never reaches a panel. Until a pick it is nil and a new chart starts at the panel's range. Nothing is written
/// to disk, so each start begins at the panel's range again. It has no timer. Main thread only.
final class RowGraphRangeMemory {
    static let shared = RowGraphRangeMemory()

    /// The last range picked in a floating chart; nil until the first pick.
    private(set) var range: PanelRange?

    func remember(_ range: PanelRange) {
        self.range = range
    }
}

/// The state of one floating row chart while it is open (architecture decision 9, FR-012 to FR-014): the row's
/// series, its own range and the history of that range.
///
/// The range starts at the range last picked in a floating chart (`RowGraphRangeMemory`), or at the range the panel
/// has when the chart opens while nothing was picked. It never goes back to the panel: choosing another range here
/// does not touch the panel's `PanelModel` or `PanelRangeMemory`. The history is asked when the chart opens,
/// when the range changes and then at most every `historyPeriodMs` (10 s) while it is open. A closed model asks for
/// nothing and holds no history; it needs no timer, because the host calls `refresh` on its own tick, as it does for
/// `PanelModel`. A new model is made for each row that opens. Main thread only.
final class RowGraphModel: ObservableObject, HistorySource {
    /// The history is asked again at most this often while nothing else changed (the panel's cadence).
    static let defaultHistoryPeriodMs = PanelModel.defaultHistoryPeriodMs
    /// The smallest maximum of a rate axis, in bytes per second (10 KiB/s, as the Network panel).
    static let rateAxisFloor: Float = 10_240

    /// The row name, which is also the legend name of a series without a role.
    let title: String
    /// The `history` member of the row: its unit and its series.
    let rowHistory: RowHistory
    let seriesSpecs: [ChartSeriesSpec]
    /// How a rate (unit 3) is written. Chosen by the row (`RowGraphRowInfo.rate`).
    let rate: RowRateUnit
    /// Called after the range of an open chart changed and its history was asked, so the host can announce the
    /// new summary (T011). Not called for a closed chart.
    var onRangeChanged: (() -> Void)?

    @Published private(set) var range: PanelRange
    @Published private(set) var result: HistoryResult?
    @Published private(set) var isOpen = false

    private let source: PanelDataSource
    private let bars: UInt32
    private let historyPeriodMs: UInt64
    private let rangeMemory: RowGraphRangeMemory?
    private var historyDirty = true
    private var lastHistoryMs: UInt64?
    /// The range the stored result answers; a different range drops it from the chart.
    private var resultRange: PanelRange

    /// Number of history queries made, for tests.
    private(set) var historyQueryCount = 0

    /// - Parameters:
    ///   - title: the row name.
    ///   - history: the `history` member of the row.
    ///   - range: the range the panel has now. It is read once and never written back. It is used only when
    ///     `rangeMemory` holds no pick.
    ///   - colorSlot: the color of a series without a role (the panel color of the row).
    ///   - rate: how a rate (unit 3) is written; the caller must choose, there is no default.
    ///   - rangeMemory: the last range picked in a floating chart. It is read once here and written by every
    ///     `select(range:)`; nil (the default) keeps the model independent of it.
    init(
        title: String,
        history: RowHistory,
        range: PanelRange,
        source: PanelDataSource,
        colorSlot: Int = 0,
        rate: RowRateUnit,
        bars: UInt32 = ChartMath.barCount,
        historyPeriodMs: UInt64 = RowGraphModel.defaultHistoryPeriodMs,
        rangeMemory: RowGraphRangeMemory? = nil
    ) {
        self.title = title
        self.rowHistory = history
        self.seriesSpecs = RowGraphModel.specs(for: history, colorSlot: colorSlot)
        self.rate = rate
        self.source = source
        self.bars = bars
        self.historyPeriodMs = historyPeriodMs
        self.rangeMemory = rangeMemory
        let start = rangeMemory?.range ?? range
        self.range = start
        self.resultRange = start
    }

    // MARK: Lifecycle

    /// Opens the chart and asks for its history at once.
    func open(nowMs: UInt64 = PanelClock.nowMs()) {
        guard !isOpen else { return }
        isOpen = true
        historyDirty = true
        queryHistoryIfDue(nowMs: nowMs)
    }

    /// Closes the chart. It drops the history and asks for nothing more.
    func close() {
        guard isOpen else { return }
        isOpen = false
        historyDirty = true
        lastHistoryMs = nil
        if result != nil { result = nil }
    }

    /// Asks for the history when it is due. Called by the host on every tick while the chart is open; a closed
    /// model does nothing.
    func refresh(nowMs: UInt64 = PanelClock.nowMs()) {
        guard isOpen else { return }
        queryHistoryIfDue(nowMs: nowMs)
    }

    /// Selects the range of this chart and remembers it for the charts that open next. The history is asked at once
    /// while the chart is open.
    func select(range newRange: PanelRange, nowMs: UInt64 = PanelClock.nowMs()) {
        guard newRange != range else { return }
        range = newRange
        rangeMemory?.remember(newRange)
        historyDirty = true
        if isOpen {
            queryHistoryIfDue(nowMs: nowMs)
            onRangeChanged?()
        }
    }

    // MARK: Series

    /// The series of a row: one per entry of its `history` member, in that order. A role names the series and fixes
    /// its color (performance cores `series-a`, efficiency cores `series-b`, download `series-a`, upload `series-b`);
    /// a series without a role takes `colorSlot` (the panel color), then the next slots.
    static func specs(for history: RowHistory, colorSlot: Int) -> [ChartSeriesSpec] {
        history.series.enumerated().map { index, item in
            let slot: Int
            let nameKey: String
            switch item.role ?? 0 {
            case RowHistoryRole.performanceCores:
                slot = 0
                nameKey = "panel.cpu.cores.performance"
            case RowHistoryRole.efficiencyCores:
                slot = 1
                nameKey = "panel.cpu.cores.efficiency"
            case RowHistoryRole.download:
                slot = 0
                nameKey = "panel.net.number.down"
            case RowHistoryRole.upload:
                slot = 1
                nameKey = "panel.net.number.up"
            default:
                slot = (colorSlot + index) % 6
                nameKey = ""
            }
            return ChartSeriesSpec(key: item.key, nameKey: nameKey, colorSlot: slot, liveKey: nil)
        }
    }

    /// How the series are drawn: bars for one series, mirrored bars for download and upload, lines for the others
    /// (a sum of frequencies or of clock classes means nothing, so they never stack).
    static func chartKind(for history: RowHistory) -> PanelChartKind {
        if history.series.count <= 1 { return .stackedBars }
        let roles = history.series.compactMap(\.role)
        if roles.contains(RowHistoryRole.download) || roles.contains(RowHistoryRole.upload) { return .mirroredBars }
        return .lines
    }

    // MARK: HistorySource

    var historyIsCurrent: Bool {
        result != nil && resultRange == range
    }

    var chartSeries: [ChartSeriesData] {
        ChartMath.series(from: historyIsCurrent ? result : nil, specs: seriesSpecs, factor: 1, bars: Int(bars))
    }

    var bucketTiming: (startWallMs: Int64, stepMs: UInt32)? {
        guard historyIsCurrent, let result else { return nil }
        return (result.startWallMs, result.stepMs)
    }

    var chartKind: PanelChartKind { RowGraphModel.chartKind(for: rowHistory) }

    /// Percent rows use the fixed 0 to 100 axis; every other unit uses the nice ceiling of the peak.
    var chartAxisUnit: PanelAxisUnit {
        rowHistory.unit == Int(ReadingUnit.percent.rawValue) ? .percent : .other
    }

    var chartAxisFloor: Float {
        rowHistory.unit == Int(ReadingUnit.bytesPerSecond.rawValue) ? RowGraphModel.rateAxisFloor : 0
    }

    func selectRange(_ newRange: PanelRange) {
        select(range: newRange)
    }

    func legendName(at index: Int, texts: PanelTexts) -> String {
        guard seriesSpecs.indices.contains(index) else { return title }
        let key = seriesSpecs[index].nameKey
        return key.isEmpty ? title : texts.strings.string(key)
    }

    func valueText(_ value: Float, texts: PanelTexts) -> String {
        RowValueFormat.text(value, unit: rowHistory.unit, rate: rate, separators: texts.separators)
    }

    func footer(texts: PanelTexts) -> [HistoryFooterLine] {
        RowGraphStats.footer(entries: statsEntries(texts: texts), unit: rowHistory.unit, rate: rate, strings: texts.strings, separators: texts.separators)
    }

    func accessibilitySummary(texts: PanelTexts) -> String {
        RowGraphStats.summary(
            title: title, range: range, entries: statsEntries(texts: texts), unit: rowHistory.unit, rate: rate,
            strings: texts.strings, separators: texts.separators
        )
    }

    /// The period peak, minimum and average of each series, from the reply; empty while the history is not current.
    /// The series carry their names only when there are several.
    func statsEntries(texts: PanelTexts) -> [RowGraphStatsEntry] {
        guard historyIsCurrent, let result else { return [] }
        return seriesSpecs.indices.map { index in
            let stats = index < result.series.count ? result.series[index] : nil
            return RowGraphStatsEntry(
                name: seriesSpecs.count > 1 ? legendName(at: index, texts: texts) : nil,
                peak: stats?.periodPeak ?? .nan,
                minimum: stats?.periodMin ?? .nan,
                average: stats?.periodAvg ?? .nan
            )
        }
    }

    // MARK: Private

    private func queryHistoryIfDue(nowMs: UInt64) {
        guard !seriesSpecs.isEmpty else { return }
        let due = historyDirty || lastHistoryMs.map { nowMs &- $0 >= historyPeriodMs } ?? true
        guard due else { return }
        historyDirty = false
        lastHistoryMs = nowMs
        historyQueryCount += 1
        do {
            let reply = try source.historyQuery(series: seriesSpecs.map(\.key), rangeSeconds: range.seconds, bars: bars)
            resultRange = range
            if reply != result { result = reply }
        } catch {
            // A failed query leaves the chart empty for this range and is tried again on the slow cadence.
            if result != nil && resultRange != range { result = nil }
        }
    }
}
