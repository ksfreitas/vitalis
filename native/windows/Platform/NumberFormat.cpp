#include "NumberFormat.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace vitalis {
namespace {

// Decimal places beyond this are not meaningful for a double.
constexpr int kMaxDecimals = 15;

// Largest group size that ParseGrouping accepts; a larger number is malformed.
constexpr int kMaxGroupSize = 9999;

// Set while a ScopedNumberStyleOverride lives; null when the user's style applies.
const NumberStyle* g_override = nullptr;

// The user's style, read on first use and again after InvalidateNumberStyle.
std::optional<NumberStyle> g_user;

// The digits of a non-negative whole number that a double holds exactly as an integer, without exponent.
std::string WholeDigits(double whole)
{
    // %.0f of a finite double is at most 309 digits; the buffer leaves room for them.
    char buffer[400];
    const int length = std::snprintf(buffer, sizeof buffer, "%.0f", whole);
    if (length <= 0) {
        return "0";
    }
    return std::string(buffer, static_cast<std::size_t>(length));
}

// Inserts the group separator into the ASCII digits of a whole number, as style.grouping says. The groups are
// counted from the right: the first size is the rightmost group, a 0 repeats the size before it, and a last size that
// is not 0 applies once, so the digits left of it are not grouped.
std::wstring GroupDigits(const std::string& digits, const NumberStyle& style)
{
    if (style.thousand.empty() || style.grouping.empty() || style.grouping[0] <= 0) {
        std::wstring plain;
        for (const char digit : digits) {
            plain += static_cast<wchar_t>(digit);
        }
        return plain;
    }

    // The sizes of the groups from the right, and what is left for the leading group.
    std::vector<std::size_t> sizes;
    std::size_t remaining = digits.size();
    std::size_t index = 0;
    std::size_t size = static_cast<std::size_t>(style.grouping[0]);
    while (remaining > size) {
        sizes.push_back(size);
        remaining -= size;
        if (index + 1 >= style.grouping.size()) {
            break;
        }
        ++index;
        const int next = style.grouping[index];
        if (next == 0) {
            // The previous size repeats for every group that is left.
            while (remaining > size) {
                sizes.push_back(size);
                remaining -= size;
            }
            break;
        }
        size = static_cast<std::size_t>(next);
    }

    // From the left: the leading group, then the groups from the right in reverse order.
    std::vector<std::size_t> lengths;
    lengths.push_back(remaining);
    lengths.insert(lengths.end(), sizes.rbegin(), sizes.rend());

    std::wstring out;
    std::size_t position = 0;
    for (std::size_t group = 0; group < lengths.size(); ++group) {
        if (group > 0) {
            out += style.thousand;
        }
        for (std::size_t k = 0; k < lengths[group]; ++k) {
            out += static_cast<wchar_t>(digits[position++]);
        }
    }
    return out;
}

// One string of the user's locale. Empty when the system gives an empty string (a locale without a group separator),
// and nullopt when the system does not report the value at all.
std::optional<std::wstring> LocaleText(LCTYPE type)
{
    wchar_t buffer[32] = {};
    // The count includes the terminating NUL.
    const int count = GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, type, buffer, static_cast<int>(std::size(buffer)));
    if (count <= 0) {
        return std::nullopt;
    }
    return std::wstring(buffer, static_cast<std::size_t>(count - 1));
}

}  // namespace

std::vector<int> ParseGrouping(std::wstring_view text)
{
    std::vector<int> sizes;
    // -1 while the current field has no digit yet.
    int current = -1;
    for (const wchar_t c : text) {
        if (c >= L'0' && c <= L'9') {
            current = (current < 0 ? 0 : current) * 10 + static_cast<int>(c - L'0');
            if (current > kMaxGroupSize) {
                return {};
            }
        } else if (c == L';' && current >= 0) {
            sizes.push_back(current);
            current = -1;
        } else {
            return {};
        }
    }
    if (current >= 0) {
        sizes.push_back(current);
    } else if (!text.empty()) {
        // The text ends in a separator, so the last field is missing.
        return {};
    }
    return sizes;
}

