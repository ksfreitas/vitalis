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

/// The cores card: the rings (efficiency first, then performance, then super), colored by class, and a legend with the
/// mean of each class.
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
        let reservedGrid = CoreRingLayout.grid(count: Swift.max(count, reservedCount))
        let reservedHeight = CoreRingLayout.height(of: reservedGrid)
        let viewport = CoreRingLayout.viewportHeight(of: reservedGrid)
        let order = CoreRingLayout.displayOrder(cores.rings)
        let rows = CoreRingLayout.rows(of: order, grid: grid)
        // The whole rings block at its natural height. ringsArea scrolls it when it is taller than the cap.
        let ringsBlock = VStack(spacing: grid.gap) {
            ForEach(Array(rows.enumerated()), id: \.offset) { _, row in
                HStack(spacing: grid.gap) {
                    ForEach(row, id: \.self) { index in
                        ring(index: index, diameter: grid.diameter, theme: theme)
                    }
                }
            }
        }
        .frame(width: PanelLayout.textWidth, height: reservedHeight, alignment: .top)
        PanelCard(spacing: PanelLayout.tight) {
            ringsArea(ringsBlock, scrolls: CoreRingLayout.scrolls(grid: reservedGrid), viewport: viewport)
                .padding(.bottom, PanelLayout.tight)
                .accessibilityElement(children: .contain)
                .accessibilityLabel(texts.strings.string("panel.cpu.cores.group"))
            ForEach(Array(legend.enumerated()), id: \.offset) { _, line in
                HStack(spacing: PanelLayout.tight) {
                    RoundedRectangle(cornerRadius: 2).fill(theme.series(line.kind.seriesSlot)).frame(width: 8, height: 8)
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

    /// The rings block in the card. A block no taller than `CoreRingLayout.maxBlockHeight` is shown as it is; a taller
    /// one scrolls vertically inside a frame `viewport` high, so the popover does not grow with the number of cores.
    @ViewBuilder
    private func ringsArea<Block: View>(_ block: Block, scrolls: Bool, viewport: CGFloat) -> some View {
        if scrolls {
            ScrollView(.vertical) {
                block
            }
            .frame(width: PanelLayout.textWidth, height: viewport)
        } else {
            block
        }
    }

    private func ring(index: Int, diameter: CGFloat, theme: PanelTheme) -> some View {
        let ring = cores.rings[index]
        let radius = (diameter - CoreRingLayout.stroke) / 2
        let color = theme.series(ring.kind.seriesSlot)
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

    private var legend: [CoreLegendLine] { Self.legendLines(for: cores, texts: texts) }

    /// The legend lines: one per class that has cores, in display order (efficiency, performance, super). A machine
    /// with one class has the single "Cores" line, with the mean of that class.
    static func legendLines(for cores: CoresInfo, texts: PanelTexts) -> [CoreLegendLine] {
        func percent(_ value: Double?) -> String {
            value.map { PanelFormat.chartValue(Float($0), decimals: 0, suffix: "%", separators: texts.separators) } ?? PanelFormat.dash
        }
        let kinds = cores.presentKinds
        if kinds.count > 1 {
            return kinds.map { kind in
                CoreLegendLine(label: texts.strings.string(kind.labelKey), value: percent(cores.mean(of: kind)), kind: kind)
            }
        }
        let kind = kinds.first ?? .performance
        return [CoreLegendLine(label: texts.strings.string("panel.cpu.cores.single"), value: percent(cores.mean(of: kind)), kind: kind)]
    }
}

/// One line of the legend of the cores card: the label of a class, its mean and the class whose color the swatch shows.
struct CoreLegendLine: Equatable {
    var label: String
    var value: String
    var kind: CoreKind
}

private extension CoreKind {
    /// The series slot of the class: performance keeps slot 0 and efficiency keeps slot 1; super takes slot 3
    /// (series-d). Slot 2 (series-c) is the warning color, which a class of cores must not borrow.
    var seriesSlot: Int {
        switch self {
        case .performance: return 0
        case .efficiency: return 1
        case .super: return 3
        }
    }

    /// The key of the legend label of the class.
    var labelKey: String {
        switch self {
        case .efficiency: return "panel.cpu.cores.efficiency"
        case .performance: return "panel.cpu.cores.performance"
        case .super: return "panel.cpu.cores.super"
        }
    }
}
