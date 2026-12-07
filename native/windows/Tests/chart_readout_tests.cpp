// Tests for the chart readout text (Platform/ChartReadout.{h,cpp}; design HoverDetail and ModuleDetails).
//
// Pure text: no window, no Direct2D and no locale API. The expected clock values were computed with
// DateTimeOffset.FromUnixTimeMilliseconds: 1800000000000 is 2027-01-15 08:00 UTC, and -1 is
// 1969-12-31 23:59:59.999 UTC. The number styles are fixed here, so the results do not depend on the machine.

#include "TestHarness.h"

#include "Platform/ChartReadout.h"
#include "Platform/NumberFormat.h"

#include <cstdint>
#include <limits>
#include <string>

namespace {

using vitalis::DateOrder;
using vitalis::FormatBucketClock;
using vitalis::FormatChartValue;

// 2027-01-15 08:00:00 UTC.
constexpr std::int64_t kInstantMs = 1800000000000;
// The millisecond before the epoch: 1969-12-31 23:59:59.999 UTC.
constexpr std::int64_t kBeforeEpochMs = -1;

}  // namespace

TEST(chart_readout_clock_uses_the_offset)
{
    // UTC, UTC-3 (three hours earlier) and UTC+5:30 (five and a half hours later).
    CHECK(FormatBucketClock(kInstantMs, 0, false, DateOrder::DayFirst) == L"08:00");
    CHECK(FormatBucketClock(kInstantMs, -180, false, DateOrder::DayFirst) == L"05:00");
    CHECK(FormatBucketClock(kInstantMs, 330, false, DateOrder::DayFirst) == L"13:30");
}

TEST(chart_readout_clock_with_date)
{
    CHECK(FormatBucketClock(kInstantMs, 0, true, DateOrder::DayFirst) == L"15/01 08:00");
    CHECK(FormatBucketClock(kInstantMs, 0, true, DateOrder::MonthFirst) == L"01/15 08:00");
    // An offset that moves the local time to the previous day: 22:00 on 14 January.
    CHECK(FormatBucketClock(kInstantMs, -600, true, DateOrder::DayFirst) == L"14/01 22:00");
    CHECK(FormatBucketClock(kInstantMs, -600, true, DateOrder::MonthFirst) == L"01/14 22:00");
}

TEST(chart_readout_clock_before_epoch)
{
    // Floor arithmetic: a negative time is the previous day, not a truncated one.
    CHECK(FormatBucketClock(kBeforeEpochMs, 0, false, DateOrder::DayFirst) == L"23:59");
    CHECK(FormatBucketClock(kBeforeEpochMs, 0, true, DateOrder::DayFirst) == L"31/12 23:59");
    CHECK(FormatBucketClock(kBeforeEpochMs, 0, true, DateOrder::MonthFirst) == L"12/31 23:59");
}

TEST(chart_readout_value_rounding)
{
    const vitalis::NumberStyle pt = vitalis::PortugueseBrazilStyle();
    const vitalis::NumberStyle en = vitalis::EnglishUnitedStatesStyle();
    CHECK(FormatChartValue(16.0f, 0, pt, L"%") == L"16%");
    CHECK(FormatChartValue(44.25f, 1, pt, L" GiB") == L"44,3 GiB");
    CHECK(FormatChartValue(44.2f, 1, pt, L" GiB") == L"44,2 GiB");
    // Halves round away from zero.
    CHECK(FormatChartValue(0.5f, 0, en, L"") == L"1");
    CHECK(FormatChartValue(100.0f, 0, en, L"%") == L"100%");
    CHECK(FormatChartValue(-2.5f, 0, en, L"") == L"-3");
    // A negative value that rounds to zero has no minus sign.
    CHECK(FormatChartValue(-0.04f, 1, pt, L"%") == L"0,0%");
    // Decimals are clamped to 3.
    CHECK(FormatChartValue(1.5f, 9, en, L"") == L"1.500");
}

TEST(chart_readout_value_groups_thousands)
{
    // The network peak of the owner's screenshot was "14776 KiB/s"; the pt-BR style groups it.
    CHECK(FormatChartValue(14776.0f, 0, vitalis::PortugueseBrazilStyle(), L" KiB/s") == L"14.776 KiB/s");
    CHECK(FormatChartValue(14776.0f, 0, vitalis::EnglishUnitedStatesStyle(), L" KiB/s") == L"14,776 KiB/s");
    CHECK(FormatChartValue(17000.01f, 2, vitalis::PortugueseBrazilStyle(), L" MiB/s") == L"17.000,01 MiB/s");
    CHECK(FormatChartValue(999.0f, 0, vitalis::PortugueseBrazilStyle(), L" KiB/s") == L"999 KiB/s");
}

TEST(chart_readout_value_non_finite)
{
    // A non-finite value reads as an em dash with no unit and no digits.
    const vitalis::NumberStyle pt = vitalis::PortugueseBrazilStyle();
    CHECK(FormatChartValue(std::numeric_limits<float>::quiet_NaN(), 1, pt, L" GiB") == L"\u2014");
    CHECK(FormatChartValue(std::numeric_limits<float>::infinity(), 0, pt, L"%") == L"\u2014");
}
