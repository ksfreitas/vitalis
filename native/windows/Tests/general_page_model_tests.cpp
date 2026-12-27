// Tests of the pure rules of the General page of the settings window (VitalisSettings GeneralPage): the update interval
// choices, the GPU tray mode options, the JSON merge patches the page sends, and the result of a request to the elevated
// mode mapped to what the page shows, and the sensor state line (SensorStateKey, with its text in both languages). No window,
// no Task Scheduler and no UAC prompt is used: the results are values.
#include "ReswValues.h"
#include "TestHarness.h"

#include "Platform/GeneralPageModel.h"

#include <cstddef>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using vitalis::general::ElevatedNotice;
using vitalis::general::NoticeSeverity;
using vitalis::elevated::ElevatedResult;

ElevatedResult Result(ElevatedResult::Status status, DWORD exitCode = 0)
{
    ElevatedResult result;
    result.status = status;
    result.exitCode = exitCode;
    return result;
}

}  // namespace

TEST(general_interval_choices_are_1_2_3_5_and_10_seconds)
{
    const std::vector<int> expected{1, 2, 3, 5, 10};
    CHECK(vitalis::general::IntervalChoices(1) == expected);
    CHECK(vitalis::general::IntervalChoices(3) == expected);
    CHECK(vitalis::general::IntervalChoices(5) == expected);
    CHECK(vitalis::general::IntervalChoices(10) == expected);
}

TEST(general_interval_choice_list_has_no_half_second)
{
    // FR-014: the interval is never faster than once per second, so 0.5 s is not an option.
    for (const int choice : vitalis::general::kIntervalChoicesS) {
        CHECK(choice >= 1);
    }
    CHECK(vitalis::general::IntervalChoices(1).size() == 5);
}

TEST(general_interval_choice_adds_a_stored_value_outside_the_list_in_order)
{
    CHECK(vitalis::general::IntervalChoices(4) == (std::vector<int>{1, 2, 3, 4, 5, 10}));
    CHECK(vitalis::general::IntervalChoices(7) == (std::vector<int>{1, 2, 3, 5, 7, 10}));
}

TEST(general_interval_choice_clamps_a_stored_value_to_one_to_ten)
{
    CHECK(vitalis::general::IntervalChoices(0) == (std::vector<int>{1, 2, 3, 5, 10}));
    CHECK(vitalis::general::IntervalChoices(-4) == (std::vector<int>{1, 2, 3, 5, 10}));
    CHECK(vitalis::general::IntervalChoices(40) == (std::vector<int>{1, 2, 3, 5, 10}));
}

TEST(general_selected_interval_index_points_at_the_stored_value)
{
    CHECK_EQ(vitalis::general::SelectedIntervalIndex(1), 0);
    CHECK_EQ(vitalis::general::SelectedIntervalIndex(2), 1);
    CHECK_EQ(vitalis::general::SelectedIntervalIndex(3), 2);
    CHECK_EQ(vitalis::general::SelectedIntervalIndex(5), 3);
    CHECK_EQ(vitalis::general::SelectedIntervalIndex(10), 4);
    // A stored value outside the fixed list sits in its own place in the list.
    CHECK_EQ(vitalis::general::SelectedIntervalIndex(4), 3);
    CHECK_EQ(vitalis::general::SelectedIntervalIndex(7), 4);
}

TEST(general_interval_at_returns_the_choice_or_minus_one)
{
    const std::vector<int> choices{1, 2, 5, 10};
    CHECK_EQ(vitalis::general::IntervalAt(choices, 0), 1);
    CHECK_EQ(vitalis::general::IntervalAt(choices, 2), 5);
    CHECK_EQ(vitalis::general::IntervalAt(choices, 4), -1);
    CHECK_EQ(vitalis::general::IntervalAt(choices, -1), -1);
}

TEST(general_interval_list_needs_no_repopulate_when_it_already_shows_the_stored_value)
{
    CHECK(!vitalis::general::NeedsRepopulate(vitalis::general::IntervalChoices(1), 1));
    CHECK(!vitalis::general::NeedsRepopulate(vitalis::general::IntervalChoices(3), 3));
    CHECK(!vitalis::general::NeedsRepopulate(vitalis::general::IntervalChoices(5), 5));
    CHECK(!vitalis::general::NeedsRepopulate(vitalis::general::IntervalChoices(10), 10));
}

