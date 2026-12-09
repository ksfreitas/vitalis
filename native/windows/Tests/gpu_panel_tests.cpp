// Tests for the GPU panel rules (design GpuPanel; FR-003, FR-003a, FR-003b, FR-016, FR-019, US-004):
// the fixed series color of each GPU slot, the history series keys for 1 to 4 GPUs, the em dash of a missing
// field, the GPU badge text (string resources in both languages), the frame rate line, and the GPU fields of the
// vt_panel_details JSON (contracts.md; crates/vitalis-core/src/panel.rs).

#include "TestHarness.h"

#include "Platform/CoreJson.h"
#include "Platform/GpuPanelModel.h"

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <optional>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

// The vt_panel_details example of the GPU panel, as panel.rs emits it: two GPUs, the busiest is slot 1 and the
// integrated GPU has no fan. The escape in the hero reason is the em dash of the core's unavailable text.
constexpr const char* kGpuPanelExample = R"json({"module": "gpu",
 "hero": {"value": 74, "unit": 1, "text": "74%", "state": 1},
 "subtitle": [],
 "numbers": [{"key": "fps", "text": "27 fps"}],
 "processes": [{"name": "Jogo", "value": 68.0, "text": "68%", "gpu_slot": 1},
               {"name": "Navegador", "value": 9.0, "text": "9%", "gpu_slot": 0}],
 "busiest_slot": 1,
 "gpus": [
   {"slot": 0, "name": "Intel(R) Iris Xe", "kind": "integrated", "usage": 12, "usage_text": "12%",
    "vram_used_text": "0,6 GiB", "vram_total_text": "2 GiB", "temperature_text": "52°",
    "clock_text": "350 MHz", "power_text": "3 W", "fields": ["usage", "vram", "temperature", "clock", "power"]},
   {"slot": 1, "name": "NVIDIA GeForce RTX 4080", "kind": "discrete", "usage": 74, "usage_text": "74%",
    "vram_used_text": "5,1 GiB", "vram_total_text": "8 GiB", "temperature_text": "71°",
    "clock_text": "1,85 GHz", "power_text": "96 W", "fan_text": "2.150 rpm",
    "fields": ["usage", "vram", "temperature", "clock", "power", "fan"]}
 ]})json";

// The em dash (U+2014) in UTF-8.
constexpr const char* kEmDash = "\xE2\x80\x94";

// A GPU list of count entries in slots 0 .. count - 1, for the series tests.
vitalis::PanelData DataWithSlots(const std::vector<unsigned>& slots)
{
    vitalis::PanelData data;
    for (unsigned slot : slots) {
        vitalis::PanelGpu gpu;
        gpu.slot = static_cast<std::uint8_t>(slot);
        gpu.name = "GPU";
        gpu.kind = "discrete";
        data.gpus.push_back(gpu);
    }
    return data;
}

// The folder that holds native\windows\Strings, found by walking up from the test executable.
fs::path FindRepositoryRoot()
{
    std::wstring buffer(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    buffer.resize(length);
    for (fs::path dir = fs::path(buffer).parent_path(); !dir.empty(); dir = dir.parent_path()) {
        if (fs::is_directory(dir / "native" / "windows" / "Strings")) {
            return dir;
        }
        if (dir == dir.parent_path()) {
            break;
        }
    }
    return {};
}

}  // namespace

// The fixed series colors of the GPU slots: series-d, series-a, series-c, series-f, as indexes of the series colors
// (0 = series-a ... 5 = series-f). The mapping is the same on every call, and a slot outside 0 to 3 has none.
TEST(gpu_series_slot_colors_are_fixed_and_stable)
{
    const int expected[vitalis::kGpuSlotCount] = {3, 0, 2, 5};
    for (int round = 0; round < 2; ++round) {
        for (unsigned slot = 0; slot < vitalis::kGpuSlotCount; ++slot) {
            CHECK_EQ(vitalis::GpuSeriesSlot(slot), expected[slot]);
        }
    }
    CHECK_EQ(vitalis::GpuSeriesSlot(4), -1);
    CHECK_EQ(vitalis::GpuSeriesSlot(99), -1);

    // Four GPUs, four different series colors.
    for (unsigned a = 0; a < vitalis::kGpuSlotCount; ++a) {
        for (unsigned b = a + 1; b < vitalis::kGpuSlotCount; ++b) {
            CHECK(vitalis::GpuSeriesSlot(a) != vitalis::GpuSeriesSlot(b));
        }
    }
}

