// Tests for the pure rules of the module panels, now in Platform: the state words and dot roles (PanelWordIds.h,
// PanelRules.h), the hero value roles and colors, the contrast of the status colors on the surface, the limit unit text,
// the numbers with their detail, the process rows, the subtitle and the range labels (PanelRules.h,
// PanelWordIds.h), and the UTF-8 conversion they use (Utf8Text.h). The label and word rules compare generated string ids.
// Non-ASCII text is written as \u escapes, so the file is plain ASCII.
#include "TestHarness.h"

#include "Platform/PanelRules.h"
#include "Platform/PanelWordIds.h"
#include "Platform/Tokens.h"
#include "Platform/Utf8Text.h"
#include "StringIds.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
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

// WCAG 2 relative luminance of an sRGB color: each channel is linearized, then the channels are weighted.
double RelativeLuminance(const vitalis::tokens::Rgba& color)
{
    const auto linear = [](std::uint8_t channel) {
        const double value = static_cast<double>(channel) / 255.0;
        return value <= 0.03928 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(color.r) + 0.7152 * linear(color.g) + 0.0722 * linear(color.b);
}

// WCAG 2 contrast ratio of two colors, from 1 (no contrast) to 21 (black on white).
double ContrastRatio(const vitalis::tokens::Rgba& a, const vitalis::tokens::Rgba& b)
{
    const double first = RelativeLuminance(a);
    const double second = RelativeLuminance(b);
    return (std::max(first, second) + 0.05) / (std::min(first, second) + 0.05);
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

TEST(panel_rules_state_roles_color_the_hero_value)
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

// The rows follow the count of the setting: the card holds the reserved rows, the processes fill the first maxRows of them,
// and the rows past the processes are empty. Three processes, shown at two and at ten rows.
TEST(panel_rules_process_views_follow_the_row_count)
{
    std::vector<vitalis::PanelProcess> processes;
    for (int i = 0; i < 3; ++i) {
        vitalis::PanelProcess process;
        process.name = "app" + std::to_string(i);
        process.value = 30.0 - 10.0 * i;
        process.text = std::to_string(30 - 10 * i) + "%";
        processes.push_back(process);
    }

    const std::vector<panel::ProcessRowView> two = vitalis::BuildProcessViews(processes, true, 2, 10);
    CHECK_EQ(two.size(), std::size_t{10});
    CHECK(!two[1].name.empty());
    CHECK(two[2].name.empty() && two[2].value.empty());
    CHECK(two[9].name.empty());

    const std::vector<panel::ProcessRowView> ten = vitalis::BuildProcessViews(processes, true, 10, 10);
    CHECK_EQ(ten.size(), std::size_t{10});
    CHECK(!ten[2].name.empty());
    CHECK(ten[3].name.empty() && ten[3].value.empty());
}

TEST(panel_rules_utf8_text_converts_and_rejects_invalid_bytes)
{
    CHECK_EQ(vitalis::Utf8ToUtf16("caf\xC3\xA9"), std::wstring(L"caf\u00e9"));
    CHECK(vitalis::Utf8ToUtf16("").empty());
    CHECK(vitalis::Utf8ToUtf16("\xFF").empty());
}

// The detail of a number is the label of its entry: the raw sensor name a temperature row carries.
TEST(panel_rules_number_row_detail_is_the_entry_label)
{
    const std::vector<vitalis::NumberSpec> numbers = {vitalis::NumberSpec{"temperature", 104u},
                                                      vitalis::NumberSpec{"user", 101u}};
    const std::vector<vitalis::PanelText> entries = {vitalis::PanelText{"temperature", "53", "", std::nullopt, "k10temp Tctl"},
                                                     Entry("user", "16%")};
    const std::vector<panel::NumberRow> rows = vitalis::BuildNumberRows(numbers, entries, LabelFor);
    CHECK_EQ(rows.size(), static_cast<std::size_t>(2));
    if (rows.size() == 2) {
        CHECK_EQ(rows[0].value, std::wstring(L"53"));
        CHECK_EQ(rows[0].detail, std::wstring(L"k10temp Tctl"));
        CHECK(rows[1].detail.empty());
    }
}

// A number whose entry has no label keeps an empty detail.
TEST(panel_rules_number_row_detail_is_empty_without_a_label)
{
    const std::vector<vitalis::NumberSpec> numbers = {vitalis::NumberSpec{"user", 101u}};
    const std::vector<vitalis::PanelText> entries = {Entry("user", "16%")};
    const std::vector<panel::NumberRow> rows = vitalis::BuildNumberRows(numbers, entries, LabelFor);
    CHECK_EQ(rows.size(), static_cast<std::size_t>(1));
    if (rows.size() == 1) {
        CHECK(rows[0].detail.empty());
    }
}

// A sensor row of a labelled entry takes the key and number that ClassifySensor gives its raw id.
TEST(panel_rules_sensor_name_of_a_labelled_row_is_the_classified_id)
{
    const vitalis::PanelText ccd{"zone_1", "61", "", std::nullopt, "amd:ccd2"};
    const vitalis::SensorName name = vitalis::SensorNameOf(ccd);
    CHECK_EQ(name.key, std::wstring(L"panel.tmp.zone.ccd"));
    CHECK_EQ(name.number, 2);
    CHECK_EQ(name.raw, std::wstring(L"amd:ccd2"));
}

// The core sends no label for an unnamed sensor: such an entry has the unnamed key, so its row never has an empty label.
TEST(panel_rules_sensor_name_of_an_entry_without_a_label_is_the_unnamed_key)
{
    const vitalis::SensorName name = vitalis::SensorNameOf(Entry("zone_1", "61"));
    CHECK_EQ(name.key, std::wstring(L"panel.tmp.zone.unnamed"));
    CHECK_EQ(name.number, -1);
    CHECK(name.raw.empty());
}

// A label that is not valid UTF-8 converts to no text, so the entry is unnamed as well.
TEST(panel_rules_sensor_name_of_an_invalid_label_is_the_unnamed_key)
{
    const vitalis::PanelText broken{"zone_1", "61", "", std::nullopt, "\xFF"};
    CHECK_EQ(vitalis::SensorNameOf(broken).key, std::wstring(L"panel.tmp.zone.unnamed"));
}

// An ACPI name has no key: it stays the raw label of the row, and the row is not the unnamed one.
TEST(panel_rules_sensor_name_of_an_acpi_label_keeps_the_raw_name)
{
    const vitalis::PanelText acpi{"zone_2", "44", "", std::nullopt, "\\_tz.tz10"};
    const vitalis::SensorName name = vitalis::SensorNameOf(acpi);
    CHECK(name.key.empty());
    CHECK_EQ(name.raw, std::wstring(L"\\_tz.tz10"));
}

// VtState 0 (normal) and 4 (no thresholds) take ink, 1 and 2 the warning and critical colors, and 3 (unavailable) and
// unknown codes the muted ink.
TEST(panel_rules_hero_value_roles_for_each_state)
{
    CHECK(panel::HeroValueRole(0) == panel::StateRole::Ink);
    CHECK(panel::HeroValueRole(1) == panel::StateRole::Warn);
    CHECK(panel::HeroValueRole(2) == panel::StateRole::Crit);
    CHECK(panel::HeroValueRole(3) == panel::StateRole::Muted);
    CHECK(panel::HeroValueRole(4) == panel::StateRole::Ink);
    CHECK(panel::HeroValueRole(9) == panel::StateRole::Muted);
}

// Each hero role names the theme field of its color, so the drawing reads the field the table gives.
TEST(panel_rules_hero_value_colors_name_the_theme_fields)
{
    CHECK(panel::HeroValueColorField(panel::StateRole::Ink) == &vitalis::tokens::ThemeColors::kInk);
    CHECK(panel::HeroValueColorField(panel::StateRole::Ok) == &vitalis::tokens::ThemeColors::kInk);
    CHECK(panel::HeroValueColorField(panel::StateRole::Warn) == &vitalis::tokens::ThemeColors::kStatusWarn);
    CHECK(panel::HeroValueColorField(panel::StateRole::Crit) == &vitalis::tokens::ThemeColors::kStatusCrit);
    CHECK(panel::HeroValueColorField(panel::StateRole::Muted) == &vitalis::tokens::ThemeColors::kInkMuted);
}

// The hero value draws the warning and critical colors on the panel surface, so each pair must reach the
// 3:1 contrast of large text (WCAG 2) in both themes. A failure here means a token pair needs a design decision.
TEST(panel_rules_status_colors_reach_three_to_one_on_the_surface)
{
    const panel::ThemeColorField warnField = panel::HeroValueColorField(panel::StateRole::Warn);
    const panel::ThemeColorField critField = panel::HeroValueColorField(panel::StateRole::Crit);
    const vitalis::tokens::ThemeColors* const themes[] = {&vitalis::tokens::kLight, &vitalis::tokens::kDark};
    for (const vitalis::tokens::ThemeColors* theme : themes) {
        CHECK(ContrastRatio(theme->*warnField, theme->kSurface) >= 3.0);
        CHECK(ContrastRatio(theme->*critField, theme->kSurface) >= 3.0);
    }
}

// The Health row of a disk: a verified disk shows the endurance left, and a failing disk always shows a critical row.
TEST(panel_rules_disk_health_row_of_a_verified_disk_shows_the_endurance_left)
{
    const vitalis::DiskHealthRow row = vitalis::DiskHealthRowFor(1, 3);
    CHECK(row.show);
    CHECK(!row.critical);
    CHECK_EQ(row.remainingPercent, 97);
}

TEST(panel_rules_disk_health_row_of_a_verified_disk_without_percentage_is_absent)
{
    const vitalis::DiskHealthRow row = vitalis::DiskHealthRowFor(1, -1);
    CHECK(!row.show);
    CHECK(!row.critical);
}

// The endurance left is 100 minus the used percent, kept within 0 to 100.
TEST(panel_rules_disk_health_row_clamps_the_endurance_left)
{
    CHECK_EQ(vitalis::DiskHealthRowFor(1, 0).remainingPercent, 100);
    CHECK_EQ(vitalis::DiskHealthRowFor(1, 100).remainingPercent, 0);
    CHECK_EQ(vitalis::DiskHealthRowFor(1, 140).remainingPercent, 0);
}

TEST(panel_rules_disk_health_row_of_a_failing_disk_is_critical)
{
    const vitalis::DiskHealthRow row = vitalis::DiskHealthRowFor(2, 3);
    CHECK(row.show);
    CHECK(row.critical);
    CHECK_EQ(row.remainingPercent, 97);
}

TEST(panel_rules_disk_health_row_of_a_failing_disk_without_percentage_is_the_word)
{
    const vitalis::DiskHealthRow row = vitalis::DiskHealthRowFor(2, -1);
    CHECK(row.show);
    CHECK(row.critical);
    CHECK_EQ(row.remainingPercent, -1);
}

TEST(panel_rules_disk_health_row_without_a_known_code_is_absent)
{
    CHECK(!vitalis::DiskHealthRowFor(0, 3).show);
    CHECK(!vitalis::DiskHealthRowFor(0, -1).show);
    CHECK(!vitalis::DiskHealthRowFor(7, 3).show);
}

// An entry with the critical code gives a critical row; an entry with no code, or another one, does not.
TEST(panel_rules_number_row_is_critical_for_the_critical_code)
{
    const std::vector<vitalis::NumberSpec> numbers = {vitalis::NumberSpec{"health", 201u}, vitalis::NumberSpec{"read", 202u}};
    const std::vector<vitalis::PanelText> entries = {vitalis::PanelText{"health", "Failing", vitalis::kNumberCodeCritical},
                                                     vitalis::PanelText{"read", "3 MiB/s"}};
    const std::vector<panel::NumberRow> rows = vitalis::BuildNumberRows(numbers, entries, LabelFor);
    CHECK_EQ(rows.size(), static_cast<std::size_t>(2));
    if (rows.size() == 2) {
        CHECK(rows[0].critical);
        CHECK_EQ(rows[0].value, std::wstring(L"Failing"));
        CHECK(!rows[1].critical);
    }
    CHECK(!panel::NumberRow{}.critical);
}