TEST(general_interval_list_needs_repopulate_when_a_stored_value_is_not_listed)
{
    // The fixed list has no 4 s, so a stored 4 s needs the list {1, 2, 3, 4, 5, 10} built again.
    const std::vector<int> fixed{1, 2, 3, 5, 10};
    CHECK(vitalis::general::NeedsRepopulate(fixed, 4));
}

TEST(general_interval_list_needs_no_repopulate_when_the_extra_value_is_already_listed)
{
    const std::vector<int> withFour{1, 2, 3, 4, 5, 10};
    CHECK(!vitalis::general::NeedsRepopulate(withFour, 4));
}

TEST(general_history_interval_range_is_one_to_sixty_and_defaults_to_ten)
{
    CHECK_EQ(vitalis::general::kHistoryIntervalMinS, 1);
    CHECK_EQ(vitalis::general::kHistoryIntervalMaxS, 60);
    CHECK_EQ(vitalis::general::kHistoryIntervalDefaultS, 10);
}

TEST(general_history_interval_choices_are_1_2_5_10_30_and_60_seconds)
{
    const std::vector<int> expected{1, 2, 5, 10, 30, 60};
    CHECK(vitalis::general::HistoryIntervalChoices(1) == expected);
    CHECK(vitalis::general::HistoryIntervalChoices(10) == expected);
    CHECK(vitalis::general::HistoryIntervalChoices(60) == expected);
}

TEST(general_history_interval_choice_adds_a_stored_value_outside_the_list_in_order)
{
    // 7 s is not in the fixed list, so it goes between 5 and 10. 20 s goes between 10 and 30.
    CHECK(vitalis::general::HistoryIntervalChoices(7) == (std::vector<int>{1, 2, 5, 7, 10, 30, 60}));
    CHECK(vitalis::general::HistoryIntervalChoices(20) == (std::vector<int>{1, 2, 5, 10, 20, 30, 60}));
}

TEST(general_history_interval_choice_clamps_a_stored_value_to_one_to_sixty)
{
    const std::vector<int> fixed{1, 2, 5, 10, 30, 60};
    CHECK(vitalis::general::HistoryIntervalChoices(0) == fixed);
    CHECK(vitalis::general::HistoryIntervalChoices(-4) == fixed);
    CHECK(vitalis::general::HistoryIntervalChoices(100) == fixed);
}

TEST(general_selected_history_interval_index_points_at_the_stored_value)
{
    CHECK_EQ(vitalis::general::SelectedHistoryIntervalIndex(1), 0);
    CHECK_EQ(vitalis::general::SelectedHistoryIntervalIndex(2), 1);
    CHECK_EQ(vitalis::general::SelectedHistoryIntervalIndex(5), 2);
    CHECK_EQ(vitalis::general::SelectedHistoryIntervalIndex(10), 3);
    CHECK_EQ(vitalis::general::SelectedHistoryIntervalIndex(30), 4);
    CHECK_EQ(vitalis::general::SelectedHistoryIntervalIndex(60), 5);
    // A stored value outside the fixed list sits in its own place in the list, and a value outside 1 to 60 is clamped first.
    CHECK_EQ(vitalis::general::SelectedHistoryIntervalIndex(7), 3);
    CHECK_EQ(vitalis::general::SelectedHistoryIntervalIndex(0), 0);
    CHECK_EQ(vitalis::general::SelectedHistoryIntervalIndex(100), 5);
}

TEST(general_history_interval_at_returns_the_choice_or_minus_one)
{
    const std::vector<int> choices{1, 2, 5, 10, 30, 60};
    CHECK_EQ(vitalis::general::HistoryIntervalAt(choices, 0), 1);
    CHECK_EQ(vitalis::general::HistoryIntervalAt(choices, 5), 60);
    CHECK_EQ(vitalis::general::HistoryIntervalAt(choices, 6), -1);
    CHECK_EQ(vitalis::general::HistoryIntervalAt(choices, -1), -1);
}

TEST(general_stored_history_interval_truncates_a_fraction_toward_zero)
{
    // The core reads the stored number as u32, so a fraction is cut and not rounded: 2.5 and 2.99 both give 2.
    CHECK_EQ(vitalis::general::StoredHistoryIntervalSeconds(2.5), 2);
    CHECK_EQ(vitalis::general::StoredHistoryIntervalSeconds(2.99), 2);
    CHECK_EQ(vitalis::general::StoredHistoryIntervalSeconds(0.4), 1);
    CHECK_EQ(vitalis::general::StoredHistoryIntervalSeconds(10.0), 10);
}

