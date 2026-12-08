import SwiftUI
import XCTest

// The link line of the Network panel: the typed read of the `link` object of the panel details, the texts of
// every case in both languages (the behavior of native/windows/Platform/PanelDetailViews.cpp) and a render
// smoke test with a Wi-Fi link and an Ethernet link.

private enum LinkSamples {
    /// A Network panel document with the given `link` member (a JSON text), or without one when nil.
    static func network(link: String?) -> String {
        let tail = link.map { ",\"link\":\($0)" } ?? ""
        return """
        {"module":"net","hero":{"value":3145728.0,"unit":3,"text":"3 MiB/s","state":4},
         "subtitle":[{"key":"connection","code":"wifi"},{"key":"connected","value":true}],
         "numbers":[{"key":"down","text":"3 MiB/s"},{"key":"up","text":"120 KiB/s"},{"key":"today_down","text":"1,2 GiB"},{"key":"today_up","text":"85 MiB"},{"key":"latency","text":"18 ms"}],
         "processes":[]\(tail)}
        """
    }

    static func details(link: String?) -> PanelDetails { PanelSamples.details(network(link: link)) }
}

final class NetworkLinkDecodingTests: XCTestCase {
    func testEthernetWithSpeed() throws {
        let link = try XCTUnwrap(LinkSamples.details(link: #"{"kind":"ethernet","speed_text":"1 Gbps"}"#).link)
        XCTAssertEqual(link.kind, "ethernet")
        XCTAssertEqual(link.speedText, "1 Gbps")
        XCTAssertNil(link.standard)
        XCTAssertNil(link.band)
        XCTAssertNil(link.channel)
    }

    func testEthernetWithoutSpeed() throws {
        let link = try XCTUnwrap(LinkSamples.details(link: #"{"kind":"ethernet"}"#).link)
        XCTAssertEqual(link.kind, "ethernet")
        XCTAssertNil(link.speedText)
    }

    func testWifiWithAllFields() throws {
        let link = try XCTUnwrap(LinkSamples.details(link: #"{"kind":"wifi","standard":"wifi7","band":"5","channel":36}"#).link)
        XCTAssertEqual(link.kind, "wifi")
        XCTAssertEqual(link.standard, "wifi7")
        XCTAssertEqual(link.band, "5")
        XCTAssertEqual(link.channel, 36)
        XCTAssertNil(link.speedText)
    }

    func testWifiWithSomeFields() throws {
        let band = try XCTUnwrap(LinkSamples.details(link: #"{"kind":"wifi","band":"6"}"#).link)
        XCTAssertNil(band.standard)
        XCTAssertEqual(band.band, "6")
        XCTAssertNil(band.channel)
        let channel = try XCTUnwrap(LinkSamples.details(link: #"{"kind":"wifi","channel":11}"#).link)
        XCTAssertEqual(channel.channel, 11)
    }

    func testWifiWithNoFields() throws {
        let link = try XCTUnwrap(LinkSamples.details(link: #"{"kind":"wifi"}"#).link)
        XCTAssertEqual(link.kind, "wifi")
        XCTAssertNil(link.standard)
        XCTAssertNil(link.band)
        XCTAssertNil(link.channel)
    }

    func testAnUnknownStandardCodeIsKeptAsCode() throws {
        let link = try XCTUnwrap(LinkSamples.details(link: #"{"kind":"wifi","standard":"wifi9","band":"5"}"#).link)
        XCTAssertEqual(link.standard, "wifi9")
    }

    func testAMissingKeyGivesNoLink() {
        XCTAssertNil(LinkSamples.details(link: nil).link)
        XCTAssertNil(PanelSamples.details(PanelSamples.cpu).link)
    }

    func testAMalformedLinkIsLeftOutAndTheRestStillDecodes() {
        for text in [#""wifi""#, "42", "null", "[]", #"{"speed_text":"1 Gbps"}"#, #"{"kind":7}"#] {
            let details = LinkSamples.details(link: text)
            XCTAssertNil(details.link, text)
            XCTAssertEqual(details.number("down"), "3 MiB/s", text)
        }
    }

    func testBadMembersAreIgnored() throws {
        // A channel that is not a whole number from 1 to 233 and members of another type are left out.
        for channel in ["\"36\"", "0", "234", "-1", "36.5", "null"] {
            let link = try XCTUnwrap(LinkSamples.details(link: "{\"kind\":\"wifi\",\"band\":\"5\",\"channel\":\(channel)}").link, channel)
            XCTAssertNil(link.channel, channel)
            XCTAssertEqual(link.band, "5", channel)
        }
        let typed = try XCTUnwrap(LinkSamples.details(link: #"{"kind":"wifi","standard":5,"band":true,"future":{"a":1}}"#).link)
        XCTAssertNil(typed.standard)
        XCTAssertNil(typed.band)
        let edge = try XCTUnwrap(LinkSamples.details(link: #"{"kind":"wifi","channel":233}"#).link)
        XCTAssertEqual(edge.channel, 233)
    }

    func testOtherModulesStillDecode() {
        XCTAssertEqual(PanelSamples.details(PanelSamples.cpu).module, "cpu")
        XCTAssertEqual(PanelSamples.details(PanelSamples.network).connectionCode, "wifi")
    }
}

final class NetworkLinkTextTests: XCTestCase {
    private let bundle = Bundle(for: NetworkLinkTextTests.self)

    private func texts(_ language: AppLanguage) -> PanelTexts {
        PanelTexts(
            strings: PanelStrings(language: language, bundle: bundle),
            localization: Localization(language: language, bundle: bundle),
            separators: language == .ptBR ? NumberSeparators(decimal: ",", group: ".") : NumberSeparators(decimal: ".", group: ",")
        )
    }

    private func row(_ link: String?, _ language: AppLanguage) -> NumberRowText? {
        let rows = texts(language).numberRows(module: "net", details: LinkSamples.details(link: link), disk: nil)
        // The sample has the three rate and latency rows; the link row, when there is one, is the fourth.
        return rows.count > 3 ? rows[3] : nil
    }

    private let dot = "\u{00B7}"

    func testEthernetShowsTheSpeed() {
        let json = #"{"kind":"ethernet","speed_text":"2,5 Gbps"}"#
        XCTAssertEqual(row(json, .enUS), NumberRowText(label: "Link speed", value: "2,5 Gbps"))
        XCTAssertEqual(row(json, .ptBR), NumberRowText(label: "Velocidade do link", value: "2,5 Gbps"))
    }

    func testEthernetWithoutSpeedShowsNothing() {
        XCTAssertNil(row(#"{"kind":"ethernet"}"#, .enUS))
        XCTAssertNil(row(#"{"kind":"ethernet","speed_text":""}"#, .ptBR))
    }

    func testWifiJoinsStandardBandAndChannel() {
        let json = #"{"kind":"wifi","standard":"wifi6e","band":"5","channel":36}"#
        XCTAssertEqual(row(json, .enUS), NumberRowText(label: "Wireless", value: "Wi-Fi 6E \(dot) 5 GHz \(dot) channel 36"))
        XCTAssertEqual(row(json, .ptBR), NumberRowText(label: "Rede sem fio", value: "Wi-Fi 6E \(dot) 5 GHz \(dot) canal 36"))
    }

    func testEveryStandardAndBandHasAWord() {
        let standards = [("legacy", "802.11a/b/g"), ("wifi4", "Wi-Fi 4"), ("wifi5", "Wi-Fi 5"), ("wifi6", "Wi-Fi 6"), ("wifi6e", "Wi-Fi 6E"), ("wifi7", "Wi-Fi 7")]
        for (code, word) in standards {
            for language in [AppLanguage.enUS, .ptBR] {
                XCTAssertEqual(row("{\"kind\":\"wifi\",\"standard\":\"\(code)\"}", language)?.value, word, code)
            }
        }
        XCTAssertEqual(row(#"{"kind":"wifi","band":"2.4"}"#, .enUS)?.value, "2.4 GHz")
        XCTAssertEqual(row(#"{"kind":"wifi","band":"2.4"}"#, .ptBR)?.value, "2,4 GHz")
        XCTAssertEqual(row(#"{"kind":"wifi","band":"6"}"#, .ptBR)?.value, "6 GHz")
    }

    func testWifiLeavesOutTheAbsentParts() {
        XCTAssertEqual(row(#"{"kind":"wifi","band":"5"}"#, .enUS)?.value, "5 GHz")
        XCTAssertEqual(row(#"{"kind":"wifi","channel":37}"#, .ptBR)?.value, "canal 37")
        XCTAssertEqual(row(#"{"kind":"wifi","standard":"wifi7","channel":1}"#, .enUS)?.value, "Wi-Fi 7 \(dot) channel 1")
    }

    func testWifiWithNothingToShowIsHidden() {
        XCTAssertNil(row(#"{"kind":"wifi"}"#, .enUS))
        // An unknown standard or band code leaves its part out; with nothing else the row is hidden.
        XCTAssertNil(row(#"{"kind":"wifi","standard":"wifi9","band":"60"}"#, .ptBR))
        XCTAssertEqual(row(#"{"kind":"wifi","standard":"wifi9","band":"5"}"#, .enUS)?.value, "5 GHz")
    }

    func testOtherKindsAndAMissingKeyShowNothing() {
        XCTAssertNil(row(#"{"kind":"cellular"}"#, .enUS))
        XCTAssertNil(row(nil, .enUS))
        let rows = texts(.enUS).numberRows(module: "net", details: LinkSamples.details(link: nil), disk: nil)
        XCTAssertEqual(rows.map(\.label), ["Download", "Upload", "Latency"])
    }

    func testTheLinkRowComesAfterTheLatency() {
        let rows = texts(.enUS).numberRows(module: "net", details: LinkSamples.details(link: #"{"kind":"ethernet","speed_text":"1 Gbps"}"#), disk: nil)
        XCTAssertEqual(rows.map(\.label), ["Download", "Upload", "Latency", "Link speed"])
    }
}

final class NetworkLinkRenderTests: XCTestCase {
    private let bundle = Bundle(for: NetworkLinkRenderTests.self)

    private func outputDirectory() -> URL {
        let path = ProcessInfo.processInfo.environment["VITALIS_RENDER_DIR"] ?? NSTemporaryDirectory()
        let url = URL(fileURLWithPath: path, isDirectory: true)
        try? FileManager.default.createDirectory(at: url, withIntermediateDirectories: true)
        return url
    }

    private func texts(_ language: AppLanguage) -> PanelTexts {
        PanelTexts(
            strings: PanelStrings(language: language, bundle: bundle),
            localization: Localization(language: language, bundle: bundle),
            separators: language == .ptBR ? NumberSeparators(decimal: ",", group: ".") : NumberSeparators(decimal: ".", group: ",")
        )
    }

    @MainActor
    private func render(_ name: String, link: String?, language: AppLanguage) throws {
        let details = LinkSamples.details(link: link)
        let source = FakePanelSource(details: details, history: PanelSamples.history(series: 2))
        let model = PanelModel(module: "net", source: source, memory: PanelRangeMemory())
        model.activate(nowMs: 0)
        let view = ModulePanelRootView(model: model, texts: texts(language)).environment(\.colorScheme, .light)
        let renderer = ImageRenderer(content: view)
        renderer.scale = 2
        let image = try XCTUnwrap(renderer.nsImage, "\(name) did not render")
        XCTAssertGreaterThan(image.size.width, 300, name)
        let tiff = try XCTUnwrap(image.tiffRepresentation)
        let png = try XCTUnwrap(NSBitmapImageRep(data: tiff)?.representation(using: .png, properties: [:]))
        XCTAssertGreaterThan(png.count, 2_000, name)
        try png.write(to: outputDirectory().appendingPathComponent("netlink-\(name)-\(language.rawValue).png"))
    }

    @MainActor
    func testTheNetworkPanelRendersTheDirectionInItsTitle() throws {
        for (language, indicator) in [(AppLanguage.ptBR, "net.down"), (.enUS, "net.up"), (.ptBR, "net.up"), (.enUS, "net.down")] {
            let source = FakePanelSource(details: LinkSamples.details(link: nil), history: PanelSamples.history(series: 2))
            let model = PanelModel(module: "net", source: source, memory: PanelRangeMemory(), indicator: indicator)
            model.activate(nowMs: 0)
            let renderer = ImageRenderer(content: ModulePanelRootView(model: model, texts: texts(language)).environment(\.colorScheme, .light))
            renderer.scale = 2
            let image = try XCTUnwrap(renderer.nsImage)
            let tiff = try XCTUnwrap(image.tiffRepresentation)
            let png = try XCTUnwrap(NSBitmapImageRep(data: tiff)?.representation(using: .png, properties: [:]))
            try png.write(to: outputDirectory().appendingPathComponent("nettitle-\(indicator)-\(language.rawValue).png"))
        }
    }

    @MainActor
    func testTheNetworkPanelRendersWithAWifiAndAnEthernetLink() throws {
        let wifi = #"{"kind":"wifi","standard":"wifi6e","band":"5","channel":36}"#
        let ethernet = #"{"kind":"ethernet","speed_text":"2,5 Gbps"}"#
        for language in [AppLanguage.enUS, .ptBR] {
            try render("wifi", link: wifi, language: language)
            try render("ethernet", link: ethernet, language: language)
            try render("legacy", link: #"{"kind":"wifi","standard":"legacy","band":"2.4","channel":11}"#, language: language)
            try render("nolink", link: nil, language: language)
        }
    }

    @MainActor
    func testTheRealCoreNetworkPanelDecodesAndTheLinkHasText() throws {
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("vitalis-netlink-real-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: directory) }
        let core = try CoreBridge(options: CoreOptions(dataDirectory: directory, role: .resident))
        try core.setPanel("net")
        _ = try core.tick()
        Thread.sleep(forTimeInterval: 1.1)
        _ = try core.tick()
        let details = try core.panelDetails()
        XCTAssertEqual(details.module, "net")
        // The link depends on the machine: it may be present or absent. A link with a part to show yields a text.
        guard let link = details.link else { return }
        let row = texts(.enUS).linkRow(link)
        let hasPart = (link.kind == "ethernet" && !(link.speedText ?? "").isEmpty) || (link.kind == "wifi" && link.channel != nil)
        if hasPart {
            XCTAssertFalse(try XCTUnwrap(row).value.isEmpty)
        }
        if let row {
            XCTAssertFalse(row.value.isEmpty)
        }
    }
}
