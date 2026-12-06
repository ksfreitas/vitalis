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
constexpr GUID kAcDcPowerSource = {
    0x5D3E9A59, 0xE9D5, 0x4B00, {0xA6, 0xBD, 0xFF, 0x34, 0xFF, 0x51, 0x65, 0x48}};
constexpr GUID kBatteryPercentageRemaining = {
    0xA7AD8041, 0xB45A, 0x4CAE, {0x87, 0xA3, 0xEE, 0xCB, 0xB4, 0x68, 0xA9, 0xE1}};

// GUID_ACDC_POWER_SOURCE values: 0 AC, 1 DC (battery), 2 hot (a UPS, source unknown).
constexpr DWORD kPowerAc = 0;
constexpr DWORD kPowerDc = 1;
constexpr DWORD kPowerHot = 2;

// Battery charge is a percentage from 0 to 100.
constexpr DWORD kMaxPercent = 100;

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

    // Optional: a desktop has no battery and may reject the battery registration.
    powerSourceNotify_ = RegisterPowerSettingNotification(window, &kAcDcPowerSource, DEVICE_NOTIFY_WINDOW_HANDLE);
    batteryNotify_ = RegisterPowerSettingNotification(window, &kBatteryPercentageRemaining, DEVICE_NOTIFY_WINDOW_HANDLE);

    // Registrations that did succeed are kept; the caller decides how to report the failure.
    return displayNotify_ != nullptr && sessionRegistered_;
}

void PowerEvents::Unregister()
{
    if (displayNotify_ != nullptr) {
        UnregisterPowerSettingNotification(displayNotify_);
        displayNotify_ = nullptr;
    }
    if (powerSourceNotify_ != nullptr) {
        UnregisterPowerSettingNotification(powerSourceNotify_);
        powerSourceNotify_ = nullptr;
    }
    if (batteryNotify_ != nullptr) {
        UnregisterPowerSettingNotification(batteryNotify_);
        batteryNotify_ = nullptr;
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

    if (SameGuid(setting->PowerSetting, kAcDcPowerSource)) {
        BatteryState next = battery_;
        switch (ReadPowerValue(setting)) {
        case kPowerAc:
            next.onBattery = false;
            break;
        case kPowerDc:
            next.onBattery = true;
            break;
        case kPowerHot:
            // A UPS can run on either source, so the state stays unknown.
            next.onBattery = std::nullopt;
            break;
        default:
            return std::nullopt;
        }
        UpdateBattery(next);
        return static_cast<LRESULT>(TRUE);
    }

    if (SameGuid(setting->PowerSetting, kBatteryPercentageRemaining)) {
        const DWORD percent = ReadPowerValue(setting);
        if (percent > kMaxPercent) {
            return std::nullopt;
        }
        BatteryState next = battery_;
        next.percent = static_cast<std::uint32_t>(percent);
        UpdateBattery(next);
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

void PowerEvents::UpdateBattery(const BatteryState& next)
{
    if (next.onBattery == battery_.onBattery && next.percent == battery_.percent) {
        return;
    }
    battery_ = next;
    if (callbacks_.OnBatteryChanged) {
        const BatteryState snapshot = battery_;
        callbacks_.OnBatteryChanged(snapshot);
    }
}

}  // namespace vitalis::host
