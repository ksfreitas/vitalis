#include "ModulePanelContent.h"

#include "PanelGeometry.h"
#include "Platform/ProcessRows.h"
#include "Platform/RangeSelection.h"
#include "StringIds.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace vitalis {
namespace {

// Layout in DIPs (design ModuleDetails). The card padding is panel::kPad (12) and the gap is panel::kGap (8).
constexpr float kCardLeft = panel::kPad;  // card edges: 12 and 328
constexpr float kCardRight = panel::kWidth - panel::kPad;
constexpr float kTextLeft = 2.0f * panel::kPad;  // text inside the cards: 24 and 316
constexpr float kTextRight = panel::kWidth - 2.0f * panel::kPad;
constexpr float kTextWidth = kTextRight - kTextLeft;  // 292: the range selector and the chart
constexpr float kHeroRight = kCardRight;
constexpr float kHeroTop = 12.0f;
constexpr float kTitleTop = 12.0f;
constexpr float kTitleBottom = 30.0f;
constexpr float kSubtitleTop = 30.0f;
constexpr float kChartCardTop = 68.0f;
constexpr float kChartCardBottom = 300.0f;
constexpr float kHistoryTitleTop = 80.0f;
constexpr float kRangeTop = 104.0f;
constexpr float kChartTop = 154.0f;
constexpr float kAxisTop = 254.0f;
constexpr float kAxisBottom = 268.0f;
constexpr float kReadoutTop = 272.0f;
constexpr float kReadoutBottom = 288.0f;
constexpr float kNumbersTop = 308.0f;
constexpr float kNumbersBottomPad = 10.0f;  // numbers card: 12 DIP top padding and 10 DIP bottom padding

// The entry of a list with the given key, or nullptr when there is none.
const PanelText* FindText(const std::vector<PanelText>& entries, const std::string& key)
{
    for (const PanelText& entry : entries) {
        if (entry.key == key) {
            return &entry;
        }
    }
    return nullptr;
}

// The subtitle line: the non-empty texts of the subtitle entries, joined with a middle dot (U+00B7).
std::wstring SubtitleText(const PanelData& data)
{
    std::wstring text;
    for (const PanelText& entry : data.subtitle) {
        const std::wstring part = panel::Utf16(entry.text);
        if (part.empty()) {
            continue;
        }
        if (!text.empty()) {
            text += L" ";
            text += static_cast<wchar_t>(0x00B7);  // middle dot
            text += L" ";
        }
        text += part;
    }
    return text;
}

// The numbers rows in the spec's order. A key the data does not have is skipped.
std::vector<panel::NumberRow> BuildNumberRows(const ModulePanelSpec& spec, const PanelData& data)
{
    std::vector<panel::NumberRow> rows;
    for (const NumberSpec& number : spec.numbers) {
        const PanelText* entry = FindText(data.numbers, number.key);
        if (entry != nullptr) {
            rows.push_back(panel::NumberRow{panel::Text(number.labelId), panel::Utf16(entry->text)});
        }
    }
    return rows;
}

// The first process rows of the data, with their bar lengths.
// The process rows of the card: the ranked processes, then empty rows up to the reserved count (drawn empty).
std::vector<panel::ProcessRowView> BuildProcessViews(const ModulePanelSpec& spec, const PanelData& data)
{
    std::vector<panel::ProcessRowView> views;
    for (const ProcessRow& row : BuildProcessRows(data.processes, spec.percentProcessBars, panel::kProcessRows)) {
        views.push_back(panel::ProcessRowView{panel::Utf16(row.name), panel::Utf16(row.text), row.fraction});
    }
    while (views.size() < panel::ProcessRowsReserved(data.processes.size())) {
        views.emplace_back();
    }
    return views;
}

}  // namespace

ModulePanelContent::ModulePanelContent(ModulePanelSpec spec)
    : spec_(std::move(spec)), range_(spec_.module), chart_(spec_.chart)
{
    range_.Layout(kTextLeft, kRangeTop, kTextWidth);
    chart_.Layout(kTextLeft, kChartTop, kTextWidth);
}

float ModulePanelContent::Measure(float, ID2D1RenderTarget*, IDWriteFactory* dwrite)
{
    if (dwrite != nullptr) {
        dwrite_ = dwrite;
        if (!styles_.Valid()) {
            styles_ = panel::MakeTextStyles(dwrite);
        }
    }
    range_.Layout(kTextLeft, kRangeTop, kTextWidth);
    chart_.Layout(kTextLeft, kChartTop, kTextWidth);
    // The height never shrinks while this content lives (one panel session), so a card that goes away keeps its room.
    maxHeight_ = std::max(maxHeight_, ComputeGeometry().height);
    return maxHeight_;
}

