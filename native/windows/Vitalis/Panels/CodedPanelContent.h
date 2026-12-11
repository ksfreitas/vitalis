#pragma once
// Base of the Temperature panel (design ModuleDetails, FR-020). It uses the layout of ModulePanelContent and adds one
// thing: a module that is unavailable shows its reason in place of the chart and the numbers, with the same header as the
// details. The dynamic cards of the spec that are marked shownWhenUnavailable (the fans and the power, FR-010) are drawn
// below the reason, with their rows and their scroll (ADR 0016). The subclasses only configure the layout and add their
// own rows.
// Threading: every call comes from the UI thread that owns the panel window.

#include "ModulePanelContent.h"
#include "Platform/ScrollModel.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace vitalis {

class CodedPanelContent : public ModulePanelContent {
public:
    explicit CodedPanelContent(ModulePanelSpec spec);

    float Measure(float widthDip, ID2D1RenderTarget* rt, IDWriteFactory* dwrite) override;
    void Draw(ID2D1RenderTarget* rt, const D2D1_RECT_F& rectDip, const tokens::ThemeColors& theme) override;
    void OnMouseDown(float x, float y) override;
    void OnClick(float x, float y) override;
    bool OnKey(unsigned int virtualKey) override;
    void Update(const PanelData& data) override;
    std::optional<PanelHistoryRequest> HistoryDue(std::uint64_t monoMs) override;
    // UI Automation (F-F04): while the module is unavailable only the drawn items are exposed (the header, the reason and the
    // rows of the cards below it), and the actions on the hidden range buttons, rows and chart do nothing.
    PanelA11yBuilder AccessibleModel(float widthDip, float heightDip) const override;
    bool AccessibleSelectRange(std::size_t index) override;
    void AccessibleFocusRange(std::size_t index) override;
    bool AccessibleSelectRow(std::size_t index) override;
    void AccessibleFocusRow(std::size_t index) override;
    void AccessibleFocusChart() override;
    // While the module is unavailable, the scrolling card is the one below the reason; otherwise the details' card.
    bool InnerScroll(InnerScrollInfo* info) const override;
    void SetInnerOffset(float offset) override;

protected:
    // The unavailable view draws its cards below the reason, not at the details' places, so their rows have no chart there.
    bool DynamicRowsInLayout() const override;

private:
    // A dynamic card that the unavailable view shows, with its geometry: its index in the spec's cards, its top and height,
    // the top of its rows and its rows.
    struct UnavailableCard {
        std::size_t index = 0;
        float top = 0.0f;
        float height = 0.0f;
        float rowsTop = 0.0f;
        DynamicRows rows;
    };

    // True when the module is unavailable (hero state 3): the unavailable view is shown instead of the details.
    bool Unavailable() const;
    float UnavailableHeight() const;
    // The cards of the unavailable view: the spec's cards marked shownWhenUnavailable that have rows, one below another under
    // the reason card.
    std::vector<UnavailableCard> UnavailableCards() const;
    void DrawUnavailable(ID2D1RenderTarget* rt, const tokens::ThemeColors& theme);

    unsigned titleId_ = 0;
    PanelData current_;  // the data of the last Update: the unavailable view reads its hero, its reason and its numbers
    std::vector<DynamicCardSpec> dynamicCards_;           // the spec's dynamic cards, in its order
    std::vector<scroll::ScrollState> unavailableScroll_;  // the scroll of each dynamic card in the unavailable view
};

}  // namespace vitalis
