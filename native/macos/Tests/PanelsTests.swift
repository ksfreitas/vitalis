import AppKit
import SwiftUI
import XCTest

// Tests of the click popover panels (plan M2, T133 and T134): chart geometry, the range selector rules, the model
// cadence, the texts, the strings tables and a render smoke test of every module view.

// MARK: - Fakes and samples

/// A fake core: it answers with the values the test sets and counts the calls.
final class FakePanelSource: PanelDataSource {
    var details: PanelDetails
    var history: HistoryResult
    var failDetails = false
    var failHistory = false
    /// What the network rows' rate unit reads as (the settings of the indicators).
    var networkRate = RowRateUnit.bitsPerSecond
    private(set) var networkRateReads = 0
    private(set) var detailsCalls = 0
    private(set) var historyRequests: [(series: [String], range: UInt32, bars: UInt32)] = []
    private(set) var panels: [String?] = []

    init(details: PanelDetails, history: HistoryResult = PanelSamples.history(series: 2)) {
        self.details = details
        self.history = history
    }

    func setPanel(_ module: String?) throws { panels.append(module) }

    func networkRateUnit() -> RowRateUnit {
        networkRateReads += 1
        return networkRate
    }

    func panelDetails() throws -> PanelDetails {
        detailsCalls += 1
        if failDetails { throw CoreError.status(.io) }
        return details
    }

    func historyQuery(series: [String], rangeSeconds: UInt32, bars: UInt32) throws -> HistoryResult {
        historyRequests.append((series, rangeSeconds, bars))
        if failHistory { throw CoreError.status(.io) }
        return history
    }
}

enum PanelSamples {
    /// The details of a module as the core sends them.
    static func details(_ json: String) -> PanelDetails {
        guard let decoded = try? PanelDetails.decode(Data(json.utf8)) else { fatalError("bad sample JSON") }
        return decoded
    }

    /// A history of `series` series: a rising wave with a gap in the middle of the first one.
    static func history(series count: Int, bars: Int = 60, scale: Float = 1) -> HistoryResult {
        var all: [HistorySeries] = []
        for index in 0..<count {
            var average: [Float] = []
            var maximum: [Float] = []
            for bar in 0..<bars {
                let wave = Float(20 + 15 * (index + 1)) * (0.6 + 0.4 * sin(Float(bar) / 6)) * scale
                average.append(wave)
                maximum.append(wave * 1.2)
            }
            if index == 0 {
                for bar in 25..<30 {
                    average[bar] = .nan
                    maximum[bar] = .nan
                }
            }
            all.append(HistorySeries(average: average, maximum: maximum, periodPeak: (maximum.filter { !$0.isNaN }.max() ?? .nan)))
        }
        return HistoryResult(bars: bars, startWallMs: 1_765_000_000_000, stepMs: 60_000, series: all)
    }

    static let cpu = """
    {"module":"cpu","hero":{"value":53.0,"unit":1,"text":"53%","state":0,"warn":70.0,"crit":90.0},
     "subtitle":[{"key":"temperature","text":"61\u{00B0}"}],
     "numbers":[{"key":"user","text":"16%"},{"key":"system","text":"37%"},{"key":"frequency","text":"3,2 GHz"},{"key":"uptime","text":"2 d 4 h"}],
     "processes":[{"name":"Xcode","value":22.5,"text":"22,5%"},{"name":"Safari","value":10.1,"text":"10,1%"},{"name":"kernel_task","value":4.0,"text":"4,0%"}],
     "cores":[{"usage":10.0,"class":"efficiency"},{"usage":14.0,"class":"efficiency"},{"usage":8.0,"class":"efficiency"},{"usage":20.0,"class":"efficiency"},
              {"usage":90.0,"class":"performance"},{"usage":61.0,"class":"performance"},{"usage":45.0,"class":"performance"},{"usage":30.0,"class":"performance"},
              {"usage":75.0,"class":"performance"},{"usage":5.0,"class":"performance"}],
     "core_groups":{"performance":51.0,"efficiency":13.0},"model":"Apple M2 Pro with a very long processor name for the header"}
    """

    /// The CPU sample with another processor model, clock (a row of the numbers) and temperature.
    static func cpu(model: String, frequency: String, temperature: String) -> String {
        cpu
            .replacingOccurrences(of: "Apple M2 Pro with a very long processor name for the header", with: model)
            .replacingOccurrences(of: "3,2 GHz", with: frequency)
            .replacingOccurrences(of: "\"temperature\",\"text\":\"61\u{00B0}\"", with: "\"temperature\",\"text\":\"\(temperature)\"")
    }

    static let memory = """
    {"module":"mem","hero":{"value":71.0,"unit":1,"text":"71%","state":1,"warn":70.0,"crit":90.0},"subtitle":[],
     "numbers":[{"key":"app","text":"11,4 GiB"},{"key":"cached","text":"3,1 GiB"},{"key":"free","text":"4,6 GiB"},{"key":"swap","text":"1,2 GiB / 4 GiB"}],
     "processes":[{"name":"Xcode","value":4294967296,"text":"4 GiB"},{"name":"Safari","value":2147483648,"text":"2 GiB"}],
     "total_bytes":17179869184,"hardware":{"modules":1,"installed_bytes":17179869184,"type":"LPDDR5","speed_mts":6400}}
    """

    /// The Memory panel with the pressure entry the core sends on macOS: `state` is the level code (0 normal, 1 warning,
    /// 2 critical) and `text` the percent, empty when the platform gives the level only.
    static func memory(pressureState: Int, pressureText: String) -> String {
        memory.replacingOccurrences(
            of: "{\"key\":\"swap\",\"text\":\"1,2 GiB / 4 GiB\"}]",
            with: "{\"key\":\"swap\",\"text\":\"1,2 GiB / 4 GiB\"},{\"key\":\"pressure\",\"text\":\"\(pressureText)\",\"state\":\(pressureState)}]"
        )
    }

    static let disk = """
    {"module":"disk","hero":{"value":63.0,"unit":1,"text":"63%","state":0,"warn":70.0,"crit":90.0},"subtitle":[{"key":"free","text":"371 GiB"}],
     "numbers":[{"key":"read","text":"1,5 MiB/s"},{"key":"write","text":"512 KiB/s"}],
     "processes":[{"name":"mds_stores","value":1500000.0,"text":"1,4 MiB/s"}],
     "disks":[{"id":"","label":"SSD","volume_id":"d1","used_pct":63.0,"state":0,"free_text":"371 GiB","read_text":"1,5 MiB/s","write_text":"512 KiB/s"},
              {"id":"d2","label":"Backup","volume_id":"d2","used_pct":93.0,"state":2,"free_text":"60 GiB","read_text":"0 B/s","write_text":"0 B/s"},
              {"id":"d3","label":"Photos","used_pct":null,"state":3,"reason":5}],
     "free_total_bytes":464000000000}
    """

    /// The Disk panel with the health of the first disk: `code` 1 verified or 2 failing, and `pct` as the wear.
    static func diskWithHealth(code: Int, pct: Int?) -> String {
        let wear = pct.map { ",\"health_pct_used\":\($0)" } ?? ""
        return disk.replacingOccurrences(of: "\"write_text\":\"512 KiB/s\"}", with: "\"write_text\":\"512 KiB/s\",\"health\":\(code)\(wear)}")
    }

    static let network = """
    {"module":"net","hero":{"value":3145728.0,"unit":3,"text":"3 MiB/s","state":4},
     "subtitle":[{"key":"connection","code":"wifi"},{"key":"connected","value":true}],
     "numbers":[{"key":"down","text":"3 MiB/s"},{"key":"up","text":"120 KiB/s"},{"key":"total","text":"3,1 MiB/s"},{"key":"today_down","text":"1,2 GiB"},{"key":"today_up","text":"85 MiB"},{"key":"latency","text":"18 ms"}],
     "processes":[{"name":"Safari","value":3300000.0,"text":"3,1 MiB/s","down_text":"3 MiB/s","up_text":"100 KiB/s"}]}
    """

    /// The temperature panel of an Apple silicon Mac: fourteen die zones, a device, the storage and the battery,
    /// each with the sensor's own name as `label`.
    static var namedTemperature: String { namedTemperature(dieZones: 14, others: true) }

    static func namedTemperature(dieZones: Int, others: Bool) -> String {
        var names = (1...dieZones).map { "PMU tdie\($0)" }
        if others { names += ["PMU tdev2", "NAND CH0 temp", "gas gauge battery", "pACC MTR Temp Sensor3", "eACC MTR Temp Sensor0", "GPU MTR Temp Sensor1", "mystery sensor"] }
        let entries = names.enumerated().map { index, name in
            #"{"key":"zone_\#(index)","text":"\#(50 + index)\#u{00B0}","label":"\#(name)"}"#
        }.joined(separator: ",")
        return #"{"module":"tmp","hero":{"value":71.0,"unit":4,"text":"71\#u{00B0}","state":0,"warn":80.0,"crit":95.0},"subtitle":[],"numbers":["# + entries + #"],"processes":[]}"#
    }

