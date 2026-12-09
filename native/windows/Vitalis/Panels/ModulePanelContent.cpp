#include "ModulePanelContent.h"

#include "PanelGeometry.h"
#include "PanelWording.h"
#include "Platform/NumberFormat.h"
#include "Platform/ProcessEmptyText.h"
#include "Platform/RangeSelection.h"
#include "Platform/StateLineText.h"
#include "StringIds.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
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

// A Direct2D rectangle as the DIP rectangle of the accessible model (the same units).
A11yRect ToA11yRect(const D2D1_RECT_F& rect)
{
    return A11yRect{rect.left, rect.top, rect.right, rect.bottom};
}

// The process rows of the card (Platform BuildProcessViews): the spec's bar scale, the ranked processes, then empty rows up
// to the rows the card reserves (rows, the process_rows setting), so the card keeps its height.
std::vector<panel::ProcessRowView> ProcessViewsOf(const ModulePanelSpec& spec, const PanelData& data, std::size_t rows)
{
    return BuildProcessViews(data.processes, spec.percentProcessBars, rows, panel::ProcessRowsReserved(rows));
}

// The words of the state line of a state, from the string table: the state word and the three limit templates.
StateLineWords StateWordsOf(std::uint8_t state)
{
    StateLineWords words;
    words.stateWord = panel::StateWord(state);
    words.alertFrom = panel::Text(strings::IDS_PANEL_STATE_ALERT_FROM);
    words.criticalFrom = panel::Text(strings::IDS_PANEL_STATE_CRITICAL_FROM);
    words.since = panel::Text(strings::IDS_PANEL_STATE_SINCE);
    return words;
}

// The line of an empty process card, from the string table. Empty when the kind has no line.
std::wstring EmptyProcessLine(ProcessEmptyText kind)
{
    const unsigned id = panels::ProcessEmptyWordId(kind);
    return id == 0 ? std::wstring() : panel::Text(id);
}

}  // namespace

