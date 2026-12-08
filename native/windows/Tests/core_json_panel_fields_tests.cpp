// Parsing of the panel-detail fields added for the CPU cores card, the Memory hardware line and the Network process
// list and link (contracts.md, "vt_panel_details"): present, absent (an older core), the gap reading, the unavailable reason and
// the malformed values that must be refused.
#include "TestHarness.h"

#include "Platform/CoreJson.h"

#include <cstdint>
#include <optional>
#include <string>

namespace {

// A CPU panel while the cores are read: the model, the rings, the group means and the clock.
constexpr const char* kCpuPresent = R"json({
  "module": "cpu",
  "hero": {"value": 53, "text": "53%", "unit": 1, "state": 0},
  "subtitle": [{"key": "frequency", "text": "5,15 GHz"}],
  "numbers": [{"key": "user", "text": "16%"}, {"key": "system", "text": "37%"}],
  "processes": [],
  "model": "AMD Ryzen 7 9800X3D",
  "cores": [{"usage": 12.5, "class": "performance"}, {"usage": 88.0, "class": "efficiency"}],
  "core_groups": {"performance": 12.5, "efficiency": 88.0}
})json";

// The first reading after the panel opens: an empty list and no groups (contracts.md, "gap").
constexpr const char* kCpuGap = R"json({"module": "cpu", "hero": {"text": "53%"}, "cores": [], "core_groups": {}})json";

// A symmetric processor: the performance class only, so the efficiency mean is left out.
constexpr const char* kCpuSymmetric = R"json({"module": "cpu", "hero": {"text": "53%"},
  "cores": [{"usage": 40.0, "class": "performance"}], "core_groups": {"performance": 40.0}})json";

// The per-processor reading is unavailable: no rings and the reason code (contracts.md, "unavailable").
constexpr const char* kCpuUnavailable = R"json({"module": "cpu", "hero": {"text": "53%"}, "cores_reason": 2})json";

// The Memory panel with the installed hardware (contracts.md, "hardware").
constexpr const char* kMemPresent = R"json({
  "module": "mem",
  "hero": {"value": 50, "text": "50%", "unit": 1, "state": 0},
  "numbers": [{"key": "app", "text": "16 GiB"}],
  "hardware": {"modules": 4, "installed_bytes": 68719476736, "type": "DDR5", "speed_mts": 6000}
})json";

// The hardware without the optional members: no size, no type and no speed.
constexpr const char* kMemBare = R"json({"module": "mem", "hero": {"text": "50%"}, "hardware": {"modules": 2}})json";

// The SMBIOS table cannot be read: the reason code only.
constexpr const char* kMemUnavailable = R"json({"module": "mem", "hero": {"text": "50%"}, "hardware_reason": 2})json";

// The Network panel with its process list (contracts.md example row).
constexpr const char* kNetProcesses = R"json({
  "module": "net",
  "hero": {"value": 3145728.0, "text": "3 MiB/s", "unit": 3, "state": 0},
  "processes": [
    {"name": "Navegador", "value": 3145728.0, "text": "3 MiB/s", "down_text": "2 MiB/s", "up_text": "1 MiB/s"},
    {"name": "Sincronizador", "value": 1024.0, "text": "1 KiB/s", "down_text": "1 KiB/s", "up_text": "0 B/s"}
  ]
})json";

// The process list without elevation: the key is absent and the reason is needs_elevation (code 9).
constexpr const char* kNetNeedsElevation = R"json({"module": "net", "hero": {"text": "3 MiB/s"}, "processes_reason": 9})json";

// The Network panel on an ethernet link, with the speed the core formats.
constexpr const char* kNetEthernetLink = R"json({
  "module": "net",
  "hero": {"value": 1887436.8, "text": "1,8 MiB/s", "unit": 3, "state": 4},
  "link": {"kind": "ethernet", "speed_text": "1 Gbps"}})json";

// The Network panel on a Wi-Fi link: the standard, the band and the channel codes.
constexpr const char* kNetWifiLink = R"json({
  "module": "net",
  "hero": {"value": 1887436.8, "text": "1,8 MiB/s", "unit": 3, "state": 4},
  "link": {"kind": "wifi", "standard": "wifi6e", "band": "5", "channel": 36}})json";

}  // namespace

