#include "PowerEvents.h"

#include <wtsapi32.h>

#include <cstddef>
#include <cstring>
#include <utility>

#pragma comment(lib, "wtsapi32.lib")

namespace vitalis::host {
namespace {

// Local copies, with the values of winnt.h, so the link does not depend on which
// SDK import library defines the GUIDs.
constexpr GUID kSessionDisplayStatus = {
    0x2B84C20E, 0xAD23, 0x4DDF, {0x93, 0xDB, 0x05, 0xFF, 0xBD, 0x7E, 0xFC, 0xA5}};
bool SameGuid(const GUID& a, const GUID& b)
{
    return std::memcmp(&a, &b, sizeof(GUID)) == 0;
}

// The payload of POWERBROADCAST_SETTING is declared as Data[1], so it is read by offset.
DWORD ReadPowerValue(const POWERBROADCAST_SETTING* setting)
{
    DWORD value = 0;
    std::memcpy(&value, reinterpret_cast<const unsigned char*>(setting) + offsetof(POWERBROADCAST_SETTING, Data),
                sizeof value);
    return value;
}

}  // namespace

PowerEvents::PowerEvents(PowerEventCallbacks callbacks)
    : callbacks_(std::move(callbacks))
{
}

PowerEvents::~PowerEvents()
{
    Unregister();
}

bool PowerEvents::RegisterFor(HWND window)
{
    Unregister();
    if (window == nullptr) {
        return false;
    }
    window_ = window;

    displayNotify_ = RegisterPowerSettingNotification(window, &kSessionDisplayStatus, DEVICE_NOTIFY_WINDOW_HANDLE);
    sessionRegistered_ = WTSRegisterSessionNotification(window, NOTIFY_FOR_THIS_SESSION) != FALSE;

    // Registrations that did succeed are kept; the caller decides how to report the failure.
    return displayNotify_ != nullptr && sessionRegistered_;
}

void PowerEvents::Unregister()
{
    if (displayNotify_ != nullptr) {
        UnregisterPowerSettingNotification(displayNotify_);
        displayNotify_ = nullptr;
    }
    if (sessionRegistered_) {
        WTSUnRegisterSessionNotification(window_);
        sessionRegistered_ = false;
    }
    window_ = nullptr;
}

std::optional<LRESULT> PowerEvents::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
{
    try {
        switch (message) {
        case WM_POWERBROADCAST:
            return HandlePowerBroadcast(wParam, lParam);
        case WM_WTSSESSION_CHANGE: {
            const auto code = static_cast<std::uint32_t>(wParam);
            if (const std::optional<bool> locked = LockedForSessionEvent(code)) {
                ReportActivity(activity_.setLocked(*locked), ClockReason::Lock, code);
            }
            // The lock state is not ours alone; other handlers must see it too.
            return std::nullopt;
        }
        default:
            return std::nullopt;
        }
    } catch (...) {
        // A window procedure must not throw; the failed callback is dropped.
        return std::nullopt;
    }
}

std::optional<LRESULT> PowerEvents::HandlePowerBroadcast(WPARAM wParam, LPARAM lParam)
{
    const auto pbt = static_cast<std::uint32_t>(wParam);
    if (const std::optional<bool> suspended = SuspendedForPowerEvent(pbt)) {
        // Suspend is not ours alone, and the automatic resume is sent on every resume. The clock restarts
        // only if no other reason remains.
        ReportActivity(activity_.setSuspended(*suspended), ClockReason::Suspend, pbt);
        return std::nullopt;
    }
    if (wParam != static_cast<WPARAM>(PBT_POWERSETTINGCHANGE) || lParam == 0) {
        return std::nullopt;
    }

    const auto* setting = reinterpret_cast<const POWERBROADCAST_SETTING*>(lParam);
    if (setting->DataLength != static_cast<DWORD>(sizeof(DWORD))) {
        return std::nullopt;
    }

    if (SameGuid(setting->PowerSetting, kSessionDisplayStatus)) {
        // The initial value that RegisterPowerSettingNotification delivers takes the same path as later values.
        const DWORD status = ReadPowerValue(setting);
        const std::optional<bool> off = DisplayOffForStatus(status);
        if (!off) {
            return std::nullopt;
        }
        ReportActivity(activity_.setDisplayOff(*off), ClockReason::Display, status);
        return static_cast<LRESULT>(TRUE);
    }

    return std::nullopt;
}

void PowerEvents::ReportActivity(bool changed, ClockReason reason, std::uint32_t code)
{
    // The tracker reports a change only when the paused state flips; repeats are silent.
    if (changed && callbacks_.OnActivityChanged) {
        callbacks_.OnActivityChanged(ActivityChange{activity_.paused(), reason, code});
    }
}

}  // namespace vitalis::host
