// CoreJson tests: the JSON examples of contracts.md parse to the expected values, and malformed,
// incomplete or out-of-range input is rejected without throwing (FR-010, FR-025, contracts.md "C ABI").
#include "TestHarness.h"

#include "Platform/CoreJson.h"

#include <cstdint>
#include <optional>
#include <string>

namespace {

// The vt_layout example of contracts.md.
constexpr const char* kLayoutExample = R"json({"layout_revision": 7, "slots": [
  {"slot": 0, "indicator": "cpu", "label": "CPU", "style": "number", "module": "cpu", "alert_color": true},
  {"slot": 1, "indicator": "gpu", "label": "GPU", "style": "number", "module": "gpu", "gpu_slot": 1, "alert_color": true}
]})json";

// The capabilities.json example of contracts.md. The ellipsis of the volume id is written as a
// JSON escape so that this source file stays ASCII.
constexpr const char* kCapabilitiesExample = R"json({
  "schema": 1,
  "written_at_ms": 1796475900000,
  "modules": {
    "cpu": {"available": true},
    "tmp": {"available": false, "reason": "no_sensor"},
    "bat": {"available": false, "reason": "no_hardware"}
  },
  "gpus": [
    {"slot": 0, "name": "AMD Radeon(TM) Graphics", "kind": "integrated", "fields": ["usage", "vram", "temp"]},
    {"slot": 1, "name": "NVIDIA GeForce RTX 4080 SUPER", "kind": "discrete", "fields": ["usage", "vram", "temp", "clock", "power", "fan"]}
  ],
  "volumes": [
    {"id": "\\\\?\\Volume{0b1c\u2026}\\", "mount": "C:\\", "name": "Windows", "system": true, "total_bytes": 2000381014016}
  ],
  "fps": {"available": false, "reason": "needs_perf_log_users"}
})json";

// The typed error of contracts.md.
constexpr const char* kValidationExample = R"json({"field": "indicators[2].warn", "code": "out_of_range", "min": 0, "max": 100})json";

}  // namespace

TEST(core_json_parses_layout_example)
{
    const std::optional<vitalis::Layout> layout = vitalis::ParseLayout(kLayoutExample);
    CHECK(layout.has_value());
    if (!layout) {
        return;
    }
    CHECK_EQ(layout->revision, std::uint32_t{7});
    CHECK_EQ(layout->slots.size(), std::size_t{2});
    if (layout->slots.size() != 2) {
        return;
    }

    const vitalis::LayoutSlot& cpu = layout->slots[0];
    CHECK_EQ(cpu.slot, std::uint16_t{0});
    CHECK(cpu.indicator == "cpu");
    CHECK(cpu.label == "CPU");
    CHECK(cpu.style == "number");
    CHECK(cpu.module == "cpu");
    CHECK(!cpu.gpuSlot.has_value());
    CHECK(cpu.alertColor);

    const vitalis::LayoutSlot& gpu = layout->slots[1];
    CHECK_EQ(gpu.slot, std::uint16_t{1});
    CHECK(gpu.indicator == "gpu");
    CHECK(gpu.module == "gpu");
    CHECK(gpu.gpuSlot.has_value());
    CHECK_EQ(gpu.gpuSlot.value_or(std::uint8_t{255}), std::uint8_t{1});
}

TEST(core_json_layout_reads_alert_color_false)
{
    const std::optional<vitalis::Layout> layout = vitalis::ParseLayout(
        R"json({"layout_revision": 1, "slots": [{"slot": 0, "indicator": "mem", "label": "MEM", "style": "bar", "module": "mem", "alert_color": false}]})json");
    CHECK(layout.has_value());
    if (!layout) {
        return;
    }
    CHECK_EQ(layout->slots.size(), std::size_t{1});
    if (layout->slots.size() != 1) {
        return;
    }
    CHECK(!layout->slots[0].alertColor);
}

TEST(core_json_layout_defaults_alert_color_to_true)
{
    const std::optional<vitalis::Layout> layout = vitalis::ParseLayout(
        R"json({"layout_revision": 1, "slots": [{"slot": 4, "indicator": "disk:0", "label": "SSD", "style": "columns", "module": "disk"}]})json");
    CHECK(layout.has_value());
    if (!layout) {
        return;
    }
    CHECK_EQ(layout->slots.size(), std::size_t{1});
    if (layout->slots.size() != 1) {
        return;
    }
    CHECK(layout->slots[0].alertColor);
    CHECK_EQ(layout->slots[0].slot, std::uint16_t{4});
    CHECK(!layout->slots[0].gpuSlot.has_value());
}

