import AppKit
import XCTest

// MARK: - Fakes

/// A core that records the patches it gets and applies them to a settings dictionary (top-level merge, like the real one
/// for these tests), so the model can be checked without the real core.
final class FakeSettingsCore: SettingsCore {
    var settings: [String: Any] = FakeSettingsCore.defaultSettings()
    var capabilitiesJSON: JSONValue? = FakeSettingsCore.defaultCapabilities()
    var patches: [[String: Any]] = []
    var result: SettingsUpdateResult = .applied
    var failSettingsRead = false
    var updateURL: URL?
    var evaluated: [(status: UInt16, body: Data)] = []
    /// How many times the shell asked for the URL of the update check.
    var urlCalls = 0
    var outcome = UpdateOutcome.make(.upToDate)

    func settingsJSON() throws -> Data {
        if failSettingsRead { throw CoreError.status(.io) }
        return try JSONSerialization.data(withJSONObject: settings)
    }

    func capabilities() throws -> JSONValue {
        guard let capabilitiesJSON else { throw CoreError.status(.io) }
        return capabilitiesJSON
    }

    func updateSettings(patch: [String: Any]) throws -> SettingsUpdateResult {
        patches.append(patch)
        if case .rejected = result { return result }
        for (key, value) in patch {
            // A null member goes back to its default, as in the real core. Objects merge member by member, arrays are replaced.
            if value is NSNull {
                settings[key] = FakeSettingsCore.defaultSettings()[key]
            } else if let members = value as? [String: Any], var current = settings[key] as? [String: Any] {
                for (name, member) in members { current[name] = member }
                settings[key] = current
            } else {
                settings[key] = value
            }
        }
        return result
    }

    func updateRequestURL() throws -> URL? {
        urlCalls += 1
        return updateURL
    }

    func evaluateUpdate(httpStatus: UInt16, body: Data, nowMs: Int64) throws -> UpdateOutcome {
        evaluated.append((httpStatus, body))
        return outcome
    }

    // MARK: Documents

    static func indicator(_ id: String, visible: Bool = true, style: String, warn: Double? = 70, crit: Double? = 90, unit: String? = nil) -> [String: Any] {
        var entry: [String: Any] = [
            "id": id, "visible": visible, "style_windows": "number", "style_macos": style,
            "alert_color": true, "keep_history_hidden": true,
        ]
        entry["warn"] = warn ?? NSNull()
        entry["crit"] = crit ?? NSNull()
        if let unit { entry["unit"] = unit }
        return entry
    }

    static func defaultSettings() -> [String: Any] {
        [
            "schema": 1, "update_interval_s": 3, "history_interval_s": 10, "start_at_login": true, "crisp_icon": false, "gpu_tray_mode": "busiest",
            "indicators": [
                indicator("cpu", style: "chart"), indicator("gpu", style: "chart"), indicator("gtp", visible: false, style: "glyph", warn: 80, crit: 90),
                indicator("vram", visible: false, style: "bars"), indicator("mem", style: "bars"), indicator("disk:0", style: "read_write"),
                indicator("net.down", style: "chart", warn: nil, crit: nil), indicator("net.up", style: "chart", warn: nil, crit: nil),
                indicator("tmp", visible: false, style: "glyph", warn: 80, crit: 95),
            ],
            "disks": [["slot": 0, "id": "", "label": "SSD"]],
            "latency": ["enabled": false, "target": "gateway"],
            "fps": ["enabled": false],
        ]
    }

    static func defaultCapabilities() -> JSONValue {
        let text = """
        {"schema":1,"written_at_ms":0,
         "modules":{"cpu":{"available":true},"gpu":{"available":true},"mem":{"available":true},"disk":{"available":true},"net":{"available":true},
                    "tmp":{"available":false,"reason":"no_sensor"}},
         "gpus":[{"slot":0,"name":"Apple GPU","kind":"integrated","fields":["usage"]}],
         "volumes":[{"id":"AAAA-1111","mount":"/","name":"Macintosh HD","system":true,"total_bytes":994662584320},
                    {"id":"BBBB-2222","mount":"/Volumes/Work","name":"Work Drive","system":false,"total_bytes":500107862016}],
         "fps":{"available":false,"reason":"unsupported_os"}}
        """
        return try! JSONDecoder().decode(JSONValue.self, from: Data(text.utf8))
    }
}

extension UpdateOutcome {
    /// An outcome for tests: the type has only a decoding initializer.
    static func make(_ status: Status, latest: String? = nil, releaseURL: String? = nil) -> UpdateOutcome {
        var object: [String: Any] = ["status": status.rawValue]
        if let latest { object["latest"] = latest }
        if let releaseURL { object["releaseUrl"] = releaseURL }
        let data = try! JSONSerialization.data(withJSONObject: object)
        return try! JSONDecoder().decode(UpdateOutcome.self, from: data)
    }
}

/// A login item service that counts its calls and never touches the system.
final class FakeLoginItem: LoginItemService {
    var status: LoginItemStatus
    var registered = 0
    var unregistered = 0
    var openedSettings = 0
    var failure: Error?

    init(status: LoginItemStatus = .disabled) {
        self.status = status
    }

    func register() throws {
        if let failure { throw failure }
        registered += 1
        status = .enabled
    }

    func unregister() throws {
        if let failure { throw failure }
        unregistered += 1
        status = .disabled
    }

    func openSystemSettings() { openedSettings += 1 }
}

struct FakeTransportError: Error {}

/// A transport that answers with a fixed status and body, and counts its requests.
final class FakeTransport: UpdateTransport {
    var requests: [URLRequest] = []
    var status = 200
    var body = Data()
    var error: Error?

    func send(_ request: URLRequest) async throws -> (status: Int, body: Data) {
        requests.append(request)
        if let error { throw error }
        return (status, body)
    }
}

func samePatch(_ a: [String: Any], _ b: [String: Any], file: StaticString = #filePath, line: UInt = #line) {
    XCTAssertTrue(NSDictionary(dictionary: a).isEqual(to: b), "\(a) is not \(b)", file: file, line: line)
}

// MARK: - Model

@MainActor
final class SettingsModelTests: XCTestCase {
    private let bundle = Bundle(for: SettingsModelTests.self)
    private var core: FakeSettingsCore!
    private var login: FakeLoginItem!
    private var applied = 0

    override func setUp() {
        super.setUp()
        core = FakeSettingsCore()
        login = FakeLoginItem()
        applied = 0
    }

    private func makeModel(language: AppLanguage = .enUS) -> SettingsModel {
        SettingsModel(core: core, localization: Localization(language: language, bundle: bundle),
                      strings: SettingsStrings(language: language, bundle: bundle), loginItem: login,
                      transport: FakeTransport(), onApplied: { [unowned self] in applied += 1 })
    }

    private var indicatorPatch: [[String: Any]] { core.patches.last?["indicators"] as? [[String: Any]] ?? [] }

    // MARK: Reading

    func testRowsJoinTheSettingsTheCatalogAndTheCapabilities() throws {
        let model = makeModel()
        XCTAssertEqual(model.rows.map(\.id), ["cpu", "gpu", "gtp", "vram", "mem", "disk:0", "net", "tmp"], "the two network indicators are one row")
        XCTAssertEqual(model.entryRows.map(\.id), ["cpu", "gpu", "gtp", "vram", "mem", "disk:0", "net.down", "net.up", "tmp"], "the bar keeps one entry per indicator")
        let cpu = try XCTUnwrap(model.row("cpu"))
        XCTAssertEqual(cpu.style, "chart")
        XCTAssertEqual(cpu.warn, 70)
        XCTAssertEqual(cpu.crit, 90)
        XCTAssertNil(cpu.unavailableReason)
        XCTAssertEqual(model.row("tmp")?.unavailableReason, UnavailableReason.noSensor.rawValue, "the capabilities say the module has no sensor")
        XCTAssertEqual(model.row("disk:0")?.label, "SSD")
        XCTAssertEqual(model.row("net")?.policy.hasThresholds, false)
        XCTAssertNil(model.row("net.down"), "there is no Download row any more")
        XCTAssertNil(model.row("net.up"), "there is no Upload row any more")
    }

