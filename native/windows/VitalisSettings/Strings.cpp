#include "pch.h"

#include "Strings.h"

#include "Platform/Strings.h"

namespace vitalis::settings {

std::wstring Str(unsigned id)
{
    // The language is read once per process from the system UI language (Platform/Strings.h).
    static const LANGID language = SystemLanguage();

    std::wstring text = LoadStringForLanguage(id, language);
    if (text.empty() && language != kLangPtBr) {
        // pt-BR is the fallback language (Q6), so a string missing in en-US still shows.
        text = LoadStringForLanguage(id, kLangPtBr);
    }
    if (text.empty()) {
        return L"[" + std::to_wstring(id) + L"]";
    }
    return text;
}

}  // namespace vitalis::settings
