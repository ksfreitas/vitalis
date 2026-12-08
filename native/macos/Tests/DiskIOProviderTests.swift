import XCTest

/// A fake core for the disk rates: it answers with the series the test sets and counts the queries.
private final class FakeDiskSource: DiskIOSource {
    var volumes: [Int: String] = [0: "sys", 1: "ext"]
    var history = HistoryResult(bars: 0, startWallMs: 0, stepMs: 5000, series: [])
    var failHistory = false
    private(set) var requests: [[String]] = []
    private(set) var volumeLookups = 0

    func diskVolumeIDs() throws -> [Int: String] {
        volumeLookups += 1
        return volumes
    }

    func historyQuery(series: [String], rangeSeconds: UInt32, bars: UInt32) throws -> HistoryResult {
        requests.append(series)
        XCTAssertEqual(rangeSeconds, 60)
        XCTAssertEqual(bars, UInt32(MenuBarItemSpec.chartSamples), "one bar per point of the chart")
        if failHistory { throw CoreError.status(.io) }
        return history
    }
}

private func slot(_ number: Int, indicator: String, style: String) -> LayoutSlot {
    LayoutSlot(slot: number, indicator: indicator, label: "SSD", style: style, module: "disk", gpuSlot: nil, alertColor: true)
}

private func series(_ values: [Float]) -> HistorySeries {
    HistorySeries(average: values, maximum: values, periodPeak: values.filter(\.isFinite).max() ?? 0)
}

final class DiskIOProviderTests: XCTestCase {
    private let mib: Float = 1_048_576

    func testNormalizationScalesBySharedMaximumAboveTheFloor() throws {
        let io = try XCTUnwrap(DiskIOProvider.normalize(read: [4 * mib, 2 * mib], write: [mib, 0]))
        XCTAssertEqual(io.read, [1, 0.5])
        XCTAssertEqual(io.write, [0.25, 0])
    }

    func testTheFloorKeepsAnIdleDiskFromFillingTheBars() throws {
        let io = try XCTUnwrap(DiskIOProvider.normalize(read: [mib / 4], write: [0]))
        XCTAssertEqual(io.read, [0.25], "a quarter of the 1 MiB/s floor")
        XCTAssertEqual(DiskIOProvider.floorBytesPerSecond, mib)
    }

    func testGapsCountAsZeroAndNoValuesGiveNil() throws {
        let io = try XCTUnwrap(DiskIOProvider.normalize(read: [.nan, 2 * mib], write: [.nan, .nan]))
        XCTAssertEqual(io.read, [0, 1])
        XCTAssertEqual(io.write, [0, 0])
        XCTAssertNil(DiskIOProvider.normalize(read: [.nan], write: [.nan]))
        XCTAssertNil(DiskIOProvider.normalize(read: [], write: []))
    }

    func testOnlyTheNewestSamplesOfTheChartAreKept() throws {
        let values = (0..<60).map { Float($0) * mib }
        let io = try XCTUnwrap(DiskIOProvider.normalize(read: values, write: values))
        XCTAssertEqual(io.read.count, MenuBarItemSpec.chartSamples)
        XCTAssertEqual(io.read.last, 1)
    }

    func testOneQueryPerTickForEveryReadWriteSlot() throws {
        let source = FakeDiskSource()
        source.history = HistoryResult(bars: 2, startWallMs: 0, stepMs: 5000, series: [
            series([2 * mib, mib]), series([0, mib]), series([mib, mib]), series([4 * mib, 0]),
        ])
        let provider = DiskIOProvider(source: { source })
        let system = slot(0, indicator: "disk:0", style: "read_write")
        let external = slot(1, indicator: "disk:1", style: "read_write")
        provider.setLayout(Layout(layoutRevision: 1, slots: [system, external, slot(2, indicator: "cpu", style: "chart")]))

        let first = try XCTUnwrap(provider.io(for: system))
        XCTAssertEqual(first.read, [1, 0.5])
        XCTAssertEqual(try XCTUnwrap(provider.io(for: external)).write, [1, 0])
        XCTAssertEqual(source.requests, [["disk.sys.read", "disk.sys.write", "disk.ext.read", "disk.ext.write"]])
        XCTAssertNil(provider.io(for: slot(2, indicator: "cpu", style: "chart")))
        XCTAssertEqual(source.requests.count, 1, "a redraw in the same tick reuses the answer")

        provider.tickBegan()
        _ = provider.io(for: system)
        XCTAssertEqual(source.requests.count, 2)
        XCTAssertEqual(source.volumeLookups, 1, "the volumes are looked up once")
    }

