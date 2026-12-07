#pragma once
// Disk panel (design ModuleDetails, "Disco principal"): the hero is the occupied percentage of the selected disk, the
// subtitle is the free space of all the listed disks (with the reason of the selected disk when it is unavailable), the
// numbers are the read and write rates of the selected disk, and the
// history chart mirrors the read rate above the axis and the write rate below it, from the history of its volume. The
// disk list shows every monitored disk; a click on a row selects that disk, and the hero, the numbers and the chart
// follow it. The disk rows are keyboard focus stops: Tab enters the list at the selected row, Up and Down move between
// rows, Home and End go to the first and last, and Enter and Space select the focused row. The processes are ranked
// by I/O. The layout is ModulePanelContent; this class adds the disk list.

#include "ModulePanelContent.h"

#include "Platform/CoreJson.h"

#include <cstddef>
#include <string>

namespace vitalis {

class DiskPanelContent final : public ModulePanelContent {
public:
    DiskPanelContent();

    void Update(const PanelData& data) override;
    void SetHistory(const HistoryResult& result) override;

protected:
    float ExtraCardHeight() const override;
    void DrawExtraCard(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const panel::TextStyles& styles,
                       const tokens::ThemeColors& theme, const D2D1_RECT_F& card) override;
    bool OnExtraClick(const D2D1_RECT_F& card, float x, float y) override;
    bool SelectRow(std::size_t index) override;
    void AppendAccessibleCards(PanelA11yBuilder& builder, const A11yRect& extraCard, float cardsBottom) const override;
    // The header subtitle: the free space of the listed disks when the core sends it, else the selected disk's note.
    std::wstring SubtitleFor(const PanelData& data, float maxWidth, const TextWidth& measure) const override;

private:
    // Builds the view of the selected disk and the chart series of its volume, from raw_.
    void Refresh();
    void Select(std::size_t index);
    std::size_t SelectedIndex() const;

    PanelData raw_;             // the data as the core sent it
    std::string selectedId_;    // id of the selected disk; the empty id is the system disk, the first one by default
};

}  // namespace vitalis
