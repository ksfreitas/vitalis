// Tests for the chart geometry (Platform/ChartGeometry.{h,cpp}; FR-018, FR-019, FR-036; architecture Decision 2).
//
// Pure geometry: no window and no Direct2D. The rules come from the design package. Stacked bars
// show processor and memory, mirrored bars show disk and network (one shared scale around a zero
// line), overlapping lines show the GPUs in the fixed series order d, a, c, f. A gap (NaN average)
// draws no bar and breaks a line. Percent charts use the fixed axis 0 to 100; rate axes use a nice
// maximum of the peak.

#include "TestHarness.h"

#include "Platform/ChartGeometry.h"
#include "Platform/ChartReadout.h"
#include "Platform/NumberFormat.h"

#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace {

using vitalis::AutoAxisMax;
using vitalis::AxisUnit;
using vitalis::BarGeometry;
using vitalis::ChartGeometry;
using vitalis::ChartHit;
using vitalis::ChartInput;
using vitalis::ChartKind;
using vitalis::ChartRect;
using vitalis::ChartSample;
using vitalis::ChartSeries;
using vitalis::ComputeChartGeometry;
using vitalis::HitTest;
using vitalis::LineGeometry;
using vitalis::NiceCeiling;

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kTolerance = 0.01f;

// 300 x 100 DIP: on a 100 unit axis one unit is one DIP.
const ChartRect kPlot{0.0f, 0.0f, 300.0f, 100.0f};

ChartSample Value(float avg)
{
    return ChartSample{avg, avg};
}

ChartSample Gap()
{
    return ChartSample{kNaN, kNaN};
}

ChartSeries Series(std::wstring name, std::vector<ChartSample> samples, int colorSlot = -1)
{
    ChartSeries series;
    series.name = std::move(name);
    series.samples = std::move(samples);
    series.colorSlot = colorSlot;
    return series;
}

ChartInput Input(ChartKind kind, ChartRect plot, float axisMax, std::vector<ChartSeries> series)
{
    ChartInput input;
    input.kind = kind;
    input.plot = plot;
    input.axisMax = axisMax;
    input.series = std::move(series);
    return input;
}

bool Near(float actual, float expected, float tolerance = kTolerance)
{
    return std::fabs(actual - expected) <= tolerance;
}

// The bar of one series in one bucket, or nullptr when that bar is absent.
const BarGeometry* FindBar(const ChartGeometry& geometry, std::size_t series, std::size_t sample)
{
    for (const BarGeometry& bar : geometry.bars) {
        if (bar.series == series && bar.sample == sample) {
            return &bar;
        }
    }
    return nullptr;
}

std::size_t BarsInSample(const ChartGeometry& geometry, std::size_t sample)
{
    std::size_t count = 0;
    for (const BarGeometry& bar : geometry.bars) {
        if (bar.sample == sample) {
            ++count;
        }
    }
    return count;
}

// True when the bar exists and spans exactly top to bottom.
bool BarSpans(const BarGeometry* bar, float top, float bottom)
{
    return bar != nullptr && Near(bar->rect.top, top) && Near(bar->rect.bottom, bottom);
}

int SlotOf(const BarGeometry* bar)
{
    return bar != nullptr ? bar->colorSlot : -99;
}

}  // namespace

// Stacked bars: the first series sits on the plot bottom, each next series stacks on top, and the
// stack is the sum of the values.
TEST(chart_stacked_bars_sum_and_order)
{
    const ChartGeometry g = ComputeChartGeometry(Input(
        ChartKind::StackedBars, kPlot, 100.0f,
        {Series(L"A", {Value(30), Value(10), Value(10), Value(10), Value(10)}),
         Series(L"B", {Value(20), Value(10), Value(10), Value(10), Value(10)})}));
    CHECK(BarSpans(FindBar(g, 0, 0), 70.0f, 100.0f));  // 30 on the bottom
    CHECK(BarSpans(FindBar(g, 1, 0), 50.0f, 70.0f));   // 20 on top of it: total 50 of 100
    CHECK_EQ(SlotOf(FindBar(g, 0, 0)), 0);
    CHECK_EQ(SlotOf(FindBar(g, 1, 0)), 1);
    CHECK_EQ(g.bars.size(), std::size_t{10});
}

