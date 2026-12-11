#pragma once
// Network panel (design ModuleDetails, "Rede"): the hero is the total (download and upload together) when the core sends it,
// else the download rate; the subtitle is the connection (for
// example "Wi-Fi \u00b7 Conectado") and the connected flag, the numbers are the download, the upload, the latency (only
// when the latency reading is enabled) and the link row (the speed of an ethernet link, or the Wi-Fi parts), and the history chart mirrors the received rate above the axis and the sent
// rate below it. The day totals card (received and sent since local midnight) sits between the numbers and the process card,
// which lists the processes that use the network, most first, with the rate received and sent by each (ADR 0009). The card
// is shown only when the core sends the list; without elevation the core sends a reason instead, and no card is drawn.
// Without administrator rights the shell knows the list cannot come, so the card is never shown (SetProcessListPossible).
// The layout is ModulePanelContent; this class adds the day totals card and the process card.

#include "ModulePanelContent.h"

#include "Platform/HistoryResult.h"
#include "Platform/NetProcessCard.h"
#include "Platform/PanelDetailViews.h"

#include <optional>
#include <vector>

namespace vitalis {

class NetworkPanelContent final : public ModulePanelContent {
public:
    NetworkPanelContent();

    void Update(const PanelData& data) override;
    void SetProcessListPossible(bool possible) override;
    void SetHistory(const HistoryResult& result) override;
    // The rows' charts show bit rates when the panel's rates are in bit/s (the unit of the core's rate texts).
    ChartRateUnit RowChartRateUnit() const override;

protected:
    float ExtraCardHeight() const override;
    void DrawExtraCard(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const panel::TextStyles& styles,
                       const tokens::ThemeColors& theme, const D2D1_RECT_F& card) override;
    void AppendAccessibleCards(PanelA11yBuilder& builder, const A11yRect& extraCard, float cardsBottom) const override;
    bool HasProcessCard() const override;
    float ProcessColumnsHeight() const override;
    void DrawProcessRows(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const panel::TextStyles& styles,
                         const tokens::ThemeColors& theme, float blockTop) const override;
    void AppendAccessibleProcessRows(PanelA11yBuilder& builder, float blockTop) const override;

private:
    // The history the chart shows: KiB/s in binary mode, bytes per second in bit mode (FormatBitRate takes bytes).
    HistoryResult ChartHistory(const HistoryResult& raw) const;

    std::optional<DayTotals> totals_;          // the day totals of the last data; absent when the data has none
    bool processCard_ = false;                 // the process card is shown (ShowNetProcessCard)
    bool processListPossible_ = true;          // the core can give the process list; false without administrator rights
    std::vector<NetProcessLine> processLines_;  // the rows of the process card, in the core's order
    std::optional<HistoryResult> history_;     // the last history as the core sent it (bytes per second), kept for a unit change
    bool bitUnit_ = false;                     // the rates are in bit/s (NetworkRatesAreBits of the last data)
};

}  // namespace vitalis
