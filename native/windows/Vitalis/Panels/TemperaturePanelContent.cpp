#include "TemperaturePanelContent.h"

#include "PanelCommon.h"
#include "PanelWording.h"
#include "Platform/PanelRules.h"
#include "Platform/SensorNames.h"
#include "StringIds.h"

#include <cstddef>
#include <string>

namespace vitalis {
namespace {

// The words of a sensor row: the string of the sensor's key with its number, or the raw name when the key has no words
// (ACPI names and macOS names are shown as they are). An entry with no label has the unnamed key, so its label is never
// empty (SensorNameOf). The raw sensor id is the entry's label (PanelText.label).
std::wstring SensorLabel(const PanelText& entry)
{
    const SensorName name = SensorNameOf(entry);
    const unsigned id = panels::SensorLabelId(name.key);
    if (id == 0) {
        return name.raw;
    }
    return panels::WithNumber(panel::Text(id), name.number);
}

// The label of a row of the temperature cards: the power total and the system power have words of their own, and a sensor
// row goes by its sensor id.
std::wstring RowLabel(const PanelText& entry)
{
    if (entry.key == "power_total") {
        return panel::Text(panels::PowerTotalLabelId(entry.sum));
    }
    if (entry.key == "power_system") {
        return panel::Text(strings::IDS_PANEL_TMP_POWER_SYSTEM);
    }
    return SensorLabel(entry);
}

// The secondary text of a row: none. A sensor id that SensorNames recognizes is drawn with its words, and an unrecognized id
// (an ACPI or macOS name) is the label already, so no sensor row repeats its raw id.
std::wstring RowDetail(const PanelText&)
{
    return std::wstring();
}

// A dynamic card of the panel: its title (0: none), the key prefix of its numbers and the rows it shows at once. Its rows take
// their labels from the sensor ids and have no secondary text.
DynamicCardSpec MakeCard(unsigned titleId, const char* prefix, std::size_t cap)
{
    DynamicCardSpec card;
    card.titleId = titleId;
    card.prefix = prefix;
    card.cap = cap;
    card.label = RowLabel;
    card.detail = RowDetail;
    return card;
}

// The layout of the temperature panel (design ModuleDetails, FR-010): the period maximum as a chart, then the zones (a card with
// no title, as on macOS), the fans and the power. The fans and the power are also shown while the temperature is unavailable.
// The panel has no process list.
ModulePanelSpec MakeTemperatureSpec()
{
    ModulePanelSpec spec;
    spec.module = "tmp";
    spec.titleId = strings::IDS_MODULE_TMP_NAME;
    spec.chart.kind = ChartKind::StackedBars;
    spec.chart.unit = AxisUnit::Other;
    spec.chart.series = {
        {"tmp.max", strings::IDS_PANEL_TMP_MAX, 4, "", true},  // series-e; the hero is the hottest zone
    };
    spec.chart.unitSuffix = std::wstring(1, static_cast<wchar_t>(0x00B0));  // degree sign
    spec.chart.decimals = 0;
    spec.dynamicCards.push_back(MakeCard(0, "zone_", 14));
    DynamicCardSpec fans = MakeCard(strings::IDS_PANEL_TMP_FANS, "fan_", 4);
    fans.shownWhenUnavailable = true;
    spec.dynamicCards.push_back(fans);
    DynamicCardSpec power = MakeCard(strings::IDS_PANEL_TMP_POWER, "power_", 8);
    power.summaryRows = true;
    power.shownWhenUnavailable = true;
    spec.dynamicCards.push_back(power);
    spec.hasProcesses = false;
    return spec;
}

}  // namespace

TemperaturePanelContent::TemperaturePanelContent()
    : CodedPanelContent(MakeTemperatureSpec())
{
}

}  // namespace vitalis
