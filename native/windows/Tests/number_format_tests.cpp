// Tests for the number text of the shells (Platform/NumberFormat.{h,cpp}): grouping, decimal marks, rounding and the
// user's style. The rules are checked with fixed styles, so the result does not depend on the machine's region, except
// for the one test of the Windows wrapper, which checks only that the answer is sensible.

#include "TestHarness.h"

#include "Platform/NumberFormat.h"

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace {

using vitalis::CurrentNumberStyle;
using vitalis::FormatInteger;
using vitalis::FormatNumber;
using vitalis::NumberStyle;
using vitalis::ParseGrouping;
using vitalis::ScopedNumberStyleOverride;

// Indian grouping: the last three digits, then groups of two.
NumberStyle IndianStyle()
{
    NumberStyle style;
    style.decimal = L'.';
    style.thousand = L",";
    style.grouping = {3, 2, 0};
    return style;
}

// No grouping: the grouping "0" means none, whatever the separator is.
NumberStyle NoGroupingStyle()
{
    NumberStyle style;
    style.decimal = L',';
    style.thousand = L".";
    style.grouping = {0};
    return style;
}

// A locale with an empty group separator: no grouping either.
NumberStyle EmptyThousandStyle()
{
    NumberStyle style;
    style.decimal = L',';
    style.thousand = L"";
    style.grouping = {3, 0};
    return style;
}

// A style that groups in threes with one separator character.
NumberStyle SeparatorStyle(wchar_t separator)
{
    NumberStyle style;
    style.decimal = L',';
    style.thousand = std::wstring(1, separator);
    style.grouping = {3, 0};
    return style;
}

}  // namespace

TEST(number_format_pt_br_groups_from_four_digits)
{
    const NumberStyle pt = vitalis::PortugueseBrazilStyle();
    CHECK(FormatNumber(17000.01, 2, pt) == L"17.000,01");
    CHECK(FormatNumber(14776.0, 0, pt) == L"14.776");
    CHECK(FormatNumber(1234567.891, 1, pt) == L"1.234.567,9");
    CHECK(FormatNumber(1000.0, 0, pt) == L"1.000");
    CHECK(FormatNumber(1023.5, 1, pt) == L"1.023,5");
    // Three digits and fewer are never grouped.
    CHECK(FormatNumber(999.0, 0, pt) == L"999");
    CHECK(FormatNumber(0.0, 0, pt) == L"0");
}

TEST(number_format_en_us_uses_comma_and_point)
{
    const NumberStyle en = vitalis::EnglishUnitedStatesStyle();
    CHECK(FormatNumber(14776.0, 0, en) == L"14,776");
    CHECK(FormatNumber(17000.01, 2, en) == L"17,000.01");
    CHECK(FormatNumber(999.0, 0, en) == L"999");
}

TEST(number_format_large_values_keep_every_digit)
{
    // 1e20 is exact in a double and has 21 digits, so seven groups.
    CHECK(FormatNumber(1e20, 0, vitalis::EnglishUnitedStatesStyle()) == L"100,000,000,000,000,000,000");
}

TEST(number_format_negative_values)
{
    const NumberStyle pt = vitalis::PortugueseBrazilStyle();
    CHECK(FormatNumber(-12345.5, 1, pt) == L"-12.345,5");
    CHECK(FormatNumber(-2.5, 0, vitalis::EnglishUnitedStatesStyle()) == L"-3");
    // A negative value that rounds to zero has no sign: no "-0".
    CHECK(FormatNumber(-0.004, 2, pt) == L"0,00");
    CHECK(FormatNumber(-0.0, 1, pt) == L"0,0");
}

TEST(number_format_rounds_half_away_from_zero)
{
    const NumberStyle pt = vitalis::PortugueseBrazilStyle();
    CHECK(FormatNumber(0.995, 2, pt) == L"1,00");
    CHECK(FormatNumber(0.5, 0, vitalis::EnglishUnitedStatesStyle()) == L"1");
    CHECK(FormatNumber(2.5, 0, vitalis::EnglishUnitedStatesStyle()) == L"3");
    CHECK(FormatNumber(44.25, 1, pt) == L"44,3");
    CHECK(FormatNumber(44.2, 1, pt) == L"44,2");
}

TEST(number_format_indian_grouping)
{
    const NumberStyle in = IndianStyle();
    CHECK(FormatNumber(12345678.0, 0, in) == L"1,23,45,678");
    CHECK(FormatNumber(123456.0, 0, in) == L"1,23,456");
    CHECK(FormatNumber(1234.0, 0, in) == L"1,234");
    CHECK(FormatNumber(999.0, 0, in) == L"999");
}

TEST(number_format_no_grouping)
{
    CHECK(FormatNumber(12345678.0, 0, NoGroupingStyle()) == L"12345678");
    CHECK(FormatNumber(1513.25, 2, NoGroupingStyle()) == L"1513,25");
    CHECK(FormatNumber(12345678.0, 0, EmptyThousandStyle()) == L"12345678");
    CHECK(FormatInteger(1234567, EmptyThousandStyle()) == L"1234567");
}

