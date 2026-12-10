import Combine
import Foundation

/// What a panel needs from the core. `CoreBridge` conforms; tests use a fake. Main thread only, like the
/// bridge (one thread per core handle).
protocol PanelDataSource: AnyObject {
    /// Sets the open panel to a module code, or nil for none. The core adds the sources the panel needs.
    func setPanel(_ module: String?) throws
    func panelDetails() throws -> PanelDetails
    func historyQuery(series: [String], rangeSeconds: UInt32, bars: UInt32) throws -> HistoryResult
    /// How the rates of the network rows read, by the rule of the Network panel. A cold call (the settings); the
    /// panel factory reads it once when a Network panel opens.
    func networkRateUnit() -> RowRateUnit
}

extension CoreBridge: PanelDataSource {
    func networkRateUnit() -> RowRateUnit {
        // Without readable settings the core's own default for an indicator without a unit applies: automatic.
        guard let indicators = try? settings().indicators else { return .automatic }
        return RowRateUnit.forNetwork(indicators: indicators)
    }
}

/// The monotonic clock of the history cadence, in milliseconds.
enum PanelClock {
    static func nowMs() -> UInt64 {
        DispatchTime.now().uptimeNanoseconds / 1_000_000
    }
}

/// The state of one module panel while it is open: the range, the latest details and the history.
///
/// The host calls `refresh()` on every tick. The details are read on every call (they are a cold JSON call
/// that only the open panel pays for). The history is queried only when the range or the series change, and
/// otherwise at most every `historyPeriodMs` (Windows: 10 s), because it changes by one bucket at a time.
/// Published values are assigned only when they changed, so a tick that changes nothing redraws nothing.
/// Main thread only.
final class PanelModel: ObservableObject {
    /// The history is asked again at most this often while nothing else changed.
    static let defaultHistoryPeriodMs: UInt64 = 10_000

    let module: String
    /// The indicator id of the menu bar item the panel was opened from (for example `net.down`), if known.
    let indicator: String?
    let spec: PanelModuleSpec

    @Published private(set) var range: PanelRange
    @Published private(set) var details: PanelDetails?
    @Published private(set) var history: HistoryResult?
    @Published private(set) var seriesSpecs: [ChartSeriesSpec] = []
    /// The setting id of the disk whose history and numbers the Disk panel shows.
    @Published private(set) var selectedDiskID: String?
    /// The largest number of cores seen since the panel opened; the cores card reserves its rows so the panel
    /// keeps its height.
    @Published private(set) var reservedCoreCount = 0
    /// True while the last read of the details failed.
    @Published private(set) var detailsFailed = false

    private let source: PanelDataSource
    private let memory: PanelRangeMemory
    private let bars: UInt32
    private let historyPeriodMs: UInt64
    private var historyDirty = true
    private var lastHistoryMs: UInt64?
    /// The keys and range the stored history answers; a different request drops it.
    private var historyKeys: [String] = []
    private var historyRange: PanelRange

    /// Number of history queries made, for tests.
    private(set) var historyQueryCount = 0

    init(module: String, source: PanelDataSource, memory: PanelRangeMemory = .shared, bars: UInt32 = ChartMath.barCount, historyPeriodMs: UInt64 = PanelModel.defaultHistoryPeriodMs, indicator: String? = nil) {
        self.module = module
        self.indicator = indicator
        self.spec = PanelModuleSpec.spec(for: module) ?? PanelModuleSpec(module: module, kind: .stackedBars, axisUnit: .percent, unitSuffix: "%", decimals: 0, historyScale: 1, axisFloor: 0, percentProcessBars: true)
        self.source = source
        self.memory = memory
        self.bars = bars
        self.historyPeriodMs = historyPeriodMs
        let remembered = memory.range(for: module)
        range = remembered
        historyRange = remembered
    }

    /// Tells the core which panel is open and reads everything once. Setting the same panel again is harmless.
    func activate(nowMs: UInt64 = PanelClock.nowMs()) {
        do {
            try source.setPanel(module)
        } catch {
            DiagnosticLog.error("panel \(module) not set in the core: \(error)")
        }
        refresh(nowMs: nowMs)
    }