    func testUnknownCapabilitiesAreNeverUnavailable() {
        core.capabilitiesJSON = nil
        let model = makeModel()
        XCTAssertNil(model.capabilities)
        XCTAssertNil(model.row("tmp")?.unavailableReason)
    }

    func testUnreadableSettingsShowTheReadError() {
        core.failSettingsRead = true
        let model = makeModel()
        XCTAssertTrue(model.isUnreadable)
        XCTAssertEqual(model.failure?.message, "Settings could not be read.")
        XCTAssertTrue(model.rows.isEmpty)
    }

    // MARK: Patch composition

    func testAnIndicatorChangeSendsTheWholeListWithOnlyThatMemberChanged() throws {
        let model = makeModel()
        model.setVisible("cpu", false)
        XCTAssertEqual(core.patches.count, 1)
        let list = indicatorPatch
        XCTAssertEqual(list.count, 9)
        XCTAssertEqual(list[0]["visible"] as? Bool, false)
        XCTAssertEqual(list[1]["visible"] as? Bool, true)
        XCTAssertEqual(list[0]["style_windows"] as? String, "number", "members the window does not edit travel unchanged")
        XCTAssertEqual(applied, 1, "an accepted patch tells the app to read the layout again")
        XCTAssertEqual(model.row("cpu")?.visible, false)
    }

    func testAStyleOutsideTheAllowedListIsNotSent() {
        let model = makeModel()
        model.setStyle("tmp", "bars")
        model.setStyle("mem", "chart")
        model.setStyle("cpu", "chart")
        model.setStyle("cpu", "bars")
        model.setStyle("disk:0", "read_write")
        model.setStyle("cpu", "columns")
        XCTAssertTrue(core.patches.isEmpty, "bars is not a temperature style, the others already have the chart, and the bar charts are not styles any more")
        model.setStyle("mem", "ring")
        XCTAssertEqual(indicatorPatch.first { $0["id"] as? String == "mem" }?["style_macos"] as? String, "ring")
    }

    /// A stored `bars`, `columns` or `read_write` arrives from the core and shows as "Label and chart".
    func testAStoredBarChartStyleShowsAsTheChart() {
        let model = makeModel()
        XCTAssertEqual(model.row("mem")?.style, "chart", "a stored bars of the memory is shown as the chart")
        XCTAssertEqual(model.row("disk:0")?.style, "chart", "the core stores read_write for the disk chart")
        XCTAssertEqual(model.row("vram")?.style, "chart")
        for (stored, module) in [("bars", "cpu"), ("columns", "cpu"), ("read_write", "disk")] {
            XCTAssertEqual(MenuBarStyle.drawn(stored), "chart", "\(stored) of \(module)")
        }
        let bundle = Bundle(for: SettingsModelTests.self)
        let expected: [AppLanguage: String] = [.ptBR: "Rótulo e gráfico", .enUS: "Label and chart"]
        for (language, name) in expected {
            let strings = SettingsStrings(language: language, bundle: bundle)
            XCTAssertEqual(strings.string(SettingsCatalog.styleNameKey(model.row("mem")?.style ?? "")), name, language.rawValue)
        }
    }

    /// Picking the chart sends a string the core accepts for the module: `chart`, or `read_write` for the disk.
    /// `columns` is never sent.
    func testPickingTheChartSendsTheStringTheCoreAcceptsForTheModule() {
        let model = makeModel()
        model.setStyle("mem", "ring")
        model.setStyle("mem", "chart")
        XCTAssertEqual(indicatorPatch.first { $0["id"] as? String == "mem" }?["style_macos"] as? String, "chart", "the memory chart is stored as chart")
        model.setStyle("disk:0", "glyph")
        model.setStyle("disk:0", "chart")
        XCTAssertEqual(indicatorPatch.first { $0["id"] as? String == "disk:0" }?["style_macos"] as? String, "read_write")
        model.setStyle("cpu", "text")
        model.setStyle("cpu", "chart")
        XCTAssertEqual(indicatorPatch.first { $0["id"] as? String == "cpu" }?["style_macos"] as? String, "chart")
        for patch in core.patches {
            for entry in (patch["indicators"] as? [[String: Any]]) ?? [] {
                XCTAssertNotEqual(entry["style_macos"] as? String, "columns")
            }
        }
    }

    /// The Settings menus offer the ring for the SSD, and the chart and the ring for the temperature.
    func testTheStyleOptionsOfTheSsdAndTheTemperatureAreTheCoreOnes() {
        let model = makeModel()
        XCTAssertEqual(model.row("disk:0")?.allowedStyles, ["chart", "ring", "glyph", "text"])
        XCTAssertEqual(model.row("tmp")?.allowedStyles, ["chart", "ring", "glyph", "text"])
    }

    /// A ring on the SSD and a chart on the temperature are sent as the strings the core stores for them.
    func testARingForTheSsdAndAChartForTheTemperatureAreSent() {
        let model = makeModel()
        model.setStyle("disk:0", "ring")
        XCTAssertEqual(indicatorPatch.first { $0["id"] as? String == "disk:0" }?["style_macos"] as? String, "ring")
        model.setStyle("tmp", "chart")
        XCTAssertEqual(indicatorPatch.first { $0["id"] as? String == "tmp" }?["style_macos"] as? String, "chart")
    }

    func testThresholdsAreParsedAndSent() {
        let model = makeModel()
        XCTAssertTrue(model.setThreshold("cpu", .warn, text: "65,5"))
        XCTAssertEqual(indicatorPatch.first { $0["id"] as? String == "cpu" }?["warn"] as? Double, 65.5)
        XCTAssertFalse(model.setThreshold("cpu", .crit, text: "abc"))
        XCTAssertEqual(core.patches.count, 1, "text that is not a number never reaches the core")
        XCTAssertEqual(model.failure?.indicatorID, "cpu")
        XCTAssertFalse(model.setThreshold("net.down", .warn, text: "50"), "a rate has no thresholds")
    }

    func testTheSameThresholdIsNotSentAgain() {
        let model = makeModel()
        XCTAssertTrue(model.setThreshold("cpu", .warn, text: "70"))
        XCTAssertTrue(core.patches.isEmpty)
    }

    func testMovingAnIndicatorMovesItInTheList() {
        let model = makeModel()
        XCTAssertFalse(model.canMove("cpu", by: -1))
        XCTAssertTrue(model.canMove("cpu", by: 1))
        model.move("cpu", by: 1)
        XCTAssertEqual(indicatorPatch.map { $0["id"] as? String ?? "" }.prefix(3), ["gpu", "cpu", "gtp"])
        XCTAssertEqual(model.rows.map(\.id).prefix(2), ["gpu", "cpu"])
        model.move("cpu", by: -1)
        XCTAssertEqual(model.rows.map(\.id).prefix(2), ["cpu", "gpu"])
        XCTAssertFalse(model.canMove("tmp", by: 1))
    }

