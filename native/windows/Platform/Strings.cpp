#include "Strings.h"

#include <cstddef>
#include <cwctype>
#include <string_view>

namespace {

// RC stores STRINGTABLE entries in blocks of 16; block = id / 16 + 1 and index = id % 16.
constexpr unsigned kStringsPerBlock = 16;

// The language that SystemLanguage gives while it is set (SetSystemLanguageOverride); empty for the system's own.
std::optional<LANGID> gLanguageOverride;

// True for "en", "en-US", "en-GB" and any tag whose primary subtag is "en" (case-insensitive).
bool isEnglish(std::wstring_view tag)
{
    const std::wstring_view primary = tag.substr(0, tag.find(L'-'));
    if (primary.size() != 2) {
        return false;
    }
    return std::towlower(primary[0]) == L'e' && std::towlower(primary[1]) == L'n';
}

}  // namespace

std::wstring LoadStringForLanguage(unsigned id, LANGID lang, HMODULE module)
{
    const auto block = static_cast<WORD>(id / kStringsPerBlock + 1);
    const unsigned index = id % kStringsPerBlock;

    const HRSRC resource = FindResourceExW(module, RT_STRING, MAKEINTRESOURCEW(block), lang);
    if (resource == nullptr) {
        return {};
    }
    const DWORD bytes = SizeofResource(module, resource);
    const HGLOBAL handle = LoadResource(module, resource);
    if (handle == nullptr) {
        return {};
    }
    const auto* data = static_cast<const wchar_t*>(LockResource(handle));
    if (data == nullptr) {
        return {};
    }

    // A block is a sequence of counted strings: a WORD length in characters, then the characters
    // without a terminator. Empty slots are stored as a zero length.
    const std::size_t units = bytes / sizeof(wchar_t);
    std::size_t pos = 0;
    for (unsigned i = 0; i < kStringsPerBlock && pos < units; ++i) {
        const auto length = static_cast<std::size_t>(data[pos]);
        ++pos;
        if (length > units - pos) {
            return {};  // Corrupt block: the length runs past the resource.
        }
        if (i == index) {
            return std::wstring(data + pos, length);
        }
        pos += length;
    }
    return {};
}

LANGID ChooseLanguage(const std::vector<std::wstring>& preferredUiLanguages)
{
    if (!preferredUiLanguages.empty() && isEnglish(preferredUiLanguages.front())) {
        return kLangEnUs;
    }
    return kLangPtBr;
}

void SetSystemLanguageOverride(std::optional<LANGID> language)
{
    gLanguageOverride = language;
}

LANGID SystemLanguage()
{
    if (gLanguageOverride) {
        return *gLanguageOverride;
    }
    // The first call reports the buffer size in characters; the list is double-null terminated.
    ULONG count = 0;
    ULONG size = 0;
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, nullptr, &size)) {
        return kLangPtBr;
    }
    std::wstring buffer(size, L'\0');
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, buffer.data(), &size)) {
        return kLangPtBr;
    }

    std::vector<std::wstring> languages;
    for (const wchar_t* cursor = buffer.c_str(); *cursor != L'\0';) {
        languages.emplace_back(cursor);
        cursor += languages.back().size() + 1;
    }
    return ChooseLanguage(languages);
}
