#pragma once
// UI-free string lookup and language choice for the Windows shell.
// The resident process reads its strings from its own STRINGTABLE resources, selected by
// LANGID, so the language follows the system UI language and not the thread UI language.

#include <windows.h>

#include <optional>
#include <string>
#include <vector>

// The two shipped languages (FR-035).
inline constexpr LANGID kLangPtBr = MAKELANGID(LANG_PORTUGUESE, SUBLANG_PORTUGUESE_BRAZILIAN);
inline constexpr LANGID kLangEnUs = MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US);

// Returns string `id` from the STRINGTABLE for `lang` in `module` (nullptr means the executable).
// Returns an empty string when that language has no entry for the id.
std::wstring LoadStringForLanguage(unsigned id, LANGID lang, HMODULE module = nullptr);

// Returns en-US when the first preferred UI language is English (primary subtag "en", any region),
// and pt-BR otherwise, including for an empty list. Only the first entry decides.
LANGID ChooseLanguage(const std::vector<std::wstring>& preferredUiLanguages);

// ChooseLanguage applied to the user's preferred UI languages (GetUserPreferredUILanguages).
LANGID SystemLanguage();

// Diagnostic hook for the offscreen panel renderer (Vitalis --render-panel --lang): SystemLanguage gives `language` while it is
// set. An empty optional clears it. Set it before the first string of the process is read, because the panel module keeps the
// language of its first read.
void SetSystemLanguageOverride(std::optional<LANGID> language);
