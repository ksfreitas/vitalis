#pragma once
// Text of the history chart readout (design HoverDetail and ModuleDetails): the time of a bucket and the
// formatted value of a series. Pure: no window, no Direct2D, no locale API. The caller passes the UTC offset
// and the date order, so tests.exe can check the rules.

#include "NumberFormat.h"

#include <cstdint>
#include <string>

namespace vitalis {

enum class DateOrder { DayFirst, MonthFirst };  // DayFirst: dd/MM (pt-BR); MonthFirst: MM/dd (en-US)

// Local clock of one bucket. Without date: "HH:mm" (24 hours, two digits each). With date: "dd/MM HH:mm"
// for DayFirst or "MM/dd HH:mm" for MonthFirst. wallMs is Unix milliseconds (UTC); utcOffsetMin is local time
// minus UTC in minutes (for example -180 for UTC-3). Floor arithmetic: negative times before 1970 work.
std::wstring FormatBucketClock(std::int64_t wallMs, std::int32_t utcOffsetMin, bool withDate, DateOrder order);

// A chart value: decimals digits after the decimal mark of style (decimals clamped to 0..3), rounded half away from
// zero, grouped with the thousands separator of style (14.776 in pt-BR), then unit appended as given (the unit carries
// its own space, for example L" GiB"). A NaN or infinite value gives U+2014 (em dash) with no unit. A negative value
// that rounds to zero has no minus sign.
std::wstring FormatChartValue(float value, int decimals, const NumberStyle& style, const std::wstring& unit);

// A byte rate written as bit/s, the rule of the core's format_rate_bits: the rate is bytesPerSecond * 8 with decimal steps of
// 1000 through bit/s, kbit/s, Mbit/s, Gbit/s and Tbit/s. Whole numbers of bit/s and kbit/s, one decimal place from Mbit/s up,
// trailing zeros trimmed, grouped and marked as style, e.g. "850 kbit/s" or "12,4 Mbit/s" in pt-BR. A rate above 999,9 Tbit/s
// reads as 999,9 Tbit/s, and a negative rate as 0 bit/s. A NaN or infinite rate gives U+2014 (em dash).
std::wstring FormatBitRate(double bytesPerSecond, const NumberStyle& style);

// The unit mode of a rate chart: Binary writes the values with the chart's own unit suffix (KiB/s, the default), Bits writes
// the values, which are bytes per second, as bit/s with FormatBitRate.
enum class ChartRateUnit { Binary, Bits };

// The readout text of one chart value in the mode: FormatChartValue(value, decimals, style, unit) for Binary, and
// FormatBitRate(value, style) for Bits, where decimals and unit are not used.
std::wstring FormatRateValue(float value, int decimals, const NumberStyle& style, const std::wstring& unit,
                             ChartRateUnit mode);

}  // namespace vitalis
