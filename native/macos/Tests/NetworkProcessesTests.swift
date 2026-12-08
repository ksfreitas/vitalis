import SwiftUI
import XCTest

// The process card of the Network panel on macOS: the core sends the list from the private NetworkStatistics
// framework (ADR 0007), an empty list is a card with the empty line, and a list that is left out hides the card.
// There is no elevation text on macOS.

final class NetworkProcessesTests: XCTestCase {
    private let bundle = Bundle(for: NetworkProcessesTests.self)

    private func texts(_ language: AppLanguage) -> PanelTexts {
        PanelTexts(
            strings: PanelStrings(language: language, bundle: bundle),
            localization: Localization(language: language, bundle: bundle),
            separators: language == .ptBR ? NumberSeparators(decimal: ",", group: ".") : NumberSeparators(decimal: ".", group: ",")
        )
    }

    private func network(processes: String?, reason: Int? = nil) -> PanelDetails {
        var tail = ""
        if let processes { tail += ",\"processes\":\(processes)" }
        if let reason { tail += ",\"processes_reason\":\(reason)" }
        let json = """
        {"module":"net","hero":{"value":3145728.0,"unit":3,"text":"3 MiB/s","state":4},
         "subtitle":[{"key":"connection","code":"wifi"},{"key":"connected","value":true}],
         "numbers":[{"key":"down","text":"3 MiB/s"},{"key":"up","text":"120 KiB/s"}]\(tail)}
        """
        return PanelSamples.details(json)
    }

    func testAListFromTheCoreShowsTheCardWithTheRowsInOrder() {
        let list = #"""
        [{"name":"Safari","value":3300000.0,"text":"3,1 MiB/s","down_text":"3 MiB/s","up_text":"100 KiB/s"},
         {"name":"Mail","value":50000.0,"text":"49 KiB/s","down_text":"40 KiB/s","up_text":"9 KiB/s"}]
        """#
        let details = network(processes: list)
        XCTAssertTrue(details.hasProcessList)
        let rows = texts(.enUS).processRows(module: "net", details: details, percentScale: false)
        XCTAssertEqual(rows.map(\.name), ["Safari", "Mail"])
        XCTAssertEqual(rows.first?.received, "3 MiB/s")
        XCTAssertEqual(rows.first?.sent, "100 KiB/s")
        XCTAssertEqual(rows.first?.fraction, 1)
    }

    func testAnEmptyListKeepsTheCardAndUsesTheEmptyLine() {
        let details = network(processes: "[]")
        XCTAssertTrue(details.hasProcessList, "an empty list still shows the card")
        XCTAssertTrue(texts(.enUS).processRows(module: "net", details: details, percentScale: false).isEmpty)
        XCTAssertEqual(texts(.enUS).processEmptyText(module: "net"), "No process using the network")
        XCTAssertEqual(texts(.ptBR).processEmptyText(module: "net"), "Nenhum processo usando a rede")
    }

    func testALeftOutListHidesTheCardWhateverTheReason() {
        // 4 is `unsupported_os`, which the macOS sampler gives when the private framework is not available.
        for reason in [2, 4, 9] {
            XCTAssertFalse(network(processes: nil, reason: reason).hasProcessList, "reason \(reason)")
        }
    }

    func testTheCardAndTheEmptyStateRenderInBothLanguages() {
        for language in [AppLanguage.enUS, .ptBR] {
            for list in ["[]", #"[{"name":"Safari","value":1.0,"text":"1 B/s","down_text":"1 B/s","up_text":"0 B/s"}]"#] {
                let details = network(processes: list)
                let rows = texts(language).processRows(module: "net", details: details, percentScale: false)
                let card = NetworkProcessesCard(rows: rows, texts: texts(language))
                let host = NSHostingView(rootView: card.frame(width: 360))
                host.layoutSubtreeIfNeeded()
                XCTAssertGreaterThan(host.fittingSize.height, 0)
            }
        }
    }

    func testThereIsNoElevationTextInThePanelStrings() throws {
        for language in ["en-US", "pt-BR"] {
            let path = try XCTUnwrap(bundle.path(forResource: "Panels", ofType: "strings", inDirectory: nil, forLocalization: language))
            let table = try XCTUnwrap(NSDictionary(contentsOfFile: path) as? [String: String])
            let hits = table.filter { $0.key.lowercased().contains("elevat") || $0.value.lowercased().contains("elevat") || $0.value.lowercased().contains("administrador") }
            XCTAssertTrue(hits.isEmpty, "\(language): \(hits.keys)")
        }
    }
}