// A stack never rises above the axis: the second series is cut at the plot top.
TEST(chart_stacked_bars_clip_at_axis_max)
{
    const ChartGeometry g = ComputeChartGeometry(Input(
        ChartKind::StackedBars, kPlot, 100.0f,
        {Series(L"A", {Value(0), Value(80)}), Series(L"B", {Value(0), Value(60)})}));
    CHECK(BarSpans(FindBar(g, 0, 1), 20.0f, 100.0f));
    CHECK(BarSpans(FindBar(g, 1, 1), 0.0f, 20.0f));
}

// A negative value in a stack counts as nothing: it draws no bar, and the next series starts at the bottom.
TEST(chart_stacked_negative_value_counts_as_zero)
{
    const ChartGeometry g = ComputeChartGeometry(Input(
        ChartKind::StackedBars, kPlot, 100.0f,
        {Series(L"A", {Value(-10)}), Series(L"B", {Value(55)})}));
    CHECK(FindBar(g, 0, 0) == nullptr);
    CHECK(BarSpans(FindBar(g, 1, 0), 45.0f, 100.0f));
}

// Gaps drop bars: a missing series leaves no bar, a bucket without data has no bars, and the other
// bars keep their bucket position.
TEST(chart_stacked_bars_drop_gaps)
{
    const ChartGeometry g = ComputeChartGeometry(Input(
        ChartKind::StackedBars, kPlot, 100.0f,
        {Series(L"A", {Value(30), Value(10), Gap(), Gap(), Value(10)}),
         Series(L"B", {Value(20), Value(10), Value(40), Gap(), Gap()})}));
    CHECK_EQ(BarsInSample(g, 0), std::size_t{2});
    CHECK_EQ(BarsInSample(g, 1), std::size_t{2});
    CHECK_EQ(BarsInSample(g, 2), std::size_t{1});  // only B: nothing below it
    CHECK_EQ(BarsInSample(g, 3), std::size_t{0});  // no data in this bucket
    CHECK_EQ(BarsInSample(g, 4), std::size_t{1});  // only A
    CHECK(BarSpans(FindBar(g, 1, 2), 60.0f, 100.0f));
    const BarGeometry* later = FindBar(g, 0, 4);
    CHECK(later != nullptr);
    if (later != nullptr) {
        // Five buckets: slot 60 DIP, bar centered in it, so the center of bucket 4 is at 270.
        CHECK(Near(later->rect.left + later->rect.Width() / 2.0f, 270.0f));
    }
}

// Mirrored bars: the first series above the zero line, the second below, both on one scale. The
// scale fills half the plot minus the 2 DIP inset at the axis maximum.
TEST(chart_mirrored_bars_above_and_below_a_shared_scale)
{
    const ChartGeometry g = ComputeChartGeometry(Input(
        ChartKind::MirroredBars, kPlot, 100.0f,
        {Series(L"Up", {Value(50), Value(100), Value(25), Gap(), Value(0)}),
         Series(L"Down", {Value(25), Value(100), Value(25), Value(10), Value(0)})}));
    CHECK(g.hasReference);
    CHECK(Near(g.referenceY, 50.0f));
    CHECK(BarSpans(FindBar(g, 0, 0), 26.0f, 50.0f));  // 50 of 100 -> 24 DIP above the line
    CHECK(BarSpans(FindBar(g, 1, 0), 50.0f, 62.0f));  // 25 of 100 -> 12 DIP below the line
    CHECK(BarSpans(FindBar(g, 0, 1), 2.0f, 50.0f));   // full scale: 48 DIP up
    CHECK(BarSpans(FindBar(g, 1, 1), 50.0f, 98.0f));  // full scale: 48 DIP down
    CHECK(BarSpans(FindBar(g, 0, 2), 38.0f, 50.0f));  // same value, same height on both sides
    CHECK(BarSpans(FindBar(g, 1, 2), 50.0f, 62.0f));
    CHECK(FindBar(g, 0, 3) == nullptr);               // gap above
    CHECK(BarSpans(FindBar(g, 1, 3), 50.0f, 54.8f));  // 10 of 100 -> 4.8 DIP below
    CHECK_EQ(BarsInSample(g, 4), std::size_t{0});
}

