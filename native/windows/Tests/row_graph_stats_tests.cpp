// Tests for the floating row chart text and plan (Platform/RowGraphStats.{h,cpp}): the value of a row in its unit, the chart
// plan of a row and the stats lines under the chart. Port of the macOS stats and chart tests
// (native/macos/Tests/RowGraphModelTests.swift, RowGraphStatsTests). The footer words are the en-US and pt-BR strings of
// Panels.resw, passed in as the shell passes them.
//
// This file is ASCII only. W expands the tokens {deg} (degree sign), {dash} (em dash), {i}, {e} and {a} (the accented
// letters i, e and a) of a test text into their code points.
//
// Two expectations differ from the macOS tests on purpose: a Celsius figure has the degree sign alone, as the Windows
// temperature chart writes it, and a footer without any figure (none, or all NaN) is one "No data yet" line.

#include "TestHarness.h"

#include "Platform/ChartGeometry.h"
#include "Platform/ChartReadout.h"
#include "Platform/NumberFormat.h"
#include "Platform/RowGraphStats.h"

#include <cstddef>
#include <limits>
#include <string>
#include <vector>

namespace {

using vitalis::AxisUnit;
using vitalis::ChartKind;
using vitalis::ChartRateUnit;
using vitalis::NumberStyle;
using vitalis::rowgraph::BuildFooterLines;
using vitalis::rowgraph::FooterKind;
using vitalis::rowgraph::FooterLine;
using vitalis::rowgraph::FormatRowValue;
using vitalis::rowgraph::PlanRowChart;
using vitalis::rowgraph::RowChartPlan;
using vitalis::rowgraph::SeriesStats;
using vitalis::rowgraph::StatsTexts;

const double kNaN = std::numeric_limits<double>::quiet_NaN();
const double kInfinity = std::numeric_limits<double>::infinity();

struct Token {
    const wchar_t* name;
    wchar_t value;
};

const Token kTokens[] = {
    {L"{deg}", static_cast<wchar_t>(0x00B0)},
    {L"{dash}", static_cast<wchar_t>(0x2014)},
    {L"{i}", static_cast<wchar_t>(0x00ED)},
    {L"{e}", static_cast<wchar_t>(0x00E9)},
    {L"{a}", static_cast<wchar_t>(0x00E1)},
};

// The text of an ASCII test string with its tokens expanded.
std::wstring W(const wchar_t* text)
{
    std::wstring out(text);
    for (const Token& token : kTokens) {
        const std::wstring name(token.name);
        for (std::size_t at = out.find(name); at != std::wstring::npos; at = out.find(name, at + 1)) {
            out.replace(at, name.size(), 1, token.value);
        }
    }
    return out;
}

NumberStyle En()
{
    return vitalis::EnglishUnitedStatesStyle();
}

NumberStyle Pt()
{
    return vitalis::PortugueseBrazilStyle();
}

// The en-US strings of Panels.resw.
StatsTexts EnTexts()
{
    StatsTexts texts;
    texts.peak = W(L"Period peak");
    texts.minimum = W(L"Minimum");
    texts.average = W(L"Average");
    texts.noData = W(L"No data yet");
    return texts;
}

// The pt-BR strings of Panels.resw.
StatsTexts PtTexts()
{
    StatsTexts texts;
    texts.peak = W(L"Pico no per{i}odo");
    texts.minimum = W(L"M{i}nimo");
    texts.average = W(L"M{e}dia");
    texts.noData = W(L"Sem dados ainda");
    return texts;
}

// The texts of the lines joined with " | ", so one check compares every line and the number of lines.
std::wstring Joined(const std::vector<FooterLine>& lines)
{
    std::wstring text;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (index > 0) {
            text += L" | ";
        }
        text += lines[index].text;
    }
    return text;
}

// The kind of a line as one letter: N name, P peak, S stats, D no data.
wchar_t KindLetter(FooterKind kind)
{
    switch (kind) {
    case FooterKind::Name:
        return L'N';
    case FooterKind::Peak:
        return L'P';
    case FooterKind::Stats:
        return L'S';
    case FooterKind::NoData:
        return L'D';
    }
    return L'?';
}

// The kinds of the lines, one letter per line, so one check compares the kind of every line.
std::wstring Kinds(const std::vector<FooterLine>& lines)
{
    std::wstring letters;
    for (const FooterLine& line : lines) {
        letters += KindLetter(line.kind);
    }
    return letters;
}

