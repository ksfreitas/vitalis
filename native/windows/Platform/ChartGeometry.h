#pragma once
// Chart geometry for the panel history charts (FR-018, FR-019, FR-036; architecture Decision 2).
//
// Pure geometry in device-independent pixels (DIPs): no window and no Direct2D, so tests.exe can
// check the rules. ChartRenderer (Vitalis/Panels) paints the result. The rules come from the design
// package (components/ModuleDetails, GpuPanel, HoverDetail):
//   - StackedBars (processor, memory): the first series sits on the bottom, each next one stacks on top.
//   - MirroredBars (disk, network): the first series above the zero line, the second below, one scale.
//   - Lines (GPUs): overlapping lines in the fixed series order d, a, c, f.
//   - A gap is a sample whose average is NaN: it draws no bar and breaks a line.
//   - Percent charts use the fixed axis 0 to 100; other units use NiceCeiling of the peak.
//   - Bucket i is centered in slot i of the plot: slot width = plot width / bucket count.
// Charts never animate, so the system reduced motion setting (SPI_GETCLIENTAREAANIMATION) has
// nothing to switch off.

#include "ChartReadout.h"
#include "NumberFormat.h"

#include <cstddef>
#include <string>
#include <vector>

namespace vitalis {

inline constexpr float kLineWidthDip = 1.5f;    // stroke of a line
inline constexpr float kBarGapDip = 1.0f;       // space between bars, at most a fifth of the slot
inline constexpr float kMirrorInsetDip = 2.0f;  // empty band at the top and bottom of a mirrored chart
inline constexpr float kDefaultDpi = 96.0f;     // DIPs are 1/96 inch
inline constexpr int kSeriesSlotCount = 6;      // series-a .. series-f are slots 0 .. 5

// One bucket of history: average and maximum over the bucket. NaN average = gap (no data, paused).
struct ChartSample {
    float avg = 0.0f;
    float max = 0.0f;
};

enum class ChartKind { StackedBars, MirroredBars, Lines };

// Percent: fixed 0 to 100. Other: NiceCeiling of the peak (see AutoAxisMax).
enum class AxisUnit { Percent, Other };

struct ChartRect {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;

    float Width() const { return right - left; }
    float Height() const { return bottom - top; }
};

struct ChartPoint {
    float x = 0.0f;
    float y = 0.0f;
};

struct ChartSeries {
    std::wstring name;                 // legend and readout, e.g. L"Usuario"
    std::vector<ChartSample> samples;  // oldest first
    int colorSlot = -1;                // series-a .. series-f as 0 .. 5; -1 = by index (Lines: GPU order)
};

struct ChartInput {
    ChartKind kind = ChartKind::Lines;
    ChartRect plot;                    // the track, in DIPs
    float axisMax = 0.0f;              // value at the top of the plot; not above 0 falls back to 1
    std::vector<ChartSeries> series;   // series shorter than the longest one are padded with gaps
    float windowMinutes = 0.0f;        // time covered by the buckets, for the readout
    std::wstring unit;                 // appended to each value, with its space: L"%", L" GiB"
    int decimals = 0;                  // digits after the decimal mark in the readout
    NumberStyle numbers;               // decimal mark and thousands separator of the readout (the user's regional format)
    ChartRateUnit rateUnit = ChartRateUnit::Binary;  // Bits: the values are bytes per second, read as bit/s (unit and decimals unused)
};

// A bar: one series in one bucket, from the value below it to the value above it.
struct BarGeometry {
    std::size_t series = 0;
    std::size_t sample = 0;            // bucket index, 0 is the oldest
    ChartRect rect;
    int colorSlot = 0;
};

// One unbroken run of a line: consecutive buckets without a gap. A lone point is a run of one.
struct LineGeometry {
    std::size_t series = 0;
    std::size_t firstSample = 0;       // bucket index of points[0]
    int colorSlot = 0;
    std::vector<ChartPoint> points;
};

struct ChartGeometry {
    ChartInput input;                  // copy of the request, kept for hit testing and drawing
    std::size_t sampleCount = 0;       // buckets across the plot: the longest series
    float axisMax = 1.0f;              // resolved value axis maximum, always above 0
    float slotWidth = 0.0f;            // plot width / sampleCount, 0 when there is nothing to draw
    float barWidth = 0.0f;
    bool hasReference = false;         // zero line of a mirrored chart, 50% guide of a line chart
    float referenceY = 0.0f;
    std::vector<BarGeometry> bars;     // stacked and mirrored charts
    std::vector<LineGeometry> lines;   // line charts
};

struct ChartHit {
    bool inside = false;                   // x is within the plot and the chart has buckets
    std::size_t index = 0;                 // bucket under x, clamped to the first and last bucket
    bool gap = false;                      // no series has data in this bucket
    int minutesAgo = 0;                    // 0 for the newest bucket
    std::vector<std::wstring> valueTexts;  // one per series with data: name, value and unit
};

// Nice maximum for a rate axis: 1, 2, 2.5, 5 or 10 times a power of ten, the smallest that holds
// value. A value that is not positive, or is NaN, gives 1.
float NiceCeiling(float value);

// Axis maximum from the data. Percent: 100. Other: NiceCeiling of the peak, where the peak is the
// largest stacked total of one bucket (StackedBars), the largest value of either direction
// (MirroredBars), or the largest value of any line (Lines). Gaps are ignored, and a negative value counts as zero (it
// draws no bar); no data gives 1.
float AutoAxisMax(ChartKind kind, AxisUnit unit, const std::vector<ChartSeries>& series);

ChartGeometry ComputeChartGeometry(const ChartInput& input);

// Hit testing, x in DIPs. Outside the plot, inside is false. Inside, the bucket is the one whose
// slot holds x, which is the nearest bar; x on a gap reports the gap and no values.
ChartHit HitTest(const ChartGeometry& geometry, float x);

float DipsToPixels(float dips, float dpi);
ChartRect RectToPixels(const ChartRect& rect, float dpi);

}  // namespace vitalis
