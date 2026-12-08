import SwiftUI

/// The names of a disk row, shared by the page and the search.
@MainActor
enum DiskNames {
    /// The volume name of a disk, as the row shows it.
    static func title(of disk: DiskSetting, model: SettingsModel) -> String {
        let strings = model.strings
        let volumes = model.volumes ?? []
        let resolved = DiskRules.resolvedID(of: disk.id, systemVolume: model.capabilities?.systemVolume)
        if DiskRules.isDisconnected(diskID: disk.id, volumes: model.volumes) { return strings.string("settings.disks.disconnected") }
        guard let volume = volumes.first(where: { $0.id == resolved }) else { return strings.string("settings.disks.volume_unknown") }
        return volume.name.isEmpty ? volume.mount : volume.name
    }
}

/// Disks: the monitored volumes. Each row has the item of the disk, the volume name and size, a thin usage bar and the label
/// field, which updates the item as you type. The plus and minus buttons sit under the list, as in macOS lists.
struct DisksPage: View {
    @ObservedObject var model: SettingsModel
    @Environment(\.settingsFilter) private var filter
    @State private var selectedSlot: Int?

    private var strings: SettingsStrings { model.strings }
    private var sortedDisks: [DiskSetting] { model.disks.sorted { $0.slot < $1.slot } }

    var body: some View {
        SettingsForm(model: model, tab: .disks) {
            Section {
                if model.volumes == nil {
                    SettingsFootnote(text: strings.string("settings.disks.error_volumes"))
                }
                ForEach(sortedDisks.filter { filter.shows(DiskNames.title(of: $0, model: model)) }, id: \.slot) { disk in
                    DiskRow(model: model, disk: disk, isSelected: selectedSlot == disk.slot) { selectedSlot = disk.slot }
                }
                if !filter.isActive { listButtons }
            } header: {
                SettingsGroupHeader(text: strings.string("settings.disks.section"))
            } footer: {
                SettingsFootnote(text: strings.string("settings.disks.note"))
            }
        }
        .onAppear { model.refreshCapabilities() }
    }

    // MARK: Plus and minus

    private var canRemoveSelected: Bool {
        guard let selectedSlot else { return false }
        return DiskRules.canRemove(slot: selectedSlot)
    }

    private var listButtons: some View {
        let addState = model.addDiskState
        return HStack(spacing: 0) {
            Button {
                model.addDisk()
            } label: {
                Image(systemName: "plus").frame(width: 28, height: 22)
            }
            .disabled(addState != .enabled)
            .help(addHelp(addState))
            .accessibilityLabel(strings.string("settings.disks.add"))
            .accessibilityHint(addHelp(addState))
            Divider().frame(height: 14)
            Button {
                if let slot = selectedSlot, DiskRules.canRemove(slot: slot) {
                    model.removeDisk(slot: slot)
                    selectedSlot = nil
                }
            } label: {
                Image(systemName: "minus").frame(width: 28, height: 22)
            }
            .disabled(!canRemoveSelected || model.isUnreadable)
            .help(removeHelp)
            .accessibilityLabel(strings.string("settings.disks.remove"))
            .accessibilityHint(removeHelp)
            Spacer()
        }
        .buttonStyle(.borderless)
        .padding(.vertical, 2)
    }

    private var removeHelp: String {
        if selectedSlot == nil { return strings.string("settings.disks.remove_select") }
        return canRemoveSelected ? strings.string("settings.disks.remove.hint") : strings.string("settings.disks.remove_system")
    }

    private func addHelp(_ state: DiskRules.AddState) -> String {
        switch state {
        case .enabled: return strings.string("settings.disks.add.hint")
        case .limitReached: return strings.string("settings.disks.add_limit")
        case .noVolumes: return strings.string("settings.disks.add_no_volumes")
        case .noFreeVolume: return strings.string("settings.disks.add_no_volume")
        case .unreadable: return strings.string("settings.error.read")
        }
    }
}

/// One monitored disk.
struct DiskRow: View {
    @Environment(\.colorScheme) private var scheme
    @ObservedObject var model: SettingsModel
    let disk: DiskSetting
    let isSelected: Bool
    let select: () -> Void

    private var strings: SettingsStrings { model.strings }
    private var volumes: [SettingsCapabilities.Volume] { model.volumes ?? [] }
    private var resolvedID: String { DiskRules.resolvedID(of: disk.id, systemVolume: model.capabilities?.systemVolume) }
    private var volume: SettingsCapabilities.Volume? { volumes.first { $0.id == resolvedID } }
    private var isDisconnected: Bool { DiskRules.isDisconnected(diskID: disk.id, volumes: model.volumes) }
    private var accessibleName: String { strings.string("settings.disks.name", disk.label, String(disk.slot)) }

