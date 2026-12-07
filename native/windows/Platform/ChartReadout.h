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

}  // namespace vitalis
