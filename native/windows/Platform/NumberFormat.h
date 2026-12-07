#pragma once
// Number text of the Windows shells: digits with the thousands separator and the decimal mark of the user's regional
// format (owner request, 2026-12-06). The pure functions below have no Win32 and are what tests.exe checks. The
// user's style comes from GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT): CurrentNumberStyle keeps that read until
// InvalidateNumberStyle, which the shell calls on WM_SETTINGCHANGE "intl".
//
// Not covered: the digits drawn inside a tray icon (at most four characters, no room for separators). The core
// formats those (tray_text), and the shell draws them as they come.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace vitalis {

// How numbers are written in one locale.
struct NumberStyle {
    wchar_t decimal = L'.';      // decimal mark: LOCALE_SDECIMAL, first character
    std::wstring thousand;       // group separator: LOCALE_STHOUSAND; empty means no grouping
    // Group sizes from the right, as LOCALE_SGROUPING reads them: "3;0" is {3, 0} (groups of three), "3;2;0" is
    // {3, 2, 0} (Indian style: three, then two, repeating) and "0" is {0} (no grouping). A last 0 repeats the size
    // before it; a last size that is not 0 applies once.
    std::vector<int> grouping = {3, 0};
};

// Parses a LOCALE_SGROUPING string. Empty or malformed text gives an empty list, which means no grouping.
std::vector<int> ParseGrouping(std::wstring_view text);

// The number with `decimals` digits after the decimal mark (0 to 15; other values are clamped). The value is rounded
// half away from zero at that place. The group separator goes into the integer part only, and only where the grouping
// puts one. A minus sign appears only when the rounded value is not zero, so -0.004 with two decimals reads 0,00.
// NaN and infinite values give an empty string; the caller chooses its own text for them.
std::wstring FormatNumber(double value, int decimals, const NumberStyle& style);

// An integer with the group separator, for counts and ranges, e.g. -1234567 gives "-1.234.567" in pt-BR.
std::wstring FormatInteger(std::int64_t value, const NumberStyle& style);

// Fixed styles for tests and for callers that must not depend on the machine.
NumberStyle PortugueseBrazilStyle();     // ',' decimal, '.' thousands, groups of three
NumberStyle EnglishUnitedStatesStyle();  // '.' decimal, ',' thousands, groups of three

// The user's regional format, read from the system now. Without a readable locale it gives '.', ',' and groups of three.
NumberStyle UserNumberStyle();

// The style the shell formats with: UserNumberStyle, read on first use and kept until InvalidateNumberStyle. The
// reference stays valid until the next InvalidateNumberStyle or the end of a ScopedNumberStyleOverride.
const NumberStyle& CurrentNumberStyle();
void InvalidateNumberStyle();

// Test hook: CurrentNumberStyle gives `style` while the object lives, then the previous style again.
class ScopedNumberStyleOverride {
public:
    explicit ScopedNumberStyleOverride(NumberStyle style);
    ~ScopedNumberStyleOverride();
    ScopedNumberStyleOverride(const ScopedNumberStyleOverride&) = delete;
    ScopedNumberStyleOverride& operator=(const ScopedNumberStyleOverride&) = delete;

private:
    NumberStyle style_;
    const NumberStyle* previous_;
};

}  // namespace vitalis
