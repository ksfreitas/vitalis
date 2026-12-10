import AppKit
import SwiftUI

/// The Disk panel: the header of the selected disk (with the free space of all listed disks), the history
/// (mirrored bars: read above the axis, write below), the numbers, the disk list and the top processes by I/O.
struct DiskPanelView: View {
    @ObservedObject var model: PanelModel
    let texts: PanelTexts

    var body: some View {
        let disk = model.selectedDisk
        let header = texts.header(module: model.module, details: model.details, disk: disk)
        PanelScaffold {
            PanelHeaderView(header: header)
            if let details = model.details, header.state != .unavailable || !details.disks.isEmpty {
                if header.state != .unavailable {
                    HistoryCard(model: model, texts: texts)
                    let rows = texts.numberRows(module: "disk", details: details, disk: disk)
                    if !rows.isEmpty { NumbersCard(title: nil, rows: rows) }
                }
                if !details.disks.isEmpty {
                    DiskListCard(disks: details.disks, selectedID: disk?.id, texts: texts) { model.selectDisk(at: $0) }
                }
                if header.state != .unavailable {
                    ProcessesCard(
                        title: texts.strings.string("panel.title.processes"),
                        rows: texts.processRows(module: "disk", details: details, percentScale: false),
                        emptyText: texts.processEmptyText(module: "disk")
                    )
                }
            }
        }
    }
}

/// The layout of the disk list. At most `maxVisibleVolumes` rows show at once, and a longer list scrolls inside the card
/// at that height, so the card has the same height for three volumes or eight. Pure, so the tests check it without a view.
enum DiskListLayout {
    /// The volumes that show at once.
    static let maxVisibleVolumes = 3
    /// The gap between two rows, and between the two lines of a row.
    static let gap: CGFloat = 2

    /// The height of one row: two lines of text at the readout size (the second line is its tallest item), the gap
    /// between them and the tight padding above and below. The line heights come from the font metrics, as
    /// `SubtitleMetrics` takes them, so the row keeps the height its text needs.
    static let rowHeight: CGFloat = 2 * PanelLayout.tight + lineHeight(headlineFont) + gap + lineHeight(detailFont)

    private static let headlineFont = NSFont.systemFont(ofSize: CGFloat(VitalisTokens.readoutFontSize))
    private static let detailFont = NSFont.monospacedSystemFont(ofSize: CGFloat(VitalisTokens.readoutFontSize), weight: .regular)

    /// The line height of `font`, rounded up as `SubtitleMetrics` rounds it.
    private static func lineHeight(_ font: NSFont) -> CGFloat {
        ceil(NSLayoutManager().defaultLineHeight(for: font))
    }

    /// The number of rows that show at once: one per volume, up to `maxVisibleVolumes`.
    static func visibleRows(volumeCount: Int) -> Int {
        Swift.min(Swift.max(volumeCount, 0), maxVisibleVolumes)
    }

    /// True when the list holds more volumes than the card shows, so it scrolls.
    static func scrolls(volumeCount: Int) -> Bool {
        volumeCount > maxVisibleVolumes
    }

    /// The height of the rows that show, with the gaps between them. Zero without volumes.
    static func listHeight(volumeCount: Int) -> CGFloat {
        let rows = visibleRows(volumeCount: volumeCount)
        guard rows > 0 else { return 0 }
        return CGFloat(rows) * rowHeight + CGFloat(rows - 1) * gap
    }
}

/// The list of monitored disks. One row per disk: its name and note, a bar with the state color, the used
/// percentage and the state word. The selected row has a pill behind it. The list is one tab stop: Up and Down move
/// the selection, Home and End go to the first and the last disk. The selected row is scrolled into view, so a list
/// longer than `DiskListLayout.maxVisibleVolumes` shows the keyboard selection.
struct DiskListCard: View {
    @Environment(\.colorScheme) private var scheme
    @FocusState private var isFocused: Bool
    @Environment(\.rowGraphHost) private var graphHost

    let disks: [DiskEntry]
    let selectedID: String?
    let texts: PanelTexts
    let onSelect: (Int) -> Void

    private static let barWidth: CGFloat = 140

    var body: some View {
        let theme = PanelTheme(scheme)
        let selected = disks.firstIndex { $0.id == selectedID } ?? 0
        PanelCard {
            SectionTitle(text: texts.strings.string("panel.disk.title.list"))
            ScrollViewReader { proxy in
                Group {
                    if DiskListLayout.scrolls(volumeCount: disks.count) {
                        ScrollView(.vertical) { rows(theme: theme, selected: selected) }
                            .frame(height: DiskListLayout.listHeight(volumeCount: disks.count))
                    } else {
                        rows(theme: theme, selected: selected)
                    }
                }
                .focusable()
                .focused($isFocused)
                .focusEffectDisabled()
                .panelFocusRing(isFocused)
                .onKeyPress(phases: [.down, .repeat]) { press in
                    // The list holds the focus, so the chart of the selected row takes Left, Right and Esc (decision 11).
                    if let graphHost, let key = DiskListLogic.graphKey(press.key), graphHost.handleKey(key) { return .handled }
                    guard let target = DiskListLogic.selection(after: press.key, from: selected, count: disks.count) else {
                        return DiskListLogic.isListKey(press.key) ? .handled : .ignored
                    }
                    onSelect(target)
                    return .handled
                }
                // The selected row is shown when the card appears and after each keyboard move.
                .onChange(of: selected, initial: true) { _, index in
                    proxy.scrollTo(index)
                }
                // While the list has the focus, the selected row stands for the focused row of the chart.
                .onChange(of: isFocused) { _, focused in
                    guard let graphHost, let id = graphID(at: selected) else { return }
                    graphHost.rowFocused(id, entered: focused)
                }
                .onChange(of: selected) { old, new in
                    guard isFocused, let graphHost else { return }
                    if let id = graphID(at: old) { graphHost.rowFocused(id, entered: false) }
                    // After the scroll into view, so the chart is placed on the row where it ends up.
                    if let id = graphID(at: new) {
                        DispatchQueue.main.async { graphHost.rowFocused(id, entered: true) }
                    }
                }
            }
        }
    }

