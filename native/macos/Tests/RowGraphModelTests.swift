import AppKit
import SwiftUI
import XCTest

// Tests of the floating row chart's model and texts (plan T045 to T047): the range that starts at the panel's and
// never writes back, the history cadence, the series and their roles, the unit formats and the stats lines. The
// fakes come from PanelsTests.swift.

private enum RowSamples {
    static let frequency = RowHistory(unit: 5, series: [
        RowHistorySeries(key: "cpu.freq.p", role: RowHistoryRole.performanceCores),
        RowHistorySeries(key: "cpu.freq.e", role: RowHistoryRole.efficiencyCores),
    ])
    static let network = RowHistory(unit: 3, series: [
        RowHistorySeries(key: "net.rx", role: RowHistoryRole.download),
        RowHistorySeries(key: "net.tx", role: RowHistoryRole.upload),
    ])
    static let temperature = RowHistory(unit: 4, series: [RowHistorySeries(key: "tmp.zone.die", role: nil)])
    static let memory = RowHistory(unit: 1, series: [RowHistorySeries(key: "mem.app", role: nil)])

    /// A reply with `count` series whose stats are fixed numbers: peak 90, minimum 10 and average 40 for the first,
    /// then 10 more on each for the next.
    static func history(series count: Int, bars: Int = 60) -> HistoryResult {
        var all: [HistorySeries] = []
        for index in 0..<count {
            let shift = Float(index) * 10
            all.append(HistorySeries(
                average: Array(repeating: 40 + shift, count: bars),
                maximum: Array(repeating: 90 + shift, count: bars),
                periodPeak: 90 + shift,
                periodMin: 10 + shift,
                periodAvg: 40 + shift
            ))
        }
        return HistoryResult(bars: bars, startWallMs: 1_765_000_000_000, stepMs: 60_000, series: all)
    }
}

// MARK: - Model

final class RowGraphModelTests: XCTestCase {
    private func make(
        _ history: RowHistory = RowSamples.temperature,
        range: PanelRange = .hour1,
        rate: RowRateUnit = .automatic,
        source: FakePanelSource? = nil
    ) -> (RowGraphModel, FakePanelSource) {
        let fake = source ?? FakePanelSource(
            details: PanelSamples.details(PanelSamples.cpu),
            history: RowSamples.history(series: history.series.count)
        )
        return (RowGraphModel(title: "Zone", history: history, range: range, source: fake, rate: rate, historyPeriodMs: 10_000), fake)
    }

    // MARK: Remembered range

    func testAPickIsRememberedAndTheNextChartStartsOnIt() {
        let memory = RowGraphRangeMemory()
        let first = RowGraphModel(
            title: "Zone", history: RowSamples.temperature, range: .hour1,
            source: FakePanelSource(details: PanelSamples.details(PanelSamples.cpu), history: RowSamples.history(series: 1)),
            rate: .automatic, rangeMemory: memory
        )
        XCTAssertEqual(first.range, .hour1, "nothing was picked: the panel's range")
        XCTAssertNil(memory.range)
        first.open(nowMs: 1_000)
        first.select(range: .hours6, nowMs: 2_000)
        XCTAssertEqual(memory.range, .hours6)
        first.close()

        let source = FakePanelSource(details: PanelSamples.details(PanelSamples.cpu), history: RowSamples.history(series: 1))
        let again = RowGraphModel(
            title: "Other", history: RowSamples.memory, range: .hour1, source: source,
            rate: .automatic, rangeMemory: memory
        )
        XCTAssertEqual(again.range, .hours6, "the pick wins over the panel's range, for any row")
        again.open(nowMs: 3_000)
        XCTAssertEqual(source.historyRequests.first?.range, 21_600, "the history is asked at the remembered range")
        XCTAssertTrue(again.historyIsCurrent)
    }

    func testAPickOfAClosedChartIsRememberedToo() {
        let memory = RowGraphRangeMemory()
        let model = RowGraphModel(
            title: "Zone", history: RowSamples.temperature, range: .hour1,
            source: FakePanelSource(details: PanelSamples.details(PanelSamples.cpu)),
            rate: .automatic, rangeMemory: memory
        )
        model.selectRange(.days7)
        XCTAssertEqual(memory.range, .days7)
    }

