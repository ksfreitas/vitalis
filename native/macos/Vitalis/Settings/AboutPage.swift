import AppKit
import SwiftUI

/// About: the app icon, the name, the version and the license, the update settings and the licenses of the libraries.
///
/// Licenses: the notices of the third-party crates linked into the app ship in the bundle as `THIRD-PARTY-NOTICES.md`
/// (18 KB, text) and are read only when the user opens the sheet. That is the lighter choice that still meets the notice duty of
/// the MIT and BSD licenses; the Vitalis license itself is named in a localized line.
struct AboutPage: View {
    @ObservedObject var model: SettingsModel
    @ObservedObject private var updates: UpdateCheckModel
    @ObservedObject private var shell: ShellSettings
    @Environment(\.settingsFilter) private var filter
    @State private var showLicenses = false

    init(model: SettingsModel) {
        self.model = model
        _updates = ObservedObject(wrappedValue: model.updates)
        _shell = ObservedObject(wrappedValue: model.shell)
    }

    private var strings: SettingsStrings { model.strings }

    private var autoTitle: String { strings.string("settings.about.auto_update.name") }
    private var checkTitle: String { strings.string("settings.about.update.check") }
    private var licensesTitle: String { strings.string("settings.about.licenses.open") }
    private var websiteTitle: String { strings.string("settings.about.website.name") }

    /// The version of the app: the bundle's, else the core's.
    static func versionText(bundle: Bundle = .main) -> String {
        (bundle.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String) ?? CoreBridge.coreVersion
    }

    var body: some View {
        let website = model.websiteURL()
        SettingsForm(model: model, tab: .about) {
            if filter.showsAny([autoTitle, checkTitle]) {
                Section {
                    if filter.shows(autoTitle) { autoRow }
                    if filter.shows(checkTitle) { checkRow }
                } header: {
                    // The icon, the name and the version sit above the first group, outside its rounded box.
                    VStack(alignment: .leading, spacing: 10) {
                        if !filter.isActive { hero }
                        SettingsGroupHeader(text: strings.string("settings.about.updates.title"))
                    }
                }
            }
            if filter.showsAny([licensesTitle, websiteTitle]) {
                Section {
                    if filter.shows(licensesTitle) {
                        SettingsRow(title: strings.string("settings.about.licenses.title")) {
                            Button(licensesTitle) { showLicenses = true }
                                .accessibilityHint(strings.string("settings.about.licenses.hint"))
                        }
                    }
                    if let website, filter.shows(websiteTitle) {
                        SettingsRow(title: websiteTitle) {
                            Button(strings.string("settings.about.website.open")) { NSWorkspace.shared.open(website) }
                                .accessibilityHint(strings.string("settings.about.website.hint"))
                        }
                    }
                } header: {
                    SettingsGroupHeader(text: strings.string("settings.about.section"))
                }
            }
        }
        .onAppear { shell.refreshLastAttempt() }
        .sheet(isPresented: $showLicenses) {
            LicensesSheet(strings: strings)
        }
    }

    // MARK: Header

    private var hero: some View {
        VStack(spacing: 6) {
            VitalisAppIcon(side: 96)
            Text(strings.string("settings.about.app_name"))
                .font(.system(size: 22, weight: .bold))
                .accessibilityAddTraits(.isHeader)
            Text(strings.string("settings.about.version", AboutPage.versionText()))
                .font(.system(size: 13))
                .foregroundStyle(.secondary)
            Text(strings.string("settings.about.author"))
                .font(.system(size: 11))
                .foregroundStyle(.secondary)
        }
        .frame(maxWidth: .infinity)
        .padding(.vertical, 8)
        .accessibilityElement(children: .combine)
    }

    // MARK: Updates