    func testThereIsExactlyOneNetworkRowAndItDrivesBothIndicators() throws {
        let model = makeModel()
        XCTAssertEqual(model.rows.filter { $0.policy.module == "net" }.map(\.id), ["net"], "exactly one network row")
        let row = try XCTUnwrap(model.row("net"))
        XCTAssertTrue(row.visible)
        XCTAssertEqual(SettingsCatalog.allowedStyles(module: "net"), ["chart", "text"])
        model.setStyle("net", "text")
        for id in ["net.down", "net.up"] {
            XCTAssertEqual(indicatorPatch.first { $0["id"] as? String == id }?["style_macos"] as? String, "text", "\(id) takes the style of the row")
        }
        XCTAssertEqual(core.patches.count, 1, "one patch for both indicators")
        model.setVisible("net", false)
        for id in ["net.down", "net.up"] {
            XCTAssertEqual(indicatorPatch.first { $0["id"] as? String == id }?["visible"] as? Bool, false, "\(id) is hidden with the row")
        }
        XCTAssertEqual(model.row("net")?.visible, false)
        model.setVisible("net", true)
        for id in ["net.down", "net.up"] {
            XCTAssertEqual(indicatorPatch.first { $0["id"] as? String == id }?["visible"] as? Bool, true, "\(id) is shown with the row")
        }
    }

    func testTheNetworkRowIsOnWhenEitherIndicatorIsVisible() throws {
        let model = makeModel()
        model.setVisible("net.up", false)
        XCTAssertEqual(model.row("net")?.visible, true, "download alone keeps the row on")
        model.setVisible("net.down", false)
        XCTAssertEqual(model.row("net")?.visible, false)
        model.setVisible("net", true)
        XCTAssertEqual(model.entryRows.filter { $0.id.hasPrefix("net.") }.map(\.visible), [true, true], "turning the row on makes both visible")
    }

    func testTheNetworkRowPreviewIsAsWideAsTheRealFusedItem() throws {
        let model = makeModel()
        let preview = try XCTUnwrap(model.previewImage(for: "net", dark: false))
        let strip = try XCTUnwrap(model.previewItems(dark: false).first { $0.id == "net" })
        XCTAssertEqual(preview.size.width, strip.image.size.width, accuracy: 0.01, "the row icon is the width of the fused item on the bar")
        let up = try XCTUnwrap(model.entryRows.first { $0.id == "net.up" })
        let down = try XCTUnwrap(model.entryRows.first { $0.id == "net.down" })
        let real = MenuBarItemSpec(fused: FusedNetworkItem(upload: PreviewReading.slot(for: up, index: 0), uploadReading: nil,
                                                           download: PreviewReading.slot(for: down, index: 1), downloadReading: nil))
        XCTAssertEqual(preview.size.width, MenuBarRenderer().image(for: real, dark: false).size.width, accuracy: 0.01)
    }

    func testTheNetworkUnitIsWrittenAndAutomaticRemovesTheMember() throws {
        let model = makeModel()
        model.setUnit("net", .mib)
        for id in ["net.down", "net.up"] {
            XCTAssertEqual(indicatorPatch.first { $0["id"] as? String == id }?["unit"] as? String, "mib", "\(id) takes the unit of the row")
        }
        XCTAssertEqual(core.patches.count, 1, "one patch for both")
        XCTAssertEqual(model.row("net")?.unit, .mib)
        model.setUnit("net", .auto)
        for id in ["net.down", "net.up"] {
            XCTAssertNil(indicatorPatch.first { $0["id"] as? String == id }?["unit"], "automatic is the absent member and is never written")
        }
        XCTAssertEqual(model.row("net")?.unit, .auto)
        model.setUnit("cpu", .kib)
        XCTAssertEqual(core.patches.count, 2, "only the rates have a unit")
    }

    func testTheBitUnitIsWrittenOnBothNetworkIndicators() {
        let model = makeModel()
        model.setUnit("net", .bit)
        for id in ["net.down", "net.up"] {
            XCTAssertEqual(indicatorPatch.first { $0["id"] as? String == id }?["unit"] as? String, "bit", "\(id) takes bit/s")
        }
        XCTAssertEqual(core.patches.count, 1, "one patch for both")
        XCTAssertEqual(model.row("net")?.unit, .bit)
    }

    /// Stores the two network indicators as given, in place of the default ones. The other indicators stay as the defaults have them.
    private func storeNetwork(down: [String: Any], up: [String: Any]) {
        let indicators = FakeSettingsCore.defaultSettings()["indicators"] as? [[String: Any]] ?? []
        var list: [[String: Any]] = []
        for entry in indicators {
            let id = entry["id"] as? String
            if id == "net.down" {
                list.append(down)
            } else if id == "net.up" {
                list.append(up)
            } else {
                list.append(entry)
            }
        }
        core.settings["indicators"] = list
    }

    func testTheFusedNetworkRowTakesTheUnitOfItsVisibleIndicator() {
        storeNetwork(down: FakeSettingsCore.indicator("net.down", visible: false, style: "chart", warn: nil, crit: nil, unit: "bit"),
                     up: FakeSettingsCore.indicator("net.up", style: "chart", warn: nil, crit: nil, unit: "mib"))
        XCTAssertEqual(makeModel().row("net")?.unit, .mib, "the hidden download is skipped: the row shows the unit of the upload")
        storeNetwork(down: FakeSettingsCore.indicator("net.down", style: "chart", warn: nil, crit: nil, unit: "bit"),
                     up: FakeSettingsCore.indicator("net.up", visible: false, style: "chart", warn: nil, crit: nil, unit: "mib"))
        XCTAssertEqual(makeModel().row("net")?.unit, .bit, "the hidden upload is skipped: the row shows the unit of the download")
    }

    func testSettingTheUnitWritesOnlyTheMemberThatDiffers() {
        storeNetwork(down: FakeSettingsCore.indicator("net.down", style: "chart", warn: nil, crit: nil, unit: "bit"),
                     up: FakeSettingsCore.indicator("net.up", style: "chart", warn: nil, crit: nil, unit: "kib"))
        let model = makeModel()
        XCTAssertEqual(model.row("net")?.unit, .bit, "the row shows the unit of its first member")
        model.setUnit("net", .bit)
        XCTAssertEqual(indicatorPatch.first { $0["id"] as? String == "net.up" }?["unit"] as? String, "bit", "the member with another unit takes bit/s")
        XCTAssertEqual(indicatorPatch.first { $0["id"] as? String == "net.down" }?["unit"] as? String, "bit", "the member with bit/s keeps it")
        XCTAssertEqual(core.patches.count, 1, "one patch, for the one member that differs")
        XCTAssertEqual(model.row("net")?.unit, .bit)
        model.setUnit("net", .bit)
        XCTAssertEqual(core.patches.count, 1, "both members have bit/s now: nothing is sent")
    }

    func testRestoringTheNetworkIndicatorWritesBitPerSecond() {
        let model = makeModel()
        model.setUnit("net", .mib)
        model.restoreIndicator("net")
        for id in ["net.down", "net.up"] {
            XCTAssertEqual(indicatorPatch.first { $0["id"] as? String == id }?["unit"] as? String, "bit", "\(id): the catalog default is bit/s")
        }
        XCTAssertEqual(model.row("net")?.unit, .bit)
    }