    func testTheRangeMemoryIsNotThePanelsMemory() {
        let panelMemory = PanelRangeMemory()
        panelMemory.remember(.hours12, for: "cpu")
        let memory = RowGraphRangeMemory()
        let model = RowGraphModel(
            title: "Zone", history: RowSamples.temperature, range: panelMemory.range(for: "cpu"),
            source: FakePanelSource(details: PanelSamples.details(PanelSamples.cpu)),
            rate: .automatic, rangeMemory: memory
        )
        model.select(range: .hours6)
        XCTAssertEqual(memory.range, .hours6)
        XCTAssertEqual(panelMemory.range(for: "cpu"), .hours12, "a floating pick never reaches the panel's memory")
    }

    func testTheRangeStartsAtThePanelsAndTheChartIsClosed() {
        let (model, source) = make(range: .hours12)
        XCTAssertEqual(model.range, .hours12)
        XCTAssertFalse(model.isOpen)
        XCTAssertTrue(source.historyRequests.isEmpty, "nothing is asked before the chart opens")
        XCTAssertFalse(model.historyIsCurrent)
    }

    func testOpeningQueriesTheRowsSeriesAtTheCurrentRange() {
        let (model, source) = make(RowSamples.frequency, range: .hours6)
        model.open(nowMs: 0)
        XCTAssertEqual(source.historyRequests.count, 1)
        XCTAssertEqual(source.historyRequests[0].series, ["cpu.freq.p", "cpu.freq.e"])
        XCTAssertEqual(source.historyRequests[0].range, 21_600)
        XCTAssertEqual(source.historyRequests[0].bars, 60)
        XCTAssertTrue(model.isOpen)
        XCTAssertTrue(model.historyIsCurrent)
        model.open(nowMs: 100)
        XCTAssertEqual(source.historyRequests.count, 1, "opening twice asks once")
    }

    func testChangingTheRangeQueriesAtOnceAndNeverTouchesThePanel() {
        // The panel remembers 12 hours. Every way of changing the chart's range must leave the panel's range, the
        // memory and the panel's own history untouched, so a write-back of any of them shows as a difference.
        let memory = PanelRangeMemory()
        memory.remember(.hours12, for: "cpu")
        let panelSource = FakePanelSource(details: PanelSamples.details(PanelSamples.cpu))
        let panel = PanelModel(module: "cpu", source: panelSource, memory: memory)
        XCTAssertEqual(panel.range, .hours12)
        let (model, source) = make(range: panel.range)
        XCTAssertEqual(model.range, .hours12)
        model.open(nowMs: 0)
        model.select(range: .days7, nowMs: 1_000)
        XCTAssertEqual(model.range, .days7)
        XCTAssertEqual(source.historyRequests.count, 2)
        XCTAssertEqual(source.historyRequests[1].range, 604_800)
        model.select(range: .days7, nowMs: 2_000)
        XCTAssertEqual(source.historyRequests.count, 2, "selecting the same range asks nothing")
        model.selectRange(.hours24)
        XCTAssertEqual(model.range, .hours24, "the card selects through the protocol")
        var steps = RowGraphRange(panelRange: model.range)
        XCTAssertTrue(steps.step(-1))
        model.select(range: steps.current)
        XCTAssertEqual(model.range, .hours12, "the chart walked away and back to the panel's range")
        model.selectRange(.hour1)
        XCTAssertEqual(panel.range, .hours12, "the panel keeps its range")
        XCTAssertEqual(memory.range(for: "cpu"), .hours12, "nothing is remembered")
        XCTAssertEqual(panelSource.historyRequests.count, 0, "the panel's history is not asked either")
    }

    func testTheHistoryIsAskedAgainEveryTenSecondsWhileOpen() {
        let (model, source) = make()
        model.open(nowMs: 0)
        for tick in 1...9 { model.refresh(nowMs: UInt64(tick) * 1_000) }
        XCTAssertEqual(source.historyRequests.count, 1, "nine ticks within 10 s ask nothing")
        model.refresh(nowMs: 10_000)
        XCTAssertEqual(source.historyRequests.count, 2)
        model.refresh(nowMs: 15_000)
        XCTAssertEqual(source.historyRequests.count, 2)
        model.refresh(nowMs: 20_000)
        XCTAssertEqual(source.historyRequests.count, 3)
        XCTAssertEqual(model.historyQueryCount, 3)
    }

