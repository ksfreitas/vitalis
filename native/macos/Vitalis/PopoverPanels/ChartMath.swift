import CoreGraphics
import Foundation

// Pure geometry of the panel history charts. It mirrors native/windows/Platform/ChartGeometry.cpp, which
// tests.exe checks on Windows, and draws nothing: `ChartCanvas` paints the result. Coordinates are points.
//
// Rules (design ModuleDetails, GpuPanel, HoverDetail):
// - Stacked bars (processor, memory, temperature): the first series sits at the bottom, the next ones stack.
// - Mirrored bars (disk, network): the first series grows up from the zero line, the second down, one scale.
// - Lines (GPUs): overlapping lines, one per series.
// - A gap is a sample whose average is NaN: it draws no bar and breaks a line. A gap is never interpolated.
// - Percent charts use the fixed axis 0 to 100; other units use the nice ceiling of the peak.
// - Bucket i is centered in slot i of the plot: slot width = plot width / bucket count.

/// How the series of a chart are drawn.
enum PanelChartKind: Equatable {
    case stackedBars
    case mirroredBars
    case lines
}

/// How the value axis is scaled.
enum PanelAxisUnit: Equatable {
    /// Fixed 0 to 100.
    case percent
    /// The nice ceiling of the data.
    case other
}

/// One bucket of history: the average and the maximum over the bucket. A NaN average is a gap.
struct ChartSample: Equatable {
    var avg: Float
    var max: Float

    var isGap: Bool { avg.isNaN }

    static let gap = ChartSample(avg: .nan, max: .nan)
}

/// One series of a chart: its samples, oldest first, and its color slot (0 is series-a, 5 is series-f).
struct ChartSeriesData: Equatable {
    var samples: [ChartSample]
    var colorSlot: Int
}

/// A bar: one series in one bucket.
struct ChartBar: Equatable {
    var series: Int
    var sample: Int
    var rect: CGRect
    var colorSlot: Int
}

/// One unbroken run of a line. A lone point is a run of one.
struct ChartLineRun: Equatable {
    var series: Int
    var firstSample: Int
    var colorSlot: Int
    var points: [CGPoint]
}

/// The geometry of a chart for one plot size.
struct ChartGeometry: Equatable {
    var plot: CGRect
    var kind: PanelChartKind
    /// Buckets across the plot: the longest series.
    var sampleCount = 0
    /// Value at the top of the plot, always above 0.
    var axisMax: Float = 1
    var slotWidth: CGFloat = 0
    var barWidth: CGFloat = 0
    /// The zero line of a mirrored chart or the 50% guide of a line chart.
    var referenceY: CGFloat?
    var bars: [ChartBar] = []
    var lines: [ChartLineRun] = []
}

enum ChartMath {
    /// Space between bars, at most a fifth of the slot.
    static let barGap: CGFloat = 1
    /// Empty band at the top and the bottom of a mirrored chart.
    static let mirrorInset: CGFloat = 2
    /// Stroke of a line.
    static let lineWidth: CGFloat = 1.5
    /// Opacity of the fill under a line.
    static let lineFillOpacity = 0.14
    /// Buckets across the plot of a panel chart.
    static let barCount: UInt32 = 60
    /// Height of the plot in points (design: 96).
    static let plotHeight: CGFloat = 96
    /// Line series take the GPU colors in the design order: series-d, series-a, series-c, series-f.
    static let lineSlots = [3, 0, 2, 5]

    // MARK: Axis

    /// The nice maximum of a rate axis: 1, 2, 2.5, 5 or 10 times a power of ten, the smallest that holds
    /// `value`. A value that is not positive or not finite gives 1.
    static func niceCeiling(_ value: Float) -> Float {
        guard value > 0, value.isFinite else { return 1 }
        let magnitude = pow(10.0, floor(log10(Double(value))))
        let mantissa = Double(value) / magnitude
        for step in [1.0, 2.0, 2.5, 5.0, 10.0] where mantissa <= step * (1 + 1e-6) {
            return Float(step * magnitude)
        }
        return Float(10 * magnitude)
    }

    /// The axis maximum from the data. Percent charts use 100. Other charts use the nice ceiling of the
    /// peak: the largest stacked total of one bucket (stacked bars), or the largest value of any series.
    /// Gaps are ignored and a negative value counts as zero. `floor` is the smallest maximum of a rate axis, so a
    /// nearly idle disk or network does not fill the chart with noise.
    static func axisMax(kind: PanelChartKind, unit: PanelAxisUnit, series: [ChartSeriesData], floor: Float = 0) -> Float {
        if unit == .percent { return 100 }
        var peak: Float = 0
        if kind == .stackedBars {
            let count = series.map(\.samples.count).max() ?? 0
            for index in 0..<count {
                var total: Float = 0
                for item in series where index < item.samples.count && !item.samples[index].isGap {
                    total += Swift.max(0, item.samples[index].avg)
                }
                peak = Swift.max(peak, total)
            }
        } else {
            for item in series {
                for sample in item.samples where !sample.isGap {
                    peak = Swift.max(peak, sample.avg)
                }
            }
        }
        return Swift.max(niceCeiling(peak), floor)
    }

