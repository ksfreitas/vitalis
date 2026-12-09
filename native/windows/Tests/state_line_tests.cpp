// Tests for the state line of the hero value (Platform/StateLineText). The header speaks this line in its accessible name;
// it is not drawn. The line is the state word, then the limit of the state in the words of the string table. Both
// languages' templates are checked, the limit is a whole or a one-decimal number in the locale's style with the unit of the
// hero, and the limit is left out when the line is too wide. The width callback is fake: seven DIP per character, so the
// cuts are exact.
#include "TestHarness.h"

#include "Platform/NumberFormat.h"
#include "Platform/StateLineText.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>

namespace {

float SevenPerChar(const std::wstring& text)
{
    return 7.0f * static_cast<float>(text.size());
}

// The words of pt-BR and en-US (Strings/<locale>/Resources.resw and Panels.resw).
vitalis::StateLineWords PortugueseWords(std::uint8_t state)
{
    const wchar_t* const words[] = {L"Normal", L"Aten\u00e7\u00e3o", L"Cr\u00edtico", L"Indispon\u00edvel", L"Sem alerta"};
    vitalis::StateLineWords out;
    out.stateWord = state < 5 ? words[state] : L"Indispon\u00edvel";
    out.alertFrom = L"alerta a partir de {0}";
    out.criticalFrom = L"cr\u00edtico a partir de {0}";
    out.since = L"desde {0}";
    return out;
}

vitalis::StateLineWords EnglishWords(std::uint8_t state)
{
    const wchar_t* const words[] = {L"Normal", L"Warning", L"Critical", L"Unavailable", L"No alert"};
    vitalis::StateLineWords out;
    out.stateWord = state < 5 ? words[state] : L"Unavailable";
    out.alertFrom = L"alert from {0}";
    out.criticalFrom = L"critical from {0}";
    out.since = L"since {0}";
    return out;
}

// The line with no width limit (the accessible name carries the whole line).
std::wstring Line(std::uint8_t state, std::optional<double> warn, std::optional<double> crit, const std::wstring& unit,
                  const vitalis::NumberStyle& style, const vitalis::StateLineWords& words)
{
    return vitalis::ComposeStateLine(state, warn, crit, unit, style, words, std::numeric_limits<float>::max(),
                                     SevenPerChar);
}

}  // namespace

// Normal with a warning limit: the word, a middle dot and "alerta a partir de" with the limit.
TEST(state_line_normal_shows_the_warning_limit_in_portuguese)
{
    CHECK_EQ(Line(0, 70.0, 90.0, L"%", vitalis::PortugueseBrazilStyle(), PortugueseWords(0)),
             std::wstring(L"Normal \u00b7 alerta a partir de 70%"));
}

// Aten\u00e7\u00e3o shows the critical limit as "cr\u00edtico a partir de".
TEST(state_line_warning_shows_the_critical_limit_in_portuguese)
{
    CHECK_EQ(Line(1, 70.0, 90.0, L"%", vitalis::PortugueseBrazilStyle(), PortugueseWords(1)),
             std::wstring(L"Aten\u00e7\u00e3o \u00b7 cr\u00edtico a partir de 90%"));
}

// Cr\u00edtico shows the critical limit as "desde".
TEST(state_line_critical_shows_the_critical_limit_in_portuguese)
{
    CHECK_EQ(Line(2, 70.0, 90.0, L"%", vitalis::PortugueseBrazilStyle(), PortugueseWords(2)),
             std::wstring(L"Cr\u00edtico \u00b7 desde 90%"));
}

// The English template of each state, with the English words.
TEST(state_line_templates_in_english)
{
    CHECK_EQ(Line(0, 70.0, 90.0, L"%", vitalis::EnglishUnitedStatesStyle(), EnglishWords(0)),
             std::wstring(L"Normal \u00b7 alert from 70%"));
    CHECK_EQ(Line(1, 70.0, 90.0, L"%", vitalis::EnglishUnitedStatesStyle(), EnglishWords(1)),
             std::wstring(L"Warning \u00b7 critical from 90%"));
    CHECK_EQ(Line(2, 70.0, 90.0, L"%", vitalis::EnglishUnitedStatesStyle(), EnglishWords(2)),
             std::wstring(L"Critical \u00b7 since 90%"));
}

// Unavailable and no-threshold heroes give the word only, even when limits are sent.
TEST(state_line_unavailable_and_no_threshold_give_the_word_only)
{
    CHECK_EQ(Line(3, 70.0, 90.0, L"%", vitalis::PortugueseBrazilStyle(), PortugueseWords(3)), std::wstring(L"Indispon\u00edvel"));
    CHECK_EQ(Line(4, std::nullopt, std::nullopt, L"", vitalis::PortugueseBrazilStyle(), PortugueseWords(4)),
             std::wstring(L"Sem alerta"));
    CHECK_EQ(Line(3, std::nullopt, std::nullopt, L"%", vitalis::EnglishUnitedStatesStyle(), EnglishWords(3)),
             std::wstring(L"Unavailable"));
}