TEST(general_stored_history_interval_clamps_to_one_to_sixty)
{
    CHECK_EQ(vitalis::general::StoredHistoryIntervalSeconds(61.0), 60);
    CHECK_EQ(vitalis::general::StoredHistoryIntervalSeconds(-3.0), 1);
    CHECK_EQ(vitalis::general::StoredHistoryIntervalSeconds(1e300), 60);
}

TEST(general_stored_history_interval_not_finite_gives_the_default)
{
    CHECK_EQ(vitalis::general::StoredHistoryIntervalSeconds(std::numeric_limits<double>::quiet_NaN()), 10);
    CHECK_EQ(vitalis::general::StoredHistoryIntervalSeconds(std::numeric_limits<double>::infinity()), 10);
    CHECK_EQ(vitalis::general::StoredHistoryIntervalSeconds(-std::numeric_limits<double>::infinity()), 10);
}

TEST(general_history_interval_list_needs_repopulate_only_when_the_list_differs)
{
    const std::vector<int> fixed{1, 2, 5, 10, 30, 60};
    // The fixed list already shows a stored 10 s, so the control needs no fill.
    CHECK(!vitalis::general::NeedsHistoryRepopulate(fixed, 10));
    // A stored 7 s is not in the fixed list, so the list {1, 2, 5, 7, 10, 30, 60} must be built again.
    CHECK(vitalis::general::NeedsHistoryRepopulate(fixed, 7));
    const std::vector<int> withSeven{1, 2, 5, 7, 10, 30, 60};
    CHECK(!vitalis::general::NeedsHistoryRepopulate(withSeven, 7));
}

TEST(general_gpu_mode_index_maps_both_ways)
{
    CHECK_EQ(vitalis::general::GpuModeIndex(false), vitalis::general::kGpuModeBusiestIndex);
    CHECK_EQ(vitalis::general::GpuModeIndex(true), vitalis::general::kGpuModePerGpuIndex);
    CHECK_EQ(vitalis::general::kGpuModeBusiestIndex, 0);
    CHECK_EQ(vitalis::general::kGpuModePerGpuIndex, 1);
    CHECK(!vitalis::general::GpuModeIsPerGpu(vitalis::general::kGpuModeBusiestIndex));
    CHECK(vitalis::general::GpuModeIsPerGpu(vitalis::general::kGpuModePerGpuIndex));
    CHECK(!vitalis::general::GpuModeIsPerGpu(-1));
}

TEST(general_per_gpu_needs_at_least_two_gpus)
{
    CHECK_EQ(vitalis::general::kMinGpusForPerGpu, std::size_t{2});
    CHECK(!vitalis::general::PerGpuSupported(std::size_t{0}));
    CHECK(!vitalis::general::PerGpuSupported(std::size_t{1}));
    CHECK(vitalis::general::PerGpuSupported(std::size_t{2}));
    CHECK(vitalis::general::PerGpuSupported(std::size_t{4}));
}

TEST(general_per_gpu_stays_enabled_when_the_gpu_count_is_unknown)
{
    // A missing or unreadable capabilities.json is unknown, not unavailable: the option is not disabled.
    CHECK(vitalis::general::PerGpuSupported(std::nullopt));
}

TEST(general_display_item_selects_the_taskbar_only_when_it_is_stored_and_supported)
{
    CHECK_EQ(vitalis::general::kDisplayTrayIndex, 0);
    CHECK_EQ(vitalis::general::kDisplayTaskbarIndex, 1);
    CHECK_EQ(vitalis::general::DisplayItemIndex(false, true), vitalis::general::kDisplayTrayIndex);
    CHECK_EQ(vitalis::general::DisplayItemIndex(true, true), vitalis::general::kDisplayTaskbarIndex);
}

TEST(general_display_item_shows_the_tray_when_the_taskbar_is_unsupported)
{
    // Below Windows 11 the taskbar item is disabled. A stored taskbar mode selects the tray item then; the stored value is
    // not part of this rule, so the page does not save anything for it.
    CHECK_EQ(vitalis::general::DisplayItemIndex(true, false), vitalis::general::kDisplayTrayIndex);
    CHECK_EQ(vitalis::general::DisplayItemIndex(false, false), vitalis::general::kDisplayTrayIndex);
}

