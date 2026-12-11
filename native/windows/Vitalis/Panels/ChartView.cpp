#include "ChartView.h"

#include "ChartRenderer.h"
#include "Platform/ChartReadout.h"
#include "Platform/NumberFormat.h"
#include "Platform/PanelA11yModel.h"
#include "Platform/RangeSelection.h"
#include "RangeSelector.h"
#include "StringIds.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace vitalis::panel {
namespace {

constexpr std::size_t kNoCursor = static_cast<std::size_t>(-1);  // same value as the "no cursor" default in the header
constexpr std::uint32_t kDaySeconds = 86400;   // ranges longer than a day show the date in the readout

constexpr float kLegendSwatchInset = 3.0f;     // swatch top below the legend row top: (14 - 8) / 2
constexpr float kLegendSwatchSize = 8.0f;
constexpr float kLegendTextOffset = 12.0f;     // name left edge from the swatch left edge
constexpr float kLegendTextPad = 2.0f;         // extra width after the measured name
constexpr float kLegendItemGap = 12.0f;        // space after each legend name

constexpr float kReadoutOffset = 8.0f;         // gap between the cursor and the readout box
constexpr float kReadoutBoxTop = 4.0f;         // readout box top below the plot top
constexpr float kReadoutBoxPad = 6.0f;         // readout box inner padding, left, right, top and bottom

// Index of seconds in kRangeSeconds, or kDefaultRangeIndex when it is not one of the ranges.
std::size_t RangeIndex(std::uint32_t seconds)
{
    for (std::size_t i = 0; i < kRangeCount; ++i) {
        if (kRangeSeconds[i] == seconds) {
            return i;
        }
    }
    return kDefaultRangeIndex;
}

}  // namespace

ChartView::ChartView(ChartSpec spec)
    : spec_(std::move(spec))
{
}

std::string ChartView::SeriesCsv() const
{
    std::string csv;
    for (std::size_t i = 0; i < spec_.series.size(); ++i) {
        if (i > 0) {
            csv += ',';
        }
        csv += spec_.series[i].key;
    }
    return csv;
}

void ChartView::SetHistory(const HistoryResult& result, std::uint32_t rangeSeconds)
{
    data_ = result;
    hasData_ = true;
    rangeSeconds_ = rangeSeconds;
    cursor_ = kNoCursor;
    Rebuild();
}

void ChartView::SetRateUnit(ChartRateUnit unit)
{
    if (unit == rateUnit_) {
        return;
    }
    rateUnit_ = unit;
    Rebuild();
}

std::wstring ChartView::PeakText() const
{
    if (!hasData_) {
        return L"\u2014";
    }

    bool found = false;
    float peak = 0.0f;
    if (spec_.kind == ChartKind::StackedBars) {
        // The stacked total of each bucket, from the bucket maxima; a bucket without a finite value is skipped.
        for (std::size_t bucket = 0; bucket < data_.bars; ++bucket) {
            float total = 0.0f;
            bool bucketHasValue = false;
            for (std::size_t s = 0; s < spec_.series.size() && s < data_.samples.size(); ++s) {
                const std::vector<ChartSample>& samples = data_.samples[s];
                if (bucket >= samples.size() || !std::isfinite(samples[bucket].max)) {
                    continue;
                }
                total += samples[bucket].max;
                bucketHasValue = true;
            }
            if (bucketHasValue && (!found || total > peak)) {
                peak = total;
                found = true;
            }
        }
    } else {
        for (std::size_t s = 0; s < spec_.series.size() && s < data_.peaks.size(); ++s) {
            const float value = data_.peaks[s];
            if (!std::isfinite(value)) {
                continue;
            }
            if (!found || value > peak) {
                peak = value;
                found = true;
            }
        }
    }

    if (!found) {
        return L"\u2014";
    }
    return FormatRateValue(peak, spec_.decimals, vitalis::CurrentNumberStyle(), spec_.unitSuffix, rateUnit_);
}

void ChartView::Layout(float x, float plotTop, float width)
{
    plotX_ = x;
    plotTop_ = plotTop;
    plotWidth_ = width;
    Rebuild();
}

bool ChartView::HasLegend() const
{
    // A chart without series keeps its legend row. Otherwise the legend is drawn unless no series has a name, an id or a text.
    if (spec_.series.empty()) {
        return true;
    }
    return std::any_of(spec_.series.begin(), spec_.series.end(),
                       [](const ChartSeriesSpec& series) { return series.nameId != 0 || !series.nameText.empty(); });
}

