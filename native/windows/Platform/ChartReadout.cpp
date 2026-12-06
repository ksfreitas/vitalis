#include "ChartReadout.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>

namespace vitalis {
namespace {

constexpr std::int64_t kMsPerMinute = 60000;
constexpr std::int64_t kMsPerHour = 3600000;
constexpr std::int64_t kMsPerDay = 86400000;

// Most digits after the separator that the readout shows.
constexpr int kMaxDecimals = 3;

// Largest scaled magnitude that the value readout converts to an integer. Chart values stay far below it;
// above it the readout clamps instead of overflowing.
constexpr double kMaxScaledMagnitude = 9.0e18;

struct CivilDay {
    int month = 0;  // 1 to 12
    int day = 0;    // 1 to 31
};

// Howard Hinnant's civil_from_days: days since 1970-01-01 to a calendar month and day, in integer math only.
// The year is not computed, because the readout never shows it.
CivilDay CivilFromDays(std::int64_t days)
{
    const std::int64_t z = days + 719468;                  // epoch moved to 0000-03-01
    const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;  // 400-year cycle
    const std::int64_t dayOfEra = z - era * 146097;        // [0, 146096]
    const std::int64_t yearOfEra =
        (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 - dayOfEra / 146096) / 365;  // [0, 399]
    const std::int64_t dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);  // [0, 365]
    const std::int64_t monthFromMarch = (5 * dayOfYear + 2) / 153;  // March is 0, [0, 11]
    CivilDay date;
    date.day = static_cast<int>(dayOfYear - (153 * monthFromMarch + 2) / 5 + 1);
    date.month = static_cast<int>(monthFromMarch < 10 ? monthFromMarch + 3 : monthFromMarch - 9);
    return date;
}

// Two digits with a leading zero. Every field that the clock shows is below 100.
std::wstring TwoDigits(int value)
{
    std::wstring text;
    text += static_cast<wchar_t>(L'0' + value / 10);
    text += static_cast<wchar_t>(L'0' + value % 10);
    return text;
}

}  // namespace

std::wstring FormatBucketClock(std::int64_t wallMs, std::int32_t utcOffsetMin, bool withDate, DateOrder order)
{
    // Local time in Unix milliseconds, then the day number and the time of day, both by floor division.
    const std::int64_t localMs = wallMs + static_cast<std::int64_t>(utcOffsetMin) * kMsPerMinute;
    std::int64_t days = localMs / kMsPerDay;
    if (localMs % kMsPerDay < 0) {
        --days;
    }
    const std::int64_t msOfDay = localMs - days * kMsPerDay;
    const int hours = static_cast<int>(msOfDay / kMsPerHour);
    const int minutes = static_cast<int>((msOfDay / kMsPerMinute) % 60);

    std::wstring text;
    if (withDate) {
        const CivilDay date = CivilFromDays(days);
        const std::wstring dayText = TwoDigits(date.day);
        const std::wstring monthText = TwoDigits(date.month);
        text = (order == DateOrder::DayFirst) ? dayText + L'/' + monthText : monthText + L'/' + dayText;
        text += L' ';
    }
    text += TwoDigits(hours) + L':' + TwoDigits(minutes);
    return text;
}

std::wstring FormatChartValue(float value, int decimals, wchar_t decimalSeparator, const std::wstring& unit)
{
    if (!std::isfinite(value)) {
        return L"\u2014";
    }
    const int digits = std::clamp(decimals, 0, kMaxDecimals);
    std::int64_t scale = 1;
    for (int i = 0; i < digits; ++i) {
        scale *= 10;
    }
    // Round half away from zero: work on the magnitude and add one half before the floor.
    const double magnitude = std::fabs(static_cast<double>(value)) * static_cast<double>(scale);
    const double rounded = std::floor(magnitude + 0.5);
    const std::int64_t scaled = static_cast<std::int64_t>(std::min(rounded, kMaxScaledMagnitude));
    const std::int64_t whole = scaled / scale;
    const std::int64_t fraction = scaled % scale;

    std::wstring text;
    if (value < 0.0f && scaled != 0) {
        text += L'-';
    }
    text += std::to_wstring(whole);
    if (digits > 0) {
        const std::wstring fractionText = std::to_wstring(fraction);
        text += decimalSeparator;
        text.append(static_cast<std::size_t>(digits) - fractionText.size(), L'0');
        text += fractionText;
    }
    text += unit;
    return text;
}

}  // namespace vitalis