TEST(general_position_item_selects_left_or_right_by_the_stored_alignment)
{
    CHECK_EQ(vitalis::general::kPositionLeftIndex, 0);
    CHECK_EQ(vitalis::general::kPositionRightIndex, 1);
    CHECK_EQ(vitalis::general::PositionItemIndex(true), vitalis::general::kPositionLeftIndex);
    CHECK_EQ(vitalis::general::PositionItemIndex(false), vitalis::general::kPositionRightIndex);
}

TEST(general_position_card_is_disabled_and_hides_the_note_when_taskbar_mode_is_not_shown)
{
    // Taskbar mode not shown: the card is disabled and the note is hidden, for either alignment.
    const auto leftAligned = vitalis::general::PositionCardStateFor(false, false);
    CHECK(!leftAligned.enabled);
    CHECK(!leftAligned.noteShown);
    const auto centered = vitalis::general::PositionCardStateFor(false, true);
    CHECK(!centered.enabled);
    CHECK(!centered.noteShown);
}

TEST(general_position_card_is_disabled_with_a_note_when_taskbar_mode_is_shown_and_left_aligned)
{
    const auto state = vitalis::general::PositionCardStateFor(true, false);
    CHECK(!state.enabled);
    CHECK(state.noteShown);
}

TEST(general_position_card_is_enabled_without_a_note_when_taskbar_mode_is_shown_and_centered)
{
    const auto state = vitalis::general::PositionCardStateFor(true, true);
    CHECK(state.enabled);
    CHECK(!state.noteShown);
}

TEST(general_interval_patch_text)
{
    CHECK(vitalis::general::IntervalPatch(5) == "{\"update_interval_s\": 5}");
    CHECK(vitalis::general::IntervalPatch(10) == "{\"update_interval_s\": 10}");
}

TEST(general_history_interval_patch_text)
{
    CHECK(vitalis::general::HistoryIntervalPatch(1) == "{\"history_interval_s\": 1}");
    CHECK(vitalis::general::HistoryIntervalPatch(10) == "{\"history_interval_s\": 10}");
    CHECK(vitalis::general::HistoryIntervalPatch(60) == "{\"history_interval_s\": 60}");
}

TEST(general_gpu_mode_patch_text)
{
    CHECK(vitalis::general::GpuModePatch(true) == "{\"gpu_tray_mode\": \"per_gpu\"}");
    CHECK(vitalis::general::GpuModePatch(false) == "{\"gpu_tray_mode\": \"busiest\"}");
}

TEST(general_display_mode_patch_text)
{
    CHECK(vitalis::general::DisplayModePatch(true) == "{\"display_mode\": \"taskbar\"}");
    CHECK(vitalis::general::DisplayModePatch(false) == "{\"display_mode\": \"tray\"}");
}

TEST(general_taskbar_position_patch_text)
{
    CHECK(vitalis::general::TaskbarPositionPatch(true) == "{\"taskbar_position\": \"left\"}");
    CHECK(vitalis::general::TaskbarPositionPatch(false) == "{\"taskbar_position\": \"right\"}");
}

TEST(general_bool_patch_text)
{
    CHECK(vitalis::general::BoolPatch("start_at_login", true) == "{\"start_at_login\": true}");
    CHECK(vitalis::general::BoolPatch("crisp_icon", false) == "{\"crisp_icon\": false}");
}

TEST(general_reset_patch_sets_the_eight_general_members_to_null)
{
    // null removes each member, so the core restores its default (settings.rs, apply_patch). The reset covers eight members:
    // the history interval, the listed processes, the display mode and the taskbar position are among them, so the reset
    // sets each of them to null.
    CHECK(vitalis::general::ResetGeneralPatch() ==
          "{\"update_interval_s\": null, \"history_interval_s\": null, \"start_at_login\": null, "
          "\"crisp_icon\": null, \"gpu_tray_mode\": null, \"process_rows\": null, \"display_mode\": null, "
          "\"taskbar_position\": null}");
    CHECK(vitalis::general::ResetGeneralPatch().find("\"process_rows\": null") != std::string::npos);
    CHECK(vitalis::general::ResetGeneralPatch().find("\"history_interval_s\": null") != std::string::npos);
    CHECK(vitalis::general::ResetGeneralPatch().find("\"display_mode\": null") != std::string::npos);
    CHECK(vitalis::general::ResetGeneralPatch().find("\"taskbar_position\": null") != std::string::npos);
}