// One series without a name.
std::vector<SeriesStats> OneSeries(double peak, double minimum, double average)
{
    return {SeriesStats{W(L""), peak, minimum, average}};
}

// Two named series: the performance and the efficiency cores of a hybrid processor, in hertz.
std::vector<SeriesStats> CoreSeries()
{
    return {
        SeriesStats{W(L"Performance cores"), 3700000000.0, 1200000000.0, 2449999872.0},
        SeriesStats{W(L"Efficiency cores"), 2000000000.0, 600000000.0, 1100000000.0},
    };
}

TEST(row_graph_values_read_by_their_unit)
{
    CHECK_EQ(FormatRowValue(53.4, 1, En(), ChartRateUnit::Binary), W(L"53%"));
    CHECK_EQ(FormatRowValue(61.6, 4, En(), ChartRateUnit::Binary), W(L"62{deg}"));
    CHECK_EQ(FormatRowValue(3200000000.0, 5, En(), ChartRateUnit::Binary), W(L"3.20 GHz"));
    CHECK_EQ(FormatRowValue(3200000000.0, 5, Pt(), ChartRateUnit::Binary), W(L"3,20 GHz"));
    CHECK_EQ(FormatRowValue(950000000.0, 5, En(), ChartRateUnit::Binary), W(L"950 MHz"));
    CHECK_EQ(FormatRowValue(1513.0, 7, En(), ChartRateUnit::Binary), W(L"1,513 rpm"));
    CHECK_EQ(FormatRowValue(1513.0, 7, Pt(), ChartRateUnit::Binary), W(L"1.513 rpm"));
    CHECK_EQ(FormatRowValue(45.3, 6, En(), ChartRateUnit::Binary), W(L"45.3 W"));
    CHECK_EQ(FormatRowValue(45.0, 6, Pt(), ChartRateUnit::Binary), W(L"45 W"));
    CHECK_EQ(FormatRowValue(60.0, 8, En(), ChartRateUnit::Binary), W(L"60 fps"));
    CHECK_EQ(FormatRowValue(12.5, 9, En(), ChartRateUnit::Binary), W(L"12.5 ms"));
    CHECK_EQ(FormatRowValue(12.5, 9, Pt(), ChartRateUnit::Binary), W(L"12,5 ms"));
    CHECK_EQ(FormatRowValue(7500.0, 10, En(), ChartRateUnit::Binary), W(L"2:05"));
    CHECK_EQ(FormatRowValue(3.5, 0, Pt(), ChartRateUnit::Binary), W(L"3,5"));
}

TEST(row_graph_bytes_use_binary_units)
{
    CHECK_EQ(FormatRowValue(512.0, 2, En(), ChartRateUnit::Binary), W(L"512 B"));
    CHECK_EQ(FormatRowValue(15461881856.0, 2, En(), ChartRateUnit::Binary), W(L"14.4 GiB"));
    CHECK_EQ(FormatRowValue(15461881856.0, 2, Pt(), ChartRateUnit::Binary), W(L"14,4 GiB"));
}

TEST(row_graph_rates_follow_the_rate_mode)
{
    // 106,250 B/s is 850 kbit/s, and 1,550,000 B/s is 12.4 Mbit/s.
    CHECK_EQ(FormatRowValue(106250.0, 3, En(), ChartRateUnit::Bits), W(L"850 kbit/s"));
    CHECK_EQ(FormatRowValue(1550000.0, 3, En(), ChartRateUnit::Bits), W(L"12.4 Mbit/s"));
    CHECK_EQ(FormatRowValue(1550000.0, 3, Pt(), ChartRateUnit::Bits), W(L"12,4 Mbit/s"));
    CHECK_EQ(FormatRowValue(0.0, 3, En(), ChartRateUnit::Bits), W(L"0 bit/s"));
    CHECK_EQ(FormatRowValue(124999.0, 3, En(), ChartRateUnit::Bits), W(L"1 Mbit/s"));
    // Binary mode auto-scales the byte rate by its size.
    CHECK_EQ(FormatRowValue(512.0, 3, En(), ChartRateUnit::Binary), W(L"512 B/s"));
    CHECK_EQ(FormatRowValue(25600.0, 3, En(), ChartRateUnit::Binary), W(L"25 KiB/s"));
    CHECK_EQ(FormatRowValue(1572864.0, 3, En(), ChartRateUnit::Binary), W(L"1.5 MiB/s"));
    CHECK_EQ(FormatRowValue(2560.0, 3, En(), ChartRateUnit::Binary), W(L"2.5 KiB/s"));
}

