import SwiftUI
import UniformTypeIdentifiers

/// The names of the indicator rows.
enum IndicatorNames {
    /// The name of a row: the catalog name, and the label the user chose for a disk.
    static func display(_ row: IndicatorRow, localization: Localization) -> String {
        var name = localization.indicatorName(row.id)
        if SettingsCatalog.diskSlot(of: row.id) != nil, !row.label.isEmpty { name += " " + row.label }
        return name
    }
}

/// An indicator whose options sheet is open.
struct IndicatorOptionsTarget: Identifiable, Equatable {
    var id: String
}

/// Menu bar: a header, a live preview on a light and a dark menu bar, and the list of items. Each item has a drag handle, its
/// real menu bar picture, its name and format, a format menu, a visibility switch and an options button.
struct MenuBarPage: View {
    @ObservedObject var model: SettingsModel
    @Environment(\.settingsFilter) private var filter
    @State private var options: IndicatorOptionsTarget?
    @State private var confirmingRestore = false
    @State private var dropTarget: String?
    @State private var draggedID: String?

    private var strings: SettingsStrings { model.strings }

    private func name(_ row: IndicatorRow) -> String { IndicatorNames.display(row, localization: model.localization) }

    /// The rows the search keeps. While a search is active the list cannot be reordered, because the shown rows are not the list.
    private var shownRows: [IndicatorRow] {
        model.rows.filter { filter.shows(name($0)) }
    }

    var body: some View {
        SettingsForm(model: model, tab: .indicators, hidesBannerFor: options?.id) {
            if !shownRows.isEmpty {
                Section {
                    reorderableRows
                } header: {
                    // The header and the preview sit above the list, outside its rounded group.
                    VStack(alignment: .leading, spacing: 14) {
                        if !filter.isActive {
                            MenuBarHero(title: strings.string("settings.indicators.title"), sentence: strings.string("settings.indicators.hero"))
                            MenuBarPreview(model: model)
                        }
                        SettingsGroupHeader(text: strings.string("settings.indicators.list.heading"))
                    }
                    .padding(.bottom, 2)
                } footer: {
                    VStack(alignment: .leading, spacing: 8) {
                        SettingsFootnote(text: strings.string("settings.indicators.keys.hint"))
                        // The restore button sits under the list, outside its rounded box.
                        if !filter.isActive {
                            HStack {
                                Spacer()
                                Button(strings.string("settings.indicators.restore")) { confirmingRestore = true }
                                    .accessibilityHint(strings.string("settings.indicators.restore.body"))
                                    .disabled(model.isUnreadable)
                            }
                        }
                    }
                }
            }
        }
        .onAppear { model.refreshCapabilities() }
        .sheet(item: $options) { target in
            IndicatorOptionsSheet(model: model, id: target.id)
        }
        .confirmationDialog(strings.string("settings.indicators.restore.title"), isPresented: $confirmingRestore, titleVisibility: .visible) {
            Button(strings.string("settings.indicators.restore.confirm")) { model.restoreIndicators() }
            Button(strings.string("settings.indicators.restore.cancel"), role: .cancel) {}
        } message: {
            Text(strings.string("settings.indicators.restore.body"))
        }
    }

    /// The rows drag with `.onDrag` and drop with `.onDrop`, both on the whole row: `.onMove` works only in a `List`, and this page is a grouped `Form`. The drop proposes a move, so the cursor shows no "+".
    private var reorderableRows: some View {
        ForEach(shownRows) { row in
            itemRow(row)
        }
    }

    // MARK: Row