    // MARK: Geometry

    /// The color slot of series `index`: an explicit slot wins, lines fall back to the GPU order.
    static func slot(of series: ChartSeriesData, kind: PanelChartKind, index: Int) -> Int {
        if series.colorSlot >= 0 { return series.colorSlot }
        if kind == .lines && index < lineSlots.count { return lineSlots[index] }
        return index % 6
    }

    /// Computes the bars or the lines of a chart for `plot`.
    static func geometry(kind: PanelChartKind, plot: CGRect, axisMax: Float, series: [ChartSeriesData]) -> ChartGeometry {
        var geometry = ChartGeometry(plot: plot, kind: kind)
        geometry.sampleCount = series.map(\.samples.count).max() ?? 0
        geometry.axisMax = (axisMax > 0 && axisMax.isFinite) ? axisMax : 1
        if geometry.sampleCount > 0 && plot.width > 0 {
            geometry.slotWidth = plot.width / CGFloat(geometry.sampleCount)
            geometry.barWidth = geometry.slotWidth - Swift.min(barGap, 0.2 * geometry.slotWidth)
        }
        if kind != .stackedBars {
            geometry.referenceY = plot.minY + plot.height / 2
        }
        guard geometry.sampleCount > 0, plot.width > 0, plot.height > 0 else { return geometry }
        switch kind {
        case .stackedBars: addStackedBars(&geometry, series: series)
        case .mirroredBars: addMirroredBars(&geometry, series: series)
        case .lines: addLines(&geometry, series: series)
        }
        return geometry
    }

    private static func barLeft(_ geometry: ChartGeometry, sample: Int) -> CGFloat {
        geometry.plot.minX + CGFloat(sample) * geometry.slotWidth + (geometry.slotWidth - geometry.barWidth) / 2
    }

    private static func addStackedBars(_ geometry: inout ChartGeometry, series: [ChartSeriesData]) {
        let plot = geometry.plot
        let axis = CGFloat(geometry.axisMax)
        for index in 0..<geometry.sampleCount {
            var stacked: CGFloat = 0
            for (k, item) in series.enumerated() {
                guard index < item.samples.count, !item.samples[index].isGap else { continue }
                let before = stacked
                let after = Swift.min(axis, before + CGFloat(Swift.max(0, item.samples[index].avg)))
                stacked = after
                guard after > before else { continue }
                let left = barLeft(geometry, sample: index)
                let rect = CGRect(
                    x: left,
                    y: plot.maxY - after / axis * plot.height,
                    width: geometry.barWidth,
                    height: (after - before) / axis * plot.height
                )
                geometry.bars.append(ChartBar(series: k, sample: index, rect: rect, colorSlot: slot(of: item, kind: .stackedBars, index: k)))
            }
        }
    }

    private static func addMirroredBars(_ geometry: inout ChartGeometry, series: [ChartSeriesData]) {
        let plot = geometry.plot
        let half = Swift.max(0, plot.height / 2 - mirrorInset)
        let zeroY = geometry.referenceY ?? plot.midY
        let axis = CGFloat(geometry.axisMax)
        for index in 0..<geometry.sampleCount {
            var belowUsed: CGFloat = 0
            for (k, item) in series.enumerated() {
                guard index < item.samples.count, !item.samples[index].isGap else { continue }
                let value = CGFloat(Swift.min(Swift.max(item.samples[index].avg, 0), geometry.axisMax))
                var length = Swift.min(value / axis * half, half)
                let left = barLeft(geometry, sample: index)
                let colorSlot = slot(of: item, kind: .mirroredBars, index: k)
                if k == 0 {
                    guard length > 0 else { continue }
                    let rect = CGRect(x: left, y: zeroY - length, width: geometry.barWidth, height: length)
                    geometry.bars.append(ChartBar(series: k, sample: index, rect: rect, colorSlot: colorSlot))
                } else {
                    length = Swift.min(length, half - belowUsed)
                    guard length > 0 else { continue }
                    let rect = CGRect(x: left, y: zeroY + belowUsed, width: geometry.barWidth, height: length)
                    belowUsed += length
                    geometry.bars.append(ChartBar(series: k, sample: index, rect: rect, colorSlot: colorSlot))
                }
            }
        }
    }

