// Tests of the Disk and Network panel rules: the vt_panel_details fields they read (disk list, subtitle codes and
// flags) and the pure views of the layouts (series keys, mirrored chart series, disk selection, day totals, the
// latency line, the link row of the numbers card and the history scale). The layouts themselves draw with Direct2D and
// are checked on the machine.
#include "TestHarness.h"

#include "Platform/CoreJson.h"
#include "Platform/HistoryResult.h"
#include "Platform/PanelDetailViews.h"
#include "Platform/PanelRules.h"

#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace {

using vitalis::HistoryResult;
using vitalis::MirroredSeries;
using vitalis::PanelData;
using vitalis::PanelDisk;
using vitalis::PanelText;

constexpr char kEmDashUtf8[] = "\xE2\x80\x94";

}  // namespace

// The subtitle of the network panel: a connection entry with a code and a connected entry with a flag.
TEST(panel_details_subtitle_accepts_code_and_flag_entries)
{
    const std::optional<PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "net", "hero": {"value": 25600, "text": "25 KiB/s", "state": 0},
 "subtitle": [{"key": "connection", "code": "wifi"}, {"key": "connected", "value": true}],
 "numbers": [{"key": "down", "text": "25 KiB/s"}, {"key": "latency", "text": "12 ms"}]})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK_EQ(data->subtitle.size(), std::size_t{2});
    if (data->subtitle.size() != 2) {
        return;
    }
    CHECK(data->subtitle[0].key == "connection");
    CHECK(data->subtitle[0].code == "wifi");
    CHECK(data->subtitle[0].text.empty());
    CHECK(data->subtitle[1].key == "connected");
    CHECK(data->subtitle[1].flag.has_value() && *data->subtitle[1].flag);
    CHECK_EQ(data->numbers.size(), std::size_t{2});
}

TEST(panel_details_subtitle_rejects_entries_without_text_code_or_flag)
{
    CHECK(!vitalis::ParsePanelDetails(
               R"json({"module": "net", "hero": {"text": "1"}, "subtitle": [{"key": "x"}]})json")
               .has_value());
    CHECK(!vitalis::ParsePanelDetails(
               R"json({"module": "net", "hero": {"text": "1"}, "subtitle": [{"key": "connected", "value": "yes"}]})json")
               .has_value());
}

// The disk list: the system disk has the empty id, a disconnected disk has a null used_pct and a reason.
TEST(panel_details_parses_the_disk_list)
{
    const std::optional<PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "disk", "hero": {"value": 40, "text": "40%", "state": 0},
 "disks": [
   {"id": "", "label": "SSD", "used_pct": 40, "state": 0, "free_text": "60 GiB", "read_text": "30 MiB/s", "write_text": "2 MiB/s"},
   {"id": "vol-d", "label": "D", "used_pct": null, "state": 3, "reason": 5},
   {"id": "vol-e", "label": "E", "used_pct": null, "state": 3, "reason": 8}
 ]})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK_EQ(data->disks.size(), std::size_t{3});
    if (data->disks.size() != 3) {
        return;
    }
    const PanelDisk& first = data->disks[0];
    CHECK(first.id.empty());
    CHECK(first.label == "SSD");
    CHECK(first.usedPct.has_value() && *first.usedPct == 40.0);
    CHECK_EQ(static_cast<int>(first.state), 0);
    CHECK(first.freeText == "60 GiB");
    CHECK(first.readText == "30 MiB/s");
    CHECK(first.writeText == "2 MiB/s");
    CHECK_EQ(static_cast<int>(first.reason), 0);
    CHECK(first.volumeId.empty());

    const PanelDisk& second = data->disks[1];
    CHECK(second.id == "vol-d");
    CHECK(!second.usedPct.has_value());
    CHECK_EQ(static_cast<int>(second.state), 3);
    CHECK_EQ(static_cast<int>(second.reason), 5);
    CHECK(second.freeText.empty());
    CHECK(second.readText.empty());

    // A third disk with driver_missing_field (8), the other reason code the core sends for a disk.
    const PanelDisk& third = data->disks[2];
    CHECK(third.id == "vol-e");
    CHECK_EQ(static_cast<int>(third.reason), 8);
}

