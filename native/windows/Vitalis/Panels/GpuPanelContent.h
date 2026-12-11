#pragma once
// GPU panel (design GpuPanel; FR-003, FR-003a, FR-003b, FR-016, FR-019, US-004): one popup for 1 to 4 GPUs.
// The layout is ModulePanelContent. The usage of each present GPU is one line of the overlapping-lines chart, the
// FPS line is its numbers card, and a table of the GPUs sits between the numbers and the processes. A note under the
// table says why the FPS line is missing while frame rate is on and unavailable. The processes have a badge with
// their GPU, so this class draws their card itself (the base has no badges). The series colors and the rules come
// from Platform/GpuPanelModel.h.
// Threading: every call comes from the UI thread that owns the panel window.

#include "ModulePanelContent.h"
#include "Platform/GpuPanelModel.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace vitalis {

class GpuPanelContent final : public ModulePanelContent {
public:
    GpuPanelContent();

    float Measure(float widthDip, ID2D1RenderTarget* rt, IDWriteFactory* dwrite) override;
    void Draw(ID2D1RenderTarget* rt, const D2D1_RECT_F& rectDip, const tokens::ThemeColors& theme) override;
    void Update(const PanelData& data) override;
    void SetProcessRows(int rows) override;
    std::optional<PanelHistoryRequest> HistoryDue(std::uint64_t monoMs) override;

protected:
    // The table cells that have a history (FR-010): the usage, the video memory, the temperature, the clock, the power and the fan of each GPU.
    void AppendExtraHistoryRows(std::vector<RowHit>& rows, const HistoryRowCounts& before, bool withText,
                                std::optional<std::size_t> onlyId) const override;
    float ExtraCardHeight() const override;
    void DrawExtraCard(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const panel::TextStyles& styles,
                       const tokens::ThemeColors& theme, const D2D1_RECT_F& rect) override;
    void AppendAccessibleCards(PanelA11yBuilder& builder, const A11yRect& extraCard, float) const override;
    // The usage text of the GPU of series index, the same text as its table column.
    std::wstring SeriesLiveText(std::size_t index, const PanelData& data) const override;

private:
    float ProcessCardHeight() const;
    // The top of the process card: one gap below the cards above it. It comes from the base's height, which never shrinks while
    // the panel is open, so the card does not move up when a card above goes away. Draw and the accessible rows both use it.
    float ProcessCardTop() const { return processCardTop_; }
    void DrawProcessCard(ID2D1RenderTarget* rt, const tokens::ThemeColors& theme, float top);
    void DrawGpuTable(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const panel::TextStyles& styles,
                      const tokens::ThemeColors& theme, const D2D1_RECT_F& rect);

    std::optional<PanelData> gpuData_;   // the last details as the core sent them (the GPUs)
    std::vector<unsigned> gpuSlots_;     // GPU slots of the data in the core's order: chart series and table columns
    FpsNote fpsNote_ = FpsNote::None;    // the frame rate note of the last details; None while the frame rate is fine
    std::vector<std::optional<PanelProcess>> gpuRows_;  // the process rows, always ProcessRowCount() of them, in a stable order
    float processCardTop_ = 0.0f;        // the top of the process card, from the last Measure (see ProcessCardTop)
    float maxHeightDip_ = 0.0f;          // the largest height measured since the panel opened (this content's life)
};

}  // namespace vitalis
