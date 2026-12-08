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

    func testHistoryDecoding() throws {
        var data = Data()
        func append<T>(_ value: T) { withUnsafeBytes(of: value) { data.append(contentsOf: $0) } }
        append(UInt32(2).littleEndian)          // bars
        append(UInt32(2).littleEndian)          // series
        append(Int64(1_796_475_900_000).littleEndian)
        append(UInt32(10_000).littleEndian)     // step_ms
        append(UInt32(0))                       // reserved
        for value: Float in [1, 2, 3, 4, .nan, .nan, 7, 8] {   // two series, two bars of (avg, max)
            append(value.bitPattern.littleEndian)
        }
        for value: Float in [4, 8] { append(value.bitPattern.littleEndian) }   // period peaks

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
    }

    func testHistoryDecodingRejectsTruncatedData() {
        XCTAssertThrowsError(try HistoryResult.decode(Data(count: 10)))
        var header = Data(count: 24)
        header.replaceSubrange(0..<4, with: [10, 0, 0, 0])   // 10 bars
        header.replaceSubrange(4..<8, with: [1, 0, 0, 0])    // 1 series, no body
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
