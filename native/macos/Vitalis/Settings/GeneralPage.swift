import SwiftUI

/// General: open at login, show in the Dock, the update interval, the graphics cards and, in the Panels group, the
/// number of processes the detail panels list.
///
/// Not offered on macOS: the crisp icon (a Windows tray setting), the elevated mode (ADR 0010, Windows only) and the spacing
/// between items, which would write a system-wide macOS default that every app reads.
struct GeneralPage: View {
    @ObservedObject var model: SettingsModel
    @ObservedObject private var shell: ShellSettings
    @Environment(\.settingsFilter) private var filter

    init(model: SettingsModel) {
        self.model = model
        _shell = ObservedObject(wrappedValue: model.shell)
    }

    private var strings: SettingsStrings { model.strings }

    var body: some View {
        SettingsForm(model: model, tab: .general) {
            if filter.showsAny([loginTitle, dockTitle]) {
                Section {
                    if filter.shows(loginTitle) {
                        loginRow
                        if model.loginStatus == .requiresApproval { approvalRow }
                    }
                    if filter.shows(dockTitle) { dockRow }
                } header: {
                    SettingsGroupHeader(text: strings.string("settings.general.section.startup"))
                }
            }
            if filter.showsAny([intervalTitle, historyIntervalTitle, gpuTitle]) {
                Section {
                    if filter.shows(intervalTitle) { intervalRow }
                    if filter.shows(historyIntervalTitle) { historyIntervalRow }
                    if filter.shows(gpuTitle) { gpuRow }
                } header: {
                    SettingsGroupHeader(text: strings.string("settings.general.section.menu_bar"))
                }
            }
            if filter.showsAny([processRowsTitle]) {
                Section {
                    if filter.shows(processRowsTitle) { processRowsRow }
                } header: {
                    SettingsGroupHeader(text: strings.string("settings.general.section.panels"))
                } footer: {
                    // The restore button sits under the last group, outside its rounded box.
                    if !filter.isActive { restoreButton }
                }
            }
        }
        .onAppear { model.refreshLoginStatus() }
    }

    private var restoreButton: some View {
        HStack {
            Spacer()
            Button(strings.string("settings.general.reset.name")) { model.restoreGeneral() }
                .help(strings.string("settings.general.reset.help"))
                .accessibilityHint(strings.string("settings.general.reset.help"))
                .disabled(model.isUnreadable)
        }
        .padding(.top, 6)
    }

    // MARK: Titles

    private var loginTitle: String { strings.string("settings.general.start_at_login.name") }
    private var dockTitle: String { strings.string("settings.general.show_in_dock.name") }
    private var intervalTitle: String { strings.string("settings.general.update_interval.name") }
    private var historyIntervalTitle: String { strings.string("settings.general.history_interval.name") }
    private var gpuTitle: String { strings.string("settings.general.gpu_mode.name") }
    private var processRowsTitle: String { strings.string("settings.general.process_rows.name") }

    // MARK: Startup

    private var loginRow: some View {
        SettingsRow(title: loginTitle, subtitle: loginDetail) {
            Toggle(loginTitle, isOn: Binding(
                get: { model.loginStatus.isOn },
                set: { model.setStartAtLogin($0) }
            ))
            .labelsHidden()
            .toggleStyle(.switch)
            .controlSize(.small)
            .disabled(model.loginStatus == .unavailable)
            .accessibilityValue(loginValue)
            .accessibilityHint(strings.string("settings.general.start_at_login.help"))
        }
    }

    private var loginDetail: String {
        model.loginStatus == .unavailable
            ? strings.string("settings.general.start_at_login.unavailable")
            : strings.string("settings.general.start_at_login.help")
    }

    private var loginValue: String {
        switch model.loginStatus {
        case .enabled: return strings.string("settings.state.on")
        case .requiresApproval: return strings.string("settings.general.start_at_login.needs_approval")
        case .disabled, .unavailable: return strings.string("settings.state.off")
        }
    }

    private var approvalRow: some View {
        SettingsRow(title: strings.string("settings.general.start_at_login.needs_approval"),
                    subtitle: strings.string("settings.general.start_at_login.needs_approval.help")) {
            Button(strings.string("settings.general.start_at_login.open")) { model.openLoginItemsSettings() }
                .accessibilityHint(strings.string("settings.general.start_at_login.open.hint"))
        }
    }