    private func rows(theme: PanelTheme, selected: Int) -> some View {
        VStack(spacing: DiskListLayout.gap) {
            ForEach(Array(disks.enumerated()), id: \.offset) { index, disk in
                row(disk, selected: index == selected, theme: theme)
                    .id(index)
                    .contentShape(Rectangle())
                    .onTapGesture { onSelect(index) }
                    .accessibilityElement(children: .ignore)
                    .accessibilityLabel(name(of: disk))
                    .accessibilityValue(accessibilityValue(of: disk))
                    .accessibilityAddTraits(index == selected ? [.isButton, .isSelected] : .isButton)
                    .accessibilityAction { onSelect(index) }
                    // The list holds the focus; the row only hovers and shows the chart icon (FR-010, FR-015).
                    .rowGraphRow(id: disk.usedGraphID, iconAlignment: .bottomTrailing, focusable: false, isActive: isFocused && index == selected)
            }
        }
    }

    /// The chart id of the row at `index`, nil without a history.
    private func graphID(at index: Int) -> String? {
        disks.indices.contains(index) ? disks[index].usedGraphID : nil
    }

    private func name(of disk: DiskEntry) -> String {
        texts.diskName(disk)
    }

    private func usedText(_ disk: DiskEntry) -> String {
        texts.diskUsedText(disk)
    }

    private func accessibilityValue(of disk: DiskEntry) -> String {
        var parts = [usedText(disk), texts.localization.stateWord(disk.state)]
        let note = texts.diskNote(disk)
        if !note.isEmpty { parts.append(note) }
        return parts.joined(separator: ", ")
    }

    private func row(_ disk: DiskEntry, selected: Bool, theme: PanelTheme) -> some View {
        VStack(alignment: .leading, spacing: DiskListLayout.gap) {
            DiskRowHeadline(name: name(of: disk), note: texts.diskNote(disk))
            HStack(spacing: PanelLayout.gap) {
                ShareBar(fraction: disk.usedPercent.map { $0 / 100 }, fill: theme.state(disk.state), width: DiskListCard.barWidth)
                Text(usedText(disk)).font(PanelFont.readout).foregroundStyle(theme.ink).frame(width: 44, alignment: .trailing)
                Text(texts.localization.stateWord(disk.state)).font(PanelFont.caption).foregroundStyle(theme.ink).lineLimit(1)
                Spacer(minLength: 0)
            }
        }
        .padding(.horizontal, PanelLayout.tight)
        .padding(.vertical, PanelLayout.tight)
        // Every row has the height of `DiskListLayout.rowHeight`, so the list height is the same for any volume count.
        .frame(height: DiskListLayout.rowHeight)
        .background(selected ? theme.surface : Color.clear, in: RoundedRectangle(cornerRadius: PanelLayout.smallRadius))
    }
}

/// The first line of a disk row: the volume name and the note (the free space or the reason). The note keeps its
/// full width and the name is the part that gives way, so the free space is never shown with an ellipsis while
/// the row has room for it.
struct DiskRowHeadline: View {
    @Environment(\.colorScheme) private var scheme
    let name: String
    let note: String

    var body: some View {
        let theme = PanelTheme(scheme)
        HStack(spacing: PanelLayout.gap) {
            Text(name).font(PanelFont.label).foregroundStyle(theme.ink).lineLimit(1).truncationMode(.tail)
            Spacer(minLength: 0)
            Text(note).font(PanelFont.caption).foregroundStyle(theme.inkMuted)
                .lineLimit(1)
                .layoutPriority(1)
        }
    }
}

/// Keyboard rules of the disk list.
enum DiskListLogic {
    /// The keys the floating chart of the selected row takes while the list has the focus.
    static func graphKey(_ key: KeyEquivalent) -> RowGraphKey? {
        switch key {
        case .leftArrow: return .left
        case .rightArrow: return .right
        case .escape: return .escape
        default: return nil
        }
    }

    static func isListKey(_ key: KeyEquivalent) -> Bool {
        [.upArrow, .downArrow, .home, .end].contains(key)
    }

    /// The row selected after `key`, nil when it does not change (an end was reached, or another key).
    static func selection(after key: KeyEquivalent, from current: Int, count: Int) -> Int? {
        guard count > 0 else { return nil }
        let target: Int
        switch key {
        case .upArrow: target = Swift.max(current - 1, 0)
        case .downArrow: target = Swift.min(current + 1, count - 1)
        case .home: target = 0
        case .end: target = count - 1
        default: return nil
        }
        return target == current ? nil : target
    }
}
