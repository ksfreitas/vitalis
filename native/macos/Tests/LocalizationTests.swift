import XCTest

final class LocalizationTests: XCTestCase {
    private let bundle = Bundle(for: LocalizationTests.self)

    func testLanguageResolution() {
        XCTAssertEqual(AppLanguage.resolve(preferred: ["pt-BR", "en-US"]), .ptBR)
        XCTAssertEqual(AppLanguage.resolve(preferred: ["pt-PT"]), .ptBR)
        XCTAssertEqual(AppLanguage.resolve(preferred: ["en-GB"]), .enUS)
        XCTAssertEqual(AppLanguage.resolve(preferred: ["en"]), .enUS)
        XCTAssertEqual(AppLanguage.resolve(preferred: ["de-DE", "en-US"]), .enUS, "the first supported language wins")
        XCTAssertEqual(AppLanguage.resolve(preferred: ["de-DE", "ja-JP"]), .ptBR, "unknown languages fall back to pt-BR")
        XCTAssertEqual(AppLanguage.resolve(preferred: []), .ptBR)
    }

    func testBothLanguagesLoadWithTheSameKeys() {
        let pt = Localization(language: .ptBR, bundle: bundle)
        let en = Localization(language: .enUS, bundle: bundle)
        XCTAssertFalse(pt.keys.isEmpty)
        XCTAssertEqual(pt.keys, en.keys)
    }

    func testStateWordsReasonsAndNamesComeFromTheFiles() {
        for language in AppLanguage.allCases {
            let strings = Localization(language: language, bundle: bundle)
            for state in [ReadingState.normal, .warning, .critical, .unavailable, .noThresholds] {
                let word = strings.stateWord(state)
                XCTAssertFalse(word.isEmpty)
                XCTAssertFalse(word.hasPrefix("state."), "\(language) is missing \(state)")
            }
            for code in UnavailableReason.allCases.map(\.rawValue) {
                XCTAssertFalse(strings.reasonText(code: code).hasPrefix("reason."), "\(language) is missing reason \(code)")
            }
            XCTAssertEqual(strings.reasonText(code: 0), strings.string("reason.unknown"))
            XCTAssertEqual(strings.reasonText(code: 10), strings.string("reason.unknown"))
            for module in ["cpu", "gpu", "mem", "disk", "net", "tmp"] {
                XCTAssertFalse(strings.moduleName(module).hasPrefix("module."))
            }
            for indicator in ["cpu", "gpu", "gtp", "vram", "mem", "disk:0", "net.down", "net.up", "tmp"] {
                XCTAssertFalse(strings.indicatorName(indicator).hasPrefix("indicator."), "\(language) is missing \(indicator)")
            }
            for key in ["menu.settings", "menu.about", "menu.quit"] {
                XCTAssertNotEqual(strings.string(key), key)
            }
        }
    }

    func testPanelTitleIsTheModuleNameForEveryPanel() {
        // The network is one fused item (download and upload), so its panel has the module name whatever opened it.
        let pt = Localization(language: .ptBR, bundle: bundle)
        let en = Localization(language: .enUS, bundle: bundle)
        XCTAssertEqual(pt.panelTitle(module: "net", indicator: "net.down"), "Rede")
        XCTAssertEqual(pt.panelTitle(module: "net", indicator: "net.up"), "Rede")
        XCTAssertEqual(en.panelTitle(module: "net", indicator: "net.down"), "Network")
        XCTAssertEqual(en.panelTitle(module: "net", indicator: "net.up"), "Network")
        let others: [(String, String?)] = [
            ("cpu", "cpu"), ("gpu", "gpu"), ("tmp", "gtp"), ("gpu", "vram"), ("mem", "mem"),
            ("disk", "disk:0"), ("tmp", "tmp"), ("net", nil), ("net", "net"), ("cpu", nil),
        ]
        for localization in [pt, en] {
            for (module, indicator) in others {
                XCTAssertEqual(localization.panelTitle(module: module, indicator: indicator), localization.moduleName(module), "\(module) \(indicator ?? "nil")")
            }
        }
    }

    func testLanguagesDiffer() {
        let pt = Localization(language: .ptBR, bundle: bundle)
        let en = Localization(language: .enUS, bundle: bundle)
        XCTAssertEqual(pt.stateWord(.warning), "Atenção")
        XCTAssertEqual(en.stateWord(.warning), "Warning")
    }

    func testThePtBRMenuItemAndTheSettingsWindowUseOneWord() throws {
        // The menu item and the window title name the settings with the same word, as the design package does.
        let menuItem = Localization(language: .ptBR, bundle: bundle).string("menu.settings")
        XCTAssertTrue(menuItem.hasPrefix("Configurações"), menuItem)
        let path = try XCTUnwrap(bundle.path(forResource: "Settings", ofType: "strings", inDirectory: nil, forLocalization: AppLanguage.ptBR.rawValue))
        let settings = try XCTUnwrap(NSDictionary(contentsOfFile: path) as? [String: String])
        XCTAssertTrue(try XCTUnwrap(settings["settings.window.title"]).hasPrefix("Configurações"))
    }

    func testUnknownKeyFallsBackToTheKey() {
        XCTAssertEqual(Localization(language: .enUS, bundle: bundle).string("no.such.key"), "no.such.key")
    }

    func testNoEmojiNorExclamationMarks() {
        for language in AppLanguage.allCases {
            let strings = Localization(language: language, bundle: bundle)
            for key in strings.keys {
                let text = strings.string(key)
                XCTAssertFalse(text.contains("!"), "\(language) \(key)")
                XCTAssertFalse(text.unicodeScalars.contains { $0.properties.isEmojiPresentation }, "\(language) \(key)")
            }
        }
    }
}
