import SwiftUI

/// The Network panel: the header with the connection, the history (mirrored bars: received above the axis, sent
/// below), the rates and latency, the day totals and, when the core sends it, the top processes by traffic.
struct NetworkPanelView: View {
    @ObservedObject var model: PanelModel
    let texts: PanelTexts

    var body: some View {
        let header = texts.header(module: model.module, details: model.details, disk: nil, indicator: model.indicator)
        PanelScaffold {
            PanelHeaderView(header: header)
            if let details = model.details, !details.isUnavailable {
                HistoryCard(model: model, texts: texts)
                let rows = texts.numberRows(module: "net", details: details, disk: nil)
                if !rows.isEmpty { NumbersCard(title: nil, rows: rows) }
                let totals = texts.dayTotals(details)
                if !totals.isEmpty { NumbersCard(title: texts.strings.string("panel.net.today"), rows: totals) }
                // The card shows whenever the core sends the list, even an empty one (then it says so). The core
                // leaves the list out when the source is unavailable (on macOS, when the private NetworkStatistics
                // framework is missing, ADR 0007), and then the card is hidden. There is no elevation hint on macOS.
                if details.hasProcessList {
                    NetworkProcessesCard(
                        rows: texts.processRows(module: "net", details: details, percentScale: false),
                        texts: texts
                    )
                }
            }
        }
    }
}

/// The process card of the network panel: the name and two rate columns, received and sent.
struct NetworkProcessesCard: View {
    @Environment(\.colorScheme) private var scheme
    let rows: [ProcessRowText]
    let texts: PanelTexts

    private static let rateWidth: CGFloat = 88

    var body: some View {
        let theme = PanelTheme(scheme)
        PanelCard {
            SectionTitle(text: texts.strings.string("panel.title.processes"))
            VStack(spacing: 0) {
                HStack(spacing: PanelLayout.gap) {
                    Spacer(minLength: 0)
                    Text(texts.strings.string("panel.net.series.received"))
                        .frame(width: NetworkProcessesCard.rateWidth, alignment: .trailing)
                    Text(texts.strings.string("panel.net.series.sent"))
                        .frame(width: NetworkProcessesCard.rateWidth, alignment: .trailing)
                }
                .font(PanelFont.caption)
                .foregroundStyle(theme.inkMuted)
                .frame(height: PanelLayout.numberRowHeight)
                .accessibilityHidden(true)
                if ProcessListLayout.scrolls(rowCount: rows.count) {
                    // More rows than the card shows: they scroll inside the height of the visible rows.
                    ScrollView(.vertical) {
                        VStack(spacing: 0) {
                            ForEach(Array(rows.enumerated()), id: \.offset) { _, item in
                                row(item, theme: theme)
                            }
                        }
                    }
                    .frame(height: ProcessListLayout.height)
                } else {
                    ForEach(0..<PanelTexts.processRows, id: \.self) { index in
                        if index < rows.count {
                            row(rows[index], theme: theme)
                        } else if index == 0 && rows.isEmpty {
                            Text(texts.processEmptyText(module: "net"))
                                .font(PanelFont.body)
                                .foregroundStyle(theme.inkMuted)
                                .lineLimit(1)
                                .frame(maxWidth: .infinity, minHeight: PanelLayout.processRowHeight, alignment: .leading)
                        } else {
                            Color.clear.frame(height: PanelLayout.processRowHeight).accessibilityHidden(true)
                        }
                    }
                }
            }
        }
    }

    private func row(_ row: ProcessRowText, theme: PanelTheme) -> some View {
        let received = row.received ?? PanelFormat.dash
        let sent = row.sent ?? PanelFormat.dash
        return HStack(spacing: PanelLayout.gap) {
            Text(row.name)
                .font(PanelFont.body)
                .foregroundStyle(theme.ink)
                .lineLimit(1)
                .truncationMode(.middle)
                .frame(maxWidth: .infinity, alignment: .leading)
            Text(received)
                .font(PanelFont.captionMono)
                .foregroundStyle(theme.series(0))
                .lineLimit(1)
                .frame(width: NetworkProcessesCard.rateWidth, alignment: .trailing)
            Text(sent)
                .font(PanelFont.captionMono)
                .foregroundStyle(theme.series(1))
                .lineLimit(1)
                .frame(width: NetworkProcessesCard.rateWidth, alignment: .trailing)
        }
        .frame(height: PanelLayout.processRowHeight)
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(row.name)
        .accessibilityValue("\(texts.strings.string("panel.net.series.received")) \(received), \(texts.strings.string("panel.net.series.sent")) \(sent)")
    }
}
