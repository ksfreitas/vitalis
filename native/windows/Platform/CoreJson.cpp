#include "CoreJson.h"

#include <windows.h>

#include <winrt/base.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace vitalis {
namespace {

namespace json = winrt::Windows::Data::Json;

// Starts a multithreaded apartment on this thread unless the thread already has one. An
// RPC_E_CHANGED_MODE answer means the caller's apartment is in place, which parsing accepts. Any
// other failure leaves the thread unmarked, so the next call tries again.
bool EnsureApartment()
{
    thread_local bool ready = false;
    if (ready) {
        return true;
    }
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
    } catch (const winrt::hresult_error& error) {
        if (error.code() != static_cast<winrt::hresult>(RPC_E_CHANGED_MODE)) {
            return false;
        }
    }
    ready = true;
    return true;
}

// Parses text into a JSON object. Nullopt for malformed text or for a root that is not an object.
std::optional<json::JsonObject> ParseObject(std::string_view text)
{
    json::JsonObject object{nullptr};
    if (!json::JsonObject::TryParse(winrt::to_hstring(text), object)) {
        return std::nullopt;
    }
    return object;
}

// The named member, or nullopt when it is absent or null.
std::optional<json::IJsonValue> Member(const json::JsonObject& object, const wchar_t* name)
{
    if (!object.HasKey(name)) {
        return std::nullopt;
    }
    const json::IJsonValue value = object.GetNamedValue(name);
    if (!value || value.ValueType() == json::JsonValueType::Null) {
        return std::nullopt;
    }
    return value;
}

// A string member. Nullopt when it is absent or is not a string.
std::optional<std::string> StringMember(const json::JsonObject& object, const wchar_t* name)
{
    const std::optional<json::IJsonValue> value = Member(object, name);
    if (!value || value->ValueType() != json::JsonValueType::String) {
        return std::nullopt;
    }
    return winrt::to_string(value->GetString());
}

// A boolean member. Nullopt when it is absent or is not a boolean.
std::optional<bool> BoolMember(const json::JsonObject& object, const wchar_t* name)
{
    const std::optional<json::IJsonValue> value = Member(object, name);
    if (!value || value->ValueType() != json::JsonValueType::Boolean) {
        return std::nullopt;
    }
    return value->GetBoolean();
}

// An integral number inside [min, max]. Nullopt for absent members, other types, fractions and
// out-of-range values.
std::optional<std::int64_t> IntegerMember(const json::JsonObject& object, const wchar_t* name, std::int64_t min,
                                          std::int64_t max)
{
    const std::optional<json::IJsonValue> value = Member(object, name);
    if (!value || value->ValueType() != json::JsonValueType::Number) {
        return std::nullopt;
    }
    const double number = value->GetNumber();
    if (!std::isfinite(number) || std::floor(number) != number) {
        return std::nullopt;
    }
    if (number < static_cast<double>(min) || number > static_cast<double>(max)) {
        return std::nullopt;
    }
    return static_cast<std::int64_t>(number);
}

// An array member. Nullopt when it is absent or is not an array.
std::optional<json::JsonArray> ArrayMember(const json::JsonObject& object, const wchar_t* name)
{
    const std::optional<json::IJsonValue> value = Member(object, name);
    if (!value || value->ValueType() != json::JsonValueType::Array) {
        return std::nullopt;
    }
    return value->GetArray();
}

// An object member. Nullopt when it is absent or is not an object.
std::optional<json::JsonObject> ObjectMember(const json::JsonObject& object, const wchar_t* name)
{
    const std::optional<json::IJsonValue> value = Member(object, name);
    if (!value || value->ValueType() != json::JsonValueType::Object) {
        return std::nullopt;
    }
    return value->GetObject();
}

// Reads an optional number into out. Returns false only when the member is present and is not a number.
bool ReadOptionalNumber(const json::JsonObject& object, const wchar_t* name, std::optional<double>& out)
{
    const std::optional<json::IJsonValue> value = Member(object, name);
    if (!value) {
        return true;
    }
    if (value->ValueType() != json::JsonValueType::Number) {
        return false;
    }
    out = value->GetNumber();
    return true;
}

// Reads an optional string into out. Absent and null keep the default; a value of another type gives false.
bool ReadOptionalString(const json::JsonObject& object, const wchar_t* name, std::string& out)
{
    if (!Member(object, name).has_value()) {
        return true;
    }
    const std::optional<std::string> text = StringMember(object, name);
    if (!text) {
        return false;
    }
    out = *text;
    return true;
}