void ChartView::Draw(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextStyles& styles,
                     const tokens::ThemeColors& theme, bool keyboardFocus)
{
    if (rt == nullptr || !styles.captionMono || !styles.caption) {
        return;
    }

    // Legend: a swatch and the name of each series, left to right, above the plot. A chart without a legend draws none.
    if (HasLegend()) {
        const float legendTop = plotTop_ - kLegendPitch;
        float legendX = plotX_;
        for (const ChartSeriesSpec& series : spec_.series) {
            const float swatchTop = legendTop + kLegendSwatchInset;
            FillRect(rt, D2D1::RectF(legendX, swatchTop, legendX + kLegendSwatchSize, swatchTop + kLegendSwatchSize),
                     SeriesColor(theme, series.colorSlot), 2.0f);
            // The string id's text, or the literal nameText when the series has no id.
            const std::wstring name = series.nameId != 0 ? Text(series.nameId) : series.nameText;
            const float nameWidth = MeasureLine(dwrite, styles.caption.Get(), name) + kLegendTextPad;
            const float textLeft = legendX + kLegendTextOffset;
            DrawLine(rt, dwrite, styles.caption.Get(), name,
                     D2D1::RectF(textLeft, legendTop, textLeft + nameWidth, legendTop + kCaptionHeight),
                     theme.kInkMuted);
            legendX = textLeft + nameWidth + kLegendItemGap;
        }
    }

    // The cursor counts only while it points at a bucket of the current geometry.
    const bool hasCursor = cursor_ != kNoCursor && cursor_ < geometry_.sampleCount;
    vitalis::DrawChart(rt, geometry_, theme, hasCursor ? static_cast<int>(cursor_) : -1);

    // Hover readout: the time of the bucket and one line per series with data.
    if (hasData_ && hasCursor) {
        const float anchorX = plotX_ + (static_cast<float>(cursor_) + 0.5f) * geometry_.slotWidth;
        const std::int64_t wallMs = data_.startWallMs + static_cast<std::int64_t>(cursor_) *
                                                            static_cast<std::int64_t>(data_.stepMs);
        const std::wstring clockText = FormatBucketClock(wallMs, LocalUtcOffsetMinutes(), rangeSeconds_ > kDaySeconds,
                                                    DayFirstDates() ? DateOrder::DayFirst : DateOrder::MonthFirst);
        const ChartHit hit = HitTest(geometry_, anchorX);

        float width = MeasureLine(dwrite, styles.caption.Get(), clockText);
        for (const std::wstring& value : hit.valueTexts) {
            width = std::max(width, MeasureLine(dwrite, styles.readout.Get(), value));
        }
        width += 2.0f * kReadoutBoxPad;

        const float valueLines = static_cast<float>(hit.valueTexts.size());
        const float height = kReadoutBoxPad + kCaptionHeight + kReadoutHeight * valueLines + kReadoutBoxPad;

        // Right of the cursor in the left half of the plot, left of it in the right half. The min and max keep the
        // box inside the plot; the max also holds when the box is wider than the plot.
        float left = anchorX < plotX_ + plotWidth_ / 2.0f ? anchorX + kReadoutOffset : anchorX - kReadoutOffset - width;
        left = std::min(left, plotX_ + plotWidth_ - width);
        left = std::max(left, plotX_);
        const float top = plotTop_ + kReadoutBoxTop;

        const D2D1_RECT_F box = D2D1::RectF(left, top, left + width, top + height);
        FillRect(rt, box, theme.kSurfaceRaised, kSmallRadius);
        StrokeRect(rt, box, theme.kBorder, kSmallRadius, 1.0f);
        DrawLine(rt, dwrite, styles.caption.Get(), clockText,
                 D2D1::RectF(left + kReadoutBoxPad, top + kReadoutBoxPad, left + width - kReadoutBoxPad,
                             top + kReadoutBoxPad + kCaptionHeight),
                 theme.kInkMuted);
        for (std::size_t i = 0; i < hit.valueTexts.size(); ++i) {
            const float lineTop = top + kReadoutBoxPad + kCaptionHeight + kReadoutHeight * static_cast<float>(i);
            DrawLine(rt, dwrite, styles.readout.Get(), hit.valueTexts[i],
                     D2D1::RectF(left + kReadoutBoxPad, lineTop, left + width - kReadoutBoxPad, lineTop + kReadoutHeight),
                     theme.kInk);
        }
    }

    if (keyboardFocus) {
        DrawFocusRing(rt, D2D1::RectF(plotX_, plotTop_, plotX_ + plotWidth_, plotTop_ + kPlotHeight), theme,
                      kSmallRadius);
    }
}