// disk_id is read as a string on a disk slot; a slot without it has an empty diskId, and a disk_id that is not a
// string refuses the layout, as a gpu_slot that is not a number does.
TEST(core_json_layout_reads_disk_id_of_a_disk_slot)
{
    const std::optional<vitalis::Layout> layout = vitalis::ParseLayout(
        R"json({"layout_revision": 1, "slots": [{"slot": 0, "indicator": "cpu", "label": "CPU", "style": "number", "module": "cpu"}, {"slot": 1, "indicator": "disk:0", "label": "SSD", "style": "bar", "module": "disk", "disk_id": "vol-c"}]})json");
    CHECK(layout.has_value());
    if (!layout) {
        return;
    }
    CHECK_EQ(layout->slots.size(), std::size_t{2});
    if (layout->slots.size() != 2) {
        return;
    }
    CHECK(layout->slots[0].diskId.empty());
    CHECK(layout->slots[1].diskId == "vol-c");

    CHECK(!vitalis::ParseLayout(R"json({"layout_revision": 1, "slots": [{"slot": 0, "indicator": "disk:0", "label": "SSD", "style": "bar", "module": "disk", "disk_id": 3}]})json").has_value());
}

// A disk slot without disk_id: the member is optional, so the layout parses and diskId is empty.
TEST(core_json_layout_disk_slot_without_disk_id_is_empty)
{
    const std::optional<vitalis::Layout> layout = vitalis::ParseLayout(
        R"json({"layout_revision": 1, "slots": [{"slot": 2, "indicator": "disk:1", "label": "D", "style": "bar", "module": "disk"}]})json");
    CHECK(layout.has_value());
    if (!layout) {
        return;
    }
    CHECK_EQ(layout->slots.size(), std::size_t{1});
    if (layout->slots.size() != 1) {
        return;
    }
    CHECK(layout->slots[0].module == "disk");
    CHECK(layout->slots[0].diskId.empty());
}

// A null disk_id: the parser reads a null member as absent (Member), so the layout parses and diskId is empty. Only a
// disk_id that is present and not text refuses the layout.
TEST(core_json_layout_null_disk_id_is_read_as_absent)
{
    const std::optional<vitalis::Layout> layout = vitalis::ParseLayout(
        R"json({"layout_revision": 1, "slots": [{"slot": 2, "indicator": "disk:1", "label": "D", "style": "bar", "module": "disk", "disk_id": null}]})json");
    CHECK(layout.has_value());
    if (!layout) {
        return;
    }
    CHECK_EQ(layout->slots.size(), std::size_t{1});
    if (layout->slots.size() != 1) {
        return;
    }
    CHECK(layout->slots[0].diskId.empty());
}

// An empty disk_id is text, so it is read and gives an empty diskId.
TEST(core_json_layout_empty_disk_id_is_empty)
{
    const std::optional<vitalis::Layout> layout = vitalis::ParseLayout(
        R"json({"layout_revision": 1, "slots": [{"slot": 2, "indicator": "disk:1", "label": "D", "style": "bar", "module": "disk", "disk_id": ""}]})json");
    CHECK(layout.has_value());
    if (!layout) {
        return;
    }
    CHECK_EQ(layout->slots.size(), std::size_t{1});
    if (layout->slots.size() != 1) {
        return;
    }
    CHECK(layout->slots[0].diskId.empty());
}

TEST(core_json_layout_ignores_unknown_fields)
{
    const std::optional<vitalis::Layout> layout = vitalis::ParseLayout(
        R"json({"layout_revision": 2, "future": {"x": [1, 2]}, "slots": [{"slot": 0, "indicator": "cpu", "label": "CPU", "style": "number", "module": "cpu", "shiny": true}]})json");
    CHECK(layout.has_value());
    if (layout) {
        CHECK_EQ(layout->revision, std::uint32_t{2});
        CHECK_EQ(layout->slots.size(), std::size_t{1});
    }
}

TEST(core_json_layout_accepts_an_empty_layout)
{
    const std::optional<vitalis::Layout> layout = vitalis::ParseLayout(R"json({"layout_revision": 3, "slots": []})json");
    CHECK(layout.has_value());
    if (layout) {
        CHECK_EQ(layout->revision, std::uint32_t{3});
        CHECK(layout->slots.empty());
    }
}