// A negative value in a mirrored chart is drawn as zero (no bar on its side), and a value above the axis
// maximum stops at the full scale.
TEST(chart_mirrored_negative_is_zero_and_above_axis_is_full_scale)
{
    const ChartGeometry g = ComputeChartGeometry(Input(
        ChartKind::MirroredBars, kPlot, 100.0f,
        {Series(L"Up", {Value(-20), Value(150)}), Series(L"Down", {Value(50), Value(0)})}));
    CHECK(FindBar(g, 0, 0) == nullptr);
    CHECK(BarSpans(FindBar(g, 1, 0), 50.0f, 74.0f));  // 50 of 100 -> 24 DIP below the line
    CHECK(BarSpans(FindBar(g, 0, 1), 2.0f, 50.0f));   // 150 clamps to the axis: 48 DIP up
}

// The zero line sits at the middle of the plot, offset included; stacked charts have none.
TEST(chart_mirrored_zero_line_is_plot_middle_and_stacked_has_none)
{
    const ChartRect plot{10.0f, 20.0f, 310.0f, 120.0f};
    const ChartGeometry mirrored = ComputeChartGeometry(Input(
        ChartKind::MirroredBars, plot, 100.0f, {Series(L"Up", {Value(50)}), Series(L"Down", {Value(50)})}));
    CHECK(mirrored.hasReference);
    CHECK(Near(mirrored.referenceY, 70.0f));
    CHECK(BarSpans(FindBar(mirrored, 0, 0), 46.0f, 70.0f));  // 24 DIP above the line
    const ChartGeometry stacked = ComputeChartGeometry(Input(ChartKind::StackedBars, plot, 100.0f, {Series(L"A", {Value(50)})}));
    CHECK(!stacked.hasReference);
}

// Overlapping lines: one line per GPU, for 1 to 4 GPUs, in the fixed series order d, a, c, f.
TEST(chart_lines_one_to_four_gpus_use_fixed_series_order)
{
    const int expectedSlots[4] = {3, 0, 2, 5};  // series-d, series-a, series-c, series-f
    for (std::size_t gpus = 1; gpus <= 4; ++gpus) {
        std::vector<ChartSeries> series;
        for (std::size_t k = 0; k < gpus; ++k) {
            const float base = 10.0f * static_cast<float>(k + 1);
            series.push_back(Series(L"GPU", {Value(base), Value(base + 5.0f), Value(base + 10.0f), Value(base + 15.0f)}));
        }
        const ChartGeometry g = ComputeChartGeometry(Input(ChartKind::Lines, kPlot, 100.0f, series));
        CHECK_EQ(g.lines.size(), gpus);
        CHECK_EQ(g.sampleCount, std::size_t{4});
        for (std::size_t k = 0; k < g.lines.size(); ++k) {
            const LineGeometry& line = g.lines[k];
            CHECK_EQ(line.colorSlot, expectedSlots[k]);
            CHECK_EQ(line.series, k);
            CHECK_EQ(line.points.size(), std::size_t{4});
            for (std::size_t j = 0; j < line.points.size(); ++j) {
                // Bucket j is centered in a 75 DIP slot; y = 100 - value on the 0 to 100 axis.
                const float value = 10.0f * static_cast<float>(k + 1) + 5.0f * static_cast<float>(j);
                CHECK(Near(line.points[j].x, 37.5f + 75.0f * static_cast<float>(j)));
                CHECK(Near(line.points[j].y, 100.0f - value));
            }
        }
    }
}

