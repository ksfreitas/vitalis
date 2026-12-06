#include "ChartGeometry.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <utility>

namespace vitalis {
namespace {

// Steps of a rate axis, in units of a power of ten. The last one is 10, so every value finds a step.
constexpr double kNiceSteps[] = {1.0, 2.0, 2.5, 5.0, 10.0};

// Lines take the GPU colors in design order: series-d, series-a, series-c, series-f.
constexpr int kLineSlots[] = {3, 0, 2, 5};

// Largest magnitude FormatNumber scales before rounding, far above any value the readout shows.
constexpr double kMaxScaledMagnitude = 9.0e18;

bool IsGap(const ChartSample& sample)
{
    return std::isnan(sample.avg);
}

// Color slot of a series: an explicit slot wins, then the GPU order for lines, then the index.
int ResolveSlot(const ChartSeries& series, ChartKind kind, std::size_t index)
{
    if (series.colorSlot >= 0) {
        return series.colorSlot;
    }
    if (kind == ChartKind::Lines && index < std::size(kLineSlots)) {
        return kLineSlots[index];
    }
    return static_cast<int>(index % static_cast<std::size_t>(kSeriesSlotCount));
}

std::size_t LongestSeries(const std::vector<ChartSeries>& series)
{
    std::size_t longest = 0;
    for (const ChartSeries& item : series) {
        longest = std::max(longest, item.samples.size());
    }
    return longest;
}

// Left edge of the slot of one bucket.
float SlotLeft(const ChartGeometry& geometry, std::size_t sample)
{
    return geometry.input.plot.left + static_cast<float>(sample) * geometry.slotWidth;
}

// Distance from the slot edge to the bar edge: bars are centered in their slot.
float BarInset(const ChartGeometry& geometry)
{
    return (geometry.slotWidth - geometry.barWidth) / 2.0f;
}

// Number with a fixed count of decimals and the locale separator. Non-finite values read as an em dash.
std::wstring FormatNumber(float value, int decimals, wchar_t separator)
{
    if (!std::isfinite(value)) {
        return L"\u2014";
    }
    const int digits = std::clamp(decimals, 0, 6);
    long long scale = 1;
    for (int i = 0; i < digits; ++i) {
        scale *= 10;
    }
    const double magnitude = static_cast<double>(std::fabs(value)) * static_cast<double>(scale);
    const long long scaled = std::llround(std::min(magnitude, kMaxScaledMagnitude));
    const long long whole = scaled / scale;
    const long long fraction = scaled % scale;

    std::wstring text;
    if (value < 0.0f && scaled != 0) {
        text += L'-';
    }
    text += std::to_wstring(whole);
    if (digits > 0) {
        const std::wstring fractionText = std::to_wstring(fraction);
        text += separator;
        text.append(static_cast<std::size_t>(digits) - fractionText.size(), L'0');
        text += fractionText;
    }
    return text;
}

// Stacked bars: each bucket is a column from the plot bottom. Series stack in index order and the
// stack is cut at the axis maximum. Zero-height segments and gaps have no bar.
void AddStackedBars(ChartGeometry& geometry)
{
    const ChartRect& plot = geometry.input.plot;
    const float height = plot.Height();
    for (std::size_t i = 0; i < geometry.sampleCount; ++i) {
        float stacked = 0.0f;  // stack height so far, in axis units
        for (std::size_t k = 0; k < geometry.input.series.size(); ++k) {
            const ChartSeries& series = geometry.input.series[k];
            if (i >= series.samples.size() || IsGap(series.samples[i])) {
                continue;
            }
            const float before = stacked;
            const float after = std::min(geometry.axisMax, before + std::max(0.0f, series.samples[i].avg));
            stacked = after;
            if (after <= before) {
                continue;
            }
            BarGeometry bar;
            bar.series = k;
            bar.sample = i;
            bar.colorSlot = ResolveSlot(series, geometry.input.kind, k);
            bar.rect.left = SlotLeft(geometry, i) + BarInset(geometry);
            bar.rect.right = bar.rect.left + geometry.barWidth;
            bar.rect.bottom = plot.bottom - before / geometry.axisMax * height;
            bar.rect.top = plot.bottom - after / geometry.axisMax * height;
            geometry.bars.push_back(bar);
        }
    }
}

// Mirrored bars: the first series grows up from the zero line, the second down, both on one scale
// that fills half the plot minus the inset. Further series stack below the second.
void AddMirroredBars(ChartGeometry& geometry)
{
    const ChartRect& plot = geometry.input.plot;
    const float halfHeight = std::max(0.0f, plot.Height() / 2.0f - kMirrorInsetDip);
    const float zeroY = geometry.referenceY;
    for (std::size_t i = 0; i < geometry.sampleCount; ++i) {
        float belowUsed = 0.0f;  // length of the lower stack so far, in DIPs
        for (std::size_t k = 0; k < geometry.input.series.size(); ++k) {
            const ChartSeries& series = geometry.input.series[k];
            if (i >= series.samples.size() || IsGap(series.samples[i])) {
                continue;
            }
            const float value = std::clamp(series.samples[i].avg, 0.0f, geometry.axisMax);
            float length = std::min(value / geometry.axisMax * halfHeight, halfHeight);
            BarGeometry bar;
            bar.series = k;
            bar.sample = i;
            bar.colorSlot = ResolveSlot(series, geometry.input.kind, k);
            bar.rect.left = SlotLeft(geometry, i) + BarInset(geometry);
            bar.rect.right = bar.rect.left + geometry.barWidth;
            if (k == 0) {
                if (length <= 0.0f) {
                    continue;
                }
                bar.rect.top = zeroY - length;
                bar.rect.bottom = zeroY;
            } else {
                length = std::min(length, halfHeight - belowUsed);
                if (length <= 0.0f) {
                    continue;
                }
                bar.rect.top = zeroY + belowUsed;
                bar.rect.bottom = bar.rect.top + length;
                belowUsed += length;
            }
            geometry.bars.push_back(bar);
        }
    }
}

// Lines: one polyline per series, broken into runs at gaps. Points sit at the slot centers.
void AddLines(ChartGeometry& geometry)
{
    const ChartRect& plot = geometry.input.plot;
    const float height = plot.Height();
    for (std::size_t k = 0; k < geometry.input.series.size(); ++k) {
        const ChartSeries& series = geometry.input.series[k];
        const int slot = ResolveSlot(series, geometry.input.kind, k);
        LineGeometry run;
        bool open = false;
        for (std::size_t i = 0; i < geometry.sampleCount; ++i) {
            if (i >= series.samples.size() || IsGap(series.samples[i])) {
                if (open) {
                    geometry.lines.push_back(std::move(run));
                    run = LineGeometry{};
                    open = false;
                }
                continue;
            }
            if (!open) {
                run.series = k;
                run.firstSample = i;
                run.colorSlot = slot;
                open = true;
            }
            const float value = std::clamp(series.samples[i].avg, 0.0f, geometry.axisMax);
            ChartPoint point;
            point.x = SlotLeft(geometry, i) + geometry.slotWidth / 2.0f;
            point.y = plot.bottom - value / geometry.axisMax * height;
            run.points.push_back(point);
        }
        if (open) {
            geometry.lines.push_back(std::move(run));
        }
    }
}

}  // namespace

float NiceCeiling(float value)
{
    if (!(value > 0.0f) || !std::isfinite(value)) {
        return 1.0f;
    }
    const double magnitude = std::pow(10.0, std::floor(std::log10(static_cast<double>(value))));
    const double mantissa = static_cast<double>(value) / magnitude;
    for (const double step : kNiceSteps) {
        // The tolerance keeps 0.2 (mantissa 2.0000000x after rounding) on the 2 step.
        if (mantissa <= step * (1.0 + 1e-6)) {
            return static_cast<float>(step * magnitude);
        }
    }
    return static_cast<float>(10.0 * magnitude);
}

float AutoAxisMax(ChartKind kind, AxisUnit unit, const std::vector<ChartSeries>& series)
{
    if (unit == AxisUnit::Percent) {
        return 100.0f;
    }
    float peak = 0.0f;
    if (kind == ChartKind::StackedBars) {
        const std::size_t count = LongestSeries(series);
        for (std::size_t i = 0; i < count; ++i) {
            float total = 0.0f;
            for (const ChartSeries& item : series) {
                if (i < item.samples.size() && !IsGap(item.samples[i])) {
                    total += item.samples[i].avg;
                }
            }
            peak = std::max(peak, total);
        }
    } else {
        for (const ChartSeries& item : series) {
            for (const ChartSample& sample : item.samples) {
                if (!IsGap(sample)) {
                    peak = std::max(peak, sample.avg);
                }
            }
        }
    }
    return NiceCeiling(peak);
}

ChartGeometry ComputeChartGeometry(const ChartInput& input)
{
    ChartGeometry geometry;
    geometry.input = input;
    geometry.sampleCount = LongestSeries(input.series);
    geometry.axisMax = (input.axisMax > 0.0f && std::isfinite(input.axisMax)) ? input.axisMax : 1.0f;

    const ChartRect& plot = input.plot;
    const float height = plot.Height();
    if (geometry.sampleCount > 0 && plot.Width() > 0.0f) {
        geometry.slotWidth = plot.Width() / static_cast<float>(geometry.sampleCount);
        geometry.barWidth = geometry.slotWidth - std::min(kBarGapDip, 0.2f * geometry.slotWidth);
    }
    if (input.kind != ChartKind::StackedBars) {
        geometry.hasReference = true;
        geometry.referenceY = plot.top + height / 2.0f;
    }

    const bool drawable = geometry.sampleCount > 0 && plot.Width() > 0.0f && height > 0.0f;
    if (!drawable) {
        return geometry;
    }
    switch (input.kind) {
    case ChartKind::StackedBars:
        AddStackedBars(geometry);
        break;
    case ChartKind::MirroredBars:
        AddMirroredBars(geometry);
        break;
    case ChartKind::Lines:
        AddLines(geometry);
        break;
    }
    return geometry;
}

ChartHit HitTest(const ChartGeometry& geometry, float x)
{
    ChartHit hit;
    const ChartRect& plot = geometry.input.plot;
    // The comparisons are false for NaN, so NaN is outside too.
    if (geometry.sampleCount == 0 || !(x >= plot.left && x <= plot.right)) {
        return hit;
    }
    hit.inside = true;

    const std::size_t last = geometry.sampleCount - 1;
    if (geometry.slotWidth > 0.0f) {
        const float slots = std::floor((x - plot.left) / geometry.slotWidth);
        if (slots >= static_cast<float>(last)) {
            hit.index = last;
        } else if (slots > 0.0f) {
            hit.index = static_cast<std::size_t>(slots);
        }
    }

    const double window = std::isfinite(geometry.input.windowMinutes) ? geometry.input.windowMinutes : 0.0;
    const double ago = static_cast<double>(last - hit.index) * window / static_cast<double>(geometry.sampleCount);
    hit.minutesAgo = static_cast<int>(std::lround(ago));

    const ChartInput& input = geometry.input;
    for (const ChartSeries& series : input.series) {
        if (hit.index >= series.samples.size() || IsGap(series.samples[hit.index])) {
            continue;
        }
        const std::wstring value =
            FormatNumber(series.samples[hit.index].avg, input.decimals, input.decimalSeparator) + input.unit;
        hit.valueTexts.push_back(series.name.empty() ? value : series.name + L" " + value);
    }
    hit.gap = hit.valueTexts.empty();
    return hit;
}

float DipsToPixels(float dips, float dpi)
{
    return dips * dpi / kDefaultDpi;
}

ChartRect RectToPixels(const ChartRect& rect, float dpi)
{
    ChartRect pixels;
    pixels.left = DipsToPixels(rect.left, dpi);
    pixels.top = DipsToPixels(rect.top, dpi);
    pixels.right = DipsToPixels(rect.right, dpi);
    pixels.bottom = DipsToPixels(rect.bottom, dpi);
    return pixels;
}

}  // namespace vitalis