    func testThePreviewOfBitPerSecondIsKilobitsAndMegabitsWithLowercaseLetters() throws {
        let model = makeModel()
        model.setUnit("net", .bit)
        // 25 KiB/s is 204.8 kbit/s, which reads as 205 kbit/s. 181 KiB/s is about 1483 kbit/s, which reads as 1.5 Mbit/s.
        let down = PreviewReading.make(for: try XCTUnwrap(model.entryRows.first { $0.id == "net.down" }), slot: 0, strings: model.strings)
        XCTAssertEqual(down.unitLetter, "k")
        XCTAssertEqual(down.trayTextWithUnit, "205k")
        XCTAssertEqual(down.longText, "205 kbit/s")
        XCTAssertEqual(down.state, .noThresholds)
        let up = PreviewReading.make(for: try XCTUnwrap(model.entryRows.first { $0.id == "net.up" }), slot: 1, strings: model.strings)
        XCTAssertEqual(up.unitLetter, "m")
        XCTAssertEqual(up.trayTextWithUnit, "1m")
        XCTAssertEqual(up.longText, "1.5 Mbit/s", "from Mbit/s up the long text has one decimal, with the English decimal point")
        // The same sample in Portuguese: the decimal comma of the language of the window.
        let portuguese = makeModel(language: .ptBR)
        portuguese.setUnit("net", .bit)
        let upPortuguese = PreviewReading.make(for: try XCTUnwrap(portuguese.entryRows.first { $0.id == "net.up" }), slot: 1, strings: portuguese.strings)
        XCTAssertEqual(upPortuguese.longText, "1,5 Mbit/s")
    }

    func testUnitChoiceConversion() {
        XCTAssertEqual(NetUnitChoice(member: nil), .auto)
        XCTAssertEqual(NetUnitChoice(member: "kib"), .kib)
        XCTAssertEqual(NetUnitChoice(member: "mib"), .mib)
        XCTAssertEqual(NetUnitChoice(member: "bit"), .bit)
        XCTAssertEqual(NetUnitChoice(member: "gib"), .auto, "an unknown value is automatic")
        XCTAssertNil(NetUnitChoice.auto.memberValue)
        XCTAssertEqual(NetUnitChoice.kib.memberValue, "kib")
        XCTAssertEqual(NetUnitChoice.bit.memberValue, "bit")
    }

    func testProcessRowsPatchIsSentClampedToItsRange() {
        let model = makeModel()
        model.setProcessRows(99)
        samePatch(core.patches[0], ["process_rows": 50])
        model.setProcessRows(0)
        samePatch(core.patches[1], ["process_rows": 1])
        model.setProcessRows(1)
        XCTAssertEqual(core.patches.count, 2, "a value clamped to the stored one sends nothing")
    }

    func testIntervalAndGpuModePatches() {
        let model = makeModel()
        model.setInterval(5)
        samePatch(core.patches[0], ["update_interval_s": 5])
        model.setInterval(5)
        XCTAssertEqual(core.patches.count, 1, "an unchanged value sends nothing")
        model.setGpuPerGpu(true)
        samePatch(core.patches[1], ["gpu_tray_mode": "per_gpu"])
        model.setGpuPerGpu(false)
        samePatch(core.patches[2], ["gpu_tray_mode": "busiest"])
    }

    func testTheIntervalDefaultIsThreeSecondsAndRestoreReturnsIt() {
        let model = makeModel()
        XCTAssertEqual(model.settings?.updateIntervalS, IntervalRule.defaultValue, "the default of a new install")
        model.setInterval(5)
        model.restoreGeneral()
        XCTAssertEqual(model.settings?.updateIntervalS, 3, "restore gives back the macOS default")
    }

    func testHistoryIntervalPatchIsSentOnceAndRestoreReturnsTheDefault() {
        let model = makeModel()
        XCTAssertEqual(model.historyInterval, HistoryIntervalRule.defaultValue, "the default of a new install")
        model.setHistoryInterval(30)
        samePatch(core.patches[0], ["history_interval_s": 30])
        XCTAssertEqual(model.historyInterval, 30, "the model reads the stored value back")
        model.setHistoryInterval(30)
        XCTAssertEqual(core.patches.count, 1, "an unchanged value sends nothing")
        model.setHistoryInterval(500)
        samePatch(core.patches[1], ["history_interval_s": 60])
        model.setHistoryInterval(0)
        samePatch(core.patches[2], ["history_interval_s": 1])
        model.restoreGeneral()
        XCTAssertEqual(model.historyInterval, 10, "restore gives back the default")
    }

    func testAnOlderSettingsFileWithoutTheHistoryIntervalReadsTheDefault() {
        core.settings["history_interval_s"] = nil
        let model = makeModel()
        XCTAssertEqual(model.historyInterval, HistoryIntervalRule.defaultValue)
    }

    // MARK: Restore defaults

    func testRestoreGeneralSendsTheNullPatchOfTheGeneralMembersOnly() {
        let model = makeModel()
        model.restoreGeneral()
        samePatch(core.patches[0], [
            "update_interval_s": NSNull(), "history_interval_s": NSNull(), "process_rows": NSNull(), "start_at_login": NSNull(),
            "crisp_icon": NSNull(), "gpu_tray_mode": NSNull(),
        ])
        for key in ["indicators", "disks", "latency", "fps"] {
            XCTAssertNil(core.patches[0][key], "\(key) is another section")
        }
    }

    func testRestoreIndicatorsSendsTheNullPatchOfTheIndicatorsOnly() {
        let model = makeModel()
        model.restoreIndicators()
        samePatch(core.patches[0], ["indicators": NSNull()])
    }

    func testTheOtherSectionPatchesMatchTheContract() {
        samePatch(SettingsPatch.resetDisks, ["disks": NSNull()])
        samePatch(SettingsPatch.resetOptional, ["latency": NSNull(), "fps": NSNull()])
    }

    // MARK: Refused patches

    func testARefusedThresholdShowsTheCoresTypedErrorAndKeepsTheStoredValue() {
        core.result = .rejected(SettingsError(field: "indicators[0].warn", code: "out_of_range", min: 0, max: 100))
        let model = makeModel()
        XCTAssertFalse(model.setThreshold("cpu", .warn, text: "120"))
        XCTAssertEqual(model.failure?.message, "The warning threshold of Processor must be between 0 and 100.")
        XCTAssertEqual(model.failure?.indicatorID, "cpu")
        XCTAssertEqual(model.row("cpu")?.warn, 70, "the stored value is read again")
        XCTAssertEqual(applied, 0, "a refused patch changes nothing, so the app is not told")
    }

    func testTheCriticalBelowWarningErrorHasItsOwnWords() {
        core.result = .rejected(SettingsError(field: "indicators[4].crit", code: "invalid_value", min: nil, max: nil))
        let model = makeModel()
        model.setThreshold("mem", .crit, text: "10")
        XCTAssertEqual(model.failure?.message, "The critical threshold of Memory must be at or above the warning threshold.")
    }

    func testErrorMappingFollowsTheIndexOfTheSentList() {
        let strings = SettingsStrings(language: .ptBR, bundle: bundle)
        let localization = Localization(language: .ptBR, bundle: bundle)
        let failure = SettingsErrorText.failure(
            for: SettingsError(field: "indicators[1].warn", code: "out_of_range", min: 0, max: 100),
            indicatorIDs: ["cpu", "gpu"], diskSlots: [], localization: localization, strings: strings)
        XCTAssertEqual(failure.indicatorID, "gpu")
        XCTAssertEqual(failure.message, "O limite de atenção de Placa gráfica deve estar entre 0 e 100.")
        XCTAssertEqual(SettingsErrorText.failure(for: nil, indicatorIDs: [], diskSlots: [], localization: localization, strings: strings).message,
                       "A alteração não foi salva.")
    }

    func testEveryTypedErrorHasWords() {
        let strings = SettingsStrings(language: .enUS, bundle: bundle)
        let localization = Localization(language: .enUS, bundle: bundle)
        let errors: [(String, String)] = [
            ("update_interval_s", "out_of_range"), ("history_interval_s", "out_of_range"), ("history_interval_s", "invalid_value"),
            ("latency.target", "invalid_value"), ("latency.target", "too_long"),
            ("disks[0].label", "out_of_range"), ("disks[0].label", "too_long"), ("disks[1].slot", "duplicate"),
            ("indicators[0].style_macos", "invalid_value"), ("indicators[6].unit", "not_supported"), ("indicators[0].id", "duplicate"),
            ("settings", "too_long"), ("patch", "invalid_json"),
        ]
        for (field, code) in errors {
            let failure = SettingsErrorText.failure(for: SettingsError(field: field, code: code, min: 1, max: 10),
                                                    indicatorIDs: ["cpu"], diskSlots: [0, 1], localization: localization, strings: strings)
            XCTAssertFalse(failure.message.isEmpty, "\(field) \(code)")
            XCTAssertFalse(failure.message.hasPrefix("settings."), "\(field) \(code) is missing a string")
        }
    }

