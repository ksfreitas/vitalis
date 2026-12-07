// Checks the Windows string resources and the language choice.
// Each language folder (native/windows/Strings/<locale>) holds Resources.resw and any number of area files
// (Settings.General.resw, Panels.resw, ...). The files of one language are merged, and a key may be defined
// in one file only. The merged key sets of both languages must be the same, with no blank value and the same
// {n} placeholders for each key. The area files of the settings window must exist in both languages.
// ChooseLanguage must return pt-BR unless the first preferred UI language is English. The .resw files are read
// from native/windows/Strings, found by walking up from the test executable, so the test runs from any build root.
#include "TestHarness.h"

#include "Platform/Strings.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

using Entries = std::map<std::string, std::string>;

// The merged strings of one language. duplicates lists the keys that more than one file defines
// (comma-separated, empty when there are none); files lists the file names that were read.
struct Language {
    Entries entries;
    std::string duplicates;
    std::vector<std::string> files;
};

// The files that must exist in every language folder: the shared file and the area files of the settings window.
constexpr const char* kRequiredFiles[] = {
    "Resources.resw",
    "Settings.General.resw",
    "Settings.Indicators.resw",
    "Settings.Disks.resw",
    "Settings.Optional.resw",
    "Settings.About.resw",
    "Panels.resw",
    "Panels.Disk.resw",
    "Panels.Network.resw",
    "Panels.Cpu.resw",
    "Panels.Memory.resw",
};

