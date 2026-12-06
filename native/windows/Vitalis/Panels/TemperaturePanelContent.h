#pragma once
// Temperature panel (design ModuleDetails, FR-007, FR-020): the hero is the hottest zone, the numbers are the zones
// (zone_0 to zone_7), the chart shows the period maximum (tmp.max) and the panel has no process list. The layout is
// CodedPanelContent; this class is its configuration.

#include "CodedPanelContent.h"

namespace vitalis {

class TemperaturePanelContent final : public CodedPanelContent {
public:
    TemperaturePanelContent();
};

}  // namespace vitalis
