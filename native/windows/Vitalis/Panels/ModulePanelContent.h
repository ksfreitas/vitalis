#pragma once
// Shared layout of the module panels with a hero, a history chart, a numbers list and a process list (design
// ModuleDetails). CPU and Memory are configurations of this class through ModulePanelSpec; other modules add theirs.
// Coordinates are DIPs from the top-left corner of the content rectangle (340 wide).
// Threading: every call comes from the UI thread that owns the panel window.

#include "IPanelContent.h"
#include "PanelCommon.h"
#include "ChartView.h"
#include "HistoryCardView.h"
#include "Platform/CpuSubtitleText.h"
#include "Platform/HistoryRowIds.h"
#include "Platform/PanelRules.h"
#include "Platform/ProcessRows.h"
#include "Platform/ScrollModel.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace vitalis {

// NumberSpec (one number of the numbers card) is in Platform/PanelRules.h.

// One card of dynamic rows (the Temperature panel's zones, fans and power): the numbers whose key starts with prefix, in the
// order of the data, each drawn as a row of a numbers card. The card shows cap rows at once and scrolls the rest (ADR 0016).
// label gives the label of a row from its entry (the shell maps a raw sensor name with Platform/SensorNames.h); when it is
// empty the raw name is the label. The card is drawn only while a number matches its prefix. A card with no titleId has no
// title, and its rows start under its padding (the zones, as on macOS). summaryRows: the power summary numbers (power_total,
// power_system) are rows of the card, in the order of the data. shownWhenUnavailable draws the card below the reason of an
// unavailable module (CodedPanelContent). detail gives the secondary text of a row from its entry; empty: the raw name.
struct DynamicCardSpec {
    unsigned titleId = 0;                                  // card title string id; 0: the card has no title
    std::string prefix;                                    // key prefix of the numbers, e.g. "zone_"
    std::size_t cap = 0;                                   // rows shown at once; more rows scroll
    bool summaryRows = false;                              // the power summary numbers are rows of the card, in the order of the data
    bool shownWhenUnavailable = false;                     // also drawn below the reason of an unavailable module
    std::function<std::wstring(const PanelText&)> label;   // label of a row from its entry; empty: the raw name
    std::function<std::wstring(const PanelText&)> detail;  // secondary text of a row from its entry; empty: the raw name
};

struct ModulePanelSpec {
    std::string module;                  // module code, e.g. "cpu"
    unsigned titleId = 0;                // module name string id, e.g. strings::IDS_MODULE_CPU_NAME
    panel::ChartSpec chart;
    std::vector<NumberSpec> numbers;     // display order; a key missing from the data is skipped
    std::vector<DynamicCardSpec> dynamicCards;  // dynamic cards, after the numbers card in this order; none by default
    bool percentProcessBars = true;      // process bar = value / 100; false = value / largest shown value
    bool hasProcesses = true;            // false: no process card (Temperature and the other modules without one)
};

class ModulePanelContent : public IPanelContent {
public:
    explicit ModulePanelContent(ModulePanelSpec spec);

