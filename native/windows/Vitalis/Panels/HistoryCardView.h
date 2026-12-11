#pragma once
// The history card of a module panel (design ModuleDetails): the card background, the section title, the five range buttons,
// the history chart (ChartView) with its legend and hover readout, the two axis labels and the readout line under them. The
// card owns the range selector and the chart, and the rule that asks for the history again (a dirty flag and a period). A
// floating chart window reuses it: its footer lines take the place of the readout line (Draw and FooterHeight).
// Threading: every call comes from the UI thread that owns the window.

#include "ChartView.h"
#include "IPanelContent.h"
#include "PanelCommon.h"
#include "Platform/RowGraphStats.h"
#include "RangeSelector.h"

#include <d2d1.h>
#include <dwrite.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace vitalis::panel {

// Where the range of a card is kept. PerModule loads it from the per-module memory and remembers each change there
// (RememberedRange and RememberRange, Platform/RangeSelection.h). None keeps it in the card only.
enum class RangeMemory { PerModule, None };

class HistoryCardView {
public:
    // module names the per-module range (PerModule only). initialIndex is the range the card starts with when the memory is
    // None. titled: the card draws its section title.
    HistoryCardView(std::string module, ChartSpec chart, RangeMemory memory = RangeMemory::PerModule,
                    std::size_t initialIndex = kDefaultRangeIndex, bool titled = true);

    // Places the card. left is the text column, top the top of the card and width the width of the text column; the card
    // background is kPad wider on each side. The parts sit at fixed offsets below top, less the legend row when the
    // chart has no legend.
    void Layout(float left, float top, float width);
    // Paints the card background, the section title (when titled), the range buttons, the chart, the axis labels and the
    // readout. keyboardFocus puts the focus ring on the range button or the chart that has the keyboard focus. footerLines
    // null: the readout is the peak line ("Peak: 69%", or the line of no data). Otherwise its entries are footer lines from
    // the readout line down, each drawn in the style of its kind (rowgraph::FooterKind), and the card grows to hold them
    // (FooterHeight).
    void Draw(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextStyles& styles, const tokens::ThemeColors& theme,
              bool keyboardFocus, const std::vector<rowgraph::FooterLine>* footerLines);
    // The height that lines footer lines take, as Draw places them.
    static float FooterHeight(std::size_t lines);
    // The distance from the top of the card to its readout line (the first footer line): 204 DIP when titled. An untitled card has
    // no title band, so its parts sit 24 DIP higher and its range buttons start kPad below the top. legend false: the chart has
    // no legend row, so the readout line sits kLegendPitch higher.
    static float ReadoutOffset(bool titled, bool legend);

    // Pointer: the range buttons, then the chart. OnMouseMove and OnMouseDown return true when the picture changed.
    bool OnMouseMove(float x, float y);
    void OnMouseLeave();
    bool OnMouseDown(float x, float y);
    void OnMouseUp();
    // A click at (x, y): selects the range button under the press, and the press ends.
    void OnClick(float x, float y);
    // Keys while a range button or the chart has the focus. True when the key was used.
    bool OnKey(unsigned int virtualKey);

    // The history request due at monoMs (GetTickCount64 clock), or nullopt. Asked again when the range or the series changed,
    // and at most every kHistoryPeriodMs.
    std::optional<PanelHistoryRequest> HistoryDue(std::uint64_t monoMs);
    void SetHistory(const HistoryResult& result);
    // Replaces the series of the chart. True when the series keys changed: the chart is rebuilt and the history is asked again.
    bool SetChartSeries(const std::vector<ChartSeriesSpec>& series);
    // The history is asked again at the next due time, for a change the card does not see (a row of a list).
    void MarkDirty() { historyDirty_ = true; }
    // Selects a range button from an accessibility action, as a click does. True when the range changed.
    bool SelectRange(std::size_t index);

    // Called after the selected range changed by a click, a key or SelectRange, with the new index (RangeSelector::SetOnSelect).
    void SetOnSelect(std::function<void(std::size_t)> onSelect) { range_.SetOnSelect(std::move(onSelect)); }

    RangeSelector& Range() { return range_; }
    const RangeSelector& Range() const { return range_; }
    ChartView& Chart() { return chart_; }
    const ChartView& Chart() const { return chart_; }
    // The plot rectangle of the chart in DIP: the rectangle of its accessible item.
    D2D1_RECT_F PlotRect() const;

private:
    // The history is asked again at most this often while the card is drawn (GetTickCount64 milliseconds).
    static constexpr std::uint64_t kHistoryPeriodMs = 10000;

    RangeSelector range_;
    ChartSpec chartSpec_;  // the spec the chart is built from; SetChartSeries rebuilds the chart from it
    ChartView chart_;
    bool titled_ = true;
    float left_ = 0.0f;
    float top_ = 0.0f;
    float width_ = 0.0f;
    bool historyDirty_ = true;
    bool queried_ = false;
    std::uint64_t lastQueryMs_ = 0;
};

}  // namespace vitalis::panel
