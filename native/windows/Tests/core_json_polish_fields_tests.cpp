// Parsing of the fields added for the panel header and the process cards (contracts.md, "vt_panel_details"): the hero's warn
// and crit limits, the disk's free total with its partial flag, the memory total, and the presence of the network process list
// that decides whether its card is shown. Absent and null members give the defaults, and a member of the wrong type or outside
// its range is refused.
#include "TestHarness.h"

#include "Platform/CoreJson.h"

#include <cstdint>
#include <optional>

TEST(core_json_hero_reads_the_warning_and_critical_limits)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "cpu", "hero": {"value": 53, "text": "53%", "unit": 1, "state": 1, "warn": 50, "crit": 60}})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK(data->hero.warn.has_value());
    CHECK(data->hero.crit.has_value());
    CHECK_EQ(data->hero.warn.value_or(-1.0), 50.0);
    CHECK_EQ(data->hero.crit.value_or(-1.0), 60.0);
}

// The network rates have no thresholds, so the hero has no limits.
TEST(core_json_hero_limits_are_absent_without_thresholds)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "net", "hero": {"value": 1887436.8, "text": "1,8 MiB/s", "unit": 3, "state": 4}})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK(!data->hero.warn.has_value());
    CHECK(!data->hero.crit.has_value());
}

// A null limit is the same as an absent one; a limit that is not a number is refused.
TEST(core_json_hero_null_limit_is_absent_and_text_limit_is_refused)
{
    const std::optional<vitalis::PanelData> nullLimit = vitalis::ParsePanelDetails(
        R"json({"module": "gpu", "hero": {"value": 34, "text": "34%", "state": 0, "warn": null, "crit": 90}})json");
    CHECK(nullLimit.has_value());
    if (nullLimit) {
        CHECK(!nullLimit->hero.warn.has_value());
        CHECK_EQ(nullLimit->hero.crit.value_or(-1.0), 90.0);
    }
    CHECK(!vitalis::ParsePanelDetails(
              R"json({"module": "gpu", "hero": {"value": 34, "text": "34%", "state": 0, "warn": "70"}})json")
               .has_value());
}

TEST(core_json_disk_reads_the_free_total_and_the_partial_flag)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "disk", "hero": {"value": 82, "text": "82%"}, "free_total_bytes": 64424509440, "free_total_partial": true, "disks": []})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK(data->freeTotalBytes.has_value());
    CHECK_EQ(data->freeTotalBytes.value_or(0), std::uint64_t{64424509440});
    CHECK(data->freeTotalPartial);
}

// Without the members (no listed disk has a known free space) the total is absent and the flag is false.
TEST(core_json_disk_free_total_is_absent_when_not_sent)
{
    const std::optional<vitalis::PanelData> data =
        vitalis::ParsePanelDetails(R"json({"module": "disk", "hero": {"value": 82, "text": "82%"}, "disks": []})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK(!data->freeTotalBytes.has_value());
    CHECK(!data->freeTotalPartial);
}

// A negative free total or a text value is refused, as the other counts of the contract are.
TEST(core_json_disk_free_total_refuses_a_negative_or_text_value)
{
    CHECK(!vitalis::ParsePanelDetails(
               R"json({"module": "disk", "hero": {"value": 82, "text": "82%"}, "free_total_bytes": -1, "disks": []})json")
               .has_value());
    CHECK(!vitalis::ParsePanelDetails(
               R"json({"module": "disk", "hero": {"value": 82, "text": "82%"}, "free_total_bytes": "1 TiB", "disks": []})json")
               .has_value());
}

TEST(core_json_memory_reads_the_total_bytes)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "mem", "hero": {"value": 61, "text": "61%"}, "total_bytes": 17179869184})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK(data->totalBytes.has_value());
    CHECK_EQ(data->totalBytes.value_or(0), std::uint64_t{17179869184ull});
}

// The list of the network processes is sent (even empty), so its card is shown unless a reason hides it.
TEST(core_json_network_marks_the_process_list_as_sent)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "net", "hero": {"value": 1, "text": "1 B/s"}, "processes": []})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK(data->processListSent);
    CHECK(!data->netProcessesReason.has_value());
}

// Without elevation the core sends the reason and no list: the card is not shown.
TEST(core_json_network_reason_means_no_process_list)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "net", "hero": {"value": 1, "text": "1 B/s"}, "processes_reason": 9})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK(!data->processListSent);
    CHECK_EQ(data->netProcessesReason.value_or(0), 9);
}
