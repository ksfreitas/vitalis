import Foundation

/// Strings of the settings window, read from `Settings.strings` of the chosen language.
///
/// The table is separate from `Localizable.strings` and `Panels.strings`, so the settings files never conflict
/// with the other shell strings. It is read with the same rule as `PanelStrings`: the chosen language first,
/// pt-BR second, the key itself last. The core sends codes and numbers, so every word the window shows comes
/// from here or from `Localization` (state words, reasons, module and indicator names).
final class SettingsStrings {
    /// The name of the table: `Settings.strings`.
    static let tableName = "Settings"

    let language: AppLanguage
    private let table: [String: String]
    private let fallback: [String: String]

    init(language: AppLanguage, bundle: Bundle = .main) {
        self.language = language
        fallback = SettingsStrings.load(.ptBR, bundle: bundle)
        table = language == .ptBR ? fallback : SettingsStrings.load(language, bundle: bundle)
    }

    private static func load(_ language: AppLanguage, bundle: Bundle) -> [String: String] {
        guard let path = bundle.path(forResource: tableName, ofType: "strings", inDirectory: nil, forLocalization: language.rawValue),
              let dictionary = NSDictionary(contentsOfFile: path) as? [String: String]
        else { return [:] }
        return dictionary
    }

    /// Every key of the chosen language (used by tests).
    var keys: Set<String> { Set(table.keys) }

    /// The locale of the language, for numbers.
    var locale: Locale { Locale(identifier: language.rawValue) }

    /// The string for `key`.
    func string(_ key: String) -> String {
        table[key] ?? fallback[key] ?? key
    }

    /// The string for `key` with `String(format:)` arguments (positional `%1$@` placeholders).
    func string(_ key: String, _ arguments: CVarArg...) -> String {
        String(format: string(key), locale: locale, arguments: arguments)
    }

    /// A number written with the separators of the language, with at most `maximumFractionDigits` decimals.
    func number(_ value: Double, maximumFractionDigits: Int = 1) -> String {
        let formatter = NumberFormatter()
        formatter.locale = locale
        formatter.numberStyle = .decimal
        formatter.minimumFractionDigits = 0
        formatter.maximumFractionDigits = maximumFractionDigits
        return formatter.string(from: NSNumber(value: value)) ?? String(value)
    }
}