    func testAFailingCoreCallShowsTheGenericMessage() {
        final class ThrowingCore: SettingsCore {
            let inner: FakeSettingsCore
            init(_ inner: FakeSettingsCore) { self.inner = inner }
            func settingsJSON() throws -> Data { try inner.settingsJSON() }
            func capabilities() throws -> JSONValue { try inner.capabilities() }
            func updateSettings(patch: [String: Any]) throws -> SettingsUpdateResult { throw CoreError.status(.io) }
            func updateRequestURL() throws -> URL? { nil }
            func evaluateUpdate(httpStatus: UInt16, body: Data, nowMs: Int64) throws -> UpdateOutcome { try inner.evaluateUpdate(httpStatus: httpStatus, body: body, nowMs: nowMs) }
        }
        let model = SettingsModel(core: ThrowingCore(core), localization: Localization(language: .enUS, bundle: bundle),
                                  strings: SettingsStrings(language: .enUS, bundle: bundle), loginItem: login)
        model.setInterval(5)
        XCTAssertEqual(model.failure?.message, "The change was not saved.")
    }

    // MARK: Disks

    func testAddingADiskSendsTheDisksAndTheIndicatorOfItsSlotInOnePatch() throws {
        let model = makeModel()
        XCTAssertEqual(model.addDiskState, .enabled)
        model.addDisk()
        let patch = try XCTUnwrap(core.patches.first)
        let disks = try XCTUnwrap(patch["disks"] as? [[String: Any]])
        XCTAssertEqual(disks.count, 2)
        XCTAssertEqual(disks[1]["slot"] as? Int, 1)
        XCTAssertEqual(disks[1]["id"] as? String, "BBBB-2222")
        XCTAssertEqual(disks[1]["label"] as? String, "WORK")
        let indicators = try XCTUnwrap(patch["indicators"] as? [[String: Any]])
        let added = try XCTUnwrap(indicators.first { $0["id"] as? String == "disk:1" })
        XCTAssertEqual(added["style_macos"] as? String, "read_write")
        XCTAssertEqual(added["visible"] as? Bool, true)
        XCTAssertEqual(model.addDiskState, .noFreeVolume, "both volumes are monitored now")
    }

    func testRemovingADiskDropsItsIndicatorAndTheSystemDiskStays() throws {
        let model = makeModel()
        model.addDisk()
        core.patches.removeAll()
        model.removeDisk(slot: 0)
        XCTAssertTrue(core.patches.isEmpty, "the system disk cannot be removed")
        model.removeDisk(slot: 1)
        let patch = try XCTUnwrap(core.patches.first)
        XCTAssertEqual((patch["disks"] as? [[String: Any]])?.count, 1)
        XCTAssertNil((patch["indicators"] as? [[String: Any]])?.first { $0["id"] as? String == "disk:1" })
    }

    func testTheDiskLabelRule() throws {
        let model = makeModel()
        XCTAssertFalse(model.setDiskLabel(slot: 0, text: "  "))
        XCTAssertFalse(model.setDiskLabel(slot: 0, text: "TOOLONG"))
        XCTAssertEqual(model.failure?.message, "A label has 1 to 4 characters.")
        XCTAssertTrue(core.patches.isEmpty)
        XCTAssertTrue(model.setDiskLabel(slot: 0, text: " Mac "))
        let disks = try XCTUnwrap(core.patches.first?["disks"] as? [[String: Any]])
        XCTAssertEqual(disks.first?["label"] as? String, "Mac")
        XCTAssertEqual(model.row("disk:0")?.label, "Mac")
    }

    func testAVolumeAnotherDiskMonitorsIsRefused() {
        let model = makeModel()
        model.addDisk()
        core.patches.removeAll()
        XCTAssertFalse(model.setDiskVolume(slot: 1, volumeID: ""), "the empty id is the system volume, which slot 0 monitors")
        XCTAssertEqual(model.failure?.message, "That volume is already monitored by another disk.")
        XCTAssertTrue(core.patches.isEmpty)
    }

    /// The settings cannot be read, so the lists are unknown: Add and every list patch are refused, and no list reaches the core.
    /// A patch without a list (the interval) is still sent.
    func testWhileTheSettingsCannotBeReadNoListIsSent() {
        core.failSettingsRead = true
        let model = makeModel()
        XCTAssertTrue(model.isUnreadable)
        XCTAssertEqual(model.addDiskState, .unreadable)
        model.addDisk()
        model.removeDisk(slot: 1)
        XCTAssertFalse(model.setDiskLabel(slot: 0, text: "Mac"))
        model.restoreIndicators()
        XCTAssertTrue(core.patches.isEmpty, "no list is sent while the stored lists are unknown")
        model.setInterval(5)
        XCTAssertEqual(core.patches.count, 1, "a patch without a list is still sent")
    }

    func testDiskRules() {
        let system = SettingsCapabilities.Volume(id: "A", mount: "/", name: "Macintosh HD", system: true, totalBytes: 1)
        let work = SettingsCapabilities.Volume(id: "B", mount: "/Volumes/Work", name: "ab-cd é", system: false, totalBytes: 1)
        XCTAssertEqual(DiskRules.defaultLabel(for: system), "SSD")
        XCTAssertEqual(DiskRules.defaultLabel(for: work), "ABCD")
        XCTAssertEqual(DiskRules.defaultLabel(for: SettingsCapabilities.Volume(id: "C", mount: "", name: "é", system: false, totalBytes: 0)), "SSD")
        XCTAssertEqual(DiskRules.freeSlot(used: [0, 1, 3]), 2)
        XCTAssertNil(DiskRules.freeSlot(used: Array(0..<8)))
        XCTAssertEqual(DiskRules.addState(readable: true, diskCount: 8, volumeCount: 0, hasFreeVolume: false), .limitReached, "the limit is checked first")
        XCTAssertEqual(DiskRules.addState(readable: true, diskCount: 1, volumeCount: 0, hasFreeVolume: false), .noVolumes)
        XCTAssertEqual(DiskRules.addState(readable: true, diskCount: 1, volumeCount: 2, hasFreeVolume: false), .noFreeVolume)
        XCTAssertEqual(DiskRules.addState(readable: true, diskCount: 1, volumeCount: 2, hasFreeVolume: true), .enabled)
        XCTAssertEqual(DiskRules.addState(readable: false, diskCount: 1, volumeCount: 2, hasFreeVolume: true), .unreadable, "an unreadable document enables nothing")
        XCTAssertEqual(DiskRules.checkLabel("ab"), .valid)
        XCTAssertEqual(DiskRules.checkLabel("abcde"), .tooLong)
        XCTAssertEqual(DiskRules.checkLabel(""), .empty)
        XCTAssertEqual(DiskRules.checkLabel("日本語です"), .tooLong, "characters are counted, not bytes")
        XCTAssertFalse(DiskRules.isDisconnected(diskID: "", volumes: [work]), "the system disk is never disconnected")
        XCTAssertFalse(DiskRules.isDisconnected(diskID: "X", volumes: nil), "an unknown list says nothing")
        XCTAssertTrue(DiskRules.isDisconnected(diskID: "X", volumes: [work]))
    }