    private func itemRow(_ row: IndicatorRow) -> some View {
        let title = name(row)
        let content = SettingsRow(
            title: title, subtitle: subtitle(of: row),
            leading: AnyView(HStack(spacing: 8) {
                ReorderHandle(name: title, strings: strings, canMoveUp: model.canMove(row.id, by: -1), canMoveDown: model.canMove(row.id, by: 1),
                              enabled: !filter.isActive) { model.move(row.id, by: $0) }
                ItemPicture(model: model, id: row.id)
            })
        ) {
            HStack(spacing: 10) {
                Picker(strings.string("settings.indicators.style.named", title), selection: Binding(
                    get: { row.style },
                    set: { model.setStyle(row.id, $0) }
                )) {
                    ForEach(row.allowedStyles, id: \.self) { style in
                        Text(strings.string(SettingsCatalog.styleNameKey(style))).tag(style)
                    }
                }
                .labelsHidden()
                .pickerStyle(.menu)
                .fixedSize()
                Toggle(strings.string("settings.indicators.visible.named", title), isOn: Binding(
                    get: { row.visible },
                    set: { model.setVisible(row.id, $0) }
                ))
                .labelsHidden()
                .toggleStyle(.switch)
                .controlSize(.small)
                .accessibilityValue(strings.string(row.visible ? "settings.state.on" : "settings.state.off"))
                Button {
                    options = IndicatorOptionsTarget(id: row.id)
                } label: {
                    Image(systemName: "info.circle")
                        .font(.system(size: 15))
                        .foregroundStyle(.secondary)
                }
                .buttonStyle(.borderless)
                .help(strings.string("settings.indicators.info.named", title))
                .accessibilityLabel(strings.string("settings.indicators.info.named", title))
            }
        }
        .accessibilityElement(children: .contain)
        .accessibilityLabel(title)
        .accessibilityAction(named: Text(strings.string("settings.indicators.menu.up"))) { model.move(row.id, by: -1) }
        .accessibilityAction(named: Text(strings.string("settings.indicators.menu.down"))) { model.move(row.id, by: 1) }
        .contextMenu {
            Button(strings.string("settings.indicators.menu.up")) { model.move(row.id, by: -1) }
                .disabled(!model.canMove(row.id, by: -1) || filter.isActive)
            Button(strings.string("settings.indicators.menu.down")) { model.move(row.id, by: 1) }
                .disabled(!model.canMove(row.id, by: 1) || filter.isActive)
        }
        .background(dropTarget == row.id ? Color.accentColor.opacity(0.12) : Color.clear)
        .onDrop(of: [.plainText], delegate: RowDropDelegate(
            isEnabled: !filter.isActive && draggedID != nil,
            onEnter: { dropTarget = row.id },
            onExit: { if dropTarget == row.id { dropTarget = nil } },
            onDrop: {
                dropTarget = nil
                defer { draggedID = nil }
                guard let id = draggedID else { return false }
                return drop([id], onto: row.id)
            }
        ))
        return draggable(row, content)
    }

    /// The row, dragged by any part of it that is not a control (the controls take the mouse first). While a search is active the shown
    /// rows are not the list, so the row does not start a drag. The drag picture is the row itself.
    @ViewBuilder
    private func draggable<Content: View>(_ row: IndicatorRow, _ content: Content) -> some View {
        if filter.isActive {
            content
        } else {
            content.onDrag {
                draggedID = row.id
                return NSItemProvider(object: row.id as NSString)
            }
        }
    }

    /// Drops the dragged row on `target`: it goes after the target when it came from above, before it when it came from below.
    private func drop(_ ids: [String], onto target: String) -> Bool {
        guard !filter.isActive, let id = ids.first else { return false }
        let order = model.rows.map(\.id)
        guard let from = order.firstIndex(of: id), let to = order.firstIndex(of: target), from != to else { return false }
        model.moveIndicators(from: IndexSet(integer: from), to: from < to ? to + 1 : to)
        return true
    }

    private func subtitle(of row: IndicatorRow) -> String {
        if let reason = row.unavailableReason {
            return strings.string("settings.indicators.unavailable.format", model.localization.reasonText(code: reason))
        }
        return row.visible ? strings.string(SettingsCatalog.styleNameKey(row.style)) : strings.string("settings.indicators.hidden")
    }
}