TEST(general_process_rows_patch_text)
{
    CHECK(vitalis::general::ProcessRowsPatch(1) == "{\"process_rows\": 1}");
    CHECK(vitalis::general::ProcessRowsPatch(4) == "{\"process_rows\": 4}");
    CHECK(vitalis::general::ProcessRowsPatch(50) == "{\"process_rows\": 50}");
}

TEST(general_process_rows_range_is_one_to_fifty_and_defaults_to_four)
{
    CHECK_EQ(vitalis::general::kProcessRowsMin, 1);
    CHECK_EQ(vitalis::general::kProcessRowsMax, 50);
    CHECK_EQ(vitalis::general::kProcessRowsDefault, 4);
}

TEST(general_process_rows_accepts_whole_numbers_from_one_to_fifty)
{
    CHECK(vitalis::general::ProcessRowsInRange(1.0));
    CHECK(vitalis::general::ProcessRowsInRange(4.0));
    CHECK(vitalis::general::ProcessRowsInRange(50.0));
}

TEST(general_process_rows_refuses_zero_fractions_out_of_range_and_non_numbers)
{
    CHECK(!vitalis::general::ProcessRowsInRange(0.0));
    CHECK(!vitalis::general::ProcessRowsInRange(-1.0));
    CHECK(!vitalis::general::ProcessRowsInRange(51.0));
    CHECK(!vitalis::general::ProcessRowsInRange(2.5));
    CHECK(!vitalis::general::ProcessRowsInRange(std::numeric_limits<double>::quiet_NaN()));
    CHECK(!vitalis::general::ProcessRowsInRange(std::numeric_limits<double>::infinity()));
}

TEST(general_elevated_ok_enable_turns_the_toggle_on_with_a_success_notice)
{
    const auto outcome = vitalis::general::ElevatedOutcomeFor(true, Result(ElevatedResult::Status::Ok));
    CHECK(outcome.toggleOn);
    CHECK(outcome.notice == ElevatedNotice::Enabled);
    CHECK(outcome.severity == NoticeSeverity::Success);
    // Only a failure carries an exit code: a success reports 0 even if the result held a number.
    CHECK_EQ(outcome.exitCode, 0UL);
}

TEST(general_elevated_ok_disable_turns_the_toggle_off_with_a_success_notice)
{
    const auto outcome = vitalis::general::ElevatedOutcomeFor(false, Result(ElevatedResult::Status::Ok));
    CHECK(!outcome.toggleOn);
    CHECK(outcome.notice == ElevatedNotice::Disabled);
    CHECK(outcome.severity == NoticeSeverity::Success);
}

TEST(general_elevated_cancelled_reverts_the_toggle_with_an_informational_notice)
{
    // A declined prompt is not a failure: the toggle goes back to where it was.
    const auto enable = vitalis::general::ElevatedOutcomeFor(true, Result(ElevatedResult::Status::Cancelled));
    CHECK(!enable.toggleOn);
    CHECK(enable.notice == ElevatedNotice::Cancelled);
    CHECK(enable.severity == NoticeSeverity::Informational);

    const auto disable = vitalis::general::ElevatedOutcomeFor(false, Result(ElevatedResult::Status::Cancelled));
    CHECK(disable.toggleOn);
    CHECK(disable.notice == ElevatedNotice::Cancelled);
    CHECK(disable.severity == NoticeSeverity::Informational);
    // Declined prompts have no exit code to show: 0 even when the result carries one.
    const auto declined = vitalis::general::ElevatedOutcomeFor(true, Result(ElevatedResult::Status::Cancelled, 5));
    CHECK_EQ(declined.exitCode, 0UL);
}

TEST(general_elevated_failed_reverts_the_toggle_and_keeps_the_exit_code)
{
    const auto enable = vitalis::general::ElevatedOutcomeFor(true, Result(ElevatedResult::Status::Failed, 14));
    CHECK(!enable.toggleOn);
    CHECK(enable.notice == ElevatedNotice::Failed);
    CHECK(enable.severity == NoticeSeverity::Error);
    CHECK_EQ(enable.exitCode, 14UL);

    const auto disable = vitalis::general::ElevatedOutcomeFor(false, Result(ElevatedResult::Status::Failed, 13));
    CHECK(disable.toggleOn);
    CHECK(disable.notice == ElevatedNotice::Failed);
    CHECK(disable.severity == NoticeSeverity::Error);
    CHECK_EQ(disable.exitCode, 13UL);
}