// One to four GPUs give the series keys gpu.<n>.usage of the GPUs that are present, in slot order.
TEST(gpu_usage_series_keys_for_one_to_four_gpus)
{
    CHECK(vitalis::GpuUsageSeriesKey(0) == "gpu.0.usage");
    CHECK(vitalis::GpuUsageSeriesKey(3) == "gpu.3.usage");

    const std::string expected[4] = {
        "gpu.0.usage",
        "gpu.0.usage,gpu.1.usage",
        "gpu.0.usage,gpu.1.usage,gpu.2.usage",
        "gpu.0.usage,gpu.1.usage,gpu.2.usage,gpu.3.usage",
    };
    for (unsigned count = 1; count <= 4; ++count) {
        std::vector<unsigned> slots;
        for (unsigned slot = 0; slot < count; ++slot) {
            slots.push_back(slot);
        }
        CHECK(vitalis::GpuUsageSeriesCsv(slots) == expected[count - 1]);
        CHECK(vitalis::GpuSlotsOf(DataWithSlots(slots)) == slots);
    }
    CHECK(vitalis::GpuUsageSeriesCsv(std::vector<unsigned>()).empty());
}

// The slots of the data keep the core's order; a slot outside 0 to 3 and a repeated slot are left out.
TEST(gpu_slots_of_data_skip_invalid_and_repeated_slots)
{
    const std::vector<unsigned> kept = vitalis::GpuSlotsOf(DataWithSlots({1, 7, 1, 3}));
    CHECK(kept == (std::vector<unsigned>{1, 3}));
    CHECK(vitalis::GpuSlotsOf(vitalis::PanelData{}).empty());
}

// A field the core leaves out is an empty text, and it shows the em dash. A text that is present is shown as it is.
TEST(gpu_missing_field_renders_em_dash)
{
    CHECK(vitalis::FieldOrDash("") == kEmDash);
    CHECK(vitalis::FieldOrDash("52\xC2\xB0") == "52\xC2\xB0");

    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kGpuPanelExample);
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK_EQ(data->gpus.size(), std::size_t{2});
    if (data->gpus.size() != 2) {
        return;
    }
    CHECK(vitalis::FieldOrDash(data->gpus[0].fanText) == kEmDash);  // no fan on the integrated GPU
    CHECK(vitalis::FieldOrDash(data->gpus[1].fanText) == "2.150 rpm");
}

// The per-GPU numbers and the process slots of the core's JSON reach the data model.
TEST(gpu_panel_json_parses_gpus_busiest_and_process_slots)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kGpuPanelExample);
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK(data->busiestSlot.has_value());
    CHECK_EQ(static_cast<int>(data->busiestSlot.value_or(9)), 1);
    CHECK_EQ(data->gpus.size(), std::size_t{2});
    if (data->gpus.size() != 2) {
        return;
    }
    const vitalis::PanelGpu& integrated = data->gpus[0];
    CHECK_EQ(static_cast<int>(integrated.slot), 0);
    CHECK(integrated.kind == "integrated");
    CHECK(integrated.name == "Intel(R) Iris Xe");
    CHECK(integrated.usage.has_value());
    CHECK_EQ(integrated.usage.value_or(-1.0), 12.0);
    CHECK(integrated.usageText == "12%");
    CHECK(integrated.vramUsedText == "0,6 GiB");
    CHECK(integrated.vramTotalText == "2 GiB");
    CHECK(integrated.temperatureText == "52\xC2\xB0");
    CHECK(integrated.clockText == "350 MHz");
    CHECK(integrated.powerText == "3 W");
    CHECK(integrated.fanText.empty());
    CHECK(data->gpus[1].fanText == "2.150 rpm");

    CHECK_EQ(data->processes.size(), std::size_t{2});
    if (data->processes.size() == 2) {
        CHECK(data->processes[0].gpuSlot.has_value());
        CHECK_EQ(static_cast<int>(data->processes[0].gpuSlot.value_or(9)), 1);
        CHECK_EQ(static_cast<int>(data->processes[1].gpuSlot.value_or(9)), 0);
    }
}