/// The drop of a row on another row. It proposes a move, so the cursor shows no "+" (a copy), which `.dropDestination` would show.
struct RowDropDelegate: DropDelegate {
    let isEnabled: Bool
    let onEnter: () -> Void
    let onExit: () -> Void
    let onDrop: () -> Bool

    func validateDrop(info: DropInfo) -> Bool { isEnabled }
    func dropEntered(info: DropInfo) { onEnter() }
    func dropExited(info: DropInfo) { onExit() }
    func dropUpdated(info: DropInfo) -> DropProposal? { DropProposal(operation: isEnabled ? .move : .forbidden) }
    func performDrop(info: DropInfo) -> Bool { onDrop() }
}

// MARK: - Handle

/// The drag handle of a row. The rows move by drag; this handle also takes the keyboard: with the handle focused, Option and the
/// up or down arrow move the row (the same as the Move up and Move down actions of VoiceOver and of the context menu).
struct ReorderHandle: View {
    let name: String
    let strings: SettingsStrings
    let canMoveUp: Bool
    let canMoveDown: Bool
    var enabled = true
    let move: (Int) -> Void

    var body: some View {
        GlyphView(glyph: .drag, size: 14, ink: .secondary)
            .opacity(enabled ? 1 : 0.35)
            .padding(2)
            .contentShape(Rectangle())
            .focusable(enabled)
            .onKeyPress(phases: [.down, .repeat]) { press in
                guard enabled, press.modifiers.contains(.option) else { return .ignored }
                switch press.key {
                case .upArrow:
                    guard canMoveUp else { return .ignored }
                    move(-1)
                    return .handled
                case .downArrow:
                    guard canMoveDown else { return .ignored }
                    move(1)
                    return .handled
                default:
                    return .ignored
                }
            }
            .help(strings.string("settings.indicators.drag.help"))
            .accessibilityElement(children: .ignore)
            .accessibilityLabel(strings.string("settings.indicators.drag.named", name))
            .accessibilityHint(strings.string("settings.indicators.drag.help"))
            .accessibilityAddTraits(.isButton)
    }
}

/// The picture of an item in its row, on the color of the menu bar of the window's appearance.
struct ItemPicture: View {
    @Environment(\.colorScheme) private var scheme
    @ObservedObject var model: SettingsModel
    let id: String

    var body: some View {
        ItemChip(image: model.previewImage(for: id, dark: scheme == .dark))
    }
}

// MARK: - Header and preview

/// The large icon and the sentence at the top of the page.
struct MenuBarHero: View {
    let title: String
    let sentence: String

    var body: some View {
        VStack(spacing: 6) {
            SidebarTile(glyph: .menuBar, color: SettingsTileColor.teal, side: 52)
            Text(title)
                .font(.system(size: 22, weight: .bold))
                .accessibilityAddTraits(.isHeader)
            Text(sentence)
                .font(.system(size: 13))
                .foregroundStyle(.secondary)
                .multilineTextAlignment(.center)
                .frame(maxWidth: 420)
                .fixedSize(horizontal: false, vertical: true)
        }
        .frame(maxWidth: .infinity)
        .padding(.top, 6)
    }
}

/// Two menu bars side by side when they fit, one above the other when they do not.
struct AdaptivePairLayout: SwiftUI.Layout {
    var minimumItemWidth: CGFloat = 280
    var spacing: CGFloat = 8

    private func sideBySide(width: CGFloat) -> Bool { width >= 2 * minimumItemWidth + spacing }

    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) -> CGSize {
        let width = proposal.width ?? 2 * minimumItemWidth + spacing
        let height = subviews.map { $0.sizeThatFits(ProposedViewSize(width: width, height: nil)).height }.max() ?? 0
        return sideBySide(width: width) ? CGSize(width: width, height: height) : CGSize(width: width, height: CGFloat(subviews.count) * height + CGFloat(max(subviews.count - 1, 0)) * spacing)
    }

    func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) {
        let wide = sideBySide(width: bounds.width)
        let itemWidth = wide ? (bounds.width - spacing) / CGFloat(max(subviews.count, 1)) : bounds.width
        var x = bounds.minX
        var y = bounds.minY
        for subview in subviews {
            let size = subview.sizeThatFits(ProposedViewSize(width: itemWidth, height: nil))
            subview.place(at: CGPoint(x: x, y: y), anchor: .topLeading, proposal: ProposedViewSize(width: itemWidth, height: size.height))
            if wide { x += itemWidth + spacing } else { y += size.height + spacing }
        }
    }
}

