// Tests for the pure rules of the module panels, now in Platform: the state words and dot roles (PanelWordIds.h,
// PanelRules.h), the limit unit text, the numbers and process rows, the subtitle and the range labels (PanelRules.h,
// PanelWordIds.h), and the UTF-8 conversion they use (Utf8Text.h). The label and word rules compare generated string ids.
// Non-ASCII text is written as \u escapes, so the file is plain ASCII.
#include "TestHarness.h"

#include "Platform/PanelRules.h"
#include "Platform/PanelWordIds.h"
#include "Platform/Utf8Text.h"
#include "StringIds.h"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace {

namespace str = vitalis::strings;
namespace panel = vitalis::panel;

// A list entry of the core with a text and no code or flag.
vitalis::PanelText Entry(const char* key, const char* text)
{
    return vitalis::PanelText{key, text, "", std::nullopt};
}

// A label that names the string id it stands for, so a test can see which label a row took.
std::wstring LabelFor(unsigned id)
{
    return L"label " + std::to_wstring(id);
}

}  // namespace

TEST(panel_rules_state_word_ids_name_each_state)
{
    // VtState: 0 normal, 1 warning, 2 critical, 3 unavailable, 4 no thresholds.
    CHECK_EQ(panel::StateWordId(0), static_cast<unsigned>(str::IDS_STATE_NORMAL));
    CHECK_EQ(panel::StateWordId(1), static_cast<unsigned>(str::IDS_STATE_WARNING));
    CHECK_EQ(panel::StateWordId(2), static_cast<unsigned>(str::IDS_STATE_CRITICAL));
    CHECK_EQ(panel::StateWordId(3), static_cast<unsigned>(str::IDS_STATE_UNAVAILABLE));
    CHECK_EQ(panel::StateWordId(4), static_cast<unsigned>(str::IDS_STATE_NO_THRESHOLDS));
}

TEST(panel_rules_state_word_of_unknown_state_is_unavailable)
{
    CHECK_EQ(panel::StateWordId(5), static_cast<unsigned>(str::IDS_STATE_UNAVAILABLE));
    CHECK_EQ(panel::StateWordId(255), static_cast<unsigned>(str::IDS_STATE_UNAVAILABLE));
}

TEST(panel_rules_state_roles_color_the_state_dot)
{
    // Normal, warning and critical have their own status colors; unavailable, no thresholds and unknown codes use ink-muted.
    CHECK(panel::StateRoleOf(0) == panel::StateRole::Ok);
    CHECK(panel::StateRoleOf(1) == panel::StateRole::Warn);
    CHECK(panel::StateRoleOf(2) == panel::StateRole::Crit);
    CHECK(panel::StateRoleOf(3) == panel::StateRole::Muted);
    CHECK(panel::StateRoleOf(4) == panel::StateRole::Muted);
    CHECK(panel::StateRoleOf(9) == panel::StateRole::Muted);
}

TEST(panel_rules_range_label_ids_for_each_index)
{
    CHECK_EQ(panel::RangeLabelId(0), static_cast<unsigned>(str::IDS_PANEL_RANGE_H1));
    CHECK_EQ(panel::RangeLabelId(1), static_cast<unsigned>(str::IDS_PANEL_RANGE_H6));
    CHECK_EQ(panel::RangeLabelId(2), static_cast<unsigned>(str::IDS_PANEL_RANGE_H12));
    CHECK_EQ(panel::RangeLabelId(3), static_cast<unsigned>(str::IDS_PANEL_RANGE_H24));
    CHECK_EQ(panel::RangeLabelId(4), static_cast<unsigned>(str::IDS_PANEL_RANGE_D7));
    // An index outside the five ranges gives the 12 h label.
    CHECK_EQ(panel::RangeLabelId(5), static_cast<unsigned>(str::IDS_PANEL_RANGE_H12));
}