    float Measure(float widthDip, ID2D1RenderTarget* rt, IDWriteFactory* dwrite) override;
    void Draw(ID2D1RenderTarget* rt, const D2D1_RECT_F& rectDip, const tokens::ThemeColors& theme) override;
    bool OnMouseMove(float x, float y) override;
    void OnMouseLeave() override;
    void OnMouseDown(float x, float y) override;
    void OnClick(float x, float y) override;
    bool OnKey(unsigned int virtualKey) override;
    void OnKeyboardFocus(bool focused) override;
    void Update(const PanelData& data) override;
    void SetModule(const std::string& module) override;
    void SetProcessRows(int rows) override;
    std::optional<PanelHistoryRequest> HistoryDue(std::uint64_t monoMs) override;
    void SetHistory(const HistoryResult& result) override;
    PanelA11yBuilder AccessibleModel(float widthDip, float heightDip) const override;
    bool AccessibleSelectRange(std::size_t index) override;
    void AccessibleFocusRange(std::size_t index) override;
    bool AccessibleSelectRow(std::size_t index) override;
    void AccessibleFocusRow(std::size_t index) override;
    void AccessibleFocusChart() override;
    // The dynamic card whose rows scroll is the content's inner list (ADR 0016): the panel window shows its bar and takes its
    // wheel. Without such a card the content has no inner list.
    bool InnerScroll(InnerScrollInfo* info) const override;
    void SetInnerOffset(float offset) override;
    // The rows with a floating chart (FR-010): the numbers rows that have a history, then the dynamic card rows, then the rows of a
    // subclass (AppendExtraHistoryRows). RowIdAt hit-tests the cached rectangles of the rows and returns the id only, so a pointer move
    // builds no text. HistoryRow builds one row with its texts.
    std::optional<std::size_t> RowIdAt(float x, float y) const override;
    std::vector<RowHit> HistoryRows() const override;
    std::optional<RowHit> HistoryRow(std::size_t id) const override;
    std::optional<std::size_t> FocusedHistoryRow() const override;
    void SetHighlightedHistoryRow(std::optional<std::size_t> row) override;
    int ConsumeChartRangeStep() override;
    std::size_t HistoryRangeIndex() const override;

protected:
    // A layout card with rows of its own, placed between the numbers card and the process card (the disk list, the
    // day totals). Its height is 0 when there is no card. DrawExtraCard paints inside the card rectangle, and
    // OnExtraClick gets a click in the content's coordinates and returns true when it used the click.
    virtual float ExtraCardHeight() const { return 0.0f; }
    virtual void DrawExtraCard(ID2D1RenderTarget*, IDWriteFactory*, const panel::TextStyles&,
                               const tokens::ThemeColors&, const D2D1_RECT_F&)
    {
    }
    virtual bool OnExtraClick(const D2D1_RECT_F&, float, float) { return false; }
    // The rectangle of the layout card (ExtraCardHeight) in content coordinates, from the current data; empty when there is
    // no card. A subclass with a list in the card places its inner region with it.
    D2D1_RECT_F ExtraCardRect() const;
    // The process card. HasProcessCard says whether it is drawn (the spec's hasProcesses by default). ProcessColumnsHeight is
    // the height of a line of column titles between the card's title and its rows (0 by default). DrawProcessRows draws the
    // rows below the card's title, with blockTop the top of that area, and AppendAccessibleProcessRows adds them to the
    // accessible model. The default draws the ranked processes with their bars, or the line of an empty card.
    virtual bool HasProcessCard() const { return spec_.hasProcesses; }
    virtual float ProcessColumnsHeight() const { return 0.0f; }
    virtual void DrawProcessRows(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const panel::TextStyles& styles,
                                 const tokens::ThemeColors& theme, float blockTop) const;
    virtual void AppendAccessibleProcessRows(PanelA11yBuilder& builder, float blockTop) const;
    // A layout card between the history chart and the numbers card (the CPU cores card). Its height is 0 when there is no
    // card. DrawLeadCard paints inside the card rectangle; AppendAccessibleLeadCard adds its items after the chart, in
    // reading order, before the numbers.
    virtual float LeadCardHeight() const { return 0.0f; }
    virtual void DrawLeadCard(ID2D1RenderTarget*, IDWriteFactory*, const panel::TextStyles&, const tokens::ThemeColors&,
                              const D2D1_RECT_F&)
    {
    }
    virtual void AppendAccessibleLeadCard(PanelA11yBuilder&, const A11yRect&) const {}
    // The subtitle line under the title, for the data and the room left of the hero (maxWidth). measure gives the width of
    // a text in the subtitle style, so a subclass can cut its line. The default joins the texts of the subtitle entries.
    virtual std::wstring SubtitleFor(const PanelData& data, float maxWidth, const TextWidth& measure) const;
    // Selects a row of the content's list (the disk list), as a click on it does. True when the selection changed.
    virtual bool SelectRow(std::size_t) { return false; }
    // UI Automation (T094): adds the items of the cards a subclass draws, after the numbers and before the processes, in
    // reading order. extraCard is the layout card of ExtraCardHeight (empty when there is none). cardsBottom is the bottom
    // of the last card above the process card; the process card starts one gap below it.
    virtual void AppendAccessibleCards(PanelA11yBuilder&, const A11yRect&, float) const {}
    // UI Automation (T094): the current text of chart series index, for the chart summary: the hero when the series is the
    // hero's, else the numbers entry named by its liveKey. The same text the header and the numbers show. A subclass with
    // series of its own (the GPU usage) overrides it. Empty when the data has none.
    virtual std::wstring SeriesLiveText(std::size_t index, const PanelData& data) const;

    // Replaces the series of the chart (the disk chart follows the selected disk). The history is asked again only
    // when the series keys change; the old history is dropped at the change.
    void SetChartSeries(const std::vector<panel::ChartSeriesSpec>& series);

    // Sets the rows of the list below the chart: rows is their number (0 for none) and selectedRow the row a Tab entry
    // lands on.
    void SetRowGroup(std::size_t rows, std::size_t selectedRow);
    // The focused row of the list while the keyboard is on it; kNoRow otherwise.
    std::size_t FocusedRow() const;
    // The rows of the process card: the process_rows setting (kDefaultProcessRows until SetProcessRows gives another).
    std::size_t ProcessRowCount() const { return processRows_; }

    // The text styles and the DirectWrite factory that Measure took for this content. A subclass that draws its own text uses
    // them, so it creates no second set (the styles exist once Measure has run with a factory).
    const panel::TextStyles& Styles() const { return styles_; }
    IDWriteFactory* Factory() const { return dwrite_; }

