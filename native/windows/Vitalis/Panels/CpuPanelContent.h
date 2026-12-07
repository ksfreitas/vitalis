#pragma once
// CPU panel (design ModuleDetails, "Processador"): the header shows the processor name and the clock, a card of rings with
// one ring per logical processor (the efficiency cores first) and the legend of the core groups, the numbers are user and
// system, the chart stacks cpu.user and cpu.system, and the processes are ranked by CPU. The layout is ModulePanelContent;
// this class is its configuration and the cores card (Platform/CpuCoresLayout holds its rules).

#include "ModulePanelContent.h"
#include "Platform/CpuCoresLayout.h"

#include <optional>
#include <string>

namespace vitalis {

class CpuPanelContent final : public ModulePanelContent {
public:
    CpuPanelContent();

    void Update(const PanelData& data) override;

protected:
    float LeadCardHeight() const override;
    void DrawLeadCard(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const panel::TextStyles& styles,
                      const tokens::ThemeColors& theme, const D2D1_RECT_F& rect) override;
    void AppendAccessibleLeadCard(PanelA11yBuilder& builder, const A11yRect& rect) const override;
    std::wstring SubtitleFor(const PanelData& data, float maxWidth, const TextWidth& measure) const override;

private:
    CpuCoresState cores_;
    std::optional<std::string> model_;  // the processor name, kept from the last reading that sent it
};

}  // namespace vitalis