TEST(panel_details_disk_volume_id_is_optional_and_kept)
{
    const std::optional<PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "disk", "hero": {"text": "40%"},
 "disks": [{"id": "", "volume_id": "\\\\?\\Volume{1}\\", "label": "SSD", "used_pct": 40, "state": 0}]})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK_EQ(data->disks.size(), std::size_t{1});
    if (data->disks.size() != 1) {
        return;
    }
    CHECK(data->disks[0].volumeId == "\\\\?\\Volume{1}\\");
}

TEST(panel_details_disk_list_is_optional_and_checked)
{
    CHECK(vitalis::ParsePanelDetails(R"json({"module": "disk", "hero": {"text": "1"}})json")
              .has_value());
    CHECK(!vitalis::ParsePanelDetails(
               R"json({"module": "disk", "hero": {"text": "1"}, "disks": [{"id": "", "state": 0}]})json")
               .has_value());
    CHECK(!vitalis::ParsePanelDetails(
               R"json({"module": "disk", "hero": {"text": "1"}, "disks": [{"id": "", "label": "SSD", "used_pct": "40", "state": 0}]})json")
               .has_value());
}

// The health and temperature members of a disk: the code, the endurance used and the temperature text are kept when valid.
TEST(panel_details_disk_health_and_temperature_are_parsed)
{
    const std::optional<PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "disk", "hero": {"text": "40%"},
 "disks": [{"id": "", "label": "SSD", "used_pct": 40, "state": 0, "health": 2, "health_pct_used": 97, "temp_text": "41 C"}]})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK_EQ(data->disks.size(), std::size_t{1});
    if (data->disks.size() != 1) {
        return;
    }
    const PanelDisk& disk = data->disks[0];
    CHECK_EQ(disk.health, 2);
    CHECK_EQ(disk.healthPctUsed, 97);
    CHECK(disk.tempText == "41 C");
}

// Without the members a disk has no health code, no endurance and no temperature, and it is still listed.
TEST(panel_details_disk_health_and_temperature_default_when_absent)
{
    const std::optional<PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "disk", "hero": {"text": "40%"},
 "disks": [{"id": "", "label": "SSD", "used_pct": 40, "state": 0}]})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK_EQ(data->disks.size(), std::size_t{1});
    if (data->disks.size() != 1) {
        return;
    }
    const PanelDisk& disk = data->disks[0];
    CHECK_EQ(disk.health, 0);
    CHECK_EQ(disk.healthPctUsed, -1);
    CHECK(disk.tempText.empty());
}

// A wrong type or an out-of-range value is ignored, and the disk is still listed.
TEST(panel_details_disk_health_and_temperature_ignore_wrong_types_and_ranges)
{
    const std::optional<PanelData> wrongType = vitalis::ParsePanelDetails(
        R"json({"module": "disk", "hero": {"text": "40%"},
 "disks": [{"id": "", "label": "SSD", "used_pct": 40, "state": 0, "health": "failing", "health_pct_used": "97", "temp_text": 41}]})json");
    CHECK(wrongType.has_value());
    if (wrongType) {
        CHECK_EQ(wrongType->disks.size(), std::size_t{1});
    }
    if (wrongType && wrongType->disks.size() == 1) {
        CHECK_EQ(wrongType->disks[0].health, 0);
        CHECK_EQ(wrongType->disks[0].healthPctUsed, -1);
        CHECK(wrongType->disks[0].tempText.empty());
    }

    const std::optional<PanelData> outOfRange = vitalis::ParsePanelDetails(
        R"json({"module": "disk", "hero": {"text": "40%"},
 "disks": [{"id": "", "label": "SSD", "used_pct": 40, "state": 0, "health": 3, "health_pct_used": 101}]})json");
    CHECK(outOfRange.has_value());
    if (outOfRange) {
        CHECK_EQ(outOfRange->disks.size(), std::size_t{1});
    }
    if (outOfRange && outOfRange->disks.size() == 1) {
        CHECK_EQ(outOfRange->disks[0].health, 0);
        CHECK_EQ(outOfRange->disks[0].healthPctUsed, -1);
    }
}