// A gap breaks a line into runs; each run keeps the bucket index of its first point. A lone point
// is a run of one.
TEST(chart_lines_break_at_gaps)
{
    const ChartGeometry g = ComputeChartGeometry(Input(
        ChartKind::Lines, kPlot, 100.0f,
        {Series(L"A", {Value(10), Value(20), Gap(), Value(40), Value(50)}),
         Series(L"B", {Value(10), Gap(), Value(30), Gap(), Value(50)})}));
    CHECK_EQ(g.lines.size(), std::size_t{5});
    if (g.lines.size() != 5) {
        return;
    }
    CHECK_EQ(g.lines[0].series, std::size_t{0});
    CHECK_EQ(g.lines[0].firstSample, std::size_t{0});
    CHECK_EQ(g.lines[0].points.size(), std::size_t{2});
    CHECK_EQ(g.lines[1].firstSample, std::size_t{3});
    CHECK_EQ(g.lines[1].points.size(), std::size_t{2});
    CHECK_EQ(g.lines[2].series, std::size_t{1});
    CHECK_EQ(g.lines[2].firstSample, std::size_t{0});
    CHECK_EQ(g.lines[2].points.size(), std::size_t{1});
    CHECK_EQ(g.lines[3].firstSample, std::size_t{2});
    CHECK_EQ(g.lines[3].points.size(), std::size_t{1});
    CHECK_EQ(g.lines[4].firstSample, std::size_t{4});
    CHECK_EQ(g.lines[4].points.size(), std::size_t{1});
}

// A line value above the axis maximum is drawn at the top of the plot, not above it.
TEST(chart_line_value_above_axis_max_is_drawn_at_the_top)
{
    const ChartGeometry g = ComputeChartGeometry(Input(ChartKind::Lines, kPlot, 100.0f, {Series(L"A", {Value(150)})}));
    CHECK_EQ(g.lines.size(), std::size_t{1});
    if (g.lines.size() == 1 && g.lines[0].points.size() == 1) {
        CHECK(Near(g.lines[0].points[0].y, 0.0f));
    }
}

// Nice maximum: 1, 2, 2.5, 5 or 10 times a power of ten, the smallest that holds the value. No
// data, or a value that is not positive, gives 1.
TEST(chart_nice_axis_maximum_rules)
{
    CHECK(Near(NiceCeiling(0.0f), 1.0f, 1e-6f));
    CHECK(Near(NiceCeiling(-4.0f), 1.0f, 1e-6f));
    CHECK(Near(NiceCeiling(kNaN), 1.0f, 1e-6f));
    CHECK(Near(NiceCeiling(1.0f), 1.0f, 1e-6f));
    CHECK(Near(NiceCeiling(1.2f), 2.0f, 1e-6f));
    CHECK(Near(NiceCeiling(2.2f), 2.5f, 1e-6f));
    CHECK(Near(NiceCeiling(3.0f), 5.0f, 1e-6f));
    CHECK(Near(NiceCeiling(5.5f), 10.0f, 1e-6f));
    CHECK(Near(NiceCeiling(0.2f), 0.2f, 1e-6f));
    CHECK(Near(NiceCeiling(90.0f), 100.0f, 1e-3f));
    CHECK(Near(NiceCeiling(400.0f), 500.0f, 1e-3f));
    CHECK(Near(NiceCeiling(1000.0f), 1000.0f, 1e-3f));
}

// Percent axes are fixed at 0 to 100, whatever the data.
TEST(chart_percent_axis_is_fixed_at_100)
{
    CHECK(Near(AutoAxisMax(ChartKind::StackedBars, AxisUnit::Percent, {Series(L"A", {Value(150)})}), 100.0f, 1e-6f));
    CHECK(Near(AutoAxisMax(ChartKind::Lines, AxisUnit::Percent, {}), 100.0f, 1e-6f));
}

