#include "TemperaturePanelContent.h"

#include "PanelWording.h"
#include "StringIds.h"

#include <cstddef>
#include <string>

namespace vitalis {
namespace {

// The layout of the temperature panel: one series of the period maximum, the zones as numbers, no processes.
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
    spec.chart.unitSuffix = L"\u00B0";  // degree sign
    spec.chart.decimals = 0;
    for (std::size_t zone = 0; zone < panels::kZoneLabelCount; ++zone) {
        spec.numbers.push_back(NumberSpec{"zone_" + std::to_string(zone), panels::ZoneLabelId(zone)});
    }
    spec.hasProcesses = false;
    return spec;
}

}  // namespace

TemperaturePanelContent::TemperaturePanelContent()
    : CodedPanelContent(MakeTemperatureSpec())
{
}

}  // namespace vitalis