void ModulePanelContent::Draw(ID2D1RenderTarget* rt, const D2D1_RECT_F&, const tokens::ThemeColors& theme)
{
    if (rt == nullptr || dwrite_ == nullptr || !styles_.Valid()) {
        return;
    }
    const Geometry geometry = ComputeGeometry();

    // Keyboard focus: the range buttons have the focus stops 0 .. kRangeCount - 1, the chart has kChartStop.
    const std::size_t focus = range_.Selection().Focus();
    const bool rangeFocused = keyboardFocus_ && focus < kRangeCount;
    const bool chartFocused = keyboardFocus_ && focus == kChartStop;

    // Header: the module name on the left, the hero value on the right and the subtitle under the name.
    std::wstring heroText;
    float heroWidth = 0.0f;
    if (data_) {
        heroText = panel::Utf16(data_->hero.text);
        heroWidth = panel::MeasureLine(dwrite_, styles_.hero.Get(), heroText);
    }
    const float heroLeft = kHeroRight - heroWidth;
    panel::DrawLine(rt, dwrite_, styles_.title.Get(), panel::Text(spec_.titleId),
                    D2D1::RectF(kCardLeft, kTitleTop, heroLeft - panel::kGap, kTitleBottom), theme.kInk);
    if (data_) {
        panel::DrawHero(rt, dwrite_, styles_, theme, heroText, data_->hero.state, kHeroRight, kHeroTop);
        const std::wstring subtitle = SubtitleText(*data_);
        if (!subtitle.empty()) {
            panel::DrawSubtitle(rt, dwrite_, styles_, theme, subtitle, kCardLeft, kSubtitleTop,
                                heroLeft - panel::kGap - kCardLeft);
        }
    }

    // History card: the section title, the range buttons, the chart, the axis labels and the readout.
    panel::DrawCard(rt, D2D1::RectF(kCardLeft, kChartCardTop, kCardRight, geometry.chartCardBottom), theme);
    panel::DrawSectionTitle(rt, dwrite_, styles_, theme, panel::Text(strings::IDS_PANEL_TITLE_HISTORY), kTextLeft,
                            kHistoryTitleTop);
    range_.Draw(rt, dwrite_, styles_, theme, rangeFocused);
    chart_.Draw(rt, dwrite_, styles_, theme, chartFocused);

    const D2D1_RECT_F axisRect = D2D1::RectF(kTextLeft, kAxisTop, kTextRight, kAxisBottom);
    panel::DrawLine(rt, dwrite_, styles_.caption.Get(),
                    panel::Text(panel::RangeSelector::SinceLabelId(range_.Index())), axisRect, theme.kInkMuted,
                    panel::Align::Left);
    panel::DrawLine(rt, dwrite_, styles_.caption.Get(), panel::Text(strings::IDS_PANEL_AXIS_NOW), axisRect,
                    theme.kInkMuted, panel::Align::Right);

    const std::wstring readout = chart_.HasData()
                                     ? panel::Text(strings::IDS_PANEL_PEAK) + L": " + chart_.PeakText()
                                     : panel::Text(strings::IDS_PANEL_HISTORY_EMPTY);
    panel::DrawLine(rt, dwrite_, styles_.readout.Get(), readout,
                    D2D1::RectF(kTextLeft, kReadoutTop, kTextRight, kReadoutBottom), theme.kInk);

    // Numbers card: the numbers the data has, in the spec's order.
    if (data_ && geometry.numberRows > 0) {
        panel::DrawCard(rt,
                        D2D1::RectF(kCardLeft, geometry.numbersTop, kCardRight,
                                    geometry.numbersTop + geometry.numbersHeight),
                        theme);
        panel::DrawNumbersGrid(rt, dwrite_, styles_, theme, BuildNumberRows(spec_, *data_), kTextLeft, kTextRight,
                               geometry.numbersTop + panel::kPad);
    }

    // The layout card of the subclass (the disk list or the day totals), between the numbers and the processes.
    if (geometry.extraHeight > 0.0f) {
        const D2D1_RECT_F card =
            D2D1::RectF(kCardLeft, geometry.extraTop, kCardRight, geometry.extraTop + geometry.extraHeight);
        panel::DrawCard(rt, card, theme);
        DrawExtraCard(rt, dwrite_, styles_, theme, card);
    }

    // A panel without processes has no process card.
    if (!spec_.hasProcesses) {
        return;
    }

    // Process card: the section title and the top processes.
    panel::DrawCard(rt,
                    D2D1::RectF(kCardLeft, geometry.processTop, kCardRight,
                                geometry.processTop + geometry.processHeight),
                    theme);
    panel::DrawSectionTitle(rt, dwrite_, styles_, theme, panel::Text(strings::IDS_PANEL_TITLE_PROCESSES), kTextLeft,
                            geometry.processTop + panel::kPad);
    if (data_) {
        panel::DrawProcessList(rt, dwrite_, styles_, theme, BuildProcessViews(spec_, *data_), kTextLeft, kTextRight,
                               geometry.processTop + panel::kPad + panel::kTitleHeight + panel::kGap);
    }
}

void ModulePanelContent::OnMouseMove(float x, float y)
{
    keyboardFocus_ = false;
    range_.OnMouseMove(x, y);
    chart_.OnMouseMove(x, y);
}

