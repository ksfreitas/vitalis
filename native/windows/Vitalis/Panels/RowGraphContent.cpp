#include "RowGraphContent.h"

#include "StringIds.h"
#include "Platform/NumberFormat.h"
#include "Platform/PanelDetailViews.h"
#include "Platform/RangeSelection.h"
#include "Platform/RowGraphRules.h"
#include "Platform/RowGraphStats.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace vitalis::panel {
namespace {

// The card starts kChartCardTop below the top of the chart: kPad, the header and kGap. HistoryCardView draws its card kPad outside
// the rectangle it is laid out in, so the rectangle starts 2 * kPad in and is 4 * kPad narrower than the chart.
constexpr float kChartCardTop = kPad + kHeroHeight + kGap;

// The distance from the top of the chart to the bottom of the card, with lines footer lines. legend: the card has its legend row,
// which a chart without a legend does not have.
float ChartCardBottomDip(std::size_t lines, bool legend)
{
    return kChartCardTop + HistoryCardView::ReadoutOffset(false, legend) + HistoryCardView::FooterHeight(lines) + kPad;
}

// The height of the whole chart in DIPs: the card and the bottom padding.
float ChartHeightDip(std::size_t lines, bool legend)
{
    return ChartCardBottomDip(lines, legend) + kPad;
}

// The words of the stats lines, from the string table.
rowgraph::StatsTexts StatsWords()
{
    rowgraph::StatsTexts texts;
    texts.peak = Text(strings::IDS_PANEL_PEAK);
    texts.minimum = Text(strings::IDS_PANEL_ROWGRAPH_MIN);
    texts.average = Text(strings::IDS_PANEL_ROWGRAPH_AVG);
    texts.noData = Text(strings::IDS_PANEL_HISTORY_EMPTY);
    return texts;
}

}  // namespace

bool RowGraphContent::SetHeader(const std::wstring& title, const std::wstring& valueText)
{
    bool changed = false;
    if (title_ != title) {
        title_ = title;
        changed = true;
    }
    if (valueText_ != valueText) {
        valueText_ = valueText;
        changed = true;
    }
    return changed;
}

void RowGraphContent::Open(const RowHistory& history, ChartRateUnit rateUnit, std::size_t panelRange)
{
    vtUnit_ = history.unit;
    rate_ = rateUnit;
    seriesNames_.clear();
    std::vector<ChartSeriesSpec> series;
    series.reserve(history.series.size());
    bool hasDownloadUpload = false;
    for (std::size_t i = 0; i < history.series.size(); ++i) {
        const std::optional<int> role = history.series[i].role;
        ChartSeriesSpec spec;
        spec.key = history.series[i].key;
        spec.colorSlot = static_cast<int>(i);
        unsigned nameId = 0;
        if (role) {
            switch (*role) {
            case 1:
                nameId = strings::IDS_PANEL_CPU_CORES_PERFORMANCE;
                spec.colorSlot = 0;
                break;
            case 2:
                nameId = strings::IDS_PANEL_CPU_CORES_EFFICIENCY;
                spec.colorSlot = 1;
                break;
            case 3:
                nameId = strings::IDS_MODULE_NET_DOWN_NAME;
                spec.colorSlot = 0;
                hasDownloadUpload = true;
                break;
            case 4:
                nameId = strings::IDS_MODULE_NET_UP_NAME;
                spec.colorSlot = 1;
                hasDownloadUpload = true;
                break;
            default:
                break;
            }
        }
        // A series without a string id is named with the row title in the chart legend (ChartView::Draw). The stats footer
        // still shows no name for it.
        spec.nameId = nameId;
        if (nameId == 0) {
            spec.nameText = title_;
        }
        seriesNames_.push_back(nameId == 0 ? std::wstring() : Text(nameId));
        series.push_back(std::move(spec));
    }

    plan_ = rowgraph::PlanRowChart(history.unit, history.series.size(), hasDownloadUpload, rate_);
    ChartSpec chart;
    chart.kind = plan_.kind;
    chart.unit = plan_.axis;
    chart.series = std::move(series);
    chart.unitSuffix = plan_.suffix;
    chart.decimals = plan_.decimals;

    // The range starts at the range last picked in a floating chart, or else at the panel's range. The card keeps it itself: the
    // panel's memory is never written from here.
    const std::optional<std::size_t> picked = rowgraph::LastPickedRange();
    const rowgraph::RowGraphRange start(picked ? *picked : panelRange);
    card_ = std::make_unique<HistoryCardView>(std::string(), std::move(chart), RangeMemory::None, start.Current(), false);
    // A pick in a floating chart writes only the shared picked memory, never the panel's per-module memory (RememberPick).
    card_->SetOnSelect([](std::size_t index) { RememberPick(RangeMemoryKind::PickedInChart, std::string(), index); });
    card_->Chart().SetRateUnit(rate_);
    Layout(kChartWidthDip);
    BuildFooter(nullptr);
}