TEST(row_graph_value_that_is_not_a_number_is_a_dash)
{
    for (int unit = 0; unit <= 10; ++unit) {
        CHECK_EQ(FormatRowValue(kNaN, unit, En(), ChartRateUnit::Binary), W(L"{dash}"));
    }
    CHECK_EQ(FormatRowValue(kInfinity, 1, En(), ChartRateUnit::Binary), W(L"{dash}"));
    CHECK_EQ(FormatRowValue(kNaN, 3, Pt(), ChartRateUnit::Bits), W(L"{dash}"));
}

TEST(row_graph_unknown_unit_reads_as_a_plain_number)
{
    CHECK_EQ(FormatRowValue(2.25, 99, En(), ChartRateUnit::Binary), W(L"2.3"));
    CHECK_EQ(FormatRowValue(1000.0, 0, Pt(), ChartRateUnit::Binary), W(L"1.000"));
    CHECK_EQ(FormatRowValue(10.0, 0, En(), ChartRateUnit::Binary), W(L"10"));
}

TEST(row_graph_frequency_switches_at_nine_hundred_ninety_nine_five_mhz)
{
    CHECK_EQ(FormatRowValue(5000.0, 5, En(), ChartRateUnit::Binary), W(L"5 kHz"));
    CHECK_EQ(FormatRowValue(500.0, 5, En(), ChartRateUnit::Binary), W(L"500 Hz"));
    CHECK_EQ(FormatRowValue(999400000.0, 5, En(), ChartRateUnit::Binary), W(L"999 MHz"));
    CHECK_EQ(FormatRowValue(999600000.0, 5, En(), ChartRateUnit::Binary), W(L"1.00 GHz"));
}

TEST(row_graph_frequency_unit_follows_the_rounded_figure)
{
    // 999.6 kHz rounds to 1000 kHz, so the figure reads in MHz; 999.4 kHz stays in kHz.
    CHECK_EQ(FormatRowValue(999600.0, 5, En(), ChartRateUnit::Binary), W(L"1 MHz"));
    CHECK_EQ(FormatRowValue(999600.0, 5, Pt(), ChartRateUnit::Binary), W(L"1 MHz"));
    CHECK_EQ(FormatRowValue(999500.0, 5, En(), ChartRateUnit::Binary), W(L"1 MHz"));
    CHECK_EQ(FormatRowValue(999400.0, 5, En(), ChartRateUnit::Binary), W(L"999 kHz"));
    // 999.6 Hz rounds to 1000 Hz, so the figure reads in kHz; 999.4 Hz stays in Hz.
    CHECK_EQ(FormatRowValue(999.6, 5, En(), ChartRateUnit::Binary), W(L"1 kHz"));
    CHECK_EQ(FormatRowValue(999.4, 5, En(), ChartRateUnit::Binary), W(L"999 Hz"));
}

TEST(row_graph_chart_kind_follows_the_series)
{
    // The temperature row: one series, stacked bars.
    CHECK(PlanRowChart(4, 1, false, ChartRateUnit::Binary).kind == ChartKind::StackedBars);
    // One series is bars even with a download or upload role.
    CHECK(PlanRowChart(3, 1, true, ChartRateUnit::Bits).kind == ChartKind::StackedBars);
    // The network row: download and upload, mirrored bars.
    CHECK(PlanRowChart(3, 2, true, ChartRateUnit::Bits).kind == ChartKind::MirroredBars);
    // The frequency row: frequencies never stack, so lines.
    CHECK(PlanRowChart(5, 2, false, ChartRateUnit::Binary).kind == ChartKind::Lines);
}