    // MARK: Optional

    func testLatencyPatchesAreMergeObjects() {
        let model = makeModel()
        model.setLatencyEnabled(true)
        samePatch(core.patches[0], ["latency": ["enabled": true]])
        XCTAssertEqual(model.setLatencyHost("example.com"), .ok)
        samePatch(core.patches[1], ["latency": ["target": "example.com"]])
        model.setLatencyGateway()
        samePatch(core.patches[2], ["latency": ["target": "gateway"]])
        model.setLatencyGateway()
        XCTAssertEqual(core.patches.count, 3, "the gateway is already the target")
    }

    func testLatencyTargetValidationMapping() {
        XCTAssertEqual(LatencyTargetRule.check("  "), .empty)
        XCTAssertEqual(LatencyTargetRule.check("Gateway"), .reserved)
        XCTAssertEqual(LatencyTargetRule.check("1.1.1.1"), .ok)
        XCTAssertEqual(LatencyTargetRule.check("fe80::1"), .ok)
        XCTAssertEqual(LatencyTargetRule.check("my_host-1.example.com"), .ok)
        XCTAssertEqual(LatencyTargetRule.check("bad host"), .invalid)
        XCTAssertEqual(LatencyTargetRule.check("münchen.de"), .invalid, "the core accepts ASCII only")
        XCTAssertEqual(LatencyTargetRule.check(String(repeating: "a", count: 254)), .invalid)
        XCTAssertEqual(LatencyTargetRule.check(String(repeating: "a", count: 253)), .ok)
        XCTAssertEqual(LatencyTargetRule.messageKey(for: .ok), nil)
        XCTAssertEqual(LatencyTargetRule.messageKey(for: .reserved), "settings.optional.latency.host_reserved")
        XCTAssertEqual(LatencyTargetRule.messageKey(for: .invalid), "settings.optional.latency.host_invalid")
        XCTAssertEqual(LatencyTargetRule.destination(of: "gateway"), .gateway)
        XCTAssertEqual(LatencyTargetRule.destination(of: ""), .gateway)
        XCTAssertEqual(LatencyTargetRule.destination(of: "example.com"), .host)
    }

    func testAnInvalidHostIsNotSentAndACoreRefusalIsReported() {
        let model = makeModel()
        XCTAssertEqual(model.setLatencyHost("bad host"), .invalid)
        XCTAssertEqual(model.setLatencyHost("gateway"), .reserved)
        XCTAssertTrue(core.patches.isEmpty)
        core.result = .rejected(SettingsError(field: "latency.target", code: "invalid_value", min: nil, max: nil))
        XCTAssertEqual(model.setLatencyHost("example.com"), .invalid)
        XCTAssertEqual(model.failure?.message, "Enter a valid host name or IP address, up to 253 characters.")
    }

    func testFrameRateIsUnavailableWithItsReasonFromTheLocalization() {
        let model = makeModel()
        XCTAssertFalse(model.fpsAvailable)
        XCTAssertEqual(model.fpsReasonCode, UnavailableReason.unsupportedOS.rawValue)
        XCTAssertEqual(model.localization.reasonText(code: model.fpsReasonCode), "Operating system not supported")
        core.capabilitiesJSON = nil
        let unknown = makeModel()
        XCTAssertEqual(unknown.fpsReasonCode, UnavailableReason.unsupportedOS.rawValue, "macOS has no frame-rate source")
    }

