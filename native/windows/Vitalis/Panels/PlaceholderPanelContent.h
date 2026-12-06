#pragma once
// Placeholder content of a panel (T088): the module name from the string table and the hero value from
// vt_panel_details. The module layouts (PanelLayouts, T090 to T092) replace it; until then every module
// shows this.

#include "IPanelContent.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "Platform/Strings.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <optional>
#include <string>

namespace vitalis {

class PlaceholderPanelContent final : public IPanelContent {
public:
    PlaceholderPanelContent();

    float Measure(float widthDip, ID2D1RenderTarget* rt, IDWriteFactory* dwrite) override;
    void Draw(ID2D1RenderTarget* rt, const D2D1_RECT_F& rectDip, const tokens::ThemeColors& theme) override;
    void OnMouseMove(float, float) override {}
    void OnMouseLeave() override {}
    void OnClick(float, float) override {}
    bool OnKey(unsigned int) override { return false; }
    void Update(const PanelData& data) override { data_ = data; }
    void SetModule(const std::string& module) override { module_ = module; }

private:
    std::string module_;
    std::optional<PanelData> data_;
    // The factory of the window, recorded by Measure. The window always measures before the first Draw.
    IDWriteFactory* dwrite_ = nullptr;
    LANGID language_;
};

}  // namespace vitalis