    func testNothingIsAskedAfterTheChartCloses() {
        let (model, source) = make()
        model.open(nowMs: 0)
        model.close()
        XCTAssertFalse(model.isOpen)
        XCTAssertNil(model.result, "a closed chart holds no history")
        model.refresh(nowMs: 60_000)
        model.select(range: .hours6, nowMs: 61_000)
        model.refresh(nowMs: 120_000)
        XCTAssertEqual(source.historyRequests.count, 1, "a closed chart asks nothing, even for a new range")
        model.open(nowMs: 130_000)
        XCTAssertEqual(source.historyRequests.count, 2, "opening again asks for the range chosen")
        XCTAssertEqual(source.historyRequests[1].range, 21_600)
    }

    func testSeriesKeepTheOrderAndTheRolesOfTheRow() {
        let specs = RowGraphModel.specs(for: RowSamples.frequency, colorSlot: 3)
        XCTAssertEqual(specs.map(\.key), ["cpu.freq.p", "cpu.freq.e"])
        XCTAssertEqual(specs.map(\.nameKey), ["panel.cpu.cores.performance", "panel.cpu.cores.efficiency"])
        XCTAssertEqual(specs.map(\.colorSlot), [0, 1])
        let net = RowGraphModel.specs(for: RowSamples.network, colorSlot: 3)
        XCTAssertEqual(net.map(\.key), ["net.rx", "net.tx"])
        XCTAssertEqual(net.map(\.nameKey), ["panel.net.number.down", "panel.net.number.up"])
        XCTAssertEqual(net.map(\.colorSlot), [0, 1])
        let plain = RowGraphModel.specs(for: RowSamples.temperature, colorSlot: 4)
        XCTAssertEqual(plain.map(\.colorSlot), [4], "a series without a role takes the panel color")
        XCTAssertEqual(plain.map(\.nameKey), [""])
    }

    func testTheChartKindFollowsTheSeries() {
        XCTAssertEqual(RowGraphModel.chartKind(for: RowSamples.temperature), .stackedBars)
        XCTAssertEqual(RowGraphModel.chartKind(for: RowSamples.network), .mirroredBars)
        XCTAssertEqual(RowGraphModel.chartKind(for: RowSamples.frequency), .lines, "frequencies never stack")
    }

    func testTheAxisFollowsTheUnit() {
        let (percent, _) = make(RowSamples.memory)
        XCTAssertEqual(percent.chartAxisUnit, .percent)
        XCTAssertEqual(percent.chartAxisFloor, 0)
        let (rate, _) = make(RowSamples.network)
        XCTAssertEqual(rate.chartAxisUnit, .other)
        XCTAssertEqual(rate.chartAxisFloor, 10_240)
    }

    func testTheLegendNamesComeFromTheRolesOrTheRowTitle() {
        let texts = PanelTexts(
            strings: PanelStrings(language: .enUS, bundle: Bundle(for: RowGraphModelTests.self)),
            localization: Localization(language: .enUS, bundle: Bundle(for: RowGraphModelTests.self))
        )
        let (frequency, _) = make(RowSamples.frequency)
        XCTAssertEqual(frequency.legendName(at: 0, texts: texts), "Performance cores")
        XCTAssertEqual(frequency.legendName(at: 1, texts: texts), "Efficiency cores")
        let (zone, _) = make(RowSamples.temperature)
        XCTAssertEqual(zone.legendName(at: 0, texts: texts), "Zone")
    }

    func testTheChartAndTheStatsComeFromTheReply() {
        let (model, _) = make(RowSamples.frequency)
        let texts = PanelTexts(
            strings: PanelStrings(language: .enUS, bundle: Bundle(for: RowGraphModelTests.self)),
            localization: Localization(language: .enUS, bundle: Bundle(for: RowGraphModelTests.self)),
            separators: NumberSeparators(decimal: ".", group: ",")
        )
        XCTAssertTrue(model.chartSeries.allSatisfy { $0.samples.isEmpty }, "no data before it opens")
        XCTAssertTrue(model.statsEntries(texts: texts).isEmpty)
        model.open(nowMs: 0)
        XCTAssertEqual(model.chartSeries.count, 2)
        XCTAssertEqual(model.chartSeries[0].samples.count, 60)
        XCTAssertEqual(model.chartSeries.map(\.colorSlot), [0, 1])
        XCTAssertEqual(model.bucketTiming?.stepMs, 60_000)
        let entries = model.statsEntries(texts: texts)
        XCTAssertEqual(entries.map(\.name), ["Performance cores", "Efficiency cores"])
        XCTAssertEqual(entries.map(\.peak), [90, 100])
        XCTAssertEqual(entries.map(\.minimum), [10, 20])
        XCTAssertEqual(entries.map(\.average), [40, 50])
    }

