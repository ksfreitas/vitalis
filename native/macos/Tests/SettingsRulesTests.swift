import XCTest

final class SettingsRulesTests: XCTestCase {
    private let bundle = Bundle(for: SettingsRulesTests.self)

    // MARK: Styles

    /// What the core accepts, as it stores it (its catalog is not touched).
    func testTheCoreStylesOfEachModuleMirrorTheCoreCatalog() {
        XCTAssertEqual(SettingsCatalog.coreStyles(module: "cpu"), ["chart", "bars", "ring", "glyph", "text"])
        XCTAssertEqual(SettingsCatalog.coreStyles(module: "gpu"), ["chart", "bars", "ring", "glyph", "text"])
        XCTAssertEqual(SettingsCatalog.coreStyles(module: "mem"), ["chart", "ring", "glyph", "text"])
        XCTAssertEqual(SettingsCatalog.coreStyles(module: "disk"), ["read_write", "ring", "glyph", "text"])
        XCTAssertEqual(SettingsCatalog.coreStyles(module: "net"), ["chart", "text"])
        XCTAssertEqual(SettingsCatalog.coreStyles(module: "tmp"), ["chart", "ring", "glyph", "text"])
        XCTAssertEqual(SettingsCatalog.coreStyles(module: "other"), [])
    }

    /// The default of a new indicator is the core's `macos_default_style`: the temperature keeps `glyph`, although
    /// its list starts with the chart. Each default is one of the core's styles of its module.
    func testTheDefaultStyleOfEachModuleIsTheCoreDefault() {
        XCTAssertEqual(SettingsCatalog.defaultStyle(module: "cpu"), "chart")
        XCTAssertEqual(SettingsCatalog.defaultStyle(module: "gpu"), "chart")
        XCTAssertEqual(SettingsCatalog.defaultStyle(module: "mem"), "chart")
        XCTAssertEqual(SettingsCatalog.defaultStyle(module: "disk"), "read_write")
        XCTAssertEqual(SettingsCatalog.defaultStyle(module: "net"), "chart")
        XCTAssertEqual(SettingsCatalog.defaultStyle(module: "tmp"), "glyph")
        for module in ["cpu", "gpu", "mem", "disk", "net", "tmp"] {
            XCTAssertTrue(SettingsCatalog.coreStyles(module: module).contains(SettingsCatalog.defaultStyle(module: module) ?? ""), module)
        }
        XCTAssertNil(SettingsCatalog.defaultStyle(module: "other"))
    }

    /// The SSD offers the ring, and the temperature offers the chart and the ring, as the Settings menu lists them.
    func testTheSsdOffersTheRingAndTheTemperatureOffersTheChartAndTheRing() {
        XCTAssertTrue(SettingsCatalog.isStyleAllowed("ring", module: "disk"))
        XCTAssertEqual(SettingsCatalog.allowedStyles(module: "disk"), ["chart", "ring", "glyph", "text"])
        XCTAssertTrue(SettingsCatalog.isStyleAllowed("chart", module: "tmp"))
        XCTAssertTrue(SettingsCatalog.isStyleAllowed("ring", module: "tmp"))
        XCTAssertEqual(SettingsCatalog.allowedStyles(module: "tmp"), ["chart", "ring", "glyph", "text"])
    }

    /// The styles the window offers: no bar charts on the Mac, and one "Label and chart" where the core has a chart, bars
    /// or read and write.
    func testTheOfferedStylesHaveNoBarCharts() {
        XCTAssertEqual(SettingsCatalog.allowedStyles(module: "cpu"), ["chart", "ring", "glyph", "text"])
        XCTAssertEqual(SettingsCatalog.allowedStyles(module: "gpu"), ["chart", "ring", "glyph", "text"])
        XCTAssertEqual(SettingsCatalog.allowedStyles(module: "mem"), ["chart", "ring", "glyph", "text"])
        XCTAssertEqual(SettingsCatalog.allowedStyles(module: "disk"), ["chart", "ring", "glyph", "text"])
        XCTAssertEqual(SettingsCatalog.allowedStyles(module: "net"), ["chart", "text"])
        XCTAssertEqual(SettingsCatalog.allowedStyles(module: "tmp"), ["chart", "ring", "glyph", "text"])
        XCTAssertEqual(SettingsCatalog.allowedStyles(module: "other"), [])
        for module in ["cpu", "gpu", "mem", "disk", "net", "tmp"] {
            for gone in ["bars", "columns", "read_write"] {
                XCTAssertFalse(SettingsCatalog.allowedStyles(module: module).contains(gone), "\(gone) is not offered for \(module)")
            }
            XCTAssertEqual(SettingsCatalog.allowedStyles(module: module).first.map { SettingsCatalog.isStyleAllowed($0, module: module) }, true)
        }
        XCTAssertEqual(SettingsCatalog.everyStyle, ["chart", "ring", "glyph", "text"])
    }