ModulePanelContent::ModulePanelContent(ModulePanelSpec spec)
    : spec_(std::move(spec)), range_(spec_.module), chart_(spec_.chart)
{
    range_.Layout(kTextLeft, kRangeTop, kTextWidth);
    chart_.Layout(kTextLeft, kChartTop, kTextWidth);
    dynamicScroll_.resize(spec_.dynamicCards.size());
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

void ModulePanelContent::SetProcessRows(int rows)
{
    const std::size_t clamped = ClampProcessRows(rows);
    if (clamped == processRows_) {
        return;
    }
    processRows_ = clamped;
    // The height is measured again at the new count, so a lower count can shrink the card (Measure keeps the largest).
    maxHeight_ = 0.0f;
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
        const std::wstring subtitle = SubtitleFor(*data_, heroLeft - panel::kGap - kCardLeft, SubtitleMeasure());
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

    // The lead card of the subclass (the CPU cores), between the history chart and the numbers.
    if (geometry.leadHeight > 0.0f) {
        const D2D1_RECT_F card =
            D2D1::RectF(kCardLeft, geometry.leadTop, kCardRight, geometry.leadTop + geometry.leadHeight);
        panel::DrawCard(rt, card, theme);
        DrawLeadCard(rt, dwrite_, styles_, theme, card);
    }

    // Numbers card: the numbers the data has, in the spec's order.
    if (data_ && geometry.numberRows > 0) {
        panel::DrawCard(rt,
                        D2D1::RectF(kCardLeft, geometry.numbersTop, kCardRight,
                                    geometry.numbersTop + geometry.numbersHeight),
                        theme);
        panel::DrawNumbersGrid(rt, dwrite_, styles_, theme,
                               BuildNumberRows(spec_.numbers, data_->numbers, panel::Text), kTextLeft, kTextRight,
                               geometry.numbersTop + panel::kPad);
    }

    // The dynamic cards, in the spec's order: a title when the card has one, then the rows of their numbers. The rows past the
    // cap scroll inside the card and are clipped to its rows (ADR 0016).
    for (std::size_t i = 0; i < geometry.dynamicCards.size(); ++i) {
        const DynamicCardGeometry& dynamic = geometry.dynamicCards[i];
        if (dynamic.height <= 0.0f) {
            continue;
        }
        const DynamicCardSpec& card = spec_.dynamicCards[i];
        panel::DrawCard(rt, D2D1::RectF(kCardLeft, dynamic.top, kCardRight, dynamic.top + dynamic.height), theme);
        if (card.titleId != 0) {
            panel::DrawSectionTitle(rt, dwrite_, styles_, theme, panel::Text(card.titleId), kTextLeft,
                                    dynamic.top + panel::kPad);
        }
        const D2D1_RECT_F viewport = D2D1::RectF(kCardLeft, dynamic.rowsTop, kCardRight,
                                                 dynamic.rowsTop + panel::RowsHeightOf(dynamic.rows.shown));
        rt->PushAxisAlignedClip(viewport, D2D1_ANTIALIAS_MODE_ALIASED);
        panel::DrawNumbersGrid(rt, dwrite_, styles_, theme,
                               BuildDynamicCardRows(dynamic.rows.entries, card.label, card.detail), kTextLeft, kTextRight,
                               dynamic.rowsTop - dynamicScroll_[i].offset);
        rt->PopAxisAlignedClip();
    }

    // The layout card of the subclass (the disk list or the day totals), between the numbers and the processes.
    if (geometry.extraHeight > 0.0f) {
        const D2D1_RECT_F card =
            D2D1::RectF(kCardLeft, geometry.extraTop, kCardRight, geometry.extraTop + geometry.extraHeight);
        panel::DrawCard(rt, card, theme);
        DrawExtraCard(rt, dwrite_, styles_, theme, card);
    }

    // A panel without a process card (the temperature panel, for one) ends with the cards above.
    if (!HasProcessCard()) {
        return;
    }

    // Process card: the section title, then the rows (the top processes, or the line of an empty card).
    panel::DrawCard(rt,
                    D2D1::RectF(kCardLeft, geometry.processTop, kCardRight,
                                geometry.processTop + geometry.processHeight),
                    theme);
    panel::DrawSectionTitle(rt, dwrite_, styles_, theme, panel::Text(strings::IDS_PANEL_TITLE_PROCESSES), kTextLeft,
                            geometry.processTop + panel::kPad);
    if (data_) {
        DrawProcessRows(rt, dwrite_, styles_, theme, geometry.processTop + panel::kPad + panel::kTitleHeight + panel::kGap);
    }
}

void ModulePanelContent::DrawProcessRows(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const panel::TextStyles& styles,
                                         const tokens::ThemeColors& theme, float blockTop) const
{
    if (!data_) {
        return;
    }
    const float rowsTop = blockTop + ProcessColumnsHeight();
    panel::DrawProcessList(rt, dwrite, styles, theme, ProcessViewsOf(spec_, *data_, processRows_), kTextLeft, kTextRight,
                           rowsTop);
    // A list without any process shows its line in the first row, so the card is not blank.
    panel::DrawProcessEmptyLine(rt, dwrite, styles, theme,
                                EmptyProcessLine(ProcessEmptyTextFor(spec_.module, data_->processes.size())), kTextLeft,
                                kTextRight, rowsTop);
}

bool ModulePanelContent::OnMouseMove(float x, float y)
{
    // A pointer move takes the keyboard focus ring away, so that is a change too. Both parts are asked, so both hovers update.
    const bool hadKeyboardFocus = keyboardFocus_;
    keyboardFocus_ = false;
    const bool rangeChanged = range_.OnMouseMove(x, y);
    const bool chartChanged = chart_.OnMouseMove(x, y);
    return hadKeyboardFocus || rangeChanged || chartChanged;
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
        // The card took the click, so the press on a range button ends here too.
        range_.OnMouseUp();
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
    if (stop == kGroupStop) {
        keyboardFocus_ = true;
        const RangeSelection::KeyOutcome outcome = range_.Selection().OnKey(virtualKey);
        if (outcome.selectRow != kNoRow) {
            SelectRow(outcome.selectRow);
        }
        return outcome.handled;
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
    // The rows of each dynamic card follow the data, and its scroll offset stays within them (ADR 0016).
    for (std::size_t i = 0; i < spec_.dynamicCards.size(); ++i) {
        const DynamicCardSpec& card = spec_.dynamicCards[i];
        const DynamicRows rows = DynamicRowsWithSummary(data_->numbers, card.prefix, card.cap, card.summaryRows);
        scroll::SetSizes(dynamicScroll_[i], panel::RowsHeightOf(rows.shown), panel::RowsHeightOf(rows.total));
    }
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

void ModulePanelContent::SetRowGroup(std::size_t rows, std::size_t selectedRow)
{
    range_.Selection().SetRowGroup(rows, selectedRow);
}

std::size_t ModulePanelContent::FocusedRow() const
{
    return keyboardFocus_ ? range_.Selection().FocusedRow() : kNoRow;
}

std::wstring ModulePanelContent::SeriesLiveText(std::size_t index, const PanelData& data) const
{
    if (index >= spec_.chart.series.size()) {
        return {};
    }
    const panel::ChartSeriesSpec& series = spec_.chart.series[index];
    if (series.liveIsHero) {
        // The header has no value while the reading is unavailable: the hero's value is then absent.
        return data.hero.value ? panel::Utf16(data.hero.text) : std::wstring{};
    }
    if (series.liveKey.empty()) {
        return {};
    }
    const PanelText* entry = FindText(data.numbers, series.liveKey);
    return entry != nullptr ? panel::Utf16(entry->text) : std::wstring{};
}

PanelA11yBuilder ModulePanelContent::AccessibleModel(float widthDip, float heightDip) const
{
    PanelA11yBuilder builder(widthDip, heightDip);
    const Geometry geometry = ComputeGeometry();

    // Header: the title, then the hero value and the state word. Before the first data only the title.
    std::wstring hero;
    std::wstring state;
    if (data_) {
        hero = panel::Utf16(data_->hero.text);
        // The whole state line, with its limit: nothing is cut in the accessible name.
        state = StateLineFor(*data_, std::numeric_limits<float>::max(), [](const std::wstring&) { return 0.0f; });
    }
    // The subtitle is part of the header's name, the same text the header shows.
    std::wstring subtitle;
    if (data_) {
        subtitle = SubtitleFor(*data_, SubtitleRoom(), SubtitleMeasure());
    }
    builder.AddHeader(panel::Text(spec_.titleId), hero, state,
                      A11yRect{kCardLeft, kTitleTop, kHeroRight, kSubtitleTop + panel::kCaptionHeight}, subtitle);

    // The keyboard focus stop is marked while the keyboard is in the panel: the range button or the chart that has it (F-F03).
    const std::size_t focus = range_.Selection().Focus();
    const std::size_t focusedRange = (keyboardFocus_ && focus < kRangeCount) ? focus : kNoFocusedRange;
    const bool chartFocused = keyboardFocus_ && focus == kChartStop;

    // History: the range buttons in order, then the chart with its summary (window length and peak).
    std::vector<std::wstring> labels;
    std::vector<A11yRect> rects;
    for (std::size_t i = 0; i < kRangeCount; ++i) {
        labels.push_back(panel::Text(panel::RangeSelector::LabelId(i)));
        rects.push_back(ToA11yRect(range_.Segment(i)));
    }
    builder.AddRange(labels, range_.Index(), rects, focusedRange);
    // The latest values of the summary are the live texts of the header and the numbers, not the history's last bucket.
    std::vector<std::wstring> liveTexts;
    if (data_) {
        for (std::size_t i = 0; i < spec_.chart.series.size(); ++i) {
            const std::wstring text = SeriesLiveText(i, *data_);
            liveTexts.push_back(HasValueText(text) ? text : std::wstring{});
        }
    }
    builder.AddChart(panel::Text(strings::IDS_PANEL_TITLE_HISTORY), chart_.Summary(liveTexts),
                     A11yRect{kTextLeft, kChartTop, kTextRight, kChartTop + panel::ChartView::kPlotHeight}, chartFocused);

    // The lead card of the subclass (the CPU cores) follows the chart, before the numbers.
    if (geometry.leadHeight > 0.0f) {
        AppendAccessibleLeadCard(builder, A11yRect{kCardLeft, geometry.leadTop, kCardRight,
                                                   geometry.leadTop + geometry.leadHeight});
    }

    // Numbers: one text per number the data has, in the spec's order and at the rows of the numbers card.
    if (data_) {
        std::size_t row = 0;
        for (const NumberSpec& number : spec_.numbers) {
            const PanelText* entry = FindText(data_->numbers, number.key);
            if (entry == nullptr) {
                continue;
            }
            const float top = geometry.numbersTop + panel::kPad + static_cast<float>(row) * panel::kNumberRowPitch;
            ++row;
            builder.AddText(panel::Text(number.labelId), panel::Utf16(entry->text), L"",
                            A11yRect{kTextLeft, top, kTextRight, top + panel::kReadoutHeight});
        }
    }

    // The dynamic cards: one text per row of each card, at the row's place. A row scrolled out of its card is not exposed,
    // and a row partly in view is exposed with the part in view, as the disk list does (ADR 0016). The title of a card goes in
    // front of each row's name, as the day totals and the GPU table do; an untitled card has no prefix.
    if (data_) {
        for (std::size_t i = 0; i < geometry.dynamicCards.size(); ++i) {
            const DynamicCardGeometry& dynamic = geometry.dynamicCards[i];
            if (dynamic.height <= 0.0f) {
                continue;
            }
            const DynamicCardSpec& card = spec_.dynamicCards[i];
            const std::wstring prefix = card.titleId != 0 ? panel::Text(card.titleId) + L", " : std::wstring();
            const float viewTop = dynamic.rowsTop;
            const float viewBottom = viewTop + panel::RowsHeightOf(dynamic.rows.shown);
            const std::vector<panel::NumberRow> rows =
                BuildDynamicCardRows(dynamic.rows.entries, card.label, card.detail);
            for (std::size_t row = 0; row < rows.size(); ++row) {
                const float top = viewTop + panel::RowsHeightOf(row) - dynamicScroll_[i].offset;
                const float shownTop = std::max(top, viewTop);
                const float shownBottom = std::min(top + panel::kReadoutHeight, viewBottom);
                if (shownBottom <= shownTop) {
                    continue;
                }
                builder.AddText(prefix + rows[row].label, rows[row].value, L"",
                                A11yRect{kTextLeft, shownTop, kTextRight, shownBottom});
            }
        }
    }

    // The cards that the subclass draws (the disk list, the day totals, the GPU table and processes).
    float cardsBottom = geometry.numberRows > 0 ? geometry.numbersTop + geometry.numbersHeight : geometry.chartCardBottom;
    for (const DynamicCardGeometry& dynamic : geometry.dynamicCards) {
        if (dynamic.height > 0.0f) {
            cardsBottom = dynamic.top + dynamic.height;
        }
    }
    A11yRect extraCard{};
    if (geometry.extraHeight > 0.0f) {
        extraCard = A11yRect{kCardLeft, geometry.extraTop, kCardRight, geometry.extraTop + geometry.extraHeight};
        cardsBottom = geometry.extraTop + geometry.extraHeight;
    }
    AppendAccessibleCards(builder, extraCard, cardsBottom);

    // Processes: the rows of the process card. A row without a process is not exposed (the builder skips it).
    if (HasProcessCard() && data_) {
        AppendAccessibleProcessRows(builder, geometry.processTop + panel::kPad + panel::kTitleHeight + panel::kGap);
    }
    return builder;
}

void ModulePanelContent::AppendAccessibleProcessRows(PanelA11yBuilder& builder, float blockTop) const
{
    if (!data_) {
        return;
    }
    // The rows below the card's column titles, if any (ProcessColumnsHeight).
    const float rowsTop = blockTop + ProcessColumnsHeight();
    std::size_t row = 0;
    for (const panel::ProcessRowView& view : ProcessViewsOf(spec_, *data_, processRows_)) {
        const float top = rowsTop + static_cast<float>(row) * panel::kProcessRowPitch;
        ++row;
        builder.AddText(view.name, view.value, L"", A11yRect{kTextLeft, top, kTextRight, top + panel::kProcessRowPitch});
    }
    // The line of an empty card is exposed as one text in the first row, the same sentence the card shows.
    const std::wstring emptyLine = EmptyProcessLine(ProcessEmptyTextFor(spec_.module, data_->processes.size()));
    if (!emptyLine.empty()) {
        builder.AddText(emptyLine, std::wstring(), std::wstring(),
                        A11yRect{kTextLeft, rowsTop, kTextRight, rowsTop + panel::kProcessRowPitch});
    }
}

bool ModulePanelContent::AccessibleSelectRange(std::size_t index)
{
    const bool changed = range_.Select(index);
    if (changed) {
        historyDirty_ = true;
    }
    return changed;
}

void ModulePanelContent::AccessibleFocusRange(std::size_t index)
{
    if (index < kRangeCount) {
        range_.Selection().SetFocus(index);
        keyboardFocus_ = true;
    }
}

bool ModulePanelContent::AccessibleSelectRow(std::size_t index)
{
    const bool changed = SelectRow(index);
    if (changed) {
        historyDirty_ = true;
    }
    return changed;
}

void ModulePanelContent::AccessibleFocusRow(std::size_t index)
{
    range_.Selection().FocusRow(index);
    keyboardFocus_ = true;
}

void ModulePanelContent::AccessibleFocusChart()
{
    range_.Selection().SetFocus(kChartStop);
    keyboardFocus_ = true;
}

TextWidth ModulePanelContent::SubtitleMeasure() const
{
    return [this](const std::wstring& text) { return panel::MeasureLine(dwrite_, styles_.captionMono.Get(), text); };
}

float ModulePanelContent::SubtitleRoom() const
{
    float heroWidth = 0.0f;
    if (data_) {
        heroWidth = panel::MeasureLine(dwrite_, styles_.hero.Get(), panel::Utf16(data_->hero.text));
    }
    return kHeroRight - heroWidth - panel::kGap - kCardLeft;
}

std::wstring ModulePanelContent::SubtitleFor(const PanelData& data, float, const TextWidth&) const
{
    return SubtitleText(data);
}

std::wstring ModulePanelContent::StateLineFor(const PanelData& data, float maxWidth, const TextWidth& measure) const
{
    // The limits belong to the hero's value: the core sends them only with a value, and without a value the line is the word.
    const bool hasValue = data.hero.value.has_value();
    const std::optional<double> warn = hasValue ? data.hero.warn : std::optional<double>();
    const std::optional<double> crit = hasValue ? data.hero.crit : std::optional<double>();
    return ComposeStateLine(data.hero.state, warn, crit, LimitUnitText(data.hero.unit), CurrentNumberStyle(),
                            StateWordsOf(data.hero.state), maxWidth, measure);
}

ModulePanelContent::Geometry ModulePanelContent::ComputeGeometry() const
{
    Geometry geometry;
    geometry.chartCardBottom = kChartCardBottom;
    float bottom = kChartCardBottom;

    // The lead card of the subclass (the CPU cores) sits between the chart card and the numbers card.
    const float leadHeight = LeadCardHeight();
    if (leadHeight > 0.0f) {
        geometry.leadTop = bottom + panel::kGap;
        geometry.leadHeight = leadHeight;
        bottom = geometry.leadTop + leadHeight;
    }
    geometry.numbersTop = bottom + panel::kGap;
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
            panel::kPad + panel::kNumberRowPitch * static_cast<float>(geometry.numberRows) + panel::kNumbersBottomPad;
        bottom = geometry.numbersTop + geometry.numbersHeight;
    }

    // The dynamic cards, in the spec's order, each a gap below the one above. A card whose prefix matches no number is not
    // shown, but it keeps its place in the list, so the index still names the spec's card.
    for (const DynamicCardSpec& card : spec_.dynamicCards) {
        DynamicCardGeometry dynamic;
        if (data_) {
            dynamic.rows = DynamicRowsWithSummary(data_->numbers, card.prefix, card.cap, card.summaryRows);
        }
        if (dynamic.rows.total > 0) {
            dynamic.top = bottom + panel::kGap;
            dynamic.rowsTop = panel::RowsTopOf(dynamic.top, card.titleId != 0);
            dynamic.height = panel::DynamicCardHeight(dynamic.rows.shown, card.titleId != 0);
            bottom = dynamic.top + dynamic.height;
        }
        geometry.dynamicCards.push_back(std::move(dynamic));
    }

    // The cards below the numbers card, or below the chart card (and its lead card) when there is no numbers card: first
    // the layout card of the subclass, then the process card. Each card starts a gap below the one above it.
    const float extraHeight = ExtraCardHeight();
    if (extraHeight > 0.0f) {
        geometry.extraTop = bottom + panel::kGap;
        geometry.extraHeight = extraHeight;
        bottom = geometry.extraTop + extraHeight;
    }

    // The process card reserves the rows of the setting whatever the data holds, so its height is the same from tick to tick.
    // A panel without a process card ends with its last card above.
    if (HasProcessCard()) {
        geometry.processTop = bottom + panel::kGap;
        geometry.processHeight = panel::ProcessCardHeight(processRows_) + ProcessColumnsHeight();
        bottom = geometry.processTop + geometry.processHeight;
    }

    geometry.height = bottom + panel::kPad;
    return geometry;
}

D2D1_RECT_F ModulePanelContent::ExtraCardRect() const
{
    const Geometry geometry = ComputeGeometry();
    return D2D1::RectF(kCardLeft, geometry.extraTop, kCardRight, geometry.extraTop + geometry.extraHeight);
}

std::optional<std::size_t> ModulePanelContent::ScrollingDynamicCard(const Geometry& geometry) const
{
    for (std::size_t i = 0; i < geometry.dynamicCards.size(); ++i) {
        const DynamicCardGeometry& dynamic = geometry.dynamicCards[i];
        if (dynamic.height > 0.0f && dynamic.rows.scrolls) {
            return i;
        }
    }
    return std::nullopt;
}

bool ModulePanelContent::InnerScroll(InnerScrollInfo* info) const
{
    if (info == nullptr) {
        return false;
    }
    const Geometry geometry = ComputeGeometry();
    const std::optional<std::size_t> index = ScrollingDynamicCard(geometry);
    if (!index) {
        return false;
    }
    // The list is the rows that the card shows at once; the content is every row of the card (ADR 0016).
    const DynamicCardGeometry& dynamic = geometry.dynamicCards[*index];
    info->rect =
        D2D1::RectF(kCardLeft, dynamic.rowsTop, kCardRight, dynamic.rowsTop + panel::RowsHeightOf(dynamic.rows.shown));
    info->contentHeight = panel::RowsHeightOf(dynamic.rows.total);
    info->offset = dynamicScroll_[*index].offset;
    return true;
}

void ModulePanelContent::SetInnerOffset(float offset)
{
    const std::optional<std::size_t> index = ScrollingDynamicCard(ComputeGeometry());
    if (!index) {
        return;
    }
    scroll::ScrollState& state = dynamicScroll_[*index];
    state.offset = offset;
    scroll::Clamp(state);
}

}  // namespace vitalis