// Without GPUs the busiest slot is null and the list is empty.
TEST(gpu_panel_json_busiest_is_absent_without_gpus)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "gpu", "hero": {"value": null, "text": "—", "reason": 1},
 "busiest_slot": null, "gpus": []})json");
    CHECK(data.has_value());
    if (data) {
        CHECK(!data->busiestSlot.has_value());
        CHECK(data->gpus.empty());
        // The hero reason is an integer code: 1 is no_hardware.
        CHECK_EQ(static_cast<int>(data->hero.reason), 1);
    }
}

// The frame rate line exists only when the core sends the fps number: shown with its text, hidden otherwise.
TEST(gpu_fps_line_shows_only_when_the_core_sends_fps)
{
    const std::optional<vitalis::PanelData> shown = vitalis::ParsePanelDetails(kGpuPanelExample);
    CHECK(shown.has_value());
    if (shown) {
        const std::optional<std::string> text = vitalis::FpsLineText(*shown);
        CHECK(text.has_value());
        CHECK(text.value_or("") == "27 fps");
    }

    const std::optional<vitalis::PanelData> hidden = vitalis::ParsePanelDetails(
        R"json({"module": "gpu", "hero": {"value": 12, "text": "12%"}, "numbers": [], "processes": [], "gpus": []})json");
    CHECK(hidden.has_value());
    if (hidden) {
        CHECK(!vitalis::FpsLineText(*hidden).has_value());
    }

    vitalis::PanelData empty;
    empty.numbers.push_back(vitalis::PanelText{"fps", ""});
    CHECK(!vitalis::FpsLineText(empty).has_value());

    vitalis::PanelData other;
    other.numbers.push_back(vitalis::PanelText{"user", "16%"});
    CHECK(!vitalis::FpsLineText(other).has_value());
}