    // The history chart of the panel. A subclass sets its unit mode here (ChartView::SetRateUnit) and gives the history
    // through SetHistory, which the subclass may call with values scaled for that unit.
    panel::ChartView& HistoryChart() { return history_.Chart(); }

    // The rows with a history that a subclass draws beyond the numbers card and the dynamic cards (the GPU table, the disk list). They
    // follow those rows in the list: each takes the id ExtraRowId gives it from before (the counts of the rows that come first, which
    // rows already holds on entry) and its index among the extra rows. Its rectangle is in content DIP (the body's scroll not
    // subtracted) and, when RowTextWanted says so, its title, value and history.
    virtual void AppendExtraHistoryRows(std::vector<RowHit>& rows, const HistoryRowCounts& before, bool withText,
                                        std::optional<std::size_t> onlyId) const
    {
        (void)rows;
        (void)before;
        (void)withText;
        (void)onlyId;
    }
    // The area of the content in which the rows take the pointer, for a list of the subclass that scrolls inside the panel (the disk
    // list): a row outside it gives no hit. Returns false, and leaves the area unset, when the rows have no such area (the default).
    // It is read when the row rectangles are rebuilt, so it follows InvalidateRowSlots.
    virtual bool RowHitArea(D2D1_RECT_F*) const { return false; }
    // True when the row with id takes its texts: withText, and either no row is singled out or the row is onlyId (the one row of
    // HistoryRow). The rectangles are always built.
    static bool RowTextWanted(bool withText, std::optional<std::size_t> onlyId, std::size_t id)
    {
        return withText && (!onlyId || *onlyId == id);
    }
    // Marks the cached rectangles of the rows (RowIdAt) as stale. A subclass calls it when it moves a list of its own (its scroll).
    void InvalidateRowSlots() { rowSlotsDirty_ = true; }
    // True when those rows are keyboard focus stops of the history (RangeSelection); false when the subclass keeps its own focus for them.
    virtual bool ExtraHistoryRowsAreFocusStops() const { return true; }
    // True when the dynamic cards are drawn in the layout of ComputeGeometry now, so that their rows can take the pointer and the focus.
    // A subclass that draws its cards elsewhere says no (CodedPanelContent, while the module is unavailable).
    virtual bool DynamicRowsInLayout() const { return true; }
    // The rows with a history of the numbers and the dynamic cards, as of the last Update: the ids of a subclass's extra rows follow
    // them (ExtraRowId on these counts).
    const HistoryRowCounts& HistoryCounts() const { return historyCounts_; }
    // True when the row with id is highlighted (the pointer is on it, or its chart is shown) or has the keyboard focus.
    bool HistoryRowActive(std::size_t id) const;
    // Lets the keyboard of a row with a history step its chart: -1 or +1, returned once by ConsumeChartRangeStep.
    void SetChartRangeStep(int step) { chartRangeStep_ = step; }
    // The chart icon of a row with a history, a box of 8 by 8 DIP at (left, top): two axes and a rising polyline, the icon of
    // macOS chart.xyaxis.line, in the muted ink (Direct2D only, no font, no image).
    static D2D1_RECT_F HistoryIconBox(float left, float top);
    static void DrawHistoryIcon(ID2D1RenderTarget* rt, const tokens::ThemeColors& theme, const D2D1_RECT_F& box);
    // The highlight of an active row with a history: a rounded rectangle in the sunken surface color, drawn under the row's text.
    static void DrawHistoryHighlight(ID2D1RenderTarget* rt, const tokens::ThemeColors& theme, const D2D1_RECT_F& rect);

private:
    // A dynamic card (DynamicCardSpec) as ComputeGeometry places it: top and height are 0 when the card is not shown.
    // rowsTop is the top of its rows, below the title when the card has one.
    struct DynamicCardGeometry {
        float top = 0.0f;
        float height = 0.0f;
        float rowsTop = 0.0f;
        DynamicRows rows;  // the matching numbers, with the shown count and the scroll flag
    };

