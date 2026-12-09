#include "CpuPanelContent.h"

#include "PanelGeometry.h"
#include "Platform/CpuSubtitleText.h"
#include "StringIds.h"

#include <algorithm>
#include <string>
#include <vector>

namespace vitalis {
namespace {

// The layout of the CPU panel: the chart stacks the user and system use, the numbers are user, system, up time, temperature and
// power (the uptime, temperature and power rows are left out when the core sends none). The core groups are on the cores card,
// not in the numbers.
ModulePanelSpec MakeCpuSpec()
{
    ModulePanelSpec spec;
    spec.module = "cpu";
    spec.titleId = strings::IDS_MODULE_CPU_NAME;
    spec.chart.kind = ChartKind::StackedBars;
    spec.chart.unit = AxisUnit::Percent;
    // The header shows the total usage, which is not a series: each series takes its own live number.
    spec.chart.series = {
        {"cpu.user", strings::IDS_PANEL_NUMBER_USER, 0, "user"},
        {"cpu.system", strings::IDS_PANEL_NUMBER_SYSTEM, 1, "system"},
    };
    spec.chart.unitSuffix = L"%";
    spec.chart.decimals = 0;
    spec.numbers = {
        {"user", strings::IDS_PANEL_NUMBER_USER},
        {"system", strings::IDS_PANEL_NUMBER_SYSTEM},
        {"uptime", strings::IDS_PANEL_NUMBER_UPTIME},
        {"temperature", strings::IDS_PANEL_NUMBER_TEMPERATURE},
        {"power", strings::IDS_PANEL_NUMBER_POWER},
    };
    spec.percentProcessBars = true;
    return spec;
}

// The legend's swatch: 8 DIP square with radius 2, 3 DIP below the top of the line (as the chart's legend).
constexpr float kSwatchSize = 8.0f;
constexpr float kSwatchInset = 3.0f;
constexpr float kSwatchRadius = 2.0f;
constexpr float kLegendLabelOffset = 12.0f;  // the label's left edge from the line's left edge
constexpr float kLegendValueSlack = 2.0f;    // extra width of a value box, so that its glyphs are never clipped

// The words of the cores card, from the string table.
CoreCardStrings CardStrings()
{
    CoreCardStrings strings;
    strings.group = panel::Text(strings::IDS_PANEL_CPU_CORES_GROUP);
    strings.efficiency = panel::Text(strings::IDS_PANEL_CPU_CORES_EFFICIENCY);
    strings.performance = panel::Text(strings::IDS_PANEL_CPU_CORES_PERFORMANCE);
    strings.single = panel::Text(strings::IDS_PANEL_CPU_CORES_SINGLE);
    strings.ring = panel::Text(strings::IDS_PANEL_CPU_CORES_RING);
    return strings;
}

// The text of a subtitle entry with the given key, or empty when the data has none.
std::wstring SubtitleEntry(const PanelData& data, const char* key)
{
    for (const PanelText& entry : data.subtitle) {
        if (entry.key == key) {
            return panel::Utf16(entry.text);
        }
    }
    return {};
}

}  // namespace

CpuPanelContent::CpuPanelContent()
    : ModulePanelContent(MakeCpuSpec())
{
}

void CpuPanelContent::Update(const PanelData& data)
{
    ModulePanelContent::Update(data);
    cores_.Apply(data);
    if (data.cpuModel) {
        model_ = data.cpuModel;
    }
}

float CpuPanelContent::LeadCardHeight() const
{
    if (!cores_.Visible()) {
        return 0.0f;
    }
    return CoreCardHeight(cores_.ReservedCount(), cores_.HasEfficiency() ? 2 : 1);
}

void CpuPanelContent::DrawLeadCard(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const panel::TextStyles& styles,
                                   const tokens::ThemeColors& theme, const D2D1_RECT_F& rect)
{
    const CoreCardLayout layout =
        BuildCoreCardLayout(cores_, CardStrings(), CurrentNumberStyle(), rect.left, rect.right, rect.top);

    // Rings: the track in surface-sunken, the arc in the series color of the class (performance series-a, efficiency
    // series-b).
    for (const CoreRingSpot& ring : layout.rings) {
        const D2D1_RECT_F box = D2D1::RectF(ring.rect.left, ring.rect.top, ring.rect.right, ring.rect.bottom);
        panel::DrawRing(rt, box, kCoreRingStroke, ring.usage, theme.kSurfaceSunken,
                        panel::SeriesColor(theme, ring.slot));
    }

    // Legend: a swatch, the label (caption, ink-muted) on the left and the value (readout, ink) on the right. The label and the
    // value share a baseline: each top is moved by its own baseline distance from the common one.
    const float labelBaseline = panel::LineBaseline(dwrite, styles.caption.Get());
    const float valueBaseline = panel::LineBaseline(dwrite, styles.readout.Get());
    const float commonBaseline = std::max(labelBaseline, valueBaseline);
    for (const CoreLegendLine& line : layout.legend) {
        const float top = line.rect.top;
        panel::FillRect(rt, D2D1::RectF(line.rect.left, top + kSwatchInset, line.rect.left + kSwatchSize,
                                        top + kSwatchInset + kSwatchSize),
                        panel::SeriesColor(theme, line.slot), kSwatchRadius);
        const float valueTop = top + commonBaseline - valueBaseline;
        const float labelTop = top + commonBaseline - labelBaseline;
        const float valueWidth = panel::MeasureLine(dwrite, styles.readout.Get(), line.value) + kLegendValueSlack;
        panel::DrawLine(rt, dwrite, styles.readout.Get(), line.value,
                        D2D1::RectF(line.rect.right - valueWidth, valueTop, line.rect.right,
                                    valueTop + kCoreLegendRowHeight),
                        theme.kInk, panel::Align::Right);
        panel::DrawLine(rt, dwrite, styles.caption.Get(), line.label,
                        D2D1::RectF(line.rect.left + kLegendLabelOffset, labelTop,
                                    line.rect.right - valueWidth - panel::kGap, labelTop + panel::kCaptionHeight),
                        theme.kInkMuted, panel::Align::Left);
    }
}

void CpuPanelContent::AppendAccessibleLeadCard(PanelA11yBuilder& builder, const A11yRect& rect) const
{
    const CoreCardLayout layout =
        BuildCoreCardLayout(cores_, CardStrings(), CurrentNumberStyle(), rect.left, rect.right, rect.top);
    AppendCoreCardA11y(builder, layout, CardStrings().group);
}

std::wstring CpuPanelContent::SubtitleFor(const PanelData& data, float maxWidth, const TextWidth& measure) const
{
    // The header line: the model, then the clock. The temperature is a row of the numbers card, so the line has no tail.
    const std::wstring model = model_ ? panel::Utf16(*model_) : std::wstring();
    return ComposeCpuSubtitle(model, SubtitleEntry(data, "frequency"), std::wstring(), maxWidth, measure);
}

}  // namespace vitalis