TEST(core_json_panel_fields_present_cpu_model_cores_and_groups)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kCpuPresent);
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK(data->cpuModel.has_value());
    CHECK_EQ(data->cpuModel.value_or(std::string()), std::string("AMD Ryzen 7 9800X3D"));
    CHECK_EQ(data->cores.size(), static_cast<std::size_t>(2));
    if (data->cores.size() == 2) {
        CHECK(data->cores[0].cls == vitalis::CoreClass::Performance);
        CHECK(data->cores[1].cls == vitalis::CoreClass::Efficiency);
        CHECK(data->cores[0].usage == 12.5);
        CHECK(data->cores[1].usage == 88.0);
    }
    CHECK(data->coreGroups.performance.has_value());
    CHECK(data->coreGroups.performance.value_or(-1.0) == 12.5);
    CHECK(data->coreGroups.efficiency.has_value());
    CHECK(data->coreGroups.efficiency.value_or(-1.0) == 88.0);
    CHECK(!data->coresReason.has_value());
    // The rest of the panel still parses: the subtitle and the numbers of the other fields.
    CHECK_EQ(data->subtitle.size(), static_cast<std::size_t>(1));
    CHECK_EQ(data->numbers.size(), static_cast<std::size_t>(2));
}

TEST(core_json_panel_fields_absent_keys_are_empty)
{
    // An older core sends none of the new keys: every new field is empty or absent, and the parse succeeds.
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(R"json({"module": "cpu", "hero": {"text": "1%"}})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK(!data->cpuModel.has_value());
    CHECK(data->cores.empty());
    CHECK(!data->coreGroups.performance.has_value());
    CHECK(!data->coreGroups.efficiency.has_value());
    CHECK(!data->coresReason.has_value());
    CHECK(!data->memoryHardware.has_value());
    CHECK(!data->hardwareReason.has_value());
    CHECK(data->netProcesses.empty());
    CHECK(!data->netProcessesReason.has_value());
}

TEST(core_json_panel_fields_gap_reading_has_no_rings_and_no_groups)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kCpuGap);
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK(data->cores.empty());
    CHECK(!data->coreGroups.performance.has_value());
    CHECK(!data->coreGroups.efficiency.has_value());
    // A gap is not an unavailable reading: no reason is sent.
    CHECK(!data->coresReason.has_value());
}

TEST(core_json_panel_fields_symmetric_processor_has_performance_only)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kCpuSymmetric);
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK_EQ(data->cores.size(), static_cast<std::size_t>(1));
    CHECK(data->coreGroups.performance.has_value());
    CHECK(!data->coreGroups.efficiency.has_value());
}

TEST(core_json_panel_fields_unavailable_cores_send_the_reason)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kCpuUnavailable);
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK(data->cores.empty());
    CHECK(!data->coreGroups.performance.has_value());
    CHECK(data->coresReason.has_value());
    CHECK_EQ(data->coresReason.value_or(0), 2);
}

TEST(core_json_panel_fields_refuses_malformed_cores)
{
    // A usage outside 0 to 100, an unknown class, a non-object group list and a reason outside 1 to 9 are refused.
    CHECK(!vitalis::ParsePanelDetails(R"json({"module": "cpu", "hero": {"text": "1"}, "cores": [{"usage": 101, "class": "performance"}]})json").has_value());
    CHECK(!vitalis::ParsePanelDetails(R"json({"module": "cpu", "hero": {"text": "1"}, "cores": [{"usage": 5, "class": "medium"}]})json").has_value());
    CHECK(!vitalis::ParsePanelDetails(R"json({"module": "cpu", "hero": {"text": "1"}, "cores": [{"class": "performance"}]})json").has_value());
    CHECK(!vitalis::ParsePanelDetails(R"json({"module": "cpu", "hero": {"text": "1"}, "core_groups": []})json").has_value());
    CHECK(!vitalis::ParsePanelDetails(R"json({"module": "cpu", "hero": {"text": "1"}, "cores_reason": 0})json").has_value());
    CHECK(!vitalis::ParsePanelDetails(R"json({"module": "cpu", "hero": {"text": "1"}, "cores_reason": 10})json").has_value());
}

TEST(core_json_panel_fields_reads_memory_hardware)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kMemPresent);
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK(data->memoryHardware.has_value());
    if (!data->memoryHardware) {
        return;
    }
    const vitalis::PanelMemoryHardware& hardware = *data->memoryHardware;
    CHECK_EQ(hardware.modules, 4);
    CHECK(hardware.installedBytes.has_value());
    CHECK(hardware.installedBytes.value_or(0) == 68719476736ull);
    CHECK_EQ(hardware.type, std::string("DDR5"));
    CHECK(hardware.speedMts.has_value());
    CHECK(hardware.speedMts.value_or(0) == 6000);
    CHECK(!data->hardwareReason.has_value());
}

