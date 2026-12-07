#pragma once
// Base of the Temperature panel (design ModuleDetails, FR-020). It uses the layout of ModulePanelContent and adds
// one thing: a module that is unavailable shows its reason in place of the chart and the numbers, with the same
// header as the details. The subclasses only configure the layout and add their own rows.
// Threading: every call comes from the UI thread that owns the panel window.

#include "ModulePanelContent.h"

#include <cstdint>
#include <optional>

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
    // UI Automation (F-F04): while the module is unavailable only the drawn items are exposed (the header and the reason), and
    // the actions on the hidden range buttons, rows and chart do nothing.
    PanelA11yBuilder AccessibleModel(float widthDip, float heightDip) const override;
    bool AccessibleSelectRange(std::size_t index) override;
    void AccessibleFocusRange(std::size_t index) override;
    bool AccessibleSelectRow(std::size_t index) override;
    void AccessibleFocusRow(std::size_t index) override;
    void AccessibleFocusChart() override;

private:
    // True when the module is unavailable (hero state 3): the unavailable view is shown instead of the details.
    bool Unavailable() const;
    float UnavailableHeight() const;
    void DrawUnavailable(ID2D1RenderTarget* rt, const tokens::ThemeColors& theme);

    unsigned titleId_ = 0;
    PanelData current_;  // the data of the last Update: the unavailable view reads its hero and its reason
};

}  // namespace vitalis
