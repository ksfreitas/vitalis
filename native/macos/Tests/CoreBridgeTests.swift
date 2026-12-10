import XCTest

final class CoreBridgeTests: XCTestCase {
    private var directory: URL!

    override func setUpWithError() throws {
        directory = FileManager.default.temporaryDirectory.appendingPathComponent("vitalis-tests-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
    }

    override func tearDownWithError() throws {
        try? FileManager.default.removeItem(at: directory)
    }

    private func open(role: CoreRole) throws -> CoreBridge {
        try CoreBridge(options: CoreOptions(dataDirectory: directory, role: role, separators: NumberSeparators(decimal: ",", group: ".")))
    }

    // MARK: Options

    func testOptionsJSONHasEveryKeyOfTheContract() throws {
        let options = CoreOptions(dataDirectory: URL(fileURLWithPath: "/tmp/with \"quote\""), role: .resident, separators: NumberSeparators(decimal: ",", group: "."))
        let object = try XCTUnwrap(JSONSerialization.jsonObject(with: Data(options.jsonString().utf8)) as? [String: String])
        XCTAssertEqual(object["data_dir"], "/tmp/with \"quote\"")
        XCTAssertEqual(object["role"], "resident")
        XCTAssertEqual(object["decimal_sep"], ",")
        XCTAssertEqual(object["group_sep"], ".")
        XCTAssertEqual(object["os"], "macos")
        XCTAssertEqual(object.count, 5)
    }

    func testSeparatorsComeFromTheLocaleAndAreNeverEmpty() {
        let brazil = NumberSeparators(locale: Locale(identifier: "pt_BR"))
        XCTAssertEqual(brazil.decimal, ",")
        XCTAssertEqual(brazil.group, ".")
        let us = NumberSeparators(locale: Locale(identifier: "en_US"))
        XCTAssertEqual(us.decimal, ".")
        XCTAssertEqual(us.group, ",")
    }

    // MARK: Handle

    func testCoreVersionAndAbi() {
        XCTAssertFalse(CoreBridge.coreVersion.isEmpty)
        XCTAssertEqual(CoreBridge.abiVersion, 1)
    }

    /// A core that implements another ABI than the header is refused before any call reads its structs.
    func testAnotherAbiVersionIsRefusedAsUnsupported() {
        XCTAssertNoThrow(try CoreBridge.checkAbiVersion(VT_CORE_ABI_VERSION))
        XCTAssertThrowsError(try CoreBridge.checkAbiVersion(VT_CORE_ABI_VERSION + 1)) { error in
            XCTAssertEqual(error as? CoreError, .status(.unsupported))
        }
        XCTAssertThrowsError(try CoreBridge.checkAbiVersion(0)) { error in
            XCTAssertEqual(error as? CoreError, .status(.unsupported))
        }
    }

    func testSettingsRoleReadsSettingsAndHasNoLayout() throws {
        let core = try open(role: .settings)
        // The settings role has no layout: the core gives an empty one.
        XCTAssertTrue(try core.layout().slots.isEmpty)

        let settings = try core.settings()
        XCTAssertTrue((1...10).contains(settings.updateIntervalS))
        XCTAssertEqual(settings.updateIntervalS, 3, "a new install starts at the macOS default of 3 s")
        XCTAssertEqual(settings.processRows, 10, "the default number of listed processes")
        XCTAssertFalse(settings.indicators.isEmpty)
        XCTAssertTrue(settings.indicators.contains { $0.id == "cpu" })
    }

    func testSettingsRoleCannotTick() throws {
        let core = try open(role: .settings)
        XCTAssertThrowsError(try core.tick()) { error in
            XCTAssertEqual(error as? CoreError, .status(.unsupported))
        }
    }

    func testSettingsPatchIsAppliedOrRejectedWithAnErrorObject() throws {
        let core = try open(role: .settings)
        XCTAssertEqual(try core.updateSettings(patch: ["update_interval_s": 5]), .applied)
        XCTAssertEqual(try core.settings().updateIntervalS, 5)

        let rejected = try core.updateSettings(patch: ["update_interval_s": 99])
        guard case .rejected(let error) = rejected else { return XCTFail("a value out of range must be rejected") }
        XCTAssertEqual(error?.field, "update_interval_s")
        XCTAssertEqual(try core.settings().updateIntervalS, 5, "a rejected patch changes nothing")

        XCTAssertEqual(try core.updateSettings(patch: ["update_interval_s": NSNull()]), .applied)
        XCTAssertEqual(try core.settings().updateIntervalS, 3, "null resets a member to its default, 3 s on macOS")
    }

    func testClosedHandleThrows() throws {
        let core = try open(role: .settings)
        core.close()
        core.close()
        XCTAssertFalse(core.isOpen)
        XCTAssertThrowsError(try core.layout()) { XCTAssertEqual($0 as? CoreError, .closed) }
    }

    func testUpdateRequestIsTheReleasesURLOfTheRepository() throws {
        let core = try open(role: .settings)
        // The build names the repository ksfreitas/vitalis, so the core asks for the latest release of that repository.
        XCTAssertEqual(try core.updateRequestURL(), URL(string: "https://api.github.com/repos/ksfreitas/vitalis/releases/latest"))
    }

    /// The hint is due once per install: a new data folder gives it on the first call, and never again on that handle.
    /// The hint belongs to the resident role; the settings role never shows it.
    func testFirstRunHintShowsOnce() throws {
        let core = try open(role: .resident)
        XCTAssertTrue(try core.takeFirstRunHint(), "a new data folder has not shown the hint yet")
        XCTAssertFalse(try core.takeFirstRunHint(), "the hint is shown once")
    }

    // MARK: Resident role

    /// The resident role needs a sampler for this platform. While the core has none, the test is skipped
    /// instead of failing, and it runs for real as soon as the macOS sampler is wired into the C ABI.
    func testResidentHandleTicksTwice() throws {
        let core = try open(role: .resident)
        let layout = try core.layout()
        XCTAssertFalse(layout.slots.isEmpty, "the default layout has indicators")
        XCTAssertTrue(layout.slots.map(\.indicator).contains("cpu"))
        XCTAssertEqual(layout.slots.map(\.slot), Array(0..<layout.slots.count), "slots are numbered in display order")
        XCTAssertTrue(layout.slots.allSatisfy { !$0.label.isEmpty && !$0.module.isEmpty && !$0.style.isEmpty })
        let first = try core.tick()
        let second = try core.tick()
        XCTAssertEqual(first.layoutRevision, layout.layoutRevision)
        XCTAssertEqual(second.readings.count, layout.slots.count)
        for reading in second.readings {
            XCTAssertTrue(layout.slots.indices.contains(reading.slot))
        }
        try core.setActivity(.paused)
        try core.setActivity(.active)
        try core.setPanel("cpu")
        _ = try core.panelDetails()
        try core.setPanel(nil)
    }

    /// Every module the layout offers, and every module with a panel, has details the bridge decodes. The
    /// network subtitle carries codes and values instead of texts, which once made `panelDetails()` throw.
    func testPanelDetailsOfEveryModuleDecode() throws {
        let core = try open(role: .resident)
        let layoutModules = try core.layout().slots.map(\.module)
        let modules = Array(Set(layoutModules + PanelModuleSpec.modules)).sorted()
        XCTAssertTrue(modules.contains("net"))
        _ = try core.tick()
        for module in modules {
            try core.setPanel(module)
            _ = try core.tick()
            let details = try core.panelDetails()
            XCTAssertEqual(details.module, module)
            if module == "net" {
                XCTAssertTrue(details.subtitle.allSatisfy { !$0.key.isEmpty })
            }
        }
        try core.setPanel(nil)
    }

    // MARK: Decoders

    /// Builds a `vt_history_query` reply: the 24-byte header, then the bar blocks, the peaks, the minima and the averages.
    private func historyReply(bars: UInt32, series: UInt32, flags: UInt32, blocks: [Float], peaks: [Float], minima: [Float], averages: [Float]) -> Data {
        var data = Data()
        func append<T>(_ value: T) { withUnsafeBytes(of: value) { data.append(contentsOf: $0) } }
        append(bars.littleEndian)
        append(series.littleEndian)
        append(Int64(1_796_475_900_000).littleEndian)
        append(UInt32(10_000).littleEndian)     // step_ms
        append(flags.littleEndian)
        for value in blocks + peaks + minima + averages { append(value.bitPattern.littleEndian) }
        return data
    }

    func testHistoryDecoding() throws {
        // Two series, two bars of (avg, max); the second series has a gap and no data for its minimum and average.
        let data = historyReply(
            bars: 2, series: 2, flags: 1,
            blocks: [1, 2, 3, 4, .nan, .nan, 7, 8],
            peaks: [4, 8], minima: [1, .nan], averages: [2.5, .nan]
        )
        XCTAssertEqual(data.count, 24 + 2 * (2 * 8 + 12))

        let result = try HistoryResult.decode(data)
        XCTAssertEqual(result.bars, 2)
        XCTAssertEqual(result.startWallMs, 1_796_475_900_000)
        XCTAssertEqual(result.stepMs, 10_000)
        XCTAssertEqual(result.series.count, 2)
        XCTAssertEqual(result.series[0].average, [1, 3])
        XCTAssertEqual(result.series[0].maximum, [2, 4])
        XCTAssertTrue(result.series[1].average[0].isNaN)
        XCTAssertEqual(result.series[1].average[1], 7)
        XCTAssertEqual(result.series.map(\.periodPeak), [4, 8])
        XCTAssertEqual(result.series[0].periodMin, 1)
        XCTAssertEqual(result.series[0].periodAvg, 2.5)
        XCTAssertTrue(result.series[1].periodMin.isNaN)
        XCTAssertTrue(result.series[1].periodAvg.isNaN)
    }

    func testHistoryDecodingOfAnEmptyReply() throws {
        let result = try HistoryResult.decode(historyReply(bars: 0, series: 0, flags: 1, blocks: [], peaks: [], minima: [], averages: []))
        XCTAssertEqual(result.bars, 0)
        XCTAssertTrue(result.series.isEmpty)
    }

    func testHistoryDecodingRejectsAReplyWithoutTheStatsFlag() {
        let reply = historyReply(bars: 1, series: 1, flags: 0, blocks: [1, 2], peaks: [2], minima: [1], averages: [1])
        XCTAssertThrowsError(try HistoryResult.decode(reply))
        // Only bit 0 counts; another bit alone does not announce the statistics.
        let other = historyReply(bars: 1, series: 1, flags: 2, blocks: [1, 2], peaks: [2], minima: [1], averages: [1])
        XCTAssertThrowsError(try HistoryResult.decode(other))
    }

    func testHistoryDecodingRejectsAWrongSize() {
        // The old layout: no minimum and average blocks.
        let old = historyReply(bars: 2, series: 1, flags: 1, blocks: [1, 2, 3, 4], peaks: [4], minima: [], averages: [])
        XCTAssertThrowsError(try HistoryResult.decode(old))
        // One float too many.
        let long = historyReply(bars: 2, series: 1, flags: 1, blocks: [1, 2, 3, 4], peaks: [4], minima: [1], averages: [2.5, 0])
        XCTAssertThrowsError(try HistoryResult.decode(long))
        // The counts overflow the size computation.
        var huge = Data(count: 24)
        huge.replaceSubrange(0..<4, with: [0xFF, 0xFF, 0xFF, 0xFF])
        huge.replaceSubrange(4..<8, with: [0xFF, 0xFF, 0xFF, 0xFF])
        huge.replaceSubrange(20..<24, with: [1, 0, 0, 0])
        XCTAssertThrowsError(try HistoryResult.decode(huge))
    }

    func testHistoryDecodingRejectsTruncatedData() {
        XCTAssertThrowsError(try HistoryResult.decode(Data(count: 10)))
        var header = Data(count: 24)
        header.replaceSubrange(0..<4, with: [10, 0, 0, 0])   // 10 bars
        header.replaceSubrange(4..<8, with: [1, 0, 0, 0])    // 1 series, no body
        header.replaceSubrange(20..<24, with: [1, 0, 0, 0])  // stats flag set
        XCTAssertThrowsError(try HistoryResult.decode(header))
    }

    func testPanelDetailsDecoding() throws {
        let json = """
        {"module": "cpu", "hero": {"value": 53, "unit": 1, "text": "53%", "state": 1, "warn": 50, "crit": 60},
         "subtitle": [{"key": "frequency", "text": "3,82 GHz"}],
         "numbers": [{"key": "user", "text": "16%"}],
         "processes": [{"name": "Editor", "value": 17.7, "text": "17,7%", "down_text": "1 MiB/s"}],
         "model": "Example CPU"}
        """
        let details = try PanelDetails.decode(Data(json.utf8))
        XCTAssertEqual(details.module, "cpu")
        XCTAssertEqual(details.hero?.text, "53%")
        XCTAssertEqual(details.hero?.warn, 50)
        XCTAssertEqual(details.subtitle.first?.key, "frequency")
        XCTAssertEqual(details.numbers.first?.text, "16%")
        XCTAssertEqual(details.processes.first?.downText, "1 MiB/s")
        XCTAssertEqual(details.extra["model"]?.stringValue, "Example CPU")
    }

    func testNumbersRowDecodesItsHistoryMember() throws {
        let json = """
        {"module": "cpu",
         "numbers": [
           {"key": "frequency", "text": "3.20 GHz", "history": {"unit": 5, "series": [{"key": "cpu.freq.p", "role": 1}, {"key": "cpu.freq.e", "role": 2}]}},
           {"key": "user", "text": "16%", "history": {"unit": 1, "series": [{"key": "cpu.user"}]}},
           {"key": "idle", "text": "80%"}]}
        """
        let details = try PanelDetails.decode(Data(json.utf8))
        let frequency = try XCTUnwrap(details.numbers[0].history)
        XCTAssertEqual(frequency.unit, 5)
        XCTAssertEqual(frequency.series, [RowHistorySeries(key: "cpu.freq.p", role: RowHistoryRole.performanceCores), RowHistorySeries(key: "cpu.freq.e", role: RowHistoryRole.efficiencyCores)])
        let user = try XCTUnwrap(details.numbers[1].history)
        XCTAssertEqual(user.series, [RowHistorySeries(key: "cpu.user", role: nil)], "an absent role stays nil")
        XCTAssertNil(details.numbers[2].history, "an absent member is nil")
    }

    /// A malformed `history` member is a row without a chart. It never throws away the document or its other rows.
    func testAMalformedHistoryMemberGivesARowWithoutAChartAndKeepsTheDocument() throws {
        let json = """
        {"module": "cpu", "hero": {"value": 53.0, "unit": 1, "text": "53%", "state": 0},
         "numbers": [
           {"key": "empty", "text": "1", "history": {"unit": 1, "series": []}},
           {"key": "five", "text": "2", "history": {"unit": 1, "series": [{"key": "a"}, {"key": "b"}, {"key": "c"}, {"key": "d"}, {"key": "e"}]}},
           {"key": "nounit", "text": "3", "history": {"series": [{"key": "cpu.user"}]}},
           {"key": "nokey", "text": "4", "history": {"unit": 1, "series": [{"role": 1}]}},
           {"key": "string", "text": "5", "history": "broken"},
           {"key": "null", "text": "6", "history": null},
           {"key": "huge", "text": "7", "history": {"unit": 1e30, "series": [{"key": "cpu.user"}]}},
           {"key": "four", "text": "8", "history": {"unit": 4, "series": [{"key": "a"}, {"key": "b"}, {"key": "c"}, {"key": "d"}]}},
           {"key": "good", "text": "9", "history": {"unit": 1, "series": [{"key": "cpu.user"}]}}],
         "processes": [{"name": "Xcode", "value": 22.5, "text": "22,5%"}]}
        """
        let details = try PanelDetails.decode(Data(json.utf8))
        XCTAssertEqual(details.numbers.map(\.key), ["empty", "five", "nounit", "nokey", "string", "null", "huge", "four", "good"], "every row is kept")
        XCTAssertEqual(details.numbers.map(\.text), ["1", "2", "3", "4", "5", "6", "7", "8", "9"])
        XCTAssertEqual(details.numbers.map { $0.history == nil }, [true, true, true, true, true, true, true, false, false])
        XCTAssertEqual(details.numbers[7].history?.series.count, 4, "four series is the limit")
        XCTAssertEqual(details.hero?.text, "53%")
        XCTAssertEqual(details.processes.first?.name, "Xcode")
    }

    func testIntValueNeverTrapsOutsideTheIntRange() {
        XCTAssertEqual(JSONValue.number(5.9).intValue, 5)
        XCTAssertEqual(JSONValue.number(-3).intValue, -3)
        XCTAssertNil(JSONValue.number(1e30).intValue)
        XCTAssertNil(JSONValue.number(-1e30).intValue)
        XCTAssertNil(JSONValue.number(9_223_372_036_854_775_808.0).intValue, "2^63 is one above Int.max")
        XCTAssertEqual(JSONValue.number(-9_223_372_036_854_775_808.0).intValue, Int.min)
        XCTAssertNil(JSONValue.number(.infinity).intValue)
        XCTAssertNil(JSONValue.number(.nan).intValue)
        XCTAssertNil(JSONValue.string("5").intValue)
    }

    func testCardInstancesDecodeTheirHistoryFields() throws {
        let json = """
        {"module": "gpu",
         "gpus": [{"slot": 0, "name": "GPU", "kind": "integrated", "clock_text": "1.2 GHz", "fields": ["clock"],
                   "history_clock": {"unit": 5, "series": [{"key": "gpu.0.clock"}]},
                   "history_power": {"unit": 6, "series": [{"key": "gpu.0.power"}]}}],
         "disks": [{"id": "", "label": "A", "state": 0},
                   {"id": "B", "label": "B", "state": 0, "history_temp": {"unit": 4, "series": [{"key": "disk.d1.temp"}]},
                    "history_read": {"unit": 7, "series": []}, "history_write": "broken", "history_": {"unit": 1, "series": [{"key": "x"}]}}]}
        """
        let details = try PanelDetails.decode(Data(json.utf8))
        let gpu = try XCTUnwrap(details.gpus.first)
        XCTAssertEqual(gpu.history["clock"]?.series.first?.key, "gpu.0.clock")
        XCTAssertEqual(gpu.history["clock"]?.unit, 5)
        XCTAssertEqual(gpu.history["power"]?.unit, 6)
        XCTAssertEqual(gpu.history.count, 2)
        XCTAssertTrue(details.disks[0].history.isEmpty, "an absent member gives no entry")
        XCTAssertEqual(details.disks[1].history["temp"]?.series.first?.key, "disk.d1.temp")
        XCTAssertEqual(details.disks[1].history.count, 1, "an empty series list, a non-object and a bare prefix give nothing")
    }

    func testUnknownExtraKeysInTheHistoryMemberAreTolerated() throws {
        let json = """
        {"module": "mem", "future": {"a": 1},
         "numbers": [{"key": "swap", "text": "1 GiB", "extra": true,
                      "history": {"unit": 1, "scale": 2, "series": [{"key": "mem.swap", "role": 3, "color": "x"}]}}]}
        """
        let details = try PanelDetails.decode(Data(json.utf8))
        XCTAssertEqual(details.numbers.first?.history, RowHistory(unit: 1, series: [RowHistorySeries(key: "mem.swap", role: RowHistoryRole.download)]))
        XCTAssertNotNil(details.extra["future"])
    }

    /// The capabilities document keeps its nested keys as the core writes them (`total_bytes`, not `totalBytes`).
    func testCapabilitiesKeepTheNestedKeysOfTheCore() throws {
        let json = #"{"volumes":[{"id":"A","total_bytes":5}]}"#
        let document = try CoreBridge.decodeCapabilities(Data(json.utf8))
        let volume = try XCTUnwrap(document["volumes"]?.arrayValue?.first)
        XCTAssertEqual(volume["total_bytes"]?.doubleValue, 5)
        XCTAssertNil(volume["totalBytes"])
        let capabilities = SettingsCapabilities(json: document)
        XCTAssertEqual(capabilities.volumes.first?.totalBytes, 5, "the disk size reaches the settings window")
    }

    func testUpdateOutcomeDecoding() throws {
        let json = #"{"status":"update_available","latest":"0.2.0","release_url":"https://example.invalid/r","cache":null}"#
        let outcome = try CoreBridge.makeDecoder().decode(UpdateOutcome.self, from: Data(json.utf8))
        XCTAssertEqual(outcome.status, .updateAvailable)
        XCTAssertEqual(outcome.latest, "0.2.0")
        XCTAssertEqual(outcome.releaseUrl, "https://example.invalid/r")
    }
}
