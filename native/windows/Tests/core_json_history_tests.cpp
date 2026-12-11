// Parsing of the history of the numbers rows and of the GPU and disk fields (contracts.md, "vt_panel_details"): a row with
// two series and their roles, a single series without a role, a row without history, and the malformed histories that are
// left out while the row, the list and the panel still parse.
#include "TestHarness.h"

#include "Platform/CoreJson.h"

#include <cstdint>
#include <optional>
#include <string>

namespace {

// A CPU panel with a frequency row that has two series, one per class of core (contracts.md example row).
constexpr const char* kFrequencyTwoSeries = R"json({
  "module": "cpu",
  "hero": {"value": 53, "text": "53%", "unit": 1, "state": 0},
  "numbers": [{"key": "frequency", "text": "3.20 GHz",
    "history": {"unit": 5, "series": [{"key": "cpu.freq.p", "role": 1}, {"key": "cpu.freq.e", "role": 2}]}}]
})json";

// A CPU panel with a numbers row that has one series and no role.
constexpr const char* kUserOneSeries = R"json({
  "module": "cpu",
  "hero": {"text": "53%"},
  "numbers": [{"key": "user", "text": "16%", "history": {"unit": 1, "series": [{"key": "cpu.user"}]}}]
})json";

// A GPU panel whose first GPU has the history of its clock only.
constexpr const char* kGpuClockHistory = R"json({
  "module": "gpu",
  "hero": {"value": 40, "text": "40%", "unit": 1, "state": 0},
  "gpus": [{"slot": 0, "name": "GPU", "kind": "discrete", "usage": 40, "usage_text": "40%",
    "clock_text": "1,8 GHz", "history_clock": {"unit": 5, "series": [{"key": "gpu0.clock"}]}}]
})json";

// A disk panel whose first disk has the history of its temperature only.
constexpr const char* kDiskTempHistory = R"json({
  "module": "disk",
  "hero": {"value": 50, "text": "50%", "unit": 1, "state": 0},
  "disks": [{"id": "C:", "label": "SSD", "state": 0, "used_pct": 50, "read_text": "1 MiB/s",
    "history_temp": {"unit": 4, "series": [{"key": "disk0.temp"}]}}]
})json";

// A GPU panel whose first GPU has the history of every field: usage, vram, temperature, clock, power and fan. The units
// are the VtUnit codes of the core: percent 1, celsius 4, hertz 5, watts 6, rpm 7.
constexpr const char* kGpuAllHistories = R"json({
  "module": "gpu",
  "hero": {"value": 40, "text": "40%", "unit": 1, "state": 0},
  "gpus": [{"slot": 0, "name": "GPU", "kind": "discrete", "usage": 40, "usage_text": "40%",
    "history_usage": {"unit": 1, "series": [{"key": "gpu.0.usage"}]},
    "history_vram": {"unit": 1, "series": [{"key": "gpu.0.vram"}]},
    "history_temperature": {"unit": 4, "series": [{"key": "gpu.0.temp"}]},
    "history_clock": {"unit": 5, "series": [{"key": "gpu.0.clock"}]},
    "history_power": {"unit": 6, "series": [{"key": "gpu.0.power"}]},
    "history_fan": {"unit": 7, "series": [{"key": "gpu.0.fan"}]}}]
})json";

// A GPU panel whose first GPU has no field history.
constexpr const char* kGpuNoHistories = R"json({
  "module": "gpu",
  "hero": {"value": 40, "text": "40%", "unit": 1, "state": 0},
  "gpus": [{"slot": 0, "name": "GPU", "kind": "discrete", "usage": 40, "usage_text": "40%"}]
})json";

// A disk panel whose first disk has the history of every field: used, read, write and temperature. The units are percent 1,
// bytes per second 3 and celsius 4.
constexpr const char* kDiskAllHistories = R"json({
  "module": "disk",
  "hero": {"value": 50, "text": "50%", "unit": 1, "state": 0},
  "disks": [{"id": "C:", "label": "SSD", "state": 0, "used_pct": 50, "read_text": "1 MiB/s", "write_text": "2 MiB/s",
    "history_used": {"unit": 1, "series": [{"key": "disk.C.used"}]},
    "history_read": {"unit": 3, "series": [{"key": "disk.C.read"}]},
    "history_write": {"unit": 3, "series": [{"key": "disk.C.write"}]},
    "history_temp": {"unit": 4, "series": [{"key": "disk.C.temp"}]}}]
})json";