TEST(core_json_panel_fields_memory_hardware_optional_members_are_left_out)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kMemBare);
    CHECK(data.has_value());
    if (!data || !data->memoryHardware) {
        CHECK(data.has_value() && data->memoryHardware.has_value());
        return;
    }
    CHECK_EQ(data->memoryHardware->modules, 2);
    CHECK(!data->memoryHardware->installedBytes.has_value());
    CHECK(data->memoryHardware->type.empty());
    CHECK(!data->memoryHardware->speedMts.has_value());
}

TEST(core_json_panel_fields_memory_hardware_unavailable_sends_the_reason)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kMemUnavailable);
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK(!data->memoryHardware.has_value());
    CHECK(data->hardwareReason.has_value());
    CHECK_EQ(data->hardwareReason.value_or(0), 2);
}

TEST(core_json_panel_fields_refuses_malformed_memory_hardware)
{
    CHECK(!vitalis::ParsePanelDetails(R"json({"module": "mem", "hero": {"text": "1"}, "hardware": []})json").has_value());
    CHECK(!vitalis::ParsePanelDetails(R"json({"module": "mem", "hero": {"text": "1"}, "hardware": {"modules": 1, "installed_bytes": 1.5}})json").has_value());
    CHECK(!vitalis::ParsePanelDetails(R"json({"module": "mem", "hero": {"text": "1"}, "hardware": {"modules": 1, "type": 5}})json").has_value());
    CHECK(!vitalis::ParsePanelDetails(R"json({"module": "mem", "hero": {"text": "1"}, "hardware": {"modules": 1, "speed_mts": "6000"}})json").has_value());
}

TEST(core_json_panel_fields_reads_network_processes_with_both_directions)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kNetProcesses);
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK_EQ(static_cast<int>(data->hero.unit), 3);  // BytesPerS, the unit of the network hero
    CHECK_EQ(data->netProcesses.size(), static_cast<std::size_t>(2));
    if (data->netProcesses.size() == 2) {
        const vitalis::PanelNetProcess& first = data->netProcesses[0];
        CHECK_EQ(first.name, std::string("Navegador"));
        CHECK(first.valueBytesPerS == 3145728.0);
        CHECK_EQ(first.text, std::string("3 MiB/s"));
        CHECK_EQ(first.downText, std::string("2 MiB/s"));
        CHECK_EQ(first.upText, std::string("1 MiB/s"));
        CHECK_EQ(data->netProcesses[1].upText, std::string("0 B/s"));
    }
    // The generic process rows of the panel keep their own shape.
    CHECK_EQ(data->processes.size(), static_cast<std::size_t>(2));
    CHECK(!data->netProcessesReason.has_value());
}

TEST(core_json_panel_fields_network_needs_elevation_hides_the_list)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kNetNeedsElevation);
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK(data->netProcesses.empty());
    CHECK(data->processes.empty());
    CHECK(data->netProcessesReason.has_value());
    CHECK_EQ(data->netProcessesReason.value_or(0), 9);
}

TEST(core_json_panel_fields_only_the_network_panel_fills_net_processes)
{
    // The same process rows under the CPU panel are rows of the generic list, not of the network list.
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(R"json({"module": "cpu", "hero": {"text": "1"},
      "processes": [{"name": "Navegador", "value": 17.7, "text": "17,7%", "down_text": "x", "up_text": "y"}]})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK_EQ(data->processes.size(), static_cast<std::size_t>(1));
    CHECK(data->netProcesses.empty());
}

TEST(core_json_panel_fields_refuses_malformed_network_processes)
{
    CHECK(!vitalis::ParsePanelDetails(R"json({"module": "net", "hero": {"text": "1"}, "processes": [{"name": "x"}]})json").has_value());
    CHECK(!vitalis::ParsePanelDetails(R"json({"module": "net", "hero": {"text": "1"}, "processes_reason": 0})json").has_value());
}

TEST(core_json_panel_fields_present_ethernet_link)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kNetEthernetLink);
    CHECK(data.has_value());
    if (!data || !data->link) {
        CHECK(data.has_value() && data->link.has_value());
        return;
    }
    CHECK_EQ(data->link->kind, std::string("ethernet"));
    CHECK_EQ(data->link->speedText, std::string("1 Gbps"));
    CHECK(data->link->standard.empty());
    CHECK(data->link->band.empty());
    CHECK(!data->link->channel.has_value());
}