void RowGraphContent::Close()
{
    card_.reset();
    footer_.clear();
    seriesNames_.clear();
    plan_ = rowgraph::RowChartPlan();
}

float RowGraphContent::Layout(float widthDip)
{
    widthDip_ = widthDip;
    if (card_) {
        card_->Layout(2.0f * kPad, kChartCardTop, widthDip - 4.0f * kPad);
    }
    return ChartHeightDip(footer_.size(), LegendShown());
}

void RowGraphContent::Draw(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextStyles& styles,
                           const tokens::ThemeColors& theme)
{
    const float heightDip = ChartHeightDip(footer_.size(), LegendShown());
    const D2D1_COLOR_F surface = ToColor(theme.kSurface);
    rt->Clear(&surface);
    if (card_) {
        // The keyboard stays with the panel, so the chart never draws a focus ring.
        card_->Draw(rt, dwrite, styles, theme, false, &footer_);
        DrawHeader(rt, dwrite, styles, theme);
    }
    // The 1 DIP border lies inside the edge of the window.
    StrokeRect(rt, D2D1::RectF(0.5f, 0.5f, widthDip_ - 0.5f, heightDip - 0.5f), theme.kBorder, kChartCornerRadius, 1.0f);
}

void RowGraphContent::DrawHeader(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextStyles& styles,
                                 const tokens::ThemeColors& theme)
{
    const float left = kPad;
    const float right = widthDip_ - kPad;
    const float valueWidth = MeasureLine(dwrite, styles.hero.Get(), valueText_);
    const float valueLeft = right - valueWidth;
    const float titleTop = kPad + LineBaseline(dwrite, styles.hero.Get()) - LineBaseline(dwrite, styles.title.Get());
    DrawLine(rt, dwrite, styles.title.Get(), title_,
             D2D1::RectF(left, titleTop, std::max(left, valueLeft - kGap), titleTop + kTitleHeight), theme.kInk, Align::Left);
    DrawLine(rt, dwrite, styles.hero.Get(), valueText_, D2D1::RectF(left, kPad, right, kPad + kHeroHeight), theme.kInk,
             Align::Right);
}

void RowGraphContent::BuildFooter(const HistoryResult* reply)
{
    std::vector<rowgraph::SeriesStats> stats(seriesNames_.size());
    for (std::size_t i = 0; i < stats.size(); ++i) {
        stats[i].name = seriesNames_[i];
        if (reply == nullptr) {
            continue;
        }
        if (i < reply->peaks.size()) {
            stats[i].peak = reply->peaks[i];
        }
        if (i < reply->periodMin.size()) {
            stats[i].minimum = reply->periodMin[i];
        }
        if (i < reply->periodAvg.size()) {
            stats[i].average = reply->periodAvg[i];
        }
    }
    footer_ = rowgraph::BuildFooterLines(stats, vtUnit_, vitalis::CurrentNumberStyle(), rate_, StatsWords());
}

std::optional<PanelHistoryRequest> RowGraphContent::HistoryDue(std::uint64_t monoMs)
{
    if (!card_) {
        return std::nullopt;
    }
    return card_->HistoryDue(monoMs);
}

void RowGraphContent::ApplyReply(const HistoryResult& reply)
{
    if (!card_) {
        return;
    }
    BuildFooter(&reply);
    if (plan_.scale == 1.0) {
        card_->SetHistory(reply);
    } else {
        // The chart takes the values divided by the plan's scale (KiB/s for binary rates), scaled in the one copy it needs.
        HistoryResult scaled = reply;
        vitalis::ScaleHistory(scaled, static_cast<float>(1.0 / plan_.scale));
        card_->SetHistory(scaled);
    }
}

bool RowGraphContent::OnMouseMove(float x, float y)
{
    return card_ && card_->OnMouseMove(x, y);
}

void RowGraphContent::OnMouseLeave()
{
    if (card_) {
        card_->OnMouseLeave();
    }
}

bool RowGraphContent::OnMouseDown(float x, float y)
{
    return card_ && card_->OnMouseDown(x, y);
}

void RowGraphContent::OnMouseUp(float x, float y)
{
    if (card_) {
        card_->OnClick(x, y);
    }
}

bool RowGraphContent::StepRange(int delta)
{
    if (!card_) {
        return false;
    }
    rowgraph::RowGraphRange range(card_->Range().Index());
    if (!range.Step(delta)) {
        return false;
    }
    card_->SelectRange(range.Current());
    return true;
}

}  // namespace vitalis::panel