TEST(row_graph_chart_plan_axis_scale_and_readout_follow_the_unit)
{
    const RowChartPlan percent = PlanRowChart(1, 1, false, ChartRateUnit::Binary);
    CHECK(percent.axis == AxisUnit::Percent);
    CHECK(percent.axisFloor == 0.0);
    CHECK(percent.scale == 1.0);
    CHECK(percent.suffix == W(L"%"));
    CHECK(percent.decimals == 0);

    // Binary byte rate: the stored bytes become KiB/s, and the axis starts at 10 KiB/s.
    const RowChartPlan rate = PlanRowChart(3, 2, true, ChartRateUnit::Binary);
    CHECK(rate.axis == AxisUnit::Other);
    CHECK(rate.scale == 1024.0);
    CHECK(rate.suffix == W(L" KiB/s"));
    CHECK(rate.decimals == 0);
    CHECK(rate.axisFloor == 10.0);

    // Bit mode keeps the bytes per second, and the axis floor stays 10 KiB/s in bytes.
    const RowChartPlan bits = PlanRowChart(3, 2, true, ChartRateUnit::Bits);
    CHECK(bits.scale == 1.0);
    CHECK(bits.axisFloor == 10240.0);

    const RowChartPlan hertz = PlanRowChart(5, 2, false, ChartRateUnit::Binary);
    CHECK(hertz.axis == AxisUnit::Other);
    CHECK(hertz.scale == 1000000000.0);
    CHECK(hertz.suffix == W(L" GHz"));
    CHECK(hertz.decimals == 2);
    CHECK(hertz.axisFloor == 0.0);

    const RowChartPlan watts = PlanRowChart(6, 1, false, ChartRateUnit::Binary);
    CHECK(watts.suffix == W(L" W"));
    CHECK(watts.decimals == 1);

    const RowChartPlan celsius = PlanRowChart(4, 1, false, ChartRateUnit::Binary);
    CHECK(celsius.suffix == W(L"{deg}"));
    CHECK(celsius.scale == 1.0);
    CHECK(celsius.decimals == 0);
}

TEST(row_graph_footer_of_one_series_has_the_peak_then_the_minimum_and_the_average)
{
    const std::vector<SeriesStats> stats = OneSeries(71.0, 5.0, 20.4);
    const std::vector<FooterLine> english = BuildFooterLines(stats, 1, En(), ChartRateUnit::Bits, EnTexts());
    CHECK_EQ(Joined(english), W(L"Period peak: 71% | Minimum 5%    Average 20%"));
    CHECK_EQ(Kinds(english), W(L"PS"));
    const std::vector<FooterLine> portuguese = BuildFooterLines(stats, 1, Pt(), ChartRateUnit::Bits, PtTexts());
    CHECK_EQ(Joined(portuguese), W(L"Pico no per{i}odo: 71% | M{i}nimo 5%    M{e}dia 20%"));
    CHECK_EQ(Kinds(portuguese), W(L"PS"));
}

TEST(row_graph_footer_of_two_series_names_each_series)
{
    const std::vector<FooterLine> lines = BuildFooterLines(CoreSeries(), 5, En(), ChartRateUnit::Bits, EnTexts());
    CHECK_EQ(Joined(lines),
             W(L"Performance cores | Period peak: 3.70 GHz | Minimum 1.20 GHz    Average 2.45 GHz | "
               L"Efficiency cores | Period peak: 2.00 GHz | Minimum 600 MHz    Average 1.10 GHz"));
    CHECK_EQ(Kinds(lines), W(L"NPSNPS"));
}

TEST(row_graph_footer_of_two_unnamed_series_has_no_empty_line)
{
    const std::vector<SeriesStats> stats = {
        SeriesStats{W(L""), 71.0, 5.0, 20.4},
        SeriesStats{W(L""), 40.0, 10.0, 30.0},
    };
    const std::vector<FooterLine> lines = BuildFooterLines(stats, 1, En(), ChartRateUnit::Bits, EnTexts());
    CHECK_EQ(Joined(lines),
             W(L"Period peak: 71% | Minimum 5%    Average 20% | Period peak: 40% | Minimum 10%    Average 30%"));
    CHECK_EQ(Kinds(lines), W(L"PSPS"));
}