    private var autoRow: some View {
        SettingsRow(title: autoTitle, subtitle: autoDetail) {
            Toggle(autoTitle, isOn: Binding(
                get: { shell.autoUpdate },
                set: { shell.setAutoUpdate($0) }
            ))
            .labelsHidden()
            .toggleStyle(.switch)
            .controlSize(.small)
            .accessibilityValue(strings.string(shell.autoUpdate ? "settings.state.on" : "settings.state.off"))
            .accessibilityHint(strings.string("settings.about.auto_update.help"))
        }
    }

    private var autoDetail: String {
        guard shell.autoUpdate, let last = shell.lastAttempt else { return strings.string("settings.about.auto_update.help") }
        let time = last.formatted(.dateTime.day().month(.abbreviated).hour().minute().locale(strings.locale))
        return strings.string("settings.about.auto_update.last", time)
    }

    private var checkRow: some View {
        SettingsRow(title: updateText) {
            HStack(spacing: 8) {
                if case .available(_, let url) = updates.status, let url, UpdateRequest.isReleasePage(url) {
                    Button(strings.string("settings.about.update.open")) { NSWorkspace.shared.open(url) }
                        .accessibilityHint(strings.string("settings.about.update.open.hint"))
                }
                Button(checkTitle) {
                    Task { await updates.check() }
                }
                .disabled(updates.isChecking || updates.status == .notConfigured)
                .accessibilityHint(strings.string("settings.about.update.check.hint"))
            }
        }
        .accessibilityElement(children: .contain)
    }

    /// The text of a status. The words say the state, so it is never shown by a symbol alone.
    private var updateText: String {
        switch updates.status {
        case .idle: return strings.string("settings.about.update.idle")
        case .checking: return strings.string("settings.about.update.checking")
        case .notConfigured: return strings.string("settings.about.update.notconfigured")
        case .upToDate: return strings.string("settings.about.update.uptodate")
        case .available(let version, _): return strings.string("settings.about.update.available", version)
        case .notFound: return strings.string("settings.about.update.notfound")
        case .rateLimited: return strings.string("settings.about.update.ratelimited")
        case .failed: return strings.string("settings.about.update.failed")
        }
    }
}

/// The sheet with the notices of the libraries inside the app.
struct LicensesSheet: View {
    @Environment(\.dismiss) private var dismiss
    let strings: SettingsStrings
    @State private var text = ""

    var body: some View {
        VStack(spacing: 12) {
            HStack {
                Text(strings.string("settings.about.licenses.title"))
                    .font(.system(size: 13, weight: .bold))
                    .accessibilityAddTraits(.isHeader)
                Spacer()
            }
            Text(strings.string("settings.about.licenses.mit"))
                .font(.system(size: 11))
                .foregroundStyle(.secondary)
                .frame(maxWidth: .infinity, alignment: .leading)
            ScrollView {
                Text(text.isEmpty ? strings.string("settings.about.licenses.missing") : text)
                    .font(.system(size: CGFloat(VitalisTokens.readoutFontSize), design: .monospaced))
                    .textSelection(.enabled)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(10)
            }
            .background(.quaternary.opacity(0.5), in: RoundedRectangle(cornerRadius: 8, style: .continuous))
            .accessibilityLabel(strings.string("settings.about.licenses.title"))
            HStack {
                Spacer()
                Button(strings.string("settings.about.licenses.close")) { dismiss() }
                    .keyboardShortcut(.defaultAction)
            }
        }
        .padding(20)
        .frame(width: 600, height: 460)
        // Read when the sheet opens, and dropped with it.
        .onAppear { text = LicenseText.load() }
        .onDisappear { text = "" }
    }
}

/// The third-party notices of the bundle.
enum LicenseText {
    static let fileName = "THIRD-PARTY-NOTICES"
    static let fileExtension = "md"

    /// The text of the notices, or an empty string when the bundle has none. Read on demand and not kept.
    static func load(bundle: Bundle = .main) -> String {
        guard let url = bundle.url(forResource: fileName, withExtension: fileExtension),
              let text = try? String(contentsOf: url, encoding: .utf8) else { return "" }
        return text
    }
}
