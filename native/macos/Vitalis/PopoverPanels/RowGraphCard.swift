import SwiftUI

// The content of the floating row chart window (design RowHoverGraph, plan T048): the row name with its current
// value, then the shared history card at the row size (range buttons, legend, chart, axis words, peak, minimum and
// average). The window and its placement are in `RowGraphPanel`, which follows the height of the card through the
// intrinsic size of its hosting view (the footer grows when the history reply brings the minimum and the average).

/// The current value shown in the header of the chart. The controller sets it on every tick while the chart is open,
/// so the header follows the row without making a new model.
final class RowGraphValue: ObservableObject {
    @Published var text: String

    init(_ text: String = "") {
        self.text = text
    }
}

/// The floating chart: a 300 pt wide card on the surface of the theme with a 1 pt border, the radius of the design
/// package for the Mac and 12 pt of padding. The system draws the window shadow from its opaque shape.
struct RowGraphCard: View {
    /// The corner radius of `.fg` in the Mac preview of the design package.
    static let cornerRadius: CGFloat = 14
    /// The row name: 12 pt bold. The current value: 22 pt bold with tabular digits.
    static let titleFont = Font.system(size: 12, weight: .bold)
    static let valueFont = Font.system(size: 22, weight: .bold).monospacedDigit()

    @Environment(\.colorScheme) private var scheme
    @ObservedObject var model: RowGraphModel
    @ObservedObject var value: RowGraphValue
    let texts: PanelTexts

    var body: some View {
        let theme = PanelTheme(scheme)
        VStack(alignment: .leading, spacing: PanelLayout.gap) {
            header(theme: theme)
            HistoryCard(model: model, texts: texts, layout: .row)
        }
        .padding(RowGraphLayout.padding)
        .frame(width: RowGraphLayout.windowWidth, alignment: .topLeading)
        .fixedSize(horizontal: false, vertical: true)
        .background(
            RoundedRectangle(cornerRadius: RowGraphCard.cornerRadius).fill(theme.surface)
        )
        .overlay(
            RoundedRectangle(cornerRadius: RowGraphCard.cornerRadius).strokeBorder(theme.border, lineWidth: 1)
        )
        .accessibilityElement(children: .contain)
        .accessibilityLabel(model.title)
    }

    private func header(theme: PanelTheme) -> some View {
        HStack(alignment: .firstTextBaseline, spacing: PanelLayout.gap) {
            Text(model.title)
                .font(RowGraphCard.titleFont)
                .foregroundStyle(theme.ink)
                .lineLimit(1)
                .truncationMode(.tail)
            Spacer(minLength: 0)
            Text(value.text)
                .font(RowGraphCard.valueFont)
                .foregroundStyle(theme.ink)
                .lineLimit(1)
                .fixedSize(horizontal: true, vertical: false)
                .layoutPriority(1)
        }
        .accessibilityElement(children: .combine)
    }
}