    /// The string a patch carries is one the core accepts for the module, and never `columns`.
    func testTheStoredStringOfAStyleIsOneTheCoreAccepts() {
        for module in ["cpu", "gpu", "mem", "disk", "net", "tmp"] {
            for style in SettingsCatalog.allowedStyles(module: module) {
                let stored = SettingsCatalog.storedStyle(for: style, module: module)
                XCTAssertNotNil(stored, "\(module) \(style)")
                XCTAssertTrue(SettingsCatalog.coreStyles(module: module).contains(stored ?? ""), "\(module) \(style) is stored as \(stored ?? "nil")")
                XCTAssertNotEqual(stored, "columns")
            }
        }
        XCTAssertEqual(SettingsCatalog.storedStyle(for: "chart", module: "cpu"), "chart")
        XCTAssertEqual(SettingsCatalog.storedStyle(for: "chart", module: "net"), "chart")
        XCTAssertEqual(SettingsCatalog.storedStyle(for: "chart", module: "disk"), "read_write")
        XCTAssertEqual(SettingsCatalog.storedStyle(for: "chart", module: "mem"), "chart", "the memory list has a chart, stored as chart")
        XCTAssertEqual(SettingsCatalog.storedStyle(for: "ring", module: "mem"), "ring")
        XCTAssertEqual(SettingsCatalog.storedStyle(for: "chart", module: "tmp"), "chart")
        XCTAssertEqual(SettingsCatalog.storedStyle(for: "ring", module: "tmp"), "ring")
        XCTAssertEqual(SettingsCatalog.storedStyle(for: "ring", module: "disk"), "ring")
        XCTAssertNil(SettingsCatalog.storedStyle(for: "bars", module: "cpu"), "bars is not a style of the window")
    }

    /// A style string that still arrives from the core is drawn and shown as the chart.
    func testTheBarChartStylesOfTheCoreAreTheChart() {
        for stored in ["bars", "columns", "read_write", "chart"] {
            XCTAssertEqual(MenuBarStyle.drawn(stored), "chart", stored)
            XCTAssertEqual(MenuBarItemSpec.Style(stored: stored), .chart, stored)
        }
        for style in ["ring", "glyph", "text"] {
            XCTAssertEqual(MenuBarStyle.drawn(style), style)
            XCTAssertEqual(MenuBarItemSpec.Style(stored: style).rawValue, style)
        }
        XCTAssertEqual(MenuBarItemSpec.Style(stored: "sparkles"), .text, "an unknown style draws as text")
        XCTAssertNil(MenuBarItemSpec.Style(rawValue: "bars"))
        XCTAssertNil(MenuBarItemSpec.Style(rawValue: "columns"))
        XCTAssertNil(MenuBarItemSpec.Style(rawValue: "read_write"))
    }

    func testEveryStyleHasANameInBothLanguages() {
        for language in AppLanguage.allCases {
            let strings = SettingsStrings(language: language, bundle: bundle)
            for style in SettingsCatalog.everyStyle {
                XCTAssertNotEqual(strings.string(SettingsCatalog.styleNameKey(style)), SettingsCatalog.styleNameKey(style), "\(language) \(style)")
            }
            for gone in ["bars", "columns", "read_write"] {
                XCTAssertEqual(strings.string(SettingsCatalog.styleNameKey(gone)), SettingsCatalog.styleNameKey(gone), "\(language) \(gone) has no name any more")
            }
        }
    }