// A disk panel whose first disk has no field history.
constexpr const char* kDiskNoHistories = R"json({
  "module": "disk",
  "hero": {"value": 50, "text": "50%", "unit": 1, "state": 0},
  "disks": [{"id": "C:", "label": "SSD", "state": 0, "used_pct": 50, "read_text": "1 MiB/s", "write_text": "2 MiB/s"}]
})json";

// A CPU panel with two numbers rows: the first carries the history under test, the second a valid one.
std::optional<vitalis::PanelData> ParseWithFirstHistory(const std::string& history)
{
    std::string text = R"json({"module": "cpu", "hero": {"text": "53%"}, "numbers": [{"key": "frequency", "text": "3.20 GHz", "history": )json";
    text += history;
    text += R"json(}, {"key": "user", "text": "16%", "history": {"unit": 1, "series": [{"key": "cpu.user"}]}}]})json";
    return vitalis::ParsePanelDetails(text);
}

// A malformed first history leaves out that member only: both rows and the panel still parse, and the valid row keeps its history.
void CheckHistoryLeftOut(const std::string& history)
{
    const std::optional<vitalis::PanelData> data = ParseWithFirstHistory(history);
    CHECK(data.has_value());
    if (!data || data->numbers.size() != 2) {
        CHECK(data.has_value() && data->numbers.size() == 2);
        return;
    }
    CHECK_EQ(data->numbers[0].text, std::string("3.20 GHz"));
    CHECK(!data->numbers[0].history.has_value());
    CHECK_EQ(data->numbers[1].text, std::string("16%"));
    CHECK(data->numbers[1].history.has_value());
}

// A history of a card field is present with its unit and one series of the given key, and has no role.
void CheckFieldHistory(const std::optional<vitalis::RowHistory>& history, int unit, const char* key)
{
    CHECK(history.has_value());
    if (!history || history->series.size() != 1) {
        CHECK(history.has_value() && history->series.size() == 1);
        return;
    }
    CHECK_EQ(history->unit, unit);
    CHECK_EQ(history->series[0].key, std::string(key));
    CHECK(!history->series[0].role.has_value());
}

}  // namespace

TEST(core_json_history_numbers_row_with_two_series_and_roles)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kFrequencyTwoSeries);
    CHECK(data.has_value());
    if (!data || data->numbers.size() != 1) {
        CHECK(data.has_value() && data->numbers.size() == 1);
        return;
    }
    const vitalis::PanelText& row = data->numbers[0];
    CHECK_EQ(row.text, std::string("3.20 GHz"));
    CHECK(row.history.has_value());
    if (!row.history || row.history->series.size() != 2) {
        CHECK(row.history.has_value() && row.history->series.size() == 2);
        return;
    }
    CHECK_EQ(row.history->unit, 5);
    CHECK_EQ(row.history->series[0].key, std::string("cpu.freq.p"));
    CHECK(row.history->series[0].role.has_value());
    CHECK_EQ(row.history->series[0].role.value_or(0), 1);
    CHECK_EQ(row.history->series[1].key, std::string("cpu.freq.e"));
    CHECK(row.history->series[1].role.has_value());
    CHECK_EQ(row.history->series[1].role.value_or(0), 2);
}

TEST(core_json_history_single_series_has_no_role)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kUserOneSeries);
    CHECK(data.has_value());
    if (!data || data->numbers.size() != 1) {
        CHECK(data.has_value() && data->numbers.size() == 1);
        return;
    }
    const vitalis::PanelText& row = data->numbers[0];
    CHECK(row.history.has_value());
    if (!row.history || row.history->series.size() != 1) {
        CHECK(row.history.has_value() && row.history->series.size() == 1);
        return;
    }
    CHECK_EQ(row.history->unit, 1);
    CHECK_EQ(row.history->series[0].key, std::string("cpu.user"));
    CHECK(!row.history->series[0].role.has_value());
}