std::wstring FormatNumber(double value, int decimals, const NumberStyle& style)
{
    if (!std::isfinite(value)) {
        return {};
    }
    int places = decimals < 0 ? 0 : (decimals > kMaxDecimals ? kMaxDecimals : decimals);
    double scale = 1.0;
    for (int i = 0; i < places; ++i) {
        scale *= 10.0;
    }
    // Half away from zero, on the magnitude: the count of steps of 1 / 10^places that the value rounds to.
    const double magnitude = std::fabs(value);
    double steps = std::floor(magnitude * scale + 0.5);
    if (!std::isfinite(steps)) {
        // Too large to scale: whole digits only.
        places = 0;
        steps = std::floor(magnitude + 0.5);
    }

    // The digits of the steps. The last `places` of them are the fraction, so pad to at least one integer digit.
    std::string digits = WholeDigits(steps);
    const std::size_t fractionDigits = static_cast<std::size_t>(places);
    if (digits.size() < fractionDigits + 1) {
        digits.insert(0, fractionDigits + 1 - digits.size(), '0');
    }
    const std::size_t split = digits.size() - fractionDigits;

    std::wstring out;
    // A value that rounds to zero has no sign.
    if (value < 0.0 && steps != 0.0) {
        out += L'-';
    }
    out += GroupDigits(digits.substr(0, split), style);
    if (places > 0) {
        out += style.decimal;
        for (std::size_t i = split; i < digits.size(); ++i) {
            out += static_cast<wchar_t>(digits[i]);
        }
    }
    return out;
}

std::wstring FormatInteger(std::int64_t value, const NumberStyle& style)
{
    const bool negative = value < 0;
    // The magnitude in unsigned arithmetic, so the smallest value has one too.
    const std::uint64_t magnitude = negative ? std::uint64_t{0} - static_cast<std::uint64_t>(value)
                                             : static_cast<std::uint64_t>(value);
    std::wstring out;
    if (negative) {
        out += L'-';
    }
    out += GroupDigits(std::to_string(magnitude), style);
    return out;
}

NumberStyle PortugueseBrazilStyle()
{
    NumberStyle style;
    style.decimal = L',';
    style.thousand = L".";
    style.grouping = {3, 0};
    return style;
}

NumberStyle EnglishUnitedStatesStyle()
{
    NumberStyle style;
    style.decimal = L'.';
    style.thousand = L",";
    style.grouping = {3, 0};
    return style;
}

NumberStyle UserNumberStyle()
{
    // The fallback, when the system reports no separator, is the en-US style that CoreBridge also uses for its own
    // fallback. The core's default (pt-BR, format.rs) is not used here: the shell formats numbers itself and the
    // pt-BR fallback rule of AGENTS.md covers the strings, which come from the resource files.
    NumberStyle style = EnglishUnitedStatesStyle();
    if (const std::optional<std::wstring> decimal = LocaleText(LOCALE_SDECIMAL); decimal && !decimal->empty()) {
        style.decimal = (*decimal)[0];
    }
    if (const std::optional<std::wstring> thousand = LocaleText(LOCALE_STHOUSAND)) {
        style.thousand = *thousand;
    }
    if (const std::optional<std::wstring> grouping = LocaleText(LOCALE_SGROUPING)) {
        style.grouping = ParseGrouping(*grouping);
    }
    return style;
}

const NumberStyle& CurrentNumberStyle()
{
    if (g_override != nullptr) {
        return *g_override;
    }
    if (!g_user) {
        g_user = UserNumberStyle();
    }
    return *g_user;
}

void InvalidateNumberStyle()
{
    g_user.reset();
}

ScopedNumberStyleOverride::ScopedNumberStyleOverride(NumberStyle style)
    : style_(std::move(style)), previous_(g_override)
{
    g_override = &style_;
}

ScopedNumberStyleOverride::~ScopedNumberStyleOverride()
{
    g_override = previous_;
}

}  // namespace vitalis
