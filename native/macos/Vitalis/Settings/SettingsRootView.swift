import Combine
import SwiftUI

/// The sections of the window, in sidebar order.
enum SettingsTab: String, CaseIterable, Identifiable {
    case general
    case indicators
    case disks
    case optional
    case about

    var id: String { rawValue }

    /// The key of the section name in `Settings.strings`.
    var titleKey: String { "settings.\(rawValue).title" }

    /// The glyph of the sidebar tile: a Vitalis glyph, never an icon of an Apple app.
    var glyph: VitalisGlyph {
        switch self {
        case .general: return .gear
        case .indicators: return .menuBar
        case .disks: return .disk
        case .optional: return .sliders
        case .about: return .info
        }
    }

    /// The color of the sidebar tile: gray, Vitalis teal, blue, orange, gray.
    var tileColor: Color {
        switch self {
        case .general, .about: return SettingsTileColor.gray
        case .indicators: return SettingsTileColor.teal
        case .disks: return SettingsTileColor.blue
        case .optional: return SettingsTileColor.orange
        }
    }
}

/// The open section, the back and forward history of the toolbar and the text of the sidebar search. Shared between the window
/// controller (the About item of the menu opens that section) and the view.
final class SettingsNavigation: ObservableObject {
    @Published private(set) var history: NavigationHistory<SettingsTab>
    @Published var query = ""

    init(tab: SettingsTab = .general) {
        history = NavigationHistory(start: tab)
    }

    var tab: SettingsTab { history.current }

    /// Opens a section. The history keeps the one it left.
    func select(_ tab: SettingsTab) {
        history.visit(tab)
    }

    func goBack() { history.goBack() }
    func goForward() { history.goForward() }
}

/// The content of the window: a sidebar with the five sections and a search field, and the page of the selected one in a
/// centered form. Only that page exists, so the others cost nothing.
struct SettingsRootView: View {
    @ObservedObject var model: SettingsModel
    @ObservedObject var navigation: SettingsNavigation

    private var strings: SettingsStrings { model.strings }

    /// The titles the search looks at, per section: the section title and the titles of its rows.
    private var rowTitles: [SettingsTab: [String]] {
        var titles: [SettingsTab: [String]] = [:]
        for tab in SettingsTab.allCases { titles[tab] = SettingsRowTitles.titles(for: tab, model: model) }
        return titles
    }

    private var visibleTabs: [SettingsTab] {
        let sectionTitles = Dictionary(uniqueKeysWithValues: SettingsTab.allCases.map { ($0, strings.string($0.titleKey)) })
        return SettingsSearch.sections(query: navigation.query, sectionTitles: sectionTitles, rowTitles: rowTitles)
    }

    var body: some View {
        NavigationSplitView(columnVisibility: .constant(.all)) {
            sidebar
                .frame(minWidth: SettingsLayout.sidebarWidth.min, idealWidth: SettingsLayout.sidebarWidth.ideal, maxWidth: SettingsLayout.sidebarWidth.max)
                .navigationSplitViewColumnWidth(min: SettingsLayout.sidebarWidth.min, ideal: SettingsLayout.sidebarWidth.ideal, max: SettingsLayout.sidebarWidth.max)
                .toolbar(removing: .sidebarToggle)
        } detail: {
            page
                // A new identity per section: the page starts at the top, whatever the scroll position of the one it replaces.
                .id(navigation.tab)
                .environment(\.settingsFilter, SettingsFilter(query: navigation.query, sectionTitle: strings.string(navigation.tab.titleKey)))
                .navigationTitle(strings.string(navigation.tab.titleKey))
                .toolbar {
                    ToolbarItemGroup(placement: .navigation) {
                        Button { navigation.goBack() } label: { Image(systemName: "chevron.left") }
                            .disabled(!navigation.history.canGoBack)
                            .keyboardShortcut("[", modifiers: .command)
                            .help(strings.string("settings.nav.back"))
                            .accessibilityLabel(strings.string("settings.nav.back"))
                        Button { navigation.goForward() } label: { Image(systemName: "chevron.right") }
                            .disabled(!navigation.history.canGoForward)
                            .keyboardShortcut("]", modifiers: .command)
                            .help(strings.string("settings.nav.forward"))
                            .accessibilityLabel(strings.string("settings.nav.forward"))
                    }
                }
        }
        .navigationSplitViewStyle(.balanced)
        .searchable(text: $navigation.query, placement: .sidebar, prompt: Text(strings.string("settings.search.prompt")))
        .frame(minWidth: SettingsLayout.minimumSize.width, minHeight: SettingsLayout.minimumSize.height)
        .panelNoAnimation()
    }

    private var sidebar: some View {
        List(selection: Binding<SettingsTab?>(
            get: { navigation.tab },
            set: { if let tab = $0 { navigation.select(tab) } }
        )) {
            ForEach(visibleTabs) { tab in
                Label {
                    Text(strings.string(tab.titleKey))
                } icon: {
                    SidebarTile(glyph: tab.glyph, color: tab.tileColor)
                }
                .tag(tab)
                .accessibilityLabel(strings.string(tab.titleKey))
            }
            if visibleTabs.isEmpty {
                Text(strings.string("settings.search.empty"))
                    .foregroundStyle(.secondary)
                    .accessibilityLabel(strings.string("settings.search.empty"))
            }
        }
        .listStyle(.sidebar)
        .accessibilityLabel(strings.string("settings.window.sidebar"))
    }

    @ViewBuilder
    private var page: some View {
        switch navigation.tab {
        case .general: GeneralPage(model: model)
        case .indicators: MenuBarPage(model: model)
        case .disks: DisksPage(model: model)
        case .optional: OptionalPage(model: model)
        case .about: AboutPage(model: model)
        }
    }
}

/// The titles of the rows of each section, which the sidebar search looks at (the same strings the pages show).
@MainActor
enum SettingsRowTitles {
    static func titles(for tab: SettingsTab, model: SettingsModel) -> [String] {
        let strings = model.strings
        switch tab {
        case .general:
            return ["settings.general.start_at_login.name", "settings.general.show_in_dock.name", "settings.general.update_interval.name",
                    "settings.general.gpu_mode.name", "settings.general.history_interval.name",
                    "settings.general.process_rows.name"].map { strings.string($0) }
        case .indicators:
            return model.rows.map { IndicatorNames.display($0, localization: model.localization) }
        case .disks:
            return model.disks.map { DiskNames.title(of: $0, model: model) }
        case .optional:
            return ["settings.optional.fps.heading", "settings.optional.latency.heading", "settings.optional.latency.target",
                    "settings.optional.latency.host_box"].map { strings.string($0) }
        case .about:
            return ["settings.about.auto_update.name", "settings.about.licenses.open", "settings.about.website.name",
                    "settings.about.update.check"].map { strings.string($0) }
        }
    }
}