// Rate axes use the nice maximum of the peak. Stacked charts use the largest stacked total, mirrored
// charts the largest value of either direction, line charts the largest line value.
TEST(chart_rate_axis_uses_nice_maximum_of_the_peak)
{
    // 30 + 40 stack to 70 in one bucket, so the axis is 100 (30 alone would give 50).
    CHECK(Near(AutoAxisMax(ChartKind::StackedBars, AxisUnit::Other,
                           {Series(L"A", {Value(30)}), Series(L"B", {Value(40)})}),
               100.0f, 1e-3f));
    // One scale for both directions: 300 below sets the axis, not the 90 above.
    CHECK(Near(AutoAxisMax(ChartKind::MirroredBars, AxisUnit::Other,
                           {Series(L"Up", {Value(90)}), Series(L"Down", {Value(300)})}),
               500.0f, 1e-3f));
    CHECK(Near(AutoAxisMax(ChartKind::MirroredBars, AxisUnit::Other,
                           {Series(L"Up", {Value(300)}), Series(L"Down", {Value(90)})}),
               500.0f, 1e-3f));
    CHECK(Near(AutoAxisMax(ChartKind::Lines, AxisUnit::Other,
                           {Series(L"A", {Value(2.2f)}), Series(L"B", {Value(1.0f)})}),
               2.5f, 1e-6f));
    // Gaps do not count; all gaps give 1.
    CHECK(Near(AutoAxisMax(ChartKind::Lines, AxisUnit::Other, {Series(L"A", {Gap(), Gap()})}), 1.0f, 1e-6f));
    // A negative value is drawn as zero in a stack, so it does not reduce the total: 55 alone gives 100.
    CHECK(Near(AutoAxisMax(ChartKind::StackedBars, AxisUnit::Other,
                           {Series(L"A", {Value(-10)}), Series(L"B", {Value(55)})}),
               100.0f, 1e-3f));
}

// One bar per bucket: the plot width is split into equal slots, one per bucket, and each bar is
// centered in its slot with a 1 DIP gap (4 DIP bars in 5 DIP slots).
TEST(chart_bar_count_matches_plot_width)
{
    const ChartRect plot{0.0f, 0.0f, 300.0f, 96.0f};
    std::vector<ChartSample> sixty;
    for (int i = 0; i < 60; ++i) {
        sixty.push_back(Value(static_cast<float>(i + 1)));
    }
    const ChartGeometry g = ComputeChartGeometry(Input(ChartKind::StackedBars, plot, 100.0f, {Series(L"A", sixty)}));
    CHECK_EQ(g.sampleCount, std::size_t{60});
    CHECK(Near(g.slotWidth, 5.0f, 1e-4f));
    CHECK_EQ(g.bars.size(), std::size_t{60});
    for (std::size_t i = 0; i < 60; ++i) {
        const BarGeometry* bar = FindBar(g, 0, i);
        CHECK(bar != nullptr);
        if (bar == nullptr) {
            continue;
        }
        CHECK(Near(bar->rect.Width(), 4.0f, 1e-4f));
        CHECK(Near(bar->rect.left, 5.0f * static_cast<float>(i) + 0.5f, 1e-4f));
        CHECK(bar->rect.right <= 300.0f);
    }

    const ChartGeometry seven = ComputeChartGeometry(Input(
        ChartKind::StackedBars, plot, 100.0f, {Series(L"A", {Value(1), Value(2), Value(3), Value(4), Value(5), Value(6), Value(7)})}));
    CHECK(Near(seven.slotWidth, 300.0f / 7.0f, 1e-3f));
    CHECK_EQ(seven.bars.size(), std::size_t{7});

    const ChartGeometry none = ComputeChartGeometry(Input(ChartKind::StackedBars, plot, 100.0f, {Series(L"A", {})}));
    CHECK_EQ(none.sampleCount, std::size_t{0});
    CHECK(none.bars.empty());
}

