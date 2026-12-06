#include "BatteryPanelContent.h"

#include "PanelWording.h"
#include "StringIds.h"

#include <string>

namespace vitalis {
namespace {

// The layout of the battery panel: the charge series, the time remaining and the alert rule as numbers, no processes.
ModulePanelSpec MakeBatterySpec()
{
    ModulePanelSpec spec;
    spec.module = "bat";
    spec.titleId = strings::IDS_MODULE_BAT_NAME;
    spec.chart.kind = ChartKind::StackedBars;
    spec.chart.unit = AxisUnit::Percent;
    spec.chart.series = {
        {"bat.charge", strings::IDS_PANEL_BAT_CHARGE, 3, "", true},  // series-d; the hero is the charge
    };
    spec.chart.unitSuffix = L"%";
    spec.chart.decimals = 0;
    spec.numbers = {
        {"time_remaining", strings::IDS_PANEL_BAT_TIME_REMAINING},
        {"alert_rule", strings::IDS_PANEL_BAT_RULE_LABEL},
    };
    spec.hasProcesses = false;
    return spec;
}

}  // namespace

BatteryPanelContent::BatteryPanelContent()
    : CodedPanelContent(MakeBatterySpec())
{
}

void BatteryPanelContent::AddEntries(PanelData& data)
{
    data.numbers.push_back(TextEntry(std::string(panels::kBatteryRuleKey),
                                     WideToUtf8(panel::Text(panels::BatteryRuleValueId()))));
}

}  // namespace vitalis
