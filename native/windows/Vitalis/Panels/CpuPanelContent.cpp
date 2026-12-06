#include "CpuPanelContent.h"

#include "StringIds.h"

namespace vitalis {
namespace {

// The layout of the CPU panel: the chart stacks the user and system use, the numbers are the core groups.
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
        {"efficiency_cores", strings::IDS_PANEL_NUMBER_EFFICIENCY_CORES},
        {"performance_cores", strings::IDS_PANEL_NUMBER_PERFORMANCE_CORES},
    };
    spec.percentProcessBars = true;
    return spec;
}

}  // namespace

CpuPanelContent::CpuPanelContent()
    : ModulePanelContent(MakeCpuSpec())
{
}

}  // namespace vitalis
