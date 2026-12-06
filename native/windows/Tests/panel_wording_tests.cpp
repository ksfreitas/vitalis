// Tests for the pure rules of the Temperature and Battery panels (Vitalis/Panels/PanelWording.h): the
// charging words, the inverted battery rule, the battery and temperature number labels, the reason words and
// the view an unavailable module shows. The rules map codes to generated string ids,
// so the tests compare ids; the words themselves are checked by strings_parity_tests.cpp.
#include "TestHarness.h"

#include "StringIds.h"
#include "Vitalis/Panels/PanelWording.h"

#include <cstdint>
#include <string_view>

namespace {

namespace str = vitalis::strings;
namespace panels = vitalis::panels;

}  // namespace

TEST(panel_wording_charging_codes_map_to_words)
{
    CHECK_EQ(panels::ChargingWordId("charging"), static_cast<unsigned>(str::IDS_PANEL_BAT_CHARGING));
    CHECK_EQ(panels::ChargingWordId("on_ac"), static_cast<unsigned>(str::IDS_PANEL_BAT_ON_AC));
    CHECK_EQ(panels::ChargingWordId("on_battery"), static_cast<unsigned>(str::IDS_PANEL_BAT_ON_BATTERY));
    // A code the shell does not know gives no word, so the subtitle stays empty.
    CHECK_EQ(panels::ChargingWordId("unplugged"), 0u);
    CHECK_EQ(panels::ChargingWordId(""), 0u);
}

TEST(panel_wording_coded_entries_pick_the_word_by_key)
{
    // A subtitle entry with a code is worded by its key: the battery state. Other keys have no word.
    CHECK_EQ(panels::CodeWordId("charging", "on_ac"), static_cast<unsigned>(str::IDS_PANEL_BAT_ON_AC));
    CHECK_EQ(panels::CodeWordId("frequency", "rain"), 0u);
}

TEST(panel_wording_battery_rule_is_inverted_at_or_below)
{
    // Battery alerts fire at or below the limits (FR-008), the opposite of the other modules. The rule row names
    // that direction in words, because the panel does not receive the limits.
    CHECK_EQ(panels::BatteryRuleLabelId(), static_cast<unsigned>(str::IDS_PANEL_BAT_RULE_LABEL));
    CHECK_EQ(panels::BatteryRuleValueId(), static_cast<unsigned>(str::IDS_PANEL_BAT_RULE_AT_OR_BELOW));
    CHECK(panels::BatteryRuleValueId() != static_cast<unsigned>(str::IDS_STATE_WARNING));
    CHECK(panels::BatteryRuleValueId() != static_cast<unsigned>(str::IDS_STATE_CRITICAL));
}

TEST(panel_wording_battery_number_labels_time_remaining_and_rule)
{
    CHECK_EQ(panels::BatteryNumberLabelId(std::string_view("time_remaining")),
             static_cast<unsigned>(str::IDS_PANEL_BAT_TIME_REMAINING));
    CHECK_EQ(panels::BatteryNumberLabelId(std::string_view("alert_rule")),
             static_cast<unsigned>(str::IDS_PANEL_BAT_RULE_LABEL));
    CHECK_EQ(panels::BatteryNumberLabelId(std::string_view("voltage")), 0u);
}

TEST(panel_wording_temperature_zone_labels_number_the_zones)
{
    CHECK_EQ(panels::ZoneLabelId(0), static_cast<unsigned>(str::IDS_PANEL_TMP_ZONE_1));
    CHECK_EQ(panels::ZoneLabelId(7), static_cast<unsigned>(str::IDS_PANEL_TMP_ZONE_8));
    // The panel has labels for eight zones; a ninth zone is left out of the numbers.
    CHECK_EQ(panels::ZoneLabelId(8), 0u);
}

TEST(panel_wording_reason_codes_map_to_reason_strings)
{
    CHECK_EQ(panels::ReasonWordId(1), static_cast<unsigned>(str::IDS_REASON_NO_HARDWARE));
    CHECK_EQ(panels::ReasonWordId(2), static_cast<unsigned>(str::IDS_REASON_NO_SENSOR));
    CHECK_EQ(panels::ReasonWordId(3), static_cast<unsigned>(str::IDS_REASON_NEEDS_PERF_LOG_USERS));
    CHECK_EQ(panels::ReasonWordId(4), static_cast<unsigned>(str::IDS_REASON_UNSUPPORTED_OS));
    CHECK_EQ(panels::ReasonWordId(5), static_cast<unsigned>(str::IDS_REASON_DISK_DISCONNECTED));
    CHECK_EQ(panels::ReasonWordId(6), static_cast<unsigned>(str::IDS_REASON_OFFLINE));
    CHECK_EQ(panels::ReasonWordId(7), static_cast<unsigned>(str::IDS_REASON_NOT_CONFIGURED));
    CHECK_EQ(panels::ReasonWordId(8), static_cast<unsigned>(str::IDS_REASON_DRIVER_MISSING_FIELD));
    // No reason, or a code this shell does not know: the generic unavailable word.
    CHECK_EQ(panels::ReasonWordId(0), static_cast<unsigned>(str::IDS_STATE_UNAVAILABLE));
    CHECK_EQ(panels::ReasonWordId(9), static_cast<unsigned>(str::IDS_STATE_UNAVAILABLE));
}

TEST(panel_wording_unavailable_view_only_for_state_three)
{
    // VtState: 0 normal, 1 warning, 2 critical, 3 unavailable, 4 no thresholds.
    CHECK(panels::ViewFor(0) == panels::PanelView::Details);
    CHECK(panels::ViewFor(1) == panels::PanelView::Details);
    CHECK(panels::ViewFor(2) == panels::PanelView::Details);
    CHECK(panels::ViewFor(3) == panels::PanelView::Unavailable);
    CHECK(panels::ViewFor(4) == panels::PanelView::Details);
}
