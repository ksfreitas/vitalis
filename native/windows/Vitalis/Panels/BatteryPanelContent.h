#pragma once
// Battery panel (design ModuleDetails, FR-008, FR-020): the hero is the charge with inverted thresholds, the subtitle
// is the charging state in words, the numbers are the time remaining and the alert rule ("at or below"), the chart
// shows the charge (bat.charge) and the panel has no process list. The layout is CodedPanelContent; this class is
// its configuration.

#include "CodedPanelContent.h"

namespace vitalis {

class BatteryPanelContent final : public CodedPanelContent {
public:
    BatteryPanelContent();

private:
    // Adds the alert row: battery alerts fire at or below the limits, and the row says so in words.
    void AddEntries(PanelData& data) override;
};

}  // namespace vitalis