TEST(core_json_layout_rejects_invalid_members)
{
    // Missing revision.
    CHECK(!vitalis::ParseLayout(R"json({"slots": []})json").has_value());
    // Missing indicator.
    CHECK(!vitalis::ParseLayout(R"json({"layout_revision": 1, "slots": [{"slot": 0, "label": "CPU", "style": "number", "module": "cpu"}]})json").has_value());
    // gpu_slot outside 0 to 3.
    CHECK(!vitalis::ParseLayout(R"json({"layout_revision": 1, "slots": [{"slot": 0, "indicator": "gpu", "label": "GPU", "style": "number", "module": "gpu", "gpu_slot": 4}]})json").has_value());
    // slot outside 0 to 65535.
    CHECK(!vitalis::ParseLayout(R"json({"layout_revision": 1, "slots": [{"slot": 70000, "indicator": "cpu", "label": "CPU", "style": "number", "module": "cpu"}]})json").has_value());
    // A string where a number belongs.
    CHECK(!vitalis::ParseLayout(R"json({"layout_revision": 1, "slots": [{"slot": "0", "indicator": "cpu", "label": "CPU", "style": "number", "module": "cpu"}]})json").has_value());
    // alert_color that is not a boolean.
    CHECK(!vitalis::ParseLayout(R"json({"layout_revision": 1, "slots": [{"slot": 0, "indicator": "cpu", "label": "CPU", "style": "number", "module": "cpu", "alert_color": "yes"}]})json").has_value());
    // A fraction where an integer belongs.
    CHECK(!vitalis::ParseLayout(R"json({"layout_revision": 1.5, "slots": []})json").has_value());
}

TEST(core_json_rejects_malformed_text_without_throwing)
{
    const char* const malformed[] = {"", "{", "[]", "null", "42", "{\"layout_revision\": }", "not json"};
    for (const char* text : malformed) {
        CHECK(!vitalis::ParseLayout(text).has_value());
        CHECK(!vitalis::ParseCapabilities(text).has_value());
        CHECK(!vitalis::ParseValidationError(text).has_value());
    }
}

TEST(core_json_parses_capabilities_example)
{
    const std::optional<vitalis::Capabilities> caps = vitalis::ParseCapabilities(kCapabilitiesExample);
    CHECK(caps.has_value());
    if (!caps) {
        return;
    }
    CHECK_EQ(caps->schema, std::uint32_t{1});
    CHECK_EQ(caps->writtenAtMs, std::int64_t{1796475900000});

    CHECK_EQ(caps->modules.size(), std::size_t{3});
    const auto cpu = caps->modules.find("cpu");
    CHECK(cpu != caps->modules.end());
    if (cpu != caps->modules.end()) {
        CHECK(cpu->second.available);
        CHECK(cpu->second.reason.empty());
    }
    const auto tmp = caps->modules.find("tmp");
    CHECK(tmp != caps->modules.end());
    if (tmp != caps->modules.end()) {
        CHECK(!tmp->second.available);
        CHECK(tmp->second.reason == "no_sensor");
    }
    // A capabilities file written before the 'bat' indicator was removed still lists it: the parser keeps the
    // entry, and the shells create nothing for it.
    const auto bat = caps->modules.find("bat");
    CHECK(bat != caps->modules.end());
    if (bat != caps->modules.end()) {
        CHECK(bat->second.reason == "no_hardware");
    }

    CHECK_EQ(caps->gpus.size(), std::size_t{2});
    if (caps->gpus.size() == 2) {
        CHECK_EQ(caps->gpus[0].slot, std::uint8_t{0});
        CHECK(caps->gpus[0].name == "AMD Radeon(TM) Graphics");
        CHECK(caps->gpus[0].kind == "integrated");
        CHECK_EQ(caps->gpus[0].fields.size(), std::size_t{3});
        CHECK_EQ(caps->gpus[1].slot, std::uint8_t{1});
        CHECK(caps->gpus[1].kind == "discrete");
        CHECK_EQ(caps->gpus[1].fields.size(), std::size_t{6});
    }

    CHECK_EQ(caps->volumes.size(), std::size_t{1});
    if (caps->volumes.size() == 1) {
        // The id is \\?\Volume{0b1c…}\ with the ellipsis as UTF-8.
        CHECK(caps->volumes[0].id == "\\\\?\\Volume{0b1c\xE2\x80\xA6}\\");
        CHECK(caps->volumes[0].mount == "C:\\");
        CHECK(caps->volumes[0].name == "Windows");
        CHECK(caps->volumes[0].system);
        CHECK_EQ(caps->volumes[0].totalBytes, std::uint64_t{2000381014016ULL});
    }

    CHECK(!caps->fps.available);
    CHECK(caps->fps.reason == "needs_perf_log_users");
}

