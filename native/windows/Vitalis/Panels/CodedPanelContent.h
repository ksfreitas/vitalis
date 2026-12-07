#pragma once
// Base of the Temperature panel (design ModuleDetails, FR-020). It uses the layout of ModulePanelContent and adds
// one thing: a module that is unavailable shows its reason in place of the chart and the numbers, with the same
// header as the details. The subclasses only configure the layout and add their own rows.
// Threading: every call comes from the UI thread that owns the panel window.

#include "ModulePanelContent.h"

#include <cstdint>
#include <optional>
#include <string>

namespace vitalis {

// UTF-8 of a wide string. Empty for empty or invalid input.
std::string WideToUtf8(const std::wstring& text);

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

protected:
    // Adds the rows the core does not send, on the copy the layout reads.
    virtual void AddEntries(PanelData& data);

    // A subtitle or numbers entry with text (UTF-8).
    static PanelText TextEntry(std::string key, std::string text);

private:
    // True when the module is unavailable (hero state 3): the unavailable view is shown instead of the details.
    bool Unavailable() const;
    // Creates the text styles of the unavailable view once, from the factory of the window.
    void EnsureStyles(IDWriteFactory* dwrite);
    float UnavailableHeight() const;
    void DrawUnavailable(ID2D1RenderTarget* rt, const tokens::ThemeColors& theme);

    unsigned titleId_ = 0;
    PanelData current_;  // the data plus the rows of AddEntries
    panel::TextStyles styles_;
    IDWriteFactory* dwrite_ = nullptr;
};

}  // namespace vitalis
