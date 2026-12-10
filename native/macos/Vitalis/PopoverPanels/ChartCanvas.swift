import SwiftUI

/// The history chart of a panel, drawn with a SwiftUI `Canvas` (architecture decision 2): the track, the bars or
/// the lines and, while a bucket is hovered or focused, a crosshair with the bars of that bucket outlined and a
/// dot on each line. The geometry comes from `ChartMath`. The chart never animates: it redraws only when its data
/// or its hovered bucket changes.
struct ChartCanvas: View {
    @Environment(\.colorScheme) private var scheme

    let kind: PanelChartKind
    let series: [ChartSeriesData]
    let axisMax: Float
    /// The hovered or focused bucket, nil for none.
    let activeIndex: Int?
    /// Height of the plot in points: the panel card uses 96, the row chart 80.
    var height: CGFloat = ChartMath.plotHeight

    var body: some View {
        let theme = PanelTheme(scheme)
        Canvas { context, size in
            let plot = CGRect(origin: .zero, size: size)
            let geometry = ChartMath.geometry(kind: kind, plot: plot, axisMax: axisMax, series: series)
            ChartCanvas.draw(geometry, active: activeIndex, theme: theme, into: &context)
        }
        .frame(height: height)
        .accessibilityHidden(true)
    }

    static func draw(_ geometry: ChartGeometry, active: Int?, theme: PanelTheme, into context: inout GraphicsContext) {
        let plot = geometry.plot
        // Track: the whole plot, sunken, with the small radius.
        context.fill(Path(roundedRect: plot, cornerRadius: PanelLayout.smallRadius), with: .color(theme.surfaceSunken))

        // 50% guide of a line chart, under the lines.
        if geometry.kind == .lines, let y = geometry.referenceY {
            var guide = Path()
            guide.move(to: CGPoint(x: plot.minX, y: y))
            guide.addLine(to: CGPoint(x: plot.maxX, y: y))
            context.stroke(guide, with: .color(theme.border), style: StrokeStyle(lineWidth: 1, dash: [3, 3]))
        }

        // Bars: square ends, in stack or mirror order.
        for bar in geometry.bars {
            context.fill(Path(bar.rect), with: .color(theme.series(bar.colorSlot)))
        }

        // Lines: a light fill under each run, then the stroke. A lone point is a dot.
        for line in geometry.lines {
            let color = theme.series(line.colorSlot)
            if line.points.count == 1, let point = line.points.first {
                let radius = ChartMath.lineWidth
                context.fill(Path(ellipseIn: CGRect(x: point.x - radius, y: point.y - radius, width: 2 * radius, height: 2 * radius)), with: .color(color))
                continue
            }
            guard let first = line.points.first, let last = line.points.last else { continue }
            var area = Path()
            area.move(to: first)
            for point in line.points.dropFirst() { area.addLine(to: point) }
            area.addLine(to: CGPoint(x: last.x, y: plot.maxY))
            area.addLine(to: CGPoint(x: first.x, y: plot.maxY))
            area.closeSubpath()
            context.fill(area, with: .color(color.opacity(ChartMath.lineFillOpacity)))
            var stroke = Path()
            stroke.move(to: first)
            for point in line.points.dropFirst() { stroke.addLine(to: point) }
            context.stroke(stroke, with: .color(color), style: StrokeStyle(lineWidth: ChartMath.lineWidth, lineCap: .round, lineJoin: .round))
        }

        // Zero line of a mirrored chart, over the bars.
        if geometry.kind == .mirroredBars, let y = geometry.referenceY {
            var zero = Path()
            zero.move(to: CGPoint(x: plot.minX, y: y))
            zero.addLine(to: CGPoint(x: plot.maxX, y: y))
            context.stroke(zero, with: .color(theme.borderStrong), lineWidth: 1)
        }

        // Hover: the bars of the bucket are outlined, a crosshair marks its center and each line gets a dot.
        guard let active, active >= 0, active < geometry.sampleCount else { return }
        for bar in geometry.bars where bar.sample == active {
            context.stroke(Path(bar.rect), with: .color(theme.ink), lineWidth: 1)
        }
        let centerX = plot.minX + (CGFloat(active) + 0.5) * geometry.slotWidth
        var cross = Path()
        cross.move(to: CGPoint(x: centerX, y: plot.minY))
        cross.addLine(to: CGPoint(x: centerX, y: plot.maxY))
        context.stroke(cross, with: .color(theme.borderStrong), lineWidth: 1)
        for line in geometry.lines where active >= line.firstSample && active < line.firstSample + line.points.count {
            let point = line.points[active - line.firstSample]
            let dot = Path(ellipseIn: CGRect(x: point.x - 3, y: point.y - 3, width: 6, height: 6))
            context.fill(dot, with: .color(theme.series(line.colorSlot)))
            context.stroke(dot, with: .color(theme.surfaceRaised), lineWidth: 1)
        }
    }
}
