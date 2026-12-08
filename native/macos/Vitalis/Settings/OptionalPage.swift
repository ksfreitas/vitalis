import SwiftUI

/// Optional: the frame rate (not available on macOS, shown with its reason) and the latency. Both are off by default and cost
/// nothing while off: the window only writes the setting, and the core's planner decides what is read.
struct OptionalPage: View {
    @ObservedObject var model: SettingsModel
    @Environment(\.settingsFilter) private var filter
    @State private var host = ""
    @State private var hostMode = false
    @State private var hostCheck: LatencyTargetRule.Check = .ok
    @FocusState private var hostFocused: Bool

    private var strings: SettingsStrings { model.strings }

    private var fpsTitle: String { strings.string("settings.optional.fps.heading") }
    private var latencyTitle: String { strings.string("settings.optional.latency.heading") }
    private var targetTitle: String { strings.string("settings.optional.latency.target") }
    private var addressTitle: String { strings.string("settings.optional.latency.host_box") }

    var body: some View {
        SettingsForm(model: model, tab: .optional) {
            if filter.shows(fpsTitle) {
                Section {
                    fpsRow
                } header: {
                    SettingsGroupHeader(text: strings.string("settings.optional.section.gpu"))
                }
            }
            if filter.showsAny([latencyTitle, targetTitle, addressTitle]) {
                Section {
                    if filter.shows(latencyTitle) { latencyRow }
                    if filter.shows(targetTitle) { targetRow }
                    if filter.shows(addressTitle) { addressRow }
                } header: {
                    SettingsGroupHeader(text: strings.string("settings.optional.section.network"))
                } footer: {
                    SettingsFootnote(text: strings.string("settings.optional.latency.cost"))
                }
            }
        }
        .onAppear {
            model.refreshCapabilities()
            hostMode = destination == .host
            host = storedHost
        }
    }

    // MARK: Frame rate

    private var fpsRow: some View {
        let reason = model.localization.reasonText(code: model.fpsReasonCode)
        return SettingsRow(
            title: fpsTitle,
            subtitle: model.fpsAvailable
                ? strings.string("settings.optional.fps.description")
                : strings.string("settings.optional.fps.unavailable.format", strings.string("settings.optional.fps.description"), reason)
        ) {
            Toggle(strings.string("settings.optional.fps.toggle"), isOn: Binding(
                get: { model.fpsAvailable && (model.settings?.fps?.enabled ?? false) },
                set: { model.setFPSEnabled($0) }
            ))
            .labelsHidden()
            .toggleStyle(.switch)
            .controlSize(.small)
            .disabled(!model.fpsAvailable)
            .accessibilityValue(model.fpsAvailable ? strings.string(model.settings?.fps?.enabled == true ? "settings.state.on" : "settings.state.off") : reason)
        }
    }

    // MARK: Latency

    private var destination: LatencyDestination { LatencyTargetRule.destination(of: model.latencyTarget) }

    private var storedHost: String { destination == .host ? model.latencyTarget : "" }

    private var latencyRow: some View {
        SettingsRow(title: latencyTitle, subtitle: strings.string("settings.optional.latency.description")) {
            Toggle(strings.string("settings.optional.latency.toggle"), isOn: Binding(
                get: { model.latencyEnabled },
                set: { model.setLatencyEnabled($0) }
            ))
            .labelsHidden()
            .toggleStyle(.switch)
            .controlSize(.small)
            .accessibilityValue(strings.string(model.latencyEnabled ? "settings.state.on" : "settings.state.off"))
            .accessibilityHint(strings.string("settings.optional.latency.cost"))
        }
    }

    private var targetRow: some View {
        SettingsRow(title: targetTitle) {
            Picker(targetTitle, selection: Binding(
                get: { hostMode ? LatencyDestination.host : .gateway },
                set: { chosen in
                    hostMode = chosen == .host
                    hostCheck = .ok
                    if chosen == .gateway {
                        model.setLatencyGateway()
                        host = ""
                    } else {
                        // Host mode starts from the stored host. Nothing is sent until a valid host is typed.
                        host = storedHost
                        hostFocused = true
                    }
                }
            )) {
                Text(strings.string("settings.optional.latency.gateway")).tag(LatencyDestination.gateway)
                Text(strings.string("settings.optional.latency.host")).tag(LatencyDestination.host)
            }
            .labelsHidden()
            .pickerStyle(.menu)
            .fixedSize()
        }
    }

    private var addressRow: some View {
        SettingsRow(
            title: addressTitle,
            subtitle: hostMode ? hostMessage : nil,
            titleColor: hostMode ? .primary : .tertiary,
            subtitleIsError: true
        ) {
            TextField("", text: $host, prompt: Text(strings.string("settings.optional.latency.host_placeholder")))
                .labelsHidden()
                .textFieldStyle(.roundedBorder)
                .frame(width: 200)
                .focused($hostFocused)
                .disabled(!hostMode)
                .onSubmit { sendHost() }
                .onChange(of: hostFocused) { _, focused in
                    if !focused { sendHost() }
                }
                .accessibilityLabel(addressTitle)
                .accessibilityHint(strings.string("settings.optional.latency.host_placeholder"))
        }
    }

    /// The message under the address when the typed host is refused.
    private var hostMessage: String? {
        guard hostCheck == .invalid || hostCheck == .reserved, let key = LatencyTargetRule.messageKey(for: hostCheck) else { return nil }
        return strings.string(key)
    }

    /// Sends the typed host when it is valid. An invalid one stays in the box with its message; the stored target does not
    /// change.
    private func sendHost() {
        guard hostMode else { return }
        let typed = host.trimmingCharacters(in: .whitespacesAndNewlines)
        if typed.isEmpty {
            hostCheck = .ok
            return
        }
        hostCheck = model.setLatencyHost(typed)
        if hostCheck == .ok { host = storedHost }
    }
}