// One layout slot. gpu_slot, disk_id and alert_color are optional; every other member is required.
std::optional<LayoutSlot> ParseLayoutSlot(const json::JsonObject& object)
{
    const std::optional<std::int64_t> slotNumber = IntegerMember(object, L"slot", 0, 65535);
    const std::optional<std::string> indicator = StringMember(object, L"indicator");
    const std::optional<std::string> label = StringMember(object, L"label");
    const std::optional<std::string> style = StringMember(object, L"style");
    const std::optional<std::string> module = StringMember(object, L"module");
    if (!slotNumber || !indicator || !label || !style || !module) {
        return std::nullopt;
    }

    LayoutSlot slot;
    slot.slot = static_cast<std::uint16_t>(*slotNumber);
    slot.indicator = *indicator;
    slot.label = *label;
    slot.style = *style;
    slot.module = *module;

    if (Member(object, L"gpu_slot").has_value()) {
        const std::optional<std::int64_t> gpu = IntegerMember(object, L"gpu_slot", 0, 3);
        if (!gpu) {
            return std::nullopt;
        }
        slot.gpuSlot = static_cast<std::uint8_t>(*gpu);
    }
    if (Member(object, L"disk_id").has_value()) {
        const std::optional<std::string> diskId = StringMember(object, L"disk_id");
        if (!diskId) {
            return std::nullopt;
        }
        slot.diskId = *diskId;
    }
    if (Member(object, L"alert_color").has_value()) {
        const std::optional<bool> alert = BoolMember(object, L"alert_color");
        if (!alert) {
            return std::nullopt;
        }
        slot.alertColor = *alert;
    }
    return slot;
}

// {"available": bool, "reason": string}. The reason is optional and kept empty when absent.
std::optional<ModuleAvailability> ParseAvailability(const json::JsonObject& object)
{
    const std::optional<bool> available = BoolMember(object, L"available");
    if (!available) {
        return std::nullopt;
    }
    ModuleAvailability result;
    result.available = *available;
    if (Member(object, L"reason").has_value()) {
        const std::optional<std::string> reason = StringMember(object, L"reason");
        if (!reason) {
            return std::nullopt;
        }
        result.reason = *reason;
    }
    return result;
}

// One GPU entry. fields must be an array of strings.
std::optional<GpuCapability> ParseGpu(const json::JsonObject& object)
{
    const std::optional<std::int64_t> slot = IntegerMember(object, L"slot", 0, 3);
    const std::optional<std::string> name = StringMember(object, L"name");
    const std::optional<std::string> kind = StringMember(object, L"kind");
    const std::optional<json::JsonArray> fields = ArrayMember(object, L"fields");
    if (!slot || !name || !kind || !fields) {
        return std::nullopt;
    }

    GpuCapability gpu;
    gpu.slot = static_cast<std::uint8_t>(*slot);
    gpu.name = *name;
    gpu.kind = *kind;
    for (std::uint32_t i = 0; i < fields->Size(); ++i) {
        const json::IJsonValue item = fields->GetAt(i);
        if (!item || item.ValueType() != json::JsonValueType::String) {
            return std::nullopt;
        }
        gpu.fields.push_back(winrt::to_string(item.GetString()));
    }
    return gpu;
}

// One volume entry, with every member required.
std::optional<VolumeCapability> ParseVolume(const json::JsonObject& object)
{
    const std::optional<std::string> id = StringMember(object, L"id");
    const std::optional<std::string> mount = StringMember(object, L"mount");
    const std::optional<std::string> name = StringMember(object, L"name");
    const std::optional<bool> system = BoolMember(object, L"system");
    const std::optional<std::int64_t> total = IntegerMember(object, L"total_bytes", 0, std::numeric_limits<std::int64_t>::max());
    if (!id || !mount || !name || !system || !total) {
        return std::nullopt;
    }

    VolumeCapability volume;
    volume.id = *id;
    volume.mount = *mount;
    volume.name = *name;
    volume.system = *system;
    volume.totalBytes = static_cast<std::uint64_t>(*total);
    return volume;
}

