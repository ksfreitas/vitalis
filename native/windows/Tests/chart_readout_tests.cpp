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

using vitalis::ChartRateUnit;
using vitalis::DateOrder;
using vitalis::FormatBitRate;
using vitalis::FormatBucketClock;
using vitalis::FormatChartValue;
using vitalis::FormatRateValue;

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

// A byte rate written as bit/s: bytes times 8, decimal steps of 1000, whole bit/s and kbit/s, one decimal from Mbit/s up,
// trailing zeros trimmed and the decimal mark of the style (the core's format_rate_bits rule).
TEST(chart_readout_bit_rate_steps_and_decimal_mark)
{
    const vitalis::NumberStyle pt = vitalis::PortugueseBrazilStyle();
    const vitalis::NumberStyle en = vitalis::EnglishUnitedStatesStyle();
    // 106 250 B/s is 850 000 bit/s, that is 850 kbit/s.
    CHECK(FormatBitRate(106250.0, pt) == L"850 kbit/s");
    CHECK(FormatBitRate(106250.0, en) == L"850 kbit/s");
    // 1 500 000 B/s is 12 000 000 bit/s: 12 Mbit/s, the zero decimal is trimmed.
    CHECK(FormatBitRate(1500000.0, pt) == L"12 Mbit/s");
    CHECK(FormatBitRate(1500000.0, en) == L"12 Mbit/s");
    // 1 550 000 B/s is 12,4 Mbit/s; the decimal mark follows the style.
    CHECK(FormatBitRate(1550000.0, pt) == L"12,4 Mbit/s");
    CHECK(FormatBitRate(1550000.0, en) == L"12.4 Mbit/s");
    // 150 000 000 B/s is 1,2 Gbit/s.
    CHECK(FormatBitRate(150000000.0, pt) == L"1,2 Gbit/s");
    CHECK(FormatBitRate(150000000.0, en) == L"1.2 Gbit/s");
    // 1 000 000 000 000 B/s is 8 000 000 000 000 bit/s: 8 Tbit/s.
    CHECK(FormatBitRate(1000000000000.0, en) == L"8 Tbit/s");
    // 124 950 B/s is 999 600 bit/s, that is 999,6 kbit/s: it rounds to 1000 kbit/s and moves up to 1 Mbit/s.
    CHECK(FormatBitRate(124950.0, pt) == L"1 Mbit/s");
}

TEST(chart_readout_bit_rate_zero_negative_and_top)
{
    const vitalis::NumberStyle pt = vitalis::PortugueseBrazilStyle();
    const vitalis::NumberStyle en = vitalis::EnglishUnitedStatesStyle();
    CHECK(FormatBitRate(0.0, pt) == L"0 bit/s");
    // A negative rate reads as 0.
    CHECK(FormatBitRate(-5.0, en) == L"0 bit/s");
    // Above 999,9 Tbit/s the rate stops at 999,9 Tbit/s, in both styles.
    CHECK(FormatBitRate(1e20, pt) == L"999,9 Tbit/s");
    CHECK(FormatBitRate(1e20, en) == L"999.9 Tbit/s");
    // A NaN or infinite rate gives the em dash (U+2014) with no unit.
    const std::wstring dash(1, static_cast<wchar_t>(0x2014));
    CHECK(FormatBitRate(std::numeric_limits<double>::quiet_NaN(), pt) == dash);
    CHECK(FormatBitRate(std::numeric_limits<double>::infinity(), pt) == dash);
}

// The unit mode of a rate chart: Binary is the chart's own suffix (the same text as FormatChartValue), Bits is the
// bytes per second written as bit/s, and the unit suffix is not used then. The peak text and the hover readout use it.
TEST(chart_readout_rate_unit_modes)
{
    const vitalis::NumberStyle pt = vitalis::PortugueseBrazilStyle();
    CHECK(FormatRateValue(14776.0f, 0, pt, L" KiB/s", ChartRateUnit::Binary) == L"14.776 KiB/s");
    CHECK(FormatRateValue(14776.0f, 0, pt, L" KiB/s", ChartRateUnit::Binary) ==
          FormatChartValue(14776.0f, 0, pt, L" KiB/s"));
    CHECK(FormatRateValue(106250.0f, 0, pt, L" KiB/s", ChartRateUnit::Bits) == L"850 kbit/s");
    CHECK(FormatRateValue(1500000.0f, 0, pt, L" KiB/s", ChartRateUnit::Bits) == L"12 Mbit/s");
    CHECK(FormatRateValue(1550000.0f, 2, vitalis::EnglishUnitedStatesStyle(), L"", ChartRateUnit::Bits) == L"12.4 Mbit/s");
    CHECK(FormatRateValue(0.0f, 0, pt, L" KiB/s", ChartRateUnit::Bits) == L"0 bit/s");
    // A non-finite value reads as the em dash in both modes, with no unit.
    const std::wstring dash(1, static_cast<wchar_t>(0x2014));
    CHECK(FormatRateValue(std::numeric_limits<float>::quiet_NaN(), 0, pt, L" KiB/s", ChartRateUnit::Bits) == dash);
    CHECK(FormatRateValue(std::numeric_limits<float>::quiet_NaN(), 0, pt, L" KiB/s", ChartRateUnit::Binary) == dash);
}

TEST(chart_readout_value_non_finite)
{
    // A non-finite value reads as an em dash with no unit and no digits.
    const vitalis::NumberStyle pt = vitalis::PortugueseBrazilStyle();
    CHECK(FormatChartValue(std::numeric_limits<float>::quiet_NaN(), 1, pt, L" GiB") == L"\u2014");
    CHECK(FormatChartValue(std::numeric_limits<float>::infinity(), 0, pt, L"%") == L"\u2014");
}