    func testASingleSeriesHasNoNameInItsStats() {
        let (model, _) = make(RowSamples.temperature)
        model.open(nowMs: 0)
        let texts = PanelTexts(
            strings: PanelStrings(language: .enUS, bundle: Bundle(for: RowGraphModelTests.self)),
            localization: Localization(language: .enUS, bundle: Bundle(for: RowGraphModelTests.self))
        )
        XCTAssertEqual(model.statsEntries(texts: texts).map(\.name), [nil])
    }

    func testTheChartNeverShowsAnotherRangesData() {
        let (model, source) = make()
        model.open(nowMs: 0)
        XCTAssertTrue(model.historyIsCurrent)
        source.failHistory = true
        model.select(range: .hours6, nowMs: 100)
        XCTAssertFalse(model.historyIsCurrent)
        XCTAssertTrue(model.chartSeries.allSatisfy { $0.samples.isEmpty })
        XCTAssertNil(model.bucketTiming)
        source.failHistory = false
        model.refresh(nowMs: 10_100)
        XCTAssertTrue(model.historyIsCurrent, "the slow cadence tries again")
    }

    func testAnUnchangedReplyPublishesNothing() {
        let (model, _) = make()
        model.open(nowMs: 0)
        var changes = 0
        let cancellable = model.objectWillChange.sink { changes += 1 }
        model.refresh(nowMs: 10_000)
        XCTAssertEqual(changes, 0, "an identical reply redraws nothing")
        cancellable.cancel()
    }

    func testTheCardAcceptsBothModels() {
        // The compiler checks the conformances; this makes sure the shared helpers give the panel its old text.
        let panelSource = FakePanelSource(details: PanelSamples.details(PanelSamples.cpu))
        let panel = PanelModel(module: "cpu", source: panelSource, memory: PanelRangeMemory())
        panel.activate(nowMs: 0)
        let texts = PanelTexts(
            strings: PanelStrings(language: .enUS, bundle: Bundle(for: RowGraphModelTests.self)),
            localization: Localization(language: .enUS, bundle: Bundle(for: RowGraphModelTests.self)),
            separators: NumberSeparators(decimal: ".", group: ",")
        )
        let footer = panel.footer(texts: texts)
        XCTAssertEqual(footer.count, 1)
        XCTAssertEqual(footer[0].style, .peak)
        XCTAssertTrue(footer[0].items[0].hasPrefix("Period peak: "), footer[0].items[0])
        XCTAssertEqual(panel.legendName(at: 0, texts: texts), "User")
        XCTAssertEqual(panel.valueText(16, texts: texts), "16%")
        panel.selectRange(.hours6)
        XCTAssertEqual(panel.range, .hours6)
    }

    @MainActor
    func testTheCardRendersInThePanelAndTheRowLayouts() throws {
        let bundle = Bundle(for: RowGraphModelTests.self)
        let texts = PanelTexts(
            strings: PanelStrings(language: .enUS, bundle: bundle),
            localization: Localization(language: .enUS, bundle: bundle),
            separators: NumberSeparators(decimal: ".", group: ",")
        )
        let (frequency, _) = make(RowSamples.frequency)
        frequency.open(nowMs: 0)
        let (single, _) = make(RowSamples.temperature)
        single.open(nowMs: 0)
        let rowFrequency = ImageRenderer(content: HistoryCard(model: frequency, texts: texts, layout: .row).padding(RowGraphLayout.padding))
        let rowSingle = ImageRenderer(content: HistoryCard(model: single, texts: texts, layout: .row).padding(RowGraphLayout.padding))
        let panelSource = FakePanelSource(details: PanelSamples.details(PanelSamples.cpu))
        let panel = PanelModel(module: "cpu", source: panelSource, memory: PanelRangeMemory())
        panel.activate(nowMs: 0)
        let panelCard = ImageRenderer(content: HistoryCard(model: panel, texts: texts))
        let widths = try [rowFrequency, rowSingle].map { renderer -> CGFloat in
            try XCTUnwrap(renderer.nsImage).size.width
        }
        XCTAssertEqual(widths, [RowGraphLayout.windowWidth, RowGraphLayout.windowWidth], "the row card fills the 300 pt window")
        let panelImage = try XCTUnwrap(panelCard.nsImage)
        XCTAssertEqual(panelImage.size.width, PanelLayout.width - 2 * PanelLayout.pad, "the panel card keeps its width")
        let singleHeight = try XCTUnwrap(rowSingle.nsImage).size.height
        let multiHeight = try XCTUnwrap(rowFrequency.nsImage).size.height
        XCTAssertGreaterThan(multiHeight, singleHeight, "two series add their name, peak and stats lines")
    }
}