// The optional "sensors" object: each source maps to its status code, kept as text (contracts.md, "Capabilities"). An absent
// or null object gives no entries, and a null source is left out. An object that is not an object, or a code that is not
// text, refuses the document, as the other optional members do.
bool ReadSensors(const json::JsonObject& root, std::map<std::wstring, std::wstring>& out)
{
    if (!Member(root, L"sensors").has_value()) {
        return true;
    }
    const std::optional<json::JsonObject> sensors = ObjectMember(root, L"sensors");
    if (!sensors) {
        return false;
    }
    for (const auto& entry : *sensors) {
        const json::IJsonValue value = entry.Value();
        if (!value || value.ValueType() == json::JsonValueType::Null) {
            continue;
        }
        if (value.ValueType() != json::JsonValueType::String) {
            return false;
        }
        const winrt::hstring source = entry.Key();
        const winrt::hstring code = value.GetString();
        out.emplace(std::wstring(source.c_str(), source.size()), std::wstring(code.c_str(), code.size()));
    }
    return true;
}

}  // namespace

std::optional<Layout> ParseLayout(std::string_view text)
{
    try {
        if (!EnsureApartment()) {
            return std::nullopt;
        }
        const std::optional<json::JsonObject> root = ParseObject(text);
        if (!root) {
            return std::nullopt;
        }
        const std::optional<std::int64_t> revision =
            IntegerMember(*root, L"layout_revision", 0, std::numeric_limits<std::uint32_t>::max());
        const std::optional<json::JsonArray> slots = ArrayMember(*root, L"slots");
        if (!revision || !slots) {
            return std::nullopt;
        }

        Layout layout;
        layout.revision = static_cast<std::uint32_t>(*revision);
        layout.slots.reserve(slots->Size());
        for (std::uint32_t i = 0; i < slots->Size(); ++i) {
            const json::IJsonValue item = slots->GetAt(i);
            if (!item || item.ValueType() != json::JsonValueType::Object) {
                return std::nullopt;
            }
            const std::optional<LayoutSlot> slot = ParseLayoutSlot(item.GetObject());
            if (!slot) {
                return std::nullopt;
            }
            layout.slots.push_back(*slot);
        }
        return layout;
    } catch (...) {
        return std::nullopt;
    }
}

std::optional<Capabilities> ParseCapabilities(std::string_view text)
{
    try {
        if (!EnsureApartment()) {
            return std::nullopt;
        }
        const std::optional<json::JsonObject> root = ParseObject(text);
        if (!root) {
            return std::nullopt;
        }
        // Schema 1 is the only version of this contract; a later one needs its own parser.
        const std::optional<std::int64_t> schema = IntegerMember(*root, L"schema", 1, 1);
        const std::optional<std::int64_t> writtenAt = IntegerMember(
            *root, L"written_at_ms", std::numeric_limits<std::int64_t>::min(), std::numeric_limits<std::int64_t>::max());
        const std::optional<json::JsonObject> modules = ObjectMember(*root, L"modules");
        const std::optional<json::JsonArray> gpus = ArrayMember(*root, L"gpus");
        const std::optional<json::JsonArray> volumes = ArrayMember(*root, L"volumes");
        const std::optional<json::JsonObject> fps = ObjectMember(*root, L"fps");
        if (!schema || !writtenAt || !modules || !gpus || !volumes || !fps) {
            return std::nullopt;
        }

        Capabilities caps;
        caps.schema = static_cast<std::uint32_t>(*schema);
        caps.writtenAtMs = *writtenAt;

        for (const auto& entry : *modules) {
            const json::IJsonValue value = entry.Value();
            if (!value || value.ValueType() != json::JsonValueType::Object) {
                return std::nullopt;
            }
            const std::optional<ModuleAvailability> availability = ParseAvailability(value.GetObject());
            if (!availability) {
                return std::nullopt;
            }
            caps.modules.emplace(winrt::to_string(entry.Key()), *availability);
        }

        for (std::uint32_t i = 0; i < gpus->Size(); ++i) {
            const json::IJsonValue item = gpus->GetAt(i);
            if (!item || item.ValueType() != json::JsonValueType::Object) {
                return std::nullopt;
            }
            const std::optional<GpuCapability> gpu = ParseGpu(item.GetObject());
            if (!gpu) {
                return std::nullopt;
            }
            caps.gpus.push_back(*gpu);
        }

        for (std::uint32_t i = 0; i < volumes->Size(); ++i) {
            const json::IJsonValue item = volumes->GetAt(i);
            if (!item || item.ValueType() != json::JsonValueType::Object) {
                return std::nullopt;
            }
            const std::optional<VolumeCapability> volume = ParseVolume(item.GetObject());
            if (!volume) {
                return std::nullopt;
            }
            caps.volumes.push_back(*volume);
        }

        const std::optional<ModuleAvailability> fpsAvailability = ParseAvailability(*fps);
        if (!fpsAvailability) {
            return std::nullopt;
        }
        caps.fps = *fpsAvailability;
        if (!ReadSensors(*root, caps.sensors)) {
            return std::nullopt;
        }
        return caps;
    } catch (...) {
        return std::nullopt;
    }
}