// Hit testing: the bucket is the one whose slot holds x (the nearest bar). The edges belong to the
// first and last bucket; outside the plot there is no hit.
TEST(chart_hit_test_nearest_bar_edges_and_outside)
{
    const ChartRect plot{10.0f, 0.0f, 310.0f, 100.0f};  // 60 slots of 5 DIP
    std::vector<ChartSample> samples;
    for (int i = 0; i < 60; ++i) {
        samples.push_back(Value(static_cast<float>(i + 1)));
    }
    ChartInput input = Input(ChartKind::StackedBars, plot, 100.0f, {Series(L"Uso", samples)});
    input.unit = L"%";
    input.windowMinutes = 720.0f;
    const ChartGeometry g = ComputeChartGeometry(input);

    CHECK(HitTest(g, 10.0f).inside);
    CHECK_EQ(HitTest(g, 10.0f).index, std::size_t{0});
    CHECK_EQ(HitTest(g, 310.0f).index, std::size_t{59});
    CHECK_EQ(HitTest(g, 12.4f).index, std::size_t{0});
    CHECK_EQ(HitTest(g, 12.6f).index, std::size_t{0});
    CHECK_EQ(HitTest(g, 14.9f).index, std::size_t{0});
    CHECK_EQ(HitTest(g, 15.0f).index, std::size_t{1});
    CHECK(!HitTest(g, 9.9f).inside);
    CHECK(!HitTest(g, 310.1f).inside);
    CHECK(!HitTest(g, kNaN).inside);

    // The newest bucket is now; the oldest of a 12 hour window is 708 minutes ago.
    CHECK_EQ(HitTest(g, 310.0f).minutesAgo, 0);
    CHECK_EQ(HitTest(g, 10.0f).minutesAgo, 708);

    const ChartHit newest = HitTest(g, 310.0f);
    CHECK_EQ(newest.valueTexts.size(), std::size_t{1});
    CHECK(!newest.valueTexts.empty() && newest.valueTexts[0] == L"Uso 60%");
    CHECK(!newest.gap);
}

// A bucket where every series is a gap reports the gap and no values. A bucket where only some
// series are gaps lists the series with data.
TEST(chart_hit_test_gap_reports_gap_without_values)
{
    ChartInput input = Input(
        ChartKind::Lines, kPlot, 100.0f,
        {Series(L"A", {Value(10), Gap(), Value(30), Value(40), Value(50)}),
         Series(L"B", {Value(5), Gap(), Value(15), Gap(), Value(25)})});
    input.unit = L"%";
    const ChartGeometry g = ComputeChartGeometry(input);

    const ChartHit allGap = HitTest(g, 90.0f);  // bucket 1 spans 60 to 120
    CHECK(allGap.inside);
    CHECK_EQ(allGap.index, std::size_t{1});
    CHECK(allGap.gap);
    CHECK(allGap.valueTexts.empty());

    const ChartHit partial = HitTest(g, 210.0f);  // bucket 3: A has 40, B is a gap
    CHECK(partial.inside);
    CHECK(!partial.gap);
    CHECK_EQ(partial.valueTexts.size(), std::size_t{1});
    CHECK(!partial.valueTexts.empty() && partial.valueTexts[0] == L"A 40%");
}

// Readout values: the decimal separator of the locale, and a space before units that need one.
TEST(chart_hit_test_formats_values_with_separator_and_unit)
{
    ChartInput input = Input(ChartKind::StackedBars, kPlot, 48.0f, {Series(L"App", {Value(14.36f)})});
    input.unit = L" GiB";
    input.decimals = 1;
    input.numbers = vitalis::PortugueseBrazilStyle();
    const ChartGeometry g = ComputeChartGeometry(input);
    const ChartHit hit = HitTest(g, 10.0f);
    CHECK(!hit.valueTexts.empty() && hit.valueTexts[0] == L"App 14,4 GiB");
}