// MARK: - Texts

final class RowGraphStatsTests: XCTestCase {
    private let bundle = Bundle(for: RowGraphStatsTests.self)
    private let en = NumberSeparators(decimal: ".", group: ",")
    private let pt = NumberSeparators(decimal: ",", group: ".")

    private func strings(_ language: AppLanguage) -> PanelStrings {
        PanelStrings(language: language, bundle: bundle)
    }

    private func value(_ number: Float, _ unit: Int, rate: RowRateUnit = .bitsPerSecond, _ separators: NumberSeparators) -> String {
        RowValueFormat.text(number, unit: unit, rate: rate, separators: separators)
    }

    func testValuesReadByTheirUnit() {
        XCTAssertEqual(value(53.4, 1, en), "53%")
        XCTAssertEqual(value(61.6, 4, en), "62\u{00B0}")
        XCTAssertEqual(value(3_200_000_000, 5, en), "3.20 GHz")
        XCTAssertEqual(value(3_200_000_000, 5, pt), "3,20 GHz")
        XCTAssertEqual(value(950_000_000, 5, en), "950 MHz")
        XCTAssertEqual(value(1_513, 7, en), "1,513 rpm")
        XCTAssertEqual(value(1_513, 7, pt), "1.513 rpm")
        XCTAssertEqual(value(45.3, 6, en), "45.3 W")
        XCTAssertEqual(value(45, 6, pt), "45 W")
        XCTAssertEqual(value(60, 8, en), "60 fps")
        XCTAssertEqual(value(12.5, 9, en), "12.5 ms")
        XCTAssertEqual(value(12.5, 9, pt), "12,5 ms")
        XCTAssertEqual(value(7_500, 10, en), "2:05")
        XCTAssertEqual(value(3.5, 0, pt), "3,5")
    }

    func testBytesUseBinaryUnits() {
        XCTAssertEqual(value(512, 2, en), "512 B")
        XCTAssertEqual(value(15_461_881_856, 2, en), "14.4 GiB")
        XCTAssertEqual(value(15_461_881_856, 2, pt), "14,4 GiB")
    }

    func testNetworkRatesFollowTheRateUnit() {
        // 106,250 B/s is 850 kbit/s, and 1,550,000 B/s is 12.4 Mbit/s (ADR 0015, decision 4).
        XCTAssertEqual(value(106_250, 3, en), "850 kbit/s")
        XCTAssertEqual(value(1_550_000, 3, en), "12.4 Mbit/s")
        XCTAssertEqual(value(1_550_000, 3, pt), "12,4 Mbit/s")
        XCTAssertEqual(value(0, 3, en), "0 bit/s")
        XCTAssertEqual(value(124_999, 3, en), "1 Mbit/s", "a number that rounds to 1000 moves up")
        XCTAssertEqual(value(25_600, 3, rate: .automatic, en), "25 KiB/s")
        XCTAssertEqual(value(1_572_864, 3, rate: .automatic, en), "1.5 MiB/s")
        XCTAssertEqual(value(1_572_864, 3, rate: .mibPerSecond, en), "1.5 MiB/s")
        XCTAssertEqual(value(2_560, 3, rate: .kibPerSecond, en), "2.5 KiB/s")
    }

    func testAValueThatIsNotANumberIsADash() {
        for unit in 0...10 { XCTAssertEqual(value(.nan, unit, en), PanelFormat.dash, "unit \(unit)") }
        XCTAssertEqual(value(.infinity, 1, en), PanelFormat.dash)
    }

    func testAnUnknownUnitReadsAsAPlainNumber() {
        XCTAssertEqual(value(2.25, 99, en), "2.3")
    }

    func testTrimmedDropsTheZerosOfTheFraction() {
        XCTAssertEqual(RowValueFormat.trimmed(3, decimals: 1, separators: pt), "3")
        XCTAssertEqual(RowValueFormat.trimmed(3.5, decimals: 2, separators: pt), "3,5")
        XCTAssertEqual(RowValueFormat.trimmed(1_000, decimals: 1, separators: pt), "1.000")
        XCTAssertEqual(RowValueFormat.trimmed(10, decimals: 0, separators: en), "10")
    }

