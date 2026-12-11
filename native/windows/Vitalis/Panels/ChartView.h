#pragma once
// History chart of a module panel (design ModuleDetails, HoverDetail): the legend, the plot with its bars
// (ChartRenderer), the hover readout box and the keyboard cursor. It owns the decoded history of its series and
// the geometry (Platform/ChartGeometry). Charts never animate.

#include "PanelCommon.h"
#include "Platform/ChartGeometry.h"
#include "Platform/HistoryResult.h"

#include <d2d1.h>
#include <dwrite.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace vitalis::panel {

struct ChartSeriesSpec {
    std::string key;          // history series key, e.g. "cpu.user"
    unsigned nameId = 0;      // legend string id, e.g. strings::IDS_PANEL_NUMBER_USER
    int colorSlot = 0;        // 0..5 = series-a .. series-f
    std::string liveKey;      // numbers key that holds the series' current value, e.g. "user"; empty when there is none
    bool liveIsHero = false;  // the hero value of the panel is the series' current value (the series is the module's own)
    // Kept last: some panel contents build this struct by position. Legend text used when nameId is 0, e.g. the row title.
    std::wstring nameText;    // empty when there is none
};

struct ChartSpec {
    ChartKind kind = ChartKind::StackedBars;
    AxisUnit unit = AxisUnit::Percent;
    std::vector<ChartSeriesSpec> series;
    std::wstring unitSuffix;  // appended to values, with its own space, e.g. L"%"
    int decimals = 0;
};

class ChartView {
public:
    static constexpr std::size_t kBars = 60;        // buckets across the plot
    static constexpr float kPlotHeight = 96.0f;     // design chart height
    static constexpr float kLegendPitch = 18.0f;    // legend row (14) plus 4 DIP gap, above the plot

    explicit ChartView(ChartSpec spec);

    // Comma-separated series keys for vt_history_query, in spec order.
    std::string SeriesCsv() const;
    // Stores a response (its series are in spec order) and the range it covers, in seconds.
    void SetHistory(const HistoryResult& result, std::uint32_t rangeSeconds);
    bool HasData() const { return hasData_; }
    // True when the chart draws its legend, which is the case when some series has a name (nameId or nameText). A chart whose
    // series all lack a name has none, and its parts below the legend row move up by it (HistoryCardView). A chart without
    // series keeps the legend row.
    bool HasLegend() const;
    // The unit mode of the values: Binary (the default, the spec's unit suffix) or Bits (the values are bytes per second,
    // written as bit/s in the peak text and the hover readout). The caller gives the history again in the new unit.
    void SetRateUnit(ChartRateUnit unit);
    // Period peak text, e.g. "69%". Stacked charts: the largest bucket total of the bucket maxima. Other charts:
    // the largest core peak. The em dash when there is none.
    std::wstring PeakText() const;

    // Plot rectangle: left x, top plotTop, width width, kPlotHeight high. The legend, when HasLegend, sits kLegendPitch above it.
    void Layout(float x, float plotTop, float width);
    // Paints the legend, the chart, the hover readout box and, when keyboardFocus is set, the focus ring of the plot.
    void Draw(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextStyles& styles, const tokens::ThemeColors& theme,
              bool keyboardFocus);

    // Pointer: moves the cursor to the bucket under x while (x, y) is inside the plot. True when the cursor changed.
    bool OnMouseMove(float x, float y);
    void OnMouseLeave();
    // Keys while the chart has focus: Left/Right move the cursor one bucket, Home and End go to the oldest and the
    // newest bucket. True when the key was used.
    bool OnKey(unsigned int virtualKey);

    // Accessibility text, e.g. "Time window: 12 hours. Latest value: User 16%, System 37%. Peak in period: 69%.". liveTexts
    // holds the current text of each series in spec order (empty when a series has none); the latest value is taken from
    // it and never from the history, so it agrees with the header and the numbers. The peak comes from the history.
    std::wstring Summary(const std::vector<std::wstring>& liveTexts) const;

private:
    // Rebuilds geometry_ from the spec, the stored history and the plot rectangle.
    void Rebuild();

    ChartSpec spec_;
    HistoryResult data_;
    bool hasData_ = false;
    std::uint32_t rangeSeconds_ = 3600;  // 1 hour, the default range, until the first history result sets it
    ChartRateUnit rateUnit_ = ChartRateUnit::Binary;
    float plotX_ = 0.0f;
    float plotTop_ = 0.0f;
    float plotWidth_ = 0.0f;
    ChartGeometry geometry_;
    std::size_t cursor_ = static_cast<std::size_t>(-1);  // no cursor
};

}  // namespace vitalis::panel