TEST(core_json_history_row_without_history_is_empty)
{
    // An absent history and a null one both leave the row without history; the row keeps its text.
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "cpu", "hero": {"text": "53%"}, "numbers": [{"key": "temperature", "text": "53"}, {"key": "user", "text": "16%", "history": null}]})json");
    CHECK(data.has_value());
    if (!data || data->numbers.size() != 2) {
        CHECK(data.has_value() && data->numbers.size() == 2);
        return;
    }
    CHECK_EQ(data->numbers[0].text, std::string("53"));
    CHECK(!data->numbers[0].history.has_value());
    CHECK_EQ(data->numbers[1].text, std::string("16%"));
    CHECK(!data->numbers[1].history.has_value());
}

TEST(core_json_history_malformed_history_is_left_out_and_the_row_stays)
{
    CheckHistoryLeftOut(R"json({"unit": 5, "series": []})json");                                      // empty series
    CheckHistoryLeftOut(R"json({"series": [{"key": "cpu.freq.p"}]})json");                           // unit missing
    CheckHistoryLeftOut(R"json({"unit": 5, "series": [{"key": "a"}, {"key": "b"}, {"key": "c"}, {"key": "d"}, {"key": "e"}]})json");  // five series
    CheckHistoryLeftOut(R"json({"unit": 5, "series": [{"key": 7}]})json");                            // key not a string
    CheckHistoryLeftOut(R"json({"unit": 5, "series": ["cpu.freq.p"]})json");                         // series entry not an object
    CheckHistoryLeftOut(R"json({"unit": 5, "series": [{"key": "a", "role": "1"}]})json");             // role of another type
    CheckHistoryLeftOut(R"json({"unit": "5", "series": [{"key": "a"}]})json");                        // unit of another type
    CheckHistoryLeftOut(R"json(5)json");                                                              // history not an object
}

TEST(core_json_history_four_series_is_the_limit)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "cpu", "hero": {"text": "1"}, "numbers": [{"key": "cores", "text": "4",
  "history": {"unit": 1, "series": [{"key": "a"}, {"key": "b"}, {"key": "c"}, {"key": "d"}]}}]})json");
    CHECK(data.has_value());
    if (!data || data->numbers.size() != 1) {
        CHECK(data.has_value() && data->numbers.size() == 1);
        return;
    }
    CHECK(data->numbers[0].history.has_value());
    if (data->numbers[0].history) {
        CHECK_EQ(data->numbers[0].history->series.size(), static_cast<std::size_t>(4));
    }
}

TEST(core_json_history_card_fields_read_their_own_history_only)
{
    const std::optional<vitalis::PanelData> gpuData = vitalis::ParsePanelDetails(kGpuClockHistory);
    CHECK(gpuData.has_value());
    if (!gpuData || gpuData->gpus.size() != 1) {
        CHECK(gpuData.has_value() && gpuData->gpus.size() == 1);
        return;
    }
    const vitalis::PanelGpu& gpu = gpuData->gpus[0];
    CHECK_EQ(gpu.clockText, std::string("1,8 GHz"));
    CHECK(gpu.historyClock.has_value());
    if (gpu.historyClock) {
        CHECK_EQ(gpu.historyClock->unit, 5);
        CHECK_EQ(gpu.historyClock->series.size(), static_cast<std::size_t>(1));
        if (gpu.historyClock->series.size() == 1) {
            CHECK_EQ(gpu.historyClock->series[0].key, std::string("gpu0.clock"));
        }
    }
    CHECK(!gpu.historyUsage.has_value());
    CHECK(!gpu.historyVram.has_value());
    CHECK(!gpu.historyTemperature.has_value());
    CHECK(!gpu.historyPower.has_value());
    CHECK(!gpu.historyFan.has_value());

    const std::optional<vitalis::PanelData> diskData = vitalis::ParsePanelDetails(kDiskTempHistory);
    CHECK(diskData.has_value());
    if (!diskData || diskData->disks.size() != 1) {
        CHECK(diskData.has_value() && diskData->disks.size() == 1);
        return;
    }
    const vitalis::PanelDisk& disk = diskData->disks[0];
    CHECK_EQ(disk.readText, std::string("1 MiB/s"));
    CHECK(disk.historyTemp.has_value());
    if (disk.historyTemp) {
        CHECK_EQ(disk.historyTemp->unit, 4);
        CHECK_EQ(disk.historyTemp->series.size(), static_cast<std::size_t>(1));
        if (disk.historyTemp->series.size() == 1) {
            CHECK_EQ(disk.historyTemp->series[0].key, std::string("disk0.temp"));
        }
    }
    CHECK(!disk.historyUsed.has_value());
    CHECK(!disk.historyRead.has_value());
    CHECK(!disk.historyWrite.has_value());
}

