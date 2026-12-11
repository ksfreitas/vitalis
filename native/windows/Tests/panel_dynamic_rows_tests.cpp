// Tests of the dynamic rows of a card (Platform/PanelRules: DynamicRowsOf, DynamicRowsWithSummary and BuildDynamicNumberRows)
// and of the "kind" and "sum" members of a numbers entry (Platform/CoreJson). The rows of a prefix keep the order of the data,
// the cap sets the rows shown at once while the total is still reported, and DynamicRowsOf leaves the power summary keys out.
#include "TestHarness.h"

#include "Platform/CoreJson.h"
#include "Platform/PanelRules.h"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace {

using vitalis::DynamicRows;
using vitalis::PanelText;

// A numbers entry with a key and a text only.
PanelText Entry(const std::string& key, const std::string& text)
{
    PanelText entry;
    entry.key = key;
    entry.text = text;
    return entry;
}

// A Temperature panel as the core sends it: the zones with their kind, a fan, the power rows and the power total.
constexpr const char* kTemperatureJson = R"json({
  "module": "tmp",
  "hero": {"value": 71.4, "text": "71", "unit": 4, "state": 0},
  "numbers": [
    {"key": "zone_0", "text": "71", "label": "amd:tctl", "kind": "cpu"},
    {"key": "zone_1", "text": "68", "label": "amd:ccd1", "kind": "cpu_die"},
    {"key": "zone_2", "text": "45", "label": "ite:8689:temp2", "kind": "board"},
    {"key": "fan_0", "text": "1204 rpm", "label": "ite:8689:fan1"},
    {"key": "power_0", "text": "212 W", "label": "gpu:1"},
    {"key": "power_1", "text": "60.6 W", "label": "cpu:package"},
    {"key": "power_total", "text": "272.6 W", "sum": true}
  ]
})json";

// Members of the wrong type: the kind is left empty and the sum is false; the entry is still read.
constexpr const char* kLenientJson = R"json({
  "module": "tmp",
  "hero": {"text": "71"},
  "numbers": [{"key": "zone_0", "text": "71", "kind": 3, "sum": "yes"}]
})json";

}  // namespace

TEST(panel_dynamic_rows_keep_the_order_of_the_data)
{
    const std::vector<PanelText> numbers = {Entry("zone_2", "45"), Entry("user", "16"), Entry("zone_0", "71"),
                                            Entry("zone_1", "68")};
    const DynamicRows rows = vitalis::DynamicRowsOf(numbers, "zone_", 14);
    CHECK_EQ(rows.entries.size(), static_cast<std::size_t>(3));
    if (rows.entries.size() == 3) {
        CHECK_EQ(rows.entries[0].key, std::string("zone_2"));
        CHECK_EQ(rows.entries[1].key, std::string("zone_0"));
        CHECK_EQ(rows.entries[2].key, std::string("zone_1"));
    }
}

TEST(panel_dynamic_rows_cap_limits_the_rows_shown_and_keeps_the_total)
{
    const std::vector<PanelText> numbers = {Entry("zone_0", "71"), Entry("zone_1", "68"), Entry("zone_2", "45"),
                                            Entry("zone_3", "41"), Entry("fan_0", "1204 rpm")};
    const DynamicRows capped = vitalis::DynamicRowsOf(numbers, "zone_", 2);
    CHECK_EQ(capped.total, static_cast<std::size_t>(4));
    CHECK_EQ(capped.shown, static_cast<std::size_t>(2));
    CHECK(capped.scrolls);
    // Every matching row is kept, so the card can scroll the rows past the cap.
    CHECK_EQ(capped.entries.size(), static_cast<std::size_t>(4));

    const DynamicRows fits = vitalis::DynamicRowsOf(numbers, "zone_", 4);
    CHECK_EQ(fits.total, static_cast<std::size_t>(4));
    CHECK_EQ(fits.shown, static_cast<std::size_t>(4));
    CHECK(!fits.scrolls);

    const DynamicRows none = vitalis::DynamicRowsOf(numbers, "power_", 8);
    CHECK_EQ(none.total, static_cast<std::size_t>(0));
    CHECK_EQ(none.shown, static_cast<std::size_t>(0));
    CHECK(!none.scrolls);
}