TEST(general_elevated_failed_with_a_caller_side_code_is_reported)
{
    // 20 (the helper is missing) and 21 (the helper timed out) are caller-side codes of the same failure.
    const auto missing = vitalis::general::ElevatedOutcomeFor(true, Result(ElevatedResult::Status::Failed, 20));
    CHECK(missing.notice == ElevatedNotice::Failed);
    CHECK_EQ(missing.exitCode, 20UL);
    const auto timedOut = vitalis::general::ElevatedOutcomeFor(false, Result(ElevatedResult::Status::Failed, 21));
    CHECK(timedOut.notice == ElevatedNotice::Failed);
    CHECK_EQ(timedOut.exitCode, 21UL);
}

TEST(general_elevated_notice_keys_are_the_string_table_ids)
{
    CHECK(vitalis::general::NoticeKey(ElevatedNotice::Enabled) == "settings.general.elevated.enabled");
    CHECK(vitalis::general::NoticeKey(ElevatedNotice::Disabled) == "settings.general.elevated.disabled");
    CHECK(vitalis::general::NoticeKey(ElevatedNotice::Cancelled) == "settings.general.elevated.cancelled");
    CHECK(vitalis::general::NoticeKey(ElevatedNotice::Failed) == "settings.general.elevated.failed");
}

TEST(general_sensor_state_key_maps_each_code_of_the_contract)
{
    CHECK(vitalis::general::SensorStateKey(L"ok") == L"settings.general.elevated.sensors.ok");
    CHECK(vitalis::general::SensorStateKey(L"needs_elevation") == L"settings.general.elevated.sensors.needs_elevation");
    CHECK(vitalis::general::SensorStateKey(L"driver_missing") == L"settings.general.elevated.sensors.driver_missing");
    CHECK(vitalis::general::SensorStateKey(L"driver_blocked") == L"settings.general.elevated.sensors.driver_blocked");
    CHECK(vitalis::general::SensorStateKey(L"unsupported") == L"settings.general.elevated.sensors.unsupported");
    CHECK(vitalis::general::SensorStateKey(L"no_sensor") == L"settings.general.elevated.sensors.no_sensor");
}

TEST(general_sensor_state_key_is_empty_for_an_empty_or_unknown_code)
{
    // An empty code (the source is not listed) and a code this shell does not know hide the line.
    CHECK(vitalis::general::SensorStateKey(L"").empty());
    CHECK(vitalis::general::SensorStateKey(L"future_code").empty());
    // Codes are compared exactly.
    CHECK(vitalis::general::SensorStateKey(L"OK").empty());
}

TEST(general_sensor_state_keys_are_the_six_contract_keys)
{
    // One key per code of contracts.md, "Capabilities", in the order of the codes.
    const std::vector<std::wstring_view> expected{
        L"settings.general.elevated.sensors.ok",
        L"settings.general.elevated.sensors.needs_elevation",
        L"settings.general.elevated.sensors.driver_missing",
        L"settings.general.elevated.sensors.driver_blocked",
        L"settings.general.elevated.sensors.unsupported",
        L"settings.general.elevated.sensors.no_sensor",
    };
    CHECK(vitalis::general::SensorStateKeys() == expected);
}

TEST(general_sensor_state_texts_exist_in_both_languages_without_exclamation)
{
    // Every key of the list, so a key added to the list without a text in Settings.General.resw fails here. The shell's
    // mapping of the keys to string ids (GeneralPage.xaml.cpp) is not reachable from tests.exe.
    const char* const locales[] = { "pt-BR", "en-US" };
    for (const char* locale : locales) {
        for (const std::wstring_view key : vitalis::general::SensorStateKeys()) {
            // The keys are ASCII, so a narrow copy names the same resource of Settings.General.resw.
            std::string name;
            for (const wchar_t ch : key) {
                name += static_cast<char>(ch);
            }
            const std::wstring text = vitalis_test::ReswValue(locale, "Settings.General.resw", name.c_str());
            CHECK(!text.empty());
            // The tone rules of the design package: no exclamation marks.
            CHECK(text.find(L'!') == std::wstring::npos);
        }
    }
}
