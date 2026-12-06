#pragma once
// Pure rules of the Temperature and Battery panels: the string ids of the codes the core sends, the labels
// of the numbers the shell adds, and the view an unavailable module shows. Header only, with no window and no
// Direct2D, so tests.exe can compile it (Tests/panel_wording_tests.cpp). It needs only the generated string ids.
//
// The code tables are in crates/vitalis-core/src/panel.rs and contracts.md: subtitle codes "charging", "on_ac" and
// "on_battery"; reason codes 1 to 8 (vitalis_sensors::Reason); and VtState 3 for an unavailable module.

#include "StringIds.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace vitalis::panels {

// VtState of an unavailable module.
inline constexpr std::uint8_t kUnavailableState = 3;

// Keys of the numbers that the Battery panel shows. The core sends time_remaining; the shell adds the alert row.
inline constexpr std::string_view kBatteryTimeKey = "time_remaining";
inline constexpr std::string_view kBatteryRuleKey = "alert_rule";

// The Temperature panel labels the zones zone_0 ... zone_7. A zone beyond these is left out of the numbers.
inline constexpr std::size_t kZoneLabelCount = 8;

// What the panel body shows: the details (value, state, numbers and history) or the unavailable view (the reason).
enum class PanelView { Details, Unavailable };

inline PanelView ViewFor(std::uint8_t heroState)
{
    return heroState == kUnavailableState ? PanelView::Unavailable : PanelView::Details;
}

// The word of a battery charging code ("charging", "on_ac", "on_battery"). Zero for any other code.
inline unsigned ChargingWordId(std::string_view code)
{
    if (code == "charging") {
        return strings::IDS_PANEL_BAT_CHARGING;
    }
    if (code == "on_ac") {
        return strings::IDS_PANEL_BAT_ON_AC;
    }
    if (code == "on_battery") {
        return strings::IDS_PANEL_BAT_ON_BATTERY;
    }
    return 0;
}

// The battery alert row. Battery alerts are inverted: warning at 20 % or less, critical at 10 % or less, so the
// row names the direction in words ("Alerta: Igual ou abaixo").
inline unsigned BatteryRuleLabelId()
{
    return strings::IDS_PANEL_BAT_RULE_LABEL;
}

inline unsigned BatteryRuleValueId()
{
    return strings::IDS_PANEL_BAT_RULE_AT_OR_BELOW;
}

// The word of a subtitle entry that carries a code instead of text, by its key: "charging" for the battery state.
// Zero for any other key or code.
inline unsigned CodeWordId(std::string_view key, std::string_view code)
{
    if (key == "charging") {
        return ChargingWordId(code);
    }
    return 0;
}

// The label of a battery number by its key. Zero for a key the panel does not label.
inline unsigned BatteryNumberLabelId(std::string_view key)
{
    if (key == kBatteryTimeKey) {
        return strings::IDS_PANEL_BAT_TIME_REMAINING;
    }
    if (key == kBatteryRuleKey) {
        return strings::IDS_PANEL_BAT_RULE_LABEL;
    }
    return 0;
}

// The label of temperature zone number index (0 is the first zone). Zero beyond kZoneLabelCount zones.
inline unsigned ZoneLabelId(std::size_t index)
{
    static constexpr unsigned kZoneIds[kZoneLabelCount] = {
        strings::IDS_PANEL_TMP_ZONE_1, strings::IDS_PANEL_TMP_ZONE_2, strings::IDS_PANEL_TMP_ZONE_3,
        strings::IDS_PANEL_TMP_ZONE_4, strings::IDS_PANEL_TMP_ZONE_5, strings::IDS_PANEL_TMP_ZONE_6,
        strings::IDS_PANEL_TMP_ZONE_7, strings::IDS_PANEL_TMP_ZONE_8,
    };
    return index < kZoneLabelCount ? kZoneIds[index] : 0;
}

// The reason text of an unavailable module (reason.*). Zero (no reason) and unknown codes give the generic
// unavailable word.
inline unsigned ReasonWordId(std::uint8_t reason)
{
    switch (reason) {
    case 1:
        return strings::IDS_REASON_NO_HARDWARE;
    case 2:
        return strings::IDS_REASON_NO_SENSOR;
    case 3:
        return strings::IDS_REASON_NEEDS_PERF_LOG_USERS;
    case 4:
        return strings::IDS_REASON_UNSUPPORTED_OS;
    case 5:
        return strings::IDS_REASON_DISK_DISCONNECTED;
    case 6:
        return strings::IDS_REASON_OFFLINE;
    case 7:
        return strings::IDS_REASON_NOT_CONFIGURED;
    case 8:
        return strings::IDS_REASON_DRIVER_MISSING_FIELD;
    default:
        return strings::IDS_STATE_UNAVAILABLE;
    }
}

}  // namespace vitalis::panels