// A verified disk has health 1 and keeps it. The endurance bounds 0 and 100 are accepted. A null optional member is absent:
// its default stays, and the disk is still listed.
TEST(panel_details_disk_health_verified_and_bounds)
{
    const std::optional<PanelData> verified = vitalis::ParsePanelDetails(
        R"json({"module": "disk", "hero": {"text": "40%"},
 "disks": [{"id": "", "label": "SSD", "used_pct": 40, "state": 0, "health": 1, "health_pct_used": 0}]})json");
    CHECK(verified.has_value());
    if (!verified) {
        return;
    }
    CHECK_EQ(verified->disks.size(), std::size_t{1});
    if (verified->disks.size() != 1) {
        return;
    }
    CHECK_EQ(verified->disks[0].health, 1);
    CHECK_EQ(verified->disks[0].healthPctUsed, 0);

    const std::optional<PanelData> worn = vitalis::ParsePanelDetails(
        R"json({"module": "disk", "hero": {"text": "40%"},
 "disks": [{"id": "", "label": "SSD", "used_pct": 40, "state": 0, "health": 2, "health_pct_used": 100}]})json");
    CHECK(worn.has_value());
    if (!worn) {
        return;
    }
    CHECK_EQ(worn->disks.size(), std::size_t{1});
    if (worn->disks.size() != 1) {
        return;
    }
    CHECK_EQ(worn->disks[0].health, 2);
    CHECK_EQ(worn->disks[0].healthPctUsed, 100);

    const std::optional<PanelData> nulls = vitalis::ParsePanelDetails(
        R"json({"module": "disk", "hero": {"text": "40%"},
 "disks": [{"id": "", "label": "SSD", "used_pct": 40, "state": 0, "health": null, "health_pct_used": null, "temp_text": null}]})json");
    CHECK(nulls.has_value());
    if (!nulls) {
        return;
    }
    CHECK_EQ(nulls->disks.size(), std::size_t{1});
    if (nulls->disks.size() != 1) {
        return;
    }
    CHECK_EQ(nulls->disks[0].health, 0);
    CHECK_EQ(nulls->disks[0].healthPctUsed, -1);
    CHECK(nulls->disks[0].tempText.empty());
}

TEST(disk_series_key_uses_the_volume_id)
{
    CHECK(vitalis::DiskSeriesKey("vol-d", "read") == "disk.vol-d.read");
    CHECK(vitalis::DiskSeriesKey("vol-d", "write") == "disk.vol-d.write");
    CHECK(vitalis::DiskSeriesKey("", "read").empty());
}

TEST(disk_volume_id_falls_back_to_the_core_volume_id_for_the_system_disk)
{
    PanelDisk own;
    own.id = "vol-d";
    CHECK(vitalis::DiskVolumeId(own) == "vol-d");

    PanelDisk system;
    system.volumeId = "\\\\?\\Volume{1}\\";
    CHECK(vitalis::DiskVolumeId(system) == system.volumeId);

    PanelDisk none;
    CHECK(vitalis::DiskVolumeId(none).empty());
}

// Design ModuleDetails: read above the axis (series-e, slot 4), write below it (series-b, slot 1).
TEST(disk_chart_series_read_above_write_below)
{
    const std::vector<MirroredSeries> series = vitalis::DiskChartSeries("vol-d");
    CHECK_EQ(series.size(), std::size_t{2});
    if (series.size() != 2) {
        return;
    }
    CHECK(series[0].key == "disk.vol-d.read");
    CHECK_EQ(series[0].colorSlot, 4);
    CHECK(series[1].key == "disk.vol-d.write");
    CHECK_EQ(series[1].colorSlot, 1);
    CHECK(vitalis::DiskChartSeries("").empty());
}

