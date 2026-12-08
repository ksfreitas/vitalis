import Foundation

/// Strings of the click popovers, read from `Panels.strings` of the chosen language.
///
/// The table is separate from `Localizable.strings` so the popover files never conflict with the shell's
/// strings. It is read with the same rule as `Localization`: the chosen language first, pt-BR second, the key
/// itself last. The core sends codes and numbers, so every word the popovers show comes from here or from
/// `Localization` (state words, reasons, module names).
final class PanelStrings {
    /// The name of the table: `Panels.strings`.
    static let tableName = "Panels"

    let language: AppLanguage
    private let table: [String: String]
    private let fallback: [String: String]

    init(language: AppLanguage, bundle: Bundle = .main) {
        self.language = language
        fallback = PanelStrings.load(.ptBR, bundle: bundle)
        table = language == .ptBR ? fallback : PanelStrings.load(language, bundle: bundle)
    }

    private static func load(_ language: AppLanguage, bundle: Bundle) -> [String: String] {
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

    /// The string for `key` with `String(format:)` arguments.
    func string(_ key: String, _ arguments: CVarArg...) -> String {
        String(format: string(key), locale: Locale(identifier: language.rawValue), arguments: arguments)
    }

    /// True when dates are written day first (pt-BR: 07/12), false for month first (en-US: 12/07).
    var dayFirstDates: Bool { language == .ptBR }
}
