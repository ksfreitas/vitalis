import AppKit
import SwiftUI

// Shared pieces of the settings window. The window follows the macOS System Settings style (design package, MacSettings): the
// accent, the glass and the controls come from the system, so nothing here paints the window with the Vitalis colors. Only the
// menu bar items inside the rows use the menu bar tokens, because they show what the real bar draws.

enum SettingsLayout {
    /// The size the window opens at.
    static let windowSize = CGSize(width: 880, height: 640)
    /// The sidebar column. The ideal width holds the longest section title in both languages with its colored icon on one line and
    /// comfortable padding; the user can drag it between the minimum, which never truncates a title, and the maximum.
    static let sidebarWidth: (min: CGFloat, ideal: CGFloat, max: CGFloat) = (230, 260, 340)
    /// What a sidebar row adds around its title: the 22 point tile, the gap after it and the padding of the list row and of the
    /// selection (about 14 points on each side).
    static let sidebarRowChrome: CGFloat = 22 + 8 + 2 * 14 + 12
    /// The widest the content column grows, in points. The design sets both maxima: the form of a page is centered and at most
    /// 560 px wide, and 640 px on Barra de menus (`components/MacSettings/README.md`).
    static let formMaxWidth: CGFloat = 560
    static let menuBarFormMaxWidth: CGFloat = 640
    /// The margin the design gives a page on each side of its column (the `.scroll` padding of
    /// `components/MacSettings/preview.html`, 24 px).
    static let pageSideMargin: CGFloat = 24
    /// Points the largest window may exceed the sum of sidebar, column and page margins by: the split divider and the rounding of
    /// the margins.
    static let windowWidthTolerance: CGFloat = 8
    /// The smallest size of the window: the sidebar at its ideal width and the full column of the general pages. Narrower, the
    /// column would lose part of its width, and the rows wrap their controls instead.
    static let minimumSize = CGSize(width: sidebarWidth.ideal + formMaxWidth, height: 520)
    /// The largest size of the window: the sidebar at its ideal width, the widest column and the page margins on both sides, so the
    /// window never grows past its content and the extra width would only add empty space at each side. The design sets no
    /// height; the cap is generous and only bounds the window. It is an estimate, not a measurement, to be checked on the Mac.
    static let maximumSize = CGSize(width: sidebarWidth.ideal + menuBarFormMaxWidth + 2 * pageSideMargin + windowWidthTolerance,
                                    height: 1200)
    /// The shortest row.
    static let rowMinHeight: CGFloat = 40
    /// The width of the item picture in a row.
    static let chipWidth: CGFloat = 116

    static func formWidth(for tab: SettingsTab) -> CGFloat {
        tab == .indicators ? menuBarFormMaxWidth : formMaxWidth
    }

    /// The width of the content column when the detail column is `width` wide: the form's maximum width, or the whole width when the
    /// detail column is narrower. Never negative.
    static func contentWidth(forPaneWidth width: CGFloat, for tab: SettingsTab) -> CGFloat {
        min(max(0, width), formWidth(for: tab))
    }

    /// The margin on each side of the content column when the detail column is `width` wide: what is left of the width beside the
    /// column, split in two. Never negative.
    static func sideMargin(width: CGFloat, for tab: SettingsTab) -> CGFloat {
        max(0, ((width - contentWidth(forPaneWidth: width, for: tab)) / 2).rounded(.down))
    }
}

/// The top edge of a page. The content scrolls under the toolbar, so the part of the page behind the toolbar is covered with the
/// opaque color of the window and ends in a hairline: the content is clipped there, never a ghost through the toolbar, and the
/// toolbar has the same shade as the page. The system background of the toolbar and its scroll edge effect are off, because the
/// cover does their job (the System Settings window looks the same).
private struct SettingsTopEdge: ViewModifier {
    func body(content: Content) -> some View {
        content
            .overlay(alignment: .top) {
                GeometryReader { geometry in
                    VStack(spacing: 0) {
                        Color(nsColor: .windowBackgroundColor)
                        Rectangle().fill(Color(nsColor: .separatorColor)).frame(height: 1)
                    }
                    .frame(height: geometry.safeAreaInsets.top + 1)
                    .ignoresSafeArea(edges: .top)
                    .allowsHitTesting(false)
                    .accessibilityHidden(true)
                    .opacity(geometry.safeAreaInsets.top > 0 ? 1 : 0)
                }
            }
            .toolbarBackground(.hidden, for: .windowToolbar)
    }
}