// Design ModuleDetails: received above the axis (series-a, slot 0), sent below it (series-b, slot 1).
TEST(network_chart_series_received_above_sent_below)
{
    const std::vector<MirroredSeries> series = vitalis::NetworkChartSeries();
    CHECK_EQ(series.size(), std::size_t{2});
    if (series.size() != 2) {
        return;
    }
    CHECK(series[0].key == "net.rx");
    CHECK_EQ(series[0].colorSlot, 0);
    CHECK(series[1].key == "net.tx");
    CHECK_EQ(series[1].colorSlot, 1);
}

TEST(disk_selection_picks_the_id_or_the_first_disk)
{
    std::vector<PanelDisk> disks(3);
    disks[0].id = "";
    disks[1].id = "vol-d";
    disks[2].id = "vol-e";
    CHECK_EQ(vitalis::SelectedDiskIndex(disks, "vol-e"), std::size_t{2});
    CHECK_EQ(vitalis::SelectedDiskIndex(disks, "vol-d"), std::size_t{1});
    CHECK_EQ(vitalis::SelectedDiskIndex(disks, ""), std::size_t{0});
    CHECK_EQ(vitalis::SelectedDiskIndex(disks, "missing"), std::size_t{0});
    CHECK_EQ(vitalis::SelectedDiskIndex({}, ""), vitalis::kNoDisk);
}

TEST(disk_used_text_is_the_percentage_or_the_dash)
{
    PanelDisk disk;
    disk.usedPct = 40.0;
    CHECK(vitalis::DiskUsedText(disk, vitalis::PortugueseBrazilStyle()) == "40%");
    PanelDisk unavailable;
    CHECK(vitalis::DiskUsedText(unavailable, vitalis::PortugueseBrazilStyle()) == kEmDashUtf8);
}

TEST(placeholder_fills_the_first_brace_pair)
{
    CHECK(vitalis::FillPlaceholder(L"{0} dispon\u00EDveis", L"60 GiB") == L"60 GiB dispon\u00EDveis");
    CHECK(vitalis::FillPlaceholder(L"no brace", L"x") == L"no brace");
}

TEST(connection_keys_map_the_core_codes)
{
    CHECK(vitalis::ConnectionKey("wifi") == "net.connection.wifi");
    CHECK(vitalis::ConnectionKey("ethernet") == "net.connection.ethernet");
    CHECK(vitalis::ConnectionKey("cellular") == "net.connection.cellular");
    CHECK(vitalis::ConnectionKey("other") == "net.connection.other");
    CHECK(vitalis::ConnectionKey("unknown") == "panel.net.connection.unknown");
    CHECK(vitalis::ConnectionKey("bogus") == "panel.net.connection.unknown");
}

// The day totals card needs both texts; a missing total gives no card.
TEST(day_totals_text_comes_from_the_numbers)
{
    PanelData data;
    data.numbers = {PanelText{"down", "25 KiB/s"}, PanelText{"today_down", "1,2 GiB"}, PanelText{"today_up", "310 MiB"}};
    const std::optional<vitalis::DayTotals> totals = vitalis::DayTotalsOf(data);
    CHECK(totals.has_value());
    if (totals) {
        CHECK(totals->received == "1,2 GiB");
        CHECK(totals->sent == "310 MiB");
    }

    PanelData onlyDown;
    onlyDown.numbers = {PanelText{"today_down", "1,2 GiB"}};
    CHECK(!vitalis::DayTotalsOf(onlyDown).has_value());
    CHECK(!vitalis::DayTotalsOf(PanelData{}).has_value());
}

// The core sends the latency number only while the reading is enabled; an empty text gives no line.
TEST(latency_line_shows_only_with_a_reading_text)
{
    PanelData data;
    CHECK(!vitalis::HasLatencyLine(data));
    data.numbers = {PanelText{"down", "1 KiB/s"}};
    CHECK(!vitalis::HasLatencyLine(data));
    data.numbers = {PanelText{"latency", ""}};
    CHECK(!vitalis::HasLatencyLine(data));
    data.numbers = {PanelText{"latency", "12 ms"}};
    CHECK(vitalis::HasLatencyLine(data));
}