TEST(core_json_capabilities_ignores_unknown_fields)
{
    const std::optional<vitalis::Capabilities> caps = vitalis::ParseCapabilities(
        R"json({"schema": 1, "written_at_ms": 5, "modules": {}, "gpus": [], "volumes": [], "fps": {"available": true}, "extra": 1})json");
    CHECK(caps.has_value());
    if (caps) {
        CHECK(caps->modules.empty());
        CHECK(caps->fps.available);
    }
}

TEST(core_json_capabilities_rejects_other_schemas_and_missing_sections)
{
    // Schema 2 belongs to a later contract version.
    CHECK(!vitalis::ParseCapabilities(R"json({"schema": 2, "written_at_ms": 5, "modules": {}, "gpus": [], "volumes": [], "fps": {"available": false}})json").has_value());
    // No volumes section.
    CHECK(!vitalis::ParseCapabilities(R"json({"schema": 1, "written_at_ms": 5, "modules": {}, "gpus": [], "fps": {"available": false}})json").has_value());
    // A module without its available flag.
    CHECK(!vitalis::ParseCapabilities(R"json({"schema": 1, "written_at_ms": 5, "modules": {"cpu": {}}, "gpus": [], "volumes": [], "fps": {"available": false}})json").has_value());
}

TEST(core_json_parses_validation_error_example)
{
    const std::optional<vitalis::ValidationError> error = vitalis::ParseValidationError(kValidationExample);
    CHECK(error.has_value());
    if (!error) {
        return;
    }
    CHECK(error->field == "indicators[2].warn");
    CHECK(error->code == "out_of_range");
    CHECK(error->min.has_value());
    CHECK(error->max.has_value());
    CHECK_EQ(error->min.value_or(-1.0), 0.0);
    CHECK_EQ(error->max.value_or(-1.0), 100.0);
}

// The CPU example of contracts.md, "vt_panel_details".
TEST(core_json_parses_panel_details_example)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "cpu", "hero": {"value": 53, "unit": 1, "text": "53%", "state": 0},
 "subtitle": [{"key": "frequency", "text": "3,82 GHz"}, {"key": "temperature", "text": "79°"}],
 "numbers": [{"key": "user", "text": "16%"}, {"key": "system", "text": "37%"}],
 "processes": [{"name": "Navegador", "value": 17.7, "text": "17,7%"}]})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK(data->module == "cpu");
    CHECK(data->hero.value.has_value());
    CHECK_EQ(data->hero.value.value_or(-1.0), 53.0);
    CHECK_EQ(static_cast<int>(data->hero.unit), 1);
    CHECK(data->hero.text == "53%");
    CHECK_EQ(data->subtitle.size(), std::size_t{2});
    CHECK_EQ(data->numbers.size(), std::size_t{2});
    CHECK(data->numbers.size() == 2 && data->numbers[1].key == "system");
    CHECK_EQ(data->processes.size(), std::size_t{1});
    CHECK(data->processes.size() == 1 && data->processes[0].text == "17,7%");
}

TEST(core_json_panel_details_hero_value_may_be_null)
{
    const std::optional<vitalis::PanelData> data =
        vitalis::ParsePanelDetails(R"json({"module": "gpu", "hero": {"value": null, "text": "—"}})json");
    CHECK(data.has_value());
    if (data) {
        CHECK(!data->hero.value.has_value());
        CHECK(data->subtitle.empty());
        CHECK(data->processes.empty());
    }
}

TEST(core_json_panel_details_reads_codes_and_reasons)
{
    // A subtitle entry may carry a code instead of text: the shell maps the code to words. The hero keeps the
    // reason code of an unavailable module.
    const std::optional<vitalis::PanelData> coded = vitalis::ParsePanelDetails(
        R"json({"module": "net", "hero": {"value": 18, "unit": 3, "text": "18 B/s", "state": 1},
 "subtitle": [{"key": "connection", "code": "wifi"}],
 "numbers": [{"key": "latency", "text": "12 ms"}], "processes": []})json");
    CHECK(coded.has_value());
    if (coded) {
        CHECK_EQ(coded->subtitle.size(), std::size_t{1});
        CHECK(coded->subtitle.size() == 1 && coded->subtitle[0].key == "connection");
        CHECK(coded->subtitle.size() == 1 && coded->subtitle[0].code == "wifi");
        CHECK(coded->subtitle.size() == 1 && coded->subtitle[0].text.empty());
        CHECK(coded->numbers.size() == 1 && coded->numbers[0].text == "12 ms");
        CHECK(coded->numbers.size() == 1 && coded->numbers[0].code.empty());
        CHECK_EQ(static_cast<int>(coded->hero.reason), 0);
    }

    const std::optional<vitalis::PanelData> unavailable = vitalis::ParsePanelDetails(
        R"json({"module": "tmp", "hero": {"value": null, "text": "—", "state": 3, "reason": 2}})json");
    CHECK(unavailable.has_value());
    if (unavailable) {
        CHECK_EQ(static_cast<int>(unavailable->hero.state), 3);
        CHECK_EQ(static_cast<int>(unavailable->hero.reason), 2);
    }
}

