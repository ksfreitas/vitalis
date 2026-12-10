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

        provider.tickBegan(monotonicMs: 2000)
        _ = provider.io(for: system)
        XCTAssertEqual(source.requests.count, 2)
        XCTAssertEqual(source.volumeLookups, 1, "the volumes are looked up once")
    }

    /// The history is asked once per bar of the chart (2 s), so two ticks inside one bar share one answer.
    func testTicksInOneBarShareOneQuery() throws {
        let source = FakeDiskSource()
        source.history = HistoryResult(bars: 2, startWallMs: 0, stepMs: 5000, series: [series([2 * mib, mib]), series([0, mib])])
        let provider = DiskIOProvider(source: { source })
        let system = slot(0, indicator: "disk:0", style: "read_write")
        provider.setLayout(Layout(layoutRevision: 1, slots: [system]))

        provider.tickBegan(monotonicMs: 0)
        provider.tickBegan(monotonicMs: 1999)
        _ = try XCTUnwrap(provider.io(for: system))
        XCTAssertEqual(provider.queryCount, 1, "the ticks at 0 and 1999 ms are in the same bar")
    }

    /// A tick that starts a new bar asks the history again.
    func testATickInANewBarQueriesAgain() throws {
        let source = FakeDiskSource()
        source.history = HistoryResult(bars: 2, startWallMs: 0, stepMs: 5000, series: [series([2 * mib, mib]), series([0, mib])])
        let provider = DiskIOProvider(source: { source })
        let system = slot(0, indicator: "disk:0", style: "read_write")
        provider.setLayout(Layout(layoutRevision: 1, slots: [system]))

        provider.tickBegan(monotonicMs: 0)
        _ = try XCTUnwrap(provider.io(for: system))
        provider.tickBegan(monotonicMs: 2000)
        _ = try XCTUnwrap(provider.io(for: system))
        XCTAssertEqual(provider.queryCount, 2, "2000 ms starts the second bar")
    }

    /// A settings change drops the answer even inside the same bar, so the next tick asks again.
    func testSettingsChangedQueriesAgainInTheSameBar() throws {
        let source = FakeDiskSource()
        source.history = HistoryResult(bars: 2, startWallMs: 0, stepMs: 5000, series: [series([2 * mib, mib]), series([0, mib])])
        let provider = DiskIOProvider(source: { source })
        let system = slot(0, indicator: "disk:0", style: "read_write")
        provider.setLayout(Layout(layoutRevision: 1, slots: [system]))

        provider.tickBegan(monotonicMs: 0)
        _ = try XCTUnwrap(provider.io(for: system))
        provider.settingsChanged()
        provider.tickBegan(monotonicMs: 1000)
        _ = try XCTUnwrap(provider.io(for: system))
        XCTAssertEqual(provider.queryCount, 2, "the same bar, but the settings changed")
    }

    /// At the 3 s default every tick falls in another 2 s bar, so every tick asks the history again.
    func testTicksThreeSecondsApartQueryOncePerTick() throws {
        let source = FakeDiskSource()
        source.history = HistoryResult(bars: 2, startWallMs: 0, stepMs: 5000, series: [series([2 * mib, mib]), series([0, mib])])
        let provider = DiskIOProvider(source: { source })
        let system = slot(0, indicator: "disk:0", style: "read_write")
        provider.setLayout(Layout(layoutRevision: 1, slots: [system]))
        for tick in 0..<3 {
            provider.tickBegan(monotonicMs: UInt64(tick) * 3000)
            _ = try XCTUnwrap(provider.io(for: system))
        }
        XCTAssertEqual(provider.queryCount, 3, "the ticks at 0, 3000 and 6000 ms are in three bars")
    }

    /// A 1 s interval puts two ticks in one 2 s bar, so the history is asked once per two ticks.
    func testTicksOneSecondApartQueryOncePerTwoTicks() throws {
        let source = FakeDiskSource()
        source.history = HistoryResult(bars: 2, startWallMs: 0, stepMs: 5000, series: [series([2 * mib, mib]), series([0, mib])])
        let provider = DiskIOProvider(source: { source })
        let system = slot(0, indicator: "disk:0", style: "read_write")
        provider.setLayout(Layout(layoutRevision: 1, slots: [system]))
        for tick in 0..<4 {
            provider.tickBegan(monotonicMs: UInt64(tick) * 1000)
            _ = try XCTUnwrap(provider.io(for: system))
        }
        XCTAssertEqual(provider.queryCount, 2, "the ticks at 0 and 1000 ms share a bar, and so do those at 2000 and 3000 ms")
    }

    /// After the Mac wakes the answer loaded before the sleep is stale, so the first tick asks again, even inside the same bar.
    func testInvalidateQueriesAgainInTheSameBar() throws {
        let source = FakeDiskSource()
        source.history = HistoryResult(bars: 2, startWallMs: 0, stepMs: 5000, series: [series([2 * mib, mib]), series([0, mib])])
        let provider = DiskIOProvider(source: { source })
        let system = slot(0, indicator: "disk:0", style: "read_write")
        provider.setLayout(Layout(layoutRevision: 1, slots: [system]))

        provider.tickBegan(monotonicMs: 0)
        _ = try XCTUnwrap(provider.io(for: system))
        provider.invalidate()
        provider.tickBegan(monotonicMs: 1000)
        _ = try XCTUnwrap(provider.io(for: system))
        XCTAssertEqual(provider.queryCount, 2, "the same bar, but the answer was invalidated")
    }

    /// A new layout inside one bar drops the answer, so the next request asks the history again.
    func testALayoutChangeInsideABarQueriesAgain() throws {
        let source = FakeDiskSource()
        source.history = HistoryResult(bars: 2, startWallMs: 0, stepMs: 5000, series: [series([2 * mib, mib]), series([0, mib])])
        let provider = DiskIOProvider(source: { source })
        let system = slot(0, indicator: "disk:0", style: "read_write")
        provider.setLayout(Layout(layoutRevision: 1, slots: [system]))

        provider.tickBegan(monotonicMs: 0)
        _ = try XCTUnwrap(provider.io(for: system))
        provider.setLayout(Layout(layoutRevision: 2, slots: [system]))
        _ = try XCTUnwrap(provider.io(for: system))
        XCTAssertEqual(provider.queryCount, 2, "the same bar, but the layout changed")
    }

    func testNothingIsAskedWithoutADiskChart() {
        let source = FakeDiskSource()
        let provider = DiskIOProvider(source: { source })
        let text = slot(0, indicator: "disk:0", style: "text")
        provider.setLayout(Layout(layoutRevision: 1, slots: [text, slot(1, indicator: "disk:1", style: "glyph")]))
        provider.tickBegan(monotonicMs: 0)
        XCTAssertNil(provider.io(for: text))
        XCTAssertTrue(source.requests.isEmpty)
        XCTAssertEqual(source.volumeLookups, 0)
    }

    /// A stored `bars` or `chart` on a disk is the same chart as `read_write`, so it reads the history too.
    func testEveryStoredChartStyleOfADiskReadsTheHistory() throws {
        let source = FakeDiskSource()
        source.history = HistoryResult(bars: 2, startWallMs: 0, stepMs: 5000, series: [series([2 * mib, mib]), series([0, mib])])
        let provider = DiskIOProvider(source: { source })
        for (tick, style) in ["read_write", "bars", "columns", "chart"].enumerated() {
            let system = slot(0, indicator: "disk:0", style: style)
            provider.setLayout(Layout(layoutRevision: 1, slots: [system]))
            provider.tickBegan(monotonicMs: UInt64(tick) * 2000)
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
        provider.tickBegan(monotonicMs: 2000)
        XCTAssertNil(provider.io(for: system))
        XCTAssertEqual(source.volumeLookups, 1, "the volumes are looked up once and kept through the error")

        // A disk without a volume, or a series the history lacks, also gives nil.
        source.failHistory = false
        source.volumes = [:]
        provider.tickBegan(monotonicMs: 4000)
        XCTAssertNil(provider.io(for: system))
        source.volumes = [0: "sys"]
        source.history = HistoryResult(bars: 1, startWallMs: 0, stepMs: 5000, series: [series([.nan]), series([.nan])])
        provider.settingsChanged()
        XCTAssertNil(provider.io(for: system))
    }

    /// A volume id with a comma or a control character is asked under the key the core stores (each such character is `_`), so
    /// its disk keeps its chart. An answer whose series count differs from the request gives no chart.
    func testAVolumeIDWithACommaIsAskedUnderTheSanitizedKeyAndAnOtherSizeOfAnswerGivesNone() throws {
        let source = FakeDiskSource()
        source.volumes = [0: "mount:/Volumes/Work,Drive\t1", 1: "ext", 2: ""]
        source.history = HistoryResult(bars: 2, startWallMs: 0, stepMs: 5000, series: [
            series([mib, 0]), series([0, mib]), series([mib, mib]), series([0, 0]),
        ])
        let provider = DiskIOProvider(source: { source })
        let comma = slot(0, indicator: "disk:0", style: "read_write")
        let external = slot(1, indicator: "disk:1", style: "read_write")
        let empty = slot(2, indicator: "disk:2", style: "read_write")
        provider.setLayout(Layout(layoutRevision: 1, slots: [comma, external, empty]))
        _ = try XCTUnwrap(provider.io(for: comma), "the id with a comma has a chart")
        _ = try XCTUnwrap(provider.io(for: external))
        XCTAssertNil(provider.io(for: empty), "an empty id names no series")
        XCTAssertEqual(source.requests, [["disk.mount:/Volumes/Work_Drive_1.read", "disk.mount:/Volumes/Work_Drive_1.write", "disk.ext.read", "disk.ext.write"]])

        source.history = HistoryResult(bars: 2, startWallMs: 0, stepMs: 5000, series: [series([mib, 0]), series([0, mib]), series([mib, mib])])
        provider.tickBegan(monotonicMs: 2000)
        XCTAssertNil(provider.io(for: external), "an answer with one series too many is not indexed")
    }

    /// The key helper follows `series_disk_id` of the core: a comma and each control character (Cc) become `_`, and nothing else changes.
    func testDiskSeriesKeyFollowsTheCoreSanitizing() {
        XCTAssertEqual(DiskSeriesKey.key(volumeID: "d7", field: "used"), "disk.d7.used")
        XCTAssertEqual(DiskSeriesKey.key(volumeID: "mount:/Volumes/A,B,,C", field: "read"), "disk.mount:/Volumes/A_B__C.read")
        XCTAssertEqual(DiskSeriesKey.sanitizedID("a\tb\nc\u{0}d\u{7f}e\u{85}f"), "a_b_c_d_e_f")
        XCTAssertEqual(DiskSeriesKey.sanitizedID(" Caf\u{E9} \u{A0}"), " Caf\u{E9} \u{A0}", "spaces and other characters stay")
    }

    /// The disk panel chart uses the keys the core publishes in `history_read` and `history_write`, and builds the sanitized key
    /// only when the card has none (a disconnected disk).
    func testThePanelChartUsesThePublishedKeysAndFallsBackToTheSanitizedOne() throws {
        let json = """
        {"module":"disk","hero":{"value":63.0,"unit":1,"text":"63%","state":0},"subtitle":[],"numbers":[],"processes":[],
         "disks":[{"id":"d1","label":"Work","volume_id":"mount:/Volumes/A,B","used_pct":63.0,"state":0,
                   "history_read":{"unit":3,"series":[{"key":"disk.mount:/Volumes/A_B.read"}]},
                   "history_write":{"unit":3,"series":[{"key":"disk.mount:/Volumes/A_B.write"}]}},
                  {"id":"d2","label":"Gone","volume_id":"mount:/Volumes/C,D","used_pct":null,"state":3,"reason":5}]}
        """
        let details = PanelSamples.details(json)
        let spec = try XCTUnwrap(PanelModuleSpec.spec(for: "disk"))
        XCTAssertEqual(spec.series(details: details, selectedDiskID: "d1").map(\.key),
                       ["disk.mount:/Volumes/A_B.read", "disk.mount:/Volumes/A_B.write"])
        XCTAssertEqual(spec.series(details: details, selectedDiskID: "d2").map(\.key),
                       ["disk.mount:/Volumes/C_D.read", "disk.mount:/Volumes/C_D.write"])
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
