import SwiftUI

/// The graphics card panel: one popup for every GPU (1 to 4). The header shows the busiest GPU, the history is
/// one overlapping line per GPU in its fixed color, the table compares the GPUs side by side and the process card
/// shows which GPU each process uses.
struct GpuPanelView: View {
    @ObservedObject var model: PanelModel
    let texts: PanelTexts

    var body: some View {
        let header = texts.header(module: model.module, details: model.details, disk: nil)
        PanelScaffold {
            PanelHeaderView(header: header)
            if let details = model.details, !details.isUnavailable {
                if !model.seriesSpecs.isEmpty { HistoryCard(model: model, texts: texts) }
                let rows = texts.numberRows(module: "gpu", details: details, disk: nil)
                let note = texts.fpsNote(details)
                if !rows.isEmpty || note != nil {
                    GpuNumbersCard(rows: rows, note: note)
                }
                if !details.gpus.isEmpty {
                    GpuTableCard(gpus: details.gpus, texts: texts)
                }
                ProcessesCard(
                    title: texts.strings.string("panel.title.processes"),
                    rows: texts.processRows(module: "gpu", details: details, percentScale: true),
                    emptyText: texts.processEmptyText(module: "gpu"),
                    showsBadge: true
                )
            }
        }
    }
}

/// The frame rate line and, while the frame rate is on and unreadable, its note.
struct GpuNumbersCard: View {
    @Environment(\.colorScheme) private var scheme
    let rows: [NumberRowText]
    let note: String?

    var body: some View {
        let theme = PanelTheme(scheme)
        PanelCard(spacing: 2) {
            ForEach(Array(rows.enumerated()), id: \.offset) { _, row in
                HStack {
                    Text(row.label).font(PanelFont.label).foregroundStyle(theme.inkMuted)
                    Spacer(minLength: 0)
                    Text(row.value).font(PanelFont.readout).foregroundStyle(theme.ink)
                }
                .frame(height: 16)
                .accessibilityElement(children: .ignore)
                .accessibilityLabel(row.label)
                .accessibilityValue(row.value)
            }
            if let note {
                Text(note).font(PanelFont.caption).foregroundStyle(theme.inkMuted).lineLimit(1)
            }
        }
    }
}

/// The table of GPUs: a label column and one column per GPU, each with its swatch, name and kind. A field the
/// driver does not report shows an em dash.
struct GpuTableCard: View {
    @Environment(\.colorScheme) private var scheme
    let gpus: [GpuEntry]
    let texts: PanelTexts

    private static let labelWidth: CGFloat = 84

    private var columnWidth: CGFloat {
        let room = PanelLayout.textWidth - GpuTableCard.labelWidth - PanelLayout.gap
        let count = CGFloat(Swift.max(gpus.count, 1))
        return ((room - (count - 1) * PanelLayout.gap) / count).rounded(.down)
    }

    var body: some View {
        let theme = PanelTheme(scheme)
        PanelCard {
            VStack(alignment: .leading, spacing: 6) {
                tableRow(label: nil, theme: theme) { gpu in header(gpu, theme: theme) }
                    .frame(minHeight: 46, alignment: .top)
                tableRow(label: texts.strings.string("panel.gpu.row.usage"), theme: theme) { gpu in usage(gpu, theme: theme) }
                    .frame(height: 24, alignment: .top)
                ForEach(textRows, id: \.0) { row in
                    tableRow(label: texts.strings.string(row.0), theme: theme) { gpu in
                        Text(row.1(gpu) ?? PanelFormat.dash).font(PanelFont.readout).foregroundStyle(theme.ink).lineLimit(1)
                    }
                    .frame(height: 16)
                }
            }
        }
    }

    private var textRows: [(String, (GpuEntry) -> String?)] {
        [
            ("panel.gpu.row.vram_used", { $0.vramUsedText }),
            ("panel.gpu.row.vram_total", { $0.vramTotalText }),
            ("panel.gpu.row.temperature", { $0.temperatureText }),
            ("panel.gpu.row.clock", { $0.clockText }),
            ("panel.gpu.row.power", { $0.powerText }),
        ]
    }

    private func tableRow<Cell: View>(label: String?, theme: PanelTheme, @ViewBuilder cell: @escaping (GpuEntry) -> Cell) -> some View {
        HStack(alignment: .top, spacing: PanelLayout.gap) {
            Text(label ?? "")
                .font(PanelFont.label)
                .foregroundStyle(theme.inkMuted)
                .lineLimit(1)
                .frame(width: GpuTableCard.labelWidth, alignment: .leading)
            ForEach(gpus, id: \.slot) { gpu in
                cell(gpu)
                    .frame(width: columnWidth, alignment: .leading)
                    .accessibilityElement(children: .ignore)
                    .accessibilityLabel("\(texts.gpuLabel(gpu.slot)), \(label ?? gpu.name)")
                    .accessibilityValue(label == nil ? kindWord(gpu) : "")
            }
        }
        .frame(width: PanelLayout.textWidth, alignment: .leading)
    }

    private func kindWord(_ gpu: GpuEntry) -> String {
        texts.strings.string(gpu.isDiscrete ? "panel.gpu.kind.discrete" : "panel.gpu.kind.integrated")
    }

    private func header(_ gpu: GpuEntry, theme: PanelTheme) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: PanelLayout.tight) {
                RoundedRectangle(cornerRadius: 2)
                    .fill(theme.series(ChartMath.lineSlots[Swift.min(Swift.max(gpu.slot, 0), 3)]))
                    .frame(width: 8, height: 8)
                Text(texts.gpuLabel(gpu.slot)).font(PanelFont.title).foregroundStyle(theme.ink).lineLimit(1)
            }
            .frame(height: 18)
            Text(kindWord(gpu)).font(PanelFont.caption).foregroundStyle(theme.inkMuted).lineLimit(1).frame(height: 14)
            Text(gpu.name).font(PanelFont.caption).foregroundStyle(theme.inkMuted).lineLimit(1).truncationMode(.tail).frame(height: 14)
        }
    }

    private func usage(_ gpu: GpuEntry, theme: PanelTheme) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(gpu.usageText ?? PanelFormat.dash).font(PanelFont.readout).foregroundStyle(theme.ink).lineLimit(1).frame(height: 16)
            ShareBar(
                fraction: gpu.usage.map { $0 / 100 },
                fill: theme.series(ChartMath.lineSlots[Swift.min(Swift.max(gpu.slot, 0), 3)]),
                width: columnWidth,
                height: 4
            )
        }
    }
}