    func testThePoliciesCoverTheCatalogAndTheDisks() {
        XCTAssertEqual(SettingsCatalog.policies.map(\.id), ["cpu", "gpu", "gtp", "vram", "mem", "net.down", "net.up", "tmp"])
        XCTAssertEqual(SettingsCatalog.policy(for: "disk:7")?.module, "disk")
        XCTAssertNil(SettingsCatalog.policy(for: "disk:8"))
        XCTAssertNil(SettingsCatalog.policy(for: "disk:01"))
        XCTAssertNil(SettingsCatalog.policy(for: "bat"), "the battery indicator was removed")
        XCTAssertEqual(SettingsCatalog.policy(for: "gtp")?.maxThreshold, 120)
        XCTAssertEqual(SettingsCatalog.policy(for: "tmp")?.maxThreshold, 120)
        XCTAssertEqual(SettingsCatalog.policy(for: "cpu")?.maxThreshold, 100)
        XCTAssertEqual(SettingsCatalog.policy(for: "net.up")?.hasThresholds, false)
        XCTAssertEqual(SettingsCatalog.diskSlot(of: "disk:3"), 3)
        XCTAssertNil(SettingsCatalog.diskSlot(of: "cpu"))
    }

    // MARK: Numbers

    /// A scale bound is a whole number of degrees with an optional minus sign, which a threshold never takes.
    func testScaleParsingReadsWholeDegreesWithAnOptionalMinus() {
        XCTAssertEqual(ScaleParser.parse("-5"), -5)
        XCTAssertEqual(ScaleParser.parse(" 150 "), 150)
        XCTAssertEqual(ScaleParser.parse("0"), 0)
        for text in ["", "-", "1,5", "1.5", "12a", "--3", "3-", "+3", "hot"] {
            XCTAssertNil(ScaleParser.parse(text), "\(text) is not a whole number of degrees")
        }
    }

    /// The catalog mirrors the core's scale: the default is 0 to 95 degrees, 100 stays selectable as a minimum and a maximum.
    func testTheScaleDefaultsAndRangesMirrorTheCore() {
        XCTAssertEqual(SettingsCatalog.defaultScaleMin, 0)
        XCTAssertEqual(SettingsCatalog.defaultScaleMax, 95)
        XCTAssertEqual(SettingsCatalog.scaleMinRange, -20...100)
        XCTAssertEqual(SettingsCatalog.scaleMaxRange, 20...150)
        XCTAssertEqual(SettingsCatalog.scaleMinimumSpan, 20)
        XCTAssertEqual(SettingsCatalog.temperatureLevel(95, minC: 0, maxC: 95), 1)
        XCTAssertEqual(SettingsCatalog.temperatureLevel(47.5, minC: 0, maxC: 95), 0.5, accuracy: 0.001)
    }

    func testThresholdParsing() {
        XCTAssertEqual(ThresholdParser.parse("70"), 70)
        XCTAssertEqual(ThresholdParser.parse(" 72,5 "), 72.5)
        XCTAssertEqual(ThresholdParser.parse("72.5"), 72.5)
        XCTAssertNil(ThresholdParser.parse(""))
        XCTAssertNil(ThresholdParser.parse("abc"))
        XCTAssertNil(ThresholdParser.parse("-5"))
        XCTAssertNil(ThresholdParser.parse("1.000,5"), "no group mark")
        XCTAssertNil(ThresholdParser.parse("7."))
        XCTAssertNil(ThresholdParser.parse(".5"))
        XCTAssertNil(ThresholdParser.parse("1e3"))
    }

    func testIntervalChoices() {
        XCTAssertEqual(IntervalRule.choices(stored: 1), [1, 2, 5, 10])
        XCTAssertEqual(IntervalRule.choices(stored: 3), [1, 2, 3, 5, 10])
        XCTAssertEqual(IntervalRule.choices(stored: 7), [1, 2, 5, 7, 10])
        XCTAssertEqual(IntervalRule.choices(stored: 99), [1, 2, 5, 10], "a stored value outside 1 to 10 is clamped first")
        XCTAssertEqual(IntervalRule.clamped(0), 1)
        XCTAssertEqual(IntervalRule.clamped(12), 10)
    }