TEST(history_scale_keeps_gaps)
{
    HistoryResult history;
    history.bars = 2;
    history.series = 1;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    history.samples = {{vitalis::ChartSample{2048.0f, 4096.0f}, vitalis::ChartSample{nan, nan}}};
    history.peaks = {4096.0f};

    vitalis::ScaleHistory(history, 1.0f / 1024.0f);
    CHECK(std::fabs(history.samples[0][0].avg - 2.0f) < 1e-4f);
    CHECK(std::fabs(history.samples[0][0].max - 4.0f) < 1e-4f);
    CHECK(std::isnan(history.samples[0][1].avg));
    CHECK(std::isnan(history.samples[0][1].max));
    CHECK(std::fabs(history.peaks[0] - 4.0f) < 1e-4f);
}

// The string keys of the Wi-Fi codes of contracts.md: the standards and the bands. Any other code gives no key.
TEST(wifi_standard_and_band_keys_map_the_core_codes)
{
    CHECK(vitalis::WifiStandardKey("legacy") == "panel.net.wifi.standard.legacy");
    CHECK(vitalis::WifiStandardKey("wifi4") == "panel.net.wifi.standard.wifi4");
    CHECK(vitalis::WifiStandardKey("wifi5") == "panel.net.wifi.standard.wifi5");
    CHECK(vitalis::WifiStandardKey("wifi6") == "panel.net.wifi.standard.wifi6");
    CHECK(vitalis::WifiStandardKey("wifi6e") == "panel.net.wifi.standard.wifi6e");
    CHECK(vitalis::WifiStandardKey("wifi7") == "panel.net.wifi.standard.wifi7");
    CHECK(vitalis::WifiStandardKey("wifi8").empty());
    CHECK(vitalis::WifiStandardKey("").empty());
    CHECK(vitalis::WifiBandKey("2.4") == "panel.net.wifi.band.ghz_2_4");
    CHECK(vitalis::WifiBandKey("5") == "panel.net.wifi.band.ghz_5");
    CHECK(vitalis::WifiBandKey("6") == "panel.net.wifi.band.ghz_6");
    CHECK(vitalis::WifiBandKey("60").empty());
    CHECK(vitalis::WifiBandKey("").empty());
}

// The row of the numbers card: the speed of an ethernet link, or a Wi-Fi link with at least one known part.
TEST(link_row_key_is_the_speed_for_ethernet_and_a_known_part_for_wifi)
{
    vitalis::PanelLink ethernet;
    ethernet.kind = "ethernet";
    ethernet.speedText = "1 Gbps";
    CHECK(vitalis::LinkRowKey(ethernet) == "link_speed");

    vitalis::PanelLink ethernetNoSpeed;
    ethernetNoSpeed.kind = "ethernet";
    CHECK(vitalis::LinkRowKey(ethernetNoSpeed).empty());

    vitalis::PanelLink wifi;
    wifi.kind = "wifi";
    wifi.standard = "wifi6e";
    wifi.band = "5";
    wifi.channel = 36u;
    CHECK(vitalis::LinkRowKey(wifi) == "link_wifi");

    vitalis::PanelLink onlyChannel;
    onlyChannel.kind = "wifi";
    onlyChannel.channel = 36u;
    CHECK(vitalis::LinkRowKey(onlyChannel) == "link_wifi");

    vitalis::PanelLink unknownParts;
    unknownParts.kind = "wifi";
    unknownParts.standard = "wifi9";
    unknownParts.band = "60";
    CHECK(vitalis::LinkRowKey(unknownParts).empty());

    vitalis::PanelLink cellular;
    cellular.kind = "cellular";
    cellular.speedText = "1 Gbps";
    CHECK(vitalis::LinkRowKey(cellular).empty());
}

namespace {

// The words of a Wi-Fi link from the string table: the standard, the band and the channel template.
vitalis::LinkWords WifiWords()
{
    vitalis::LinkWords words;
    words.standard = L"Wi-Fi 6E";
    words.band = L"5 GHz";
    words.channelFormat = L"canal {0}";
    return words;
}

}  // namespace