TEST(number_format_no_break_space_separators_are_kept)
{
    // fr-FR and ru-RU use U+00A0 and sv-SE uses U+202F as the group separator: the text keeps the character as it is.
    CHECK(FormatNumber(1513.0, 0, SeparatorStyle(L'\u00A0')) == L"1\u00A0513");
    CHECK(FormatNumber(17000.01, 2, SeparatorStyle(L'\u00A0')) == L"17\u00A0000,01");
    CHECK(FormatNumber(1513.0, 0, SeparatorStyle(L'\u202F')) == L"1\u202F513");
    CHECK(FormatInteger(-1513, SeparatorStyle(L'\u202F')) == L"-1\u202F513");
}

TEST(number_format_non_finite_is_empty)
{
    const NumberStyle pt = vitalis::PortugueseBrazilStyle();
    CHECK(FormatNumber(std::numeric_limits<double>::quiet_NaN(), 2, pt).empty());
    CHECK(FormatNumber(std::numeric_limits<double>::infinity(), 0, pt).empty());
    CHECK(FormatNumber(-std::numeric_limits<double>::infinity(), 0, pt).empty());
}

TEST(number_format_integers)
{
    const NumberStyle pt = vitalis::PortugueseBrazilStyle();
    CHECK(FormatInteger(0, pt) == L"0");
    CHECK(FormatInteger(999, pt) == L"999");
    CHECK(FormatInteger(1000, pt) == L"1.000");
    CHECK(FormatInteger(-1234567, pt) == L"-1.234.567");
    CHECK(FormatInteger(std::numeric_limits<std::int64_t>::min(), vitalis::EnglishUnitedStatesStyle()) ==
          L"-9,223,372,036,854,775,808");
}

TEST(number_format_parses_locale_grouping)
{
    CHECK(ParseGrouping(L"3;0") == std::vector<int>({3, 0}));
    CHECK(ParseGrouping(L"3;2;0") == std::vector<int>({3, 2, 0}));
    CHECK(ParseGrouping(L"0") == std::vector<int>({0}));
    // Empty or malformed text is no grouping.
    CHECK(ParseGrouping(L"").empty());
    CHECK(ParseGrouping(L"3;").empty());
    CHECK(ParseGrouping(L"x").empty());
}

TEST(number_format_too_large_for_the_scale_gives_whole_digits)
{
    // 1e307 times 100 overflows the scaling, so the value is written as whole digits: no decimal mark follows.
    CHECK(FormatNumber(1e307, 2, vitalis::EnglishUnitedStatesStyle()).find(L'.') == std::wstring::npos);
}

TEST(number_format_decimals_are_clamped_to_zero_and_fifteen)
{
    // Decimals above 15 give 15 places; a negative count gives none, and the value rounds half away from zero.
    CHECK(FormatNumber(1.0 / 3.0, 20, vitalis::EnglishUnitedStatesStyle()) == L"0.333333333333333");
    CHECK(FormatNumber(1.5, -3, vitalis::EnglishUnitedStatesStyle()) == L"2");
}

TEST(number_format_last_group_size_applies_once)
{
    // Sizes {3, 2}: the groups from the right are 3, then 2 repeated; {3}: one group of 3, the digits left of it are not
    // grouped.
    NumberStyle twoSizes = IndianStyle();
    twoSizes.grouping = {3, 2};
    CHECK(FormatNumber(12345678.0, 0, twoSizes) == L"123,45,678");
    NumberStyle oneSize = IndianStyle();
    oneSize.grouping = {3};
    CHECK(FormatNumber(1234567.0, 0, oneSize) == L"1234,567");
}

TEST(number_format_parse_grouping_rejects_an_overflowing_size)
{
    CHECK(ParseGrouping(L"10000").empty());
    CHECK(ParseGrouping(L"9999") == std::vector<int>({9999}));
}

TEST(number_format_user_style_is_sensible)
{
    // Read-only: this checks the shape of the answer on whatever machine runs the test, not its values.
    const NumberStyle user = vitalis::UserNumberStyle();
    CHECK(user.decimal != L'\0');
    CHECK(!(user.decimal >= L'0' && user.decimal <= L'9'));
    CHECK(user.thousand.size() <= 2);
    CHECK(user.thousand.empty() || user.thousand[0] != user.decimal);
    CHECK(user.grouping.size() <= 4);
}

TEST(number_format_scoped_override_replaces_and_restores)
{
    const NumberStyle before = CurrentNumberStyle();
    {
        ScopedNumberStyleOverride guard(vitalis::PortugueseBrazilStyle());
        CHECK(CurrentNumberStyle().decimal == L',');
        CHECK(CurrentNumberStyle().thousand == L".");
    }
    CHECK(CurrentNumberStyle().decimal == before.decimal);
    CHECK(CurrentNumberStyle().thousand == before.thousand);
}