TEST(panel_dynamic_rows_power_summary_keys_are_not_rows)
{
    std::vector<PanelText> numbers = {Entry("power_0", "212 W"), Entry("power_1", "60.6 W"),
                                      Entry("power_total", "272.6 W"), Entry("power_system", "95 W")};
    numbers[2].sum = true;

    const DynamicRows rows = vitalis::DynamicRowsOf(numbers, "power_", 8);
    CHECK_EQ(rows.total, static_cast<std::size_t>(2));
    CHECK_EQ(rows.shown, static_cast<std::size_t>(2));
    if (rows.entries.size() == 2) {
        CHECK_EQ(rows.entries[0].key, std::string("power_0"));
        CHECK_EQ(rows.entries[1].key, std::string("power_1"));
    }
}

TEST(panel_dynamic_rows_label_comes_from_the_callback)
{
    const std::vector<PanelText> entries = {Entry("zone_0", "71")};
    PanelText zone = entries[0];
    zone.label = "amd:tctl";
    const std::vector<PanelText> withLabel = {zone};

    const std::vector<vitalis::panel::NumberRow> rows = vitalis::BuildDynamicNumberRows(
        withLabel, [](const PanelText&) { return std::wstring(L"Processor"); });
    CHECK_EQ(rows.size(), static_cast<std::size_t>(1));
    if (rows.size() == 1) {
        CHECK_EQ(rows[0].label, std::wstring(L"Processor"));
        CHECK_EQ(rows[0].value, std::wstring(L"71"));
        // The detail is the raw name the core sent with the entry.
        CHECK_EQ(rows[0].detail, std::wstring(L"amd:tctl"));
    }

    // Without a callback the raw name is the label.
    const std::vector<vitalis::panel::NumberRow> raw = vitalis::BuildDynamicNumberRows(withLabel, nullptr);
    CHECK_EQ(raw.size(), static_cast<std::size_t>(1));
    if (raw.size() == 1) {
        CHECK_EQ(raw[0].label, std::wstring(L"amd:tctl"));
    }
}

TEST(panel_dynamic_rows_kind_and_sum_are_parsed_from_json)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kTemperatureJson);
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK_EQ(data->numbers.size(), static_cast<std::size_t>(7));
    if (data->numbers.size() != 7) {
        return;
    }
    CHECK_EQ(data->numbers[0].kind, std::string("cpu"));
    CHECK_EQ(data->numbers[1].kind, std::string("cpu_die"));
    CHECK_EQ(data->numbers[2].kind, std::string("board"));
    CHECK(data->numbers[3].kind.empty());  // a fan has no kind
    CHECK(!data->numbers[0].sum);
    CHECK_EQ(data->numbers[6].key, std::string("power_total"));
    CHECK(data->numbers[6].sum);
}

TEST(panel_dynamic_rows_kind_and_sum_of_another_type_are_lenient)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kLenientJson);
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK_EQ(data->numbers.size(), static_cast<std::size_t>(1));
    if (data->numbers.size() == 1) {
        CHECK(data->numbers[0].kind.empty());
        CHECK(!data->numbers[0].sum);
        CHECK_EQ(data->numbers[0].text, std::string("71"));
    }
}