// The row text of an ethernet link is the speed text the core formats.
TEST(link_row_text_of_ethernet_is_the_speed_text)
{
    vitalis::PanelLink ethernet;
    ethernet.kind = "ethernet";
    ethernet.speedText = "2,5 Gbps";
    CHECK(vitalis::LinkRowText(ethernet, WifiWords()) == "2,5 Gbps");
}

// The known parts of a Wi-Fi link in the order standard, band and channel, with a middle dot (U+00B7) between them.
TEST(link_row_text_of_wifi_joins_the_parts_in_order)
{
    vitalis::PanelLink wifi;
    wifi.kind = "wifi";
    wifi.standard = "wifi6e";
    wifi.band = "5";
    wifi.channel = 36u;
    CHECK(vitalis::LinkRowText(wifi, WifiWords()) == "Wi-Fi 6E \xC2\xB7 5 GHz \xC2\xB7 canal 36");
}

// A part that the link does not have, or whose code the table does not know, arrives as an empty word and is left out.
TEST(link_row_text_leaves_out_the_absent_parts)
{
    vitalis::LinkWords noStandard = WifiWords();
    noStandard.standard.clear();
    vitalis::PanelLink band;
    band.kind = "wifi";
    band.band = "5";
    CHECK(vitalis::LinkRowText(band, noStandard) == "5 GHz");

    vitalis::LinkWords noStandardOrBand = noStandard;
    noStandardOrBand.band.clear();
    vitalis::PanelLink channel;
    channel.kind = "wifi";
    channel.channel = 37u;
    CHECK(vitalis::LinkRowText(channel, noStandardOrBand) == "canal 37");

    vitalis::PanelLink none;
    none.kind = "wifi";
    CHECK(vitalis::LinkRowText(none, noStandardOrBand).empty());
}

// The hero of the network panel is the total when the core sends it with text; without it, the hero text of the data
// (the download rate).
TEST(network_hero_is_the_total_when_present)
{
    PanelData data;
    data.hero.text = "850 kbit/s";
    data.numbers = {PanelText{"down", "850 kbit/s"}, PanelText{"total", "1,7 Mbit/s"}};
    CHECK(vitalis::NetworkHeroText(data) == "1,7 Mbit/s");
}

TEST(network_hero_is_the_download_when_the_total_is_absent_or_empty)
{
    PanelData data;
    data.hero.text = "1,2 MiB/s";
    data.numbers = {PanelText{"down", "1,2 MiB/s"}};
    CHECK(vitalis::NetworkHeroText(data) == "1,2 MiB/s");

    // A total without text gives no hero text of its own.
    data.numbers = {PanelText{"down", "1,2 MiB/s"}, PanelText{"total", ""}};
    CHECK(vitalis::NetworkHeroText(data) == "1,2 MiB/s");
}

// The total is the hero, so the numbers card has no total row: the rows come from the card's keys only.
TEST(network_numbers_card_has_no_total_row)
{
    const std::vector<std::string> keys = vitalis::NetworkNumberKeys();
    CHECK_EQ(keys.size(), std::size_t{5});
    std::vector<vitalis::NumberSpec> specs;
    for (std::size_t i = 0; i < keys.size(); ++i) {
        CHECK(keys[i] != "total");
        specs.push_back(vitalis::NumberSpec{keys[i], static_cast<unsigned>(i + 1)});
    }
    PanelData data;
    data.numbers = {PanelText{"down", "850 kbit/s"}, PanelText{"up", "120 kbit/s"}, PanelText{"total", "970 kbit/s"}};
    const std::vector<vitalis::panel::NumberRow> rows =
        vitalis::BuildNumberRows(specs, data.numbers, [](unsigned) { return std::wstring(); });
    CHECK_EQ(rows.size(), std::size_t{2});
}

