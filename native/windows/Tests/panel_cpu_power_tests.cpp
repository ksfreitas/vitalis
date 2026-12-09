// Tests of the power number of the CPU panel (Vitalis/Panels/CpuPanelContent.cpp). The panel draws its numbers with
// BuildNumberRows: a number is a row when the core sends its key, and no row when it does not. The spec list of the panel
// is local to its file, so these tests check the rule with the same key and string id as the panel's last two numbers.
#include "TestHarness.h"

#include "Platform/CoreJson.h"
#include "Platform/PanelRules.h"
#include "StringIds.h"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace {

namespace str = vitalis::strings;

// The label of a row names the string id it stands for, so a test can see which label a row took.
std::wstring LabelFor(unsigned id)
{
    return L"label " + std::to_wstring(id);
}

}  // namespace

// The CPU numbers end with the temperature and then the power. The core's power text is the value of the power row.
TEST(cpu_power_row_follows_the_temperature_and_shows_the_core_text)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "cpu", "hero": {"value": 12, "text": "12%", "state": 0},
 "numbers": [{"key": "temperature", "text": "58 C"}, {"key": "power", "text": "60,6 W"}]})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    const std::vector<vitalis::NumberSpec> numbers = {
        vitalis::NumberSpec{"temperature", str::IDS_PANEL_NUMBER_TEMPERATURE},
        vitalis::NumberSpec{"power", str::IDS_PANEL_NUMBER_POWER}};
    const std::vector<vitalis::panel::NumberRow> rows = vitalis::BuildNumberRows(numbers, data->numbers, LabelFor);
    CHECK_EQ(rows.size(), std::size_t{2});
    if (rows.size() == 2) {
        CHECK(rows[0].label == LabelFor(str::IDS_PANEL_NUMBER_TEMPERATURE));
        CHECK(rows[1].label == LabelFor(str::IDS_PANEL_NUMBER_POWER));
        CHECK(rows[1].value == L"60,6 W");
    }
}

// Without a power entry from the core the CPU card has no power row, and the other rows stay.
TEST(cpu_power_row_is_absent_without_the_core_power)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "cpu", "hero": {"value": 12, "text": "12%", "state": 0},
 "numbers": [{"key": "temperature", "text": "58 C"}]})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK(vitalis::FindText(data->numbers, "power") == nullptr);
    const std::vector<vitalis::NumberSpec> numbers = {
        vitalis::NumberSpec{"temperature", str::IDS_PANEL_NUMBER_TEMPERATURE},
        vitalis::NumberSpec{"power", str::IDS_PANEL_NUMBER_POWER}};
    const std::vector<vitalis::panel::NumberRow> rows = vitalis::BuildNumberRows(numbers, data->numbers, LabelFor);
    CHECK_EQ(rows.size(), std::size_t{1});
    if (rows.size() == 1) {
        CHECK(rows[0].label == LabelFor(str::IDS_PANEL_NUMBER_TEMPERATURE));
    }
}