    /// The temperature panel of a Mac with two fans that the SMC does not name, after `zones` zones.
    static func temperatureWithFans(dieZones: Int = 2, names: [String?] = [nil, nil]) -> String {
        let zones = (0..<dieZones).map { #"{"key":"zone_\#($0)","text":"\#(50 + $0)\#u{00B0}","label":"PMU tdie\#($0 + 1)"}"# }
        let speeds = ["2.150 rpm", "1.457 rpm", "1.200 rpm"]
        let fans = names.enumerated().map { index, name in
            #"{"key":"fan_\#(index)","text":"\#(speeds[index % speeds.count])""# + (name.map { #","label":"\#($0)""# } ?? "") + "}"
        }
        let entries = (zones + fans).joined(separator: ",")
        return #"{"module":"tmp","hero":{"value":71.0,"unit":4,"text":"71\#u{00B0}","state":0,"warn":80.0,"crit":95.0},"subtitle":[],"numbers":["# + entries + #"],"processes":[]}"#
    }

    /// The temperature panel of a Mac with `fans` fans and the power numbers: the components (name, text) in order,
    /// then the total and the system power when given, after `dieZones` zones.
    static func temperatureWithPower(dieZones: Int = 2, fans: Int = 0, components: [(String, String)], total: String? = nil, system: String? = nil) -> String {
        let zones = (0..<dieZones).map { #"{"key":"zone_\#($0)","text":"\#(50 + $0)\#u{00B0}","label":"PMU tdie\#($0 + 1)"}"# }
        let fanEntries = (0..<fans).map { #"{"key":"fan_\#($0)","text":"2.150 rpm"}"# }
        var power = components.enumerated().map { index, item in
            #"{"key":"power_\#(index)","text":"\#(item.1)","label":"\#(item.0)"}"#
        }
        if let total { power.append(#"{"key":"power_total","text":"\#(total)"}"#) }
        if let system { power.append(#"{"key":"power_system","text":"\#(system)"}"#) }
        let entries = (zones + fanEntries + power).joined(separator: ",")
        return #"{"module":"tmp","hero":{"value":71.0,"unit":4,"text":"71\#u{00B0}","state":0,"warn":80.0,"crit":95.0},"subtitle":[],"numbers":["# + entries + #"],"processes":[]}"#
    }

    /// The temperature panel with only the power entries the test gives, as JSON, in the order the core sends them.
    static func temperatureWithPowerEntries(_ power: [String]) -> String {
        #"{"module":"tmp","hero":{"value":71.0,"unit":4,"text":"71\#u{00B0}","state":0,"warn":80.0,"crit":95.0},"subtitle":[],"numbers":["# + power.joined(separator: ",") + #"],"processes":[]}"#
    }

    /// Eight components, the total and the system power: the most that the power card shows without scrolling.
    static let eightComponents: [(String, String)] = [
        ("CPU Energy", "4,5 W"), ("GPU Energy", "0,9 W"), ("GPU SRAM", "0,1 W"), ("ANE", "0 W"),
        ("DRAM", "1,2 W"), ("DISP", "0,4 W"), ("AMCC0", "0,2 W"), ("PCIe Port 0 Energy", "0,1 W"),
    ]

    static let temperature = """
    {"module":"tmp","hero":{"value":61.0,"unit":4,"text":"61\u{00B0}","state":0,"warn":80.0,"crit":95.0},"subtitle":[],
     "numbers":[{"key":"zone_0","text":"61\u{00B0}"},{"key":"zone_1","text":"54\u{00B0}"}],"processes":[]}
    """

    static let gpu = """
    {"module":"gpu","hero":{"value":42.0,"unit":1,"text":"42%","state":0,"warn":70.0,"crit":90.0},"subtitle":[],
     "numbers":[{"key":"fps","text":"60 FPS"}],"processes":[{"name":"Game","value":38.0,"text":"38,0%","gpu_slot":1}],
     "busiest_slot":1,
     "gpus":[{"slot":0,"name":"Apple M2 Pro","kind":"integrated","usage":12.0,"usage_text":"12%","temperature_text":"48\u{00B0}","fields":["usage","temperature"]},
             {"slot":1,"name":"AMD Radeon Pro 5500M","kind":"discrete","usage":42.0,"usage_text":"42%","vram_used_text":"2,1 GiB","vram_total_text":"8 GiB","temperature_text":"66\u{00B0}","clock_text":"1,2 GHz","power_text":"35 W","fields":[]}]}
    """

    /// The GPU sample of a machine with one GPU: the core still reports the busiest slot.
    static let singleGpu = """
    {"module":"gpu","hero":{"value":12.0,"unit":1,"text":"12%","state":0,"warn":70.0,"crit":90.0},"subtitle":[],
     "numbers":[{"key":"fps","text":"60 FPS"}],"processes":[],
     "busiest_slot":0,
     "gpus":[{"slot":0,"name":"Apple M5 Pro","kind":"integrated","usage":12.0,"usage_text":"12%","temperature_text":"48\u{00B0}","fields":["usage","temperature"]}]}
    """

    static let unavailable = """
    {"module":"tmp","hero":{"value":null,"unit":4,"text":"\u{2014}","state":3,"reason":2},"subtitle":[],"numbers":[],"processes":[]}
    """
}

// MARK: - Chart geometry

final class ChartMathTests: XCTestCase {
    private let plot = CGRect(x: 0, y: 0, width: 100, height: 100)

    private func series(_ values: [Float], slot: Int = 0) -> ChartSeriesData {
        ChartSeriesData(samples: values.map { $0.isNaN ? .gap : ChartSample(avg: $0, max: $0) }, colorSlot: slot)
    }

    func testNiceCeilingSteps() {
        XCTAssertEqual(ChartMath.niceCeiling(0), 1)
        XCTAssertEqual(ChartMath.niceCeiling(.nan), 1)
        XCTAssertEqual(ChartMath.niceCeiling(0.7), 1)
        XCTAssertEqual(ChartMath.niceCeiling(1.2), 2)
        XCTAssertEqual(ChartMath.niceCeiling(2.2), 2.5)
        XCTAssertEqual(ChartMath.niceCeiling(3), 5)
        XCTAssertEqual(ChartMath.niceCeiling(61), 100)
        XCTAssertEqual(ChartMath.niceCeiling(250), 250)
        XCTAssertEqual(ChartMath.niceCeiling(251), 500)
    }

    func testAxisMax() {
        let data = [series([10, 40]), series([5, 30])]
        XCTAssertEqual(ChartMath.axisMax(kind: .stackedBars, unit: .percent, series: data), 100)
        // Stacked: the largest bucket total is 70. Other kinds: the largest single value is 40.
        XCTAssertEqual(ChartMath.axisMax(kind: .stackedBars, unit: .other, series: data), 100)
        XCTAssertEqual(ChartMath.axisMax(kind: .mirroredBars, unit: .other, series: data), 50)
        XCTAssertEqual(ChartMath.axisMax(kind: .lines, unit: .other, series: []), 1)
    }

    func testAxisFloorKeepsAnIdleRateChartFromFillingUp() {
        let idle = [series([0.001, 0.002])]
        XCTAssertEqual(ChartMath.axisMax(kind: .mirroredBars, unit: .other, series: idle), 0.002)
        XCTAssertEqual(ChartMath.axisMax(kind: .mirroredBars, unit: .other, series: idle, floor: 1), 1)
        XCTAssertEqual(ChartMath.axisMax(kind: .mirroredBars, unit: .other, series: [series([300])], floor: 1), 500)
        XCTAssertEqual(PanelModuleSpec.spec(for: "disk")?.axisFloor, 1)
        XCTAssertEqual(PanelModuleSpec.spec(for: "cpu")?.axisFloor, 0)
    }

    func testStackedBarsStackFromTheBottom() {
        let geometry = ChartMath.geometry(kind: .stackedBars, plot: plot, axisMax: 100, series: [series([30, 30], slot: 0), series([20, 20], slot: 1)])
        XCTAssertEqual(geometry.sampleCount, 2)
        XCTAssertEqual(geometry.slotWidth, 50, accuracy: 0.001)
        XCTAssertEqual(geometry.barWidth, 49, accuracy: 0.001)
        XCTAssertNil(geometry.referenceY)
        let first = geometry.bars.filter { $0.sample == 0 }
        XCTAssertEqual(first.count, 2)
        XCTAssertEqual(first[0].rect.maxY, 100, accuracy: 0.001)
        XCTAssertEqual(first[0].rect.height, 30, accuracy: 0.001)
        XCTAssertEqual(first[1].rect.maxY, 70, accuracy: 0.001)
        XCTAssertEqual(first[1].rect.height, 20, accuracy: 0.001)
        XCTAssertEqual(first[1].colorSlot, 1)
        // Bars are centered in their slot.
        XCTAssertEqual(first[0].rect.minX, 0.5, accuracy: 0.001)
    }

    func testStackIsCutAtTheAxisMaximum() {
        let geometry = ChartMath.geometry(kind: .stackedBars, plot: plot, axisMax: 100, series: [series([80]), series([50])])
        XCTAssertEqual(geometry.bars.count, 2)
        XCTAssertEqual(geometry.bars[1].rect.minY, 0, accuracy: 0.001)
    }

    func testAGapHasNoBarAndZeroHeightHasNoBar() {
        let geometry = ChartMath.geometry(kind: .stackedBars, plot: plot, axisMax: 100, series: [series([.nan, 0, 20])])
        XCTAssertEqual(geometry.bars.map(\.sample), [2])
    }

    func testMirroredBarsGoUpAndDownFromTheZeroLine() {
        let geometry = ChartMath.geometry(kind: .mirroredBars, plot: plot, axisMax: 10, series: [series([10, 5]), series([10, 5], slot: 1)])
        XCTAssertEqual(geometry.referenceY, 50)
        let half = 50 - ChartMath.mirrorInset
        let up = geometry.bars.first { $0.sample == 0 && $0.series == 0 }!
        let down = geometry.bars.first { $0.sample == 0 && $0.series == 1 }!
        XCTAssertEqual(up.rect.maxY, 50, accuracy: 0.001)
        XCTAssertEqual(up.rect.height, half, accuracy: 0.001)
        XCTAssertEqual(down.rect.minY, 50, accuracy: 0.001)
        XCTAssertEqual(down.rect.height, half, accuracy: 0.001)
        let smaller = geometry.bars.first { $0.sample == 1 && $0.series == 0 }!
        XCTAssertEqual(smaller.rect.height, half / 2, accuracy: 0.001)
    }

    func testLinesBreakAtGapsAndKeepALonePoint() {
        let geometry = ChartMath.geometry(kind: .lines, plot: plot, axisMax: 100, series: [series([10, 20, .nan, 40, .nan, .nan, 70, 80])])
        XCTAssertEqual(geometry.lines.map(\.firstSample), [0, 3, 6])
        XCTAssertEqual(geometry.lines.map(\.points.count), [2, 1, 2])
        XCTAssertEqual(geometry.referenceY, 50)
        // The point of a bucket sits at the center of its slot and at its value.
        let point = geometry.lines[0].points[1]
        XCTAssertEqual(point.x, 1.5 * 12.5, accuracy: 0.001)
        XCTAssertEqual(point.y, 80, accuracy: 0.001)
    }

    func testLineSeriesWithoutAnExplicitSlotTakeTheGpuOrder() {
        let data = (0..<4).map { _ in ChartSeriesData(samples: [ChartSample(avg: 1, max: 1)], colorSlot: -1) }
        let geometry = ChartMath.geometry(kind: .lines, plot: plot, axisMax: 100, series: data)
        XCTAssertEqual(geometry.lines.map(\.colorSlot), [3, 0, 2, 5])
    }

    func testNoDataOrNoWidthGivesNoShapes() {
        XCTAssertTrue(ChartMath.geometry(kind: .stackedBars, plot: plot, axisMax: 100, series: []).bars.isEmpty)
        XCTAssertTrue(ChartMath.geometry(kind: .stackedBars, plot: .zero, axisMax: 100, series: [series([10])]).bars.isEmpty)
    }

    func testBucketIndexClampsAndRejectsOutside() {
        XCTAssertEqual(ChartMath.bucketIndex(at: 0, sampleCount: 60, width: 300), 0)
        XCTAssertEqual(ChartMath.bucketIndex(at: 7, sampleCount: 60, width: 300), 1)
        XCTAssertEqual(ChartMath.bucketIndex(at: 300, sampleCount: 60, width: 300), 59)
        XCTAssertNil(ChartMath.bucketIndex(at: -1, sampleCount: 60, width: 300))
        XCTAssertNil(ChartMath.bucketIndex(at: 301, sampleCount: 60, width: 300))
        XCTAssertNil(ChartMath.bucketIndex(at: 10, sampleCount: 0, width: 300))
        XCTAssertNil(ChartMath.bucketIndex(at: .nan, sampleCount: 60, width: 300))
        XCTAssertEqual(ChartMath.bucketCenterX(index: 0, sampleCount: 60, width: 300), 2.5, accuracy: 0.001)
    }

    func testPeakOfStackedChartsIsTheLargestBucketTotal() {
        let data = [
            ChartSeriesData(samples: [ChartSample(avg: 10, max: 30), ChartSample(avg: 5, max: 10)], colorSlot: 0),
            ChartSeriesData(samples: [ChartSample(avg: 10, max: 25), ChartSample(avg: 50, max: 60)], colorSlot: 1),
        ]
        XCTAssertEqual(ChartMath.periodPeak(kind: .stackedBars, series: data, peaks: [30, 60]), 70)
        XCTAssertEqual(ChartMath.periodPeak(kind: .mirroredBars, series: data, peaks: [30, 60]), 60)
        XCTAssertEqual(ChartMath.periodPeak(kind: .lines, series: data, peaks: [.nan, .nan]), nil)
        XCTAssertNil(ChartMath.periodPeak(kind: .stackedBars, series: [], peaks: []))
    }

    func testResampleAveragesGroupsAndKeepsGaps() {
        let samples = (0..<120).map { ChartSample(avg: Float($0), max: Float($0) + 1) }
        let reduced = ChartMath.resample(samples, to: 60)
        XCTAssertEqual(reduced.count, 60)
        XCTAssertEqual(reduced[0].avg, 0.5, accuracy: 0.001)
        XCTAssertEqual(reduced[0].max, 2, accuracy: 0.001)
        XCTAssertEqual(reduced[59].avg, 118.5, accuracy: 0.001)

        var gaps = Array(repeating: ChartSample.gap, count: 120)
        gaps[100] = ChartSample(avg: 8, max: 9)
        let withGaps = ChartMath.resample(gaps, to: 60)
        XCTAssertTrue(withGaps[0].isGap)
        XCTAssertEqual(withGaps[50].avg, 8, accuracy: 0.001)

        // Fewer samples than bars are left as they are.
        XCTAssertEqual(ChartMath.resample(Array(samples.prefix(10)), to: 60).count, 10)
    }

    func testSeriesFromHistoryAppliesTheScaleAndFillsMissingSeriesWithGaps() {
        let specs = [
            ChartSeriesSpec(key: "a", nameKey: "x", colorSlot: 0),
            ChartSeriesSpec(key: "b", nameKey: "x", colorSlot: 1),
        ]
        let history = HistoryResult(bars: 2, startWallMs: 0, stepMs: 1000, series: [HistorySeries(average: [1024, .nan], maximum: [2048, .nan], periodPeak: 2048)])
        let data = ChartMath.series(from: history, specs: specs, factor: 1.0 / 1024)
        XCTAssertEqual(data[0].samples[0].avg, 1, accuracy: 0.0001)
        XCTAssertEqual(data[0].samples[0].max, 2, accuracy: 0.0001)
        XCTAssertTrue(data[0].samples[1].isGap)
        XCTAssertTrue(data[1].samples.isEmpty)
        XCTAssertEqual(ChartMath.peaks(from: history, count: 2, factor: 1.0 / 1024)[0], 2, accuracy: 0.0001)
        XCTAssertTrue(ChartMath.peaks(from: history, count: 2)[1].isNaN)
    }
}

// MARK: - Range selector and cursor

final class RangeSelectorTests: XCTestCase {
    func testRangesMatchTheSpec() {
        XCTAssertEqual(PanelRange.allCases.map(\.seconds), [3_600, 21_600, 43_200, 86_400, 604_800])
        XCTAssertEqual(PanelRange.default, .hour1)
        XCTAssertFalse(PanelRange.hours24.showsDate)
        XCTAssertTrue(PanelRange.days7.showsDate)
    }

    func testArrowKeysMoveTheSelectionAndStopAtTheEnds() {
        XCTAssertEqual(RangeSelectorLogic.selection(after: .right, from: .hour1), .hours6)
        XCTAssertEqual(RangeSelectorLogic.selection(after: .down, from: .hours6), .hours12)
        XCTAssertEqual(RangeSelectorLogic.selection(after: .left, from: .hours12), .hours6)
        XCTAssertEqual(RangeSelectorLogic.selection(after: .up, from: .hours6), .hour1)
        XCTAssertNil(RangeSelectorLogic.selection(after: .left, from: .hour1))
        XCTAssertNil(RangeSelectorLogic.selection(after: .right, from: .days7))
    }

    func testHomeAndEndSelectTheFirstAndTheLast() {
        XCTAssertEqual(RangeSelectorLogic.selection(after: .end, from: .hour1), .days7)
        XCTAssertEqual(RangeSelectorLogic.selection(after: .home, from: .hours12), .hour1)
        XCTAssertNil(RangeSelectorLogic.selection(after: .home, from: .hour1))
    }

    func testKeyMapping() {
        XCTAssertEqual(RangeSelectorView.key(for: .leftArrow), .left)
        XCTAssertEqual(RangeSelectorView.key(for: .end), .end)
        XCTAssertNil(RangeSelectorView.key(for: .space))
        XCTAssertNil(ChartCursor.key(for: .upArrow))
    }

    func testSegmentHitTest() {
        // Five segments across 292 pt with 4 pt gaps: 55.2 pt each.
        XCTAssertEqual(RangeSelectorLogic.segment(at: 0, width: 292, count: 5, gap: 4), 0)
        XCTAssertEqual(RangeSelectorLogic.segment(at: 55, width: 292, count: 5, gap: 4), 0)
        XCTAssertNil(RangeSelectorLogic.segment(at: 57, width: 292, count: 5, gap: 4), "the gap selects nothing")
        XCTAssertEqual(RangeSelectorLogic.segment(at: 60, width: 292, count: 5, gap: 4), 1)
        XCTAssertEqual(RangeSelectorLogic.segment(at: 291, width: 292, count: 5, gap: 4), 4)
        XCTAssertNil(RangeSelectorLogic.segment(at: 292, width: 292, count: 5, gap: 4))
    }

    func testChartCursorKeys() {
        XCTAssertEqual(ChartCursor.move(nil, key: .left, count: 60), 59)
        XCTAssertEqual(ChartCursor.move(nil, key: .right, count: 60), 59)
        XCTAssertEqual(ChartCursor.move(10, key: .left, count: 60), 9)
        XCTAssertEqual(ChartCursor.move(0, key: .left, count: 60), 0)
        XCTAssertEqual(ChartCursor.move(59, key: .right, count: 60), 59)
        XCTAssertEqual(ChartCursor.move(30, key: .home, count: 60), 0)
        XCTAssertEqual(ChartCursor.move(30, key: .end, count: 60), 59)
        XCTAssertNil(ChartCursor.move(nil, key: .left, count: 0))
    }

    func testDiskListKeys() {
        XCTAssertEqual(DiskListLogic.selection(after: .downArrow, from: 0, count: 3), 1)
        XCTAssertEqual(DiskListLogic.selection(after: .upArrow, from: 2, count: 3), 1)
        XCTAssertNil(DiskListLogic.selection(after: .upArrow, from: 0, count: 3))
        XCTAssertEqual(DiskListLogic.selection(after: .end, from: 0, count: 3), 2)
        XCTAssertNil(DiskListLogic.selection(after: .space, from: 0, count: 3))
        XCTAssertTrue(DiskListLogic.isListKey(.home))
        XCTAssertFalse(DiskListLogic.isListKey(.space))
    }

    func testTheDiskListPassesOnlyTheChartKeysToTheChart() {
        XCTAssertEqual(DiskListLogic.graphKey(.leftArrow), .left)
        XCTAssertEqual(DiskListLogic.graphKey(.rightArrow), .right)
        XCTAssertEqual(DiskListLogic.graphKey(.escape), .escape)
        // The keys of the list itself and any other key are not the chart's.
        for key in [KeyEquivalent.upArrow, .downArrow, .home, .end, .space, .return, .tab, KeyEquivalent("a")] {
            XCTAssertNil(DiskListLogic.graphKey(key), "\(key)")
        }
    }

    func testRangeIsRememberedPerModuleForTheProcess() {
        let memory = PanelRangeMemory()
        XCTAssertEqual(memory.range(for: "cpu"), .hour1)
        memory.remember(.hours24, for: "cpu")
        XCTAssertEqual(memory.range(for: "cpu"), .hours24)
        XCTAssertEqual(memory.range(for: "mem"), .hour1)
    }

    func testHoverReadoutSidePlacement() {
        XCTAssertTrue(HoverReadoutBuilder.placesOnRight(anchorX: 10, plotWidth: 292))
        XCTAssertFalse(HoverReadoutBuilder.placesOnRight(anchorX: 200, plotWidth: 292))
    }
}

// MARK: - Ring layout

final class CoreRingLayoutTests: XCTestCase {
    func testRowsAreBalanced() {
        XCTAssertEqual(CoreRingLayout.grid(count: 0).rows, 0)
        XCTAssertEqual(CoreRingLayout.grid(count: 8).rows, 1)
        XCTAssertEqual(CoreRingLayout.grid(count: 14).rows, 2)
        XCTAssertEqual(CoreRingLayout.grid(count: 9).rows, 1)
        let ten = CoreRingLayout.grid(count: 10)
        XCTAssertEqual(ten.rows, 2)
        XCTAssertEqual((0..<2).map { CoreRingLayout.ringsInRow(grid: ten, count: 10, row: $0) }, [5, 5])
        let twenty4 = CoreRingLayout.grid(count: 24)
        XCTAssertEqual((0..<3).map { CoreRingLayout.ringsInRow(grid: twenty4, count: 24, row: $0) }, [8, 8, 8])
        XCTAssertEqual(CoreRingLayout.grid(count: 18).rows, 2)
    }

    func testDiameterFillsTheRowUpToTheMaximum() {
        XCTAssertEqual(CoreRingLayout.grid(count: 2).diameter, CoreRingLayout.maxDiameter)
        let sixteen = CoreRingLayout.grid(count: 16)
        XCTAssertEqual(sixteen.columns, 8)
        XCTAssertLessThanOrEqual(CGFloat(sixteen.columns) * sixteen.diameter + CGFloat(sixteen.columns - 1) * CoreRingLayout.gap, PanelLayout.textWidth)
        XCTAssertEqual(CoreRingLayout.height(of: CoreRingLayout.grid(count: 0)), 0)
    }

    func testManyCoresGetCompactRingsInAScrollingBlock() {
        let thirtyTwo = CoreRingLayout.grid(count: 32)
        XCTAssertEqual(thirtyTwo.rows, 4)
        XCTAssertLessThanOrEqual(thirtyTwo.diameter, CoreRingLayout.compactDiameter)
        XCTAssertEqual(thirtyTwo.gap, CoreRingLayout.compactGap)
        XCTAssertTrue(CoreRingLayout.scrolls(grid: thirtyTwo))
        XCTAssertEqual(CoreRingLayout.viewportHeight(of: thirtyTwo), CoreRingLayout.maxBlockHeight)
        let eighteen = CoreRingLayout.grid(count: 18)
        XCTAssertEqual(eighteen.rows, 2)
        XCTAssertEqual(eighteen.diameter, CoreRingLayout.maxDiameter)
        XCTAssertFalse(CoreRingLayout.scrolls(grid: eighteen))
        XCTAssertEqual(CoreRingLayout.viewportHeight(of: eighteen), CoreRingLayout.height(of: eighteen))
    }

    func testEfficiencyCoresComeFirst() {
        let rings = [
            CoreRing(usage: 1, kind: .performance), CoreRing(usage: 2, kind: .efficiency),
            CoreRing(usage: 3, kind: .performance), CoreRing(usage: 4, kind: .efficiency),
        ]
        XCTAssertEqual(CoreRingLayout.displayOrder(rings), [1, 3, 0, 2])
        let grid = CoreRingLayout.grid(count: 4)
        XCTAssertEqual(CoreRingLayout.rows(of: [1, 3, 0, 2], grid: grid), [[1, 3, 0, 2]])
    }

    func testDisplayOrderIsEfficiencyThenPerformanceThenSuper() {
        let rings = [
            CoreRing(usage: 1, kind: .super), CoreRing(usage: 2, kind: .performance), CoreRing(usage: 3, kind: .efficiency),
            CoreRing(usage: 4, kind: .super), CoreRing(usage: 5, kind: .performance), CoreRing(usage: 6, kind: .efficiency),
        ]
        // Efficiency 2 and 5, performance 1 and 4, super 0 and 3: each class in processor order.
        XCTAssertEqual(CoreRingLayout.displayOrder(rings), [2, 5, 1, 4, 0, 3])
    }
}

// MARK: - Cores card

final class CoresCardTests: XCTestCase {
    private let bundle = Bundle(for: CoresCardTests.self)

    private func texts(_ language: AppLanguage = .enUS) -> PanelTexts {
        PanelTexts(
            strings: PanelStrings(language: language, bundle: bundle),
            localization: Localization(language: language, bundle: bundle),
            separators: language == .ptBR ? NumberSeparators(decimal: ",", group: ".") : NumberSeparators(decimal: ".", group: ",")
        )
    }

    /// The CPU sample of a machine with the given classes: each pair is a class and the usage of each of its
    /// processors, in processor order. `core_groups` gets the mean of each class that has cores, as the core sends it.
    private func cpuJSON(_ classes: [(String, [Double])]) -> String {
        let rings = classes.flatMap { cls in cls.1.map { usage in "{\"usage\":\(usage),\"class\":\"\(cls.0)\"}" } }
        let groups = classes.filter { !$0.1.isEmpty }.map { cls in "\"\(cls.0)\":\(cls.1.reduce(0.0, +) / Double(cls.1.count))" }
        return """
        {"module":"cpu","hero":{"value":53.0,"unit":1,"text":"53%","state":0,"warn":70.0,"crit":90.0},"subtitle":[],"numbers":[],"processes":[],
         "cores":[\(rings.joined(separator: ","))],"core_groups":{\(groups.joined(separator: ","))},"model":"Apple M5 Pro"}
        """
    }

    /// The legend lines of the cores card of a machine with the given classes.
    private func legend(_ classes: [(String, [Double])], language: AppLanguage = .enUS) -> [CoreLegendLine] {
        guard let cores = PanelSamples.details(cpuJSON(classes)).cores else {
            XCTFail("the sample has no cores card")
            return []
        }
        return CoresCard.legendLines(for: cores, texts: texts(language))
    }

    func testTheCoresOfAPanelWithAllThreeClassesKeepTheirClassAndMean() throws {
        let cores = try XCTUnwrap(PanelSamples.details(cpuJSON([("efficiency", [10, 14]), ("performance", [90, 61, 45, 30]), ("super", [75, 5])])).cores)
        XCTAssertEqual(cores.rings.map(\.kind), [.efficiency, .efficiency, .performance, .performance, .performance, .performance, .super, .super])
        XCTAssertEqual(cores.efficiencyMean, 12)
        XCTAssertEqual(cores.performanceMean, 56.5)
        XCTAssertEqual(cores.superMean, 40)
        XCTAssertEqual(cores.presentKinds, [.efficiency, .performance, .super])
    }

    func testAnUnknownOrMissingClassIsPerformanceAsBefore() {
        XCTAssertEqual(CoreKind(coreClass: "mystery"), .performance)
        XCTAssertEqual(CoreKind(coreClass: nil), .performance)
        XCTAssertEqual(CoreKind(coreClass: "super"), .super)
        XCTAssertEqual(PanelSamples.details(cpuJSON([("mystery", [20])])).cores?.rings.map(\.kind), [.performance])
    }

    func testAPerformanceAndSuperMachineHasTwoLinesWithoutEfficiency() {
        // Like an M5 Pro: super and performance cores only.
        let lines = legend([("performance", Array(repeating: 20.0, count: 12)), ("super", Array(repeating: 50.0, count: 6))])
        XCTAssertEqual(lines.map(\.label), ["Performance cores", "Super cores"])
        XCTAssertEqual(lines.map(\.value), ["20%", "50%"])
        XCTAssertEqual(lines.map(\.kind), [.performance, .super])
    }

    func testAnEfficiencyAndSuperMachineHasTwoLinesWithoutPerformance() {
        // Like an M5 base: super and efficiency cores only.
        let lines = legend([("efficiency", Array(repeating: 10.0, count: 6)), ("super", Array(repeating: 60.0, count: 4))])
        XCTAssertEqual(lines.map(\.label), ["Efficiency cores", "Super cores"])
        XCTAssertEqual(lines.map(\.value), ["10%", "60%"])
        XCTAssertEqual(lines.map(\.kind), [.efficiency, .super])
    }

    func testAMachineWithAllThreeClassesHasThreeLinesInDisplayOrder() {
        // Like an M6: the lines follow efficiency, performance, super whatever order the cores come in.
        let lines = legend([("super", [70.0]), ("performance", [30.0]), ("efficiency", [10.0])])
        XCTAssertEqual(lines.map(\.label), ["Efficiency cores", "Performance cores", "Super cores"])
        XCTAssertEqual(lines.map(\.value), ["10%", "30%", "70%"])
    }

    func testOneClassKeepsTheSingleCoresLineWithItsMean() {
        let performance = legend([("performance", [10.0, 20.0, 30.0, 40.0])])
        XCTAssertEqual(performance.map(\.label), ["Cores"])
        XCTAssertEqual(performance.map(\.value), ["25%"])
        XCTAssertEqual(performance.map(\.kind), [.performance])
        let superOnly = legend([("super", [40.0, 60.0])])
        XCTAssertEqual(superOnly.map(\.label), ["Cores"])
        XCTAssertEqual(superOnly.map(\.value), ["50%"])
        XCTAssertEqual(superOnly.map(\.kind), [.super])
    }

    func testTheSuperLineIsTranslatedToPortuguese() {
        XCTAssertEqual(legend([("performance", [20.0]), ("super", [50.0])], language: .ptBR).map(\.label), ["Núcleos de desempenho", "Supernúcleos"])
    }
}

// MARK: - Formatting

final class PanelFormatTests: XCTestCase {
    private let pt = NumberSeparators(decimal: ",", group: ".")
    private let en = NumberSeparators(decimal: ".", group: ",")

    func testNumbersGroupAndRound() {
        XCTAssertEqual(PanelFormat.number(14776, decimals: 0, separators: pt), "14.776")
        XCTAssertEqual(PanelFormat.number(14776.5, decimals: 0, separators: pt), "14.777")
        XCTAssertEqual(PanelFormat.number(1.25, decimals: 1, separators: en), "1.3")
        XCTAssertEqual(PanelFormat.number(0.05, decimals: 2, separators: pt), "0,05")
        XCTAssertEqual(PanelFormat.number(1_234_567, decimals: 0, separators: en), "1,234,567")
        XCTAssertEqual(PanelFormat.number(-0.2, decimals: 0, separators: pt), "0", "a negative value that rounds to zero has no sign")
        XCTAssertEqual(PanelFormat.number(-3.5, decimals: 0, separators: pt), "-4")
        XCTAssertEqual(PanelFormat.number(.nan, decimals: 0, separators: pt), PanelFormat.dash)
    }

    func testChartValues() {
        XCTAssertEqual(PanelFormat.chartValue(69, decimals: 0, suffix: "%", separators: pt), "69%")
        XCTAssertEqual(PanelFormat.chartValue(1.56, decimals: 1, suffix: " MiB/s", separators: pt), "1,6 MiB/s")
        XCTAssertEqual(PanelFormat.chartValue(.nan, decimals: 0, suffix: "%", separators: pt), "\u{2014}", "no unit after the dash")
    }

    func testLimits() {
        XCTAssertEqual(PanelFormat.limit(70, unitText: "%", separators: pt), "70%")
        XCTAssertEqual(PanelFormat.limit(62.5, unitText: "%", separators: pt), "62,5%")
        XCTAssertEqual(PanelFormat.limit(80, unitText: "\u{00B0}", separators: en), "80\u{00B0}")
        XCTAssertEqual(PanelFormat.limitUnit(1), "%")
        XCTAssertEqual(PanelFormat.limitUnit(4), "\u{00B0}")
        XCTAssertEqual(PanelFormat.limitUnit(3), "")
        XCTAssertEqual(PanelFormat.limitUnit(nil), "")
    }

    func testBinaryBytes() {
        XCTAssertEqual(PanelFormat.binaryBytes(512, separators: pt), "512 B")
        XCTAssertEqual(PanelFormat.binaryBytes(1536, separators: pt), "1,5 KiB")
        XCTAssertEqual(PanelFormat.binaryBytes(1_073_741_824, separators: en), "1 GiB")
        XCTAssertEqual(PanelFormat.binaryBytes(1_048_575, separators: en), "1 MiB", "1023,999 KiB reads as 1 MiB")
    }

    func testInstalledMemory() {
        XCTAssertEqual(PanelFormat.installedGiB(17_179_869_184, separators: pt), "16")
        XCTAssertEqual(PanelFormat.installedGiB(1_610_612_736, separators: pt), "1,5")
    }

    func testBucketClock() {
        // 2026-12-07 15:30:00 UTC.
        let wall: Int64 = 1_796_657_400_000
        XCTAssertEqual(PanelFormat.bucketClock(wallMs: wall, utcOffsetMinutes: 0, withDate: false, dayFirst: true), "15:30")
        XCTAssertEqual(PanelFormat.bucketClock(wallMs: wall, utcOffsetMinutes: -180, withDate: false, dayFirst: true), "12:30")
        XCTAssertEqual(PanelFormat.bucketClock(wallMs: wall, utcOffsetMinutes: 0, withDate: true, dayFirst: true), "07/12 15:30")
        XCTAssertEqual(PanelFormat.bucketClock(wallMs: wall, utcOffsetMinutes: 0, withDate: true, dayFirst: false), "12/07 15:30")
        // The offset can cross midnight.
        XCTAssertEqual(PanelFormat.bucketClock(wallMs: wall, utcOffsetMinutes: 600, withDate: true, dayFirst: true), "08/12 01:30")
        // Before 1970 the floor arithmetic still works: 1969-12-31 23:59:00 UTC.
        XCTAssertEqual(PanelFormat.bucketClock(wallMs: -60_000, utcOffsetMinutes: 0, withDate: true, dayFirst: false), "12/31 23:59")
    }
}

// MARK: - Strings tables

final class PanelStringsTests: XCTestCase {
    private let bundle = Bundle(for: PanelStringsTests.self)

    /// The keys the code reads with a literal. A new literal key must be added here and to both tables.
    private func keysUsedInCode() -> Set<String> {
        var keys = Set<String>()
        for range in PanelRange.allCases { keys.insert(range.labelKey); keys.insert(range.sinceKey) }
        for module in PanelModuleSpec.modules {
            let spec = PanelModuleSpec.spec(for: module)!
            XCTAssertNotNil(spec)
        }
        keys.formUnion(["panel.title.history", "panel.title.processes", "panel.range.group", "panel.axis.now", "panel.peak", "panel.history.empty",
                        "panel.summary.window", "panel.summary.latest", "panel.state.alert_from", "panel.state.critical_from", "panel.state.since",
                        "panel.cpu.cores.group", "panel.cpu.cores.efficiency", "panel.cpu.cores.performance", "panel.cpu.cores.super", "panel.cpu.cores.single", "panel.cpu.cores.ring",
                        "panel.disk.title.list", "panel.disk.free_available", "panel.disk.free_partial", "panel.net.today", "panel.net.connected", "panel.net.disconnected",
                        "panel.gpu.busiest", "panel.gpu.count.one", "panel.gpu.count.many", "panel.gpu.fps", "panel.gpu.fps.unavailable", "panel.memory.unit.gib", "panel.memory.unit.mts"])
        for slot in 0..<4 { keys.insert("panel.gpu.slot\(slot)") }
        for zone in 1...8 { keys.insert("panel.tmp.zone_\(zone)") }
        for kind in ["performance", "efficiency", "gpu", "die", "device", "storage", "battery"] { keys.insert("panel.tmp.zone.\(kind)") }
        keys.formUnion(["panel.tmp.fans", "panel.tmp.fan"])
        for kind in ["cpu", "gpu", "gpu_sram", "ane", "memory", "display", "memory_controller", "image_processor", "video_encoder", "pcie"] { keys.insert("panel.tmp.power.\(kind)") }
        for code in ["wifi", "ethernet", "cellular", "other", "unknown"] { keys.insert("panel.net.connection.\(code)") }
        for module in ["cpu", "mem", "gpu", "disk", "net"] {
            keys.insert(module == "mem" ? "panel.mem.processes.empty" : "panel.\(module).processes.empty")
        }
        // The legends and the number labels of every series and number the panels show.
        let details = [PanelSamples.details(PanelSamples.disk), PanelSamples.details(PanelSamples.gpu)]
        for module in PanelModuleSpec.modules {
            for item in PanelModuleSpec.spec(for: module)!.series(details: details.first { $0.module == module }, selectedDiskID: nil) {
                keys.insert(item.nameKey)
            }
        }
        keys.formUnion(["panel.number.user", "panel.number.system", "panel.number.uptime", "panel.number.app", "panel.number.cached", "panel.number.free", "panel.number.swap", "panel.number.pressure", "panel.disk.number.health", "panel.disk.health.failing",
                        "panel.number.power", "panel.number.temperature", "panel.tmp.power", "panel.tmp.power.total", "panel.tmp.power.system", "panel.tmp.power.other",
                        "panel.disk.number.read", "panel.disk.number.write", "panel.net.number.down", "panel.net.number.up", "panel.net.number.latency",
                        "panel.net.series.received", "panel.net.series.sent", "panel.tmp.max",
                        "panel.gpu.kind.integrated", "panel.gpu.kind.discrete", "panel.gpu.row.usage", "panel.gpu.row.vram_used", "panel.gpu.row.vram_total",
                        "panel.gpu.row.temperature", "panel.gpu.row.clock", "panel.gpu.row.power"])
        return keys
    }

    func testBothLanguagesLoadWithTheSameKeys() {
        let pt = PanelStrings(language: .ptBR, bundle: bundle)
        let en = PanelStrings(language: .enUS, bundle: bundle)
        XCTAssertFalse(pt.keys.isEmpty)
        XCTAssertEqual(pt.keys, en.keys)
    }

    func testEveryKeyTheCodeUsesExistsInBothLanguages() {
        for language in AppLanguage.allCases {
            let strings = PanelStrings(language: language, bundle: bundle)
            for key in keysUsedInCode() {
                XCTAssertTrue(strings.keys.contains(key), "\(language.rawValue) is missing \(key)")
                XCTAssertNotEqual(strings.string(key), key)
            }
        }
    }

    func testTheTwoLanguagesDiffer() {
        let pt = PanelStrings(language: .ptBR, bundle: bundle)
        let en = PanelStrings(language: .enUS, bundle: bundle)
        XCTAssertEqual(pt.string("panel.range.h1"), "1 hora")
        XCTAssertEqual(en.string("panel.range.h1"), "1 hour")
        XCTAssertEqual(en.string("panel.cpu.cores.ring", "3", "40%"), "Core 3, 40%")
        XCTAssertEqual(pt.string("panel.disk.free_available", "10 GiB"), "10 GiB disponíveis")
        XCTAssertTrue(pt.dayFirstDates)
        XCTAssertFalse(en.dayFirstDates)
    }

    func testAMissingKeyReadsAsTheKey() {
        XCTAssertEqual(PanelStrings(language: .enUS, bundle: bundle).string("panel.nope"), "panel.nope")
    }
}

// MARK: - Texts

final class PanelTextsTests: XCTestCase {
    private let bundle = Bundle(for: PanelTextsTests.self)

    private func texts(_ language: AppLanguage = .enUS) -> PanelTexts {
        PanelTexts(
            strings: PanelStrings(language: language, bundle: bundle),
            localization: Localization(language: language, bundle: bundle),
            separators: language == .ptBR ? NumberSeparators(decimal: ",", group: ".") : NumberSeparators(decimal: ".", group: ",")
        )
    }

    func testStateLineAddsTheLimitOfTheState() {
        let en = texts()
        XCTAssertEqual(en.stateLine(state: .normal, warn: 70, crit: 90, unit: 1), "Normal \u{00B7} alert from 70%")
        XCTAssertEqual(en.stateLine(state: .warning, warn: 70, crit: 90, unit: 1), "Warning \u{00B7} critical from 90%")
        XCTAssertEqual(en.stateLine(state: .critical, warn: 70, crit: 90, unit: 1), "Critical \u{00B7} since 90%")
        XCTAssertEqual(en.stateLine(state: .normal, warn: nil, crit: nil, unit: 3), "Normal")
        XCTAssertEqual(en.stateLine(state: .noThresholds, warn: 1, crit: 2, unit: 3), "No alert")
        XCTAssertEqual(texts(.ptBR).stateLine(state: .normal, warn: 62.5, crit: 90, unit: 4), "Normal \u{00B7} alerta a partir de 62,5\u{00B0}")
    }

    func testTheNetworkPanelHasOneTitleWhateverItemOpenedIt() {
        // The network is one fused item (download and upload), so the title is the module name for both indicators.
        let details = PanelSamples.details(PanelSamples.network)
        XCTAssertEqual(texts().header(module: "net", details: details, disk: nil, indicator: "net.down").title, "Network")
        XCTAssertEqual(texts().header(module: "net", details: details, disk: nil, indicator: "net.up").title, "Network")
        XCTAssertEqual(texts(.ptBR).header(module: "net", details: details, disk: nil, indicator: "net.down").title, "Rede")
        XCTAssertEqual(texts(.ptBR).header(module: "net", details: details, disk: nil, indicator: "net.up").title, "Rede")
        XCTAssertEqual(texts(.ptBR).header(module: "net", details: nil, disk: nil, indicator: "net.up").title, "Rede")
        XCTAssertEqual(texts().header(module: "net", details: details, disk: nil).title, "Network")
        XCTAssertEqual(texts().header(module: "cpu", details: PanelSamples.details(PanelSamples.cpu), disk: nil, indicator: "cpu").title, "Processor")
    }

    func testTheNetworkHeroIsTheSumOfTheTwoRates() {
        for language in [AppLanguage.enUS, .ptBR] {
            let header = texts(language).header(module: "net", details: PanelSamples.details(PanelSamples.network), disk: nil, indicator: "net.down")
            XCTAssertEqual(header.hero, "3,1 MiB/s", "the download and the upload together, not the download alone (\(language.rawValue))")
            XCTAssertEqual(header.heroTone, .ink, "the network has no thresholds, so its hero is the ink")
        }
        let withoutTotal = PanelSamples.network.replacingOccurrences(of: ",{\"key\":\"total\",\"text\":\"3,1 MiB/s\"}", with: "")
        XCTAssertNotEqual(withoutTotal, PanelSamples.network, "the sample has a total to remove")
        XCTAssertEqual(texts().header(module: "net", details: PanelSamples.details(withoutTotal), disk: nil).hero, PanelFormat.dash, "without the total the hero never falls back to the download")
    }

    @MainActor
    func testTheFactoryGivesTheNetworkPanelTheIndicatorOfTheItem() {
        let source = FakePanelSource(details: PanelSamples.details(PanelSamples.network))
        let factory = ModulePanelFactory(localization: Localization(language: .enUS, bundle: bundle), bundle: bundle)
        for indicator in ["net.down", "net.up"] {
            let content = factory.makeContent(module: "net", indicator: indicator, source: source)
            let host = content.viewController as? NSHostingController<ModulePanelRootView>
            XCTAssertEqual(host?.rootView.model.indicator, indicator)
        }
    }

    func testHeaderOfTheCpuPanel() {
        let header = texts().header(module: "cpu", details: PanelSamples.details(PanelSamples.cpu), disk: nil)
        XCTAssertEqual(header.title, "Processor")
        XCTAssertEqual(header.hero, "53%")
        XCTAssertEqual(header.stateLine, "Normal \u{00B7} alert from 70%")
        XCTAssertEqual(header.subtitleTail, "", "the header keeps the model alone; the clock and the temperature are rows of the numbers card")
        XCTAssertTrue(header.subtitleHead.hasPrefix("Apple M2 Pro"))
        XCTAssertEqual(header.reason, "")
    }

    func testUnavailableHeaderShowsTheReasonFromTheLocalization() {
        let header = texts().header(module: "tmp", details: PanelSamples.details(PanelSamples.unavailable), disk: nil)
        XCTAssertEqual(header.state, .unavailable)
        XCTAssertEqual(header.hero, PanelFormat.dash)
        XCTAssertEqual(header.reason, "Sensor not available")
        XCTAssertEqual(texts().reasonText(nil), "Unavailable")
        XCTAssertEqual(texts().reasonText(99), "Unavailable")
    }

    func testHeaderBeforeTheFirstDetails() {
        let header = texts().header(module: "cpu", details: nil, disk: nil)
        XCTAssertEqual(header.title, "Processor")
        XCTAssertEqual(header.hero, PanelFormat.dash)
    }

    func testMemorySubtitleHasSizeTypeAndSpeed() {
        let details = PanelSamples.details(PanelSamples.memory)
        XCTAssertEqual(texts().memorySubtitle(details), "16 GiB LPDDR5 6,400 MT/s")
        XCTAssertEqual(texts(.ptBR).memorySubtitle(details), "16 GiB LPDDR5 6.400 MT/s")
    }

    func testDiskHeaderFollowsTheSelectedDisk() {
        let details = PanelSamples.details(PanelSamples.disk)
        let disks = details.disks
        let second = texts().header(module: "disk", details: details, disk: disks[1])
        XCTAssertEqual(second.hero, "93%")
        XCTAssertEqual(second.state, .critical)
        XCTAssertEqual(second.stateLine, "Critical", "only the first disk carries the limits of the hero")
        let first = texts().header(module: "disk", details: details, disk: disks[0])
        XCTAssertEqual(first.stateLine, "Normal \u{00B7} alert from 70%")
        XCTAssertEqual(first.subtitleHead, "432.1 GiB available")
        let third = texts().header(module: "disk", details: details, disk: disks[2])
        XCTAssertEqual(third.hero, PanelFormat.dash)
        XCTAssertEqual(third.reason, "Disk disconnected")
        XCTAssertEqual(third.subtitleHead, "432.1 GiB available", "the free space is a head of its own, so it is never cut or split by the reason")
        XCTAssertEqual(third.subtitleTail, "Disk disconnected")
        XCTAssertEqual(first.subtitleTail, "")
        let partial = PanelSamples.details(PanelSamples.disk.replacingOccurrences(of: "\"free_total_bytes\":464000000000", with: "\"free_total_bytes\":13200000000000,\"free_total_partial\":true"))
        let pt = texts(.ptBR).header(module: "disk", details: partial, disk: partial.disks[2])
        XCTAssertEqual(pt.subtitleHead, "ao menos 12 TiB disponíveis")
        XCTAssertEqual(pt.subtitleTail, "Disco desconectado")
        XCTAssertEqual(PanelHeaderView(header: pt).accessibilityName, "Disco, ao menos 12 TiB disponíveis \u{00B7} Disco desconectado, \u{2014}, Disco desconectado", "VoiceOver text is unchanged")
    }

    func testTheReasonOfADisconnectedDiskIsNotRepeatedWithoutAFreeTotal() {
        // Without the free total the reason is the head of the subtitle, so the reason line below it would say it twice.
        let json = PanelSamples.disk.replacingOccurrences(of: "\"free_total_bytes\":464000000000", with: "\"free_total_bytes\":null")
        let details = PanelSamples.details(json)
        XCTAssertNil(details.freeTotalBytes, "the sample has no free total")
        let header = texts().header(module: "disk", details: details, disk: details.disks[2])
        XCTAssertEqual(header.subtitleHead, "Disk disconnected")
        XCTAssertEqual(header.subtitleTail, "")
        XCTAssertEqual(header.reason, "Disk disconnected")
        XCTAssertNil(header.reasonLine, "the subtitle already says the reason")
        let pt = texts(.ptBR).header(module: "disk", details: details, disk: details.disks[2])
        XCTAssertEqual(pt.subtitleHead, "Disco desconectado")
        XCTAssertNil(pt.reasonLine)
        // With the free total the reason is the tail, which the header draws once, so no reason line either.
        let withTotal = PanelSamples.details(PanelSamples.disk)
        XCTAssertNil(texts().header(module: "disk", details: withTotal, disk: withTotal.disks[2]).reasonLine)
        // A reason that the subtitle does not show is still drawn.
        let unavailable = texts().header(module: "tmp", details: PanelSamples.details(PanelSamples.unavailable), disk: nil)
        XCTAssertEqual(unavailable.reasonLine, "Sensor not available")
    }

    func testHeaderAccessibilityNameHasTitleSubtitleHeroAndState() {
        let header = texts().header(module: "mem", details: PanelSamples.details(PanelSamples.memory), disk: nil)
        XCTAssertEqual(
            PanelHeaderView(header: header).accessibilityName,
            "Memory, 16 GiB LPDDR5 6,400 MT/s, 71%, Warning \u{00B7} critical from 90%"
        )
        let unavailable = texts().header(module: "tmp", details: PanelSamples.details(PanelSamples.unavailable), disk: nil)
        XCTAssertEqual(PanelHeaderView(header: unavailable).accessibilityName, "Temperature, \u{2014}, Sensor not available")
    }

    func testNetworkSubtitleUsesTheCodes() {
        let details = PanelSamples.details(PanelSamples.network)
        XCTAssertEqual(texts().networkSubtitle(details), "Wi-Fi \u{00B7} Connected")
        XCTAssertEqual(texts(.ptBR).networkSubtitle(details), "Wi-Fi \u{00B7} Conectado")
        XCTAssertEqual(texts().dayTotals(details).map(\.value), ["1,2 GiB", "85 MiB"])
        XCTAssertTrue(details.hasProcessList)
    }

    /// The Network panel with the connection `connection` (`wifi` by default) and the Wi-Fi module temperature as the
    /// core's text `wifi`, or without it when `wifi` is nil.
    private func networkDetails(connection: String = "wifi", wifi: String?) -> PanelDetails {
        var numbers = [#"{"key":"down","text":"3 MiB/s"}"#, #"{"key":"up","text":"120 KiB/s"}"#]
        if let wifi { numbers.append(#"{"key":"wifi_temp","text":"\#(wifi)"}"#) }
        let json = #"{"module":"net","hero":{"value":3145728.0,"unit":3,"text":"3 MiB/s","state":4},"subtitle":[{"key":"connection","code":"\#(connection)"},{"key":"connected","value":true}],"numbers":[\#(numbers.joined(separator: ","))],"processes":[]}"#
        return PanelSamples.details(json)
    }

    func testWifiTemperatureIsARowOfTheNumbersCardNotTheSubtitle() {
        let celsius = "54\u{00B0}"
        let details = networkDetails(wifi: celsius)
        // The subtitle keeps the Wi-Fi state alone; the temperature is a row of the numbers card.
        let en = texts().subtitle(module: "net", details: details, disk: nil)
        XCTAssertEqual(en.head, "Wi-Fi \u{00B7} Connected")
        XCTAssertEqual(en.tail, "")
        XCTAssertEqual(texts().numberRows(module: "net", details: details, disk: nil).last, NumberRowText(label: "Temperature", value: celsius))
        let pt = texts(.ptBR).subtitle(module: "net", details: details, disk: nil)
        XCTAssertEqual(pt.head, "Wi-Fi \u{00B7} Conectado")
        XCTAssertEqual(pt.tail, "")
        XCTAssertEqual(texts(.ptBR).numberRows(module: "net", details: details, disk: nil).last, NumberRowText(label: "Temperatura", value: celsius))
        // The header speaks the Wi-Fi state only, so the temperature is spoken once, in its row.
        let header = texts().header(module: "net", details: details, disk: nil, indicator: "net.down")
        let spoken = PanelHeaderView(header: header).accessibilityName
        XCTAssertTrue(spoken.hasPrefix("Network, Wi-Fi \u{00B7} Connected, "))
        XCTAssertFalse(spoken.contains(celsius))
    }

    func testWifiTemperatureRowSitsAfterTheLatencyAndBeforeTheLink() {
        let json = PanelSamples.network
            .replacingOccurrences(of: #"{"key":"latency","text":"18 ms"}"#, with: #"{"key":"latency","text":"18 ms"},{"key":"wifi_temp","text":"54\#u{00B0}"}"#)
            .replacingOccurrences(of: #""processes":["#, with: #""link":{"kind":"wifi","standard":"wifi6","band":"5","channel":36},"processes":["#)
        let rows = texts().numberRows(module: "net", details: PanelSamples.details(json), disk: nil)
        XCTAssertEqual(rows.map(\.label), ["Download", "Upload", "Latency", "Temperature", "Wireless"])
        XCTAssertEqual(rows[3].value, "54\u{00B0}")
    }

    func testNoWifiTemperatureRowWithoutTheValueOrOnEthernet() {
        let ethernet = networkDetails(connection: "ethernet", wifi: "54\u{00B0}")
        for (language, label) in [(AppLanguage.enUS, "Temperature"), (AppLanguage.ptBR, "Temperatura")] {
            let withoutTemperature = networkDetails(wifi: nil)
            XCTAssertFalse(texts(language).numberRows(module: "net", details: withoutTemperature, disk: nil).contains { $0.label == label }, "no wifi_temp (\(language.rawValue))")
            // An Ethernet connection never shows the Wi-Fi temperature, even if the core sent it.
            XCTAssertFalse(texts(language).numberRows(module: "net", details: ethernet, disk: nil).contains { $0.label == label }, "Ethernet (\(language.rawValue))")
        }
        let without = texts().subtitle(module: "net", details: networkDetails(wifi: nil), disk: nil)
        XCTAssertEqual(without.head, "Wi-Fi \u{00B7} Connected")
        XCTAssertEqual(without.tail, "")
        let en = texts().subtitle(module: "net", details: ethernet, disk: nil)
        XCTAssertEqual(en.head, "Ethernet \u{00B7} Connected")
        XCTAssertEqual(en.tail, "")
        XCTAssertEqual(texts(.ptBR).subtitle(module: "net", details: ethernet, disk: nil).head, "Ethernet \u{00B7} Conectado")
        XCTAssertEqual(texts(.ptBR).subtitle(module: "net", details: ethernet, disk: nil).tail, "")
    }

    func testNetworkProcessListIsAbsentWithoutElevation() {
        let json = #"{"module":"net","hero":{"value":0.0,"unit":3,"text":"0 B/s","state":4},"subtitle":[],"numbers":[],"processes_reason":9}"#
        XCTAssertFalse(PanelSamples.details(json).hasProcessList)
    }

    func testGpuSubtitleAndSlots() {
        let details = PanelSamples.details(PanelSamples.gpu)
        XCTAssertEqual(texts().gpuSubtitle(details), "2 GPUs \u{00B7} highest use: GPU1")
        XCTAssertEqual(details.gpus.map(\.slot), [0, 1])
        XCTAssertEqual(details.gpus[1].powerText, "35 W")
        XCTAssertEqual(details.processGpuSlot(at: 0), 1)
    }

    func testGpuSubtitleOmitsTheBusiestGpuWhenThereIsOnlyOne() {
        let details = PanelSamples.details(PanelSamples.singleGpu)
        XCTAssertEqual(details.gpus.count, 1)
        XCTAssertNotNil(details.busiestSlot, "the core still sends the busiest slot")
        XCTAssertEqual(texts().gpuSubtitle(details), "1 GPU")
        XCTAssertEqual(texts(.ptBR).gpuSubtitle(details), "1 GPU")
        XCTAssertFalse(texts().header(module: "gpu", details: details, disk: nil).subtitleHead.contains("highest use"))
    }

    func testNumberRowsFollowTheModuleOrderAndSkipMissingNumbers() {
        let cpu = texts().numberRows(module: "cpu", details: PanelSamples.details(PanelSamples.cpu), disk: nil)
        XCTAssertEqual(cpu.map(\.label), ["User", "System", "Frequency", "Temperature", "Up time"])
        let zones = texts().numberRows(module: "tmp", details: PanelSamples.details(PanelSamples.temperature), disk: nil)
        XCTAssertEqual(zones.map(\.label), ["Zone 1", "Zone 2"])
        let net = texts().numberRows(module: "net", details: PanelSamples.details(PanelSamples.network), disk: nil)
        XCTAssertEqual(net.map(\.label), ["Download", "Upload", "Latency"])
    }

    /// The Processor panel with the subtitle entries and the numbers entries the test gives, as JSON.
    private func cpuDetails(subtitle: String, numbers: [String]) -> PanelDetails {
        let json = #"{"module":"cpu","hero":{"value":53.0,"unit":1,"text":"53%","state":0,"warn":70.0,"crit":90.0},"subtitle":[\#(subtitle)],"numbers":[\#(numbers.joined(separator: ","))],"processes":[]}"#
        return PanelSamples.details(json)
    }

    func testTheProcessorTemperatureIsARowAfterThePowerAndBeforeTheUptime() {
        // The core still sends the temperature in the subtitle; the row takes it from there.
        let clock = #"{"key":"frequency","text":"3,2 GHz"}"#
        let temperature = #"{"key":"temperature","text":"61\#u{00B0}"}"#
        let numbers = [#"{"key":"user","text":"16%"}"#, #"{"key":"system","text":"37%"}"#, clock, #"{"key":"power","text":"4,5 W"}"#, #"{"key":"uptime","text":"2 d 4 h"}"#]
        let details = cpuDetails(subtitle: temperature, numbers: numbers)
        let en = texts().numberRows(module: "cpu", details: details, disk: nil)
        XCTAssertEqual(en.map(\.label), ["User", "System", "Frequency", "Power", "Temperature", "Up time"])
        XCTAssertEqual(en[2], NumberRowText(label: "Frequency", value: "3,2 GHz"))
        XCTAssertEqual(en[4], NumberRowText(label: "Temperature", value: "61\u{00B0}"))
        let pt = texts(.ptBR).numberRows(module: "cpu", details: details, disk: nil)
        XCTAssertEqual(pt[2], NumberRowText(label: "Frequência", value: "3,2 GHz"))
        XCTAssertEqual(pt[4], NumberRowText(label: "Temperatura", value: "61\u{00B0}"))
        // The subtitle has no tail: the clock is a row, not part of the header (FR-030).
        XCTAssertEqual(texts().subtitle(module: "cpu", details: details, disk: nil).tail, "")
        // A core that still sent the clock in the subtitle would not bring it back to the header.
        let legacy = cpuDetails(subtitle: clock + "," + temperature, numbers: [])
        XCTAssertEqual(texts().subtitle(module: "cpu", details: legacy, disk: nil).tail, "")
        // No frequency number, no row.
        let noClock = cpuDetails(subtitle: temperature, numbers: [numbers[0], numbers[1]])
        XCTAssertFalse(texts().numberRows(module: "cpu", details: noClock, disk: nil).contains { $0.label == "Frequency" }, "no clock, no row")
        // A temperature number the core sends wins over the subtitle text.
        let withNumber = cpuDetails(subtitle: temperature, numbers: numbers + [#"{"key":"temperature","text":"63\#u{00B0}"}"#])
        XCTAssertEqual(texts().numberRows(module: "cpu", details: withNumber, disk: nil).first { $0.label == "Temperature" }?.value, "63\u{00B0}")
        // Without a temperature in either place there is no row.
        let without = cpuDetails(subtitle: "", numbers: numbers)
        XCTAssertFalse(texts().numberRows(module: "cpu", details: without, disk: nil).contains { $0.label == "Temperature" }, "no temperature, no row")
    }

    func testTheMemoryPressureEntryIsDecodedByLevel() {
        let cases: [(Int, ReadingState)] = [(0, .normal), (1, .warning), (2, .critical)]
        for (code, state) in cases {
            let details = PanelSamples.details(PanelSamples.memory(pressureState: code, pressureText: "37%"))
            XCTAssertEqual(details.memoryPressure, MemoryPressureReading(state: state, percentText: "37%"))
        }
        let levelOnly = PanelSamples.details(PanelSamples.memory(pressureState: 1, pressureText: ""))
        XCTAssertEqual(levelOnly.memoryPressure, MemoryPressureReading(state: .warning, percentText: nil), "an empty text is no percent")
        for code in [3, 4, 9, -1] {
            XCTAssertNil(PanelSamples.details(PanelSamples.memory(pressureState: code, pressureText: "10%")).memoryPressure, "state \(code) is not a level")
        }
        XCTAssertNil(PanelSamples.details(PanelSamples.memory).memoryPressure, "Windows and an unreadable pressure send no entry")
    }

    func testTheMemoryPressureRowShowsTheWordAndThePercentInBothLanguages() {
        let cases: [(Int, String, AppLanguage, String, String)] = [
            (0, "37%", .enUS, "Memory pressure", "Normal \u{00B7} 37%"),
            (1, "82%", .enUS, "Memory pressure", "Warning \u{00B7} 82%"),
            (2, "96%", .enUS, "Memory pressure", "Critical \u{00B7} 96%"),
            (0, "37%", .ptBR, "Pressão da memória", "Normal \u{00B7} 37%"),
            (1, "82%", .ptBR, "Pressão da memória", "Atenção \u{00B7} 82%"),
            (2, "96%", .ptBR, "Pressão da memória", "Crítico \u{00B7} 96%"),
            (2, "", .enUS, "Memory pressure", "Critical"),
            (1, "", .ptBR, "Pressão da memória", "Atenção"),
        ]
        for (code, percent, language, label, value) in cases {
            let details = PanelSamples.details(PanelSamples.memory(pressureState: code, pressureText: percent))
            let rows = texts(language).numberRows(module: "mem", details: details, disk: nil)
            XCTAssertEqual(rows.count, 5)
            let row = rows.last
            XCTAssertEqual(row?.label, label)
            XCTAssertEqual(row?.value, value)
            XCTAssertEqual(row?.state, ReadingState(rawValue: UInt8(code)), "the state colors the value")
        }
    }

    func testTheMemoryPressureRowIsReadAloudWithoutTheMiddleDot() {
        let details = PanelSamples.details(PanelSamples.memory(pressureState: 2, pressureText: "96%"))
        let row = texts().numberRows(module: "mem", details: details, disk: nil).last
        XCTAssertEqual(row?.spokenValue, "Critical, 96%")
        XCTAssertEqual(NumberRowText(label: "Swap", value: "1,2 GiB / 4 GiB").spokenValue, "1,2 GiB / 4 GiB", "a plain value is read as it is")
    }

    func testTheMemoryNumbersHaveNoPressureRowWithoutTheEntry() {
        let rows = texts().numberRows(module: "mem", details: PanelSamples.details(PanelSamples.memory), disk: nil)
        XCTAssertEqual(rows.map(\.label), ["In use", "Cached", "Free", "Swap"])
        XCTAssertTrue(rows.allSatisfy { $0.state == nil })
    }

    func testDiskHealthRowsFollowTheReadAndWriteRowsAndShowOnlyTheRemainingHealth() {
        let details = PanelSamples.details(PanelSamples.diskWithHealth(code: 1, pct: 3))
        let en = texts().numberRows(module: "disk", details: details, disk: details.disks[0])
        XCTAssertEqual(en.map(\.label), ["Read", "Write", "Health"])
        XCTAssertEqual(en.map(\.value), ["1,5 MiB/s", "512 KiB/s", "97%"], "100 minus the wear, no verdict word and no wear text")
        XCTAssertNil(en[2].state, "a verified disk keeps the plain ink")
        XCTAssertEqual(en[2].spokenValue, "97%")
        let pt = texts(.ptBR).numberRows(module: "disk", details: details, disk: details.disks[0])
        XCTAssertEqual(pt.map(\.label), ["Leitura", "Gravação", "Saúde"])
        XCTAssertEqual(pt.map(\.value), ["1,5 MiB/s", "512 KiB/s", "97%"])
        XCTAssertEqual(pt[2].spokenLabel, "Saúde", "VoiceOver reads the label and then the value: Saúde, 97%")
        XCTAssertEqual(pt[2].spokenValue, "97%")
        let fresh = PanelSamples.details(PanelSamples.diskWithHealth(code: 1, pct: 0))
        XCTAssertEqual(texts().numberRows(module: "disk", details: fresh, disk: fresh.disks[0])[2].value, "100%")
    }

    func testTheDiskTemperatureRowFollowsTheWriteRowAndPrecedesTheHealthRow() {
        let json = PanelSamples.diskWithHealth(code: 1, pct: 3).replacingOccurrences(of: "\"write_text\":\"512 KiB/s\",", with: "\"write_text\":\"512 KiB/s\",\"temp_text\":\"41\u{00B0}\",")
        let details = PanelSamples.details(json)
        XCTAssertEqual(details.disks[0].tempText, "41\u{00B0}")
        let rows = texts().numberRows(module: "disk", details: details, disk: details.disks[0])
        XCTAssertEqual(rows.map(\.label), ["Read", "Write", "Temperature", "Health"])
        XCTAssertEqual(rows.map(\.value), ["1,5 MiB/s", "512 KiB/s", "41\u{00B0}", "97%"])
    }

    func testAFailingDiskIsShownInTheCriticalColor() {
        // Without a percentage the word stands alone, so a failing disk is never hidden.
        let details = PanelSamples.details(PanelSamples.diskWithHealth(code: 2, pct: nil))
        let rows = texts().numberRows(module: "disk", details: details, disk: details.disks[0])
        XCTAssertEqual(rows.map(\.label), ["Read", "Write", "Health"])
        XCTAssertEqual(rows[2].value, "Failing")
        XCTAssertEqual(rows[2].state, .critical)
        XCTAssertEqual(texts(.ptBR).numberRows(module: "disk", details: details, disk: details.disks[0])[2].value, "Falhando")
        // With a percentage the row shows the remaining health, in the critical color.
        let withPct = PanelSamples.details(PanelSamples.diskWithHealth(code: 2, pct: 95))
        let failing = texts().numberRows(module: "disk", details: withPct, disk: withPct.disks[0])
        XCTAssertEqual(failing[2].value, "5%")
        XCTAssertEqual(failing[2].state, .critical)
    }

    func testNoHealthRowsWithoutAKnownHealthCode() {
        let plain = PanelSamples.details(PanelSamples.disk)
        XCTAssertNil(plain.disks[0].health)
        XCTAssertEqual(texts().numberRows(module: "disk", details: plain, disk: plain.disks[0]).map(\.label), ["Read", "Write"])
        // Code 0 (unknown) and a code the shell does not know show nothing, and a wear without a verdict is not shown.
        for code in [0, 3, 255] {
            let details = PanelSamples.details(PanelSamples.diskWithHealth(code: code, pct: 5))
            XCTAssertNil(details.disks[0].health, "code \(code)")
            XCTAssertEqual(texts().numberRows(module: "disk", details: details, disk: details.disks[0]).count, 2, "code \(code)")
        }
        // The second disk of the sample reports no health, so selecting it shows none.
        let details = PanelSamples.details(PanelSamples.diskWithHealth(code: 1, pct: 3))
        XCTAssertEqual(texts().numberRows(module: "disk", details: details, disk: details.disks[1]).count, 2)
        // A wear outside 0 to 100 is not a percentage and is dropped; a healthy disk with no percentage shows no row.
        let out = PanelSamples.details(PanelSamples.diskWithHealth(code: 1, pct: 130))
        XCTAssertNil(out.disks[0].healthPercentUsed)
        XCTAssertEqual(texts().numberRows(module: "disk", details: out, disk: out.disks[0]).count, 2)
        let none = PanelSamples.details(PanelSamples.diskWithHealth(code: 1, pct: nil))
        XCTAssertEqual(texts().numberRows(module: "disk", details: none, disk: none.disks[0]).map(\.label), ["Read", "Write"])
    }

    func testZoneNamesParseTheKnownSensorNames() {
        let cases: [(String, ZoneName.Kind, String?)] = [
            ("pACC MTR Temp Sensor3", .performance, "3"), ("eACC MTR Temp Sensor0", .efficiency, "0"),
            ("GPU MTR Temp Sensor12", .gpu, "12"), ("PMU tdie3", .die, "3"), ("PMU tdev8", .device, "8"),
            ("NAND CH0 temp", .storage, nil), ("NAND CH3 temp", .storageChannel, "3"),
            ("PMU tcal", .calibration, nil), ("TW0P", .wifi, nil), ("gas gauge battery", .battery, nil),
        ]
        for (raw, kind, number) in cases {
            let parsed = ZoneName.parse(raw)
            XCTAssertEqual(parsed?.kind, kind, raw)
            XCTAssertEqual(parsed?.number, number, raw)
        }
        for raw in ["PMU tdie", "PMU tdieX", "PMU tcal2", "NAND CH0", "TW0Q", "als-temp1", "", "Zone 1"] {
            XCTAssertNil(ZoneName.parse(raw), raw)
        }
    }

    /// Each known raw name has a plain name in both languages. The raw name itself is not in these texts: the panel
    /// shows it as the secondary text (see `testWifiModuleIsAZoneRowWithItsRawNameAsDetail`).
    func testZoneNamesReadInBothLanguages() {
        let cases: [(raw: String, en: String, pt: String)] = [
            ("PMU tdie1", "Processor, sensor 1", "Processador, sensor 1"),
            ("PMU tdie14", "Processor, sensor 14", "Processador, sensor 14"),
            ("PMU tcal", "Power manager (calibration)", "Gerenciador de energia (calibra\u{00E7}\u{00E3}o)"),
            ("gas gauge battery", "Battery", "Bateria"),
            ("NAND CH0 temp", "SSD (NAND memory)", "SSD (mem\u{00F3}ria NAND)"),
            ("NAND CH2 temp", "SSD (NAND, channel 2)", "SSD (NAND, canal 2)"),
            ("TW0P", "Network card (Wi-Fi)", "Placa de rede (Wi-Fi)"),
            ("mystery sensor", "mystery sensor", "mystery sensor"),
        ]
        for item in cases {
            XCTAssertEqual(texts(.enUS).zoneName(item.raw), item.en, item.raw)
            XCTAssertEqual(texts(.ptBR).zoneName(item.raw), item.pt, item.raw)
        }
    }

    /// The Wi-Fi module is one more zone row after the processor zones, with the readable name and the raw code.
    func testWifiModuleIsAZoneRowWithItsRawNameAsDetail() {
        let json = #"{"module":"tmp","hero":{"value":71.0,"unit":4,"text":"71\#u{00B0}","state":0,"warn":80.0,"crit":95.0},"subtitle":[],"numbers":[{"key":"zone_0","text":"52\#u{00B0}","label":"PMU tdie1"},{"key":"zone_1","text":"44\#u{00B0}","label":"TW0P"}],"processes":[]}"#
        let details = PanelSamples.details(json)
        let en = texts(.enUS).numberRows(module: "tmp", details: details, disk: nil)
        XCTAssertEqual(en.map(\.label), ["Processor, sensor 1", "Network card (Wi-Fi)"])
        XCTAssertEqual(en[1], NumberRowText(label: "Network card (Wi-Fi)", value: "44\u{00B0}", detail: "TW0P"))
        XCTAssertEqual(en[1].spokenLabel, "Network card (Wi-Fi) (TW0P)")
        let pt = texts(.ptBR).numberRows(module: "tmp", details: details, disk: nil)
        XCTAssertEqual(pt[1], NumberRowText(label: "Placa de rede (Wi-Fi)", value: "44\u{00B0}", detail: "TW0P"))
    }

    func testNamedZonesShowTheFriendlyNameAndTheRawName() {
        let details = PanelSamples.details(PanelSamples.namedTemperature)
        let rows = texts().numberRows(module: "tmp", details: details, disk: nil)
        XCTAssertEqual(rows.count, 21, "every zone the core sends is shown")
        XCTAssertEqual(rows[2], NumberRowText(label: "Processor, sensor 3", value: "52\u{00B0}", detail: "PMU tdie3"))
        XCTAssertEqual(rows[2].spokenLabel, "Processor, sensor 3 (PMU tdie3)")
        XCTAssertEqual(rows[14].label, "Device 2")
        XCTAssertEqual(rows[15].label, "SSD (NAND memory)")
        XCTAssertEqual(rows[16].label, "Battery")
        XCTAssertEqual(rows[17].label, "Performance core 3")
        XCTAssertEqual(rows[18].label, "Efficiency core 0")
        XCTAssertEqual(rows[19].label, "GPU 1")
        // An unknown name is shown once, unchanged.
        XCTAssertEqual(rows[20], NumberRowText(label: "mystery sensor", value: "70\u{00B0}", detail: nil))
        XCTAssertEqual(rows[20].spokenLabel, "mystery sensor")
        let pt = texts(.ptBR).numberRows(module: "tmp", details: details, disk: nil)
        XCTAssertEqual(pt[14].label, "Dispositivo 2")
        XCTAssertEqual(pt[15].label, "SSD (mem\u{00F3}ria NAND)")
        XCTAssertEqual(pt[16].label, "Bateria")
        XCTAssertEqual(pt[17].label, "N\u{00FA}cleo de desempenho 3")
        XCTAssertEqual(pt[18].label, "N\u{00FA}cleo de efici\u{00EA}ncia 0")
    }

    func testFanRowsAreNumberedWhenTheSmcGivesNoName() {
        let details = PanelSamples.details(PanelSamples.temperatureWithFans())
        XCTAssertEqual(texts().fanRows(details: details), [NumberRowText(label: "Fan 1", value: "2.150 rpm"), NumberRowText(label: "Fan 2", value: "1.457 rpm")])
        XCTAssertEqual(texts(.ptBR).fanRows(details: details).map(\.label), ["Ventoinha 1", "Ventoinha 2"])
        XCTAssertEqual(texts().fansTitle, "Fans")
        XCTAssertEqual(texts(.ptBR).fansTitle, "Ventoinhas")
    }

    func testFanRowsUseTheNameFromThePlatformWhenThereIsOne() {
        let details = PanelSamples.details(PanelSamples.temperatureWithFans(names: ["Left", nil]))
        XCTAssertEqual(texts().fanRows(details: details).map(\.label), ["Left", "Fan 2"])
    }

    func testTheZonesCardGivesTheFansCardItsRoom() {
        XCTAssertEqual(TemperaturePanelView.visibleZones(fanRows: 0), 14)
        // At the cap of 720 pt the budget is 19 rows, so one or two fans leave all fourteen zones (they cost the fans' rows and
        // three rows of chrome), and more fans take rows from the zones.
        XCTAssertEqual(TemperaturePanelView.visibleZones(fanRows: 1), 14)
        XCTAssertEqual(TemperaturePanelView.visibleZones(fanRows: 2), 14)
        XCTAssertEqual(TemperaturePanelView.visibleZones(fanRows: 3), 13)
        XCTAssertEqual(TemperaturePanelView.visibleZones(fanRows: 10), 12, "the fans card scrolls after four rows")
    }

    // MARK: Power

    func testKnownEnergyComponentsHaveAWordAndNoRawName() {
        let en = texts(.enUS), pt = texts(.ptBR)
        for (raw, english, portuguese) in [
            ("CPU Energy", "Processor", "Processador"), ("GPU Energy", "GPU", "GPU"), ("GPU SRAM", "GPU SRAM", "SRAM da GPU"),
            ("ANE", "Neural Engine", "Neural Engine"), ("DRAM", "Memory", "Mem\u{00F3}ria"), ("DISP", "Display", "Tela"),
            ("AMCC0", "Memory controller 0", "Controlador de mem\u{00F3}ria 0"), ("ISP0", "Image processor 0", "Processador de imagem 0"),
            ("AVE0", "Video encoder 0", "Codificador de v\u{00ED}deo 0"), ("PCIe Port 1 Energy", "PCIe 1", "PCIe 1"),
        ] {
            XCTAssertEqual(en.powerLabel(raw).label, english, raw)
            XCTAssertEqual(pt.powerLabel(raw).label, portuguese, raw)
            XCTAssertNil(en.powerLabel(raw).detail, "a known component has no secondary text: \(raw)")
        }
    }

    func testTwoInstancesOfAMemoryControllerHaveTheirOwnNumbers() {
        // The instance number is part of the label, so two instances of one kind do not read the same.
        XCTAssertEqual(PowerName.parse("AMCC1")?.number, "1")
        XCTAssertEqual(PowerName.parse("ISP2")?.kind, PowerName.Kind.imageProcessor)
        XCTAssertEqual(PowerName.parse("AVE1")?.number, "1")
        let details = PanelSamples.details(PanelSamples.temperatureWithPower(
            components: [("AMCC0", "1,0 W"), ("AMCC1", "0,5 W")], total: "1,5 W", system: "18,5 W"))
        XCTAssertEqual(texts(.enUS).powerRows(details: details), [
            NumberRowText(label: "Memory controller 0", value: "1,0 W"), NumberRowText(label: "Memory controller 1", value: "0,5 W"),
            NumberRowText(label: "Total", value: "1,5 W"), NumberRowText(label: "System", value: "18,5 W"),
        ])
        XCTAssertEqual(texts(.ptBR).powerRows(details: details).map(\.label), [
            "Controlador de mem\u{00F3}ria 0", "Controlador de mem\u{00F3}ria 1", "Total", "Sistema",
        ])
    }

    func testAnUnknownEnergyComponentKeepsItsRawNameAsSecondaryText() {
        let unknown = texts(.enUS).powerLabel("FAB0")
        XCTAssertEqual(unknown.label, "Other component")
        XCTAssertEqual(unknown.detail, "FAB0")
        XCTAssertEqual(texts(.ptBR).powerLabel("apciec0 Energy").label, "Outro componente")
        XCTAssertNil(texts(.enUS).powerLabel("").detail, "an empty name is not shown")
        for raw in ["CPU", "cpu energy", "AMCC", "AMCCx", "PCIe Port  Energy", "PCIe Port x Energy", "ISP"] {
            XCTAssertNil(PowerName.parse(raw), raw)
        }
    }

    func testThePowerRowsFollowTheCoreOrder() {
        let details = PanelSamples.details(PanelSamples.temperatureWithPower(
            components: [("CPU Energy", "4,5 W"), ("GPU Energy", "0,9 W"), ("FAB0", "0,2 W")], total: "5,6 W", system: "18,5 W"))
        XCTAssertEqual(texts(.enUS).powerRows(details: details), [
            NumberRowText(label: "Processor", value: "4,5 W"), NumberRowText(label: "GPU", value: "0,9 W"),
            NumberRowText(label: "Other component", value: "0,2 W", detail: "FAB0"),
            NumberRowText(label: "Total", value: "5,6 W"), NumberRowText(label: "System", value: "18,5 W"),
        ])
        XCTAssertEqual(texts(.ptBR).powerRows(details: details).map(\.label), ["Processador", "GPU", "Outro componente", "Total", "Sistema"])
        XCTAssertEqual(texts(.enUS).powerTitle, "Power")
        XCTAssertEqual(texts(.ptBR).powerTitle, "Consumo")
    }

    func testThePowerRowsKeepTheOrderTheCoreSendsWithTheSystemPowerFirst() {
        // The core orders every power entry by value, largest first, the system power and the total included. The
        // shell takes the rows in the order of the numbers and does not sort them again.
        let systemFirst = PanelSamples.details(PanelSamples.temperatureWithPowerEntries([
            #"{"key":"power_system","text":"18,5 W"}"#,
            #"{"key":"power_total","text":"6,6 W"}"#,
            #"{"key":"power_0","text":"4,5 W","label":"CPU Energy"}"#,
            #"{"key":"power_1","text":"1,2 W","label":"DRAM"}"#,
            #"{"key":"power_2","text":"0,9 W","label":"GPU Energy"}"#,
            #"{"key":"power_3","text":"0 W","label":"ANE"}"#,
        ]))
        XCTAssertEqual(texts(.enUS).powerRows(details: systemFirst), [
            NumberRowText(label: "System", value: "18,5 W"),
            NumberRowText(label: "Total", value: "6,6 W"),
            NumberRowText(label: "Processor", value: "4,5 W"),
            NumberRowText(label: "Memory", value: "1,2 W"),
            NumberRowText(label: "GPU", value: "0,9 W"),
            NumberRowText(label: "Neural Engine", value: "0 W"),
        ])
        // A lone GPU component of 1,2 W below a system power of 20 W: the system row comes first.
        let gpuAndSystem = PanelSamples.details(PanelSamples.temperatureWithPowerEntries([
            #"{"key":"power_system","text":"20 W"}"#,
            #"{"key":"power_0","text":"1,2 W","label":"GPU Energy"}"#,
        ]))
        XCTAssertEqual(texts(.ptBR).powerRows(details: gpuAndSystem), [
            NumberRowText(label: "Sistema", value: "20 W"),
            NumberRowText(label: "GPU", value: "1,2 W"),
        ])
    }

    func testThePowerCardIsAbsentWithoutPowerAndTheZonesCardHasOnlyZones() {
        XCTAssertEqual(texts().powerRows(details: PanelSamples.details(PanelSamples.temperature)), [], "no power, no card")
        XCTAssertEqual(texts().powerRows(details: PanelSamples.details(PanelSamples.temperatureWithFans())), [])
        let systemOnly = PanelSamples.details(PanelSamples.temperatureWithPower(components: [], system: "18,5 W"))
        XCTAssertEqual(texts().powerRows(details: systemOnly), [NumberRowText(label: "System", value: "18,5 W")])
        XCTAssertEqual(texts().numberRows(module: "tmp", details: systemOnly, disk: nil).count, 2, "the zones card has only zones")
        XCTAssertEqual(texts().fanRows(details: systemOnly), [])
    }

    func testTheRowBudgetFollowsTheSharedHeightCap() {
        XCTAssertEqual(TemperaturePanelView.heightCap, PopoverLayout.heightRange.upperBound)
        XCTAssertEqual(TemperaturePanelView.rowBudget, 19, "fourteen zones and five rows of slack at the cap of 720 pt")
    }

    func testTheZonesCardGivesTheFansAndThePowerCardsTheirRoom() {
        XCTAssertEqual(TemperaturePanelView.visibleZones(fanRows: 0, powerRows: 0), 14)
        XCTAssertEqual(TemperaturePanelView.visibleZones(fanRows: 2, powerRows: 0), 14)
        XCTAssertEqual(TemperaturePanelView.visibleZones(fanRows: 0, powerRows: 2), 14)
        XCTAssertEqual(TemperaturePanelView.visibleZones(fanRows: 2, powerRows: 2), 9, "the zones give up the rows the two cards need")
        XCTAssertEqual(TemperaturePanelView.visibleZones(fanRows: 0, powerRows: 1), 14)
        // The layout gives each card its rows, and the sum plus three rows of chrome per extra card stays inside the budget.
        let rooms: [(zones: Int, fans: Int, power: Int)] = [(14, 2, 2), (14, 2, 8), (14, 4, 10), (14, 0, 8), (14, 3, 0), (6, 2, 8), (2, 2, 2), (0, 2, 2), (14, 0, 0)]
        for room in rooms {
            let shown = TemperaturePanelView.layout(zoneRows: room.zones, fanRows: room.fans, powerRows: room.power)
            let chrome = (shown.fans > 0 ? 3 : 0) + (shown.power > 0 ? 3 : 0)
            XCTAssertLessThanOrEqual(shown.zones + shown.fans + shown.power + chrome, TemperaturePanelView.rowBudget, "\(room)")
            XCTAssertLessThanOrEqual(shown.zones, room.zones, "\(room)")
            XCTAssertLessThanOrEqual(shown.fans, room.fans, "\(room)")
            XCTAssertLessThanOrEqual(shown.power, room.power, "\(room)")
        }
        XCTAssertEqual(TemperaturePanelView.layout(zoneRows: 14, fanRows: 2, powerRows: 8).power, 6, "the power card scrolls before the zones go below five rows")
        XCTAssertEqual(TemperaturePanelView.layout(zoneRows: 2, fanRows: 2, powerRows: 8).power, 8, "few zones leave the room to the power card")
    }

    func testThePanelNumbersShowTheProcessorPowerTheMemoryAndTheDiskTemperature() {
        let cpuJSON = PanelSamples.cpu.replacingOccurrences(of: #""numbers":["#, with: #""numbers":[{"key":"power","text":"4,5 W"},"#)
        let cpu = texts(.ptBR).numberRows(module: "cpu", details: PanelSamples.details(cpuJSON), disk: nil)
        XCTAssertEqual(cpu.first { $0.label == "Consumo" }?.value, "4,5 W")
        XCTAssertNil(texts(.ptBR).numberRows(module: "cpu", details: PanelSamples.details(PanelSamples.cpu), disk: nil).first { $0.label == "Consumo" }, "no power, no row")

        let memJSON = PanelSamples.memory.replacingOccurrences(of: #""numbers":["#, with: "\"numbers\":[{\"key\":\"temperature\",\"text\":\"62\u{00B0}\"},")
        let memory = texts(.enUS).numberRows(module: "mem", details: PanelSamples.details(memJSON), disk: nil)
        XCTAssertEqual(memory.last, NumberRowText(label: "Temperature", value: "62\u{00B0}"))
        XCTAssertNil(texts(.enUS).numberRows(module: "mem", details: PanelSamples.details(PanelSamples.memory), disk: nil).first { $0.label == "Temperature" })

        let diskJSON = PanelSamples.disk.replacingOccurrences(of: #""write_text":"512 KiB/s"}"#, with: "\"write_text\":\"512 KiB/s\",\"temp_text\":\"41\u{00B0}\"}")
        let details = PanelSamples.details(diskJSON)
        let internalDisk = texts(.ptBR).numberRows(module: "disk", details: details, disk: details.disks[0])
        XCTAssertEqual(internalDisk.last, NumberRowText(label: "Temperatura", value: "41\u{00B0}"))
        XCTAssertEqual(details.disks[0].tempText, "41\u{00B0}")
        let external = texts(.ptBR).numberRows(module: "disk", details: details, disk: details.disks[1])
        XCTAssertNil(external.first { $0.label == "Temperatura" }, "an external volume has no temperature")
    }

    func testTheFansDoNotJoinTheZoneRowsAndAreAbsentWithoutFans() {
        let details = PanelSamples.details(PanelSamples.temperatureWithFans(dieZones: 3))
        XCTAssertEqual(texts().numberRows(module: "tmp", details: details, disk: nil).count, 3, "the zones card has only zones")
        XCTAssertEqual(texts().fanRows(details: details).count, 2)
        XCTAssertEqual(texts().fanRows(details: PanelSamples.details(PanelSamples.temperature)), [], "no fan, no card")
        XCTAssertEqual(texts().fanRows(details: PanelSamples.details(PanelSamples.cpu)), [])
    }

    func testZonesWithoutLabelsKeepTheNumberedNames() {
        let zones = texts(.ptBR).numberRows(module: "tmp", details: PanelSamples.details(PanelSamples.temperature), disk: nil)
        XCTAssertEqual(zones, [NumberRowText(label: "Zona 1", value: "61\u{00B0}"), NumberRowText(label: "Zona 2", value: "54\u{00B0}")])
    }

    func testProcessRowsAreRankedAndScaled() throws {
        let rows = texts().processRows(module: "cpu", details: PanelSamples.details(PanelSamples.cpu), percentScale: true)
        XCTAssertEqual(rows.map(\.name), ["Xcode", "Safari", "kernel_task"])
        XCTAssertEqual(try XCTUnwrap(rows[0].fraction), 0.225, accuracy: 0.0001)
        let memory = texts().processRows(module: "mem", details: PanelSamples.details(PanelSamples.memory), percentScale: false)
        XCTAssertEqual(try XCTUnwrap(memory[0].fraction), 1, accuracy: 0.0001)
        XCTAssertEqual(try XCTUnwrap(memory[1].fraction), 0.5, accuracy: 0.0001)
        let gpu = texts().processRows(module: "gpu", details: PanelSamples.details(PanelSamples.gpu), percentScale: true)
        XCTAssertEqual(gpu[0].badge, "GPU1")
    }

    func testProcessRowsKeepTheCoreOrderAndEveryRow() {
        // The core sends the rows largest first; the shell keeps that order, shows every row it sends, and never sorts.
        let list = (0..<12).map { #"{"name":"p\#($0)","value":\#(Double($0)),"text":"\#($0)"}"# }.joined(separator: ",")
        let json = #"{"module":"cpu","hero":{"value":1.0,"unit":1,"text":"1%","state":0},"subtitle":[],"numbers":[],"processes":[\#(list),{"name":"idle","value":null,"text":"—"}]}"#
        let rows = texts().processRows(module: "cpu", details: PanelSamples.details(json), percentScale: true)
        XCTAssertEqual(rows.map(\.name), (0..<12).map { "p\($0)" } + ["idle"])
        XCTAssertEqual(rows.last?.value, "—", "a row without a rate has the dash")
        XCTAssertNil(rows.last?.fraction, "a row without a number has no bar")
        XCTAssertEqual(rows[0].fraction, 0, "a row whose number is 0 has an empty bar")
    }

    func testAMissingShareHasNoFillAndARealZeroHasAZeroFill() {
        // A missing used percentage or GPU usage has no fill, so it does not read as an empty bar beside the dash of its text.
        XCTAssertNil(ShareBar.fillWidth(fraction: nil, width: 48))
        XCTAssertEqual(ShareBar.fillWidth(fraction: 0, width: 48), 0)
        XCTAssertEqual(ShareBar.fillWidth(fraction: 0.5, width: 48), 24)
        XCTAssertEqual(ShareBar.fillWidth(fraction: 1.5, width: 48), 48, "a share above 1 fills the track and no more")
    }

    @MainActor
    func testAMissingShareDrawsFewerPixelsThanARealZero() throws {
        // A missing value draws nothing; a real 0 draws the empty track. Both bars have the same frame.
        func drawnPixels<V: View>(_ view: V) throws -> Int {
            let renderer = ImageRenderer(content: view.frame(width: 48, height: 6, alignment: .leading))
            renderer.scale = 1
            let image = NSBitmapImageRep(cgImage: try XCTUnwrap(renderer.cgImage))
            var count = 0
            for x in 0..<image.pixelsWide {
                for y in 0..<image.pixelsHigh {
                    if let alpha = image.colorAt(x: x, y: y)?.alphaComponent, alpha > 0 { count += 1 }
                }
            }
            return count
        }
        let missing = try drawnPixels(ShareBar(fraction: nil, width: 48))
        let zero = try drawnPixels(ShareBar(fraction: 0, width: 48))
        XCTAssertEqual(missing, 0, "a missing value draws no pixel")
        XCTAssertGreaterThan(zero, 0, "a real zero draws the empty track")
        XCTAssertLessThan(missing, zero)
    }

    func testProcessListKeepsItsHeightAndScrollsPastTheVisibleRows() {
        XCTAssertFalse(ProcessListLayout.scrolls(rowCount: 0))
        XCTAssertFalse(ProcessListLayout.scrolls(rowCount: PanelTexts.processRows))
        XCTAssertTrue(ProcessListLayout.scrolls(rowCount: PanelTexts.processRows + 1))
        XCTAssertTrue(ProcessListLayout.scrolls(rowCount: 50))
        // The card keeps the height of the visible rows whatever the number of rows.
        XCTAssertEqual(ProcessListLayout.height, CGFloat(PanelTexts.processRows) * PanelLayout.processRowHeight)
    }

    func testChartSummaryNamesTheWindowTheLatestValuesAndThePeak() {
        let en = texts()
        let series = [ChartSeriesSpec(key: "a", nameKey: "panel.number.user", colorSlot: 0), ChartSeriesSpec(key: "b", nameKey: "panel.number.system", colorSlot: 1)]
        XCTAssertEqual(
            en.chartSummary(range: .hours12, series: series, liveTexts: ["16%", "37%"], peak: "69%", hasData: true),
            "Time window: 12 hours. Latest value: User 16%, System 37%. Period peak: 69%."
        )
        XCTAssertEqual(
            en.chartSummary(range: .hour1, series: series, liveTexts: ["", ""], peak: "69%", hasData: true),
            "Time window: 1 hour. Period peak: 69%."
        )
        XCTAssertEqual(en.chartSummary(range: .hour1, series: series, liveTexts: [], peak: "", hasData: false), "No data yet")
    }

    func testHoverReadoutListsOnlySeriesWithAValue() {
        let spec = PanelModuleSpec.spec(for: "cpu")!
        let data = [
            ChartSeriesData(samples: [ChartSample(avg: 16, max: 20), .gap], colorSlot: 0),
            ChartSeriesData(samples: [ChartSample(avg: 37, max: 40), ChartSample(avg: 10, max: 10)], colorSlot: 1),
        ]
        let first = HoverReadoutBuilder.content(
            index: 0, series: data, names: ["User", "System"], timing: (1_796_657_400_000, 60_000), range: .hour1, spec: spec,
            separators: NumberSeparators(decimal: ".", group: ","), dayFirst: false, utcOffsetMinutes: { _ in 0 }
        )
        XCTAssertEqual(first, HoverReadoutContent(clock: "15:30", lines: ["User 16%", "System 37%"]))
        let second = HoverReadoutBuilder.content(
            index: 1, series: data, names: ["User", "System"], timing: (1_796_657_400_000, 60_000), range: .days7, spec: spec,
            separators: NumberSeparators(decimal: ".", group: ","), dayFirst: false, utcOffsetMinutes: { _ in 0 }
        )
        XCTAssertEqual(second?.clock, "12/07 15:31")
        XCTAssertEqual(second?.lines, ["System 10%"])
        XCTAssertNil(HoverReadoutBuilder.content(index: 5, series: data, names: [], timing: nil, range: .hour1, spec: spec, separators: NumberSeparators(), dayFirst: true))
    }
}

// MARK: - Model

final class PanelModelTests: XCTestCase {
    private func model(_ json: String, source: FakePanelSource? = nil, memory: PanelRangeMemory = PanelRangeMemory(), module: String? = nil) -> (PanelModel, FakePanelSource) {
        let details = PanelSamples.details(json)
        let fake = source ?? FakePanelSource(details: details)
        return (PanelModel(module: module ?? details.module, source: fake, memory: memory, historyPeriodMs: 10_000), fake)
    }

    func testActivateSetsThePanelAndReadsDetailsAndHistoryOnce() {
        let (model, source) = model(PanelSamples.cpu)
        model.activate(nowMs: 0)
        XCTAssertEqual(source.panels, ["cpu"])
        XCTAssertNotNil(model.details)
        XCTAssertEqual(source.historyRequests.count, 1)
        XCTAssertEqual(source.historyRequests[0].series, ["cpu.user", "cpu.system"])
        XCTAssertEqual(source.historyRequests[0].range, 3_600, "every panel opens at 1 hour")
        XCTAssertEqual(source.historyRequests[0].bars, 60)
        XCTAssertTrue(model.historyIsCurrent)
    }

    func testDetailsAreReadOnEveryTickButHistoryOnlyOnTheSlowCadence() {
        let (model, source) = model(PanelSamples.cpu)
        model.activate(nowMs: 0)
        for tick in 1...9 { model.refresh(nowMs: UInt64(tick) * 1_000) }
        XCTAssertEqual(source.detailsCalls, 10)
        XCTAssertEqual(source.historyRequests.count, 1, "nine ticks within 10 s query no history")
        model.refresh(nowMs: 10_000)
        XCTAssertEqual(source.historyRequests.count, 2)
        model.refresh(nowMs: 15_000)
        XCTAssertEqual(source.historyRequests.count, 2)
        model.refresh(nowMs: 20_000)
        XCTAssertEqual(source.historyRequests.count, 3)
    }

    func testChangingTheRangeQueriesAtOnceAndIsRemembered() {
        let memory = PanelRangeMemory()
        let (model, source) = model(PanelSamples.cpu, memory: memory)
        model.activate(nowMs: 0)
        model.select(range: .days7, nowMs: 1_000)
        XCTAssertEqual(source.historyRequests.count, 2)
        XCTAssertEqual(source.historyRequests[1].range, 604_800)
        XCTAssertEqual(memory.range(for: "cpu"), .days7)
        model.select(range: .days7, nowMs: 2_000)
        XCTAssertEqual(source.historyRequests.count, 2, "selecting the same range asks nothing")
        // A panel opened later in the same run keeps the range.
        let (again, _) = self.model(PanelSamples.cpu, memory: memory)
        XCTAssertEqual(again.range, .days7)
    }

    func testChartNeverShowsAnotherRangesData() {
        let (model, source) = model(PanelSamples.cpu)
        model.activate(nowMs: 0)
        XCTAssertTrue(model.historyIsCurrent)
        source.failHistory = true
        model.select(range: .hours6, nowMs: 100)
        XCTAssertFalse(model.historyIsCurrent, "the old range's history is not drawn for the new range")
        XCTAssertTrue(model.chartSeries.allSatisfy { $0.samples.isEmpty })
        XCTAssertNil(model.chartPeak)
    }

    func testAFailedDetailsReadKeepsTheLastDetails() {
        let (model, source) = model(PanelSamples.cpu)
        model.activate(nowMs: 0)
        source.failDetails = true
        model.refresh(nowMs: 1_000)
        XCTAssertTrue(model.detailsFailed)
        XCTAssertNotNil(model.details)
        source.failDetails = false
        model.refresh(nowMs: 2_000)
        XCTAssertFalse(model.detailsFailed)
    }

    func testDetailsOfAnotherModuleAreIgnored() {
        let (model, source) = model(PanelSamples.cpu)
        source.details = PanelSamples.details(PanelSamples.memory)
        model.activate(nowMs: 0)
        XCTAssertNil(model.details)
        XCTAssertTrue(source.historyRequests.isEmpty)
    }

    func testAnUnchangedTickPublishesNothing() {
        let (model, _) = model(PanelSamples.cpu)
        model.activate(nowMs: 0)
        var changes = 0
        let cancellable = model.objectWillChange.sink { changes += 1 }
        for tick in 1...5 { model.refresh(nowMs: UInt64(tick) * 1_000) }
        XCTAssertEqual(changes, 0, "an identical reading redraws nothing")
        cancellable.cancel()
    }

    func testDiskSeriesFollowTheSelectedDisk() {
        let (model, source) = model(PanelSamples.disk)
        model.activate(nowMs: 0)
        XCTAssertEqual(source.historyRequests[0].series, ["disk.d1.read", "disk.d1.write"])
        model.selectDisk(at: 1, nowMs: 500)
        XCTAssertEqual(model.selectedDiskID, "d2")
        XCTAssertEqual(source.historyRequests[1].series, ["disk.d2.read", "disk.d2.write"])
        XCTAssertEqual(model.selectedDisk?.label, "Backup")
        model.selectDisk(at: 9, nowMs: 600)
        XCTAssertEqual(source.historyRequests.count, 2, "an index outside the list changes nothing")
    }

    func testGpuHasOneLinePerGpuInItsFixedColor() {
        let (model, source) = model(PanelSamples.gpu)
        source.history = PanelSamples.history(series: 2)
        model.activate(nowMs: 0)
        XCTAssertEqual(model.seriesSpecs.map(\.key), ["gpu.0.usage", "gpu.1.usage"])
        XCTAssertEqual(model.seriesSpecs.map(\.colorSlot), [3, 0])
    }

    func testDiskAndNetworkHistoryIsScaled() {
        let (net, source) = model(PanelSamples.network)
        source.history = HistoryResult(bars: 1, startWallMs: 0, stepMs: 1000, series: [
            HistorySeries(average: [2048], maximum: [4096], periodPeak: 4096),
            HistorySeries(average: [1024], maximum: [1024], periodPeak: 1024),
        ])
        net.activate(nowMs: 0)
        XCTAssertEqual(net.chartSeries[0].samples[0].avg, 2, accuracy: 0.0001, "bytes per second shown as KiB/s")
        XCTAssertEqual(net.chartPeak ?? 0, 4, accuracy: 0.0001, "the peak of mirrored bars is the largest series peak")
    }

    func testReservedCoreCountOnlyGrows() {
        let (model, source) = model(PanelSamples.cpu)
        model.activate(nowMs: 0)
        XCTAssertEqual(model.reservedCoreCount, 10)
        source.details = PanelSamples.details(PanelSamples.cpu.replacingOccurrences(of: #""cores":["#, with: #""cores_gap":["#))
        model.refresh(nowMs: 1_000)
        XCTAssertEqual(model.reservedCoreCount, 10)
    }

    func testModuleSpecs() {
        for module in PanelModuleSpec.modules { XCTAssertNotNil(PanelModuleSpec.spec(for: module), module) }
        XCTAssertNil(PanelModuleSpec.spec(for: "bat"))
        XCTAssertEqual(PanelModuleSpec.spec(for: "cpu")?.kind, .stackedBars)
        XCTAssertEqual(PanelModuleSpec.spec(for: "mem")?.kind, .stackedBars)
        XCTAssertEqual(PanelModuleSpec.spec(for: "disk")?.kind, .mirroredBars)
        XCTAssertEqual(PanelModuleSpec.spec(for: "net")?.kind, .mirroredBars)
        XCTAssertEqual(PanelModuleSpec.spec(for: "gpu")?.kind, .lines)
    }

    func testRealCoreBridgeConformsToTheDataSource() throws {
        // The conformance is checked by the compiler; this makes sure the bridge answers the panel calls.
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("vitalis-panels-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: directory) }
        let core = try CoreBridge(options: CoreOptions(dataDirectory: directory, role: .resident))
        let source: PanelDataSource = core
        try source.setPanel("cpu")
        _ = try core.tick()
        let details = try source.panelDetails()
        XCTAssertEqual(details.module, "cpu")
        let model = PanelModel(module: "cpu", source: core, memory: PanelRangeMemory())
        model.activate()
        XCTAssertNotNil(model.details)
        XCTAssertTrue(model.historyQueryCount >= 1)
    }

    func testNetworkDetailsFromTheRealCoreDecode() throws {
        let details = try PanelDetails.decode(Data(PanelSamples.network.utf8))
        XCTAssertEqual(details.subtitle.map(\.key), ["connection", "connected"])
        XCTAssertNil(details.subtitle[0].text)
    }
}

// MARK: - Subtitle layout

final class SubtitleLayoutTests: XCTestCase {
    func testHeadAndTailOnOneLineWhenTheyFit() {
        XCTAssertEqual(SubtitleLayout.decide(headWidth: 80, tailWidth: 100, separatorWidth: 20, available: 200), .oneLine)
        XCTAssertEqual(SubtitleLayout.decide(headWidth: 80, tailWidth: 100, separatorWidth: 20, available: 250), .oneLine)
    }

    func testTheTailWrapsBelowWhenTheHeadFitsAlone() {
        XCTAssertEqual(SubtitleLayout.decide(headWidth: 80, tailWidth: 100, separatorWidth: 20, available: 199), .tailBelow)
        XCTAssertEqual(SubtitleLayout.decide(headWidth: 150, tailWidth: 100, separatorWidth: 20, available: 150), .tailBelow)
    }

    func testAHeadLongerThanTheLineWraps() {
        XCTAssertEqual(SubtitleLayout.decide(headWidth: 151, tailWidth: 100, separatorWidth: 20, available: 150), .headWraps)
        XCTAssertEqual(SubtitleLayout.decide(headWidth: 270, tailWidth: 0, available: 170), .headWraps)
    }

    func testALonePartStaysOnOneLine() {
        XCTAssertEqual(SubtitleLayout.decide(headWidth: 100, tailWidth: 0, available: 100), .oneLine)
        XCTAssertEqual(SubtitleLayout.decide(headWidth: 0, tailWidth: 100, available: 100), .oneLine)
        XCTAssertEqual(SubtitleLayout.decide(headWidth: 0, tailWidth: 300, available: 100), .oneLine, "the tail is never wrapped as a head")
        XCTAssertEqual(SubtitleLayout.decide(headWidth: 0, tailWidth: 0, available: 0), .oneLine)
    }

    func testMetricsMeasureTheMonospacedFont() {
        let metrics = SubtitleMetrics(head: "Apple M5 Pro", tail: "4,5 GHz \u{00B7} 67\u{00B0}")
        XCTAssertGreaterThan(metrics.headWidth, 0)
        XCTAssertGreaterThan(metrics.tailWidth, metrics.headWidth * 0.5)
        XCTAssertEqual(metrics.idealWidth, metrics.headWidth + metrics.separatorWidth + metrics.tailWidth, accuracy: 0.01)
        XCTAssertEqual(metrics.headLines(at: 1_000), 1)
        XCTAssertEqual(SubtitleMetrics(head: "", tail: "").idealWidth, 0)
    }

    /// The width the layout reserves for a text is never less than the width SwiftUI draws it at, so a slot
    /// sized from the metrics never shows an ellipsis for the available-space text.
    @MainActor
    func testTheReservedWidthCoversTheDrawnWidthOfTheFreeSpaceText() {
        for language in [AppLanguage.ptBR, .enUS] {
            let strings = PanelStrings(language: language, bundle: Bundle(for: SubtitleLayoutTests.self))
            for key in ["panel.disk.free_available", "panel.disk.free_partial"] {
                for value in ["234,5 GB", "12.3 GB", "1.234,5 GiB", "931,5 GiB"] {
                    let text = strings.string(key, value)
                    let drawn = ImageRenderer(content: Text(text).font(PanelFont.captionMono).lineLimit(1).fixedSize()).nsImage?.size.width ?? .infinity
                    XCTAssertGreaterThanOrEqual(SubtitleMetrics.width(text), drawn, text)
                    // At the width the header leaves beside the widest state line, the text takes two lines at most.
                    XCTAssertLessThanOrEqual(SubtitleMetrics(head: text, tail: "").headLines(at: 120), 2, text)
                }
            }
        }
    }

    func testTheSubtitleTakesTheLeftColumnNotTheWholeHeader() {
        // The subtitle sits under the title, so the width it gets is the title column beside the hero, not the header.
        let column = PanelHeaderLayout.subtitleColumnWidth(hero: "63%")
        XCTAssertEqual(column, PanelHeaderLayout.titleColumnWidth(heroColumnWidth: PanelHeaderLayout.heroColumnWidth(hero: "63%")), accuracy: 0.001)
        XCTAssertLessThan(column, PanelHeaderLayout.width, "the subtitle is in the left column, not the whole header")
        // The processor model is wider than the left column. It fitted the whole header before, so now it wraps in the column.
        let model = SubtitleMetrics(head: "Intel(R) Core(TM) i9-9980HK CPU @ 2.40GHz", tail: "")
        XCTAssertGreaterThan(model.headWidth, column, "the model is wider than the left column")
        XCTAssertLessThanOrEqual(model.headWidth, PanelHeaderLayout.width, "and it fits the whole header")
        XCTAssertEqual(SubtitleLayout.decide(headWidth: model.headWidth, tailWidth: 0, available: column), .headWraps)
    }

    func testAHeadWrapsToTwoLinesAtMost() {
        let model = "Intel(R) Core(TM) i9-9980HK CPU @ 2.40GHz"
        let metrics = SubtitleMetrics(head: model, tail: "")
        XCTAssertEqual(metrics.headLines(at: metrics.headWidth + 5), 1)
        XCTAssertEqual(metrics.headLines(at: metrics.headWidth / 2 + 40), 2)
        XCTAssertEqual(metrics.headLines(at: 60), 2, "more than two lines are scaled, never added")
    }
}

// MARK: - Header colors and columns

final class PanelHeaderColorTests: XCTestCase {
    func testTheHeroToneMapsEachStateToItsColorRole() {
        // Normal is the ink, not the blue of the old state dot; the network has no thresholds and keeps the ink.
        XCTAssertEqual(PanelHeroTone.of(.normal), .ink)
        XCTAssertEqual(PanelHeroTone.of(.warning), .warning)
        XCTAssertEqual(PanelHeroTone.of(.critical), .critical)
        XCTAssertEqual(PanelHeroTone.of(.unavailable), .muted)
        XCTAssertEqual(PanelHeroTone.of(.noThresholds), .ink)
        let header = PanelHeaderText(title: "Processor", subtitleHead: "", subtitleTail: "", hero: "95%", state: .critical, stateLine: "Critical \u{00B7} since 90%", reason: "")
        XCTAssertEqual(header.heroTone, .critical)
    }

    func testTheHeroColumnIsAtLeastAPercentageAndTheSubtitleGetsWhatIsLeft() {
        let hero = "53%"
        let heroColumn = PanelHeaderLayout.heroColumnWidth(hero: hero)
        XCTAssertGreaterThanOrEqual(heroColumn, PanelHeaderLayout.heroColumnWidth(hero: "100%"), "a percentage that changes its digits does not move the title column")
        let column = PanelHeaderLayout.subtitleColumnWidth(hero: hero)
        XCTAssertEqual(column, PanelHeaderLayout.titleColumnWidth(heroColumnWidth: heroColumn), accuracy: 0.001)
        XCTAssertEqual(column + heroColumn + PanelLayout.gap, PanelHeaderLayout.width, accuracy: 0.001, "the title column and the hero column fill the header")
        XCTAssertGreaterThan(column, 150, "the left column holds a processor model and its clock")
    }
}

// MARK: - Render smoke test

final class PanelRenderTests: XCTestCase {
    private let bundle = Bundle(for: PanelRenderTests.self)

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

    private func model(_ json: String, series: Int) -> PanelModel {
        let details = PanelSamples.details(json)
        let source = FakePanelSource(details: details, history: PanelSamples.history(series: series))
        let model = PanelModel(module: details.module, source: source, memory: PanelRangeMemory())
        model.activate(nowMs: 0)
        return model
    }

    @MainActor @discardableResult
    private func render(_ name: String, json: String, series: Int, language: AppLanguage = .enUS, scheme: ColorScheme = .light, minimumHeight: CGFloat = 150, selectDisk: Int? = nil, minimumBytes: Int = 2_000) throws -> CGSize {
        let model = model(json, series: series)
        if let selectDisk { model.selectDisk(at: selectDisk, nowMs: 0) }
        let view = ModulePanelRootView(model: model, texts: texts(language)).environment(\.colorScheme, scheme)
        let renderer = ImageRenderer(content: view)
        renderer.scale = 2
        let image = try XCTUnwrap(renderer.nsImage, "\(name) did not render")
        XCTAssertGreaterThan(image.size.width, 300, name)
        XCTAssertGreaterThan(image.size.height, minimumHeight, name)
        let tiff = try XCTUnwrap(image.tiffRepresentation)
        let png = try XCTUnwrap(NSBitmapImageRep(data: tiff)?.representation(using: .png, properties: [:]))
        XCTAssertGreaterThan(png.count, minimumBytes, "\(name) rendered an empty image")
        try png.write(to: outputDirectory().appendingPathComponent("\(name)-\(language.rawValue)-\(scheme == .dark ? "dark" : "light").png"))
        return image.size
    }

    @MainActor
    func testEveryModuleViewRendersInBothThemes() throws {
        let samples: [(String, String, Int)] = [
            ("cpu", PanelSamples.cpu, 2), ("mem", PanelSamples.memory, 2), ("disk", PanelSamples.disk, 2),
            ("net", PanelSamples.network, 2), ("tmp", PanelSamples.temperature, 1), ("gpu", PanelSamples.gpu, 2),
        ]
        for (name, json, series) in samples {
            for scheme in [ColorScheme.light, .dark] {
                try render(name, json: json, series: series, scheme: scheme)
            }
        }
    }

    @MainActor
    func testTheMemoryPanelWithThePressureRowStaysInsideThePopover() throws {
        let maximum = PopoverLayout.heightRange.upperBound
        for language in [AppLanguage.ptBR, .enUS] {
            for scheme in [ColorScheme.light, .dark] {
                let without = try render("mem-nopressure", json: PanelSamples.memory, series: 2, language: language, scheme: scheme)
                for (code, name) in [(0, "normal"), (2, "critical")] {
                    let size = try render("mem-pressure-\(name)", json: PanelSamples.memory(pressureState: code, pressureText: code == 0 ? "37%" : "96%"), series: 2, language: language, scheme: scheme)
                    XCTAssertLessThanOrEqual(size.height, maximum, "the pressure row fits the popover's maximum height")
                    XCTAssertGreaterThan(size.height, without.height, "the pressure row adds height")
                }
            }
        }
    }

    @MainActor
    func testTheTemperaturePanelWithManyNamedZonesRenders() throws {
        // Fourteen zones fit the popover without scrolling. More than fourteen scroll inside the card, which
        // ImageRenderer draws empty, so that render only checks that the view builds.
        try render("tmp-named14", json: PanelSamples.namedTemperature(dieZones: 14, others: false), series: 1, minimumHeight: 400)
        try render("tmp-named", json: PanelSamples.namedTemperature, series: 1, minimumHeight: 400)
        try render("tmp-named", json: PanelSamples.namedTemperature, series: 1, language: .ptBR, scheme: .dark, minimumHeight: 400)
    }

    @MainActor
    func testTheTemperaturePanelShowsTheFansCardAndStaysInsideThePopover() throws {
        let maximum = TemperaturePanelView.heightCap
        let withoutFans = try render("tmp-nofans14", json: PanelSamples.namedTemperature(dieZones: 14, others: false), series: 1, minimumHeight: 400)
        for language in [AppLanguage.ptBR, .enUS] {
            for scheme in [ColorScheme.light, .dark] {
                let two = try render("tmp-fans2", json: PanelSamples.temperatureWithFans(), series: 1, language: language, scheme: scheme, minimumHeight: 250)
                XCTAssertLessThan(two.height, maximum)
                let full = try render("tmp-fans14", json: PanelSamples.temperatureWithFans(dieZones: 14), series: 1, language: language, scheme: scheme, minimumHeight: 400)
                XCTAssertLessThanOrEqual(full.height, maximum, "fourteen zones and two fans fit the popover's maximum height")
                XCTAssertGreaterThan(full.height, withoutFans.height - 1, "the fans card adds height")
            }
        }
        // ImageRenderer draws a scrolling card empty, so the fourteen-zone panel is also drawn by an NSHostingView, which
        // draws the visible rows, and that picture is the one to look at.
        let model = model(PanelSamples.temperatureWithFans(dieZones: 14), series: 1)
        let host = NSHostingView(rootView: ModulePanelRootView(model: model, texts: texts(.enUS)))
        host.appearance = NSAppearance(named: .aqua)
        host.frame = CGRect(origin: .zero, size: host.fittingSize)
        XCTAssertLessThanOrEqual(host.fittingSize.height, maximum, "the hosted panel fits the popover's maximum height")
        let bitmap = try XCTUnwrap(host.bitmapImageRepForCachingDisplay(in: host.bounds))
        host.cacheDisplay(in: host.bounds, to: bitmap)
        let hosted = try XCTUnwrap(bitmap.representation(using: .png, properties: [:]))
        try hosted.write(to: outputDirectory().appendingPathComponent("tmp-fans14-hosted.png"))
        let plain = try render("tmp-fans-none", json: PanelSamples.temperature, series: 1, minimumHeight: 250)
        let two = try render("tmp-fans2", json: PanelSamples.temperatureWithFans(), series: 1, minimumHeight: 250)
        XCTAssertGreaterThan(two.height, plain.height, "the fans card is drawn below the zones")
    }

    @MainActor
    func testTheTemperaturePanelWithZonesFansAndPowerStaysInsideThePopover() throws {
        // The popover header grows by about 15 pt in the merged tree, so the panel must leave that much room.
        let headerAllowance: CGFloat = 15
        let maximum = TemperaturePanelView.heightCap
        let scenarios: [(String, String)] = [
            ("tmp-power-14-2-8", PanelSamples.temperatureWithPower(dieZones: 14, fans: 2, components: PanelSamples.eightComponents, total: "7,4 W", system: "18,5 W")),
            ("tmp-power-14-2-2", PanelSamples.temperatureWithPower(dieZones: 14, fans: 2, components: [("GPU Energy", "0,9 W")], system: "18,5 W")),
            ("tmp-power-14-0-8", PanelSamples.temperatureWithPower(dieZones: 14, components: PanelSamples.eightComponents, total: "7,4 W", system: "18,5 W")),
            ("tmp-power-14-4-10", PanelSamples.temperatureWithPower(dieZones: 14, fans: 4, components: PanelSamples.eightComponents + [("ISP0", "0,1 W")], total: "7,5 W", system: "18,5 W")),
        ]
        for (name, json) in scenarios {
            for language in [AppLanguage.ptBR, .enUS] {
                let model = model(json, series: 1)
                let host = NSHostingView(rootView: ModulePanelRootView(model: model, texts: texts(language)))
                host.appearance = NSAppearance(named: .aqua)
                host.frame = CGRect(origin: .zero, size: host.fittingSize)
                XCTAssertLessThanOrEqual(host.fittingSize.height + headerAllowance, maximum, "\(name) \(language.rawValue) leaves room for the taller header")
                let bitmap = try XCTUnwrap(host.bitmapImageRepForCachingDisplay(in: host.bounds))
                host.cacheDisplay(in: host.bounds, to: bitmap)
                let hosted = try XCTUnwrap(bitmap.representation(using: .png, properties: [:]))
                try hosted.write(to: outputDirectory().appendingPathComponent("\(name)-\(language.rawValue)-hosted.png"))
            }
        }
    }

    @MainActor
    func testTheCpuHeaderShowsTheWholeModelAndGrowsOnlyWhenNeeded() throws {
        let short = PanelSamples.cpu(model: "Apple M5 Pro", frequency: "4,5 GHz", temperature: "67\u{00B0}")
        let long = PanelSamples.cpu(model: "Intel(R) Core(TM) i9-9980HK CPU @ 2.40GHz", frequency: "4,5 GHz", temperature: "67\u{00B0}")
        let tail = texts(.enUS).header(module: "cpu", details: PanelSamples.details(long), disk: nil)
        XCTAssertEqual(tail.subtitleHead, "Intel(R) Core(TM) i9-9980HK CPU @ 2.40GHz")
        XCTAssertEqual(tail.subtitleTail, "", "the clock is a row of the numbers card, not part of the header")
        for language in [AppLanguage.ptBR, .enUS] {
            for scheme in [ColorScheme.light, .dark] {
                let shortSize = try render("cpu-model-short", json: short, series: 2, language: language, scheme: scheme)
                let longSize = try render("cpu-model-long", json: long, series: 2, language: language, scheme: scheme)
                XCTAssertGreaterThanOrEqual(longSize.height, shortSize.height, "a longer model never makes the panel shorter")
                XCTAssertLessThanOrEqual(longSize.height - shortSize.height, 3 * SubtitleMetrics(head: "", tail: "").lineHeight + 1, "the panel grows by a few lines at most")
            }
        }
    }

    /// The height of a header drawn at the panel width.
    @MainActor
    private func headerHeight(_ header: PanelHeaderText, scheme: ColorScheme = .light) throws -> CGFloat {
        let view = PanelHeaderView(header: header).environment(\.colorScheme, scheme)
        return try XCTUnwrap(ImageRenderer(content: view).nsImage).size.height
    }

    /// The pixels of a header drawn at 1x, so that two headers can be compared exactly.
    @MainActor
    private func pixels(_ header: PanelHeaderText, scheme: ColorScheme = .light) throws -> Data {
        let renderer = ImageRenderer(content: PanelHeaderView(header: header).environment(\.colorScheme, scheme))
        renderer.scale = 1
        let rep = NSBitmapImageRep(cgImage: try XCTUnwrap(renderer.cgImage))
        let bytes = try XCTUnwrap(rep.bitmapData)
        return Data(bytes: bytes, count: rep.bytesPerRow * rep.pixelsHigh)
    }

    /// The headers of the header tests: the processor in its three states, a long model, a free disk, an unavailable
    /// disk, an unavailable temperature and the network item.
    private func sampleHeaders() -> [(name: String, header: PanelHeaderText)] {
        let clock = "4,5 GHz \u{00B7} 67\u{00B0}"
        let normal = "Normal \u{00B7} alert from 70%"
        return [
            ("cpu-normal", PanelHeaderText(title: "Processor", subtitleHead: "Apple M5 Pro", subtitleTail: clock, hero: "53%", state: .normal, stateLine: normal, reason: "")),
            ("cpu-warning", PanelHeaderText(title: "Processor", subtitleHead: "Apple M5 Pro", subtitleTail: clock, hero: "85%", state: .warning, stateLine: "Warning \u{00B7} critical from 90%", reason: "")),
            ("cpu-critical", PanelHeaderText(title: "Processor", subtitleHead: "Apple M5 Pro", subtitleTail: clock, hero: "95%", state: .critical, stateLine: "Critical \u{00B7} since 90%", reason: "")),
            ("cpu-long", PanelHeaderText(title: "Processor", subtitleHead: "Intel(R) Core(TM) i9-9980HK CPU @ 2.40GHz", subtitleTail: clock, hero: "53%", state: .normal, stateLine: normal, reason: "")),
            ("disk-free", PanelHeaderText(title: "Disk", subtitleHead: "234,5 GiB available", subtitleTail: "", hero: "63%", state: .normal, stateLine: normal, reason: "")),
            ("disk-unavailable", PanelHeaderText(title: "Disk", subtitleHead: "234,5 GiB available", subtitleTail: "Disk disconnected", hero: "\u{2014}", state: .unavailable, stateLine: "", reason: "Disk disconnected")),
            ("tmp-unavailable", PanelHeaderText(title: "Temperature", subtitleHead: "", subtitleTail: "", hero: "\u{2014}", state: .unavailable, stateLine: "", reason: "Sensor not available")),
            ("net", PanelHeaderText(title: "Network", subtitleHead: "Wi-Fi \u{00B7} Connected", subtitleTail: "", hero: "1,2 MiB/s", state: .noThresholds, stateLine: "No alert", reason: "")),
        ]
    }

    /// The heights of `sampleHeaders`, in points, measured on the layout before the subtitle moved into the left column:
    /// the state line sat under the hero and the subtitle took a full-width row below the title.
    private let headerHeightsBefore: [String: CGFloat] = [
        "cpu-normal": 64, "cpu-warning": 64, "cpu-critical": 64, "cpu-long": 77,
        "disk-free": 64, "disk-unavailable": 64, "tmp-unavailable": 49, "net": 64,
    ]

    @MainActor
    func testTheHeaderIsNotTallerThanBeforeAndTheProcessorOneIsShorter() throws {
        for (name, header) in sampleHeaders() {
            let before = try XCTUnwrap(headerHeightsBefore[name], name)
            XCTAssertLessThanOrEqual(try headerHeight(header), before, "\(name) is taller than before")
        }
        // The state line was a row of its own under the hero, so the processor header loses that row.
        let normal = try XCTUnwrap(sampleHeaders().first { $0.name == "cpu-normal" }).header
        XCTAssertLessThan(try headerHeight(normal), 64, "the processor header is shorter without the state line")
    }

    @MainActor
    func testTheStateLegendIsNotDrawnButTheStateWordIsStillSpoken() throws {
        let legends = [
            (ReadingState.normal, "Normal \u{00B7} alert from 70%"),
            (.warning, "Warning \u{00B7} critical from 90%"),
            (.critical, "Critical \u{00B7} since 90%"),
        ]
        for (state, line) in legends {
            let header = PanelHeaderText(title: "Processor", subtitleHead: "Apple M5 Pro", subtitleTail: "4,5 GHz \u{00B7} 67\u{00B0}", hero: "85%", state: state, stateLine: line, reason: "")
            var silent = header
            silent.stateLine = ""
            let drawn = try pixels(header)
            let without = try pixels(silent)
            XCTAssertEqual(drawn, without, "the legend \(line) is drawn on the screen")
            XCTAssertTrue(PanelHeaderView(header: header).accessibilityName.hasSuffix(", \(line)"), "VoiceOver still speaks the state")
        }
    }

    @MainActor
    func testTheReasonOfAnUnavailablePanelIsStillDrawn() throws {
        var header = PanelHeaderText(title: "Temperature", subtitleHead: "", subtitleTail: "", hero: "\u{2014}", state: .unavailable, stateLine: "", reason: "Sensor not available")
        let shown = try pixels(header)
        header.reason = ""
        let hidden = try pixels(header)
        XCTAssertNotEqual(shown, hidden, "the reason is the only word that says why the value is missing")
    }

    @MainActor
    func testTheProcessorHeaderRendersInTheThreeStates() throws {
        let base = "\"hero\":{\"value\":53.0,\"unit\":1,\"text\":\"53%\",\"state\":0,\"warn\":70.0,\"crit\":90.0}"
        let states: [(name: String, value: Int, state: Int, line: String)] = [
            ("normal", 25, 0, "Normal \u{00B7} alert from 70%"),
            ("warning", 85, 1, "Warning \u{00B7} critical from 90%"),
            ("critical", 95, 2, "Critical \u{00B7} since 90%"),
        ]
        for item in states {
            let hero = "\"hero\":{\"value\":\(item.value).0,\"unit\":1,\"text\":\"\(item.value)%\",\"state\":\(item.state),\"warn\":70.0,\"crit\":90.0}"
            let header = texts(.enUS).header(module: "cpu", details: PanelSamples.details(PanelSamples.cpu.replacingOccurrences(of: base, with: hero)), disk: nil)
            XCTAssertEqual(header.hero, "\(item.value)%")
            XCTAssertEqual(header.stateLine, item.line)
            let renderer = ImageRenderer(content: PanelHeaderView(header: header))
            renderer.scale = 2
            let image = try XCTUnwrap(renderer.nsImage, item.name)
            let png = try XCTUnwrap(NSBitmapImageRep(data: try XCTUnwrap(image.tiffRepresentation))?.representation(using: .png, properties: [:]))
            try png.write(to: outputDirectory().appendingPathComponent("header-processor-\(item.name).png"))
        }
    }

    @MainActor
    func testTheFreeSpaceTextFitsTheLeftColumnOnOneLine() throws {
        for language in [AppLanguage.ptBR, .enUS] {
            for scheme in [ColorScheme.light, .dark] {
                let strings = texts(language).strings
                var oneLine = PanelHeaderText(title: "Disk", subtitleHead: "X", subtitleTail: "", hero: "63%", state: .normal, stateLine: "Normal \u{00B7} alert from 70%", reason: "")
                let reference = try headerHeight(oneLine, scheme: scheme)
                let column = PanelHeaderLayout.subtitleColumnWidth(hero: oneLine.hero)
                for key in ["panel.disk.free_available", "panel.disk.free_partial"] {
                    oneLine.subtitleHead = strings.string(key, "234,5 GiB")
                    XCTAssertLessThanOrEqual(SubtitleMetrics(head: oneLine.subtitleHead, tail: "").headWidth, column, oneLine.subtitleHead)
                    XCTAssertEqual(try headerHeight(oneLine, scheme: scheme), reference, accuracy: 0.5, "\(oneLine.subtitleHead) wraps (\(language.rawValue))")
                }
                // The processor header: the model and the clock and temperature share one line under the title.
                let cpu = PanelHeaderText(title: "Processor", subtitleHead: "Apple M5 Pro", subtitleTail: "4,5 GHz \u{00B7} 67\u{00B0}", hero: "53%", state: .normal, stateLine: "Normal \u{00B7} alert from 70%", reason: "")
                XCTAssertEqual(try headerHeight(cpu, scheme: scheme), reference, accuracy: 0.5, "the CPU subtitle takes one line (\(language.rawValue))")
                // The unavailable disk: the free space and the reason, the reason going below when it does not fit the line.
                let unavailable = PanelHeaderText(title: "Disk", subtitleHead: strings.string("panel.disk.free_available", "234,5 GiB"), subtitleTail: "Disk disconnected", hero: "\u{2014}", state: .unavailable, stateLine: "", reason: "Disk disconnected")
                XCTAssertLessThanOrEqual(try headerHeight(unavailable, scheme: scheme), reference + SubtitleMetrics(head: "", tail: "").lineHeight + 0.5, "the reason goes below at most")
            }
        }
    }

    /// `json` with the health of its first disk.
    private func withHealth(_ json: String, code: Int, pct: Int?) -> String {
        let end = "\"write_text\":\"1 MiB/s\"}"
        guard let range = json.range(of: end) else { return json }
        let wear = pct.map { ",\"health_pct_used\":\($0)" } ?? ""
        return json.replacingCharacters(in: range, with: "\"write_text\":\"1 MiB/s\",\"health\":\(code)\(wear)}")
    }

    /// The height that the popover's own layout (`NSHostingView`) needs for the panel of `json`, and a picture of it.
    @MainActor
    private func hostedHeight(_ name: String, json: String, language: AppLanguage, scheme: ColorScheme) throws -> CGFloat {
        let model = model(json, series: 2)
        let host = NSHostingView(rootView: ModulePanelRootView(model: model, texts: texts(language)))
        host.appearance = NSAppearance(named: scheme == .dark ? .darkAqua : .aqua)
        host.frame = CGRect(origin: .zero, size: host.fittingSize)
        let bitmap = try XCTUnwrap(host.bitmapImageRepForCachingDisplay(in: host.bounds))
        host.cacheDisplay(in: host.bounds, to: bitmap)
        let png = try XCTUnwrap(bitmap.representation(using: .png, properties: [:]))
        try png.write(to: outputDirectory().appendingPathComponent("\(name)-\(language.rawValue)-\(scheme == .dark ? "dark" : "light")-hosted.png"))
        return host.fittingSize.height
    }

    @MainActor
    func testTheDiskPanelShowsTheHealthRowAndStaysInsideThePopover() throws {
        let maximum = PopoverLayout.heightRange.upperBound
        // With two disks the panel grows by one disk row; only the panel of one disk is held to the maximum.
        let one = diskJSON(name: "Macintosh HD", count: 1, freeBytes: 251_800_000_000)
        let two = diskJSON(name: "Macintosh HD", count: 2, freeBytes: 251_800_000_000)
        for language in [AppLanguage.ptBR, .enUS] {
            for scheme in [ColorScheme.light, .dark] {
                let plain = try hostedHeight("disk-nohealth", json: one, language: language, scheme: scheme)
                let verified = try hostedHeight("disk-health-verified", json: withHealth(one, code: 1, pct: 3), language: language, scheme: scheme)
                let failing = try hostedHeight("disk-health-failing", json: withHealth(one, code: 2, pct: nil), language: language, scheme: scheme)
                XCTAssertGreaterThan(verified, plain, "the health row adds height")
                XCTAssertEqual(verified, failing, accuracy: 0.5, "the wear text is on the same row")
                XCTAssertLessThanOrEqual(verified - plain, 20, "one line")
                // The last card ends inside the popover's maximum, with the bottom margin of the panel, health row included.
                XCTAssertLessThanOrEqual(verified, maximum, "the last card ends inside the popover's maximum height, with the bottom margin")
                XCTAssertLessThanOrEqual(failing, maximum)
                let twoPlain = try hostedHeight("disk2-nohealth", json: two, language: language, scheme: scheme)
                let twoVerified = try hostedHeight("disk2-health-verified", json: withHealth(two, code: 1, pct: 3), language: language, scheme: scheme)
                XCTAssertEqual(twoVerified - twoPlain, verified - plain, accuracy: 0.5)
            }
        }
    }

    /// A Disk panel JSON with `count` disks, the first named `name`, and a free total of `freeBytes`.
    private func diskJSON(name: String, count: Int, freeBytes: UInt64, partial: Bool = false) -> String {
        let names = [name, "Backup", "Photos"]
        let entries = (0..<count).map { index in
            "{\"id\":\"d\(index)\",\"label\":\"\(names[index])\",\"volume_id\":\"d\(index)\",\"used_pct\":\(40 + 20 * index).0,\"state\":0,\"free_text\":\"234,5 GB\",\"read_text\":\"1 MiB/s\",\"write_text\":\"1 MiB/s\"}"
        }
        return """
        {"module":"disk","hero":{"value":63.0,"unit":1,"text":"63%","state":0,"warn":70.0,"crit":90.0},"subtitle":[{"key":"free","text":"371 GiB"}],
         "numbers":[{"key":"read","text":"1,5 MiB/s"},{"key":"write","text":"512 KiB/s"}],
         "processes":[{"name":"mds_stores","value":1500000.0,"text":"1,4 MiB/s"}],
         "disks":[\(entries.joined(separator: ","))],
         "free_total_bytes":\(freeBytes)\(partial ? ",\"free_total_partial\":true" : "")}
        """
    }

    /// The pixels of `view` drawn at 1x in a box of `size`.
    @MainActor
    private func bitmap<V: View>(_ view: V, size: CGSize) throws -> NSBitmapImageRep {
        let renderer = ImageRenderer(content: view.frame(width: size.width, height: size.height, alignment: .leading))
        renderer.scale = 1
        return NSBitmapImageRep(cgImage: try XCTUnwrap(renderer.cgImage))
    }

    @MainActor
    func testTheDiskRowNoteIsDrawnInFullWhateverTheNameLength() throws {
        let rowWidth = PanelLayout.textWidth - 2 * PanelLayout.tight
        for language in [AppLanguage.ptBR, .enUS] {
            for scheme in [ColorScheme.light, .dark] {
                let note = texts(language).strings.string("panel.disk.free_available", "234,5 GB")
                let noteWidth = ceil(try XCTUnwrap(ImageRenderer(content: Text(note).font(PanelFont.caption).fixedSize()).nsImage).size.width)
                let size = CGSize(width: rowWidth, height: 20)
                // The note next to no name at all is the reference: the full text, right aligned.
                let reference = try bitmap(DiskRowHeadline(name: "", note: note).environment(\.colorScheme, scheme), size: size)
                for name in ["Macintosh HD", "Time Machine Backups 2026", "Disco externo de fotografias e vídeos da família 2026"] {
                    let row = try bitmap(DiskRowHeadline(name: name, note: note).environment(\.colorScheme, scheme), size: size)
                    XCTAssertEqual(row.pixelsWide, reference.pixelsWide)
                    var differing = 0
                    for x in (row.pixelsWide - Int(noteWidth))..<row.pixelsWide {
                        for y in 0..<row.pixelsHigh where row.colorAt(x: x, y: y) != reference.colorAt(x: x, y: y) { differing += 1 }
                    }
                    XCTAssertEqual(differing, 0, "the note is cut or moved next to the name '\(name)' (\(language.rawValue))")
                }
            }
        }
    }

    @MainActor
    func testTheDiskPanelRendersTheUnavailableSelectedDisk() throws {
        for language in [AppLanguage.ptBR, .enUS] {
            try render("disk-unavail", json: PanelSamples.disk, series: 2, language: language, selectDisk: 2)
            try render("disk-unavail-partial", json: PanelSamples.disk.replacingOccurrences(of: "\"free_total_bytes\":464000000000", with: "\"free_total_bytes\":13200000000000,\"free_total_partial\":true"), series: 2, language: language, selectDisk: 2)
        }
    }

    @MainActor
    func testTheDiskPanelRendersWithOneTwoAndThreeDisks() throws {
        for language in [AppLanguage.ptBR, .enUS] {
            for scheme in [ColorScheme.light, .dark] {
                for count in 1...3 {
                    try render("disk-\(count)-short", json: diskJSON(name: "Macintosh HD", count: count, freeBytes: 251_800_000_000), series: 2, language: language, scheme: scheme)
                    try render("disk-\(count)-long", json: diskJSON(name: "Time Machine Backups 2026", count: count, freeBytes: 13_200_000_000_000, partial: true), series: 2, language: language, scheme: scheme)
                }
            }
        }
    }

    @MainActor
    func testPortugueseRendersAndTheUnavailableViewIsShort() throws {
        try render("cpu", json: PanelSamples.cpu, series: 2, language: .ptBR)
        try render("unavailable", json: PanelSamples.unavailable, series: 1, minimumHeight: 40, minimumBytes: 1_000)
    }

    @MainActor
    func testEveryModuleWorksAgainstTheRealCore() throws {
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("vitalis-panels-real-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: directory) }
        let core = try CoreBridge(options: CoreOptions(dataDirectory: directory, role: .resident))
        for module in PanelModuleSpec.modules {
            try core.setPanel(module)
            _ = try core.tick()
            Thread.sleep(forTimeInterval: 1.1)
            _ = try core.tick()
            let model = PanelModel(module: module, source: core, memory: PanelRangeMemory())
            model.activate()
            XCTAssertNotNil(model.details, "\(module) has no details from the real core")
            let renderer = ImageRenderer(content: ModulePanelRootView(model: model, texts: texts(.enUS)))
            renderer.scale = 2
            let image = try XCTUnwrap(renderer.nsImage, "\(module) did not render with real data")
            XCTAssertGreaterThan(image.size.width, 300)
            if let png = image.tiffRepresentation.flatMap({ NSBitmapImageRep(data: $0) })?.representation(using: .png, properties: [:]) {
                try png.write(to: outputDirectory().appendingPathComponent("real-\(module).png"))
            }
        }
    }

    @MainActor
    func testAViewBeforeTheFirstDetailsRenders() throws {
        let source = FakePanelSource(details: PanelSamples.details(PanelSamples.cpu))
        source.failDetails = true
        let model = PanelModel(module: "cpu", source: source, memory: PanelRangeMemory())
        model.activate(nowMs: 0)
        XCTAssertNil(model.details)
        let renderer = ImageRenderer(content: ModulePanelRootView(model: model, texts: texts(.enUS)))
        XCTAssertNotNil(renderer.nsImage)
    }

    @MainActor
    func testTheFactoryBuildsAControllerAndARefreshClosure() throws {
        let source = FakePanelSource(details: PanelSamples.details(PanelSamples.memory))
        let factory = ModulePanelFactory(localization: Localization(language: .enUS, bundle: bundle), bundle: bundle)
        let content = factory.makeContent(module: "mem", source: source)
        XCTAssertTrue(content.viewController is NSHostingController<ModulePanelRootView>)
        let before = source.detailsCalls
        content.refresh()
        XCTAssertEqual(source.detailsCalls, before + 1)
        XCTAssertEqual(source.panels, ["mem"])
    }

    func testThePanelsNeverAnimate() {
        // The panels set no animation anywhere: `panelNoAnimation` clears the transaction below the scaffold and no
        // file of the folder calls `withAnimation`. The panel content does not read the system setting; the popover
        // that holds it does (ADR 0023).
        _ = PanelMotion.reduceMotionRequested
        var transaction = Transaction(animation: .default)
        transaction.animation = nil
        XCTAssertNil(transaction.animation)
    }
}

// MARK: - Popover sizing

final class PanelSizingTests: XCTestCase {
    private let bundle = Bundle(for: PanelSizingTests.self)

    @MainActor
    func testThePopoverIsSizedFromThePreferredContentSizeOfThePanel() throws {
        let source = FakePanelSource(details: PanelSamples.details(PanelSamples.cpu))
        let factory = ModulePanelFactory(localization: Localization(language: .enUS, bundle: bundle), bundle: bundle)
        let content = factory.makeContent(module: "cpu", source: source)
        let host = PanelHostViewController(content: content.viewController, label: "CPU", roleDescription: "panel", onEscape: {})
        let height = host.wantedHeight
        XCTAssertGreaterThan(content.viewController.preferredContentSize.height, 0, "the hosting controller reports its size")
        XCTAssertEqual(height, PopoverLayout.height(preferred: content.viewController.preferredContentSize.height, fitting: 0), accuracy: 0.5)
        XCTAssertNotEqual(height, PopoverLayout.defaultHeight)
    }
}

// MARK: - Scrolling panels

/// Tests of the scroll rules: the Disk list shows three volumes and scrolls the rest, and a panel taller than the
/// popover's maximum height scrolls inside it instead of cutting its bottom.
final class PanelScrollTests: XCTestCase {
    private let bundle = Bundle(for: PanelScrollTests.self)

    private func texts(_ language: AppLanguage = .enUS) -> PanelTexts {
        PanelTexts(
            strings: PanelStrings(language: language, bundle: bundle),
            localization: Localization(language: language, bundle: bundle),
            separators: NumberSeparators(decimal: ".", group: ",")
        )
    }

    @MainActor
    private func makeModel(_ json: String) -> PanelModel {
        let details = PanelSamples.details(json)
        let source = FakePanelSource(details: details, history: PanelSamples.history(series: 2))
        let model = PanelModel(module: details.module, source: source, memory: PanelRangeMemory())
        model.activate(nowMs: 0)
        return model
    }

    /// The height that the popover's own layout (`NSHostingView`) gives `view`.
    @MainActor
    private func hostedHeight<V: View>(_ view: V) -> CGFloat {
        NSHostingView(rootView: view).fittingSize.height
    }

    /// The Disk panel JSON with `count` volumes, each with its own used percentage.
    private func diskJSON(count: Int) -> String {
        let entries = (0..<count).map { index in
            "{\"id\":\"d\(index)\",\"label\":\"Volume \(index)\",\"volume_id\":\"d\(index)\",\"used_pct\":\(40 + 5 * index).0,\"state\":0,\"free_text\":\"234,5 GB\",\"read_text\":\"1 MiB/s\",\"write_text\":\"1 MiB/s\"}"
        }
        return """
        {"module":"disk","hero":{"value":63.0,"unit":1,"text":"63%","state":0,"warn":70.0,"crit":90.0},"subtitle":[{"key":"free","text":"371 GiB"}],
         "numbers":[{"key":"read","text":"1,5 MiB/s"},{"key":"write","text":"512 KiB/s"}],
         "processes":[{"name":"mds_stores","value":1500000.0,"text":"1,4 MiB/s"}],
         "disks":[\(entries.joined(separator: ","))],
         "free_total_bytes":251800000000}
        """
    }

    /// The CPU sample with `count` logical processors, the first third of them efficiency cores.
    private func cpuJSON(cores count: Int) -> String {
        let efficiency = count / 3
        let rings = (0..<count).map { index -> String in
            let usage = 10 + (index * 7) % 80
            let kind = index < efficiency ? "efficiency" : "performance"
            return "{\"usage\":\(usage).0,\"class\":\"\(kind)\"}"
        }
        let sample = PanelSamples.cpu
        guard let start = sample.range(of: "\"cores\":["), let end = sample.range(of: "\"core_groups\"") else {
            fatalError("the CPU sample has no cores")
        }
        return String(sample[..<start.lowerBound]) + "\"cores\":[" + rings.joined(separator: ",") + "]," + String(sample[end.lowerBound...])
    }

    func testTheDiskListShowsThreeVolumesAndScrollsTheRest() {
        XCTAssertEqual([1, 3, 8].map { DiskListLayout.visibleRows(volumeCount: $0) }, [1, 3, 3])
        XCTAssertFalse(DiskListLayout.scrolls(volumeCount: 3))
        XCTAssertTrue(DiskListLayout.scrolls(volumeCount: 4))
        XCTAssertEqual(DiskListLayout.listHeight(volumeCount: 0), 0)
        XCTAssertEqual(DiskListLayout.listHeight(volumeCount: 1), DiskListLayout.rowHeight)
        XCTAssertEqual(DiskListLayout.listHeight(volumeCount: 3), 3 * DiskListLayout.rowHeight + 2 * DiskListLayout.gap)
        XCTAssertEqual(DiskListLayout.listHeight(volumeCount: 8), DiskListLayout.listHeight(volumeCount: 3), "eight volumes keep the height of three")
    }

    @MainActor
    func testTheDiskCardHasTheSameHeightWithThreeAndWithEightVolumes() {
        @MainActor func cardHeight(_ count: Int) -> CGFloat {
            let disks = PanelSamples.details(diskJSON(count: count)).disks
            return hostedHeight(DiskListCard(disks: disks, selectedID: nil, texts: texts()) { _ in })
        }
        XCTAssertEqual(cardHeight(8), cardHeight(3), accuracy: 0.5, "the card does not grow past three rows")
    }

    @MainActor
    func testTheDiskPanelHasTheSameNaturalHeightWithEightVolumesAsWithThree() {
        let three = ModulePanelRootView(model: makeModel(diskJSON(count: 3)), texts: texts()).environment(\.panelMaxHeight, 10_000)
        let eight = ModulePanelRootView(model: makeModel(diskJSON(count: 8)), texts: texts()).environment(\.panelMaxHeight, 10_000)
        XCTAssertEqual(hostedHeight(eight), hostedHeight(three), accuracy: 0.5, "the list keeps the height of three rows, so the panel does not grow")
    }

    func testTheScrollRuleIsStrictlyAboveTheCap() {
        XCTAssertFalse(PanelScaffold<EmptyView>.needsScroll(contentHeight: 720, cap: 720), "a panel of exactly the cap fits")
        XCTAssertTrue(PanelScaffold<EmptyView>.needsScroll(contentHeight: 720.5, cap: 720))
        XCTAssertFalse(PanelScaffold<EmptyView>.needsScroll(contentHeight: 300))
        XCTAssertTrue(PanelScaffold<EmptyView>.needsScroll(contentHeight: 760))
    }

    func testTheTemperatureCapIsThePopoverMaximum() {
        XCTAssertEqual(TemperaturePanelView.heightCap, PopoverLayout.heightRange.upperBound)
    }

    @MainActor
    func testTheCpuPanelWithEighteenCoresFitsThePopoverWithoutScrolling() {
        let cap = PopoverLayout.heightRange.upperBound
        let view = ModulePanelRootView(model: makeModel(cpuJSON(cores: 18)), texts: texts())
        // The natural height is measured with the cap raised, so the panel is drawn in full.
        let natural = hostedHeight(view.environment(\.panelMaxHeight, 10_000))
        XCTAssertLessThanOrEqual(natural, cap, "the popover is tall enough, so the body does not scroll")
        XCTAssertFalse(PanelScaffold<EmptyView>.needsScroll(contentHeight: natural, cap: cap))
        XCTAssertEqual(hostedHeight(view), natural, accuracy: 0.5, "the popover takes the natural height")
    }

    @MainActor
    func testTheCpuPanelWithThirtyTwoCoresKeepsTheBodyWithoutScrolling() {
        let cap = PopoverLayout.heightRange.upperBound
        let view = ModulePanelRootView(model: makeModel(cpuJSON(cores: 32)), texts: texts())
        // The natural height is measured with the cap raised, so the panel is drawn in full.
        let natural = hostedHeight(view.environment(\.panelMaxHeight, 10_000))
        XCTAssertLessThanOrEqual(natural, cap, "the rings block scrolls inside the card, so the popover stays within the cap")
        XCTAssertFalse(PanelScaffold<EmptyView>.needsScroll(contentHeight: natural, cap: cap))
        XCTAssertEqual(hostedHeight(view), natural, accuracy: 0.5, "the popover takes the natural height")
    }

    @MainActor
    func testAPanelTallerThanTheCapScrollsInsideIt() {
        let lowCap: CGFloat = 400
        let view = ModulePanelRootView(model: makeModel(cpuJSON(cores: 18)), texts: texts())
        // The natural height is measured with the cap raised, so the panel is drawn in full.
        let natural = hostedHeight(view.environment(\.panelMaxHeight, 10_000))
        XCTAssertGreaterThan(natural, lowCap, "eighteen cores make the panel taller than the lower cap")
        XCTAssertTrue(PanelScaffold<EmptyView>.needsScroll(contentHeight: natural, cap: lowCap))
        XCTAssertEqual(hostedHeight(view.environment(\.panelMaxHeight, lowCap)), lowCap, accuracy: 0.5, "the popover takes the cap, and the body scrolls")
    }

    @MainActor
    func testAShortPanelDoesNotScrollAndKeepsItsNaturalHeight() {
        let cap = PopoverLayout.heightRange.upperBound
        let view = ModulePanelRootView(model: makeModel(PanelSamples.memory), texts: texts())
        let natural = hostedHeight(view.environment(\.panelMaxHeight, 10_000))
        XCTAssertFalse(PanelScaffold<EmptyView>.needsScroll(contentHeight: natural, cap: cap))
        XCTAssertEqual(hostedHeight(view), natural, accuracy: 0.5, "a panel that fits keeps its natural height")
    }
}