// FR-006: the Windows Network panel has no temperature row, because no source exists for it. Its numbers card holds only its
// own keys, so no key has "temp" in it, and a wifi_temp entry of the data is not drawn.
TEST(network_numbers_card_has_no_temperature_row_on_windows)
{
    const std::vector<std::string> keys = vitalis::NetworkNumberKeys();
    std::vector<vitalis::NumberSpec> specs;
    for (std::size_t i = 0; i < keys.size(); ++i) {
        CHECK(keys[i].find("temp") == std::string::npos);
        specs.push_back(vitalis::NumberSpec{keys[i], static_cast<unsigned>(i + 1)});
    }
    PanelData data;
    data.numbers = {PanelText{"down", "850 kbit/s"}, PanelText{"wifi_temp", "41 C"}, PanelText{"temperature", "41 C"}};
    const std::vector<vitalis::panel::NumberRow> rows =
        vitalis::BuildNumberRows(specs, data.numbers, [](unsigned) { return std::wstring(); });
    CHECK_EQ(rows.size(), std::size_t{1});
    if (rows.size() == 1) {
        CHECK(rows[0].value == L"850 kbit/s");
    }
}

// The unit of the network chart: bit/s when the total text, else the download text, ends with bit/s.
TEST(network_rates_are_bits_by_the_total_or_the_download_text)
{
    PanelData total;
    total.numbers = {PanelText{"down", "12 KiB/s"}, PanelText{"total", "1,7 Mbit/s"}};
    CHECK(vitalis::NetworkRatesAreBits(total));

    // The total decides when it has text: a byte total is not bit/s, even with a bit/s download.
    PanelData totalBytes;
    totalBytes.numbers = {PanelText{"down", "850 kbit/s"}, PanelText{"total", "2 MiB/s"}};
    CHECK(!vitalis::NetworkRatesAreBits(totalBytes));

    // Without a total the download decides.
    PanelData downBits;
    downBits.numbers = {PanelText{"down", "850 kbit/s"}};
    CHECK(vitalis::NetworkRatesAreBits(downBits));

    PanelData downBytes;
    downBytes.numbers = {PanelText{"down", "12 KiB/s"}};
    CHECK(!vitalis::NetworkRatesAreBits(downBytes));

    // An empty total falls back to the download.
    PanelData emptyTotal;
    emptyTotal.numbers = {PanelText{"down", "12 Gbit/s"}, PanelText{"total", ""}};
    CHECK(vitalis::NetworkRatesAreBits(emptyTotal));

    CHECK(!vitalis::NetworkRatesAreBits(PanelData{}));
}

TEST(link_row_text_of_other_kinds_is_empty)
{
    vitalis::PanelLink cellular;
    cellular.kind = "cellular";
    cellular.speedText = "1 Gbps";
    CHECK(vitalis::LinkRowText(cellular, WifiWords()).empty());
}

// The numbers of the selected disk: the rates, then the temperature of that disk and the health row, in that order.
// The verified disk shows its endurance left (100 minus the used percent) and no code.
TEST(disk_numbers_are_the_rates_then_temperature_then_health)
{
    PanelDisk disk;
    disk.readText = "30 MiB/s";
    disk.writeText = "2 MiB/s";
    disk.tempText = "41 C";
    disk.health = 1;
    disk.healthPctUsed = 3;
    const std::vector<PanelText> entries = vitalis::DiskNumberEntries(disk, vitalis::PortugueseBrazilStyle(), "Failing");
    CHECK_EQ(entries.size(), std::size_t{4});
    if (entries.size() != 4) {
        return;
    }
    CHECK(entries[0].key == "read" && entries[0].text == "30 MiB/s");
    CHECK(entries[1].key == "write" && entries[1].text == "2 MiB/s");
    CHECK(entries[2].key == "temperature" && entries[2].text == "41 C");
    CHECK(entries[3].key == "health" && entries[3].text == "97%");
    CHECK(entries[3].code.empty());
}

