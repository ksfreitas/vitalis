#pragma once
// CPU panel (design ModuleDetails, "Processador"): the hero is the total use, the subtitle is frequency and
// temperature, the numbers are user, system, efficiency cores and performance cores, the chart stacks cpu.user and
// cpu.system, and the processes are ranked by CPU. The layout is ModulePanelContent; this class is its configuration.

#include "ModulePanelContent.h"

namespace vitalis {

class CpuPanelContent final : public ModulePanelContent {
public:
    CpuPanelContent();
};

}  // namespace vitalis