    /// Reads the details and, when due, the history. Called by the host on every tick while the panel is open.
    func refresh(nowMs: UInt64 = PanelClock.nowMs()) {
        readDetails()
        queryHistoryIfDue(nowMs: nowMs)
    }

    /// Selects a range. The history is asked at once, so the chart never shows another range's data.
    func select(range newRange: PanelRange, nowMs: UInt64 = PanelClock.nowMs()) {
        guard newRange != range else { return }
        range = newRange
        memory.remember(newRange, for: module)
        historyDirty = true
        queryHistoryIfDue(nowMs: nowMs)
    }

    /// Selects a disk of the Disk panel by its position in the list.
    func selectDisk(at index: Int, nowMs: UInt64 = PanelClock.nowMs()) {
        let disks = details?.disks ?? []
        guard disks.indices.contains(index), disks[index].id != selectedDiskID else { return }
        selectedDiskID = disks[index].id
        updateSeries()
        queryHistoryIfDue(nowMs: nowMs)
    }

    // MARK: Derived

    /// The disk the Disk panel shows.
    var selectedDisk: DiskEntry? {
        PanelModuleSpec.selectedDisk(in: details, id: selectedDiskID)
    }

    /// True when the stored history answers the current range and series.
    var historyIsCurrent: Bool {
        history != nil && historyRange == range && historyKeys == seriesSpecs.map(\.key)
    }

    /// The chart series for the stored history; every bucket is a gap while there is none.
    var chartSeries: [ChartSeriesData] {
        ChartMath.series(from: historyIsCurrent ? history : nil, specs: seriesSpecs, factor: spec.historyScale, bars: Int(bars))
    }

    /// The period peak of the chart, scaled like the chart; nil when there is none.
    var chartPeak: Float? {
        guard historyIsCurrent else { return nil }
        let peaks = ChartMath.peaks(from: history, count: seriesSpecs.count, factor: spec.historyScale)
        return ChartMath.periodPeak(kind: spec.kind, series: chartSeries, peaks: peaks)
    }

    /// The start of the history window and the width of a bucket, for the hover clock.
    var bucketTiming: (startWallMs: Int64, stepMs: UInt32)? {
        guard historyIsCurrent, let history else { return nil }
        return (history.startWallMs, history.stepMs)
    }

    // MARK: Private

    private func readDetails() {
        do {
            let read = try source.panelDetails()
            if detailsFailed { detailsFailed = false }
            // Another panel is open (or none): this one has nothing to show.
            guard read.module == module else { return }
            if read != details { details = read }
            if module == "disk" { keepDiskSelectionValid(read) }
            let cores = Swift.max(reservedCoreCount, read.cores?.rings.count ?? 0)
            if cores != reservedCoreCount { reservedCoreCount = cores }
            updateSeries()
        } catch {
            if !detailsFailed { detailsFailed = true }
        }
    }

    private func keepDiskSelectionValid(_ read: PanelDetails) {
        let disks = read.disks
        guard !disks.isEmpty else { return }
        if !disks.contains(where: { $0.id == selectedDiskID }) {
            selectedDiskID = disks[0].id
        }
    }

    private func updateSeries() {
        let next = spec.series(details: details, selectedDiskID: selectedDiskID)
        guard next != seriesSpecs else { return }
        seriesSpecs = next
        historyDirty = true
    }

    private func queryHistoryIfDue(nowMs: UInt64) {
        guard !seriesSpecs.isEmpty else { return }
        let due = historyDirty || lastHistoryMs.map { nowMs &- $0 >= historyPeriodMs } ?? true
        guard due else { return }
        historyDirty = false
        lastHistoryMs = nowMs
        historyQueryCount += 1
        let keys = seriesSpecs.map(\.key)
        do {
            let result = try source.historyQuery(series: keys, rangeSeconds: range.seconds, bars: bars)
            historyKeys = keys
            historyRange = range
            if result != history { history = result }
        } catch {
            // A failed query keeps the chart empty for this request and is tried again on the slow cadence.
            if history != nil && !(historyKeys == keys && historyRange == range) { history = nil }
        }
    }
}