    private var title: String {
        let name = DiskNames.title(of: disk, model: model)
        return DiskRules.canRemove(slot: disk.slot) ? name : strings.string("settings.disks.startup", name)
    }

    private var subtitle: String {
        if isDisconnected { return strings.string("settings.disks.disconnected.help") }
        guard let volume else { return strings.string("settings.disks.unavailable") }
        let size = PanelFormat.binaryBytes(volume.totalBytes, separators: NumberSeparators(locale: strings.locale))
        guard let used = model.usedFraction(of: volume) else { return size }
        return strings.string("settings.disks.size_used", size, strings.number((used * 100).rounded(), maximumFractionDigits: 0))
    }

    var body: some View {
        SettingsRow(
            title: title, subtitle: subtitle,
            leading: AnyView(ItemChip(image: model.previewImage(for: SettingsCatalog.diskIndicatorID(slot: disk.slot), dark: scheme == .dark), fallbackText: disk.label)),
            below: usageBar
        ) {
            DiskLabelField(model: model, disk: disk, accessibleName: accessibleName)
        }
        .padding(.horizontal, 4)
        .background(isSelected ? Color.accentColor.opacity(0.14) : Color.clear, in: RoundedRectangle(cornerRadius: 6, style: .continuous))
        .contentShape(Rectangle())
        .onTapGesture { select() }
        .focusable()
        .onKeyPress(.space) {
            select()
            return .handled
        }
        .accessibilityElement(children: .contain)
        .accessibilityLabel(accessibleName)
        .accessibilityAddTraits(isSelected ? .isSelected : [])
        .accessibilityAction(named: Text(strings.string("settings.disks.select"))) { select() }
        .contextMenu {
            Button(strings.string("settings.disks.remove_name", accessibleName)) { model.removeDisk(slot: disk.slot) }
                .disabled(!DiskRules.canRemove(slot: disk.slot) || model.isUnreadable)
        }
    }

    /// The thin bar of the used share. A disconnected volume has none.
    private var usageBar: AnyView? {
        guard !isDisconnected, let volume, let used = model.usedFraction(of: volume) else { return nil }
        return AnyView(
            Capsule()
                .fill(Color.primary.opacity(0.12))
                .frame(maxWidth: 200)
                .frame(height: 4)
                .overlay(alignment: .leading) {
                    GeometryReader { geometry in
                        Capsule().fill(Color.accentColor).frame(width: geometry.size.width * used)
                    }
                }
                .padding(.top, 3)
                .accessibilityHidden(true)
        )
    }
}

/// The label field of a disk. It updates the menu bar item while the user types, at most one patch every 400 ms.
struct DiskLabelField: View {
    @ObservedObject var model: SettingsModel
    let disk: DiskSetting
    let accessibleName: String
    @State private var text = ""
    @State private var writer = ThrottledWriter<String>()
    @FocusState private var focused: Bool

    private var strings: SettingsStrings { model.strings }

    var body: some View {
        HStack(spacing: 8) {
            Text(strings.string("settings.disks.label_field"))
                .font(.system(size: 11))
                .foregroundStyle(.secondary)
                .accessibilityHidden(true)
            TextField("", text: $text, prompt: Text(strings.string("settings.disks.label_placeholder")))
                .labelsHidden()
                .textFieldStyle(.roundedBorder)
                .multilineTextAlignment(.center)
                .frame(width: 64)
                .disabled(model.isUnreadable)
                .focused($focused)
                .onSubmit { writer.flush() }
                .onChange(of: text) { _, typed in typedChanged(typed) }
                .onChange(of: focused) { _, isFocused in
                    if !isFocused { finish() }
                }
                .accessibilityLabel(strings.string("settings.disks.label_name", accessibleName))
                .accessibilityHint(strings.string("settings.disks.label_help"))
        }
        .onAppear {
            text = disk.label
            let model = model
            let slot = disk.slot
            writer.send = { model.setDiskLabel(slot: slot, text: $0) }
        }
        .onChange(of: disk.label) { _, stored in
            if !focused { text = stored }
        }
        .onDisappear { writer.flush() }
    }

    private func typedChanged(_ typed: String) {
        // A label has at most four unicode scalars, as the core counts them: the field does not take a fifth.
        if typed.unicodeScalars.count > SettingsCatalog.maxDiskLabelChars {
            text = DiskRules.clippedLabel(typed)
            return
        }
        // An empty or unchanged label is not sent: the item keeps the last valid label while the user types.
        guard DiskRules.checkLabel(typed) == .valid, DiskRules.trimmedLabel(typed) != disk.label else { return }
        writer.submit(typed)
    }

    /// Leaving the field sends the last typed label and shows the stored one again, so a refused label never stays.
    private func finish() {
        writer.flush()
        text = model.disks.first(where: { $0.slot == disk.slot })?.label ?? disk.label
    }
}
