#pragma once
// Tick pace of the clock, in milliseconds. While a panel is open the clock runs once per second at most; the
// update interval setting paces the tray only. Pure: no OS calls and no UI.

#include <algorithm>

namespace vitalis {

// Tick interval while a panel is open.
constexpr unsigned kPanelTickMs = 1000;

// Tick interval for the setting: at most kPanelTickMs while a panel is open, the setting itself while it is closed.
constexpr unsigned TickPaceMs(unsigned settingsMs, bool panelOpen)
{
    return panelOpen ? std::min(settingsMs, kPanelTickMs) : settingsMs;
}

}  // namespace vitalis
