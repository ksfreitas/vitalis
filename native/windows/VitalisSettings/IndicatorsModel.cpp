#include "pch.h"

#include "IndicatorsModel.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>

namespace vitalis::settings {
namespace {

namespace json = winrt::Windows::Data::Json;

// The catalog of contracts.md, in catalog order. The names are strings of Resources.resw (module.*) or of
// Settings.Indicators.resw. The tray labels (L"CPU", L"DN", ...) and the unit letters of the rates (SpecOf) are literals
// instead: they mirror the icon labels of the core catalog. This is a known exception to the rule that user-visible
// strings come from the resource files.
constexpr IndicatorPolicy kPolicies[] = {
    {"cpu", "cpu", L"CPU", vitalis::strings::IDS_MODULE_CPU_NAME, true, 100.0},
    {"gpu", "gpu", L"GPU", vitalis::strings::IDS_MODULE_GPU_NAME, true, 100.0},
    {"gtp", "gpu", L"GTP", vitalis::strings::IDS_SETTINGS_INDICATORS_NAME_GTP, true, 120.0},
    {"vram", "gpu", L"VRAM", vitalis::strings::IDS_SETTINGS_INDICATORS_NAME_VRAM, true, 100.0},
    {"mem", "mem", L"MEM", vitalis::strings::IDS_MODULE_MEM_NAME, true, 100.0},
    // Rates have no thresholds. The label is DN or UP; the arrow comes from the direction and the unit letter is
    // glued to the value (SpecOf).
    {"net.down", "net", L"DN", vitalis::strings::IDS_MODULE_NET_DOWN_NAME, false, 0.0},
    {"net.up", "net", L"UP", vitalis::strings::IDS_MODULE_NET_UP_NAME, false, 0.0},
    {"tmp", "tmp", L"TMP", vitalis::strings::IDS_MODULE_TMP_NAME, true, 120.0},
};

// Every "disk:N" shares this policy (catalog.rs: module disk, label SSD until the user names it).
constexpr IndicatorPolicy kDiskPolicy{"disk", "disk", L"SSD", vitalis::strings::IDS_MODULE_DISK_NAME, true, 100.0};

// A sample reading of the preview. It is not a measurement: it shows how an icon looks with a value in the middle of
// its range.
struct Sample {
    double value;        // percent, degrees Celsius or KiB/s, as the indicator reports it
    double mibValue;     // the same rate in MiB/s, for a network indicator whose unit is MiB/s
    double level;        // bar fill, 0 to 1
    float columns[5];    // column heights, oldest first, 0 to 1
};

Sample SampleOf(std::string_view id)
{
    if (DiskSlotOf(id)) {
        return { 88.0, 0.0, 0.88, { 0.80f, 0.84f, 0.86f, 0.90f, 0.88f } };
    }
    if (id == "cpu") {
        return { 53.0, 0.0, 0.53, { 0.31f, 0.42f, 0.38f, 0.47f, 0.53f } };
    }
    if (id == "gpu") {
        return { 29.0, 0.0, 0.29, { 0.18f, 0.24f, 0.22f, 0.33f, 0.29f } };
    }
    if (id == "gtp") {
        return { 62.0, 0.0, 62.0 / 120.0, { 0.45f, 0.50f, 0.48f, 0.55f, 0.52f } };
    }
    if (id == "vram") {
        return { 45.0, 0.0, 0.45, { 0.40f, 0.42f, 0.41f, 0.44f, 0.45f } };
    }
    if (id == "mem") {
        return { 71.0, 0.0, 0.71, { 0.60f, 0.64f, 0.66f, 0.70f, 0.71f } };
    }
    if (id == "net.down") {
        return { 25.0, 2.0, 0.25, { 0.10f, 0.30f, 0.20f, 0.40f, 0.25f } };
    }
    if (id == "net.up") {
        return { 181.0, 0.5, 0.45, { 0.20f, 0.50f, 0.30f, 0.60f, 0.45f } };
    }
    if (id == "tmp") {
        return { 67.0, 0.0, 67.0 / 120.0, { 0.50f, 0.55f, 0.52f, 0.60f, 0.56f } };
    }
    return { 0.0, 0.0, 0.0, { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f } };
}

// The member of a JSON object, or nullopt when the object has no such member.
std::optional<json::IJsonValue> MemberOf(const json::JsonObject& object, winrt::hstring const& name)
{
    if (!object.HasKey(name)) {
        return std::nullopt;
    }
    return object.GetNamedValue(name);
}

// A boolean member, or nullopt when it is missing or of another type.
std::optional<bool> BoolMember(const json::JsonObject& object, winrt::hstring const& name)
{
    const auto value = MemberOf(object, name);
    if (!value || value->ValueType() != json::JsonValueType::Boolean) {
        return std::nullopt;
    }
    return value->GetBoolean();
}

// A number member, or nullopt when it is missing, null or of another type.
std::optional<double> NumberMember(const json::JsonObject& object, winrt::hstring const& name)
{
    const auto value = MemberOf(object, name);
    if (!value || value->ValueType() != json::JsonValueType::Number) {
        return std::nullopt;
    }
    return value->GetNumber();
}

// A string member, or nullopt when it is missing or of another type.
std::optional<winrt::hstring> StringMember(const json::JsonObject& object, winrt::hstring const& name)
{
    const auto value = MemberOf(object, name);
    if (!value || value->ValueType() != json::JsonValueType::String) {
        return std::nullopt;
    }
    return value->GetString();
}

// Tray label of a disk: the label the user gave it in the Disks page, else SSD (contracts.md, disks).
std::wstring DiskLabel(const json::JsonArray& disks, int slot)
{
    for (std::uint32_t i = 0; i < disks.Size(); ++i) {
        const json::JsonObject disk = disks.GetObjectAt(i);
        const auto number = NumberMember(disk, L"slot");
        const auto label = StringMember(disk, L"label");
        if (number && static_cast<int>(*number) == slot && label && !label->empty()) {
            return std::wstring(label->c_str(), label->size());
        }
    }
    return L"SSD";
}

// Whether settings.json has a disk entry for the slot, that is, whether the slot monitors a volume. The entry counts even
// when its volume is not listed or not read.
bool IsMonitored(const json::JsonArray& disks, int slot)
{
    for (std::uint32_t i = 0; i < disks.Size(); ++i) {
        const auto number = NumberMember(disks.GetObjectAt(i), L"slot");
        if (number && static_cast<int>(*number) == slot) {
            return true;
        }
    }
    return false;
}

// The state word of the icon (VtState): 1 warning, 2 critical, 3 unavailable, 4 no thresholds. Warning and critical
// are reached at or above the thresholds (contracts.md, "States").
std::uint8_t StateOf(const IndicatorPolicy& policy, const IndicatorView& view, double value, bool unavailable)
{
    if (unavailable) {
        return 3;
    }
    if (!policy.thresholds) {
        return 4;
    }
    if (!view.warn || !view.crit) {
        return 0;
    }
    if (value >= *view.crit) {
        return 2;
    }
    return value >= *view.warn ? 1 : 0;
}

TrayIconSpec::Style StyleOfName(std::string_view style)
{
    if (style == "bar") {
        return TrayIconSpec::Style::Bar;
    }
    if (style == "columns") {
        return TrayIconSpec::Style::Columns;
    }
    return TrayIconSpec::Style::Number;
}

// The text of a bit/s rate given in kbit/s. The value moves up in decimal steps of 1000 through k, m, g and t
// (lowercase, as the core writes them) while it rounds to 1000 or more, and stops at the last letter.
std::wstring BitRateText(double kbit)
{
    constexpr wchar_t kLetters[] = {L'k', L'm', L'g', L't'};
    constexpr std::size_t kLastLetter = sizeof(kLetters) / sizeof(kLetters[0]) - 1;
    double value = kbit;
    std::size_t letter = 0;
    while (std::lround(value) >= 1000 && letter < kLastLetter) {
        value /= 1000.0;
        ++letter;
    }
    return std::to_wstring(static_cast<long long>(std::lround(value))) + kLetters[letter];
}

// The spec of one indicator with its sample reading. A disk with an entry in diskPercent shows its real used percent in place
// of the sample, as the macOS preview does (PreviewReading). A monitored disk without a reading shows 0 percent instead of
// the sample: the sample stands in only for a disk slot that has no monitored volume.
TrayIconSpec SpecOf(const IndicatorView& view, const IndicatorPolicy& policy, const ModuleState& availability,
                    const json::JsonArray& disks, const std::map<int, int>& diskPercent)
{
    Sample sample = SampleOf(view.id);
    TrayIconSpec spec;
    if (const auto slot = DiskSlotOf(view.id)) {
        spec.label = DiskLabel(disks, *slot);
        if (IsMonitored(disks, *slot)) {
            // Neutral until a reading arrives: 0 percent, with empty columns.
            sample = Sample{ 0.0, 0.0, 0.0, { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f } };
        }
        const auto percent = diskPercent.find(*slot);
        if (percent != diskPercent.end()) {
            sample.value = static_cast<double>(percent->second);
            sample.level = sample.value / 100.0;
            sample.columns[4] = static_cast<float>(sample.level);  // the newest column follows the reading, as in the sample
        }
    } else {
        spec.label = std::wstring(policy.trayLabel);
    }
    // The digits inside the tray icon are not grouped: the icon has room for four characters at most (owner decision,
    // 2026-12-06). Only text such as the tooltip and the panels follows the regional format.
    if (view.id == "net.down" || view.id == "net.up") {
        spec.arrow = view.id == "net.down" ? vitalis::NetArrow::Down : vitalis::NetArrow::Up;
        // The unit letter is glued to the value: a MiB/s unit shows the sample in MiB/s, a bit/s unit in kbit/s to
        // Tbit/s (decimal steps, lowercase letters, as the core writes them), every other choice in KiB/s.
        if (view.unit == "mib") {
            spec.text = std::to_wstring(static_cast<long long>(std::lround(sample.mibValue))) + L"M";
        } else if (view.unit == "bit") {
            // One KiB/s is 1024 * 8 bit/s, that is 8.192 kbit/s.
            spec.text = BitRateText(sample.value * 8.192);
        } else {
            spec.text = std::to_wstring(static_cast<long long>(std::lround(sample.value))) + L"K";
        }
    } else {
        spec.text = std::to_wstring(static_cast<long long>(std::lround(sample.value)));
    }
    spec.style = StyleOfName(view.style);
    spec.level = static_cast<float>(sample.level);
    for (std::size_t i = 0; i < 5; ++i) {
        spec.columns[i] = sample.columns[i];
    }
    spec.state = StateOf(policy, view, sample.value, availability.unavailable());
    spec.alertColor = view.alertColor;
    return spec;
}

}  // namespace

const IndicatorPolicy* FindIndicatorPolicy(std::string_view id)
{
    if (DiskSlotOf(id)) {
        return &kDiskPolicy;
    }
    for (const IndicatorPolicy& policy : kPolicies) {
        if (policy.id == id) {
            return &policy;
        }
    }
    return nullptr;
}

std::optional<int> DiskSlotOf(std::string_view id)
{
    // Exactly "disk:" and one digit from 0 to 7, as catalog.rs accepts.
    if (id.size() == 6 && id.substr(0, 5) == "disk:" && id[5] >= '0' && id[5] <= '7') {
        return id[5] - '0';
    }
    return std::nullopt;
}

std::vector<vitalis::MonitoredDisk> MonitoredDisksOf(const json::JsonArray& disks)
{
    std::vector<vitalis::MonitoredDisk> result;
    for (std::uint32_t i = 0; i < disks.Size(); ++i) {
        const json::JsonObject disk = disks.GetObjectAt(i);
        const auto number = NumberMember(disk, L"slot");
        if (!number) {
            continue;
        }
        vitalis::MonitoredDisk entry;
        entry.slot = static_cast<int>(*number);
        if (const auto id = StringMember(disk, L"id")) {
            entry.id = winrt::to_string(*id);
        }
        result.push_back(entry);
    }
    return result;
}

IndicatorView ReadIndicator(const json::JsonObject& object, bool taskbar)
{
    IndicatorView view;
    if (const auto id = StringMember(object, L"id")) {
        view.id = winrt::to_string(*id);
    }
    view.visible = BoolMember(object, L"visible").value_or(false);
    // The style of the display mode: style_macos in taskbar mode, style_windows otherwise (contracts.md, "Layout style member").
    if (const auto style = StringMember(object, taskbar ? L"style_macos" : L"style_windows")) {
        view.style = winrt::to_string(*style);
    }
    view.warn = NumberMember(object, L"warn");
    view.crit = NumberMember(object, L"crit");
    view.alertColor = BoolMember(object, L"alert_color").value_or(true);
    view.keepHistory = BoolMember(object, L"keep_history_hidden").value_or(false);
    if (const auto unit = StringMember(object, L"unit")) {
        view.unit = winrt::to_string(*unit);
    }
    return view;
}

bool TaskbarModeOf(const json::JsonObject& settings)
{
    const auto mode = StringMember(settings, L"display_mode");
    return mode && std::wstring_view(*mode) == L"taskbar";
}

ModuleState AvailabilityOf(const IndicatorPolicy& policy, const std::optional<vitalis::Capabilities>& capabilities)
{
    return ModuleStateOf(policy.module, capabilities);
}

std::vector<TrayIconSpec> PreviewSpecs(const json::JsonArray& indicators, const json::JsonArray& disks,
                                       const std::optional<vitalis::Capabilities>& capabilities,
                                       const std::map<int, int>& diskPercent)
{
    std::vector<TrayIconSpec> specs;
    for (std::uint32_t i = 0; i < indicators.Size(); ++i) {
        const IndicatorView view = ReadIndicator(indicators.GetObjectAt(i));
        if (!view.visible) {
            continue;
        }
        const IndicatorPolicy* policy = FindIndicatorPolicy(view.id);
        if (policy == nullptr) {
            continue;
        }
        specs.push_back(SpecOf(view, *policy, AvailabilityOf(*policy, capabilities), disks, diskPercent));
    }
    return specs;
}

std::optional<TrayIconSpec> IndicatorSpec(const json::JsonObject& entry, const json::JsonArray& disks,
                                          const std::optional<vitalis::Capabilities>& capabilities,
                                          const std::map<int, int>& diskPercent)
{
    const IndicatorView view = ReadIndicator(entry);
    const IndicatorPolicy* policy = FindIndicatorPolicy(view.id);
    if (policy == nullptr) {
        return std::nullopt;
    }
    return SpecOf(view, *policy, AvailabilityOf(*policy, capabilities), disks, diskPercent);
}

json::JsonArray CopyArray(const json::JsonArray& array)
{
    return json::JsonArray::Parse(array.Stringify());
}

std::string IndicatorsPatch(const json::JsonArray& indicators)
{
    return "{\"indicators\":" + winrt::to_string(indicators.Stringify()) + "}";
}

}  // namespace vitalis::settings
