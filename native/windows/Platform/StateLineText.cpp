#include "StateLineText.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace vitalis {
namespace {

// The separator between the word and the limit: a middle dot with a space on each side (U+00B7).
const wchar_t kSeparator[] = L" \u00B7 ";
// The placeholder of a template, and its length.
const wchar_t kToken[] = L"{0}";
constexpr std::size_t kTokenLength = 3;

// The template with its first {0} replaced by text. A template without the placeholder is returned unchanged.
std::wstring Fill(const std::wstring& format, const std::wstring& text)
{
    const std::size_t at = format.find(kToken);
    if (at == std::wstring::npos) {
        return format;
    }
    std::wstring out = format;
    out.replace(at, kTokenLength, text);
    return out;
}

// The limit text of a template. Empty when the limit is absent or not a finite number.
std::wstring LimitLine(const std::wstring& format, std::optional<double> limit, const std::wstring& unitText,
                       const NumberStyle& style)
{
    if (!limit || !std::isfinite(*limit)) {
        return {};
    }
    return Fill(format, FormatLimit(*limit, unitText, style));
}

}  // namespace

std::wstring FormatLimit(double value, const std::wstring& unitText, const NumberStyle& style)
{
    // Whole at one decimal place: the tenths are a multiple of ten, so 70 has no decimal and 62,5 has one.
    const long long tenths = std::llround(value * 10.0);
    const int decimals = tenths % 10 == 0 ? 0 : 1;
    return FormatNumber(value, decimals, style) + unitText;
}

std::wstring ComposeStateLine(std::uint8_t state, std::optional<double> warn, std::optional<double> crit,
                              const std::wstring& unitText, const NumberStyle& style, const StateLineWords& words,
                              float maxWidth, const TextWidth& measure)
{
    std::wstring format;
    std::optional<double> limit;
    switch (state) {
    case 0:
        format = words.alertFrom;
        limit = warn;
        break;
    case 1:
        format = words.criticalFrom;
        limit = crit;
        break;
    case 2:
        format = words.since;
        limit = crit;
        break;
    default:
        // Unavailable, no thresholds and any unknown state: the word only.
        return words.stateWord;
    }

    const std::wstring limitText = LimitLine(format, limit, unitText, style);
    if (limitText.empty()) {
        return words.stateWord;
    }
    const std::wstring line = words.stateWord + kSeparator + limitText;
    if (measure(line) > maxWidth) {
        return words.stateWord;
    }
    return line;
}

}  // namespace vitalis
