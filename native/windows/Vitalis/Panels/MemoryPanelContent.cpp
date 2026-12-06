#include "MemoryPanelContent.h"

#include "StringIds.h"

namespace vitalis {
namespace {

// The layout of the memory panel: the chart stacks the used and cached memory, the numbers are the memory groups.
ModulePanelSpec MakeMemorySpec()
{
    ModulePanelSpec spec;
    spec.module = "mem";
    spec.titleId = strings::IDS_MODULE_MEM_NAME;
    spec.chart.kind = ChartKind::StackedBars;
    spec.chart.unit = AxisUnit::Percent;
    spec.chart.series = {
        {"mem.used", strings::IDS_PANEL_NUMBER_APP, 0},
        {"mem.cached", strings::IDS_PANEL_NUMBER_CACHED, 2},
    };
    spec.chart.unitSuffix = L"%";
    spec.chart.decimals = 0;
    spec.numbers = {
        {"app", strings::IDS_PANEL_NUMBER_APP},
        {"cached", strings::IDS_PANEL_NUMBER_CACHED},
        {"free", strings::IDS_PANEL_NUMBER_FREE},
        {"commit", strings::IDS_PANEL_NUMBER_COMMIT},
        {"swap", strings::IDS_PANEL_NUMBER_SWAP},
    };
    spec.percentProcessBars = false;
    return spec;
}

}  // namespace

MemoryPanelContent::MemoryPanelContent()
    : ModulePanelContent(MakeMemorySpec())
{
}

}  // namespace vitalis
