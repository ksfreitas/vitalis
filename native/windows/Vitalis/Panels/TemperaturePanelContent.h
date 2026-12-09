#pragma once
// Temperature panel (design ModuleDetails, FR-020): the hero is the hottest zone, the chart shows the period maximum
// (tmp.max), and the dynamic cards show the zones (zone_ keys, no title), the fans (fan_ keys) and the power (power_ keys
// with the total and the system power). The panel has no process list. The layout is CodedPanelContent; this class is its
// configuration.

#include "CodedPanelContent.h"

namespace vitalis {

class TemperaturePanelContent final : public CodedPanelContent {
public:
    TemperaturePanelContent();
};

}  // namespace vitalis
