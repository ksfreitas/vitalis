#pragma once
// The state line under the hero value of a panel (design ModuleDetails): the state word, then the limit of the state, for
// example "Normal \u00b7 alerta a partir de 70%". Pure: the words and templates come from the caller (the string table), and the
// width of a text comes from a callback, so tests.exe checks the rules without DirectWrite.

#include "CpuSubtitleText.h"
#include "NumberFormat.h"

#include <cstdint>
#include <optional>
#include <string>

namespace vitalis {

// The words of the state line, from the string table of the shell.
struct StateLineWords {
    std::wstring stateWord;     // the word of the state: "Normal", "Aten\u00e7\u00e3o", "Cr\u00edtico", "Indispon\u00edvel" or "Sem alerta"
    std::wstring alertFrom;     // "alerta a partir de {0}": the warning limit, shown after Normal
    std::wstring criticalFrom;  // "cr\u00edtico a partir de {0}": the critical limit, shown after Aten\u00e7\u00e3o
    std::wstring since;         // "desde {0}": the critical limit, shown after Cr\u00edtico
};

// One limit as text: a whole value has no decimal, any other one has one decimal in the locale's mark (70, 62,5), and the
// unit text follows with no space ("%" or the degree sign).
std::wstring FormatLimit(double value, const std::wstring& unitText, const NumberStyle& style);

// The state line. state is VtState (0 normal, 1 warning, 2 critical, 3 unavailable, 4 no thresholds); warn and crit are the
// limits of the hero (absent when the indicator has none). Normal shows the warning limit as "alerta a partir de", Aten\u00e7\u00e3o
// the critical limit as "cr\u00edtico a partir de" and Cr\u00edtico the critical limit as "desde". Any other state, and a state whose
// limit is absent or not a number, gives the word only. The line is the word, " \u00b7 " (U+00B7 with spaces) and the limit.
// When the line is wider than maxWidth, the limit is left out and the word stays; measure gives the width of a text.
std::wstring ComposeStateLine(std::uint8_t state, std::optional<double> warn, std::optional<double> crit,
                              const std::wstring& unitText, const NumberStyle& style, const StateLineWords& words,
                              float maxWidth, const TextWidth& measure);

}  // namespace vitalis