    func testAOneSeriesFooterHasThePeakThenTheMinimumAndTheAverage() {
        let entries = [RowGraphStatsEntry(name: nil, peak: 71, minimum: 5, average: 20.4)]
        let lines = RowGraphStats.footer(entries: entries, unit: 1, rate: .bitsPerSecond, strings: strings(.enUS), separators: en)
        XCTAssertEqual(lines, [
            HistoryFooterLine(style: .peak, items: ["Period peak: 71%"]),
            HistoryFooterLine(style: .stat, items: ["Minimum 5%", "Average 20%"]),
        ])
        let portuguese = RowGraphStats.footer(entries: entries, unit: 1, rate: .bitsPerSecond, strings: strings(.ptBR), separators: pt)
        XCTAssertEqual(portuguese, [
            HistoryFooterLine(style: .peak, items: ["Pico no período: 71%"]),
            HistoryFooterLine(style: .stat, items: ["Mínimo 5%", "Média 20%"]),
        ])
    }

    func testAMultiSeriesFooterNamesEachSeriesByItsRole() {
        let entries = [
            RowGraphStatsEntry(name: "Performance cores", peak: 3_700_000_000, minimum: 1_200_000_000, average: 2_449_999_872),
            RowGraphStatsEntry(name: "Efficiency cores", peak: 2_000_000_000, minimum: 600_000_000, average: 1_100_000_000),
        ]
        let lines = RowGraphStats.footer(entries: entries, unit: 5, rate: .bitsPerSecond, strings: strings(.enUS), separators: en)
        XCTAssertEqual(lines.map(\.style), [.title, .peak, .stat, .title, .peak, .stat])
        XCTAssertEqual(lines[0].items, ["Performance cores"])
        XCTAssertEqual(lines[1].items, ["Period peak: 3.70 GHz"])
        XCTAssertEqual(lines[2].items, ["Minimum 1.20 GHz", "Average 2.45 GHz"])
        XCTAssertEqual(lines[3].items, ["Efficiency cores"])
        XCTAssertEqual(lines[5].items, ["Minimum 600 MHz", "Average 1.10 GHz"])
    }

    func testDownloadAndUploadRolesNameTheNetworkSeries() {
        let texts = PanelTexts(strings: strings(.ptBR), localization: Localization(language: .ptBR, bundle: bundle), separators: pt)
        XCTAssertEqual(texts.strings.string("panel.net.number.down"), "Download")
        XCTAssertEqual(texts.strings.string("panel.net.number.up"), "Upload")
        let entries = [
            RowGraphStatsEntry(name: "Download", peak: 1_550_000, minimum: 0, average: 106_250),
            RowGraphStatsEntry(name: "Upload", peak: 106_250, minimum: 0, average: 12_500),
        ]
        let lines = RowGraphStats.footer(entries: entries, unit: 3, rate: .bitsPerSecond, strings: texts.strings, separators: pt)
        XCTAssertEqual(lines[1].items, ["Pico no período: 12,4 Mbit/s"])
        XCTAssertEqual(lines[2].items, ["Mínimo 0 bit/s", "Média 850 kbit/s"])
        XCTAssertEqual(lines[4].items, ["Pico no período: 850 kbit/s"])
    }

    func testAPeriodWithoutDataShowsDashes() {
        let entries = [RowGraphStatsEntry(name: nil, peak: .nan, minimum: .nan, average: .nan)]
        let lines = RowGraphStats.footer(entries: entries, unit: 4, rate: .bitsPerSecond, strings: strings(.enUS), separators: en)
        XCTAssertEqual(lines[0].items, ["Period peak: \u{2014}"])
        XCTAssertEqual(lines[1].items, ["Minimum \u{2014}", "Average \u{2014}"])
    }

    func testNoHistoryYetIsOneLine() {
        let lines = RowGraphStats.footer(entries: [], unit: 1, rate: .bitsPerSecond, strings: strings(.enUS), separators: en)
        XCTAssertEqual(lines, [HistoryFooterLine(style: .peak, items: ["No data yet"])])
    }