    private static func addLines(_ geometry: inout ChartGeometry, series: [ChartSeriesData]) {
        let plot = geometry.plot
        let axis = CGFloat(geometry.axisMax)
        for (k, item) in series.enumerated() {
            let colorSlot = slot(of: item, kind: .lines, index: k)
            var run: ChartLineRun?
            for index in 0..<geometry.sampleCount {
                if index >= item.samples.count || item.samples[index].isGap {
                    if let finished = run { geometry.lines.append(finished) }
                    run = nil
                    continue
                }
                if run == nil {
                    run = ChartLineRun(series: k, firstSample: index, colorSlot: colorSlot, points: [])
                }
                let value = CGFloat(Swift.min(Swift.max(item.samples[index].avg, 0), geometry.axisMax))
                let x = plot.minX + CGFloat(index) * geometry.slotWidth + geometry.slotWidth / 2
                run?.points.append(CGPoint(x: x, y: plot.maxY - value / axis * plot.height))
            }
            if let finished = run { geometry.lines.append(finished) }
        }
    }

    // MARK: Hit testing

    /// The bucket whose slot holds `x` (points from the left of the plot), clamped to the first and the last
    /// bucket; nil outside the plot or when the chart has no buckets.
    static func bucketIndex(at x: CGFloat, sampleCount: Int, width: CGFloat) -> Int? {
        guard sampleCount > 0, width > 0, x.isFinite, x >= 0, x <= width else { return nil }
        let slot = (x / (width / CGFloat(sampleCount))).rounded(.down)
        return Swift.min(Swift.max(Int(slot), 0), sampleCount - 1)
    }

    /// The center x of bucket `index` in a plot of `width` points.
    static func bucketCenterX(index: Int, sampleCount: Int, width: CGFloat) -> CGFloat {
        guard sampleCount > 0 else { return 0 }
        return (CGFloat(index) + 0.5) * width / CGFloat(sampleCount)
    }

    // MARK: Peak

    /// The period peak of a chart. Stacked charts: the largest bucket total of the bucket maxima, skipping a
    /// bucket without a finite value. Other charts: the largest period peak of the series. Nil when there is none.
    static func periodPeak(kind: PanelChartKind, series: [ChartSeriesData], peaks: [Float]) -> Float? {
        var found: Float?
        if kind == .stackedBars {
            let count = series.map(\.samples.count).max() ?? 0
            for index in 0..<count {
                var total: Float = 0
                var hasValue = false
                for item in series where index < item.samples.count && item.samples[index].max.isFinite {
                    total += item.samples[index].max
                    hasValue = true
                }
                if hasValue, total > (found ?? -Float.infinity) { found = total }
            }
        } else {
            for value in peaks where value.isFinite {
                if value > (found ?? -Float.infinity) { found = value }
            }
        }
        return found
    }

    // MARK: Data

    /// The latest bucket of a series that is not a gap, nil when every bucket is a gap.
    static func hasData(_ series: ChartSeriesData) -> Bool {
        series.samples.contains { !$0.isGap }
    }

    /// Reduces `samples` to `count` buckets: each output bucket averages the finite averages of its group and
    /// keeps the largest maximum; a group without a finite average is a gap. A series with `count` samples or
    /// fewer is returned as it is. The core already answers with the requested number of bars, so this is the
    /// guard for a response that has more.
    static func resample(_ samples: [ChartSample], to count: Int) -> [ChartSample] {
        guard count > 0, samples.count > count else { return samples }
        var output: [ChartSample] = []
        output.reserveCapacity(count)
        for bucket in 0..<count {
            let start = bucket * samples.count / count
            let end = (bucket + 1) * samples.count / count
            var sum: Float = 0
            var finite = 0
            var largest: Float = -.infinity
            for sample in samples[start..<Swift.max(end, start + 1)] {
                if !sample.isGap {
                    sum += sample.avg
                    finite += 1
                }
                if sample.max.isFinite { largest = Swift.max(largest, sample.max) }
            }
            if finite == 0 {
                output.append(.gap)
            } else {
                output.append(ChartSample(avg: sum / Float(finite), max: largest.isFinite ? largest : sum / Float(finite)))
            }
        }
        return output
    }

    /// The chart series of a history result, scaled by `factor` (bytes to MiB, for example) and reduced to at
    /// most `bars` buckets. A series the result does not have is all gaps.
    static func series(from history: HistoryResult?, specs: [ChartSeriesSpec], factor: Float = 1, bars: Int = Int(barCount)) -> [ChartSeriesData] {
        specs.enumerated().map { index, spec in
            var samples: [ChartSample] = []
            if let history, index < history.series.count {
                let source = history.series[index]
                samples = (0..<source.average.count).map { bar in
                    ChartSample(avg: source.average[bar] * factor, max: (bar < source.maximum.count ? source.maximum[bar] : source.average[bar]) * factor)
                }
            }
            return ChartSeriesData(samples: resample(samples, to: bars), colorSlot: spec.colorSlot)
        }
    }

    /// The period peaks of a history result, scaled by `factor`, in the order of the specs.
    static func peaks(from history: HistoryResult?, count: Int, factor: Float = 1) -> [Float] {
        (0..<count).map { index in
            guard let history, index < history.series.count else { return .nan }
            return history.series[index].periodPeak * factor
        }
    }
}