    func testIntervalDefaultIsThreeSecondsOnMacOS() {
        XCTAssertEqual(IntervalRule.defaultValue, 3, "the core's default of update_interval_s on macOS")
        XCTAssertTrue(TickTimerRule.intervalRange.contains(IntervalRule.defaultValue))
    }

    func testHistoryIntervalChoicesAndDefault() {
        XCTAssertEqual(HistoryIntervalRule.range, 1...60)
        XCTAssertEqual(HistoryIntervalRule.defaultValue, 10, "the core's default of history_interval_s")
        XCTAssertEqual(HistoryIntervalRule.choices(stored: 10), [1, 2, 5, 10, 30, 60])
        XCTAssertEqual(HistoryIntervalRule.choices(stored: 20), [1, 2, 5, 10, 20, 30, 60], "a stored value outside the list is added at its place")
        XCTAssertEqual(HistoryIntervalRule.choices(stored: 99), [1, 2, 5, 10, 30, 60], "a stored value outside 1 to 60 is clamped first")
        XCTAssertEqual(HistoryIntervalRule.clamped(0), 1)
        XCTAssertEqual(HistoryIntervalRule.clamped(45), 45)
        XCTAssertEqual(HistoryIntervalRule.clamped(61), 60)
    }

    func testHistoryIntervalPatchIsSentAndTheGeneralResetRestoresIt() {
        XCTAssertEqual(SettingsPatch.historyInterval(30)["history_interval_s"] as? Int, 30)
        XCTAssertNotNil(SettingsPatch.resetGeneral["history_interval_s"], "Restore defaults of the General page includes the history interval")
    }

    func testProcessRowsRuleKeepsOneToFiftyAndDefaultsToTen() {
        XCTAssertEqual(ProcessRowsRule.range, 1...50)
        XCTAssertEqual(ProcessRowsRule.defaultValue, 10)
        XCTAssertEqual(ProcessRowsRule.clamped(0), 1)
        XCTAssertEqual(ProcessRowsRule.clamped(25), 25)
        XCTAssertEqual(ProcessRowsRule.clamped(99), 50)
    }

    func testProcessRowsPatchIsSentAndTheGeneralResetRestoresIt() {
        XCTAssertEqual(SettingsPatch.processRows(25)["process_rows"] as? Int, 25)
        XCTAssertNotNil(SettingsPatch.resetGeneral["process_rows"], "Restore defaults of the General page includes the rows")
    }

    // MARK: Patches

    func testListPatchHelpers() {
        let list: [[String: Any]] = [["id": "a", "visible": true], ["id": "b", "visible": true], ["id": "c", "visible": false]]
        let changed = SettingsPatch.setting("visible", to: false, ofIndicator: "b", in: list)
        XCTAssertEqual(changed.map { $0["visible"] as? Bool }, [true, false, false])
        let removed = SettingsPatch.setting("visible", to: nil, ofIndicator: "a", in: list)
        XCTAssertNil(removed[0]["visible"])
        XCTAssertEqual(SettingsPatch.setting("x", to: 1, ofIndicator: "missing", in: list).count, 3)
        XCTAssertEqual(SettingsPatch.moving(indicator: "c", by: -2, in: list).map { $0["id"] as? String ?? "" }, ["c", "a", "b"])
        XCTAssertEqual(SettingsPatch.moving(indicator: "a", by: -1, in: list).map { $0["id"] as? String ?? "" }, ["a", "b", "c"], "the end stays")
        XCTAssertTrue(SettingsPatch.canMove(indicator: "b", by: 1, in: list))
        XCTAssertFalse(SettingsPatch.canMove(indicator: "c", by: 1, in: list))
        XCTAssertFalse(SettingsPatch.canMove(indicator: "zzz", by: 1, in: list))
    }

    // MARK: Capabilities

    func testCapabilitiesParsing() {
        let capabilities = SettingsCapabilities(json: FakeSettingsCore.defaultCapabilities())
        XCTAssertEqual(capabilities.gpuCount, 1)
        XCTAssertEqual(capabilities.volumes.count, 2)
        XCTAssertEqual(capabilities.systemVolume?.id, "AAAA-1111")
        XCTAssertEqual(capabilities.unavailableReason(module: "tmp"), UnavailableReason.noSensor.rawValue)
        XCTAssertNil(capabilities.unavailableReason(module: "cpu"))
        XCTAssertNil(capabilities.unavailableReason(module: "unknown"), "a module the document does not list is not reported unavailable")
        XCTAssertFalse(capabilities.fps.available)
        XCTAssertEqual(capabilities.fps.reasonCode, UnavailableReason.unsupportedOS.rawValue)
    }

