// Tests for the pure rules of the Temperature panel (Vitalis/Panels/PanelWording.h): the words of the sensor rows (zones,
// fans and power), the label of the power total, the number in the words of a row, the reason words and the view an
// unavailable module shows. The rules map codes to generated string ids, so the tests compare ids; the words themselves
// are checked by strings_parity_tests.cpp.
#include "TestHarness.h"

#include "Platform/SensorNames.h"
#include "StringIds.h"
#include "Vitalis/Panels/PanelWording.h"

#include <cstdint>
#include <string>

namespace {

namespace str = vitalis::strings;
namespace panels = vitalis::panels;

// The string id of the words of a raw sensor id: the id of its key (ClassifySensor), 0 when the id has no key.
unsigned WordsOf(const wchar_t* rawId)
{
    return panels::SensorLabelId(vitalis::ClassifySensor(rawId).key);
}

}  // namespace

TEST(panel_wording_sensor_keys_have_their_words)
{
    CHECK_EQ(panels::SensorLabelId(L"panel.tmp.zone.cpu"), static_cast<unsigned>(str::IDS_PANEL_TMP_ZONE_CPU));
    CHECK_EQ(panels::SensorLabelId(L"panel.tmp.zone.ccd"), static_cast<unsigned>(str::IDS_PANEL_TMP_ZONE_CCD));
    CHECK_EQ(panels::SensorLabelId(L"panel.tmp.zone.board"), static_cast<unsigned>(str::IDS_PANEL_TMP_ZONE_BOARD));
    CHECK_EQ(panels::SensorLabelId(L"panel.tmp.zone.memory"), static_cast<unsigned>(str::IDS_PANEL_TMP_ZONE_MEMORY));
    CHECK_EQ(panels::SensorLabelId(L"panel.tmp.fan"), static_cast<unsigned>(str::IDS_PANEL_TMP_FAN));
    CHECK_EQ(panels::SensorLabelId(L"panel.tmp.power.package"), static_cast<unsigned>(str::IDS_PANEL_TMP_POWER_PACKAGE));
    CHECK_EQ(panels::SensorLabelId(L"panel.tmp.power.cores"), static_cast<unsigned>(str::IDS_PANEL_TMP_POWER_CORES));
    CHECK_EQ(panels::SensorLabelId(L"panel.tmp.power.dram"), static_cast<unsigned>(str::IDS_PANEL_TMP_POWER_DRAM));
    CHECK_EQ(panels::SensorLabelId(L"panel.tmp.power.gpu"), static_cast<unsigned>(str::IDS_PANEL_TMP_POWER_GPU));
    // The key of a row with no label (SensorNameOf) has the generic word.
    CHECK_EQ(panels::SensorLabelId(L"panel.tmp.zone.unnamed"), static_cast<unsigned>(str::IDS_PANEL_TMP_ZONE_UNNAMED));
    // The removed static zone keys and an empty key have no words.
    CHECK_EQ(panels::SensorLabelId(L"panel.tmp.zone_1"), 0u);
    CHECK_EQ(panels::SensorLabelId(L""), 0u);
}

TEST(panel_wording_raw_sensor_ids_reach_their_words)
{
    // Each raw id of contracts.md maps through ClassifySensor to a key that has its words.
    CHECK_EQ(WordsOf(L"amd:tctl"), static_cast<unsigned>(str::IDS_PANEL_TMP_ZONE_CPU));
    CHECK_EQ(WordsOf(L"intel:package"), static_cast<unsigned>(str::IDS_PANEL_TMP_ZONE_CPU));
    CHECK_EQ(WordsOf(L"amd:ccd1"), static_cast<unsigned>(str::IDS_PANEL_TMP_ZONE_CCD));
    CHECK_EQ(WordsOf(L"ite:8689:temp2"), static_cast<unsigned>(str::IDS_PANEL_TMP_ZONE_BOARD));
    CHECK_EQ(WordsOf(L"spd:51"), static_cast<unsigned>(str::IDS_PANEL_TMP_ZONE_MEMORY));
    CHECK_EQ(WordsOf(L"ite:8689:fan1"), static_cast<unsigned>(str::IDS_PANEL_TMP_FAN));
    CHECK_EQ(WordsOf(L"cpu:package"), static_cast<unsigned>(str::IDS_PANEL_TMP_POWER_PACKAGE));
    CHECK_EQ(WordsOf(L"cpu:cores"), static_cast<unsigned>(str::IDS_PANEL_TMP_POWER_CORES));
    CHECK_EQ(WordsOf(L"cpu:dram"), static_cast<unsigned>(str::IDS_PANEL_TMP_POWER_DRAM));
    CHECK_EQ(WordsOf(L"gpu:1"), static_cast<unsigned>(str::IDS_PANEL_TMP_POWER_GPU));
    // An ACPI name has no key, so it has no words: the shell shows the raw name alone.
    CHECK_EQ(WordsOf(L"\\_tz.tz10"), 0u);
}

TEST(panel_wording_power_total_label_follows_the_sum_flag)
{
    // A total that is the sum of the measured parts reads "Total (measured)"; any other total reads "Total".
    CHECK_EQ(panels::PowerTotalLabelId(true), static_cast<unsigned>(str::IDS_PANEL_TMP_POWER_TOTAL_MEASURED));
    CHECK_EQ(panels::PowerTotalLabelId(false), static_cast<unsigned>(str::IDS_PANEL_TMP_POWER_TOTAL));
}

TEST(panel_wording_number_takes_the_place_of_the_placeholder)
{
    CHECK_EQ(panels::WithNumber(L"Processor, CCD {0}", 2), std::wstring(L"Processor, CCD 2"));
    CHECK_EQ(panels::WithNumber(L"Fan {0}", 1), std::wstring(L"Fan 1"));
    // A row without a number (-1), and words without the placeholder, are returned unchanged.
    CHECK_EQ(panels::WithNumber(L"Processor", -1), std::wstring(L"Processor"));
    CHECK_EQ(panels::WithNumber(L"Processor, CCD {0}", -1), std::wstring(L"Processor, CCD {0}"));
    CHECK_EQ(panels::WithNumber(L"Processor", 3), std::wstring(L"Processor"));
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
    // No reason (0) gives the generic unavailable word. Code 9 (needs_elevation) has its own word.
    CHECK_EQ(panels::ReasonWordId(0), static_cast<unsigned>(str::IDS_STATE_UNAVAILABLE));
    CHECK_EQ(panels::ReasonWordId(9), static_cast<unsigned>(str::IDS_REASON_NEEDS_ELEVATION));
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
