#pragma once
// UI-free hover lifecycle of the panels (T089; architecture Decision 2, contracts.md "Panel").
//
// The controller takes the indicator and panel events and returns commands; the host (App) carries
// them out on the window, the close timer and the core. Nothing here touches Win32, so tests.exe
// drives it with events and a fake clock.
//
// Rules:
//   - Open on a hover (IconPopupOpen), a keyboard focus (KeySelect) or a click (Select). A hover opens
//     without activation; a keyboard or click open activates the window, so Esc reaches it.
//   - Close 200 ms after the pointer has left both the icon and the panel. Entering either one
//     again cancels the timer.
//   - A hover on another indicator switches the module and keeps the panel open.
//   - Esc closes at once.
//   - A timer never opens the panel (FR-017). A timer that fires without a pending close does nothing.

#include <cstdint>
#include <string>
#include <vector>

namespace vitalis {

enum class PanelCommandKind {
    Open,              // create the panel for module at slot; activate when the panel takes the keyboard
    Switch,            // show module for slot in the open panel and re-anchor it
    Activate,          // give the open panel the keyboard (a hover-opened panel gets it on keyboard focus)
    StartCloseTimer,   // one-shot close timer, delayMs
    CancelCloseTimer,  // stop the close timer when one is pending
    Close,             // destroy the panel
};

struct PanelCommand {
    PanelCommandKind kind = PanelCommandKind::Close;
    std::string module;          // Open, Switch
    std::uint16_t slot = 0;      // Open, Switch: the LayoutSlot.slot of the indicator
    bool activate = false;       // Open
    std::uint32_t delayMs = 0;   // StartCloseTimer

    bool operator==(const PanelCommand&) const = default;
};

class PanelController {
public:
    // Delay between the pointer leaving the icon and the panel and the close (contracts.md, "Panel").
    static constexpr std::uint32_t kCloseDelayMs = 200;

    // Shell notification NIN_POPUPOPEN: the pointer entered an indicator.
    std::vector<PanelCommand> IconPopupOpen(const std::string& module, std::uint16_t slot);
    // Shell notification NIN_POPUPCLOSE: the pointer left an indicator. The shell gives no icon identity with the close,
    // so the host passes pointerOnIndicator: whether the pointer is on an indicator now. Such a close belongs to an earlier
    // icon (it may arrive after the open of the next one): it starts no timer and cancels a pending one.
    std::vector<PanelCommand> IconPopupClose(bool pointerOnIndicator = false);
    // The pointer entered the panel window.
    std::vector<PanelCommand> PanelMouseEnter();
    // The pointer left the panel window (WM_MOUSELEAVE).
    std::vector<PanelCommand> PanelMouseLeave();
    // Shell notification NIN_KEYSELECT: keyboard focus on an indicator.
    std::vector<PanelCommand> KeySelect(const std::string& module, std::uint16_t slot);
    // Shell notification NIN_SELECT: a click or tap on an indicator. Opens and activates exactly as KeySelect does.
    std::vector<PanelCommand> Select(const std::string& module, std::uint16_t slot);
    // Esc in the panel window.
    std::vector<PanelCommand> Escape();
    // The close timer fired.
    std::vector<PanelCommand> TimerFired();

    bool IsOpen() const { return open_; }
    bool Activated() const { return activated_; }
    bool CloseTimerPending() const { return closePending_; }
    const std::string& Module() const { return module_; }
    std::uint16_t Slot() const { return slot_; }

private:
    // Clears the panel state after a close. The pointer state of the icon stays: the shell reports its moves.
    void ResetPanel();

    bool open_ = false;
    bool activated_ = false;
    bool iconHover_ = false;
    bool panelHover_ = false;
    bool closePending_ = false;
    std::string module_;
    std::uint16_t slot_ = 0;
};

}  // namespace vitalis