    /// The switch writes only when the system has a frame-rate source; macOS has none, so the switch stays off there.
    func testTheFrameRateSwitchWritesOnlyWhenTheSystemHasASource() throws {
        let model = makeModel()
        model.setFPSEnabled(true)
        XCTAssertTrue(core.patches.isEmpty, "no frame-rate source, so nothing is written")
        core.capabilitiesJSON = try JSONDecoder().decode(JSONValue.self, from: Data(#"{"fps":{"available":true}}"#.utf8))
        model.refreshCapabilities()
        XCTAssertTrue(model.fpsAvailable)
        model.setFPSEnabled(true)
        samePatch(core.patches[0], ["fps": ["enabled": true]])
        XCTAssertEqual(model.settings?.fps?.enabled, true)
        model.setFPSEnabled(true)
        XCTAssertEqual(core.patches.count, 1, "the same value is not sent again")
    }

    // MARK: Login item

    /// The choice is stored first and the login item follows: a refused choice leaves the login item as it was.
    func testStartAtLoginStoresTheChoiceThenRegistersTheLoginItem() {
        let model = makeModel()
        model.setStartAtLogin(true)
        XCTAssertEqual(login.registered, 1)
        samePatch(core.patches[0], ["start_at_login": true])
        XCTAssertEqual(model.loginStatus, .enabled)
        model.setStartAtLogin(false)
        XCTAssertEqual(login.unregistered, 1)
        XCTAssertEqual(model.loginStatus, .disabled)
    }

    /// The system refuses the change after the core took the new choice: the core gets the previous choice back.
    func testARefusedLoginItemChangeKeepsThePreviousChoice() {
        login.failure = FakeTransportError()
        let model = makeModel()
        model.setStartAtLogin(false)
        XCTAssertEqual(core.patches.count, 2, "the new choice is stored, then the previous one is put back")
        XCTAssertEqual(model.settings?.startAtLogin, true, "the stored choice is the one it had")
        XCTAssertEqual(login.unregistered, 0)
        XCTAssertEqual(model.failure?.message, "The system did not change the login item. The previous choice is kept.")
        XCTAssertEqual(model.loginStatus, .disabled)
    }

    /// A choice the core refuses does not reach the login item: nothing is registered or removed.
    func testARejectedStartAtLoginPatchDoesNotTouchTheLoginItem() {
        login.status = .enabled
        core.result = .rejected(SettingsError(field: "start_at_login", code: "invalid_value", min: nil, max: nil))
        let model = makeModel()
        model.setStartAtLogin(false)
        XCTAssertEqual(core.patches.count, 1)
        XCTAssertEqual(login.unregistered, 0, "the login item stays on when the core refuses the choice")
        XCTAssertEqual(login.registered, 0)
        XCTAssertEqual(model.loginStatus, .enabled)
        XCTAssertNotNil(model.failure)
    }

    func testTheApprovalStateIsOnAndOpensSystemSettings() {
        login.status = .requiresApproval
        let model = makeModel()
        XCTAssertEqual(model.loginStatus, .requiresApproval)
        XCTAssertTrue(model.loginStatus.isOn)
        model.openLoginItemsSettings()
        XCTAssertEqual(login.openedSettings, 1)
    }

    func testRestoreGeneralAlsoBringsTheLoginItemToTheDefault() {
        let model = makeModel()
        XCTAssertEqual(model.loginStatus, .disabled)
        model.restoreGeneral()
        XCTAssertEqual(model.settings?.startAtLogin, true, "the default of the setting is on")
        XCTAssertEqual(login.registered, 1, "the login item follows the restored setting")
        XCTAssertEqual(model.loginStatus, .enabled)
    }

    func testTheEnvironmentVariableSelectsTheInertService() {
        XCTAssertTrue(LoginItemServices.isDisabled(environment: ["VITALIS_NO_LOGIN_ITEM": "1"]))
        XCTAssertFalse(LoginItemServices.isDisabled(environment: ["VITALIS_NO_LOGIN_ITEM": "0"]))
        XCTAssertFalse(LoginItemServices.isDisabled(environment: [:]))
        let service = LoginItemServices.make(environment: ["VITALIS_NO_LOGIN_ITEM": "1"])
        XCTAssertTrue(service is InertLoginItemService)
        XCTAssertEqual(service.status, .disabled)
        try? service.register()
        XCTAssertEqual(service.status, .enabled, "the inert service keeps its state in memory")
    }

    // MARK: Preview

    func testThePreviewDrawsTheVisibleIndicatorsWithTheMenuBarRenderer() {
        let model = makeModel()
        let light = model.previewItems(dark: false)
        XCTAssertEqual(light.map(\.id), ["cpu", "gpu", "mem", "disk:0", "net"], "hidden indicators are not drawn, and the two network rows are one item")
        for item in light {
            XCTAssertGreaterThan(item.image.size.width, 10)
            XCTAssertFalse(item.accessibilityLabel.isEmpty)
        }
        model.setVisible("cpu", false)
        XCTAssertEqual(model.previewItems(dark: true).first?.id, "gpu")
    }

    /// The strip of the preview goes through the same fusing function as the real bar.
    func testThePreviewFusesTheNetworkRowsLikeTheRealBar() throws {
        let model = makeModel()
        let fused = try XCTUnwrap(model.previewItems(dark: false).first { $0.id == "net" })
        let down = try XCTUnwrap(model.entryRows.first { $0.id == "net.down" })
        let up = try XCTUnwrap(model.entryRows.first { $0.id == "net.up" })
        let slots = [PreviewReading.slot(for: up, index: 0), PreviewReading.slot(for: down, index: 1)]
        let item = FusedNetworkItem(upload: slots[0], uploadReading: PreviewReading.make(for: up, slot: 0), download: slots[1], downloadReading: PreviewReading.make(for: down, slot: 1),
                                 uploadSamples: SettingsCatalog.sampleNetworkHistory.upload, downloadSamples: SettingsCatalog.sampleNetworkHistory.download)
        let expected = MenuBarRenderer().image(for: MenuBarItemSpec(fused: item), dark: false)
        XCTAssertEqual(fused.image.tiffRepresentation, expected.tiffRepresentation)
        XCTAssertTrue(fused.accessibilityLabel.contains("Upload"), fused.accessibilityLabel)
        XCTAssertTrue(fused.accessibilityLabel.contains("Download"), fused.accessibilityLabel)

        model.setVisible("net.up", false)
        XCTAssertEqual(model.previewItems(dark: false).map(\.id).suffix(1), ["net.down"], "one network row alone keeps its own item")
        model.setVisible("net.up", true)
        model.setVisible("net.down", false)
        XCTAssertEqual(model.previewItems(dark: false).map(\.id).suffix(1), ["net.up"])
    }

    func testTheDiskPreviewDrawsTheMirroredChartWhateverTheStoredToken() throws {
        let model = makeModel()
        let row = try XCTUnwrap(model.row("disk:0"))
        XCTAssertEqual(row.style, "chart")
        let slot = PreviewReading.slot(for: row, index: 0)
        XCTAssertTrue(MenuBarStyle.isDiskChart(slot))
        let spec = MenuBarItemSpec(slot: slot, reading: PreviewReading.make(for: row, slot: 0), io: SettingsCatalog.sampleDiskIO)
        XCTAssertEqual(spec.chart, .mirrored)
        XCTAssertFalse(spec.above.isEmpty)
    }

    func testThePreviewWritesTheNetworkLabelsOfTheMenuBar() throws {
        let model = makeModel()
        let renderer = MenuBarRenderer()
        for id in ["net.down", "net.up"] {
            let row = try XCTUnwrap(model.entryRows.first { $0.id == id })
            let slot = PreviewReading.slot(for: row, index: 0)
            let label = try XCTUnwrap(model.localization.menuBarNetworkLabel(id))
            XCTAssertTrue(["DWN", "UPL"].contains(label))
            let reading = PreviewReading.make(for: row, slot: 0)
            let expected = renderer.image(for: MenuBarItemSpec(slot: slot, reading: reading, networkName: label, levels: SettingsCatalog.sampleLevels(for: id)), dark: false)
            let catalog = renderer.image(for: MenuBarItemSpec(slot: slot, reading: reading, levels: SettingsCatalog.sampleLevels(for: id)), dark: false)
            let drawn = try XCTUnwrap(model.previewImage(for: id, dark: false))
            XCTAssertEqual(drawn.tiffRepresentation, expected.tiffRepresentation, "\(id) shows \(label)")
            XCTAssertNotEqual(drawn.tiffRepresentation, catalog.tiffRepresentation, "\(id) does not show the catalog label")
        }
    }

    func testAnUnavailableModuleIsDrawnWithoutAValue() throws {
        let model = makeModel()
        model.setVisible("tmp", true)
        let reading = PreviewReading.make(for: try XCTUnwrap(model.row("tmp")), slot: 0)
        XCTAssertEqual(reading.state, .unavailable)
        XCTAssertTrue(model.previewItems(dark: false).map(\.id).contains("tmp"))
    }

    func testThePreviewReadingFollowsTheThresholds() throws {
        let model = makeModel()
        model.setThreshold("cpu", .warn, text: "40")
        XCTAssertEqual(PreviewReading.make(for: try XCTUnwrap(model.row("cpu")), slot: 0).state, .warning, "the sample 53 is above 40")
        model.setThreshold("cpu", .crit, text: "50")
        XCTAssertEqual(PreviewReading.make(for: try XCTUnwrap(model.row("cpu")), slot: 0).state, .critical)
        model.setUnit("net", .mib)
        let rate = PreviewReading.make(for: try XCTUnwrap(model.entryRows.first { $0.id == "net.down" }), slot: 0)
        XCTAssertEqual(rate.unitLetter, "M")
        XCTAssertEqual(rate.state, .noThresholds)
    }

    // MARK: Temperature scale

    /// The scale temperatures are the temperature and the GPU temperature.
    private let scaleIDs = ["tmp", "gtp"]

    /// The stored member of the scale of the indicator `id` in the last patch, or nil when the patch does not carry it.
    private func scaleMember(_ id: String, _ member: String) -> Int? {
        indicatorPatch.first { $0["id"] as? String == id }?[member] as? Int
    }

    /// The scale is sent for the two temperatures only, and only while each is drawn as the chart or the ring.
    func testTheTemperatureScaleIsSentOnlyForTheChartOrTheRing() {
        let model = makeModel()
        XCTAssertFalse(model.setScale("tmp", .minimum, text: "20"), "the temperature starts as the glyph, which has no scale")
        XCTAssertFalse(model.setScale("gtp", .maximum, text: "90"), "the GPU temperature starts as the glyph too")
        XCTAssertTrue(core.patches.isEmpty, "a scale that is not drawn is not sent")
        model.setStyle("tmp", "ring")
        XCTAssertTrue(model.setScale("tmp", .minimum, text: "20"))
        XCTAssertEqual(scaleMember("tmp", "scale_min_c"), 20)
        model.setStyle("gtp", "chart")
        XCTAssertTrue(model.setScale("gtp", .maximum, text: "90"))
        XCTAssertEqual(scaleMember("gtp", "scale_max_c"), 90)
        XCTAssertFalse(model.setScale("cpu", .minimum, text: "20"), "the scale belongs to the temperatures")
        XCTAssertFalse(model.setScale("mem", .maximum, text: "90"), "memory has no scale")
        XCTAssertEqual(core.patches.count, 4, "two styles and the two accepted bounds were sent")
    }

    /// A typed bound is clamped to its range before it is sent: -20 to 100 for the minimum, 20 to 150 for the maximum.
    func testTheScaleBoundsAreClampedToTheirRangesBeforeTheyAreSent() {
        let model = makeModel()
        model.setStyle("tmp", "chart")
        model.setStyle("gtp", "ring")
        XCTAssertTrue(model.setScale("tmp", .minimum, text: "-50"))
        XCTAssertEqual(scaleMember("tmp", "scale_min_c"), -20, "a minimum below -20 is sent as -20")
        XCTAssertTrue(model.setScale("tmp", .maximum, text: "500"))
        XCTAssertEqual(scaleMember("tmp", "scale_max_c"), 150, "a maximum above 150 is sent as 150")
        XCTAssertTrue(model.setScale("tmp", .maximum, text: "1"))
        XCTAssertEqual(scaleMember("tmp", "scale_max_c"), 20, "a maximum below 20 is sent as 20")
        XCTAssertTrue(model.setScale("gtp", .minimum, text: "-50"))
        XCTAssertEqual(scaleMember("gtp", "scale_min_c"), -20, "the GPU temperature has the same range")
        XCTAssertTrue(model.setScale("gtp", .maximum, text: "500"))
        XCTAssertEqual(scaleMember("gtp", "scale_max_c"), 150)
    }

    /// A pair with less than 20 degrees between its ends is not sent, and the window names the indicator.
    func testAScaleNarrowerThanTwentyDegreesIsNotSent() {
        for id in scaleIDs {
            let model = makeModel()
            model.setStyle(id, "ring")
            let sent = core.patches.count
            XCTAssertFalse(model.setScale(id, .minimum, text: "90"), "\(id): 90 to 95 is only 5 degrees")
            XCTAssertEqual(model.failure?.indicatorID, id, "the window says which indicator refused the scale")
            XCTAssertEqual(core.patches.count, sent, "nothing narrower is sent")
            XCTAssertFalse(model.setScale(id, .minimum, text: "80"), "\(id): 80 to 95 is only 15 degrees")
            XCTAssertTrue(model.setScale(id, .minimum, text: "75"), "75 to 95 is exactly 20 degrees")
            XCTAssertEqual(scaleMember(id, "scale_min_c"), 75, id)
            XCTAssertNil(model.failure, "an accepted change clears the message")
        }
    }

    /// Text that is not a whole number of degrees never reaches the core.
    func testScaleTextThatIsNotWholeDegreesIsNotSent() {
        let model = makeModel()
        model.setStyle("tmp", "ring")
        model.setStyle("gtp", "ring")
        let sent = core.patches.count
        XCTAssertFalse(model.setScale("tmp", .maximum, text: "80,5"))
        XCTAssertFalse(model.setScale("gtp", .maximum, text: "hot"))
        XCTAssertEqual(core.patches.count, sent, "text that is not a whole number never reaches the core")
        XCTAssertEqual(model.failure?.field, "indicators.scale_max_c")
    }

    /// The stored bounds are read into the rows, and an absent bound is nil (the default is 0 and 95).
    func testTheRowsCarryTheStoredScaleAndNilWhenAbsent() {
        let model = makeModel()
        for id in scaleIDs {
            XCTAssertNil(model.row(id)?.scaleMinC, "\(id): an absent bound is the default")
            XCTAssertNil(model.row(id)?.scaleMaxC, id)
        }
        var entries = core.settings["indicators"] as? [[String: Any]] ?? []
        for index in entries.indices where scaleIDs.contains(entries[index]["id"] as? String ?? "") {
            entries[index]["scale_min_c"] = 20
            entries[index]["scale_max_c"] = 80
        }
        core.settings["indicators"] = entries
        model.reload()
        for id in scaleIDs {
            XCTAssertEqual(model.row(id)?.scaleMinC, 20, id)
            XCTAssertEqual(model.row(id)?.scaleMaxC, 80, id)
        }
        XCTAssertNil(model.row("cpu")?.scaleMinC, "the CPU has no scale")
    }

    /// The sheet's Restore default takes the scale back to the default, which has no members.
    func testRestoreDefaultTakesTheTemperatureScaleBack() {
        let model = makeModel()
        for id in scaleIDs {
            model.setStyle(id, "ring")
            XCTAssertTrue(model.setScale(id, .minimum, text: "20"), id)
            XCTAssertTrue(model.setScale(id, .maximum, text: "80"), id)
            model.restoreIndicator(id)
            XCTAssertNil(scaleMember(id, "scale_min_c"), "\(id): the default has no scale member")
            XCTAssertNil(scaleMember(id, "scale_max_c"), id)
        }
    }

    /// The preview uses the core's formula: (value - min) / (max - min), clamped, with 0 and 95 when the bounds are absent.
    func testThePreviewLevelOfATemperatureFollowsTheScale() throws {
        core.capabilitiesJSON = nil
        let model = makeModel()
        model.setStyle("tmp", "ring")
        model.setStyle("gtp", "ring")
        XCTAssertEqual(PreviewReading.make(for: try XCTUnwrap(model.row("tmp")), slot: 0).level, Float(67) / 95, accuracy: 0.001, "0 to 95 degrees: the sample 67")
        XCTAssertEqual(PreviewReading.make(for: try XCTUnwrap(model.row("gtp")), slot: 0).level, Float(62) / 95, accuracy: 0.001, "0 to 95 degrees: the sample 62")
        XCTAssertTrue(model.setScale("tmp", .minimum, text: "20"))
        XCTAssertTrue(model.setScale("tmp", .maximum, text: "80"))
        XCTAssertTrue(model.setScale("gtp", .minimum, text: "20"))
        XCTAssertTrue(model.setScale("gtp", .maximum, text: "80"))
        XCTAssertEqual(PreviewReading.make(for: try XCTUnwrap(model.row("tmp")), slot: 0).level, Float(67 - 20) / 60, accuracy: 0.001, "20 to 80 degrees: 47 of 60")
        XCTAssertEqual(PreviewReading.make(for: try XCTUnwrap(model.row("gtp")), slot: 0).level, Float(62 - 20) / 60, accuracy: 0.001, "20 to 80 degrees: 42 of 60")
        XCTAssertEqual(SettingsCatalog.temperatureLevel(120, minC: 0, maxC: 100), 1, "above the scale is full")
        XCTAssertEqual(SettingsCatalog.temperatureLevel(-5, minC: 0, maxC: 100), 0, "below the scale is empty")
        XCTAssertEqual(SettingsCatalog.temperatureLevel(50, minC: 20, maxC: 20), 0, "a scale without a span gives 0")
    }

    /// The labels of the scale exist in both languages and are translated.
    func testTheScaleStringsExistInBothLanguages() {
        let keys = [
            "settings.indicators.scale", "settings.indicators.scale.minimum", "settings.indicators.scale.maximum",
            "settings.indicators.scale.minimum.named", "settings.indicators.scale.maximum.named",
            "settings.indicators.scale.description", "settings.error.scale.span", "settings.field.scale.min", "settings.field.scale.max",
        ]
        let portuguese = SettingsStrings(language: .ptBR, bundle: bundle)
        let english = SettingsStrings(language: .enUS, bundle: bundle)
        for key in keys {
            XCTAssertNotEqual(portuguese.string(key), key, "pt-BR has \(key)")
            XCTAssertNotEqual(english.string(key), key, "en-US has \(key)")
            XCTAssertNotEqual(portuguese.string(key), english.string(key), "\(key) is translated")
        }
        XCTAssertEqual(portuguese.string("settings.indicators.scale.minimum"), "Mínimo (°C)")
        XCTAssertEqual(english.string("settings.indicators.scale.minimum"), "Minimum (°C)")
        XCTAssertEqual(portuguese.string("settings.indicators.scale.maximum"), "Máximo (°C)")
        XCTAssertEqual(english.string("settings.indicators.scale.maximum"), "Maximum (°C)")
        XCTAssertEqual(portuguese.string("settings.indicators.scale.description"), "Define a faixa de temperatura que o gráfico e o anel representam.")
        XCTAssertEqual(english.string("settings.indicators.scale.description"), "Sets the temperature range the chart and the ring represent.")
    }
}
