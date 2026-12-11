#include "HistoryCardView.h"

#include "Platform/RangeSelection.h"
#include "StringIds.h"

#include <cstddef>
#include <utility>

namespace vitalis::panel {
namespace {

// The parts of the card in DIP below its top. The design ModuleDetails puts the history card at 68 DIP and its parts at 80
// (title, kPad below the top), 104 (range buttons), 154 (plot top, the legend kLegendPitch above it), 254 (axis labels) and
// 272 (readout line); the offsets are those positions less 68.
constexpr float kRangeOffset = 36.0f;
constexpr float kPlotOffset = 86.0f;
constexpr float kAxisOffset = 186.0f;
constexpr float kReadoutOffset = 204.0f;

// An untitled card has no section title, so its parts move up by the title band (kRangeOffset) less the top padding: the range
// buttons then start kPad below the top of the card, and the card is shorter by the same amount. A titled card does not move.
float ShiftOf(bool titled)
{
    return titled ? 0.0f : kRangeOffset - kPad;
}

// A chart without a legend has no legend row, so the parts below the range buttons move up by it (ChartView::kLegendPitch).
float LegendShiftOf(bool legend)
{
    return legend ? 0.0f : ChartView::kLegendPitch;
}

}  // namespace

HistoryCardView::HistoryCardView(std::string module, ChartSpec chart, RangeMemory memory, std::size_t initialIndex,
                                 bool titled)
    : range_(memory == RangeMemory::PerModule ? RangeSelector(std::move(module)) : RangeSelector(initialIndex)),
      chartSpec_(std::move(chart)),
      chart_(chartSpec_),
      titled_(titled)
{
}

void HistoryCardView::Layout(float left, float top, float width)
{
    left_ = left;
    top_ = top;
    width_ = width;
    const float shift = ShiftOf(titled_);
    range_.Layout(left, top + kRangeOffset - shift, width);
    chart_.Layout(left, top + kPlotOffset - shift - LegendShiftOf(chart_.HasLegend()), width);
}

float HistoryCardView::FooterHeight(std::size_t lines)
{
    return kReadoutHeight * static_cast<float>(lines);
}

float HistoryCardView::ReadoutOffset(bool titled, bool legend)
{
    return kReadoutOffset - ShiftOf(titled) - LegendShiftOf(legend);
}

void HistoryCardView::Draw(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextStyles& styles,
                           const tokens::ThemeColors& theme, bool keyboardFocus,
                           const std::vector<rowgraph::FooterLine>* footerLines)
{
    if (rt == nullptr || dwrite == nullptr || !styles.Valid()) {
        return;
    }
    const float right = left_ + width_;
    const float shift = ShiftOf(titled_);
    const float legendShift = LegendShiftOf(chart_.HasLegend());
    const float readoutTop = top_ + kReadoutOffset - shift - legendShift;
    std::size_t lines = 1;  // the readout line of the peak or of no data
    if (footerLines != nullptr) {
        lines = footerLines->size();
    }
    const float cardBottom = readoutTop + FooterHeight(lines) + kPad;

    // Keyboard focus: the range buttons have the focus stops 0 .. kRangeCount - 1, the chart has kChartStop.
    const std::size_t focus = range_.Selection().Focus();
    const bool rangeFocused = keyboardFocus && focus < kRangeCount;
    const bool chartFocused = keyboardFocus && focus == kChartStop;

    // The card, the section title, the range buttons and the chart, in this order.
    DrawCard(rt, D2D1::RectF(left_ - kPad, top_, right + kPad, cardBottom), theme);
    if (titled_) {
        DrawSectionTitle(rt, dwrite, styles, theme, Text(strings::IDS_PANEL_TITLE_HISTORY), left_, top_ + kPad);
    }
    range_.Draw(rt, dwrite, styles, theme, rangeFocused);
    chart_.Draw(rt, dwrite, styles, theme, chartFocused);

    // The axis labels: the length of the window on the left, "now" on the right.
    const float axisTop = top_ + kAxisOffset - shift - legendShift;
    const D2D1_RECT_F axisRect = D2D1::RectF(left_, axisTop, right, axisTop + kCaptionHeight);
    DrawLine(rt, dwrite, styles.caption.Get(), Text(RangeSelector::SinceLabelId(range_.Index())), axisRect,
             theme.kInkMuted, Align::Left);
    DrawLine(rt, dwrite, styles.caption.Get(), Text(strings::IDS_PANEL_AXIS_NOW), axisRect, theme.kInkMuted,
             Align::Right);

    if (footerLines == nullptr) {
        const std::wstring readout = chart_.HasData()
                                         ? Text(strings::IDS_PANEL_PEAK) + L": " + chart_.PeakText()
                                         : Text(strings::IDS_PANEL_HISTORY_EMPTY);
        DrawLine(rt, dwrite, styles.readout.Get(), readout,
                 D2D1::RectF(left_, readoutTop, right, readoutTop + kReadoutHeight), theme.kInk);
        return;
    }
    // Each line takes the style of its kind: the peak the readout style of the default line in ink, the minimum and the average
    // the mono caption, and the series name and the no-data line the caption, all in muted ink.
    for (std::size_t i = 0; i < footerLines->size(); ++i) {
        const rowgraph::FooterLine& line = (*footerLines)[i];
        const float lineTop = readoutTop + kReadoutHeight * static_cast<float>(i);
        const D2D1_RECT_F lineRect = D2D1::RectF(left_, lineTop, right, lineTop + kReadoutHeight);
        switch (line.kind) {
        case rowgraph::FooterKind::Peak:
            DrawLine(rt, dwrite, styles.readout.Get(), line.text, lineRect, theme.kInk);
            break;
        case rowgraph::FooterKind::Stats:
            DrawLine(rt, dwrite, styles.captionMono.Get(), line.text, lineRect, theme.kInkMuted);
            break;
        case rowgraph::FooterKind::Name:
        case rowgraph::FooterKind::NoData:
            DrawLine(rt, dwrite, styles.caption.Get(), line.text, lineRect, theme.kInkMuted);
            break;
        }
    }
}

bool HistoryCardView::OnMouseMove(float x, float y)
{
    // Both parts are asked, so both hovers update.
    const bool rangeChanged = range_.OnMouseMove(x, y);
    const bool chartChanged = chart_.OnMouseMove(x, y);
    return rangeChanged || chartChanged;
}

void HistoryCardView::OnMouseLeave()
{
    range_.OnMouseLeave();
    chart_.OnMouseLeave();
}

bool HistoryCardView::OnMouseDown(float x, float y)
{
    return range_.OnMouseDown(x, y);
}

void HistoryCardView::OnMouseUp()
{
    range_.OnMouseUp();
}

void HistoryCardView::OnClick(float x, float y)
{
    const std::size_t before = range_.Index();
    range_.OnClick(x, y);
    range_.OnMouseUp();
    if (range_.Index() != before) {
        historyDirty_ = true;
    }
}

bool HistoryCardView::OnKey(unsigned int virtualKey)
{
    const std::size_t stop = range_.Selection().Focus();
    if (stop < kRangeCount) {
        const std::size_t before = range_.Index();
        const bool handled = range_.OnKey(virtualKey);
        if (range_.Index() != before) {
            historyDirty_ = true;
        }
        return handled;
    }
    if (stop == kChartStop) {
        return chart_.OnKey(virtualKey);
    }
    return false;
}

bool HistoryCardView::SelectRange(std::size_t index)
{
    const bool changed = range_.Select(index);
    if (changed) {
        historyDirty_ = true;
    }
    return changed;
}

std::optional<PanelHistoryRequest> HistoryCardView::HistoryDue(std::uint64_t monoMs)
{
    if (!queried_ || historyDirty_ || monoMs - lastQueryMs_ >= kHistoryPeriodMs) {
        queried_ = true;
        historyDirty_ = false;
        lastQueryMs_ = monoMs;
        return PanelHistoryRequest{chart_.SeriesCsv(), range_.Seconds(),
                                   static_cast<std::uint32_t>(ChartView::kBars)};
    }
    return std::nullopt;
}

void HistoryCardView::SetHistory(const HistoryResult& result)
{
    chart_.SetHistory(result, range_.Seconds());
}

bool HistoryCardView::SetChartSeries(const std::vector<ChartSeriesSpec>& series)
{
    bool same = series.size() == chartSpec_.series.size();
    for (std::size_t i = 0; same && i < series.size(); ++i) {
        same = series[i].key == chartSpec_.series[i].key;
    }
    if (same) {
        return false;
    }
    chartSpec_.series = series;
    chart_ = ChartView(chartSpec_);
    Layout(left_, top_, width_);
    historyDirty_ = true;
    return true;
}

D2D1_RECT_F HistoryCardView::PlotRect() const
{
    const float plotTop = top_ + kPlotOffset - ShiftOf(titled_) - LegendShiftOf(chart_.HasLegend());
    return D2D1::RectF(left_, plotTop, left_ + width_, plotTop + ChartView::kPlotHeight);
}

}  // namespace vitalis::panel
