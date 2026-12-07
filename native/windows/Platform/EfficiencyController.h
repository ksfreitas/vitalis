#pragma once
// Efficiency policy over IEfficiency. The process-level EcoQoS request and the
// below-normal priority class are applied once, at startup. Process EcoQoS is
// then turned off only while a panel is open (SetPanelOpen). Thread-level
// exemptions cover the UI thread and the hook threads. Not thread-safe: call
// from the UI thread. Call onStartup once. SetPanelOpen and onWindowVisibilityChanged
// before it are recorded, and onStartup applies them; registerExemptThread before
// it does nothing.
#include "IEfficiency.h"

#include <cstdint>
#include <string>

namespace vitalis {

enum class EfficiencyState {
    NotStarted,
    EcoQoSRequested,
    UserManaged,
    Unsupported,
};

class EfficiencyController {
public:
    // uiThread is the thread that shows the panel and settings windows.
    EfficiencyController(IEfficiency& efficiency, EfficiencyThreadId uiThread);

    EfficiencyController(const EfficiencyController&) = delete;
    EfficiencyController& operator=(const EfficiencyController&) = delete;

    // Runs once; later calls do nothing, so the process request is never repeated.
    void onStartup();

    // visibleCount is the number of visible popup or settings windows. The UI
    // thread is exempt while it is above zero.
    void onWindowVisibilityChanged(uint32_t visibleCount);

    // open = true while a panel is visible: process EcoQoS goes off.
    // open = false when it closes: process EcoQoS goes back on. Before startup
    // the value is only recorded and applied by onStartup. Does nothing unless
    // EcoQoS was requested, so a user-managed process is never fought.
    void SetPanelOpen(bool open);

    // Gives a thread normal quality, e.g. the keyboard hook thread. Only applies
    // while EcoQoS was requested, so a user-managed process is never fought.
    void registerExemptThread(EfficiencyThreadId thread);

    EfficiencyState state() const { return state_; }

    // Diagnostics line fragment: "efficiency: <state>".
    std::string stateString() const;

private:
    void applyUiExemption(bool exempt);
    void applyProcessEcoQoS(bool enabled);

    IEfficiency& efficiency_;
    EfficiencyThreadId uiThread_;
    EfficiencyState state_ = EfficiencyState::NotStarted;
    uint32_t visibleCount_ = 0;
    bool uiExempt_ = false;
    bool panelOpen_ = false;
    // What the process-level EcoQoS request currently is, as last applied.
    bool processEcoQoSOn_ = false;
};

}  // namespace vitalis