TEST(core_json_panel_details_rejects_missing_or_mistyped_members)
{
    CHECK(!vitalis::ParsePanelDetails(R"json({"hero": {"text": "1"}})json").has_value());
    CHECK(!vitalis::ParsePanelDetails(R"json({"module": "cpu"})json").has_value());
    CHECK(!vitalis::ParsePanelDetails(R"json({"module": "cpu", "hero": {"value": 1}})json").has_value());
    CHECK(!vitalis::ParsePanelDetails(R"json({"module": "cpu", "hero": {"text": "1"}, "numbers": [{"key": "user"}]})json").has_value());
    CHECK(!vitalis::ParsePanelDetails(R"json({"module": "cpu", "hero": {"text": "1"}, "processes": {}})json").has_value());
    CHECK(!vitalis::ParsePanelDetails("{not json").has_value());
}

// A disk reason is the integer code of vitalis_sensors::Reason. A disconnected disk sends 5; the healthy disk beside it
// is kept, and so is the disconnected one.
TEST(core_json_panel_disk_numeric_reason_is_kept_beside_a_healthy_disk)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "disk", "hero": {"text": "40%"},
 "disks": [
   {"id": "", "label": "SSD", "used_pct": 40, "state": 0, "free_text": "60 GiB"},
   {"id": "vol-d", "label": "D", "used_pct": null, "state": 3, "reason": 5}
 ]})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK_EQ(data->disks.size(), std::size_t{2});
    if (data->disks.size() != 2) {
        return;
    }
    CHECK(data->disks[0].label == "SSD");
    CHECK_EQ(static_cast<int>(data->disks[0].reason), 0);
    CHECK(data->disks[1].id == "vol-d");
    CHECK_EQ(static_cast<int>(data->disks[1].reason), 5);
}

// A disk reason outside 1 to 9 is left out: the disk stays in the list with no reason and its free text, and the
// other disks are kept.
TEST(core_json_panel_disk_reason_out_of_range_keeps_the_disk)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "disk", "hero": {"text": "40%"},
 "disks": [
   {"id": "", "label": "SSD", "used_pct": 40, "state": 0, "free_text": "60 GiB"},
   {"id": "vol-e", "label": "E", "used_pct": null, "state": 3, "reason": 42}
 ]})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK_EQ(data->disks.size(), std::size_t{2});
    if (data->disks.size() != 2) {
        return;
    }
    CHECK(data->disks[0].freeText == "60 GiB");
    CHECK(data->disks[1].id == "vol-e");
    CHECK_EQ(static_cast<int>(data->disks[1].reason), 0);
}

// The module and the hero text are required: a number in their place gives nullopt. The hero reason is optional and
// read leniently (CoreJson.h): a string in its place keeps the default and the panel still parses.
TEST(core_json_panel_details_refuses_a_mistyped_required_member)
{
    CHECK(!vitalis::ParsePanelDetails(R"json({"module": 5, "hero": {"text": "1"}})json").has_value());
    CHECK(!vitalis::ParsePanelDetails(R"json({"module": "gpu", "hero": {"text": 1}})json").has_value());

    const std::optional<vitalis::PanelData> lenient =
        vitalis::ParsePanelDetails(R"json({"module": "gpu", "hero": {"text": "1", "reason": "no_hardware"}})json");
    CHECK(lenient.has_value());
    if (lenient) {
        CHECK_EQ(static_cast<int>(lenient->hero.reason), 0);
    }
}

TEST(core_json_validation_error_bounds_are_optional)
{
    const std::optional<vitalis::ValidationError> error =
        vitalis::ParseValidationError(R"json({"field": "latency.target", "code": "invalid_value", "extra": true})json");
    CHECK(error.has_value());
    if (error) {
        CHECK(error->code == "invalid_value");
        CHECK(!error->min.has_value());
        CHECK(!error->max.has_value());
    }
}

TEST(core_json_validation_error_requires_field_and_code)
{
    CHECK(!vitalis::ParseValidationError(R"json({"code": "out_of_range"})json").has_value());
    CHECK(!vitalis::ParseValidationError(R"json({"field": "indicators[0].crit"})json").has_value());
    CHECK(!vitalis::ParseValidationError(R"json({"field": "x", "code": "out_of_range", "min": "0"})json").has_value());
}