    func testTheSummaryListsThePeakMinimumAndAverage() {
        let one = RowGraphStats.summary(
            title: "Zone", range: .hours6, entries: [RowGraphStatsEntry(name: nil, peak: 71, minimum: 5, average: 20)],
            unit: 4, rate: .bitsPerSecond, strings: strings(.enUS), separators: en
        )
        XCTAssertEqual(one, "Zone, 6 hours chart, peak 71\u{00B0}, minimum 5\u{00B0}, average 20\u{00B0}")
        let two = RowGraphStats.summary(
            title: "Frequency", range: .hour1,
            entries: [
                RowGraphStatsEntry(name: "Performance cores", peak: 3_700_000_000, minimum: 1_200_000_000, average: 2_449_999_872),
                RowGraphStatsEntry(name: "Efficiency cores", peak: 2_000_000_000, minimum: 600_000_000, average: 1_100_000_000),
            ],
            unit: 5, rate: .bitsPerSecond, strings: strings(.enUS), separators: en
        )
        XCTAssertEqual(two, "Frequency, 1 hour chart, peak Performance cores 3.70 GHz, Efficiency cores 2.00 GHz, minimum Performance cores 1.20 GHz, Efficiency cores 600 MHz, average Performance cores 2.45 GHz, Efficiency cores 1.10 GHz")
        let empty = RowGraphStats.summary(title: "Zone", range: .hour1, entries: [], unit: 4, rate: .bitsPerSecond, strings: strings(.enUS), separators: en)
        XCTAssertEqual(empty, "Zone: No data yet")
    }

    func testTheHoverReadoutReadsOnOneLine() {
        XCTAssertEqual(HoverReadoutContent(clock: "15:30", lines: ["16%"]).inline, "15:30: 16%")
        XCTAssertEqual(HoverReadoutContent(clock: "", lines: ["16%"]).inline, "16%")
        XCTAssertEqual(HoverReadoutContent(clock: "15:30", lines: []).inline, "15:30")
        XCTAssertEqual(HoverReadoutContent(clock: "15:30", lines: ["a 1", "b 2"]).inline, "15:30: a 1 \u{00B7} b 2")
    }

    func testTheRowLayoutMatchesTheDesignSizes() {
        XCTAssertEqual(HistoryCardLayout.row.plotWidth, 276)
        XCTAssertEqual(HistoryCardLayout.row.plotHeight, 80)
        XCTAssertEqual(HistoryCardLayout.panel.plotWidth, PanelLayout.textWidth)
        XCTAssertEqual(HistoryCardLayout.panel.plotHeight, ChartMath.plotHeight)
        XCTAssertTrue(HistoryCardLayout.panel.showsTitle && HistoryCardLayout.panel.wrapsInCard)
        XCTAssertFalse(HistoryCardLayout.row.showsTitle || HistoryCardLayout.row.wrapsInCard)
    }
}


// MARK: - The rate unit of a row (T002)

final class RowGraphRateUnitTests: XCTestCase {
    private let en = NumberSeparators(decimal: ".", group: ",")

    private func texts() -> PanelTexts {
        let bundle = Bundle(for: RowGraphRateUnitTests.self)
        return PanelTexts(
            strings: PanelStrings(language: .enUS, bundle: bundle),
            localization: Localization(language: .enUS, bundle: bundle),
            separators: en
        )
    }

    private func indicator(_ id: String, visible: Bool = true, unit: String? = nil) -> IndicatorSetting {
        IndicatorSetting(id: id, visible: visible, styleMacos: nil, warn: nil, crit: nil, alertColor: false, keepHistoryHidden: false, unit: unit, scaleMinC: nil, scaleMaxC: nil)
    }

    /// A model of a unit 3 row with the rate the row chose.
    private func model(rate: RowRateUnit) -> RowGraphModel {
        let history = RowHistory(unit: 3, series: [RowHistorySeries(key: "disk.d1.read", role: nil)])
        let source = FakePanelSource(details: PanelSamples.details(PanelSamples.cpu))
        return RowGraphModel(title: "Row", history: history, range: .hour1, source: source, rate: rate)
    }

    // 1,572,864 B/s is 1.5 MiB/s, and 1,550,000 B/s is 12.4 Mbit/s.
    func testADiskRowReadsInTheAutomaticBinaryRateWhateverTheNetworkUnit() {
        for network in [RowRateUnit.bitsPerSecond, .automatic] {
            let rate = RowGraphRows.rateUnit(module: "disk", networkRate: network)
            XCTAssertEqual(rate, .automatic)
            let disk = model(rate: rate)
            XCTAssertEqual(disk.valueText(1_572_864, texts: texts()), "1.5 MiB/s")
            XCTAssertEqual(disk.valueText(12_582_912, texts: texts()), "12 MiB/s")
            XCTAssertEqual(disk.valueText(0, texts: texts()), "0 B/s")
        }
    }