TEST(panel_dynamic_rows_summary_rows_keep_the_data_order_and_scroll_with_them)
{
    // The core sorts the power entries by watts, largest first; the total (a sum of parts) leads its components; the system
    // power, a whole-machine figure, leads when it is larger.
    std::vector<PanelText> numbers = {Entry("power_total", "272.6 W"), Entry("power_0", "212 W"), Entry("power_1", "60.6 W"),
                                      Entry("power_system", "55 W")};
    numbers[0].sum = true;

    // The rows keep the order of the data, and the summary keys count in the total.
    const DynamicRows rows = vitalis::DynamicRowsWithSummary(numbers, "power_", 8, true);
    CHECK_EQ(rows.total, static_cast<std::size_t>(4));
    CHECK_EQ(rows.shown, static_cast<std::size_t>(4));
    CHECK(!rows.scrolls);
    if (rows.entries.size() == 4) {
        CHECK_EQ(rows.entries[0].key, std::string("power_total"));
        CHECK(rows.entries[0].sum);
        CHECK_EQ(rows.entries[1].key, std::string("power_0"));
        CHECK_EQ(rows.entries[2].key, std::string("power_1"));
        CHECK_EQ(rows.entries[3].key, std::string("power_system"));
    }

    // Past the cap the card scrolls the summary rows too.
    const DynamicRows capped = vitalis::DynamicRowsWithSummary(numbers, "power_", 3, true);
    CHECK_EQ(capped.total, static_cast<std::size_t>(4));
    CHECK_EQ(capped.shown, static_cast<std::size_t>(3));
    CHECK(capped.scrolls);

    // Without the flag the card has its prefix rows only, as DynamicRowsOf gives.
    const DynamicRows plain = vitalis::DynamicRowsWithSummary(numbers, "power_", 8, false);
    CHECK_EQ(plain.total, static_cast<std::size_t>(2));
    if (plain.entries.size() == 2) {
        CHECK_EQ(plain.entries[0].key, std::string("power_0"));
        CHECK_EQ(plain.entries[1].key, std::string("power_1"));
    }
}

TEST(panel_dynamic_rows_system_power_that_leads_stays_first)
{
    // The system power is a whole-machine figure that can be larger than the total. The card keeps the data order, so it
    // leads here.
    std::vector<PanelText> numbers = {Entry("power_system", "95 W"), Entry("power_total", "80 W"), Entry("power_0", "60 W"),
                                      Entry("power_1", "20 W")};
    numbers[1].sum = true;
    const DynamicRows rows = vitalis::DynamicRowsWithSummary(numbers, "power_", 8, true);
    CHECK_EQ(rows.total, static_cast<std::size_t>(4));
    if (rows.entries.size() == 4) {
        CHECK_EQ(rows.entries[0].key, std::string("power_system"));
        CHECK_EQ(rows.entries[1].key, std::string("power_total"));
        CHECK_EQ(rows.entries[2].key, std::string("power_0"));
        CHECK_EQ(rows.entries[3].key, std::string("power_1"));
    }
}

TEST(panel_dynamic_rows_summary_rows_stay_between_components_where_the_data_puts_them)
{
    // The system power sits between two components in the data, and the card keeps it there.
    std::vector<PanelText> numbers = {Entry("power_total", "272.6 W"), Entry("power_0", "212 W"),
                                      Entry("power_system", "95 W"), Entry("power_1", "60.6 W")};
    numbers[0].sum = true;
    const DynamicRows rows = vitalis::DynamicRowsWithSummary(numbers, "power_", 8, true);
    CHECK_EQ(rows.total, static_cast<std::size_t>(4));
    if (rows.entries.size() == 4) {
        CHECK_EQ(rows.entries[0].key, std::string("power_total"));
        CHECK_EQ(rows.entries[1].key, std::string("power_0"));
        CHECK_EQ(rows.entries[2].key, std::string("power_system"));
        CHECK_EQ(rows.entries[3].key, std::string("power_1"));
    }
}

TEST(panel_dynamic_rows_summary_adds_only_the_keys_the_data_has)
{
    // A system power alone is a row of the card.
    const std::vector<PanelText> systemOnly = {Entry("power_system", "95 W")};
    CHECK_EQ(vitalis::DynamicRowsWithSummary(systemOnly, "power_", 8, true).total, static_cast<std::size_t>(1));

    // Zones alone leave the power card with no rows, so the card is not drawn.
    const std::vector<PanelText> zonesOnly = {Entry("zone_0", "71")};
    CHECK_EQ(vitalis::DynamicRowsWithSummary(zonesOnly, "power_", 8, true).total, static_cast<std::size_t>(0));
}

TEST(panel_dynamic_rows_zone_card_caps_fourteen_rows_and_scrolls)
{
    std::vector<PanelText> zones;
    for (int zone = 0; zone < 16; ++zone) {
        zones.push_back(Entry("zone_" + std::to_string(zone), "40"));
    }
    const DynamicRows rows = vitalis::DynamicRowsWithSummary(zones, "zone_", 14, false);
    CHECK_EQ(rows.total, static_cast<std::size_t>(16));
    CHECK_EQ(rows.shown, static_cast<std::size_t>(14));
    CHECK(rows.scrolls);
}

