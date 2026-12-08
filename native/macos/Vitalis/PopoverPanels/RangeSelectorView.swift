import SwiftUI

/// The history range selector: five segments (1 h, 6 h, 12 h, 24 h, 7 days). It is one radio group with one tab
/// stop: Tab enters it, the arrow keys move the focus and the selection together, Home and End select the first
/// and the last range. The focus is a solid 2 pt ring in the `focus` token around the selected segment. VoiceOver
/// reads the group name, and each segment as a selectable button.
struct RangeSelectorView: View {
    @Environment(\.colorScheme) private var scheme
    @FocusState private var isFocused: Bool
    @State private var hovered: PanelRange?

    let selected: PanelRange
    let strings: PanelStrings
    let onSelect: (PanelRange) -> Void

    static let height: CGFloat = 24
    static let gap: CGFloat = 4

    var body: some View {
        let theme = PanelTheme(scheme)
        // Read once, here: the rows below are built later and must not read the focus state themselves.
        let hasFocus = isFocused
        HStack(spacing: RangeSelectorView.gap) {
            ForEach(PanelRange.allCases, id: \.rawValue) { range in
                let isSelected = range == selected
                Text(strings.string(range.labelKey))
                    .font(PanelFont.caption)
                    .lineLimit(1)
                    .minimumScaleFactor(0.8)
                    .foregroundStyle(isSelected ? theme.onBrand : theme.ink)
                    .frame(maxWidth: .infinity)
                    .frame(height: RangeSelectorView.height)
                    .background(
                        RoundedRectangle(cornerRadius: PanelLayout.smallRadius)
                            .fill(isSelected ? theme.brand : theme.surfaceSunken)
                    )
                    .overlay(
                        RoundedRectangle(cornerRadius: PanelLayout.smallRadius)
                            .strokeBorder(hovered == range && !isSelected ? theme.borderStrong : Color.clear, lineWidth: 1)
                    )
                    .panelFocusRing(hasFocus && isSelected)
                    .contentShape(Rectangle())
                    .onTapGesture {
                        onSelect(range)
                    }
                    .onHover { inside in
                        if inside { hovered = range } else if hovered == range { hovered = nil }
                    }
                    .accessibilityElement(children: .ignore)
                    .accessibilityLabel(strings.string(range.labelKey))
                    .accessibilityAddTraits(isSelected ? [.isButton, .isSelected] : .isButton)
                    .accessibilityAction { onSelect(range) }
            }
        }
        .focusable()
        .focused($isFocused)
        .focusEffectDisabled()
        .onKeyPress(phases: [.down, .repeat]) { press in
            guard let key = RangeSelectorView.key(for: press.key),
                  let next = RangeSelectorLogic.selection(after: key, from: selected)
            else { return key(for: press) ? .handled : .ignored }
            onSelect(next)
            return .handled
        }
        .accessibilityElement(children: .contain)
        .accessibilityLabel(strings.string("panel.range.group"))
    }

    private func key(for press: KeyPress) -> Bool {
        RangeSelectorView.key(for: press.key) != nil
    }

    /// The selector key of a key press, nil for any other key.
    static func key(for key: KeyEquivalent) -> RangeKey? {
        switch key {
        case .leftArrow: return .left
        case .rightArrow: return .right
        case .upArrow: return .up
        case .downArrow: return .down
        case .home: return .home
        case .end: return .end
        default: return nil
        }
    }
}
