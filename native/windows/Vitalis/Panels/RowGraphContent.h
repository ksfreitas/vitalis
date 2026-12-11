#pragma once
// The content of the floating row chart (spec FR-010 to FR-016): the header with the row name and its value, the history card of
// the row (HistoryCardView), the plan of its values (rowgraph::PlanRowChart) and the stats footer. It owns no
// window, timer or device. RowGraphWindow (Panels/RowGraphWindow.cpp) keeps the window, the DPI, the hover machine and the timer,
// and the offscreen renderer (Host/PanelSnapshot.cpp, --render-row-graph) draws the same content onto a bitmap. Coordinates are
// DIPs from the top-left corner of the chart. Threading: every call comes from the UI thread that owns the chart.

#include "HistoryCardView.h"
#include "PanelCommon.h"
#include "Platform/ChartReadout.h"
#include "Platform/CoreJson.h"
#include "Platform/HistoryResult.h"
#include "Platform/RowGraphStats.h"

#include <d2d1.h>
#include <dwrite.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace vitalis::panel {

// The chart is kChartWidthDip wide in DIPs (the 300 pt window of the macOS row chart). Its outer card has the corner radius of the
// macOS card, kChartCornerRadius.
inline constexpr float kChartWidthDip = 300.0f;
inline constexpr float kChartCornerRadius = 14.0f;

class RowGraphContent {
public:
    // Sets the row name and the value text shown in the header. True when one of them changed.
    bool SetHeader(const std::wstring& title, const std::wstring& valueText);

    // Opens the chart on the history of a row: builds the card, the plan of the row's values and the footer, which keeps its one
    // no-data line until a reply comes. rateUnit is the unit of the row's rates (the panel's RowChartRateUnit). The card starts on
    // the range last picked in a floating chart, else on panelRange, the panel's own range index. Nothing is queried here.
    void Open(const RowHistory& history, ChartRateUnit rateUnit, std::size_t panelRange);
    // Drops the card, the footer and the plan. The header stays.
    void Close();
    // True while a card is open.
    bool HasCard() const { return card_ != nullptr; }

    // Places the card in a chart widthDip DIP wide and returns the height of the whole chart in DIPs: the padding, the header, the
    // card with its footer lines and the bottom padding. The window calls it whenever the footer may have changed.
    float Layout(float widthDip);
    // Paints the chart on rt: the surface, the card with its footer, the header and the 1 DIP border of the window. The caller begins
    // and ends the drawing. The keyboard stays with the panel, so no focus ring is drawn.
    void Draw(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextStyles& styles, const tokens::ThemeColors& theme);

    // The history request of the card due at monoMs (GetTickCount64 clock), or nullopt. See HistoryCardView::HistoryDue.
    std::optional<PanelHistoryRequest> HistoryDue(std::uint64_t monoMs);
    // Applies a reply to the request: the footer takes its figures in the row's unit, and the card takes the values divided by the
    // plan's scale (KiB/s for the binary rates).
    void ApplyReply(const HistoryResult& reply);

    // Pointer events in DIPs. OnMouseMove and OnMouseDown return true when the picture changed.
    bool OnMouseMove(float x, float y);
    void OnMouseLeave();
    bool OnMouseDown(float x, float y);
    // The button went up at (x, y): a range button under the press is selected (HistoryCardView::OnClick).
    void OnMouseUp(float x, float y);
    // Left (-1) or Right (+1) on the focused row: one range step of the card. True when the range changed.
    bool StepRange(int delta);

private:
    // Rebuilds the footer lines from the reply; nullptr gives the no-data lines, as no reply has come.
    void BuildFooter(const HistoryResult* reply);
    // The row name on the left, in the title style, and the value on the right, in the hero style, on one baseline.
    void DrawHeader(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextStyles& styles, const tokens::ThemeColors& theme);
    // True when the card's chart has its legend row. Without a card there is none to lose, so the chart keeps the row, as before.
    bool LegendShown() const { return !card_ || card_->Chart().HasLegend(); }

    std::wstring title_;
    std::wstring valueText_;
    std::unique_ptr<HistoryCardView> card_;
    rowgraph::RowChartPlan plan_;
    int vtUnit_ = 0;
    ChartRateUnit rate_ = ChartRateUnit::Binary;
    std::vector<std::wstring> seriesNames_;
    std::vector<rowgraph::FooterLine> footer_;
    float widthDip_ = kChartWidthDip;
};

}  // namespace vitalis::panel