TEST(core_json_panel_fields_present_wifi_link)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kNetWifiLink);
    CHECK(data.has_value());
    if (!data || !data->link) {
        CHECK(data.has_value() && data->link.has_value());
        return;
    }
    CHECK_EQ(data->link->kind, std::string("wifi"));
    CHECK_EQ(data->link->standard, std::string("wifi6e"));
    CHECK_EQ(data->link->band, std::string("5"));
    CHECK(data->link->channel.has_value());
    CHECK_EQ(data->link->channel.value_or(0u), 36u);
    CHECK(data->link->speedText.empty());
}

TEST(core_json_panel_fields_absent_link_is_empty)
{
    // The Network panel without link information (no "link" key): the panel still parses and has no link.
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(kNetProcesses);
    CHECK(data.has_value());
    if (data) {
        CHECK(!data->link.has_value());
    }
}

TEST(core_json_panel_fields_malformed_link_is_left_out_and_the_panel_parses)
{
    // A link without a kind, and a link that is not an object: the panel parses and has no link.
    const std::optional<vitalis::PanelData> noKind = vitalis::ParsePanelDetails(
        R"json({"module": "net", "hero": {"text": "1"}, "link": {"speed_text": "1 Gbps"}})json");
    CHECK(noKind.has_value());
    if (noKind) {
        CHECK(!noKind->link.has_value());
    }
    const std::optional<vitalis::PanelData> notObject = vitalis::ParsePanelDetails(
        R"json({"module": "net", "hero": {"text": "1"}, "link": "wifi"})json");
    CHECK(notObject.has_value());
    if (notObject) {
        CHECK(!notObject->link.has_value());
    }
    // A channel that is not a number, or is outside 1 to 233, is left out; the rest of the link stays.
    const std::optional<vitalis::PanelData> badChannel = vitalis::ParsePanelDetails(
        R"json({"module": "net", "hero": {"text": "1"}, "link": {"kind": "wifi", "band": "5", "channel": "36"}})json");
    CHECK(badChannel.has_value() && badChannel->link.has_value());
    if (badChannel && badChannel->link) {
        CHECK(!badChannel->link->channel.has_value());
        CHECK_EQ(badChannel->link->band, std::string("5"));
    }
    const std::optional<vitalis::PanelData> zeroChannel = vitalis::ParsePanelDetails(
        R"json({"module": "net", "hero": {"text": "1"}, "link": {"kind": "wifi", "channel": 0}})json");
    CHECK(zeroChannel.has_value() && zeroChannel->link.has_value());
    if (zeroChannel && zeroChannel->link) {
        CHECK(!zeroChannel->link->channel.has_value());
    }
}

// The label of an entry is the raw source name a numbers entry carries (a temperature zone's sensor): it is read as it is.
TEST(core_json_panel_fields_reads_the_entry_label)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "cpu", "hero": {"text": "53%"}, "numbers": [{"key": "temperature", "text": "53", "label": "k10temp Tctl"}]})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK_EQ(data->numbers.size(), static_cast<std::size_t>(1));
    if (data->numbers.size() != 1) {
        return;
    }
    CHECK_EQ(data->numbers[0].label, std::string("k10temp Tctl"));
    CHECK_EQ(data->numbers[0].text, std::string("53"));
}

// An entry without a label keeps an empty label, and the entry stays in the list.
TEST(core_json_panel_fields_entry_label_is_empty_when_absent)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "cpu", "hero": {"text": "53%"}, "numbers": [{"key": "temperature", "text": "53"}]})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK_EQ(data->numbers.size(), static_cast<std::size_t>(1));
    if (data->numbers.size() != 1) {
        return;
    }
    CHECK(data->numbers[0].label.empty());
    CHECK_EQ(data->numbers[0].text, std::string("53"));
}

// A label that is not a string is left empty; it neither refuses the entry nor the panel.
TEST(core_json_panel_fields_entry_label_of_another_type_is_left_empty)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "cpu", "hero": {"text": "53%"}, "numbers": [{"key": "temperature", "text": "53", "label": 5}]})json");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK_EQ(data->numbers.size(), static_cast<std::size_t>(1));
    if (data->numbers.size() != 1) {
        return;
    }
    CHECK(data->numbers[0].label.empty());
    CHECK_EQ(data->numbers[0].text, std::string("53"));
}

TEST(core_json_panel_fields_only_the_network_panel_reads_the_link)
{
    const std::optional<vitalis::PanelData> data = vitalis::ParsePanelDetails(
        R"json({"module": "cpu", "hero": {"text": "1"}, "link": {"kind": "ethernet", "speed_text": "1 Gbps"}})json");
    CHECK(data.has_value());
    if (data) {
        CHECK(!data->link.has_value());
    }
}