    private var dockRow: some View {
        SettingsRow(title: dockTitle, subtitle: strings.string("settings.general.show_in_dock.help")) {
            Toggle(dockTitle, isOn: Binding(
                get: { shell.showInDock },
                set: { shell.setShowInDock($0) }
            ))
            .labelsHidden()
            .toggleStyle(.switch)
            .controlSize(.small)
            .accessibilityValue(strings.string(shell.showInDock ? "settings.state.on" : "settings.state.off"))
            .accessibilityHint(strings.string("settings.general.show_in_dock.help"))
        }
    }

    // MARK: Menu bar

    private var storedInterval: Int {
        IntervalRule.clamped(model.settings?.updateIntervalS ?? IntervalRule.defaultValue)
    }

    private var intervalRow: some View {
        let binding = Binding<Int>(get: { storedInterval }, set: { model.setInterval($0) })
        let range = TickTimerRule.intervalRange
        return SettingsRow(title: intervalTitle, subtitle: strings.string("settings.general.update_interval.help")) {
            HStack(spacing: 6) {
                TextField("", value: binding, format: .number.grouping(.never))
                    .labelsHidden()
                    .textFieldStyle(.roundedBorder)
                    .multilineTextAlignment(.trailing)
                    .frame(width: 48)
                    .accessibilityLabel(intervalTitle)
                Stepper("", value: binding, in: range)
                    .labelsHidden()
                    .accessibilityLabel(intervalTitle)
                Text(strings.string("settings.general.update_interval.unit"))
                    .foregroundStyle(.secondary)
                    .accessibilityHidden(true)
            }
            .accessibilityElement(children: .contain)
            .accessibilityHint(strings.string("settings.general.update_interval.help"))
        }
    }

    /// The background history interval: a menu of 1, 2, 5, 10, 30 and 60 s. A stored value outside the list is added to it.
    private var historyIntervalRow: some View {
        let unit = strings.string("settings.general.history_interval.unit")
        let help = strings.string("settings.general.history_interval.help")
        return SettingsRow(title: historyIntervalTitle, subtitle: help) {
            Picker(historyIntervalTitle, selection: Binding(
                get: { model.historyInterval },
                set: { model.setHistoryInterval($0) }
            )) {
                ForEach(HistoryIntervalRule.choices(stored: model.historyInterval), id: \.self) { seconds in
                    Text("\(strings.number(Double(seconds))) \(unit)").tag(seconds)
                }
            }
            .labelsHidden()
            .pickerStyle(.menu)
            .fixedSize()
            .accessibilityHint(help)
        }
    }

    // MARK: Panels

    /// The number of processes each detail panel lists: a stepper and a field, like the interval, over 1 to 50.
    private var processRowsRow: some View {
        let binding = Binding<Int>(get: { model.processRows }, set: { model.setProcessRows($0) })
        let range = ProcessRowsRule.range
        return SettingsRow(title: processRowsTitle, subtitle: strings.string("settings.general.process_rows.help")) {
            HStack(spacing: 6) {
                TextField("", value: binding, format: .number.grouping(.never))
                    .labelsHidden()
                    .textFieldStyle(.roundedBorder)
                    .multilineTextAlignment(.trailing)
                    .frame(width: 48)
                    .accessibilityLabel(processRowsTitle)
                Stepper("", value: binding, in: range)
                    .labelsHidden()
                    .accessibilityLabel(processRowsTitle)
            }
            .accessibilityElement(children: .contain)
            .accessibilityHint(strings.string("settings.general.process_rows.help"))
        }
    }

    private var gpuRow: some View {
        let perGpu = model.settings?.gpuTrayMode == "per_gpu"
        // An unknown GPU count is not a count of one: the option stays enabled then.
        let canChoose = model.capabilities.map { $0.gpuCount >= 2 } ?? true
        return SettingsRow(title: gpuTitle,
                           subtitle: canChoose ? strings.string("settings.general.gpu_mode.help") : strings.string("settings.general.gpu_mode.per_gpu_unavailable")) {
            Picker(gpuTitle, selection: Binding(
                get: { perGpu },
                set: { model.setGpuPerGpu($0) }
            )) {
                Text(strings.string("settings.general.gpu_mode.busiest")).tag(false)
                Text(strings.string("settings.general.gpu_mode.per_gpu")).tag(true)
            }
            .labelsHidden()
            .pickerStyle(.menu)
            .fixedSize()
            .disabled(!canChoose && !perGpu)
            .accessibilityHint(strings.string("settings.general.gpu_mode.help"))
        }
    }
}