/// The preview of the menu bar: the visible items in list order on a light and a dark bar, with a clock. The pictures come from
/// `MenuBarRenderer`, the code that draws the real items, so the preview is never a second drawing.
struct MenuBarPreview: View {
    @ObservedObject var model: SettingsModel

    var body: some View {
        AdaptivePairLayout {
            MenuBarBar(model: model, dark: false, caption: model.strings.string("settings.indicators.preview.light"))
            MenuBarBar(model: model, dark: true, caption: model.strings.string("settings.indicators.preview.dark"))
        }
    }
}

/// One menu bar swatch. It scrolls sideways when the items do not fit, as the real bar hides the items that do not.
struct MenuBarBar: View {
    @Environment(\.colorSchemeContrast) private var contrast
    @ObservedObject var model: SettingsModel
    let dark: Bool
    let caption: String

    var body: some View {
        let colors = dark ? VitalisTokens.dark : VitalisTokens.light
        let ink = PanelTheme.color(colors.trayInk)
        let items = model.previewItems(dark: dark)
        GeometryReader { geometry in
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 12) {
                    if items.isEmpty {
                        Text(model.strings.string("settings.indicators.preview.empty"))
                            .font(.system(size: 11))
                            .foregroundStyle(ink)
                    }
                    ForEach(items) { item in
                        Image(nsImage: item.image)
                            .renderingMode(item.image.isTemplate ? .template : .original)
                            .foregroundStyle(ink)
                            .accessibilityLabel(item.accessibilityLabel)
                    }
                    TimelineView(.everyMinute) { context in
                        Text(context.date, format: .dateTime.weekday(.abbreviated).day().month(.abbreviated).hour().minute())
                            .environment(\.locale, model.strings.locale)
                            .font(.system(size: 13, weight: .medium))
                            .foregroundStyle(ink)
                            .lineLimit(1)
                            .fixedSize()
                    }
                }
                .padding(.horizontal, 10)
                .frame(minWidth: geometry.size.width, minHeight: 28, alignment: .trailing)
            }
        }
        .frame(height: 28)
        .background(PanelTheme.color(colors.taskbar), in: RoundedRectangle(cornerRadius: 9, style: .continuous))
        .overlay {
            RoundedRectangle(cornerRadius: 9, style: .continuous)
                .stroke(PanelTheme.color(contrast == .increased ? colors.borderStrong : colors.border), lineWidth: contrast == .increased ? 2 : 0.5)
        }
        .accessibilityElement(children: .contain)
        .accessibilityLabel(caption)
    }
}

// MARK: - Options sheet

/// The sheet of one item: thresholds, the alert color and the history (or the unit, for a rate), with Restore default and OK.
/// The sheet is as tall as its content, up to `maximumHeight`; the grouped form scrolls beyond that, and the header and the footer stay in view.
struct IndicatorOptionsSheet: View {
    @Environment(\.dismiss) private var dismiss
    @ObservedObject var model: SettingsModel
    let id: String

    private var strings: SettingsStrings { model.strings }

    // MARK: Height

