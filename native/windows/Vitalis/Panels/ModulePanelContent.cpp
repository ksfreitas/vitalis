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
constexpr float kChartCardTop = 68.0f;  // the top of the history card; HistoryCardView places its parts from it
constexpr float kChartCardBottom = 300.0f;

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
    : spec_(std::move(spec)), history_(spec_.module, spec_.chart)
{
    history_.Layout(kTextLeft, kChartCardTop, kTextWidth);
    dynamicScroll_.resize(spec_.dynamicCards.size());
}

float ModulePanelContent::Measure(float, ID2D1RenderTarget*, IDWriteFactory* dwrite)
{
    InvalidateRowSlots();
    if (dwrite != nullptr) {
        dwrite_ = dwrite;
        if (!styles_.Valid()) {
            styles_ = panel::MakeTextStyles(dwrite);
        }
    }
    history_.Layout(kTextLeft, kChartCardTop, kTextWidth);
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
    InvalidateRowSlots();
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

    // History card: the card, its title, the range buttons, the chart, the axis labels and the readout (HistoryCardView).
    history_.Draw(rt, dwrite_, styles_, theme, keyboardFocus_, nullptr);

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
        // The active rows with a history are highlighted under their text (FR-015); nothing is drawn when none is active.
        DrawNumberHistoryRows(rt, theme, geometry.numbersTop);
        panel::DrawNumbersGrid(rt, dwrite_, styles_, theme,
                               BuildNumberRows(spec_.numbers, data_->numbers, panel::Text), kTextLeft, kTextRight,
                               geometry.numbersTop + panel::kPad);
    }

    // The dynamic cards, in the spec's order: a title when the card has one, then the rows of their numbers. The rows past the
    // cap scroll inside the card and are clipped to its rows (ADR 0016). The ids of their rows with a history follow the numbers rows.
    std::size_t dynamicHistoryId = NumbersWithHistory();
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
        // The active rows with a history are highlighted under their text (FR-015), inside the same viewport.
        dynamicHistoryId = DrawDynamicHistoryRows(rt, theme, dynamic, dynamicScroll_[i].offset, dynamicHistoryId);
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
    // A pointer move takes the keyboard focus ring away, so that is a change too. The history card asks both of its parts, so both
    // hovers update.
    const bool hadKeyboardFocus = keyboardFocus_;
    keyboardFocus_ = false;
    const bool historyChanged = history_.OnMouseMove(x, y);
    return hadKeyboardFocus || historyChanged;
}

void ModulePanelContent::OnMouseLeave()
{
    history_.OnMouseLeave();
}

void ModulePanelContent::OnMouseDown(float x, float y)
{
    keyboardFocus_ = false;
    history_.OnMouseDown(x, y);
}

void ModulePanelContent::OnClick(float x, float y)
{
    keyboardFocus_ = false;
    InvalidateRowSlots();  // a click may select a disk or a row, which moves the rows of a list
    const Geometry geometry = ComputeGeometry();
    if (geometry.extraHeight > 0.0f &&
        OnExtraClick(D2D1::RectF(kCardLeft, geometry.extraTop, kCardRight, geometry.extraTop + geometry.extraHeight), x,
                     y)) {
        // The card took the click, so the press on a range button ends here too.
        history_.OnMouseUp();
        return;
    }
    history_.OnClick(x, y);
}