TEST(row_graph_footer_of_download_and_upload_reads_bits)
{
    const std::vector<SeriesStats> stats = {
        SeriesStats{W(L"Download"), 1550000.0, 0.0, 106250.0},
        SeriesStats{W(L"Upload"), 106250.0, 0.0, 12500.0},
    };
    const std::vector<FooterLine> lines = BuildFooterLines(stats, 3, Pt(), ChartRateUnit::Bits, PtTexts());
    CHECK_EQ(Joined(lines),
             W(L"Download | Pico no per{i}odo: 12,4 Mbit/s | M{i}nimo 0 bit/s    M{e}dia 850 kbit/s | "
               L"Upload | Pico no per{i}odo: 850 kbit/s | M{i}nimo 0 bit/s    M{e}dia 100 kbit/s"));
    CHECK_EQ(Kinds(lines), W(L"NPSNPS"));
}

TEST(row_graph_footer_shows_dashes_for_a_figure_without_data)
{
    const std::vector<FooterLine> lines =
        BuildFooterLines(OneSeries(kNaN, 5.0, 20.0), 4, En(), ChartRateUnit::Bits, EnTexts());
    CHECK_EQ(Joined(lines), W(L"Period peak: {dash} | Minimum 5{deg}    Average 20{deg}"));
    CHECK_EQ(Kinds(lines), W(L"PS"));
}

TEST(row_graph_footer_without_figures_is_one_no_data_line)
{
    const std::vector<SeriesStats> none;
    const std::vector<FooterLine> empty = BuildFooterLines(none, 1, En(), ChartRateUnit::Bits, EnTexts());
    CHECK_EQ(Joined(empty), W(L"No data yet"));
    CHECK_EQ(Kinds(empty), W(L"D"));
    const std::vector<FooterLine> allNan =
        BuildFooterLines(OneSeries(kNaN, kNaN, kNaN), 4, En(), ChartRateUnit::Bits, EnTexts());
    CHECK_EQ(Joined(allNan), W(L"No data yet"));
    CHECK_EQ(Kinds(allNan), W(L"D"));
    const std::vector<FooterLine> portuguese =
        BuildFooterLines(OneSeries(kNaN, kNaN, kNaN), 4, Pt(), ChartRateUnit::Bits, PtTexts());
    CHECK_EQ(Joined(portuguese), W(L"Sem dados ainda"));
    CHECK_EQ(Kinds(portuguese), W(L"D"));
}

// Seconds (unit 10) read through FormatRowValue: the Duration helper is private to RowGraphStats.cpp.
TEST(row_graph_zero_seconds_read_as_zero_minutes)
{
    CHECK_EQ(FormatRowValue(0.0, 10, En(), ChartRateUnit::Binary), W(L"0:00"));
}

TEST(row_graph_seconds_read_as_hours_and_minutes)
{
    // 4200 s is 70 minutes: one hour and ten minutes, with the seconds dropped.
    CHECK_EQ(FormatRowValue(4200.0, 10, En(), ChartRateUnit::Binary), W(L"1:10"));
}

TEST(row_graph_seconds_of_ten_hours_read_as_ten_hours)
{
    CHECK_EQ(FormatRowValue(36000.0, 10, En(), ChartRateUnit::Binary), W(L"10:00"));
}

TEST(row_graph_negative_seconds_clamp_to_zero)
{
    CHECK_EQ(FormatRowValue(-90.0, 10, En(), ChartRateUnit::Binary), W(L"0:00"));
}

// The plan of the units the other plan tests do not cover.
TEST(row_graph_plan_of_bytes_is_stacked_binary_bytes)
{
    const RowChartPlan plan = PlanRowChart(2, 1, false, ChartRateUnit::Binary);
    CHECK(plan.kind == ChartKind::StackedBars);
    CHECK(plan.axis == AxisUnit::Other);
    CHECK(plan.scale == 1.0);
    CHECK(plan.suffix == W(L" B"));
    CHECK(plan.decimals == 0);
    CHECK(plan.axisFloor == 0.0);
}

TEST(row_graph_plan_of_rpm_has_the_rpm_suffix)
{
    const RowChartPlan plan = PlanRowChart(7, 1, false, ChartRateUnit::Binary);
    CHECK(plan.axis == AxisUnit::Other);
    CHECK(plan.scale == 1.0);
    CHECK(plan.suffix == W(L" rpm"));
    CHECK(plan.decimals == 0);
}

TEST(row_graph_plan_of_fps_has_the_fps_suffix)
{
    const RowChartPlan plan = PlanRowChart(8, 1, false, ChartRateUnit::Binary);
    CHECK(plan.suffix == W(L" fps"));
    CHECK(plan.decimals == 0);
}

