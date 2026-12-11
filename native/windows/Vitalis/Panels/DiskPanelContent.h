#pragma once
// Disk panel (design ModuleDetails, "Disco principal"): the hero is the occupied percentage of the selected disk, the
// subtitle is the free space of all the listed disks (with the reason of the selected disk when it is unavailable), the
// numbers are the read and write rates, the temperature and the health of the selected disk, and the
// history chart mirrors the read rate above the axis and the write rate below it, from the history of its volume. The
// disk list shows three disks at a time in a fixed card; the other disks scroll inside it with the list's own scroll state
// (ADR 0016), and the panel window shows a scroll bar over the list. A click on a row selects that disk, and the hero, the
// numbers and the chart follow it. The disk rows are keyboard focus stops: Tab enters the list at the selected row, Up and
// Down move between rows, Home and End go to the first and last, and Enter and Space select the focused row. The focused
// row is scrolled into the list. The processes are ranked by I/O. The layout is ModulePanelContent; this class adds the
// disk list.

#include "ModulePanelContent.h"

#include "Platform/CoreJson.h"
#include "Platform/ScrollModel.h"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace vitalis {

class DiskPanelContent final : public ModulePanelContent {
public:
    DiskPanelContent();

    void Update(const PanelData& data) override;
    void SetHistory(const HistoryResult& result) override;
    bool OnKey(unsigned int virtualKey) override;
    void AccessibleFocusRow(std::size_t index) override;
    // The disk list scrolls when there are more than three disks (ADR 0016).
    bool InnerScroll(InnerScrollInfo* info) const override;
    void SetInnerOffset(float offset) override;
    // The rows of the list with a history: the rows with the keyboard focus of the list take the chart of their disk (FR-010, FR-013).
    std::optional<std::size_t> FocusedHistoryRow() const override;

protected:
    // The disk rows with a history: the used percentage of each disk, scrolled in the list (a row scrolled out is kept but not hit).
    void AppendExtraHistoryRows(std::vector<RowHit>& rows, const HistoryRowCounts& before, bool withText,
                                std::optional<std::size_t> onlyId) const override;
    // The list's viewport: a row outside it gives no hit (ADR 0016).
    bool RowHitArea(D2D1_RECT_F* area) const override;
    // The disk rows are focused through the disk list, not as history stops.
    bool ExtraHistoryRowsAreFocusStops() const override { return false; }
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
    // Scrolls the list so that row index is wholly in its viewport (the smallest move; ADR 0016).
    void RevealRow(std::size_t index);
    // The id of the chart of the disk at index in the history rows: the used space of a disk that has a history. nullopt otherwise.
    std::optional<std::size_t> DiskHistoryId(std::size_t index) const;

    PanelData raw_;             // the data as the core sent it
    std::string selectedId_;    // id of the selected disk; the empty id is the system disk, the first one by default
    // The scroll of the disk list: the viewport holds three rows, the content every row (Platform/DiskRowsLayout.h).
    scroll::ScrollState scroll_;
};

}  // namespace vitalis