bool ModulePanelContent::OnKey(unsigned int virtualKey)
{
    // A key may reveal a row of a dynamic card, which scrolls it, or select a row of a list: the cached rectangles are stale.
    InvalidateRowSlots();
    if (virtualKey == kVkTab) {
        const bool backward = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        history_.Range().Selection().MoveFocus(backward);
        keyboardFocus_ = true;
        RevealFocusedCardRow();
        return true;
    }

    // The range buttons and the chart are the history card's keys.
    const std::size_t stop = history_.Range().Selection().Focus();
    if (stop < kRangeCount || stop == kChartStop) {
        keyboardFocus_ = true;
        const bool used = history_.OnKey(virtualKey);
        RevealFocusedCardRow();
        return used;
    }
    if (stop == kGroupStop) {
        keyboardFocus_ = true;
        const RangeSelection::KeyOutcome outcome = history_.Range().Selection().OnKey(virtualKey);
        if (outcome.selectRow != kNoRow) {
            SelectRow(outcome.selectRow);
        }
        RevealFocusedCardRow();
        return outcome.handled;
    }
    // A row with a history has the focus: Left and Right step its chart (rangeStep), the other keys are the selection's.
    if (history_.Range().Selection().FocusedHistoryRow() != kNoRow) {
        keyboardFocus_ = true;
        const RangeSelection::KeyOutcome outcome = history_.Range().Selection().OnKey(virtualKey);
        if (outcome.rangeStep != 0) {
            SetChartRangeStep(outcome.rangeStep);
        }
        RevealFocusedCardRow();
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
    InvalidateRowSlots();
    // The rows of each dynamic card follow the data, and its scroll offset stays within them (ADR 0016).
    for (std::size_t i = 0; i < spec_.dynamicCards.size(); ++i) {
        const DynamicCardSpec& card = spec_.dynamicCards[i];
        const DynamicRows rows = DynamicRowsWithSummary(data_->numbers, card.prefix, card.cap, card.summaryRows);
        scroll::SetSizes(dynamicScroll_[i], panel::RowsHeightOf(rows.shown), panel::RowsHeightOf(rows.total));
    }
    // The rows with a history (the numbers rows, the dynamic card rows and the subclass's rows) are the keyboard stops of the history,
    // after the chart, unless the subclass keeps its own focus for them (the disk list).
    std::vector<RowHit> historyRows;
    historyCounts_ = CollectHistoryRows(historyRows, false);
    const std::size_t numbersAndDynamic = historyCounts_.numbers + historyCounts_.dynamic;
    history_.Range().Selection().SetHistoryRows(ExtraHistoryRowsAreFocusStops() ? historyRows.size() : numbersAndDynamic);
}

void ModulePanelContent::SetModule(const std::string&)
{
}

std::optional<PanelHistoryRequest> ModulePanelContent::HistoryDue(std::uint64_t monoMs)
{
    return history_.HistoryDue(monoMs);
}

void ModulePanelContent::SetHistory(const HistoryResult& result)
{
    history_.SetHistory(result);
}

void ModulePanelContent::SetChartSeries(const std::vector<panel::ChartSeriesSpec>& series)
{
    // The card rebuilds its chart, and the history is asked again, only when the series keys change.
    if (history_.SetChartSeries(series)) {
        spec_.chart.series = series;
    }
}

void ModulePanelContent::SetRowGroup(std::size_t rows, std::size_t selectedRow)
{
    history_.Range().Selection().SetRowGroup(rows, selectedRow);
}

std::size_t ModulePanelContent::FocusedRow() const
{
    return keyboardFocus_ ? history_.Range().Selection().FocusedRow() : kNoRow;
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
    const std::size_t focus = history_.Range().Selection().Focus();
    const std::size_t focusedRange = (keyboardFocus_ && focus < kRangeCount) ? focus : kNoFocusedRange;
    const bool chartFocused = keyboardFocus_ && focus == kChartStop;

    // History: the range buttons in order, then the chart with its summary (window length and peak).
    std::vector<std::wstring> labels;
    std::vector<A11yRect> rects;
    for (std::size_t i = 0; i < kRangeCount; ++i) {
        labels.push_back(panel::Text(panel::RangeSelector::LabelId(i)));
        rects.push_back(ToA11yRect(history_.Range().Segment(i)));
    }
    builder.AddRange(labels, history_.Range().Index(), rects, focusedRange);
    // The latest values of the summary are the live texts of the header and the numbers, not the history's last bucket.
    std::vector<std::wstring> liveTexts;
    if (data_) {
        for (std::size_t i = 0; i < spec_.chart.series.size(); ++i) {
            const std::wstring text = SeriesLiveText(i, *data_);
            liveTexts.push_back(HasValueText(text) ? text : std::wstring{});
        }
    }
    builder.AddChart(panel::Text(strings::IDS_PANEL_TITLE_HISTORY), history_.Chart().Summary(liveTexts),
                     ToA11yRect(history_.PlotRect()), chartFocused);

    // The lead card of the subclass (the CPU cores) follows the chart, before the numbers.
    if (geometry.leadHeight > 0.0f) {
        AppendAccessibleLeadCard(builder, A11yRect{kCardLeft, geometry.leadTop, kCardRight,
                                                   geometry.leadTop + geometry.leadHeight});
    }

    // A row with a history is a focus stop of the history, with its chart hint. Its id is the one HistoryRows gives it, and the focused
    // one is the row FocusedHistoryRow names (none while the keyboard is outside the panel).
    const std::wstring historyHint = panel::Text(strings::IDS_PANEL_ROWGRAPH_A11Y_HINT);
    const std::optional<std::size_t> focusedRow = FocusedHistoryRow();

    // Numbers: one text per number the data has, in the spec's order and at the rows of the numbers card. The numbers rows with a
    // history take the first ids, in order.
    if (data_) {
        std::size_t row = 0;
        std::size_t historyId = 0;
        for (const NumberSpec& number : spec_.numbers) {
            const PanelText* entry = FindText(data_->numbers, number.key);
            if (entry == nullptr) {
                continue;
            }
            const float top = geometry.numbersTop + panel::kPad + static_cast<float>(row) * panel::kNumberRowPitch;
            ++row;
            if (entry->history) {
                const std::size_t id = historyId++;
                builder.AddHistoryText(panel::Text(number.labelId), panel::Utf16(entry->text), L"",
                                       A11yRect{kTextLeft, top, kTextRight, top + panel::kReadoutHeight}, historyHint,
                                       focusedRow && *focusedRow == id);
            } else {
                builder.AddText(panel::Text(number.labelId), panel::Utf16(entry->text), L"",
                                A11yRect{kTextLeft, top, kTextRight, top + panel::kReadoutHeight});
            }
        }
    }

    // The dynamic cards: one text per row of each card, at the row's place. A row scrolled out of its card is not exposed,
    // and a row partly in view is exposed with the part in view, as the disk list does (ADR 0016). The title of a card goes in
    // front of each row's name, as the day totals and the GPU table do; an untitled card has no prefix.
    if (data_) {
        // The ids of the dynamic rows with a history follow the numbers rows with a history, card by card (AppendDynamicHistoryRows).
        // A card that the layout does not draw has none.
        std::size_t historyId = NumbersWithHistory();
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
                const bool withHistory =
                    DynamicRowsInLayout() && row < dynamic.rows.entries.size() && dynamic.rows.entries[row].history.has_value();
                // The id is taken before the view check: a row scrolled out of view keeps its place in the order of HistoryRows.
                const std::size_t id = withHistory ? historyId++ : std::size_t{0};
                const float top = viewTop + panel::RowsHeightOf(row) - dynamicScroll_[i].offset;
                const float shownTop = std::max(top, viewTop);
                const float shownBottom = std::min(top + panel::kReadoutHeight, viewBottom);
                if (shownBottom <= shownTop) {
                    continue;
                }
                const A11yRect rect{kTextLeft, shownTop, kTextRight, shownBottom};
                if (withHistory) {
                    builder.AddHistoryText(prefix + rows[row].label, rows[row].value, L"", rect, historyHint,
                                           focusedRow && *focusedRow == id);
                } else {
                    builder.AddText(prefix + rows[row].label, rows[row].value, L"", rect);
                }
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
    return history_.SelectRange(index);
}

void ModulePanelContent::AccessibleFocusRange(std::size_t index)
{
    if (index < kRangeCount) {
        history_.Range().Selection().SetFocus(index);
        keyboardFocus_ = true;
    }
}

bool ModulePanelContent::AccessibleSelectRow(std::size_t index)
{
    InvalidateRowSlots();
    const bool changed = SelectRow(index);
    if (changed) {
        history_.MarkDirty();
    }
    return changed;
}

void ModulePanelContent::AccessibleFocusRow(std::size_t index)
{
    history_.Range().Selection().FocusRow(index);
    keyboardFocus_ = true;
}

void ModulePanelContent::AccessibleFocusChart()
{
    history_.Range().Selection().SetFocus(kChartStop);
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
    InvalidateRowSlots();
}

// The rows with a floating chart (FR-010, FR-015). The numbers rows keep their place in the card: the row i of the card is at
// numbersTop + kPad + i * kNumberRowPitch, as the grid draws it.

std::optional<std::size_t> ModulePanelContent::RowIdAt(float x, float y) const
{
    // The cached rectangles only: no geometry and no text on a pointer move. The cache is rebuilt when the layout changed.
    RefreshRowSlots();
    // A list of the subclass that scrolls inside the panel gives no hit outside its viewport (RowHitArea).
    if (rowHitAreaSet_) {
        const D2D1_RECT_F& area = rowHitArea_;
        if (x < area.left || x >= area.right || y < area.top || y >= area.bottom) {
            return std::nullopt;
        }
    }
    for (const RowSlot& slot : rowSlots_) {
        if (x >= slot.left && x < slot.right && y >= slot.top && y < slot.bottom) {
            return slot.id;
        }
    }
    return std::nullopt;
}

std::vector<RowHit> ModulePanelContent::HistoryRows() const
{
    std::vector<RowHit> rows;
    CollectHistoryRows(rows, true);
    return rows;
}

std::optional<RowHit> ModulePanelContent::HistoryRow(std::size_t id) const
{
    std::vector<RowHit> rows;
    CollectHistoryRows(rows, true, id);
    if (id < rows.size()) {
        return std::move(rows[id]);
    }
    return std::nullopt;
}

void ModulePanelContent::RefreshRowSlots() const
{
    if (!rowSlotsDirty_) {
        return;
    }
    // The rectangles and the ids only: the hit test needs no text and no history.
    std::vector<RowHit> rows;
    CollectHistoryRows(rows, false);
    rowSlots_.clear();
    rowSlots_.reserve(rows.size());
    for (const RowHit& row : rows) {
        rowSlots_.push_back(RowSlot{row.id, row.left, row.top, row.right, row.bottom});
    }
    rowHitAreaSet_ = RowHitArea(&rowHitArea_);
    rowSlotsDirty_ = false;
}

std::optional<std::size_t> ModulePanelContent::FocusedHistoryRow() const
{
    // The focus is on a row only while the keyboard is in the panel, as for the focused row of a list (FocusedRow).
    if (!keyboardFocus_) {
        return std::nullopt;
    }
    const std::size_t row = history_.Range().Selection().FocusedHistoryRow();
    if (row == kNoRow) {
        return std::nullopt;
    }
    return row;
}

void ModulePanelContent::SetHighlightedHistoryRow(std::optional<std::size_t> row)
{
    highlightedRow_ = row;
}

int ModulePanelContent::ConsumeChartRangeStep()
{
    const int step = chartRangeStep_;
    chartRangeStep_ = 0;
    return step;
}

std::size_t ModulePanelContent::HistoryRangeIndex() const
{
    return history_.Range().Index();
}

bool ModulePanelContent::HistoryRowActive(std::size_t id) const
{
    if (highlightedRow_ && *highlightedRow_ == id) {
        return true;
    }
    const std::optional<std::size_t> focused = FocusedHistoryRow();
    return focused && *focused == id;
}

HistoryRowCounts ModulePanelContent::CollectHistoryRows(std::vector<RowHit>& rows, bool withText,
                                                       std::optional<std::size_t> onlyId) const
{
    HistoryRowCounts counts;
    if (!data_) {
        return counts;
    }
    const Geometry geometry = ComputeGeometry();
    const float numbersTop = geometry.numbersTop;
    std::size_t cardRow = 0;
    for (const NumberSpec& number : spec_.numbers) {
        const PanelText* entry = FindText(data_->numbers, number.key);
        if (entry == nullptr) {
            continue;
        }
        const std::size_t row = cardRow++;
        if (!entry->history) {
            continue;  // a row without a history has no chart (FR-010a)
        }
        const D2D1_RECT_F rect = NumberHistoryRect(numbersTop + panel::kPad + static_cast<float>(row) * panel::kNumberRowPitch);
        const std::size_t numberIndex = counts.numbers++;
        RowHit hit;
        hit.id = NumberRowId(numberIndex);
        hit.left = rect.left;
        hit.top = rect.top;
        hit.right = rect.right;
        hit.bottom = rect.bottom;
        if (RowTextWanted(withText, onlyId, hit.id)) {
            hit.title = panel::Text(number.labelId);
            hit.valueText = panel::Utf16(entry->text);
            hit.history = *entry->history;
        }
        rows.push_back(std::move(hit));
    }
    counts.dynamic = AppendDynamicHistoryRows(geometry, counts, rows, withText, onlyId);
    const std::size_t beforeExtra = rows.size();
    AppendExtraHistoryRows(rows, counts, withText, onlyId);
    counts.extra = rows.size() - beforeExtra;
    return counts;
}

std::size_t ModulePanelContent::AppendDynamicHistoryRows(const Geometry& geometry, const HistoryRowCounts& before,
                                                         std::vector<RowHit>& rows, bool withText,
                                                         std::optional<std::size_t> onlyId) const
{
    if (!DynamicRowsInLayout()) {
        return 0;
    }
    std::size_t dynamicCount = 0;
    for (std::size_t i = 0; i < geometry.dynamicCards.size(); ++i) {
        const DynamicCardGeometry& dynamic = geometry.dynamicCards[i];
        if (dynamic.height <= 0.0f) {
            continue;
        }
        const DynamicCardSpec& card = spec_.dynamicCards[i];
        const float viewTop = dynamic.rowsTop;
        const float viewBottom = viewTop + panel::RowsHeightOf(dynamic.rows.shown);
        for (std::size_t row = 0; row < dynamic.rows.entries.size(); ++row) {
            const PanelText& entry = dynamic.rows.entries[row];
            if (!entry.history) {
                continue;  // a row without a history has no chart (FR-010a)
            }
            const float top = viewTop + panel::RowsHeightOf(row) - dynamicScroll_[i].offset;
            D2D1_RECT_F rect = NumberHistoryRect(top);
            rect.top = std::clamp(rect.top, viewTop, viewBottom);
            rect.bottom = std::clamp(rect.bottom, viewTop, viewBottom);
            const std::size_t dynamicIndex = dynamicCount++;
            RowHit hit;
            hit.id = DynamicRowId(before, dynamicIndex);
            hit.left = rect.left;
            hit.top = rect.top;
            hit.right = rect.right;
            hit.bottom = rect.bottom;
            if (RowTextWanted(withText, onlyId, hit.id)) {
                // The label and the value of this row alone, as BuildDynamicCardRows gives them for its entry (no detail needed).
                const std::vector<panel::NumberRow> texts = BuildDynamicCardRows({entry}, card.label, nullptr);
                hit.title = texts[0].label;
                hit.valueText = texts[0].value;
                hit.history = *entry.history;
            }
            rows.push_back(std::move(hit));
        }
    }
    return dynamicCount;
}

void ModulePanelContent::RevealFocusedCardRow()
{
    const std::optional<std::size_t> focused = FocusedHistoryRow();
    if (!focused || !DynamicRowsInLayout()) {
        return;
    }
    // The ids follow AppendDynamicHistoryRows: the numbers rows with a history first, then the rows of each card in order.
    const Geometry geometry = ComputeGeometry();
    std::size_t id = NumbersWithHistory();
    for (std::size_t i = 0; i < geometry.dynamicCards.size(); ++i) {
        const DynamicCardGeometry& dynamic = geometry.dynamicCards[i];
        if (dynamic.height <= 0.0f) {
            continue;
        }
        for (std::size_t row = 0; row < dynamic.rows.entries.size(); ++row) {
            if (!dynamic.rows.entries[row].history) {
                continue;
            }
            if (id++ == *focused) {
                // The text line of the row in the card's own coordinates (the card's rows start at rowsTop, so the row is at its pitch).
                const float top = panel::RowsHeightOf(row);
                scroll::ScrollToRevealed(dynamicScroll_[i], top, top + panel::kReadoutHeight);
                InvalidateRowSlots();  // the card scrolled, so its rows moved
                return;
            }
        }
    }
}

std::size_t ModulePanelContent::NumbersWithHistory() const
{
    std::size_t count = 0;
    if (!data_) {
        return count;
    }
    for (const NumberSpec& number : spec_.numbers) {
        const PanelText* entry = FindText(data_->numbers, number.key);
        if (entry != nullptr && entry->history) {
            ++count;
        }
    }
    return count;
}

std::size_t ModulePanelContent::DrawDynamicHistoryRows(ID2D1RenderTarget* rt, const tokens::ThemeColors& theme,
                                                       const DynamicCardGeometry& dynamic, float scrollOffset,
                                                       std::size_t firstId) const
{
    // Nothing is drawn while no row is active, so a card without an active row keeps its pixels.
    const std::optional<std::size_t> focused = FocusedHistoryRow();
    std::size_t id = firstId;
    for (std::size_t row = 0; row < dynamic.rows.entries.size(); ++row) {
        if (!dynamic.rows.entries[row].history) {
            continue;
        }
        const std::size_t rowId = id++;
        if (!HistoryRowActive(rowId)) {
            continue;
        }
        const float top = dynamic.rowsTop + panel::RowsHeightOf(row) - scrollOffset;
        const D2D1_RECT_F rect = NumberHistoryRect(top);
        DrawHistoryHighlight(rt, theme, rect);
        DrawHistoryIcon(rt, theme, HistoryIconBox(kTextRight + 2.0f, top));
        if (focused && *focused == rowId) {
            panel::DrawFocusRing(rt, rect, theme, panel::kSmallRadius);
        }
    }
    return id;
}

void ModulePanelContent::DrawNumberHistoryRows(ID2D1RenderTarget* rt, const tokens::ThemeColors& theme, float numbersTop) const
{
    // Nothing is drawn while no row is active, so a card without an active row keeps its pixels.
    const std::optional<std::size_t> focused = FocusedHistoryRow();
    if (!data_ || (!highlightedRow_ && !focused)) {
        return;
    }
    std::size_t cardRow = 0;
    std::size_t id = 0;
    for (const NumberSpec& number : spec_.numbers) {
        const PanelText* entry = FindText(data_->numbers, number.key);
        if (entry == nullptr) {
            continue;
        }
        const std::size_t row = cardRow++;
        if (!entry->history) {
            continue;
        }
        const std::size_t rowId = id++;
        if (!HistoryRowActive(rowId)) {
            continue;
        }
        const float top = numbersTop + panel::kPad + static_cast<float>(row) * panel::kNumberRowPitch;
        const D2D1_RECT_F rect = NumberHistoryRect(top);
        DrawHistoryHighlight(rt, theme, rect);
        DrawHistoryIcon(rt, theme, HistoryIconBox(kTextRight + 2.0f, top));
        if (focused && *focused == rowId) {
            panel::DrawFocusRing(rt, rect, theme, panel::kSmallRadius);
        }
    }
}

D2D1_RECT_F ModulePanelContent::NumberHistoryRect(float rowTop)
{
    // The text line of the row, with 4 DIP of room on the left and 2 DIP short of the card's edge on the right. The chart icon sits
    // in the room right of the value (HistoryIconBox, 2 DIP after the value), so no text moves and the icon ends at the rect edge.
    return D2D1::RectF(kTextLeft - 4.0f, rowTop, kCardRight - 2.0f, rowTop + panel::kReadoutHeight);
}

D2D1_RECT_F ModulePanelContent::HistoryIconBox(float left, float top)
{
    // 8 by 8 DIP, centered on the 16 DIP text line at top (its centre is top + 8).
    return D2D1::RectF(left, top + 4.0f, left + 8.0f, top + 12.0f);
}

void ModulePanelContent::DrawHistoryIcon(ID2D1RenderTarget* rt, const tokens::ThemeColors& theme, const D2D1_RECT_F& box)
{
    // The chart icon of macOS (chart.xyaxis.line) in a box of 8 by 8 DIP: an L of two axes along the left and bottom edges,
    // and a polyline that rises and falls across them. Muted ink, drawn with Direct2D only (no font, no image).
    constexpr float kAxisWidth = 1.0f;
    constexpr float kLineWidth = 1.25f;
    constexpr std::size_t kPoints = 4;
    // The polyline as fractions of the box, from its top-left corner: x, then y.
    constexpr float kPolyline[kPoints][2] = {{0.30f, 0.68f}, {0.50f, 0.40f}, {0.66f, 0.58f}, {0.92f, 0.18f}};
    const float left = box.left;
    const float top = box.top;
    const float width = box.right - box.left;
    const float height = box.bottom - box.top;

    const auto brush = panel::MakeBrush(rt, theme.kInkMuted);
    if (!brush) {
        return;
    }
    // The axes, each inset by half a DIP so that the 1 DIP stroke stays inside the box.
    rt->DrawLine(D2D1::Point2F(left + 0.5f, top), D2D1::Point2F(left + 0.5f, box.bottom), brush.Get(), kAxisWidth);
    rt->DrawLine(D2D1::Point2F(left, box.bottom - 0.5f), D2D1::Point2F(box.right, box.bottom - 0.5f), brush.Get(),
                 kAxisWidth);

    // The polyline is one open path, so its joins are round as well as its caps (the cached round stroke style of PanelCommon).
    // The geometry and the sink are COM pointers that release at the end of this function.
    panel::ComPtr<ID2D1Factory> factory;
    rt->GetFactory(factory.ReleaseAndGetAddressOf());
    if (!factory) {
        return;
    }
    panel::ComPtr<ID2D1PathGeometry> path;
    if (FAILED(factory->CreatePathGeometry(path.ReleaseAndGetAddressOf()))) {
        return;
    }
    panel::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(path->Open(sink.ReleaseAndGetAddressOf()))) {
        return;
    }
    sink->BeginFigure(D2D1::Point2F(left + kPolyline[0][0] * width, top + kPolyline[0][1] * height),
                      D2D1_FIGURE_BEGIN_HOLLOW);
    for (std::size_t i = 1; i < kPoints; ++i) {
        sink->AddLine(D2D1::Point2F(left + kPolyline[i][0] * width, top + kPolyline[i][1] * height));
    }
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close())) {
        return;
    }
    rt->DrawGeometry(path.Get(), brush.Get(), kLineWidth, panel::ChartStrokeStyle(rt, false));
}

void ModulePanelContent::DrawHistoryHighlight(ID2D1RenderTarget* rt, const tokens::ThemeColors& theme, const D2D1_RECT_F& rect)
{
    panel::FillRect(rt, rect, theme.kSurfaceSunken, panel::kSmallRadius);
}

}  // namespace vitalis