TEST(panel_rules_range_since_label_ids_for_each_index)
{
    CHECK_EQ(panel::RangeSinceLabelId(0), static_cast<unsigned>(str::IDS_PANEL_AXIS_SINCE_H1));
    CHECK_EQ(panel::RangeSinceLabelId(1), static_cast<unsigned>(str::IDS_PANEL_AXIS_SINCE_H6));
    CHECK_EQ(panel::RangeSinceLabelId(2), static_cast<unsigned>(str::IDS_PANEL_AXIS_SINCE_H12));
    CHECK_EQ(panel::RangeSinceLabelId(3), static_cast<unsigned>(str::IDS_PANEL_AXIS_SINCE_H24));
    CHECK_EQ(panel::RangeSinceLabelId(4), static_cast<unsigned>(str::IDS_PANEL_AXIS_SINCE_D7));
    CHECK_EQ(panel::RangeSinceLabelId(5), static_cast<unsigned>(str::IDS_PANEL_AXIS_SINCE_H12));
}

TEST(panel_rules_limit_unit_text_for_percent_celsius_and_unknown)
{
    // VtUnit 1 is a percent and VtUnit 4 is Celsius; any other unit has no limit text.
    CHECK_EQ(vitalis::LimitUnitText(1), std::wstring(L"%"));
    CHECK_EQ(vitalis::LimitUnitText(4), std::wstring(L"\u00b0"));
    CHECK(vitalis::LimitUnitText(0).empty());
    CHECK(vitalis::LimitUnitText(9).empty());
}

TEST(panel_rules_number_rows_follow_the_spec_and_skip_missing_keys)
{
    const std::vector<vitalis::NumberSpec> numbers = {
        vitalis::NumberSpec{"user", 101u}, vitalis::NumberSpec{"system", 102u}, vitalis::NumberSpec{"idle", 103u}};
    // "system" is missing from the data, and "extra" is not in the spec, so it is left out.
    const std::vector<vitalis::PanelText> entries = {Entry("idle", "80%"), Entry("extra", "1"), Entry("user", "16%")};
    const std::vector<panel::NumberRow> rows = vitalis::BuildNumberRows(numbers, entries, LabelFor);
    CHECK_EQ(rows.size(), static_cast<std::size_t>(2));
    CHECK_EQ(rows[0].label, std::wstring(L"label 101"));
    CHECK_EQ(rows[0].value, std::wstring(L"16%"));
    CHECK_EQ(rows[1].label, std::wstring(L"label 103"));
    CHECK_EQ(rows[1].value, std::wstring(L"80%"));
}

TEST(panel_rules_number_rows_are_empty_without_matching_keys)
{
    const std::vector<vitalis::NumberSpec> numbers = {vitalis::NumberSpec{"user", 101u}};
    CHECK(vitalis::BuildNumberRows(numbers, {}, LabelFor).empty());
    const std::vector<vitalis::PanelText> other = {Entry("system", "3%")};
    CHECK(vitalis::BuildNumberRows(numbers, other, LabelFor).empty());
    // A panel without numbers has no rows, whatever the data holds.
    CHECK(vitalis::BuildNumberRows({}, other, LabelFor).empty());
}

// The CPU numbers card is user, system and up time, in that order. Without an uptime entry from the core the card has no
// uptime row, and the rows of the other two keys stay.
TEST(panel_rules_cpu_numbers_end_with_uptime_and_skip_it_when_missing)
{
    const std::vector<vitalis::NumberSpec> numbers = {
        vitalis::NumberSpec{"user", str::IDS_PANEL_NUMBER_USER},
        vitalis::NumberSpec{"system", str::IDS_PANEL_NUMBER_SYSTEM},
        vitalis::NumberSpec{"uptime", str::IDS_PANEL_NUMBER_UPTIME}};
    const std::vector<vitalis::PanelText> withUptime = {Entry("uptime", "1:22:15:20"), Entry("system", "13%"), Entry("user", "33%")};
    const std::vector<panel::NumberRow> rows = vitalis::BuildNumberRows(numbers, withUptime, LabelFor);
    CHECK_EQ(rows.size(), static_cast<std::size_t>(3));
    if (rows.size() == 3) {
        CHECK_EQ(rows[0].label, LabelFor(str::IDS_PANEL_NUMBER_USER));
        CHECK_EQ(rows[1].label, LabelFor(str::IDS_PANEL_NUMBER_SYSTEM));
        CHECK_EQ(rows[2].label, LabelFor(str::IDS_PANEL_NUMBER_UPTIME));
        CHECK_EQ(rows[2].value, std::wstring(L"1:22:15:20"));
    }

    // No uptime entry: the card keeps its user and system rows, and no row carries the uptime label.
    const std::vector<vitalis::PanelText> withoutUptime = {Entry("system", "13%"), Entry("user", "33%")};
    const std::vector<panel::NumberRow> missing = vitalis::BuildNumberRows(numbers, withoutUptime, LabelFor);
    CHECK_EQ(missing.size(), static_cast<std::size_t>(2));
    if (missing.size() == 2) {
        CHECK_EQ(missing[0].label, LabelFor(str::IDS_PANEL_NUMBER_USER));
        CHECK_EQ(missing[1].label, LabelFor(str::IDS_PANEL_NUMBER_SYSTEM));
    }
}