fs::path executableDirectory()
{
    std::wstring buffer(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    buffer.resize(length);
    return fs::path(buffer).parent_path();
}

// Returns the first ancestor (or start itself) that contains native\windows\Strings, or an empty path.
fs::path findRepositoryRoot(fs::path start)
{
    for (fs::path dir = start; !dir.empty(); dir = dir.parent_path()) {
        if (fs::is_directory(dir / "native" / "windows" / "Strings")) {
            return dir;
        }
        if (dir == dir.parent_path()) {
            break;
        }
    }
    return {};
}

fs::path languageDirectory(const char* locale)
{
    static const fs::path root = findRepositoryRoot(executableDirectory());
    return root / "native" / "windows" / "Strings" / locale;
}

// Decodes the five predefined XML entities in one pass, so "&amp;lt;" stays "&lt;".
std::string unescapeXml(const std::string& text)
{
    static const std::pair<std::string_view, char> entities[] = {
        {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        bool decoded = false;
        for (const auto& [entity, ch] : entities) {
            if (std::string_view(text).substr(i).starts_with(entity)) {
                out.push_back(ch);
                i += entity.size() - 1;
                decoded = true;
                break;
            }
        }
        if (!decoded) {
            out.push_back(text[i]);
        }
    }
    return out;
}

// Adds the entries of one .resw file to language. A key that is already present, from this file or an earlier one,
// is recorded in duplicates and the first value is kept.
void addResw(const fs::path& file, Language& language)
{
    if (!fs::is_regular_file(file)) {
        return;
    }
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    const std::string xml = text.str();

    // Values may span lines, so [\s\S] is used instead of '.'.
    static const std::regex entry(R"re(<data\s+name="([^"]*)"[^>]*>\s*<value>([\s\S]*?)</value>)re");
    for (std::sregex_iterator it(xml.begin(), xml.end(), entry), end; it != end; ++it) {
        const std::string key = (*it)[1].str();
        if (language.entries.count(key) != 0) {
            if (!language.duplicates.empty()) {
                language.duplicates += ", ";
            }
            language.duplicates += key;
            continue;
        }
        language.entries.emplace(key, unescapeXml((*it)[2].str()));
    }
}

// Merges every .resw file of the language folder. A missing folder gives an empty language, so the tests fail
// instead of crashing.
Language loadLanguage(const char* locale)
{
    Language language;
    const fs::path folder = languageDirectory(locale);
    if (!fs::is_directory(folder)) {
        return language;
    }
    std::vector<fs::path> files;
    for (const auto& item : fs::directory_iterator(folder)) {
        if (item.is_regular_file() && item.path().extension() == ".resw") {
            files.push_back(item.path());
        }
    }
    std::sort(files.begin(), files.end());
    for (const fs::path& file : files) {
        language.files.push_back(file.filename().string());
        addResw(file, language);
    }
    return language;
}

// Lists the keys that are in wanted but not in available, joined for one failure message.
std::string missingKeys(const Entries& wanted, const Entries& available)
{
    std::string out;
    for (const auto& entry : wanted) {
        if (available.find(entry.first) == available.end()) {
            if (!out.empty()) {
                out += ", ";
            }
            out += entry.first;
        }
    }
    return out;
}

bool isBlank(const std::string& text)
{
    return std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isspace(c) != 0; });
}

// The sorted {n} placeholders of one value, as one string, so the two languages compare directly.
std::string placeholders(const std::string& value)
{
    static const std::regex placeholder(R"(\{[0-9]+\})");
    std::vector<std::string> found;
    for (std::sregex_iterator it(value.begin(), value.end(), placeholder), end; it != end; ++it) {
        found.push_back(it->str());
    }
    std::sort(found.begin(), found.end());
    std::string joined;
    for (const std::string& token : found) {
        joined += token + " ";
    }
    return joined;
}

// The tone problem of one value, as text, or empty when the value is clean. AGENTS.md: no exclamation mark and no emoji. The
// forbidden code points are the exclamation mark, the surrogate range, the emoji and pictograph blocks, the symbol blocks
// from the arrows (U+2190) to the miscellaneous symbols and arrows (U+2BFF), the variation selectors and the zero-width
// joiner. The em dash, the middle dot, the ellipsis and the degree sign are not among them. A value that is not valid UTF-8
// is a problem too. Values are UTF-8 text.
std::string ToneProblem(const std::string& value)
{
    std::size_t at = 0;
    while (at < value.size()) {
        const auto lead = static_cast<unsigned char>(value[at]);
        std::size_t length = 1;
        std::uint32_t code = lead;
        if (lead >= 0xF0 && lead <= 0xF7) {
            length = 4;
            code = lead & 0x07u;
        } else if (lead >= 0xE0 && lead <= 0xEF) {
            length = 3;
            code = lead & 0x0Fu;
        } else if (lead >= 0xC2 && lead <= 0xDF) {
            length = 2;
            code = lead & 0x1Fu;
        } else if (lead >= 0x80) {
            return "invalid UTF-8";
        }
        if (at + length > value.size()) {
            return "invalid UTF-8";
        }
        for (std::size_t k = 1; k < length; ++k) {
            const auto next = static_cast<unsigned char>(value[at + k]);
            if ((next & 0xC0u) != 0x80u) {
                return "invalid UTF-8";
            }
            code = (code << 6) | (next & 0x3Fu);
        }
        const bool forbidden = code == 0x21 || (code >= 0xD800 && code <= 0xDFFF) || (code >= 0x2190 && code <= 0x2BFF) ||
                               (code >= 0xFE00 && code <= 0xFE0F) || code == 0x200D ||
                               (code >= 0x1F000 && code <= 0x1FAFF);
        if (forbidden) {
            char text[16] = {};
            std::snprintf(text, sizeof text, "U+%04X", static_cast<unsigned>(code));
            return text;
        }
        at += length;
    }
    return {};
}

}  // namespace

TEST(strings_tone_check_flags_what_the_tone_rule_forbids)
{
    CHECK(ToneProblem("Pronto").empty());
    CHECK_EQ(ToneProblem("Pronto!"), std::string("U+0021"));
    CHECK_EQ(ToneProblem("ok \xE2\x9C\x93"), std::string("U+2713"));        // a check mark (dingbats)
    CHECK_EQ(ToneProblem("\xF0\x9F\x98\x80"), std::string("U+1F600"));      // an emoji
    CHECK_EQ(ToneProblem("\xED\xA0\x80"), std::string("U+D800"));           // a surrogate encoded in UTF-8
    CHECK_EQ(ToneProblem("\xC0\xAF"), std::string("invalid UTF-8"));        // an overlong sequence
    CHECK(ToneProblem("\xE2\x80\x94").empty());                              // the em dash is allowed
    CHECK(ToneProblem("\xC2\xB7 \xE2\x80\xA6 45\xC2\xB0").empty());          // middle dot, ellipsis and degree sign
}

TEST(strings_resw_tone_has_no_exclamation_mark_or_emoji_in_any_value)
{
    // Every value of both languages, not a hand-picked list of keys.
    std::string offenders;
    for (const char* locale : {"pt-BR", "en-US"}) {
        const Language language = loadLanguage(locale);
        CHECK(!language.entries.empty());
        for (const auto& entry : language.entries) {
            const std::string problem = ToneProblem(entry.second);
            if (!problem.empty()) {
                if (!offenders.empty()) {
                    offenders += ", ";
                }
                offenders += std::string(locale) + ":" + entry.first + " " + problem;
            }
        }
    }
    CHECK_EQ(offenders, std::string());
}

TEST(strings_resw_files_exist_and_have_entries)
{
    for (const char* locale : {"pt-BR", "en-US"}) {
        for (const char* name : kRequiredFiles) {
            const fs::path file = languageDirectory(locale) / name;
            const bool exists = fs::is_regular_file(file);
            if (!exists) {
                std::printf("missing: %s\n", file.string().c_str());
            }
            CHECK(exists);
        }
        CHECK(!loadLanguage(locale).entries.empty());
    }
}

TEST(strings_resw_same_keys_in_both_languages)
{
    const Language pt = loadLanguage("pt-BR");
    const Language en = loadLanguage("en-US");
    // Two empty maps would match each other, so unreadable folders must fail here too.
    CHECK(!pt.entries.empty());
    CHECK(!en.entries.empty());

    const std::string missingInEn = missingKeys(pt.entries, en.entries);
    if (!missingInEn.empty()) {
        std::printf("en-US is missing keys: %s\n", missingInEn.c_str());
    }
    CHECK_EQ(missingInEn, std::string());

    const std::string missingInPt = missingKeys(en.entries, pt.entries);
    if (!missingInPt.empty()) {
        std::printf("pt-BR is missing keys: %s\n", missingInPt.c_str());
    }
    CHECK_EQ(missingInPt, std::string());
}

TEST(strings_resw_no_key_defined_twice)
{
    // A key in two files would make the generated StringIds.h ambiguous, so each key lives in one file.
    for (const char* locale : {"pt-BR", "en-US"}) {
        const std::string duplicates = loadLanguage(locale).duplicates;
        if (!duplicates.empty()) {
            std::printf("%s defines keys in more than one file: %s\n", locale, duplicates.c_str());
        }
        CHECK_EQ(duplicates, std::string());
    }
}

TEST(strings_resw_values_not_blank)
{
    std::string offenders;
    for (const char* locale : {"pt-BR", "en-US"}) {
        for (const auto& entry : loadLanguage(locale).entries) {
            if (isBlank(entry.second)) {
                if (!offenders.empty()) {
                    offenders += ", ";
                }
                offenders += std::string(locale) + ":" + entry.first;
            }
        }
    }
    CHECK_EQ(offenders, std::string());
}

TEST(strings_resw_placeholders_match_between_languages)
{
    const Language pt = loadLanguage("pt-BR");
    const Language en = loadLanguage("en-US");
    std::string offenders;
    for (const auto& entry : pt.entries) {
        const auto match = en.entries.find(entry.first);
        if (match == en.entries.end()) {
            continue;  // Reported by the key parity test.
        }
        if (placeholders(entry.second) != placeholders(match->second)) {
            if (!offenders.empty()) {
                offenders += ", ";
            }
            offenders += entry.first;
        }
    }
    CHECK_EQ(offenders, std::string());
}

TEST(strings_resw_keys_use_identifier_characters)
{
    // Keys become StringIds.h constants and RC ids, so they stay lower-case dotted identifiers.
    static const std::regex keyPattern(R"([a-z][a-z0-9_]*(\.[a-z][a-z0-9_]*)*)");
    std::string offenders;
    for (const char* locale : {"pt-BR", "en-US"}) {
        for (const auto& entry : loadLanguage(locale).entries) {
            if (!std::regex_match(entry.first, keyPattern)) {
                if (!offenders.empty()) {
                    offenders += ", ";
                }
                offenders += std::string(locale) + ":" + entry.first;
            }
        }
    }
    CHECK_EQ(offenders, std::string());
}

TEST(strings_choose_language_defaults_to_pt_br)
{
    CHECK_EQ(ChooseLanguage({}), kLangPtBr);
    CHECK_EQ(ChooseLanguage({L""}), kLangPtBr);
    CHECK_EQ(ChooseLanguage({L"de-DE"}), kLangPtBr);
    CHECK_EQ(ChooseLanguage({L"pt-PT"}), kLangPtBr);
    CHECK_EQ(ChooseLanguage({L"pt-BR"}), kLangPtBr);
}

TEST(strings_choose_language_english_gives_en_us)
{
    CHECK_EQ(ChooseLanguage({L"en-US"}), kLangEnUs);
    CHECK_EQ(ChooseLanguage({L"en-GB"}), kLangEnUs);
    CHECK_EQ(ChooseLanguage({L"en"}), kLangEnUs);
    CHECK_EQ(ChooseLanguage({L"EN-us"}), kLangEnUs);
}

TEST(strings_choose_language_first_preference_decides)
{
    CHECK_EQ(ChooseLanguage({L"de-DE", L"en-US"}), kLangPtBr);
    CHECK_EQ(ChooseLanguage({L"en-US", L"pt-BR"}), kLangEnUs);
}

TEST(strings_load_missing_resource_is_empty)
{
    // The test executable has no STRINGTABLE, so every lookup is empty and must not crash.
    CHECK(LoadStringForLanguage(1000, kLangPtBr).empty());
    CHECK(LoadStringForLanguage(999999, kLangEnUs).empty());
}