// The GPU badge and the slot labels are string resources: "GPU0" to "GPU3" in both languages (Panels.Gpu.resw).
// The keys have no digit-leading segment, so the slot number is the end of the key.
TEST(gpu_badge_text_is_gpu_slot_in_both_languages)
{
    const fs::path root = FindRepositoryRoot();
    for (const char* locale : {"pt-BR", "en-US"}) {
        const fs::path file = root / "native" / "windows" / "Strings" / locale / "Panels.Gpu.resw";
        std::ifstream in(file, std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        const std::string xml = text.str();
        for (unsigned slot = 0; slot < vitalis::kGpuSlotCount; ++slot) {
            const std::string key = "panel.gpu.slot" + std::to_string(slot);
            const std::regex entry("<data\\s+name=\"" + key + "\"[^>]*>\\s*<value>([^<]*)</value>");
            std::smatch match;
            const bool found = std::regex_search(xml, match, entry);
            CHECK(found);
            CHECK(found && match[1].str() == "GPU" + std::to_string(slot));
        }
    }
}

// The card reserves the rows of the setting (kDefaultProcessRows here) whatever the number of processes, so its height is
// the same at 0, 1, 3 and 6 processes. A height that followed the processes made the window jump from tick to tick.
TEST(gpu_process_card_height_is_the_same_for_any_process_count)
{
    const vitalis::GpuProcessCardMetrics metrics{12.0f, 18.0f, 8.0f, 22.0f};
    const float expected = 12.0f + 18.0f + 12.0f + 8.0f + 4.0f * 22.0f;  // padding, title, padding, gap, four rows
    for (std::size_t count : {std::size_t{0}, std::size_t{1}, std::size_t{3}, std::size_t{6}}) {
        std::vector<vitalis::PanelProcess> processes;
        for (std::size_t i = 0; i < count; ++i) {
            processes.push_back(vitalis::PanelProcess{"App" + std::to_string(i), 10.0 + static_cast<double>(i), "x"});
        }
        const std::vector<std::optional<vitalis::PanelProcess>> rows = vitalis::GpuProcessRows(processes);
        CHECK_EQ(rows.size(), vitalis::kDefaultProcessRows);
        CHECK(vitalis::GpuProcessCardHeight(rows.size(), metrics) == expected);
        // The rows after the last process are empty and keep their place.
        for (std::size_t i = 0; i < rows.size(); ++i) {
            CHECK(rows[i].has_value() == (i < count));
        }
    }
}

// Rows of equal value keep one order whatever the order of the core's list: by name, then by GPU slot, with a row
// that has no slot first. The core sends no process id, so the name is the last identity in the order.
TEST(gpu_process_rows_tie_break_is_stable)
{
    const std::vector<vitalis::PanelProcess> base = {
        vitalis::PanelProcess{"Zeta", 0.0, "0,0%"},
        vitalis::PanelProcess{"Alpha", 0.0, "0,0%"},
        vitalis::PanelProcess{"Mid", 0.0, "0,0%"},
    };
    std::vector<std::size_t> order = {0, 1, 2};
    std::string reference;
    do {
        std::vector<vitalis::PanelProcess> shuffled;
        for (std::size_t index : order) {
            shuffled.push_back(base[index]);
        }
        std::string names;
        for (const std::optional<vitalis::PanelProcess>& row : vitalis::GpuProcessRows(shuffled)) {
            names += row ? row->name + "," : std::string("-,");
        }
        if (reference.empty()) {
            reference = names;
        }
        CHECK(names == reference);
    } while (std::next_permutation(order.begin(), order.end()));
    CHECK(reference == "Alpha,Mid,Zeta,-,");

    // The same name and value: a row without a GPU slot first, then the slots in order.
    std::vector<vitalis::PanelProcess> slots = {
        vitalis::PanelProcess{"Jogo", 0.0, "0,0%", std::optional<std::uint8_t>(std::uint8_t{2})},
        vitalis::PanelProcess{"Jogo", 0.0, "0,0%", std::nullopt},
        vitalis::PanelProcess{"Jogo", 0.0, "0,0%", std::optional<std::uint8_t>(std::uint8_t{0})},
    };
    const std::vector<std::optional<vitalis::PanelProcess>> rows = vitalis::GpuProcessRows(slots);
    CHECK(rows.size() == vitalis::kDefaultProcessRows);
    CHECK(rows[0].has_value() && !rows[0]->gpuSlot.has_value());
    CHECK(rows[1].has_value() && rows[1]->gpuSlot.value_or(9) == 0);
    CHECK(rows[2].has_value() && rows[2]->gpuSlot.value_or(9) == 2);
}

// The core sends fps_reason only while frame rate is on and its reading is unavailable. Without it the field is 0.
TEST(gpu_panel_json_reads_the_frame_rate_reason)
{
    const std::optional<vitalis::PanelData> unavailable = vitalis::ParsePanelDetails(
        R"json({"module": "gpu", "hero": {"value": 12, "text": "12%"}, "numbers": [], "processes": [], "gpus": [],
 "fps_reason": 3})json");
    CHECK(unavailable.has_value());
    if (unavailable) {
        CHECK_EQ(static_cast<int>(unavailable->fpsReason), 3);
    }

    const std::optional<vitalis::PanelData> working = vitalis::ParsePanelDetails(
        R"json({"module": "gpu", "hero": {"value": 12, "text": "12%"}, "numbers": [{"key": "fps", "text": "27 fps"}],
 "processes": [], "gpus": []})json");
    CHECK(working.has_value());
    if (working) {
        CHECK_EQ(static_cast<int>(working->fpsReason), 0);
    }
}

// Each reason code of the frame rate has its note kind: no reason gives no note, the two codes with their own text
// give their kind, and any other code gives the generic note.
TEST(gpu_fps_note_kind_follows_the_reason_code)
{
    CHECK(vitalis::FpsNoteOf(0) == vitalis::FpsNote::None);
    CHECK(vitalis::FpsNoteOf(3) == vitalis::FpsNote::NeedsPerfLogUsers);
    CHECK(vitalis::FpsNoteOf(4) == vitalis::FpsNote::UnsupportedOs);
    CHECK(vitalis::FpsNoteOf(2) == vitalis::FpsNote::Unavailable);
    CHECK(vitalis::FpsNoteOf(8) == vitalis::FpsNote::Unavailable);
}