bool ChartView::OnMouseMove(float x, float y)
{
    std::size_t newCursor = kNoCursor;
    const bool inPlot = x >= plotX_ && x <= plotX_ + plotWidth_ && y >= plotTop_ && y <= plotTop_ + kPlotHeight;
    if (hasData_ && geometry_.sampleCount > 0 && inPlot) {
        const ChartHit hit = HitTest(geometry_, x);
        if (hit.inside) {
            newCursor = hit.index;
        }
    }
    const bool changed = newCursor != cursor_;
    cursor_ = newCursor;
    return changed;
}

void ChartView::OnMouseLeave()
{
    cursor_ = kNoCursor;
}

bool ChartView::OnKey(unsigned int virtualKey)
{
    if (virtualKey != kVkLeft && virtualKey != kVkRight && virtualKey != kVkHome && virtualKey != kVkEnd) {
        return false;
    }

    const std::size_t n = geometry_.sampleCount;
    if (n == 0) {
        return true;
    }

    if (virtualKey == kVkLeft) {
        cursor_ = cursor_ == kNoCursor ? n - 1 : (cursor_ > 0 ? cursor_ - 1 : std::size_t{0});
    } else if (virtualKey == kVkRight) {
        cursor_ = cursor_ == kNoCursor ? n - 1 : std::min(cursor_ + 1, n - 1);
    } else if (virtualKey == kVkHome) {
        cursor_ = 0;
    } else {
        cursor_ = n - 1;
    }
    return true;
}

std::wstring ChartView::Summary(const std::vector<std::wstring>& liveTexts) const
{
    if (!hasData_) {
        return Text(strings::IDS_PANEL_HISTORY_EMPTY);
    }

    // Latest value of each series: the live text the caller gives (the header or a number), never a history bucket.
    std::vector<LatestValue> latest;
    latest.reserve(spec_.series.size());
    for (std::size_t i = 0; i < spec_.series.size(); ++i) {
        latest.push_back(LatestValue{Text(spec_.series[i].nameId), i < liveTexts.size() ? liveTexts[i] : std::wstring{}});
    }
    // The sentence layout is in Platform/PanelA11yModel.cpp; the words are the string table's.
    ChartSummaryParts parts;
    parts.windowLabel = Text(strings::IDS_PANEL_SUMMARY_WINDOW);
    parts.windowText = Text(RangeSelector::LabelId(RangeIndex(rangeSeconds_)));
    parts.latestLabel = Text(strings::IDS_PANEL_SUMMARY_LATEST);
    parts.latestText = ComposeLatestValues(latest);
    parts.peakLabel = Text(strings::IDS_PANEL_PEAK);
    parts.peakText = PeakText();
    return ComposeChartSummary(parts);
}

void ChartView::Rebuild()
{
    ChartInput input;
    input.kind = spec_.kind;
    input.plot = ChartRect{plotX_, plotTop_, plotX_ + plotWidth_, plotTop_ + kPlotHeight};

    // Series without history stay empty: every bucket is a gap.
    input.series.reserve(spec_.series.size());
    for (std::size_t i = 0; i < spec_.series.size(); ++i) {
        ChartSeries series;
        series.name = Text(spec_.series[i].nameId);
        if (i < data_.samples.size()) {
            series.samples = data_.samples[i];
        }
        series.colorSlot = spec_.series[i].colorSlot;
        input.series.push_back(std::move(series));
    }

    input.axisMax = AutoAxisMax(spec_.kind, spec_.unit, input.series);
    input.windowMinutes = static_cast<float>(rangeSeconds_) / 60.0f;
    input.unit = spec_.unitSuffix;
    input.decimals = spec_.decimals;
    input.numbers = vitalis::CurrentNumberStyle();
    input.rateUnit = rateUnit_;
    geometry_ = ComputeChartGeometry(input);
}

}  // namespace vitalis::panel