    func testEveryReasonNameHasItsCode() {
        for reason in UnavailableReason.allCases {
            XCTAssertTrue(SettingsCapabilities.reasonCodes.values.contains(reason.rawValue), "reason \(reason.rawValue)")
        }
    }

    // MARK: Disk labels

    /// The label is counted in unicode scalars, as the core counts it: a letter with a combining accent is two of them.
    func testTheDiskLabelCountsScalarsLikeTheCore() {
        let accented = "A\u{0301}"
        XCTAssertEqual(accented.count, 1, "one character for the user")
        XCTAssertEqual(DiskRules.checkLabel(String(repeating: accented, count: 4)), .tooLong, "four of them are eight scalars")
        XCTAssertEqual(DiskRules.checkLabel(String(repeating: accented, count: 2)), .valid, "two of them are four scalars")
        XCTAssertEqual(DiskRules.clippedLabel(String(repeating: accented, count: 4)), String(repeating: accented, count: 2))
        XCTAssertEqual(DiskRules.clippedLabel("ab"), "ab", "a short label is kept as it is")
    }

    // MARK: Disk connection

    /// A volume the system does not show now is disconnected and is never offered to a new disk. A volume without the
    /// `connected` member counts as connected.
    func testADisconnectedVolumeIsNotOfferedToANewDisk() throws {
        let text = #"{"volumes":[{"id":"A","mount":"/","name":"Macintosh HD","system":true,"total_bytes":1},{"id":"B","mount":"/Volumes/Work","name":"Work","system":false,"total_bytes":2,"connected":false}]}"#
        let volumes = SettingsCapabilities(json: try JSONDecoder().decode(JSONValue.self, from: Data(text.utf8))).volumes
        XCTAssertEqual(volumes.map(\.connected), [true, false])
        XCTAssertTrue(DiskRules.isDisconnected(diskID: "B", volumes: volumes))
        XCTAssertFalse(DiskRules.isDisconnected(diskID: "A", volumes: volumes))
        XCTAssertNil(DiskRules.firstFreeVolume(volumes: volumes, monitoredIDs: ["A"]), "the only free volume is disconnected")
        XCTAssertEqual(DiskRules.firstFreeVolume(volumes: volumes, monitoredIDs: [])?.id, "A", "a connected volume is offered")
    }

    // MARK: Update check

    /// The update check follows a redirect only to HTTPS on the host the request named.
    func testTheUpdateCheckFollowsOnlyHttpsRedirectsToTheRequestedHost() {
        let host = "api.github.com"
        XCTAssertTrue(UpdateRedirectRule.allows(URL(string: "https://api.github.com/repos/x/y/releases/latest"), requestedHost: host))
        XCTAssertFalse(UpdateRedirectRule.allows(URL(string: "http://api.github.com/repos/x/y"), requestedHost: host), "not HTTPS")
        XCTAssertFalse(UpdateRedirectRule.allows(URL(string: "https://example.com/redirect"), requestedHost: host), "another host")
        XCTAssertFalse(UpdateRedirectRule.allows(URL(string: "https://api.github.com.example.com/"), requestedHost: host), "a host that starts with the name")
        XCTAssertFalse(UpdateRedirectRule.allows(nil, requestedHost: host))
        XCTAssertFalse(UpdateRedirectRule.allows(URL(string: "https://api.github.com/"), requestedHost: nil), "a request without a host follows nothing")
    }