// A failing disk has a critical health row: the endurance left when it is known, else the word alone.
TEST(disk_numbers_failing_health_is_critical_with_or_without_percentage)
{
    PanelDisk withPct;
    withPct.health = 2;
    withPct.healthPctUsed = 97;
    const std::vector<PanelText> withPctEntries =
        vitalis::DiskNumberEntries(withPct, vitalis::PortugueseBrazilStyle(), "Failing");
    CHECK_EQ(withPctEntries.size(), std::size_t{1});
    if (withPctEntries.size() == 1) {
        CHECK(withPctEntries[0].key == "health");
        CHECK(withPctEntries[0].text == "3%");
        CHECK(withPctEntries[0].code == vitalis::kNumberCodeCritical);
    }

    PanelDisk wordOnly;
    wordOnly.health = 2;
    const std::vector<PanelText> wordEntries =
        vitalis::DiskNumberEntries(wordOnly, vitalis::PortugueseBrazilStyle(), "Failing");
    CHECK_EQ(wordEntries.size(), std::size_t{1});
    if (wordEntries.size() == 1) {
        CHECK(wordEntries[0].key == "health");
        CHECK(wordEntries[0].text == "Failing");
        CHECK(wordEntries[0].code == vitalis::kNumberCodeCritical);
    }
}

// No health row for a verified disk without a percentage, nor for a disk without a health code.
TEST(disk_numbers_have_no_health_row_when_absent)
{
    PanelDisk noPercentage;
    noPercentage.health = 1;
    CHECK(vitalis::DiskNumberEntries(noPercentage, vitalis::PortugueseBrazilStyle(), "Failing").empty());

    PanelDisk none;
    CHECK(vitalis::DiskNumberEntries(none, vitalis::PortugueseBrazilStyle(), "Failing").empty());
}

// The temperature row only when the core sends the text of the disk.
TEST(disk_numbers_temperature_row_only_with_text)
{
    PanelDisk withText;
    withText.tempText = "41 C";
    const std::vector<PanelText> entries =
        vitalis::DiskNumberEntries(withText, vitalis::PortugueseBrazilStyle(), "Failing");
    CHECK_EQ(entries.size(), std::size_t{1});
    if (entries.size() == 1) {
        CHECK(entries[0].key == "temperature");
        CHECK(entries[0].text == "41 C");
    }

    PanelDisk withoutText;
    CHECK(vitalis::DiskNumberEntries(withoutText, vitalis::PortugueseBrazilStyle(), "Failing").empty());
}

// Each disk of the list shows its own temperature: the numbers of a disk carry the temp_text of that disk, not the text of
// the system volume.
TEST(disk_numbers_temperature_is_the_selected_disks_own_text)
{
    const std::optional<PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "disk", "hero": {"text": "40%"},
 "disks": [
   {"id": "", "label": "SSD", "used_pct": 40, "state": 0, "temp_text": "41 C"},
   {"id": "vol-d", "label": "D", "used_pct": 20, "state": 0, "temp_text": "38 C"}
 ]})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK_EQ(data->disks.size(), std::size_t{2});
    if (data->disks.size() != 2) {
        return;
    }

    const std::vector<PanelText> first =
        vitalis::DiskNumberEntries(data->disks[0], vitalis::PortugueseBrazilStyle(), "Failing");
    CHECK_EQ(first.size(), std::size_t{1});
    if (first.size() == 1) {
        CHECK(first[0].key == "temperature" && first[0].text == "41 C");
    }

    const std::vector<PanelText> second =
        vitalis::DiskNumberEntries(data->disks[1], vitalis::PortugueseBrazilStyle(), "Failing");
    CHECK_EQ(second.size(), std::size_t{1});
    if (second.size() == 1) {
        CHECK(second[0].key == "temperature" && second[0].text == "38 C");
    }
}

// A disk without temp_text has no temperature row, not a dash, even when another disk of the list has a reading.
TEST(disk_numbers_disk_without_temperature_text_has_no_temperature_row)
{
    const std::optional<PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "disk", "hero": {"text": "40%"},
 "disks": [
   {"id": "", "label": "SSD", "used_pct": 40, "state": 0, "temp_text": "41 C"},
   {"id": "vol-d", "label": "D", "used_pct": 20, "state": 0}
 ]})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK_EQ(data->disks.size(), std::size_t{2});
    if (data->disks.size() != 2) {
        return;
    }
    CHECK(data->disks[1].tempText.empty());
    const std::vector<PanelText> entries =
        vitalis::DiskNumberEntries(data->disks[1], vitalis::PortugueseBrazilStyle(), "Failing");
    CHECK(vitalis::FindText(entries, "temperature") == nullptr);
    CHECK(entries.empty());
}