    func testNothingIsAskedWithoutADiskChart() {
        let source = FakeDiskSource()
        let provider = DiskIOProvider(source: { source })
        let text = slot(0, indicator: "disk:0", style: "text")
        provider.setLayout(Layout(layoutRevision: 1, slots: [text, slot(1, indicator: "disk:1", style: "glyph")]))
        provider.tickBegan()
        XCTAssertNil(provider.io(for: text))
        XCTAssertTrue(source.requests.isEmpty)
        XCTAssertEqual(source.volumeLookups, 0)
    }

    /// A stored `bars` or `chart` on a disk is the same chart as `read_write`, so it reads the history too.
    func testEveryStoredChartStyleOfADiskReadsTheHistory() throws {
        let source = FakeDiskSource()
        source.history = HistoryResult(bars: 2, startWallMs: 0, stepMs: 5000, series: [series([2 * mib, mib]), series([0, mib])])
        let provider = DiskIOProvider(source: { source })
        for style in ["read_write", "bars", "columns", "chart"] {
            let system = slot(0, indicator: "disk:0", style: style)
            provider.setLayout(Layout(layoutRevision: 1, slots: [system]))
            provider.tickBegan()
            XCTAssertNotNil(provider.io(for: system), style)
        }
        XCTAssertEqual(source.requests.count, 4)
    }

    /// A persistent history error gives nil on every tick and keeps the volume ids, so the settings and the capabilities are not
    /// decoded again on each tick.
    func testAPersistentHistoryErrorDoesNotLookTheVolumesUpAgain() {
        let source = FakeDiskSource()
        source.failHistory = true
        let provider = DiskIOProvider(source: { source })
        let system = slot(0, indicator: "disk:0", style: "read_write")
        provider.setLayout(Layout(layoutRevision: 1, slots: [system]))
        XCTAssertNil(provider.io(for: system))
        provider.tickBegan()
        XCTAssertNil(provider.io(for: system))
        XCTAssertEqual(source.volumeLookups, 1, "the volumes are looked up once and kept through the error")

        // A disk without a volume, or a series the history lacks, also gives nil.
        source.failHistory = false
        source.volumes = [:]
        provider.tickBegan()
        XCTAssertNil(provider.io(for: system))
        source.volumes = [0: "sys"]
        source.history = HistoryResult(bars: 1, startWallMs: 0, stepMs: 5000, series: [series([.nan]), series([.nan])])
        provider.settingsChanged()
        XCTAssertNil(provider.io(for: system))
    }

    /// A volume id with a comma would split into two names of the query, so its disk has no chart; the other disk keeps its chart.
    /// An answer whose series count differs from the request gives no chart either.
    func testAVolumeIDThatCannotNameASeriesGivesNoChartAndAnOtherSizeOfAnswerGivesNone() throws {
        let source = FakeDiskSource()
        source.volumes = [0: "mount:/Volumes/Work,Drive", 1: "ext"]
        source.history = HistoryResult(bars: 2, startWallMs: 0, stepMs: 5000, series: [series([mib, 0]), series([0, mib])])
        let provider = DiskIOProvider(source: { source })
        let comma = slot(0, indicator: "disk:0", style: "read_write")
        let external = slot(1, indicator: "disk:1", style: "read_write")
        provider.setLayout(Layout(layoutRevision: 1, slots: [comma, external]))
        XCTAssertNil(provider.io(for: comma), "the id with a comma names no series")
        _ = try XCTUnwrap(provider.io(for: external))
        XCTAssertEqual(source.requests, [["disk.ext.read", "disk.ext.write"]], "only the series of the other disk is asked")

        source.history = HistoryResult(bars: 2, startWallMs: 0, stepMs: 5000, series: [series([mib, 0]), series([0, mib]), series([mib, mib])])
        provider.tickBegan()
        XCTAssertNil(provider.io(for: external), "an answer with one series too many is not indexed")
    }

    func testNoCoreGivesNil() {
        let provider = DiskIOProvider(source: { nil })
        let system = slot(0, indicator: "disk:0", style: "read_write")
        provider.setLayout(Layout(layoutRevision: 1, slots: [system]))
        XCTAssertNil(provider.io(for: system))
    }

    func testTheRealCoreAnswersWithoutThrowing() throws {
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("vitalis-diskio-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: directory) }
        let core = try CoreBridge(options: CoreOptions(dataDirectory: directory, role: .resident))
        _ = try core.tick()
        let ids = try core.diskVolumeIDs()
        XCTAssertNotNil(ids[0], "the default layout has the system disk in slot 0")
        let provider = DiskIOProvider(source: { core })
        let system = slot(0, indicator: "disk:0", style: "read_write")
        provider.setLayout(Layout(layoutRevision: 1, slots: [system]))
        _ = provider.io(for: system)
        XCTAssertEqual(provider.queryCount, 1)
    }
}