namespace {

// A list member of entries. An absent member is an empty list; a member of another type, or an entry
// that parse rejects, fails the whole list.
template <typename Entry, typename Parse>
bool ReadList(const json::JsonObject& object, const wchar_t* name, std::vector<Entry>& out, Parse parse)
{
    const std::optional<json::IJsonValue> value = Member(object, name);
    if (!value) {
        return true;
    }
    if (value->ValueType() != json::JsonValueType::Array) {
        return false;
    }
    const json::JsonArray items = value->GetArray();
    for (std::uint32_t i = 0; i < items.Size(); ++i) {
        const json::IJsonValue item = items.GetAt(i);
        if (!item || item.ValueType() != json::JsonValueType::Object) {
            return false;
        }
        std::optional<Entry> entry = parse(item.GetObject());
        if (!entry) {
            return false;
        }
        out.push_back(std::move(*entry));
    }
    return true;
}

// The history object of a numbers row or of a card field: {"unit": integer, "series": [...]}. unit is required. series is
// required and holds 1 to 4 objects, each with a string key and an optional integer role. Any other shape gives nullopt.
std::optional<RowHistory> ParseRowHistory(const json::JsonObject& object)
{
    const std::optional<std::int64_t> unit = IntegerMember(object, L"unit", 0, std::numeric_limits<int>::max());
    const std::optional<json::JsonArray> series = ArrayMember(object, L"series");
    if (!unit || !series || series->Size() == 0 || series->Size() > 4) {
        return std::nullopt;
    }

    RowHistory history;
    history.unit = static_cast<int>(*unit);
    for (std::uint32_t i = 0; i < series->Size(); ++i) {
        const json::IJsonValue item = series->GetAt(i);
        if (!item || item.ValueType() != json::JsonValueType::Object) {
            return std::nullopt;
        }
        const json::JsonObject entry = item.GetObject();
        const std::optional<std::string> key = StringMember(entry, L"key");
        if (!key) {
            return std::nullopt;
        }
        RowHistorySeries part;
        part.key = *key;
        if (Member(entry, L"role").has_value()) {
            const std::optional<std::int64_t> role =
                IntegerMember(entry, L"role", std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
            if (!role) {
                return std::nullopt;
            }
            part.role = static_cast<int>(*role);
        }
        history.series.push_back(part);
    }
    return history;
}

// An optional history member, such as "history" or "history_clock". Absent, null and malformed histories give nullopt
// for this member only: the caller keeps its other fields, so a malformed history never refuses the entry.
std::optional<RowHistory> HistoryMember(const json::JsonObject& object, const wchar_t* name)
{
    const std::optional<json::JsonObject> history = ObjectMember(object, name);
    if (!history) {
        return std::nullopt;
    }
    return ParseRowHistory(*history);
}

// An entry needs its key and one of text, code or a boolean value. The shell shows the text when there is one, maps
// the code otherwise, and reads the flag for a boolean value. The optional label names the raw source (e.g. a sensor); a
// label of another type is left empty and does not refuse the entry. The optional kind names the kind of a zone, and sum
// marks the total of the power parts; a kind of another type is left empty and a sum of another type is false. The optional
// history is read as a whole: a malformed history is left out, and the entry stays.
std::optional<PanelText> ParsePanelText(const json::JsonObject& object)
{
    const std::optional<std::string> key = StringMember(object, L"key");
    const std::optional<std::string> text = StringMember(object, L"text");
    const std::optional<std::string> code = StringMember(object, L"code");
    const std::optional<bool> flag = BoolMember(object, L"value");
    if (!key || (!text && !code && !flag)) {
        return std::nullopt;
    }
    PanelText entry;
    entry.key = *key;
    entry.text = text.value_or(std::string());
    entry.code = code.value_or(std::string());
    entry.flag = flag;
    entry.label = StringMember(object, L"label").value_or(std::string());
    entry.kind = StringMember(object, L"kind").value_or(std::string());
    entry.sum = BoolMember(object, L"sum").value_or(false);
    entry.history = HistoryMember(object, L"history");
    return entry;
}

// One disk of the "disks" list. id, label and state are required; used_pct may be null; the strings are optional. The
// history_<field> members are optional and lenient: a malformed one is left out and the disk stays.
std::optional<PanelDisk> ParsePanelDisk(const json::JsonObject& object)
{
    const std::optional<std::string> id = StringMember(object, L"id");
    const std::optional<std::string> label = StringMember(object, L"label");
    const std::optional<std::int64_t> state = IntegerMember(object, L"state", 0, 4);
    PanelDisk disk;
    if (!id || !label || !state || !ReadOptionalNumber(object, L"used_pct", disk.usedPct) ||
        !ReadOptionalString(object, L"volume_id", disk.volumeId) ||
        !ReadOptionalString(object, L"free_text", disk.freeText) ||
        !ReadOptionalString(object, L"read_text", disk.readText) ||
        !ReadOptionalString(object, L"write_text", disk.writeText)) {
        return std::nullopt;
    }
    // The reason is a code from 1 to 9. A code outside that range, or of another type, is left out instead of refusing
    // the disk: a refused disk would take the whole disk list down with it.
    if (const std::optional<std::int64_t> reason = IntegerMember(object, L"reason", 1, 9)) {
        disk.reason = static_cast<uint8_t>(*reason);
    }
    // The health is a code of 1 (verified) or 2 (failing), health_pct_used the endurance used in percent, and temp_text the
    // temperature of the disk. Each is optional: a missing or mistyped member keeps its default and does not refuse
    // the disk, so the disk list stays whole.
    if (const std::optional<std::int64_t> health = IntegerMember(object, L"health", 1, 2)) {
        disk.health = static_cast<int>(*health);
    }
    if (const std::optional<std::int64_t> used = IntegerMember(object, L"health_pct_used", 0, 100)) {
        disk.healthPctUsed = static_cast<int>(*used);
    }
    disk.tempText = StringMember(object, L"temp_text").value_or(std::string());
    disk.historyUsed = HistoryMember(object, L"history_used");
    disk.historyRead = HistoryMember(object, L"history_read");
    disk.historyWrite = HistoryMember(object, L"history_write");
    disk.historyTemp = HistoryMember(object, L"history_temp");
    disk.id = *id;
    disk.label = *label;
    disk.state = static_cast<uint8_t>(*state);
    return disk;
}

std::optional<PanelProcess> ParsePanelProcess(const json::JsonObject& object)
{
    const std::optional<std::string> name = StringMember(object, L"name");
    const std::optional<std::string> text = StringMember(object, L"text");
    std::optional<double> value;
    if (!name || !text || !ReadOptionalNumber(object, L"value", value)) {
        return std::nullopt;
    }
    PanelProcess process;
    process.name = *name;
    process.text = *text;
    process.value = value.value_or(0.0);
    if (const std::optional<std::int64_t> gpu = IntegerMember(object, L"gpu_slot", 0, 3)) {
        process.gpuSlot = static_cast<uint8_t>(*gpu);
    }
    return process;
}

// One GPU of the gpus list. slot (0 to 3), name and kind are required. The usage is optional, and each text is
// empty when the core left it out. The history_<field> members are optional and lenient, as for a disk.
std::optional<PanelGpu> ParsePanelGpu(const json::JsonObject& object)
{
    const std::optional<std::int64_t> slot = IntegerMember(object, L"slot", 0, 3);
    const std::optional<std::string> name = StringMember(object, L"name");
    const std::optional<std::string> kind = StringMember(object, L"kind");
    std::optional<double> usage;
    if (!slot || !name || !kind || !ReadOptionalNumber(object, L"usage", usage)) {
        return std::nullopt;
    }
    PanelGpu gpu;
    gpu.slot = static_cast<uint8_t>(*slot);
    gpu.name = *name;
    gpu.kind = *kind;
    gpu.usage = usage;
    gpu.usageText = StringMember(object, L"usage_text").value_or(std::string());
    gpu.vramUsedText = StringMember(object, L"vram_used_text").value_or(std::string());
    gpu.vramTotalText = StringMember(object, L"vram_total_text").value_or(std::string());
    gpu.temperatureText = StringMember(object, L"temperature_text").value_or(std::string());
    gpu.clockText = StringMember(object, L"clock_text").value_or(std::string());
    gpu.powerText = StringMember(object, L"power_text").value_or(std::string());
    gpu.fanText = StringMember(object, L"fan_text").value_or(std::string());
    gpu.historyUsage = HistoryMember(object, L"history_usage");
    gpu.historyVram = HistoryMember(object, L"history_vram");
    gpu.historyTemperature = HistoryMember(object, L"history_temperature");
    gpu.historyClock = HistoryMember(object, L"history_clock");
    gpu.historyPower = HistoryMember(object, L"history_power");
    gpu.historyFan = HistoryMember(object, L"history_fan");
    return gpu;
}

// A string member that may be absent or null: absent leaves the output unchanged; a value of another type gives false.
bool ReadOptionalText(const json::JsonObject& object, const wchar_t* name, std::optional<std::string>& out)
{
    if (!Member(object, name).has_value()) {
        return true;
    }
    const std::optional<std::string> text = StringMember(object, name);
    if (!text) {
        return false;
    }
    out = *text;
    return true;
}

// An integer member that may be absent. Absent leaves out unchanged; a present value outside [min, max] or of another
// type gives false.
template <typename T>
bool ReadOptionalInteger(const json::JsonObject& object, const wchar_t* name, std::int64_t min, std::int64_t max,
                         std::optional<T>& out)
{
    if (!Member(object, name).has_value()) {
        return true;
    }
    const std::optional<std::int64_t> value = IntegerMember(object, name, min, max);
    if (!value) {
        return false;
    }
    out = static_cast<T>(*value);
    return true;
}

// One logical processor of the cores list: usage (0 to 100) and class are required.
std::optional<PanelCore> ParsePanelCore(const json::JsonObject& object)
{
    std::optional<double> usage;
    const std::optional<std::string> cls = StringMember(object, L"class");
    if (!ReadOptionalNumber(object, L"usage", usage) || !usage || !cls) {
        return std::nullopt;
    }
    if (!std::isfinite(*usage) || *usage < 0.0 || *usage > 100.0) {
        return std::nullopt;
    }
    PanelCore core;
    core.usage = *usage;
    if (*cls == "performance") {
        core.cls = CoreClass::Performance;
    } else if (*cls == "efficiency") {
        core.cls = CoreClass::Efficiency;
    } else {
        return std::nullopt;
    }
    return core;
}

// The "hardware" object of the Memory panel. modules is required; installed_bytes, type and speed_mts are optional.
std::optional<PanelMemoryHardware> ParseMemoryHardware(const json::JsonObject& object)
{
    const std::optional<std::int64_t> modules = IntegerMember(object, L"modules", 0, std::numeric_limits<int>::max());
    if (!modules) {
        return std::nullopt;
    }
    PanelMemoryHardware hardware;
    hardware.modules = static_cast<int>(*modules);
    std::optional<std::int64_t> installed;
    if (!ReadOptionalInteger(object, L"installed_bytes", 0, std::numeric_limits<std::int64_t>::max(), installed) ||
        !ReadOptionalString(object, L"type", hardware.type) ||
        !ReadOptionalInteger(object, L"speed_mts", 0, std::numeric_limits<std::int32_t>::max(), hardware.speedMts)) {
        return std::nullopt;
    }
    if (installed) {
        hardware.installedBytes = static_cast<std::uint64_t>(*installed);
    }
    return hardware;
}

// One row of the network process list. name and text are required; value (download plus upload) is optional, and the
// two directions are optional strings.
std::optional<PanelNetProcess> ParseNetProcess(const json::JsonObject& object)
{
    const std::optional<std::string> name = StringMember(object, L"name");
    const std::optional<std::string> text = StringMember(object, L"text");
    std::optional<double> value;
    PanelNetProcess process;
    if (!name || !text || !ReadOptionalNumber(object, L"value", value) ||
        !ReadOptionalString(object, L"down_text", process.downText) ||
        !ReadOptionalString(object, L"up_text", process.upText)) {
        return std::nullopt;
    }
    process.name = *name;
    process.text = *text;
    process.valueBytesPerS = value.value_or(0.0);
    return process;
}

// The "link" object of the Network panel. kind is required. The other members are lenient: a string of another type is left
// empty, and a channel that is not a whole number from 1 to 233 is left out (233 is the highest 6 GHz channel).
std::optional<PanelLink> ParsePanelLink(const json::JsonObject& object)
{
    const std::optional<std::string> kind = StringMember(object, L"kind");
    if (!kind) {
        return std::nullopt;
    }
    PanelLink link;
    link.kind = *kind;
    link.speedText = StringMember(object, L"speed_text").value_or(std::string());
    link.standard = StringMember(object, L"standard").value_or(std::string());
    link.band = StringMember(object, L"band").value_or(std::string());
    if (const std::optional<std::int64_t> channel = IntegerMember(object, L"channel", 1, 233)) {
        link.channel = static_cast<unsigned>(*channel);
    }
    return link;
}

// The hero: text is required; value, unit, state and the limits warn and crit are optional and keep their defaults when absent.
std::optional<PanelHero> ParsePanelHero(const json::JsonObject& object)
{
    const std::optional<std::string> text = StringMember(object, L"text");
    PanelHero hero;
    if (!text || !ReadOptionalNumber(object, L"value", hero.value) || !ReadOptionalNumber(object, L"warn", hero.warn) ||
        !ReadOptionalNumber(object, L"crit", hero.crit)) {
        return std::nullopt;
    }
    hero.text = *text;
    if (const std::optional<std::int64_t> unit = IntegerMember(object, L"unit", 0, 10)) {
        hero.unit = static_cast<uint8_t>(*unit);
    }
    if (const std::optional<std::int64_t> state = IntegerMember(object, L"state", 0, 4)) {
        hero.state = static_cast<uint8_t>(*state);
    }
    if (const std::optional<std::int64_t> reason = IntegerMember(object, L"reason", 0, 8)) {
        hero.reason = static_cast<uint8_t>(*reason);
    }
    return hero;
}

}  // namespace

std::optional<PanelData> ParsePanelDetails(std::string_view text)
{
    try {
        if (!EnsureApartment()) {
            return std::nullopt;
        }
        const std::optional<json::JsonObject> root = ParseObject(text);
        if (!root) {
            return std::nullopt;
        }
        const std::optional<std::string> module = StringMember(*root, L"module");
        const std::optional<json::JsonObject> heroObject = ObjectMember(*root, L"hero");
        if (!module || !heroObject) {
            return std::nullopt;
        }
        const std::optional<PanelHero> hero = ParsePanelHero(*heroObject);
        if (!hero) {
            return std::nullopt;
        }

        PanelData data;
        data.module = *module;
        data.hero = *hero;
        if (!ReadList(*root, L"subtitle", data.subtitle, ParsePanelText) ||
            !ReadList(*root, L"numbers", data.numbers, ParsePanelText) ||
            !ReadList(*root, L"processes", data.processes, ParsePanelProcess) ||
            !ReadList(*root, L"gpus", data.gpus, ParsePanelGpu) ||
            !ReadList(*root, L"disks", data.disks, ParsePanelDisk)) {
            return std::nullopt;
        }
        // GPU panel only: absent or null when no GPU is busiest.
        if (const std::optional<std::int64_t> busiest = IntegerMember(*root, L"busiest_slot", 0, 3)) {
            data.busiestSlot = static_cast<uint8_t>(*busiest);
        }
        // GPU panel only: the reason code of a frame rate that is on and unavailable; absent otherwise.
        if (const std::optional<std::int64_t> fps = IntegerMember(*root, L"fps_reason", 0, 8)) {
            data.fpsReason = static_cast<uint8_t>(*fps);
        }

        // Disk panel: the free space of the listed disks, and whether a disk without a known free space is left out of it.
        std::optional<std::int64_t> freeTotal;
        if (!ReadOptionalInteger(*root, L"free_total_bytes", 0, std::numeric_limits<std::int64_t>::max(), freeTotal)) {
            return std::nullopt;
        }
        if (freeTotal) {
            data.freeTotalBytes = static_cast<std::uint64_t>(*freeTotal);
        }
        if (const std::optional<bool> partial = BoolMember(*root, L"free_total_partial")) {
            data.freeTotalPartial = *partial;
        }

        // CPU panel: the processor name, the rings and the group means, or the reason the rings are unavailable.
        if (!ReadOptionalText(*root, L"model", data.cpuModel) || !ReadList(*root, L"cores", data.cores, ParsePanelCore) ||
            !ReadOptionalInteger(*root, L"cores_reason", 1, 9, data.coresReason)) {
            return std::nullopt;
        }
        if (Member(*root, L"core_groups").has_value()) {
            const std::optional<json::JsonObject> groups = ObjectMember(*root, L"core_groups");
            if (!groups || !ReadOptionalNumber(*groups, L"performance", data.coreGroups.performance) ||
                !ReadOptionalNumber(*groups, L"efficiency", data.coreGroups.efficiency)) {
                return std::nullopt;
            }
        }

        // Memory panel: the physical total of this tick, the fallback size of the subtitle.
        std::optional<std::int64_t> total;
        if (!ReadOptionalInteger(*root, L"total_bytes", 0, std::numeric_limits<std::int64_t>::max(), total)) {
            return std::nullopt;
        }
        if (total) {
            data.totalBytes = static_cast<std::uint64_t>(*total);
        }

        // Memory panel: the installed hardware, or the reason it cannot be read.
        if (Member(*root, L"hardware").has_value()) {
            const std::optional<json::JsonObject> hardware = ObjectMember(*root, L"hardware");
            const std::optional<PanelMemoryHardware> parsed =
                hardware ? ParseMemoryHardware(*hardware) : std::optional<PanelMemoryHardware>();
            if (!parsed) {
                return std::nullopt;
            }
            data.memoryHardware = *parsed;
        }
        if (!ReadOptionalInteger(*root, L"hardware_reason", 1, 9, data.hardwareReason)) {
            return std::nullopt;
        }

        // Network panel: the process list (the same array as "processes") and the reason it is hidden.
        data.processListSent = Member(*root, L"processes").has_value();
        if (*module == "net" && Member(*root, L"processes").has_value() &&
            !ReadList(*root, L"processes", data.netProcesses, ParseNetProcess)) {
            return std::nullopt;
        }
        if (!ReadOptionalInteger(*root, L"processes_reason", 1, 9, data.netProcessesReason)) {
            return std::nullopt;
        }

        // Network panel: the link of the connection. A link that is not valid is left out; the panel still parses.
        if (*module == "net") {
            if (const std::optional<json::JsonObject> link = ObjectMember(*root, L"link")) {
                data.link = ParsePanelLink(*link);
            }
        }
        return data;
    } catch (...) {
        return std::nullopt;
    }
}

std::optional<ValidationError> ParseValidationError(std::string_view text)
{
    try {
        if (!EnsureApartment()) {
            return std::nullopt;
        }
        const std::optional<json::JsonObject> root = ParseObject(text);
        if (!root) {
            return std::nullopt;
        }
        const std::optional<std::string> field = StringMember(*root, L"field");
        const std::optional<std::string> code = StringMember(*root, L"code");
        if (!field || !code) {
            return std::nullopt;
        }

        ValidationError error;
        error.field = *field;
        error.code = *code;
        if (!ReadOptionalNumber(*root, L"min", error.min) || !ReadOptionalNumber(*root, L"max", error.max)) {
            return std::nullopt;
        }
        return error;
    } catch (...) {
        return std::nullopt;
    }
}

std::optional<UpdateOutcome> ParseUpdateOutcome(std::string_view text)
{
    try {
        if (!EnsureApartment()) {
            return std::nullopt;
        }
        const std::optional<json::JsonObject> root = ParseObject(text);
        if (!root) {
            return std::nullopt;
        }
        const std::optional<std::string> status = StringMember(*root, L"status");
        if (!status) {
            return std::nullopt;
        }

        UpdateOutcome outcome;
        outcome.status = *status;
        // latest and release_url are optional: absent or null keeps them empty. A value of another type is refused.
        if (Member(*root, L"latest").has_value()) {
            const std::optional<std::string> latest = StringMember(*root, L"latest");
            if (!latest) {
                return std::nullopt;
            }
            outcome.latest = *latest;
        }
        if (Member(*root, L"release_url").has_value()) {
            const std::optional<std::string> releaseUrl = StringMember(*root, L"release_url");
            if (!releaseUrl) {
                return std::nullopt;
            }
            outcome.releaseUrl = *releaseUrl;
        }
        return outcome;
    } catch (...) {
        return std::nullopt;
    }
}

}  // namespace vitalis
