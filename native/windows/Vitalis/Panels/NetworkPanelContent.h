#pragma once
// Network panel (design ModuleDetails, "Rede"): the hero is the download rate, the subtitle is the connection (for
// example "Wi-Fi · Conectado") and the connected flag, the numbers are the download, the upload and the latency (only
// when the latency reading is enabled), and the history chart mirrors the received rate above the axis and the sent
// rate below it. The day totals card (received and sent since local midnight) takes the place of the process list.
// The layout is ModulePanelContent; this class adds the day totals card.

#include "ModulePanelContent.h"

#include "Platform/PanelDetailViews.h"

#include <optional>

namespace vitalis {

class NetworkPanelContent final : public ModulePanelContent {
public:
    NetworkPanelContent();

    void Update(const PanelData& data) override;
    void SetHistory(const HistoryResult& result) override;

protected:
    float ExtraCardHeight() const override;
    void DrawExtraCard(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const panel::TextStyles& styles,
                       const tokens::ThemeColors& theme, const D2D1_RECT_F& card) override;
    void AppendAccessibleCards(PanelA11yBuilder& builder, const A11yRect& extraCard, float cardsBottom) const override;

private:
    std::optional<DayTotals> totals_;  // the day totals of the last data; absent when the data has none
};

}  // namespace vitalis