// The readout and the peak label share one formatter: four decimals are shown with three, as the peak shows them.
TEST(chart_hit_test_readout_clamps_decimals_like_the_peak_label)
{
    ChartInput input = Input(ChartKind::StackedBars, kPlot, 48.0f, {Series(L"App", {Value(1.23456f)})});
    input.decimals = 4;
    input.numbers = vitalis::PortugueseBrazilStyle();
    const ChartGeometry g = ComputeChartGeometry(input);
    const ChartHit hit = HitTest(g, 10.0f);
    CHECK(!hit.valueTexts.empty() && hit.valueTexts[0] == L"App 1,235");
    CHECK(vitalis::FormatChartValue(1.23456f, 4, vitalis::PortugueseBrazilStyle(), L"") == L"1,235");
}

// A non-finite average reads as the em dash alone: the unit is not appended to it.
TEST(chart_hit_test_infinite_value_reads_as_a_dash_without_unit)
{
    ChartInput input = Input(ChartKind::StackedBars, kPlot, 48.0f, {Series(L"App", {Value(std::numeric_limits<float>::infinity())})});
    input.unit = L" GiB";
    const ChartGeometry g = ComputeChartGeometry(input);
    const ChartHit hit = HitTest(g, 10.0f);
    CHECK(!hit.valueTexts.empty() && hit.valueTexts[0] == L"App \u2014");  // U+2014, the em dash of a non-finite value
}

// Readout values group the thousands with the locale's separator, as the panel texts do.
TEST(chart_hit_test_groups_thousands_in_values)
{
    ChartInput input = Input(ChartKind::MirroredBars, kPlot, 20000.0f, {Series(L"Rx", {Value(14776.0f)})});
    input.unit = L" KiB/s";
    input.decimals = 0;
    input.numbers = vitalis::PortugueseBrazilStyle();
    const ChartGeometry g = ComputeChartGeometry(input);
    const ChartHit hit = HitTest(g, 10.0f);
    CHECK(!hit.valueTexts.empty() && hit.valueTexts[0] == L"Rx 14.776 KiB/s");
}

// In the bit/s mode the samples are bytes per second and the readout reads each one as bit/s; the unit suffix is not used.
TEST(chart_hit_test_reads_bits_mode_as_bit_per_second)
{
    ChartInput input = Input(ChartKind::MirroredBars, kPlot, 2000000.0f, {Series(L"Rx", {Value(106250.0f)})});
    input.rateUnit = vitalis::ChartRateUnit::Bits;
    input.unit = L" KiB/s";
    input.numbers = vitalis::PortugueseBrazilStyle();
    const ChartGeometry g = ComputeChartGeometry(input);
    const ChartHit hit = HitTest(g, 10.0f);
    CHECK(!hit.valueTexts.empty() && hit.valueTexts[0] == L"Rx 850 kbit/s");
}

// A zero-size plot draws nothing, and hit testing neither divides by zero nor misses its edge.
TEST(chart_zero_size_plot_is_safe)
{
    const ChartRect point{5.0f, 5.0f, 5.0f, 5.0f};
    const ChartGeometry g = ComputeChartGeometry(
        Input(ChartKind::Lines, point, 100.0f, {Series(L"A", {Value(10), Value(20)})}));
    CHECK(g.bars.empty());
    CHECK(g.lines.empty());
    CHECK(HitTest(g, 5.0f).inside);
    CHECK(!HitTest(g, 6.0f).inside);

    const ChartRect flat{0.0f, 10.0f, 300.0f, 10.0f};  // no height
    const ChartGeometry h = ComputeChartGeometry(Input(
        ChartKind::MirroredBars, flat, 100.0f, {Series(L"Up", {Value(10)}), Series(L"Down", {Value(10)})}));
    CHECK(h.bars.empty());
    CHECK(h.lines.empty());
    CHECK(HitTest(h, 150.0f).inside);

    const ChartGeometry none = ComputeChartGeometry(Input(ChartKind::StackedBars, point, 0.0f, {}));
    CHECK(!HitTest(none, 5.0f).inside);
}

