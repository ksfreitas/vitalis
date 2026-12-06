#pragma once
// Session lock, display, suspend and power-source notifications of the resident
// process. The object owns its registration handles. MessageWindow forwards
// WM_POWERBROADCAST and WM_WTSSESSION_CHANGE to HandleMessage.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "Platform/ActivityTracker.h"
#include "Platform/ClockGate.h"

#include <cstdint>
#include <functional>
#include <optional>

namespace vitalis::host {

// Last reported battery values. A field is std::nullopt until it is known.
struct BatteryState {
    // true on battery, false on AC; std::nullopt when unknown (for example on a UPS).
    std::optional<bool> onBattery;
    // Charge from 0 to 100; std::nullopt when the machine reports none (a desktop).
    std::optional<std::uint32_t> percent;
};

// One change of the paused state. reason is the event that caused it and code is the raw Windows value of
// that event (WTS event, display status or PBT code), so the log shows what the machine reported.
struct ActivityChange {
    bool paused = false;
    ClockReason reason = ClockReason::Lock;
    std::uint32_t code = 0;
};

// Callbacks run on the UI thread from HandleMessage. Each one fires only when its value changes.
struct PowerEventCallbacks {
    // Fires when the paused state flips: paused is true when the clock must pause (session lock,
    // display off or suspend), and false only when none of those reasons is still active.
    std::function<void(const ActivityChange& change)> OnActivityChanged;
    // Power source or battery charge changed.
    std::function<void(const BatteryState& battery)> OnBatteryChanged;
};

class PowerEvents {
public:
    explicit PowerEvents(PowerEventCallbacks callbacks);
    // Releases every registration this object holds. The owner must destroy this object
    // before the window it registered for.
    ~PowerEvents();

    PowerEvents(const PowerEvents&) = delete;
    PowerEvents& operator=(const PowerEvents&) = delete;

    // Registers the session, display, power-source and battery notifications for the window,
    // replacing any earlier registration. Returns false when the session or display
    // registration fails; the power-source and battery ones are optional.
    bool RegisterFor(HWND window);
    void Unregister();

    // Returns std::nullopt for messages it does not consume or that must also reach
    // other handlers. Never throws.
    std::optional<LRESULT> HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

private:
    std::optional<LRESULT> HandlePowerBroadcast(WPARAM wParam, LPARAM lParam);
    // changed is what the tracker returned for the event; code is the raw value of the event.
    void ReportActivity(bool changed, ClockReason reason, std::uint32_t code);
    void UpdateBattery(const BatteryState& next);

    PowerEventCallbacks callbacks_;
    ActivityTracker activity_;
    BatteryState battery_;

    HWND window_ = nullptr;
    bool sessionRegistered_ = false;
    HPOWERNOTIFY displayNotify_ = nullptr;
    HPOWERNOTIFY powerSourceNotify_ = nullptr;
    HPOWERNOTIFY batteryNotify_ = nullptr;
};

}  // namespace vitalis::host