TEST(core_json_history_malformed_card_history_keeps_the_card)
{
    // A GPU clock history without series, and a disk temperature history with a key that is not a string: each member
    // is left out, and the GPU, the disk and the list still parse.
    const std::optional<vitalis::PanelData> gpuData = vitalis::ParsePanelDetails(
        R"json({"module": "gpu", "hero": {"text": "40%"}, "gpus": [{"slot": 0, "name": "GPU", "kind": "discrete", "usage": 40, "history_clock": {"unit": 5}}]})json");
    CHECK(gpuData.has_value());
    if (!gpuData || gpuData->gpus.size() != 1) {
        CHECK(gpuData.has_value() && gpuData->gpus.size() == 1);
        return;
    }
    CHECK(!gpuData->gpus[0].historyClock.has_value());
    CHECK(gpuData->gpus[0].usage.has_value());
    CHECK_EQ(gpuData->gpus[0].name, std::string("GPU"));

    const std::optional<vitalis::PanelData> diskData = vitalis::ParsePanelDetails(
        R"json({"module": "disk", "hero": {"text": "50%"}, "disks": [{"id": "C:", "label": "SSD", "state": 0, "history_temp": {"unit": 2, "series": [{"key": 3}]}}, {"id": "D:", "label": "HDD", "state": 0, "history_temp": {"unit": 2, "series": [{"key": "disk1.temp"}]}}]})json");
    CHECK(diskData.has_value());
    if (!diskData || diskData->disks.size() != 2) {
        CHECK(diskData.has_value() && diskData->disks.size() == 2);
        return;
    }
    CHECK_EQ(diskData->disks[0].label, std::string("SSD"));
    CHECK(!diskData->disks[0].historyTemp.has_value());
    CHECK_EQ(diskData->disks[1].label, std::string("HDD"));
    CHECK(diskData->disks[1].historyTemp.has_value());
}

TEST(core_json_history_subtitle_and_process_entries_keep_their_fields)
{
    // A subtitle entry keeps its key and text and has no history. A process row keeps its name, value and text.
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(R"json({
  "module": "cpu",
  "hero": {"text": "53%"},
  "subtitle": [{"key": "frequency", "text": "5,15 GHz"}],
  "processes": [{"name": "Navegador", "value": 1024, "text": "17,7%"}]
})json");
    CHECK(data.has_value());
    if (!data || data->subtitle.size() != 1 || data->processes.size() != 1) {
        CHECK(data.has_value() && data->subtitle.size() == 1 && data->processes.size() == 1);
        return;
    }
    CHECK_EQ(data->subtitle[0].key, std::string("frequency"));
    CHECK_EQ(data->subtitle[0].text, std::string("5,15 GHz"));
    CHECK(!data->subtitle[0].history.has_value());
    CHECK_EQ(data->processes[0].name, std::string("Navegador"));
    CHECK(data->processes[0].value == 1024.0);
    CHECK_EQ(data->processes[0].text, std::string("17,7%"));
}

TEST(core_json_history_gpu_card_reads_the_history_of_every_field)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kGpuAllHistories);
    CHECK(data.has_value());
    if (!data || data->gpus.size() != 1) {
        CHECK(data.has_value() && data->gpus.size() == 1);
        return;
    }
    const vitalis::PanelGpu& gpu = data->gpus[0];
    CheckFieldHistory(gpu.historyUsage, 1, "gpu.0.usage");
    CheckFieldHistory(gpu.historyVram, 1, "gpu.0.vram");
    CheckFieldHistory(gpu.historyTemperature, 4, "gpu.0.temp");
    CheckFieldHistory(gpu.historyClock, 5, "gpu.0.clock");
    CheckFieldHistory(gpu.historyPower, 6, "gpu.0.power");
    CheckFieldHistory(gpu.historyFan, 7, "gpu.0.fan");
}