// All gaps: no bars and no lines, the axis falls back to 1, every hit is a gap. No series at all is
// safe too.
TEST(chart_all_nan_data_is_safe)
{
    const ChartGeometry g = ComputeChartGeometry(
        Input(ChartKind::StackedBars, kPlot, 0.0f, {Series(L"A", {Gap(), Gap(), Gap()})}));
    CHECK(g.bars.empty());
    CHECK(Near(g.axisMax, 1.0f, 1e-6f));
    const ChartHit hit = HitTest(g, 150.0f);
    CHECK(hit.inside);
    CHECK(hit.gap);
    CHECK(hit.valueTexts.empty());
    CHECK(Near(AutoAxisMax(ChartKind::Lines, AxisUnit::Other, {Series(L"A", {Gap()})}), 1.0f, 1e-6f));

    const ChartGeometry lines = ComputeChartGeometry(Input(ChartKind::Lines, kPlot, 100.0f, {Series(L"A", {Gap(), Gap()})}));
    CHECK(lines.lines.empty());

    const ChartGeometry none = ComputeChartGeometry(Input(ChartKind::Lines, kPlot, 100.0f, {}));
    CHECK(!HitTest(none, 150.0f).inside);
}

// DIPs convert to pixels by dpi / 96. Geometry is computed in DIPs, so a bar that is 4 DIP wide is
// 6 pixels at 144 DPI.
TEST(chart_dpi_scaling_converts_dips_to_pixels)
{
    CHECK(Near(vitalis::DipsToPixels(10.0f, 96.0f), 10.0f, 1e-4f));
    CHECK(Near(vitalis::DipsToPixels(10.0f, 144.0f), 15.0f, 1e-4f));
    CHECK(Near(vitalis::DipsToPixels(10.0f, 192.0f), 20.0f, 1e-4f));

    const ChartRect px = vitalis::RectToPixels(kPlot, 144.0f);
    CHECK(Near(px.left, 0.0f, 1e-4f));
    CHECK(Near(px.right, 450.0f, 1e-3f));
    CHECK(Near(px.bottom, 150.0f, 1e-3f));

    const ChartGeometry g = ComputeChartGeometry(Input(
        ChartKind::StackedBars, kPlot, 100.0f, {Series(L"A", std::vector<ChartSample>(60, Value(50.0f)))}));
    const BarGeometry* bar = FindBar(g, 0, 0);
    CHECK(bar != nullptr);
    if (bar != nullptr) {
        CHECK(Near(vitalis::DipsToPixels(bar->rect.Width(), 144.0f), 6.0f, 1e-3f));
        CHECK(Near(vitalis::DipsToPixels(bar->rect.left, 144.0f), 0.75f, 1e-3f));
    }
}

// Lines are drawn 1.5 DIP wide.
TEST(chart_line_width_is_1_5_dip)
{
    CHECK(Near(vitalis::kLineWidthDip, 1.5f, 1e-6f));
}

// Colors: the series index picks series-a to series-f, unless the series sets its own slot (disk
// read is series-e in the design).
TEST(chart_series_colors_follow_index_unless_set)
{
    const ChartGeometry stacked = ComputeChartGeometry(Input(
        ChartKind::StackedBars, kPlot, 100.0f,
        {Series(L"A", {Value(10)}), Series(L"B", {Value(10)}), Series(L"C", {Value(10)})}));
    CHECK_EQ(SlotOf(FindBar(stacked, 0, 0)), 0);
    CHECK_EQ(SlotOf(FindBar(stacked, 1, 0)), 1);
    CHECK_EQ(SlotOf(FindBar(stacked, 2, 0)), 2);

    const ChartGeometry disk = ComputeChartGeometry(Input(
        ChartKind::MirroredBars, kPlot, 100.0f, {Series(L"Leitura", {Value(10)}, 4), Series(L"Grava\u00e7\u00e3o", {Value(10)})}));
    CHECK_EQ(SlotOf(FindBar(disk, 0, 0)), 4);
    CHECK_EQ(SlotOf(FindBar(disk, 1, 0)), 1);
}
