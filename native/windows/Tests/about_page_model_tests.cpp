// Tests of the pure rules of the About page of the settings window (VitalisSettings: AboutPage): the update card's
// status and its button rule, the licenses folder action, the composition of the app card text in both languages, and
// the tone of the texts of the Optional and About pages (no exclamation marks). The rules live in
// Platform/OptionalPageModel.h, so no window is created here.
//
// The expected texts use \u escapes for the accented letters: the source files have no byte order mark, so the compiler
// may read literal UTF-8 with the wrong code page.
#include "ReswValues.h"
#include "TestHarness.h"

#include "Platform/OptionalPageModel.h"

#include <string>

namespace {

using vitalis::settings::UpdateStatus;

// The app card text of one language: the version line from Settings.About.resw, then the author line.
std::wstring AboutCardText(const char* locale, const wchar_t* version)
{
    const std::wstring versionPattern = vitalis_test::ReswValue(locale, "Settings.About.resw", "settings.about.version");
    const std::wstring author = vitalis_test::ReswValue(locale, "Settings.About.resw", "settings.about.author");
    return vitalis::settings::ComposeAboutDescription(vitalis::settings::FillPlaceholder(versionPattern, version), author);
}

}  // namespace

TEST(update_check_button_is_enabled_only_when_configured_and_idle)
{
    CHECK(vitalis::settings::UpdateCheckEnabled(true, false));
    CHECK(!vitalis::settings::UpdateCheckEnabled(true, true));
    CHECK(!vitalis::settings::UpdateCheckEnabled(false, false));
    CHECK(!vitalis::settings::UpdateCheckEnabled(false, true));
}

TEST(update_status_is_not_configured_without_a_repository)
{
    // The check still runs when the page opens and reports "not_configured" without a request, so the card must
    // show that answer whatever the check state is.
    CHECK(vitalis::settings::UpdateStatusOf(false, false, false, "") == UpdateStatus::NotConfigured);
    CHECK(vitalis::settings::UpdateStatusOf(false, true, false, "") == UpdateStatus::NotConfigured);
    CHECK(vitalis::settings::UpdateStatusOf(false, true, true, "not_configured") == UpdateStatus::NotConfigured);
}

TEST(update_status_is_checking_while_a_check_runs)
{
    CHECK(vitalis::settings::UpdateStatusOf(true, true, false, "") == UpdateStatus::Checking);
    CHECK(vitalis::settings::UpdateStatusOf(true, true, true, "up_to_date") == UpdateStatus::Checking);
}

TEST(update_status_before_the_first_outcome_is_checking_when_configured)
{
    // The check starts when the page loads, so the first text of a configured build is the checking text.
    CHECK(vitalis::settings::UpdateStatusOf(true, false, false, "") == UpdateStatus::Checking);
}

TEST(update_status_maps_each_outcome_word)
{
    CHECK(vitalis::settings::UpdateStatusOf(true, false, true, "update_available") == UpdateStatus::UpdateAvailable);
    CHECK(vitalis::settings::UpdateStatusOf(true, false, true, "up_to_date") == UpdateStatus::UpToDate);
    CHECK(vitalis::settings::UpdateStatusOf(true, false, true, "not_found") == UpdateStatus::NotFound);
    CHECK(vitalis::settings::UpdateStatusOf(true, false, true, "rate_limited") == UpdateStatus::RateLimited);
}

TEST(update_status_is_failed_for_a_failed_check_and_for_unknown_words)
{
    // A check that gave no outcome is reported as a failure: the shell passes hasOutcome true and an empty word.
    CHECK(vitalis::settings::UpdateStatusOf(true, false, true, "") == UpdateStatus::Failed);
    CHECK(vitalis::settings::UpdateStatusOf(true, false, true, "something_new") == UpdateStatus::Failed);
}

TEST(licenses_folder_action_is_visible_only_when_the_folder_exists)
{
    CHECK(vitalis::settings::LicensesFolderActionVisible(true));
    CHECK(!vitalis::settings::LicensesFolderActionVisible(false));
}

TEST(about_description_composes_version_license_and_author_in_pt_br)
{
    CHECK(!vitalis_test::ReswValue("pt-BR", "Settings.About.resw", "settings.about.author").empty());
    CHECK_EQ(AboutCardText("pt-BR", L"0.1.0"),
             std::wstring(L"Vers\u00e3o 0.1.0 \u00b7 Licen\u00e7a MIT\n\u00a9 2026 C\u00e1ssio de Freitas e Silva"));
}

TEST(about_description_composes_version_license_and_author_in_en_us)
{
    CHECK(!vitalis_test::ReswValue("en-US", "Settings.About.resw", "settings.about.author").empty());
    CHECK_EQ(AboutCardText("en-US", L"0.1.0"),
             std::wstring(L"Version 0.1.0 \u00b7 MIT License\n\u00a9 2026 C\u00e1ssio de Freitas e Silva"));
}

TEST(optional_and_about_texts_have_no_exclamation_marks)
{
    // The tone of the design package: no exclamation marks in the texts of these two pages, in either language.
    const char* keys[] = {
        "settings.optional.section.description",
        "settings.optional.fps.description",
        "settings.optional.fps.reason_needs_perf_log_users",
        "settings.optional.latency.description",
        "settings.about.taskbar.title",
        "settings.about.taskbar.body",
        "settings.about.taskbar.action",
        "settings.about.licenses.mit",
        "settings.about.update.notconfigured",
    };
    const char* locales[] = { "pt-BR", "en-US" };
    for (const char* locale : locales) {
        for (const char* key : keys) {
            const bool optional = std::string(key).rfind("settings.optional.", 0) == 0;
            const char* file = optional ? "Settings.Optional.resw" : "Settings.About.resw";
            const std::wstring text = vitalis_test::ReswValue(locale, file, key);
            CHECK(!text.empty());
            CHECK(text.find(L'!') == std::wstring::npos);
        }
    }
}

// The frame rate card says what the reading shows. The permission and the cost are said once each: the group in the reason
// line, which shows only when the group is missing, and the cost in the section line above the cards. The search words are
// ASCII, so the check reads the same in both languages.
TEST(fps_description_leaves_the_group_and_the_cost_to_the_reason_and_the_section)
{
    struct Expected {
        const char* locale;
        const wchar_t* groupInReason;
        const wchar_t* costInSection;
    };
    const Expected expected[] = {
        { "pt-BR", L"Log de Desempenho", L"custam" },
        { "en-US", L"Performance Log Users", L"cost" },
    };
    for (const Expected& language : expected) {
        const std::wstring description =
            vitalis_test::ReswValue(language.locale, "Settings.Optional.resw", "settings.optional.fps.description");
        const std::wstring reason =
            vitalis_test::ReswValue(language.locale, "Settings.Optional.resw", "settings.optional.fps.reason_needs_perf_log_users");
        const std::wstring section =
            vitalis_test::ReswValue(language.locale, "Settings.Optional.resw", "settings.optional.section.description");
        CHECK(!description.empty());
        CHECK(description.find(L"Log") == std::wstring::npos);
        CHECK(description.find(L"Performance") == std::wstring::npos);
        CHECK(description.find(L"Desempenho") == std::wstring::npos);
        CHECK(description.find(L"CPU") == std::wstring::npos);
        CHECK(description.find(L"Custa") == std::wstring::npos);
        CHECK(description.find(L"Costs") == std::wstring::npos);
        CHECK(reason.find(language.groupInReason) != std::wstring::npos);
        CHECK(section.find(language.costInSection) != std::wstring::npos);
    }
}