// The frame rate note has its text in both languages (Panels.Gpu.resw): the generic note and the two notes of the
// reason codes. Each text is not empty and has no exclamation mark (design tone).
TEST(gpu_fps_note_strings_exist_in_both_languages)
{
    const fs::path root = FindRepositoryRoot();
    for (const char* locale : {"pt-BR", "en-US"}) {
        const fs::path file = root / "native" / "windows" / "Strings" / locale / "Panels.Gpu.resw";
        std::ifstream in(file, std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        const std::string xml = text.str();
        for (const char* key : {"panel.gpu.fps.unavailable", "panel.gpu.fps.needs_perf_log_users",
                                "panel.gpu.fps.unsupported_os"}) {
            const std::regex entry(std::string("<data\\s+name=\"") + key + "\"[^>]*>\\s*<value>([^<]+)</value>");
            std::smatch match;
            const bool found = std::regex_search(xml, match, entry);
            CHECK(found);
            CHECK(found && match[1].str().find('!') == std::string::npos);
        }
    }
}

// The rows are the highest values first, at most the rows of the setting (four by default).
TEST(gpu_process_rows_highest_first_and_at_most_four)
{
    const std::vector<vitalis::PanelProcess> processes = {
        vitalis::PanelProcess{"P1", 1.0, "1%"}, vitalis::PanelProcess{"P2", 5.0, "5%"},
        vitalis::PanelProcess{"P3", 3.0, "3%"}, vitalis::PanelProcess{"P4", 9.0, "9%"},
        vitalis::PanelProcess{"P5", 2.0, "2%"}, vitalis::PanelProcess{"P6", 7.0, "7%"},
    };
    const std::vector<std::optional<vitalis::PanelProcess>> rows = vitalis::GpuProcessRows(processes);
    CHECK_EQ(rows.size(), vitalis::kDefaultProcessRows);
    CHECK(rows.size() == 4 && rows[0] && rows[0]->name == "P4");
    CHECK(rows.size() == 4 && rows[1] && rows[1]->name == "P6");
    CHECK(rows.size() == 4 && rows[2] && rows[2]->name == "P2");
    CHECK(rows.size() == 4 && rows[3] && rows[3]->name == "P3");
}

// The GPU card has the rows of the setting: one row keeps the largest process, ten rows keep six processes and four empty
// rows, and the card height grows by one row pitch (22 DIP) per row.
TEST(gpu_process_rows_follow_the_setting)
{
    const std::vector<vitalis::PanelProcess> processes = {
        vitalis::PanelProcess{"P1", 1.0, "1%"}, vitalis::PanelProcess{"P2", 5.0, "5%"},
        vitalis::PanelProcess{"P3", 3.0, "3%"}, vitalis::PanelProcess{"P4", 9.0, "9%"},
        vitalis::PanelProcess{"P5", 2.0, "2%"}, vitalis::PanelProcess{"P6", 7.0, "7%"},
    };
    const std::vector<std::optional<vitalis::PanelProcess>> one = vitalis::GpuProcessRows(processes, 1);
    CHECK_EQ(one.size(), std::size_t{1});
    CHECK(one.size() == 1 && one[0] && one[0]->name == "P4");

    const std::vector<std::optional<vitalis::PanelProcess>> ten = vitalis::GpuProcessRows(processes, 10);
    CHECK_EQ(ten.size(), std::size_t{10});
    CHECK(ten.size() == 10 && ten[5] && ten[5]->name == "P1");
    CHECK(ten.size() == 10 && !ten[6].has_value());

    const vitalis::GpuProcessCardMetrics metrics{12.0f, 18.0f, 8.0f, 22.0f};
    const float four = vitalis::GpuProcessCardHeight(4, metrics);
    CHECK(vitalis::GpuProcessCardHeight(10, metrics) - four == 6.0f * 22.0f);
}