// A normal hero without a warning limit has no limit text: the word only. The same for a warning without a critical limit.
TEST(state_line_without_the_limit_it_needs_is_the_word_only)
{
    CHECK_EQ(Line(0, std::nullopt, 90.0, L"%", vitalis::PortugueseBrazilStyle(), PortugueseWords(0)), std::wstring(L"Normal"));
    CHECK_EQ(Line(1, 70.0, std::nullopt, L"%", vitalis::PortugueseBrazilStyle(), PortugueseWords(1)), std::wstring(L"Aten\u00e7\u00e3o"));
    CHECK_EQ(Line(2, 70.0, std::nullopt, L"%", vitalis::PortugueseBrazilStyle(), PortugueseWords(2)), std::wstring(L"Cr\u00edtico"));
}

// A limit that is not a whole number has one decimal in the locale's mark; a whole one has none.
TEST(state_line_formats_a_fraction_with_one_decimal)
{
    CHECK_EQ(Line(0, 62.5, 90.0, L"%", vitalis::PortugueseBrazilStyle(), PortugueseWords(0)),
             std::wstring(L"Normal \u00b7 alerta a partir de 62,5%"));
    CHECK_EQ(Line(0, 62.5, 90.0, L"%", vitalis::EnglishUnitedStatesStyle(), EnglishWords(0)),
             std::wstring(L"Normal \u00b7 alert from 62.5%"));
    CHECK_EQ(Line(0, 62.04, 90.0, L"%", vitalis::PortugueseBrazilStyle(), PortugueseWords(0)),
             std::wstring(L"Normal \u00b7 alerta a partir de 62%"));
}

// The temperature unit is the degree sign, with no space before it.
TEST(state_line_uses_the_unit_of_the_hero)
{
    CHECK_EQ(Line(1, 70.0, 80.0, L"\u00b0", vitalis::PortugueseBrazilStyle(), PortugueseWords(1)),
             std::wstring(L"Aten\u00e7\u00e3o \u00b7 cr\u00edtico a partir de 80\u00b0"));
}

// Non-finite limits count as absent.
TEST(state_line_ignores_a_limit_that_is_not_a_number)
{
    const double nan = std::nan("");
    CHECK_EQ(Line(0, nan, 90.0, L"%", vitalis::PortugueseBrazilStyle(), PortugueseWords(0)), std::wstring(L"Normal"));
    // Infinite limits are absent too, on either side.
    const double inf = std::numeric_limits<double>::infinity();
    CHECK_EQ(Line(0, inf, 90.0, L"%", vitalis::PortugueseBrazilStyle(), PortugueseWords(0)), std::wstring(L"Normal"));
    CHECK_EQ(Line(0, -inf, 90.0, L"%", vitalis::PortugueseBrazilStyle(), PortugueseWords(0)), std::wstring(L"Normal"));
    CHECK_EQ(Line(1, 70.0, inf, L"%", vitalis::PortugueseBrazilStyle(), PortugueseWords(1)), std::wstring(L"Aten\u00e7\u00e3o"));
}

// A line wider than the room loses its limit and keeps the word; a line that fits is kept whole.
TEST(state_line_drops_the_limit_when_too_wide)
{
    const std::wstring full = L"Normal \u00b7 alerta a partir de 70%";
    const float width = SevenPerChar(full);
    const std::wstring fits = vitalis::ComposeStateLine(0, 70.0, 90.0, L"%", vitalis::PortugueseBrazilStyle(),
                                                        PortugueseWords(0), width, SevenPerChar);
    CHECK_EQ(fits, full);
    const std::wstring cut = vitalis::ComposeStateLine(0, 70.0, 90.0, L"%", vitalis::PortugueseBrazilStyle(),
                                                       PortugueseWords(0), width - 1.0f, SevenPerChar);
    CHECK_EQ(cut, std::wstring(L"Normal"));
}

// An unknown state code gives the word that was passed in, and no limit text, even when both limits are sent.
TEST(state_line_unknown_state_is_the_word_of_its_code)
{
    vitalis::StateLineWords words = PortugueseWords(3);
    words.stateWord = L"Estado";
    CHECK_EQ(Line(9, 70.0, 90.0, L"%", vitalis::PortugueseBrazilStyle(), words), std::wstring(L"Estado"));
}
