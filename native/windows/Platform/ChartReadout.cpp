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

// Bit rates: the byte rate is multiplied by 8 and the steps are decimal, as the core's format_rate_bits does.
constexpr double kBitsPerByte = 8.0;
constexpr double kDecimalStep = 1000.0;
constexpr double kBitRateMax = 999.9e12;  // 999,9 Tbit/s: a faster rate reads as this
constexpr std::size_t kBitUnitCount = 5;  // bit/s, kbit/s, Mbit/s, Gbit/s and Tbit/s
// The unit words in ascending order. The letters are literals: the accepted exception for the unit letters of the rates.
constexpr const wchar_t* kBitUnits[] = {L"bit/s", L"kbit/s", L"Mbit/s", L"Gbit/s", L"Tbit/s"};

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

// Decimal places of a bit unit: whole numbers of bit/s and kbit/s, one decimal place from Mbit/s up.
int BitDecimals(std::size_t index)
{
    return index < 2 ? 0 : 1;
}

// Rounds value to decimals places, halves away from zero, as the core rounds the step of a bit unit.
double RoundToPlaces(double value, int decimals)
{
    const double factor = std::pow(10.0, decimals);
    return std::round(value * factor) / factor;
}

// Drops the trailing zeros of a fraction and then the decimal mark when nothing is left, so "12,0" reads "12". A text
// without a decimal mark is returned as it is.
std::wstring TrimFraction(std::wstring text, wchar_t decimal)
{
    if (text.find(decimal) == std::wstring::npos) {
        return text;
    }
    while (!text.empty() && text.back() == L'0') {
        text.pop_back();
    }
    if (!text.empty() && text.back() == decimal) {
        text.pop_back();
    }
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

std::wstring FormatChartValue(float value, int decimals, const NumberStyle& style, const std::wstring& unit)
{
    if (!std::isfinite(value)) {
        return L"\u2014";
    }
    return FormatNumber(static_cast<double>(value), std::clamp(decimals, 0, kMaxDecimals), style) + unit;
}

std::wstring FormatBitRate(double bytesPerSecond, const NumberStyle& style)
{
    if (!std::isfinite(bytesPerSecond)) {
        return std::wstring(1, static_cast<wchar_t>(0x2014));
    }
    // Negative rates count as 0, and the rate stops at 999,9 Tbit/s, as in the core.
    double scaled = std::min(std::max(bytesPerSecond, 0.0) * kBitsPerByte, kBitRateMax);
    // Move up a unit while the number, rounded for its own decimal places, reaches 1000 (the last unit has no next one).
    std::size_t index = 0;
    while (index + 1 < kBitUnitCount && RoundToPlaces(scaled, BitDecimals(index)) >= kDecimalStep) {
        scaled /= kDecimalStep;
        ++index;
    }
    const std::wstring digits = TrimFraction(FormatNumber(scaled, BitDecimals(index), style), style.decimal);
    return digits + L' ' + kBitUnits[index];
}

std::wstring FormatRateValue(float value, int decimals, const NumberStyle& style, const std::wstring& unit,
                             ChartRateUnit mode)
{
    if (mode == ChartRateUnit::Bits) {
        return FormatBitRate(static_cast<double>(value), style);
    }
    return FormatChartValue(value, decimals, style, unit);
}

}  // namespace vitalis