    struct Geometry {
        float chartCardBottom = 0.0f;
        float leadTop = 0.0f;        // the lead card of the subclass, between the chart and the numbers
        float leadHeight = 0.0f;     // 0 when there is no lead card
        float numbersTop = 0.0f;
        float numbersHeight = 0.0f;  // 0 when there is no numbers card
        std::vector<DynamicCardGeometry> dynamicCards;  // the spec's dynamic cards, in its order
        float extraTop = 0.0f;       // the layout card of the subclass; its height is 0 when there is none
        float extraHeight = 0.0f;
        float processTop = 0.0f;
        float processHeight = 0.0f;
        float height = 0.0f;         // total panel height
        std::size_t numberRows = 0;
    };
    Geometry ComputeGeometry() const;  // uses the current data
    // The index of the first dynamic card whose rows scroll, or nullopt when none does.
    std::optional<std::size_t> ScrollingDynamicCard(const Geometry& geometry) const;
    // The width of a subtitle text in the subtitle style, for the subclass's cut.
    TextWidth SubtitleMeasure() const;
    // The room left of the hero for the subtitle: from the card's left edge to the hero's left edge, less a gap.
    float SubtitleRoom() const;
    // The state line of the data: the state word and its limit, cut to maxWidth (see ComposeStateLine).
    std::wstring StateLineFor(const PanelData& data, float maxWidth, const TextWidth& measure) const;
    // The rows with a history in id order: the numbers rows, then the dynamic card rows, then AppendExtraHistoryRows. rows must be empty
    // on entry. Returns the counts of the three groups (Platform/HistoryRowIds.h). withText false leaves the title, the value and the
    // history empty (the hit test needs only the rectangles). onlyId, with withText, gives the texts to that one row only (HistoryRow).
    HistoryRowCounts CollectHistoryRows(std::vector<RowHit>& rows, bool withText,
                                        std::optional<std::size_t> onlyId = std::nullopt) const;
    // The rows with a history of the dynamic cards, in card order, after the numbers rows: each takes the id DynamicRowId gives it from
    // before (the numbers rows), and the number of them is returned. The rectangle of a row is its text line clipped to the card's
    // viewport, so a row scrolled out of view has an empty one and gives no hit (ADR 0016).
    std::size_t AppendDynamicHistoryRows(const Geometry& geometry, const HistoryRowCounts& before, std::vector<RowHit>& rows,
                                         bool withText, std::optional<std::size_t> onlyId) const;
    // The rectangles and ids of the rows with a history, without their texts: the cache RowIdAt hit-tests. Rebuilt when it is stale.
    struct RowSlot {
        std::size_t id = 0;
        float left = 0.0f;
        float top = 0.0f;
        float right = 0.0f;
        float bottom = 0.0f;
    };
    void RefreshRowSlots() const;
    // Scrolls the dynamic card of the focused row with a history, when that row is out of the card's view, so that the keyboard
    // focus shows it (ADR 0016). The body of the panel follows in the window (RevealFocused). Called after the keys that move the focus.
    void RevealFocusedCardRow();
    // The highlight and the chart icon of the active rows with a history in one dynamic card, drawn inside its viewport under the text.
    // firstId is the id of the card's first row with a history; the result is the id after its last one.
    std::size_t DrawDynamicHistoryRows(ID2D1RenderTarget* rt, const tokens::ThemeColors& theme, const DynamicCardGeometry& dynamic,
                                       float scrollOffset, std::size_t firstId) const;
    // The numbers rows with a history in the data: the ids of the dynamic card rows start after them.
    std::size_t NumbersWithHistory() const;
    // The highlight and the chart icon of the active numbers rows with a history, and the focus ring of the focused one.
    void DrawNumberHistoryRows(ID2D1RenderTarget* rt, const tokens::ThemeColors& theme, float numbersTop) const;
    // The rectangle of a numbers row with a history whose top is rowTop: the highlight, which the hit test uses too.
    static D2D1_RECT_F NumberHistoryRect(float rowTop);

    ModulePanelSpec spec_;
    // The scroll of each dynamic card, in the spec's order (ADR 0016). Its sizes follow the data in Update.
    std::vector<scroll::ScrollState> dynamicScroll_;
    std::size_t processRows_ = kDefaultProcessRows;  // the process card's rows, from the process_rows setting
    float maxHeight_ = 0.0f;  // the largest height measured by this content
    panel::HistoryCardView history_;  // the history card: range buttons, chart, axis labels and readout
    std::optional<PanelData> data_;
    panel::TextStyles styles_;
    IDWriteFactory* dwrite_ = nullptr;
    bool keyboardFocus_ = false;
    // The row the pointer is on, or whose chart is shown (set by the panel window, see SetHighlightedHistoryRow).
    std::optional<std::size_t> highlightedRow_;
    // The rows with a history of the numbers and the dynamic cards as of the last Update (HistoryCounts).
    HistoryRowCounts historyCounts_;
    // The step that Left or Right gave to the chart of the focused row, not yet consumed (ConsumeChartRangeStep).
    int chartRangeStep_ = 0;
    // The row rectangles RowIdAt hit-tests. They are rebuilt on the first RowIdAt after the layout changed (InvalidateRowSlots).
    mutable std::vector<RowSlot> rowSlots_;
    mutable bool rowSlotsDirty_ = true;
    // The area the rows take the pointer in (RowHitArea), read with the rectangles; rowHitAreaSet_ is false when there is none.
    mutable bool rowHitAreaSet_ = false;
    mutable D2D1_RECT_F rowHitArea_{};
};

}  // namespace vitalis
