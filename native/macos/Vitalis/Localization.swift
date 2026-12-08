import Foundation

/// The two languages of the shell. pt-BR is the fallback for any other system language.
enum AppLanguage: String, CaseIterable {
    case ptBR = "pt-BR"
    case enUS = "en-US"

    /// Picks the first supported language of `preferred` (system order). Portuguese gives pt-BR and
    /// English gives en-US. When none of the languages is supported, the answer is pt-BR.
    static func resolve(preferred: [String]) -> AppLanguage {
        for tag in preferred {
            let language = tag.lowercased().split(whereSeparator: { $0 == "-" || $0 == "_" }).first.map(String.init)
            switch language {
            case "pt": return .ptBR
            case "en": return .enUS
            default: continue
            }
        }
        return .ptBR
    }
}

/// Strings of the shell, read from `Localizable.strings` of the chosen language.
///
/// Every user-visible string comes from the resource files (AGENTS.md). The core sends codes, so the
/// words for states, reasons and indicator names are mapped here. A missing key falls back to pt-BR,
/// then to the key itself.
final class Localization {
    /// The language in use.
    let language: AppLanguage
    private let table: [String: String]
    private let fallback: [String: String]
    /// The table of the menu bar labels (`MenuBar.strings`), kept apart from `Localizable.strings`.
    private let menuBarTable: [String: String]
    private let menuBarFallback: [String: String]

    /// Creates the strings of `language` (or of the system language when nil) from `bundle`.
    init(language: AppLanguage? = nil, bundle: Bundle = .main) {
        let chosen = language ?? AppLanguage.resolve(preferred: Locale.preferredLanguages)
        self.language = chosen
        fallback = Localization.load(.ptBR, bundle: bundle)
        table = chosen == .ptBR ? fallback : Localization.load(chosen, bundle: bundle)
        menuBarFallback = Localization.load(.ptBR, bundle: bundle, tableName: Localization.menuBarTableName)
        menuBarTable = chosen == .ptBR ? menuBarFallback : Localization.load(chosen, bundle: bundle, tableName: Localization.menuBarTableName)
    }

    /// The name of the table of the menu bar labels: `MenuBar.strings`.
    static let menuBarTableName = "MenuBar"

    private static func load(_ language: AppLanguage, bundle: Bundle, tableName: String = "Localizable") -> [String: String] {
        guard let path = bundle.path(forResource: tableName, ofType: "strings", inDirectory: nil, forLocalization: language.rawValue),
              let dictionary = NSDictionary(contentsOfFile: path) as? [String: String]
        else { return [:] }
        return dictionary
    }

    /// Every key of the chosen language (used by tests).
    var keys: Set<String> { Set(table.keys) }

    /// The string for `key`.
    func string(_ key: String) -> String {
        table[key] ?? fallback[key] ?? key
    }

    /// The string for `key`, with `String(format:)` arguments.
    func string(_ key: String, _ arguments: CVarArg...) -> String {
        String(format: string(key), locale: Locale(identifier: language.rawValue), arguments: arguments)
    }

    // MARK: Words of the core's codes

    /// The state word. Rates have no alert, so `noThresholds` has its own word.
    func stateWord(_ state: ReadingState) -> String {
        switch state {
        case .normal: return string("state.normal")
        case .warning: return string("state.warning")
        case .critical: return string("state.critical")
        case .unavailable: return string("state.unavailable")
        case .noThresholds: return string("state.no_thresholds")
        }
    }

    /// The unavailable reason for a reason code from 1 to 9. A code this shell does not know gets
    /// the generic text.
    func reasonText(code: UInt8) -> String {
        guard (1...9).contains(code) else { return string("reason.unknown") }
        return string("reason.\(code)")
    }

    /// The name of a module code (`cpu`, `gpu`, `mem`, `disk`, `net`, `tmp`).
    func moduleName(_ module: String) -> String {
        string("module.\(module).name")
    }

    /// The title of a panel: the module name. The network download and upload are one fused item, so the Network panel
    /// has the same title whichever of them opened it (`Rede`, `Network`); `indicator` does not change the title.
    func panelTitle(module: String, indicator: String?) -> String {
        moduleName(module)
    }

    /// The name of an indicator id. `disk:<n>` shares the name of the disk module and a `label`
    /// the user chose, when there is one, is appended by the caller.
    func indicatorName(_ indicator: String) -> String {
        let key: String
        if indicator.hasPrefix("disk:") {
            key = "indicator.disk.name"
        } else {
            key = "indicator.\(indicator).name"
        }
        let found = string(key)
        return found == key ? string("indicator.unknown.name") : found
    }

    /// Every key of the menu bar table of the chosen language (used by tests).
    var menuBarKeys: Set<String> { Set(menuBarTable.keys) }

    /// The label the menu bar and the settings preview write on a network item: `DWN` for `net.down`
    /// and `UPL` for `net.up`. Nil for any other indicator, which keeps the label of its slot.
    func menuBarNetworkLabel(_ indicator: String) -> String? {
        guard indicator == "net.down" || indicator == "net.up" else { return nil }
        let key = "menubar.\(indicator)"
        return menuBarTable[key] ?? menuBarFallback[key]
    }
}