extension View {
    func settingsTopEdge() -> some View { modifier(SettingsTopEdge()) }
}

// MARK: - Search filter

private struct SettingsFilterKey: EnvironmentKey {
    static let defaultValue = SettingsFilter()
}

extension EnvironmentValues {
    /// The query of the sidebar search and the title of the page, which the rows use to hide themselves.
    var settingsFilter: SettingsFilter {
        get { self[SettingsFilterKey.self] }
        set { self[SettingsFilterKey.self] = newValue }
    }
}

// MARK: - Page

/// A page: a centered grouped form. The failure banner is its first group.
struct SettingsForm<Content: View>: View {
    @ObservedObject var model: SettingsModel
    let tab: SettingsTab
    var hidesBannerFor: String?
    private let content: Content

    init(model: SettingsModel, tab: SettingsTab, hidesBannerFor: String? = nil, @ViewBuilder content: () -> Content) {
        self.model = model
        self.tab = tab
        self.hidesBannerFor = hidesBannerFor
        self.content = content()
    }

    var body: some View {
        // The scroll view of the form fills the whole detail column, so its scroller sits at the edge of the window and the
        // background is one color from side to side. Only the content column is limited: the margins on both sides of it grow
        // with the width of the column (and are zero below the maximum width).
        GeometryReader { geometry in
            Form {
                if let failure = model.failure, failure.indicatorID == nil || failure.indicatorID != hidesBannerFor {
                    Section {
                        FailureBanner(model: model, failure: failure)
                    }
                }
                content
            }
            .formStyle(.grouped)
            .contentMargins(.horizontal, SettingsLayout.sideMargin(width: geometry.size.width, for: tab), for: .scrollContent)
            .settingsTopEdge()
        }
        .panelNoAnimation()
    }
}

/// The header of a group: bold, in the primary color, as the System Settings groups have it.
struct SettingsGroupHeader: View {
    let text: String

    var body: some View {
        Text(text)
            .font(.system(size: 13, weight: .semibold))
            .foregroundStyle(.primary)
            .textCase(nil)
            .accessibilityAddTraits(.isHeader)
    }
}

/// The note under a group, in secondary text.
struct SettingsFootnote: View {
    let text: String

    var body: some View {
        Text(text)
            .font(.caption)
            .foregroundStyle(.secondary)
            .fixedSize(horizontal: false, vertical: true)
    }
}

/// The message of a refused change. The title says what happened, so the state is never shown by color alone.
struct FailureBanner: View {
    @Environment(\.colorSchemeContrast) private var contrast
    @ObservedObject var model: SettingsModel
    let failure: SettingsFailure

    var body: some View {
        HStack(alignment: .top, spacing: 10) {
            Image(systemName: "exclamationmark.circle.fill")
                .foregroundStyle(.red)
                .accessibilityHidden(true)
            VStack(alignment: .leading, spacing: 2) {
                Text(model.strings.string("settings.error.title"))
                    .font(.system(size: 13, weight: .semibold))
                Text(failure.message)
                    .font(.system(size: 13))
                    .fixedSize(horizontal: false, vertical: true)
            }
            Spacer(minLength: 0)
            Button(model.strings.string("settings.error.dismiss")) { model.clearFailure() }
                .controlSize(.small)
                .accessibilityHint(model.strings.string("settings.error.dismiss.hint"))
        }
        .padding(.vertical, 4)
        .overlay(alignment: .leading) {
            if contrast == .increased { Rectangle().fill(Color.red).frame(width: 3).offset(x: -12) }
        }
        .accessibilityElement(children: .contain)
    }
}

