import SwiftUI

/// The Memory panel: the header with the installed memory, the history (stacked bars: used and cached memory),
/// the numbers and the processes that use the most memory.
struct MemoryPanelView: View {
    @ObservedObject var model: PanelModel
    let texts: PanelTexts

    var body: some View {
        let header = texts.header(module: model.module, details: model.details, disk: nil)
        PanelScaffold {
            PanelHeaderView(header: header)
            if let details = model.details, !details.isUnavailable {
                HistoryCard(model: model, texts: texts)
                let rows = texts.numberRows(module: "mem", details: details, disk: nil)
                if !rows.isEmpty { NumbersCard(title: nil, rows: rows) }
                ProcessesCard(
                    title: texts.strings.string("panel.title.processes"),
                    rows: texts.processRows(module: "mem", details: details, percentScale: false),
                    emptyText: texts.processEmptyText(module: "mem")
                )
            }
        }
    }
}