TEST(row_graph_plan_of_milliseconds_has_one_decimal)
{
    const RowChartPlan plan = PlanRowChart(9, 1, false, ChartRateUnit::Binary);
    CHECK(plan.suffix == W(L" ms"));
    CHECK(plan.decimals == 1);
}

TEST(row_graph_plan_of_seconds_has_no_suffix)
{
    // The chart writes the plain number of seconds: no unit, no scale, no axis floor.
    const RowChartPlan plan = PlanRowChart(10, 1, false, ChartRateUnit::Binary);
    CHECK(plan.suffix.empty());
    CHECK(plan.decimals == 0);
    CHECK(plan.scale == 1.0);
    CHECK(plan.axisFloor == 0.0);
}

TEST(row_graph_plan_of_unknown_unit_has_one_decimal)
{
    const RowChartPlan plan = PlanRowChart(99, 1, false, ChartRateUnit::Binary);
    CHECK(plan.axis == AxisUnit::Other);
    CHECK(plan.suffix.empty());
    CHECK(plan.scale == 1.0);
    CHECK(plan.decimals == 1);
    CHECK(plan.axisFloor == 0.0);
}

TEST(row_graph_zero_series_is_stacked_bars)
{
    // No series draws nothing. The plan takes the one-or-fewer branch, the same as a single series.
    CHECK(PlanRowChart(1, 0, false, ChartRateUnit::Binary).kind == ChartKind::StackedBars);
}

TEST(row_graph_three_series_with_a_download_role_are_mirrored_bars)
{
    CHECK(PlanRowChart(3, 3, true, ChartRateUnit::Bits).kind == ChartKind::MirroredBars);
}

// WholeBytes clamps the byte count to 0 .. 1.8e19 (private to RowGraphStats.cpp; tested through the byte units).
TEST(row_graph_negative_bytes_read_as_zero)
{
    CHECK_EQ(FormatRowValue(-5.0, 2, En(), ChartRateUnit::Binary), W(L"0 B"));
    CHECK_EQ(FormatRowValue(-5.0, 3, En(), ChartRateUnit::Binary), W(L"0 B/s"));
}

TEST(row_graph_bytes_above_the_top_clamp_to_the_largest_value)
{
    // 1e20 clamps to 1.8e19 bytes, which is 15,987.2 PiB.
    CHECK_EQ(FormatRowValue(1e20, 2, En(), ChartRateUnit::Binary), W(L"15,987.2 PiB"));
}

TEST(row_graph_footer_partial_nan_minimum_shows_a_dash)
{
    // The minimum of the first series is not a number: its line shows the dash, and its peak and average stay.
    const std::vector<SeriesStats> stats = {
        SeriesStats{W(L"Performance cores"), 3700000000.0, kNaN, 2449999872.0},
        SeriesStats{W(L"Efficiency cores"), 2000000000.0, 600000000.0, 1100000000.0},
    };
    const std::vector<FooterLine> lines = BuildFooterLines(stats, 5, En(), ChartRateUnit::Bits, EnTexts());
    CHECK_EQ(Joined(lines),
             W(L"Performance cores | Period peak: 3.70 GHz | Minimum {dash}    Average 2.45 GHz | "
               L"Efficiency cores | Period peak: 2.00 GHz | Minimum 600 MHz    Average 1.10 GHz"));
    CHECK_EQ(Kinds(lines), W(L"NPSNPS"));
}

TEST(row_graph_footer_finite_series_with_an_all_nan_series_keeps_both)
{
    // A series without figures keeps its lines, with dashes, when another series has figures.
    const std::vector<SeriesStats> stats = {
        SeriesStats{W(L"Download"), 71.0, 5.0, 20.4},
        SeriesStats{W(L"Upload"), kNaN, kNaN, kNaN},
    };
    const std::vector<FooterLine> lines = BuildFooterLines(stats, 1, En(), ChartRateUnit::Bits, EnTexts());
    CHECK_EQ(Joined(lines),
             W(L"Download | Period peak: 71% | Minimum 5%    Average 20% | "
               L"Upload | Period peak: {dash} | Minimum {dash}    Average {dash}"));
    CHECK_EQ(Kinds(lines), W(L"NPSNPS"));
}

}  // namespace