// MARK: - Row

/// Puts the label on the left and the control on the right of one line. When the control and a readable label do not fit, the
/// control goes to a second line, aligned right, so nothing is clipped. One view tree in both cases, so a field keeps its focus.
struct WrappingRowLayout: SwiftUI.Layout {
    var spacing: CGFloat = 12
    var minimumLabelWidth: CGFloat = 170
    var lineSpacing: CGFloat = 6

    private struct Plan {
        var size: CGSize
        var labelFrame: CGRect
        var controlFrame: CGRect
    }

    private func plan(width proposed: CGFloat?, subviews: Subviews) -> Plan {
        guard subviews.count == 2 else { return Plan(size: .zero, labelFrame: .zero, controlFrame: .zero) }
        let label = subviews[0]
        let control = subviews[1]
        let controlIdeal = control.sizeThatFits(.unspecified)
        guard let width = proposed, width.isFinite else {
            // No width proposed: the ideal single line.
            let labelIdeal = label.sizeThatFits(.unspecified)
            let height = max(labelIdeal.height, controlIdeal.height)
            return Plan(size: CGSize(width: labelIdeal.width + spacing + controlIdeal.width, height: height),
                        labelFrame: CGRect(x: 0, y: (height - labelIdeal.height) / 2, width: labelIdeal.width, height: labelIdeal.height),
                        controlFrame: CGRect(x: labelIdeal.width + spacing, y: (height - controlIdeal.height) / 2, width: controlIdeal.width, height: controlIdeal.height))
        }
        let controlWidth = min(controlIdeal.width, width)
        if controlWidth + spacing + minimumLabelWidth <= width {
            let labelWidth = width - controlWidth - spacing
            let labelSize = label.sizeThatFits(ProposedViewSize(width: labelWidth, height: nil))
            let height = max(labelSize.height, controlIdeal.height)
            return Plan(size: CGSize(width: width, height: height),
                        labelFrame: CGRect(x: 0, y: (height - labelSize.height) / 2, width: labelWidth, height: labelSize.height),
                        controlFrame: CGRect(x: width - controlWidth, y: (height - controlIdeal.height) / 2, width: controlWidth, height: controlIdeal.height))
        }
        let labelSize = label.sizeThatFits(ProposedViewSize(width: width, height: nil))
        let height = labelSize.height + lineSpacing + controlIdeal.height
        return Plan(size: CGSize(width: width, height: height),
                    labelFrame: CGRect(x: 0, y: 0, width: width, height: labelSize.height),
                    controlFrame: CGRect(x: width - controlWidth, y: labelSize.height + lineSpacing, width: controlWidth, height: controlIdeal.height))
    }

    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) -> CGSize {
        plan(width: proposal.width, subviews: subviews).size
    }

    func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) {
        let plan = plan(width: bounds.width, subviews: subviews)
        guard subviews.count == 2 else { return }
        subviews[0].place(at: CGPoint(x: bounds.minX + plan.labelFrame.minX, y: bounds.minY + plan.labelFrame.minY), anchor: .topLeading,
                          proposal: ProposedViewSize(width: plan.labelFrame.width, height: plan.labelFrame.height))
        subviews[1].place(at: CGPoint(x: bounds.minX + plan.controlFrame.minX, y: bounds.minY + plan.controlFrame.minY), anchor: .topLeading,
                          proposal: ProposedViewSize(width: plan.controlFrame.width, height: plan.controlFrame.height))
    }
}

/// A row of a group: an optional leading view (a handle, an item), the title and a note on the left, and the system control on
/// the right. At least 40 points tall.
struct SettingsRow<Control: View>: View {
    let title: String
    var subtitle: String?
    var leading: AnyView?
    var below: AnyView?
    var titleColor: HierarchicalShapeStyle = .primary
    var subtitleIsError = false
    private let control: Control