TEST(panel_rules_find_text_returns_the_entry_with_the_key)
{
    const std::vector<vitalis::PanelText> entries = {Entry("user", "16%"), Entry("idle", "80%")};
    const vitalis::PanelText* idle = vitalis::FindText(entries, "idle");
    CHECK(idle != nullptr && idle->text == "80%");
    CHECK(vitalis::FindText(entries, "steal") == nullptr);
    CHECK(vitalis::FindText({}, "user") == nullptr);
}

TEST(panel_rules_has_value_text_rejects_empty_and_em_dash)
{
    CHECK(!vitalis::HasValueText(L""));
    CHECK(!vitalis::HasValueText(L"\u2014"));
    CHECK(vitalis::HasValueText(L"16%"));
    // A zero reading is a value, not a missing one.
    CHECK(vitalis::HasValueText(L"0"));
}

TEST(panel_rules_subtitle_joins_the_non_empty_texts_with_a_middle_dot)
{
    vitalis::PanelData data;
    data.subtitle = {Entry("model", "Ryzen 7"), Entry("empty", ""), Entry("clock", "4,8 GHz")};
    CHECK_EQ(vitalis::SubtitleText(data), std::wstring(L"Ryzen 7 \u00B7 4,8 GHz"));
    // A text that is not valid UTF-8 is left out, the same as an empty one.
    data.subtitle = {Entry("bad", "\xFF"), Entry("only", "1 GB")};
    CHECK_EQ(vitalis::SubtitleText(data), std::wstring(L"1 GB"));
}

TEST(panel_rules_subtitle_is_empty_without_subtitle_entries)
{
    vitalis::PanelData data;
    CHECK(vitalis::SubtitleText(data).empty());
}

TEST(panel_rules_process_views_pad_to_the_reserved_rows)
{
    vitalis::PanelProcess process;
    process.name = "chrome";
    process.value = 50.0;
    process.text = "50%";
    const std::vector<vitalis::PanelProcess> processes = {process};
    const std::vector<panel::ProcessRowView> views = vitalis::BuildProcessViews(processes, true, 4, 4);
    CHECK_EQ(views.size(), static_cast<std::size_t>(4));
    CHECK_EQ(views[0].name, std::wstring(L"chrome"));
    CHECK_EQ(views[0].value, std::wstring(L"50%"));
    // On a percent scale the bar is the value over 100.
    CHECK(views[0].fraction == 0.5f);
    // The reserved rows after the process are empty and draw no bar.
    CHECK(views[1].name.empty() && views[1].value.empty());
    CHECK(views[1].fraction == 0.0f);
    CHECK(views[3].name.empty() && views[3].value.empty());
}

TEST(panel_rules_process_views_of_an_empty_list_are_all_empty_rows)
{
    const std::vector<panel::ProcessRowView> views = vitalis::BuildProcessViews({}, false, 4, 4);
    CHECK_EQ(views.size(), static_cast<std::size_t>(4));
    CHECK(views[0].name.empty() && views[0].value.empty());
}

TEST(panel_rules_utf8_text_converts_and_rejects_invalid_bytes)
{
    CHECK_EQ(vitalis::Utf8ToUtf16("caf\xC3\xA9"), std::wstring(L"caf\u00e9"));
    CHECK(vitalis::Utf8ToUtf16("").empty());
    CHECK(vitalis::Utf8ToUtf16("\xFF").empty());
}
