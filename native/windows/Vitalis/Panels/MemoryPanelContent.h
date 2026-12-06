#pragma once
// Memory panel (design ModuleDetails, "Memoria"): the hero is the used percentage, the numbers are in use, cached,
// free, committed ("Confirmada") and page file, the chart stacks mem.used and mem.cached, and the processes are
// ranked by memory. The layout is ModulePanelContent; this class is its configuration.

#include "ModulePanelContent.h"

namespace vitalis {

class MemoryPanelContent final : public ModulePanelContent {
public:
    MemoryPanelContent();
};

}  // namespace vitalis