    init(title: String, subtitle: String? = nil, leading: AnyView? = nil, below: AnyView? = nil,
         titleColor: HierarchicalShapeStyle = .primary, subtitleIsError: Bool = false, @ViewBuilder control: () -> Control) {
        self.title = title
        self.subtitle = subtitle
        self.subtitleIsError = subtitleIsError
        self.leading = leading
        self.below = below
        self.titleColor = titleColor
        self.control = control()
    }

    var body: some View {
        WrappingRowLayout {
            HStack(alignment: .center, spacing: 10) {
                if let leading { leading }
                VStack(alignment: .leading, spacing: 2) {
                    if !title.isEmpty {
                        Text(title)
                            .font(.system(size: 13))
                            .foregroundStyle(titleColor)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                    if let subtitle, !subtitle.isEmpty {
                        Text(subtitle)
                            .font(.system(size: 11))
                            .foregroundStyle(subtitleIsError ? AnyShapeStyle(Color.red) : AnyShapeStyle(.secondary))
                            .fixedSize(horizontal: false, vertical: true)
                    }
                    if let below { below }
                }
                Spacer(minLength: 0)
            }
            control
        }
        .frame(minHeight: SettingsLayout.rowMinHeight)
    }
}

// MARK: - Menu bar item picture

/// The picture of a menu bar item on the color of the menu bar, as the real bar draws it (`MenuBarRenderer`).
struct ItemChip: View {
    @Environment(\.colorScheme) private var scheme
    @Environment(\.colorSchemeContrast) private var contrast
    let image: NSImage?
    var fallbackText = ""
    var width: CGFloat = SettingsLayout.chipWidth

    var body: some View {
        let colors = scheme == .dark ? VitalisTokens.dark : VitalisTokens.light
        let ink = PanelTheme.color(colors.trayInk)
        Group {
            if let image {
                Image(nsImage: image)
                    .renderingMode(image.isTemplate ? .template : .original)
                    .foregroundStyle(ink)
            } else {
                Text(fallbackText)
                    .font(.system(size: 11, weight: .semibold))
                    .foregroundStyle(ink)
            }
        }
        .padding(.horizontal, 6)
        .frame(width: width, height: 26, alignment: .leading)
        .background(PanelTheme.color(colors.taskbar), in: RoundedRectangle(cornerRadius: 7, style: .continuous))
        .overlay {
            if contrast == .increased {
                RoundedRectangle(cornerRadius: 7, style: .continuous).stroke(PanelTheme.color(colors.borderStrong), lineWidth: 1)
            }
        }
        .accessibilityHidden(true)
    }
}

// MARK: - Number box

/// A box for a number with its unit and the stepper buttons. It sends the value when the user presses Return or leaves the box,
/// and shows the stored value again afterwards, so a refused value never stays on screen.
struct NumberBox: View {
    let value: Double?
    let unit: String
    let accessibilityName: String
    let format: (Double) -> String
    let commit: (String) -> Void
    @State private var text = ""
    @FocusState private var focused: Bool

    var body: some View {
        HStack(spacing: 6) {
            TextField("", text: $text)
                .textFieldStyle(.roundedBorder)
                .multilineTextAlignment(.trailing)
                .frame(width: 56)
                .focused($focused)
                .onSubmit { send() }
                .onChange(of: focused) { _, isFocused in
                    if !isFocused { send() }
                }
                .accessibilityLabel(accessibilityName)
            Stepper("", onIncrement: { step(1) }, onDecrement: { step(-1) })
                .labelsHidden()
                .accessibilityLabel(accessibilityName)
            Text(unit)
                .font(.system(size: 13))
                .foregroundStyle(.secondary)
                .frame(minWidth: 18, alignment: .leading)
                .accessibilityHidden(true)
        }
        .onAppear { showStored() }
        .onChange(of: value) { _, _ in
            if !focused { showStored() }
        }
    }

    private func step(_ delta: Double) {
        guard let value else { return }
        commit(format(value + delta))
        showStored()
    }

    private func showStored() {
        text = value.map(format) ?? ""
    }

    private func send() {
        let typed = text
        if typed != (value.map(format) ?? "") { commit(typed) }
        showStored()
    }
}