TEST(panel_dynamic_rows_card_detail_comes_from_its_callback)
{
    std::vector<PanelText> entries = {Entry("zone_0", "68"), Entry("zone_1", "45")};
    entries[0].label = "amd:ccd1";
    entries[1].label = "\\_tz.tz10";

    // With a detail callback, the detail is the callback's text: a row whose text is empty has no secondary text.
    const std::vector<vitalis::panel::NumberRow> rows = vitalis::BuildDynamicCardRows(
        entries, nullptr,
        [](const PanelText& entry) { return entry.label == "amd:ccd1" ? std::wstring(L"amd:ccd1") : std::wstring(); });
    CHECK_EQ(rows.size(), static_cast<std::size_t>(2));
    if (rows.size() == 2) {
        CHECK_EQ(rows[0].label, std::wstring(L"amd:ccd1"));
        CHECK_EQ(rows[0].detail, std::wstring(L"amd:ccd1"));
        CHECK(rows[1].detail.empty());
    }

    // Without a detail callback the raw name is the detail, as BuildDynamicNumberRows gives.
    const std::vector<vitalis::panel::NumberRow> raw = vitalis::BuildDynamicCardRows(entries, nullptr, nullptr);
    if (raw.size() == 2) {
        CHECK_EQ(raw[1].detail, std::wstring(L"\\_tz.tz10"));
    }
}

// The temperature cards give a sensor row no secondary text (Vitalis/Panels/TemperaturePanelContent.cpp): a recognized id is drawn
// with its words, and an unrecognized id (an ACPI name) is the label already. Both rows have an empty detail.
TEST(panel_dynamic_rows_sensor_rows_have_no_secondary_text)
{
    std::vector<PanelText> entries = {Entry("zone_0", "71"), Entry("zone_1", "45")};
    entries[0].label = "amd:tctl";
    entries[1].label = "\\_tz.tz10";

    // The label callback gives the words of a recognized id and the raw name of an unrecognized one.
    const std::vector<vitalis::panel::NumberRow> rows = vitalis::BuildDynamicCardRows(
        entries,
        [](const PanelText& entry) {
            return entry.label == "amd:tctl" ? std::wstring(L"Processor") : std::wstring(L"\\_tz.tz10");
        },
        [](const PanelText&) { return std::wstring(); });
    CHECK_EQ(rows.size(), static_cast<std::size_t>(2));
    if (rows.size() == 2) {
        CHECK_EQ(rows[0].label, std::wstring(L"Processor"));
        CHECK(rows[0].detail.empty());
        CHECK_EQ(rows[1].label, std::wstring(L"\\_tz.tz10"));
        CHECK(rows[1].detail.empty());
    }
}

TEST(panel_dynamic_rows_power_and_fans_come_from_an_unavailable_hero)
{
    // The unavailable hero (state 3, reason 2) keeps the fans and the power that the core sends: those cards are drawn below
    // the reason, and no zone card is.
    constexpr const char* kUnavailableJson = R"json({
  "module": "tmp",
  "hero": {"value": null, "text": "—", "state": 3, "reason": 2},
  "numbers": [
    {"key": "fan_0", "text": "1204 rpm", "label": "ite:8689:fan1"},
    {"key": "power_0", "text": "212 W", "label": "gpu:1"},
    {"key": "power_total", "text": "212 W", "sum": true}
  ]
})json";
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kUnavailableJson);
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK(data->hero.state == 3);
    CHECK_EQ(vitalis::DynamicRowsWithSummary(data->numbers, "fan_", 4, false).total, static_cast<std::size_t>(1));
    CHECK_EQ(vitalis::DynamicRowsWithSummary(data->numbers, "power_", 8, true).total, static_cast<std::size_t>(2));
    CHECK_EQ(vitalis::DynamicRowsWithSummary(data->numbers, "zone_", 14, false).total, static_cast<std::size_t>(0));
}