TEST(core_json_history_gpu_card_without_field_histories_has_none)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kGpuNoHistories);
    CHECK(data.has_value());
    if (!data || data->gpus.size() != 1) {
        CHECK(data.has_value() && data->gpus.size() == 1);
        return;
    }
    const vitalis::PanelGpu& gpu = data->gpus[0];
    CHECK_EQ(gpu.name, std::string("GPU"));
    CHECK(gpu.usage.has_value());
    CHECK(!gpu.historyUsage.has_value());
    CHECK(!gpu.historyVram.has_value());
    CHECK(!gpu.historyTemperature.has_value());
    CHECK(!gpu.historyClock.has_value());
    CHECK(!gpu.historyPower.has_value());
    CHECK(!gpu.historyFan.has_value());
}

TEST(core_json_history_disk_card_reads_the_history_of_every_field)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kDiskAllHistories);
    CHECK(data.has_value());
    if (!data || data->disks.size() != 1) {
        CHECK(data.has_value() && data->disks.size() == 1);
        return;
    }
    const vitalis::PanelDisk& disk = data->disks[0];
    CheckFieldHistory(disk.historyUsed, 1, "disk.C.used");
    CheckFieldHistory(disk.historyRead, 3, "disk.C.read");
    CheckFieldHistory(disk.historyWrite, 3, "disk.C.write");
    CheckFieldHistory(disk.historyTemp, 4, "disk.C.temp");
}

TEST(core_json_history_disk_card_without_field_histories_has_none)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kDiskNoHistories);
    CHECK(data.has_value());
    if (!data || data->disks.size() != 1) {
        CHECK(data.has_value() && data->disks.size() == 1);
        return;
    }
    const vitalis::PanelDisk& disk = data->disks[0];
    CHECK_EQ(disk.label, std::string("SSD"));
    CHECK_EQ(disk.writeText, std::string("2 MiB/s"));
    CHECK(!disk.historyUsed.has_value());
    CHECK(!disk.historyRead.has_value());
    CHECK(!disk.historyWrite.has_value());
    CHECK(!disk.historyTemp.has_value());
}

TEST(core_json_history_series_not_an_array_is_left_out)
{
    CheckHistoryLeftOut(R"json({"unit": 5})json");                                    // series missing
    CheckHistoryLeftOut(R"json({"unit": 5, "series": {"key": "cpu.freq.p"}})json");   // series an object
    CheckHistoryLeftOut(R"json({"unit": 5, "series": "cpu.freq.p"})json");            // series a string
    CheckHistoryLeftOut(R"json({"unit": 5, "series": null})json");                    // series null
}

TEST(core_json_history_series_entry_without_key_is_left_out)
{
    CheckHistoryLeftOut(R"json({"unit": 5, "series": [{"role": 1}]})json");                // key missing
    CheckHistoryLeftOut(R"json({"unit": 5, "series": [{"key": "a"}, {"role": 2}]})json");  // key missing in the second entry
}

TEST(core_json_history_role_outside_one_to_four_is_kept)
{
    // Decision: a role is any integer. A role outside 1 to 4 is kept, and the shells ignore the roles they do not know
    // (CoreJson.h, RowHistorySeries).
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "cpu", "hero": {"text": "53%"}, "numbers": [{"key": "frequency", "text": "3.20 GHz",
  "history": {"unit": 5, "series": [{"key": "a", "role": 9}, {"key": "b", "role": -1}]}}]})json");
    CHECK(data.has_value());
    if (!data || data->numbers.size() != 1) {
        CHECK(data.has_value() && data->numbers.size() == 1);
        return;
    }
    const std::optional<vitalis::RowHistory>& history = data->numbers[0].history;
    CHECK(history.has_value());
    if (!history || history->series.size() != 2) {
        CHECK(history.has_value() && history->series.size() == 2);
        return;
    }
    CHECK(history->series[0].role.has_value());
    CHECK_EQ(history->series[0].role.value_or(-99), 9);
    CHECK(history->series[1].role.has_value());
    CHECK_EQ(history->series[1].role.value_or(-99), -1);
}