    /// The tallest the sheet is drawn, in points: the smallest window's height less 40 points of margin, so the sheet always fits
    /// the smallest window and its footer is never cut off.
    static let maximumHeight: CGFloat = SettingsLayout.minimumSize.height - 40
    /// The header, the footer and the description of the network item, in points, at most (an estimate). The grouped form gets what is
    /// left of the maximum.
    static let chromeHeight: CGFloat = 150
    /// The shortest form, in points: its first row and the margins of its group, so that the form always shows a row.
    static let minimumFormHeight: CGFloat = 120
    /// The height of one row of the grouped form, in points (an estimate: the 40 point row, its padding and its separator).
    static let rowHeight: CGFloat = 62
    /// The margins of the grouped form around its first group, in points (an estimate).
    static let groupMarginsHeight: CGFloat = 28
    /// The error message of a refused change, in points, on top of the margins (an estimate).
    static let errorHeight: CGFloat = 36
    /// The scale section without its two rows, in points: its header, its helper text and the space before it (an estimate).
    static let scaleSectionHeight: CGFloat = 88

    /// The estimated natural height of the grouped form: its rows, its margins, the error message and the scale section.
    static func naturalFormHeight(rowCount: Int, showsError: Bool, showsScale: Bool) -> CGFloat {
        CGFloat(rowCount) * rowHeight + groupMarginsHeight + (showsError ? errorHeight : 0) + (showsScale ? scaleSectionHeight : 0)
    }

    /// The height the grouped form is drawn at: its natural height, never shorter than the minimum and never taller than the maximum
    /// minus the header and the footer. The height is estimated from the rows. The form scrolls, so an estimate that is short shows a
    /// scroller and never cuts a row.
    static func formHeight(rowCount: Int, showsError: Bool, showsScale: Bool) -> CGFloat {
        let natural = naturalFormHeight(rowCount: rowCount, showsError: showsError, showsScale: showsScale)
        return min(max(natural, minimumFormHeight), maximumHeight - chromeHeight)
    }

    var body: some View {
        if let row = model.row(id) {
            content(row)
        } else {
            Text(strings.string("settings.error.generic")).padding(24)
        }
    }

    /// The temperature scale: the minimum and the maximum that the chart and the ring of the temperature (or GPU temperature) are drawn between.
    /// A value out of its range is clamped, and a pair with less than 20 degrees between its ends is refused by the model.
    private func scaleSection(_ row: IndicatorRow, title: String, unit: String) -> some View {
        Section {
            SettingsRow(title: strings.string("settings.indicators.scale.minimum")) {
                NumberBox(value: Double(row.scaleMinC ?? SettingsCatalog.defaultScaleMin), unit: unit,
                          accessibilityName: strings.string("settings.indicators.scale.minimum.named", title),
                          format: { strings.number($0) }, commit: { model.setScale(row.id, .minimum, text: $0) })
            }
            SettingsRow(title: strings.string("settings.indicators.scale.maximum")) {
                NumberBox(value: Double(row.scaleMaxC ?? SettingsCatalog.defaultScaleMax), unit: unit,
                          accessibilityName: strings.string("settings.indicators.scale.maximum.named", title),
                          format: { strings.number($0) }, commit: { model.setScale(row.id, .maximum, text: $0) })
            }
        } header: {
            Text(strings.string("settings.indicators.scale"))
        } footer: {
            Text(strings.string("settings.indicators.scale.description"))
        }
    }

