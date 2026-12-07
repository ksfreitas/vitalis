#pragma once
// UI-free lifecycle of the panels (T089; architecture Decision 2, contracts.md "Panel").
//
// The controller takes the indicator and window events and returns commands; the host (App) carries them out on the
// window and the core. Nothing here touches Win32, so tests.exe drives it with events and clock values.
//
// Rules (owner decision, 2026-12-06):
//   - A click or tap on an indicator (NIN_SELECT), or Enter or Space on a focused one (NIN_KEYSELECT), opens its panel
//     and gives the panel the keyboard. Hovering opens nothing: the system tooltip shows the value.
//   - A click on another indicator while a panel is open switches to that indicator's panel.
//   - A click on the same indicator while its panel is open closes the panel (a toggle).
//   - The panel closes only when it is deactivated (a click outside it), on Esc, or on the toggle click. Nothing closes
//     it on a timer or on the pointer's movement.
//   - Toggle race: a click on an indicator with an open panel first deactivates that panel (it closes), and the shell
//     then sends NIN_SELECT for the same indicator. A NIN_SELECT for the slot that a deactivation closed, within
//     kToggleWindowMs, is that click: it is consumed and does not reopen the panel.

#include <cstdint>
#include <string>
#include <vector>

namespace vitalis {

enum class PanelCommandKind {
    Open,      // create the panel for module at slot; the window is activated and takes the keyboard
    Switch,    // show module for slot in the open panel and re-anchor it
    Activate,  // give the open panel the keyboard again (after a switch)
    Close,     // destroy the panel
};

struct PanelCommand {
    PanelCommandKind kind = PanelCommandKind::Close;
    std::string module;        // Open, Switch
    std::uint16_t slot = 0;    // Open, Switch: the LayoutSlot.slot of the indicator

    bool operator==(const PanelCommand&) const = default;
};

class PanelController {
public:
    // A NIN_SELECT for the slot that a deactivation closed is the click that closed the panel. It is consumed, and does
    // not reopen the panel, while it comes within this many milliseconds of the close (GetTickCount64 time).
    static constexpr std::uint64_t kToggleWindowMs = 300;

    // NIN_SELECT or NIN_KEYSELECT on an indicator. nowMs is the GetTickCount64 value of the event.
    std::vector<PanelCommand> Select(const std::string& module, std::uint16_t slot, std::uint64_t nowMs);
    // The panel window lost activation (a click outside it, the taskbar, a menu). Closes an open panel.
    std::vector<PanelCommand> Deactivate(std::uint64_t nowMs);
    // Esc in the panel window.
    std::vector<PanelCommand> Escape();
    // The window of the last Open could not be created: the controller forgets the open, so its state matches the window.
    void AbandonOpen();

    bool IsOpen() const { return open_; }
    const std::string& Module() const { return module_; }
    std::uint16_t Slot() const { return slot_; }

private:
    // Clears the panel state after a close or an abandoned open.
    void ResetPanel();

    bool open_ = false;
    std::string module_;
    std::uint16_t slot_ = 0;
    // The slot that the last deactivation closed, and when. Any open clears it.
    bool closedByDeactivation_ = false;
    std::uint16_t closedSlot_ = 0;
    std::uint64_t closedAtMs_ = 0;
};

}  // namespace vitalis