    func testANetworkRowFollowsTheNetworkUnitForEachUnit() {
        for (unit, expected) in [(nil, "1.5 MiB/s"), ("auto", "1.5 MiB/s"), ("kib", "1.5 MiB/s"), ("mib", "1.5 MiB/s")] as [(String?, String)] {
            let rate = RowRateUnit.forNetwork(indicators: [indicator("net.down", unit: unit), indicator("net.up", unit: unit)])
            XCTAssertEqual(RowGraphRows.rateUnit(module: "net", networkRate: rate), .automatic, "unit \(unit ?? "nil") is the binary rate, like the panel")
            XCTAssertEqual(model(rate: rate).valueText(1_572_864, texts: texts()), expected)
        }
        let bit = RowRateUnit.forNetwork(indicators: [indicator("net.down", unit: "bit"), indicator("net.up", unit: "bit")])
        XCTAssertEqual(RowGraphRows.rateUnit(module: "net", networkRate: bit), .bitsPerSecond)
        XCTAssertEqual(model(rate: bit).valueText(1_550_000, texts: texts()), "12.4 Mbit/s")
    }

    func testTheNetworkUnitIsThatOfTheVisibleDownloadIndicatorElseTheUpload() {
        // As `network_unit` of the core: net.down counts, unless it is hidden and net.up is visible.
        XCTAssertEqual(RowRateUnit.forNetwork(indicators: [indicator("net.down", unit: "bit"), indicator("net.up", unit: "mib")]), .bitsPerSecond)
        XCTAssertEqual(RowRateUnit.forNetwork(indicators: [indicator("net.down", unit: "mib"), indicator("net.up", unit: "bit")]), .automatic)
        XCTAssertEqual(RowRateUnit.forNetwork(indicators: [indicator("net.down", visible: false, unit: "mib"), indicator("net.up", unit: "bit")]), .bitsPerSecond)
        XCTAssertEqual(RowRateUnit.forNetwork(indicators: [indicator("net.down", visible: false, unit: "bit"), indicator("net.up", visible: false, unit: "mib")]), .bitsPerSecond, "neither visible: net.down as stored")
        XCTAssertEqual(RowRateUnit.forNetwork(indicators: []), .automatic, "no indicator is the core's automatic")
    }

    func testTheResolverGivesEachRowItsRate() {
        let diskJSON = """
        {"module":"disk","hero":{"value":63.0,"unit":1,"text":"63%","state":0},"subtitle":[],
         "numbers":[{"key":"read","text":"1,5 MiB/s","history":{"unit":3,"series":[{"key":"disk.d1.read"}]}}],"processes":[]}
        """
        let netJSON = """
        {"module":"net","hero":{"value":0.0,"unit":3,"text":"0 bit/s","state":4},"subtitle":[],
         "numbers":[{"key":"down","text":"12,4 Mbit/s","history":{"unit":3,"series":[{"key":"net.rx","role":3},{"key":"net.tx","role":4}]}}],"processes":[]}
        """
        let disk = RowGraphRows.info(for: "disk.read", module: "disk", details: PanelSamples.details(diskJSON), disk: nil, texts: texts(), panelColorSlot: 0, networkRate: .bitsPerSecond)
        XCTAssertEqual(disk?.rate, .automatic, "a disk row ignores the network unit")
        let bits = RowGraphRows.info(for: "net.down", module: "net", details: PanelSamples.details(netJSON), disk: nil, texts: texts(), panelColorSlot: 0, networkRate: .bitsPerSecond)
        XCTAssertEqual(bits?.rate, .bitsPerSecond)
        let bytes = RowGraphRows.info(for: "net.down", module: "net", details: PanelSamples.details(netJSON), disk: nil, texts: texts(), panelColorSlot: 0, networkRate: .automatic)
        XCTAssertEqual(bytes?.rate, .automatic)
    }

    func testTheFactoryReadsTheNetworkUnitOnlyForTheNetworkPanel() {
        let bundle = Bundle(for: RowGraphRateUnitTests.self)
        let factory = ModulePanelFactory(localization: Localization(language: .enUS, bundle: bundle), bundle: bundle, separators: en)
        let disk = FakePanelSource(details: PanelSamples.details(PanelSamples.disk))
        _ = factory.makeContent(module: "disk", source: disk)
        XCTAssertEqual(disk.networkRateReads, 0, "the settings are not read for another module")
        let net = FakePanelSource(details: PanelSamples.details(PanelSamples.network))
        _ = factory.makeContent(module: "net", source: net)
        XCTAssertEqual(net.networkRateReads, 1, "one cold read when a Network panel opens")
    }
}