    private func content(_ row: IndicatorRow) -> some View {
        let title = IndicatorNames.display(row, localization: model.localization)
        let unit = strings.string(row.policy.maxThreshold > 100 ? "settings.indicators.unit.celsius" : "settings.indicators.unit.percent")
        let failure = model.failure.flatMap { $0.indicatorID == row.id ? $0 : nil }
        // The scale is drawn only by the chart and the ring of the temperature.
        let showsScale = SettingsCatalog.hasScale(row.id) && (row.style == "chart" || row.style == "ring")
        let rowCount = (row.policy.hasThresholds ? 4 : 3) + (showsScale ? 2 : 0)
        return VStack(spacing: 0) {
            HStack(spacing: 10) {
                ItemPicture(model: model, id: row.id)
                Text(title)
                    .font(.system(size: 13, weight: .bold))
                    .accessibilityAddTraits(.isHeader)
                Spacer()
            }
            .padding(.horizontal, 20)
            .padding(.top, 18)
            if row.id == StatusItemFusion.networkID {
                Text(strings.string("settings.indicators.network.description"))
                    .font(.system(size: 12))
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.horizontal, 20)
                    .padding(.top, 8)
            }
            Form {
                Section {
                    if row.policy.hasThresholds {
                        SettingsRow(title: strings.string("settings.indicators.warning.from")) {
                            NumberBox(value: row.warn, unit: unit, accessibilityName: strings.string("settings.indicators.warning.named", title),
                                      format: { strings.number($0) }, commit: { model.setThreshold(row.id, .warn, text: $0) })
                        }
                        SettingsRow(title: strings.string("settings.indicators.critical.from")) {
                            NumberBox(value: row.crit, unit: unit, accessibilityName: strings.string("settings.indicators.critical.named", title),
                                      format: { strings.number($0) }, commit: { model.setThreshold(row.id, .crit, text: $0) })
                        }
                        SettingsRow(title: strings.string("settings.indicators.alert_color"), subtitle: strings.string("settings.indicators.alert_color.description")) {
                            Toggle(strings.string("settings.indicators.alert_color.named", title), isOn: Binding(
                                get: { row.alertColor },
                                set: { model.setAlertColor(row.id, $0) }
                            ))
                            .labelsHidden()
                            .toggleStyle(.switch)
                            .controlSize(.small)
                            .accessibilityValue(strings.string(row.alertColor ? "settings.state.on" : "settings.state.off"))
                        }
                    } else {
                        SettingsRow(title: strings.string("settings.indicators.rate.unit"), subtitle: strings.string("settings.indicators.rate.unit.description")) {
                            Picker(strings.string("settings.indicators.rate.unit.named", title), selection: Binding(
                                get: { row.unit },
                                set: { model.setUnit(row.id, $0) }
                            )) {
                                ForEach(NetUnitChoice.allCases, id: \.self) { choice in
                                    Text(strings.string("settings.indicators.unit.\(choice.rawValue)")).tag(choice)
                                }
                            }
                            .labelsHidden()
                            .pickerStyle(.menu)
                            .fixedSize()
                        }
                    }
                    SettingsRow(title: strings.string("settings.indicators.keep_history"), subtitle: strings.string("settings.indicators.keep_history.description")) {
                        Toggle(strings.string("settings.indicators.keep_history.named", title), isOn: Binding(
                            get: { row.keepHistoryHidden },
                            set: { model.setKeepHistory(row.id, $0) }
                        ))
                        .labelsHidden()
                        .toggleStyle(.switch)
                        .controlSize(.small)
                        .accessibilityValue(strings.string(row.keepHistoryHidden ? "settings.state.on" : "settings.state.off"))
                    }
                } footer: {
                    if let failure {
                        Text(failure.message)
                            .font(.caption)
                            .foregroundStyle(.red)
                            .fixedSize(horizontal: false, vertical: true)
                            .accessibilityLabel(failure.message)
                    }
                }
                if showsScale {
                    scaleSection(row, title: title, unit: unit)
                }
            }
            // The grouped form is the scroller, as on the pages. Its height is capped, so taller content scrolls here, and the header and
            // the footer around it stay in view.
            .formStyle(.grouped)
            .frame(height: IndicatorOptionsSheet.formHeight(rowCount: rowCount, showsError: failure != nil, showsScale: showsScale))
            HStack {
                Button(strings.string("settings.indicators.sheet.restore")) { model.restoreIndicator(row.id) }
                Spacer()
                Button(strings.string("settings.indicators.sheet.done")) {
                    model.clearFailure()
                    dismiss()
                }
                .keyboardShortcut(.defaultAction)
            }
            .padding(.horizontal, 20)
            .padding(.bottom, 18)
        }
        .frame(width: 460)
        .accessibilityElement(children: .contain)
        .accessibilityLabel(strings.string("settings.indicators.info.named", title))
    }
}
