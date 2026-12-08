import SwiftUI

/// The Processor panel: the header with the model, clock and temperature, the history (stacked bars: user and
/// system), the cores card with one ring per logical processor, the numbers and the top processes.
struct CpuPanelView: View {
    @ObservedObject var model: PanelModel
    let texts: PanelTexts

    var body: some View {
        let header = texts.header(module: model.module, details: model.details, disk: nil)
        PanelScaffold {
            PanelHeaderView(header: header)
            if let details = model.details, !details.isUnavailable {
                HistoryCard(model: model, texts: texts)
                if let cores = details.cores, !cores.rings.isEmpty {
                    CoresCard(cores: cores, reservedCount: model.reservedCoreCount, texts: texts)
                }
                let rows = texts.numberRows(module: "cpu", details: details, disk: nil)
                if !rows.isEmpty { NumbersCard(title: nil, rows: rows) }
                ProcessesCard(
                    title: texts.strings.string("panel.title.processes"),
                    rows: texts.processRows(module: "cpu", details: details, percentScale: true),
                    emptyText: texts.processEmptyText(module: "cpu")
                )
            }
        }
    }
}

/// The cores card: the rings (efficiency first), colored by class, and a legend with the mean of each class.
struct CoresCard: View {
    @Environment(\.colorScheme) private var scheme
    let cores: CoresInfo
    /// The largest number of cores seen while the panel was open: the card keeps its rows so it never changes height.
    let reservedCount: Int
    let texts: PanelTexts

    var body: some View {
        let theme = PanelTheme(scheme)
        let count = cores.rings.count
        let grid = CoreRingLayout.grid(count: count)
        let reservedHeight = CoreRingLayout.height(of: CoreRingLayout.grid(count: Swift.max(count, reservedCount)))
        let order = CoreRingLayout.displayOrder(cores.rings)
        let rows = CoreRingLayout.rows(of: order, grid: grid)
        PanelCard(spacing: PanelLayout.tight) {
            VStack(spacing: CoreRingLayout.gap) {
                ForEach(Array(rows.enumerated()), id: \.offset) { _, row in
                    HStack(spacing: CoreRingLayout.gap) {
                        ForEach(row, id: \.self) { index in
                            ring(index: index, diameter: grid.diameter, theme: theme)
                        }
                    }
                }
            }
            .frame(width: PanelLayout.textWidth, height: reservedHeight, alignment: .top)
            .padding(.bottom, PanelLayout.tight)
            .accessibilityElement(children: .contain)
            .accessibilityLabel(texts.strings.string("panel.cpu.cores.group"))
            ForEach(Array(legend.enumerated()), id: \.offset) { _, line in
                HStack(spacing: PanelLayout.tight) {
                    RoundedRectangle(cornerRadius: 2).fill(theme.series(line.slot)).frame(width: 8, height: 8)
                    Text(line.label).font(PanelFont.caption).foregroundStyle(theme.inkMuted).lineLimit(1)
                    Spacer(minLength: 0)
                    Text(line.value).font(PanelFont.readout).foregroundStyle(theme.ink).lineLimit(1)
                }
                .frame(height: 16)
                .accessibilityElement(children: .ignore)
                .accessibilityLabel(line.label)
                .accessibilityValue(line.value)
            }
        }
    }

    private func ring(index: Int, diameter: CGFloat, theme: PanelTheme) -> some View {
        let ring = cores.rings[index]
        let radius = (diameter - CoreRingLayout.stroke) / 2
        let color = theme.series(ring.isEfficiency ? 1 : 0)
        let usage = PanelFormat.chartValue(Float(ring.usage), decimals: 0, suffix: "%", separators: texts.separators)
        return ZStack {
            Circle().stroke(theme.surfaceSunken, lineWidth: CoreRingLayout.stroke)
            Circle()
                .trim(from: 0, to: CGFloat(ring.usage / 100))
                .rotation(.degrees(-90))
                .stroke(color, style: StrokeStyle(lineWidth: CoreRingLayout.stroke, lineCap: .butt))
        }
        .frame(width: radius * 2, height: radius * 2)
        .padding(CoreRingLayout.stroke / 2)
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(texts.strings.string("panel.cpu.cores.ring", String(index + 1), usage))
    }

    private struct LegendLine {
        var label: String
        var value: String
        var slot: Int
    }

    private var legend: [LegendLine] {
        func percent(_ value: Double?) -> String {
            value.map { PanelFormat.chartValue(Float($0), decimals: 0, suffix: "%", separators: texts.separators) } ?? PanelFormat.dash
        }
        if cores.hasEfficiency {
            return [
                LegendLine(label: texts.strings.string("panel.cpu.cores.efficiency"), value: percent(cores.efficiencyMean), slot: 1),
                LegendLine(label: texts.strings.string("panel.cpu.cores.performance"), value: percent(cores.performanceMean), slot: 0),
            ]
        }
        return [LegendLine(label: texts.strings.string("panel.cpu.cores.single"), value: percent(cores.performanceMean), slot: 0)]
    }
}