    /// The body of an answer is read up to the limit: a byte past it throws, so a long answer is never held in memory.
    func testTheAnswerBodyIsReadUpToTheLimit() async throws {
        XCTAssertEqual(URLSessionUpdateTransport.maxBodyBytes, 1_048_576, "1 MiB")
        let fits = AsyncStream<UInt8> { continuation in
            for value in 0..<5 { continuation.yield(UInt8(value)) }
            continuation.finish()
        }
        let body = try await URLSessionUpdateTransport.readBody(fits, limit: 5)
        XCTAssertEqual(body, Data([0, 1, 2, 3, 4]))
        let tooLong = AsyncStream<UInt8> { continuation in
            for value in 0..<5 { continuation.yield(UInt8(value)) }
            continuation.finish()
        }
        do {
            _ = try await URLSessionUpdateTransport.readBody(tooLong, limit: 4)
            XCTFail("a body past the limit is refused")
        } catch {
            XCTAssertEqual(error as? UpdateTransportError, .bodyTooLarge)
        }
    }

    // MARK: Window position

    func testTheWindowIsCenteredOnTheVisibleAreaOfItsScreen() {
        let visible = CGRect(x: 1440, y: 0, width: 1920, height: 1055)
        let origin = SettingsWindowController.centeredOrigin(size: CGSize(width: 880, height: 640), in: visible)
        XCTAssertEqual(origin.x, 1440 + (1920 - 880) / 2)
        XCTAssertEqual(origin.y, (1055 - 640) / 2 - 0.0, accuracy: 1)
        XCTAssertEqual(SettingsLayout.windowSize, CGSize(width: 1100, height: 800))
    }

    // MARK: Strings

    func testSettingsStringsHaveTheSameKeysInBothLanguages() {
        let pt = SettingsStrings(language: .ptBR, bundle: bundle)
        let en = SettingsStrings(language: .enUS, bundle: bundle)
        XCTAssertFalse(pt.keys.isEmpty)
        XCTAssertEqual(pt.keys, en.keys)
        XCTAssertEqual(en.string("settings.general.title"), "General")
        XCTAssertEqual(pt.string("settings.general.title"), "Geral")
        XCTAssertEqual(en.string("settings.no.such.key"), "settings.no.such.key")
    }

    func testEveryKeyTheCodeUsesExistsInBothTables() throws {
        // The keys are read from the sources, so a typo in a view fails here instead of showing a key on screen.
        let root = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().appendingPathComponent("Vitalis/Settings")
        let files = try FileManager.default.contentsOfDirectory(at: root, includingPropertiesForKeys: nil).filter { $0.pathExtension == "swift" }
        XCTAssertFalse(files.isEmpty)
        let pattern = try NSRegularExpression(pattern: #""(settings\.[A-Za-z_.]+)""#)
        var used = Set<String>()
        for file in files {
            let text = try String(contentsOf: file, encoding: .utf8)
            for match in pattern.matches(in: text, range: NSRange(text.startIndex..., in: text)) {
                if let range = Range(match.range(at: 1), in: text) { used.insert(String(text[range])) }
            }
        }
        for language in AppLanguage.allCases {
            let strings = SettingsStrings(language: language, bundle: bundle)
            for key in used where !key.hasSuffix(".") {
                XCTAssertTrue(strings.keys.contains(key), "\(language) lacks \(key)")
            }
        }
        // The keys built from a code: units, styles and tab titles.
        for language in AppLanguage.allCases {
            let strings = SettingsStrings(language: language, bundle: bundle)
            for unit in NetUnitChoice.allCases {
                XCTAssertTrue(strings.keys.contains("settings.indicators.unit.\(unit.rawValue)"), "\(language) lacks the unit \(unit.rawValue)")
            }
        }
        let strings = SettingsStrings(language: .enUS, bundle: bundle)
        for tab in SettingsTab.allCases { XCTAssertTrue(strings.keys.contains(tab.titleKey)) }
    }

    func testNoEmojiNorExclamationMarks() {
        for language in AppLanguage.allCases {
            let strings = SettingsStrings(language: language, bundle: bundle)
            for key in strings.keys {
                let value = strings.string(key)
                XCTAssertFalse(value.contains("!"), "\(language) \(key)")
                XCTAssertFalse(value.unicodeScalars.contains { $0.properties.isEmojiPresentation }, "\(language) \(key)")
            }
        }
    }

    func testTheLicenseNoticesAreInTheBundle() {
        let text = LicenseText.load(bundle: bundle)
        XCTAssertTrue(text.contains("Third-party notices"))
        XCTAssertEqual(LicenseText.load(bundle: Bundle(for: NSObject.self)), "", "a bundle without the file gives an empty text")
    }
}