void ModulePanelContent::OnMouseLeave()
{
    range_.OnMouseLeave();
    chart_.OnMouseLeave();
}

void ModulePanelContent::OnMouseDown(float x, float y)
{
    keyboardFocus_ = false;
    range_.OnMouseDown(x, y);
}

void ModulePanelContent::OnClick(float x, float y)
{
    keyboardFocus_ = false;
    const Geometry geometry = ComputeGeometry();
    if (geometry.extraHeight > 0.0f &&
        OnExtraClick(D2D1::RectF(kCardLeft, geometry.extraTop, kCardRight, geometry.extraTop + geometry.extraHeight), x,
                     y)) {
        return;
    }
    const std::size_t before = range_.Index();
    range_.OnClick(x, y);
    range_.OnMouseUp();
    if (range_.Index() != before) {
        historyDirty_ = true;
    }
}

bool ModulePanelContent::OnKey(unsigned int virtualKey)
{
    if (virtualKey == kVkTab) {
        const bool backward = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        range_.Selection().MoveFocus(backward);
        keyboardFocus_ = true;
        return true;
    }

    const std::size_t stop = range_.Selection().Focus();
    if (stop < kRangeCount) {
        keyboardFocus_ = true;
        const std::size_t before = range_.Index();
        const bool handled = range_.OnKey(virtualKey);
        if (range_.Index() != before) {
            historyDirty_ = true;
        }
        return handled;
    }
    if (stop == kChartStop) {
        keyboardFocus_ = true;
        return chart_.OnKey(virtualKey);
    }
    return false;
}

void ModulePanelContent::OnKeyboardFocus(bool focused)
{
    if (!focused) {
        keyboardFocus_ = false;
    }
}

void ModulePanelContent::Update(const PanelData& data)
{
    data_ = data;
}

void ModulePanelContent::SetModule(const std::string&)
{
}

std::optional<PanelHistoryRequest> ModulePanelContent::HistoryDue(std::uint64_t monoMs)
{
    if (!queried_ || historyDirty_ || monoMs - lastQueryMs_ >= kHistoryPeriodMs) {
        queried_ = true;
        historyDirty_ = false;
        lastQueryMs_ = monoMs;
        return PanelHistoryRequest{chart_.SeriesCsv(), range_.Seconds(),
                                   static_cast<std::uint32_t>(panel::ChartView::kBars)};
    }
    return std::nullopt;
}

void ModulePanelContent::SetHistory(const HistoryResult& result)
{
    chart_.SetHistory(result, range_.Seconds());
}

void ModulePanelContent::SetChartSeries(const std::vector<panel::ChartSeriesSpec>& series)
{
    bool same = series.size() == spec_.chart.series.size();
    for (std::size_t i = 0; same && i < series.size(); ++i) {
        same = series[i].key == spec_.chart.series[i].key;
    }
    if (same) {
        return;
    }
    spec_.chart.series = series;
    chart_ = panel::ChartView(spec_.chart);
    chart_.Layout(kTextLeft, kChartTop, kTextWidth);
    historyDirty_ = true;
}

ModulePanelContent::Geometry ModulePanelContent::ComputeGeometry() const
{
    Geometry geometry;
    geometry.chartCardBottom = kChartCardBottom;
    geometry.numbersTop = kNumbersTop;
    if (data_) {
        for (const NumberSpec& number : spec_.numbers) {
            if (FindText(data_->numbers, number.key) != nullptr) {
                ++geometry.numberRows;
            }
        }
    }

    // Numbers card: 12 DIP top padding, one row per number and 10 DIP bottom padding.
    if (geometry.numberRows > 0) {
        geometry.numbersHeight =
            panel::kPad + panel::kNumberRowPitch * static_cast<float>(geometry.numberRows) + kNumbersBottomPad;
    }

    // The cards below the numbers card, or below the chart card when there is no numbers card: first the layout
    // card of the subclass, then the process card. Each card starts a gap below the one above it.
    float bottom = geometry.numberRows > 0 ? geometry.numbersTop + geometry.numbersHeight : geometry.chartCardBottom;
    const float extraHeight = ExtraCardHeight();
    if (extraHeight > 0.0f) {
        geometry.extraTop = bottom + panel::kGap;
        geometry.extraHeight = extraHeight;
        bottom = geometry.extraTop + extraHeight;
    }

    // The process card reserves its rows whatever the data holds, so its height is the same from tick to tick.
    // A panel without processes ends with its last card above.
    if (spec_.hasProcesses) {
        const std::size_t processCount = data_ ? data_->processes.size() : 0;
        geometry.processTop = bottom + panel::kGap;
        geometry.processRows = panel::ProcessRowsReserved(processCount);
        geometry.processHeight = panel::ProcessCardHeight(processCount);
        bottom = geometry.processTop + geometry.processHeight;
    }

    geometry.height = bottom + panel::kPad;
    return geometry;
}

}  // namespace vitalis
