#include "pch.h"

#include "IndicatorsModel.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>

namespace vitalis::settings {
namespace {

namespace json = winrt::Windows::Data::Json;

// The catalog of contracts.md, in catalog order. Every name is a string of Resources.resw (module.*) or of
// Settings.Indicators.resw.
constexpr IndicatorPolicy kPolicies[] = {
    {"cpu", "cpu", L"CPU", vitalis::strings::IDS_MODULE_CPU_NAME, true, false, 100.0},
    {"gpu", "gpu", L"GPU", vitalis::strings::IDS_MODULE_GPU_NAME, true, false, 100.0},
    {"gtp", "gpu", L"GTP", vitalis::strings::IDS_SETTINGS_INDICATORS_NAME_GTP, true, false, 120.0},
    {"vram", "gpu", L"VRAM", vitalis::strings::IDS_SETTINGS_INDICATORS_NAME_VRAM, true, false, 100.0},
    {"mem", "mem", L"MEM", vitalis::strings::IDS_MODULE_MEM_NAME, true, false, 100.0},
    // Rates have no thresholds. The label is DN or UP; the arrow comes from the direction and the unit letter is
    // glued to the value (SpecOf).
    {"net.down", "net", L"DN", vitalis::strings::IDS_MODULE_NET_DOWN_NAME, false, false, 0.0},
    {"net.up", "net", L"UP", vitalis::strings::IDS_MODULE_NET_UP_NAME, false, false, 0.0},
    {"tmp", "tmp", L"TMP", vitalis::strings::IDS_MODULE_TMP_NAME, true, false, 120.0},
    {"bat", "bat", L"BAT", vitalis::strings::IDS_MODULE_BAT_NAME, true, true, 100.0},
};

// Every "disk:N" shares this policy (catalog.rs: module disk, label SSD until the user names it).
constexpr IndicatorPolicy kDiskPolicy{"disk", "disk", L"SSD", vitalis::strings::IDS_MODULE_DISK_NAME, true, false, 100.0};

// A sample reading of the preview. It is not a measurement: it shows how an icon looks with a value in the middle of
// its range.
struct Sample {
    double value;        // percent, degrees Celsius or KiB/s, as the indicator reports it
    double level;        // bar fill, 0 to 1
    float columns[5];   // column heights, oldest first, 0 to 1
};

Sample SampleOf(std::string_view id)
{
    if (DiskSlotOf(id)) {
        return { 88.0, 0.88, { 0.80f, 0.84f, 0.86f, 0.90f, 0.88f } };
    }
    if (id == "cpu") {
        return { 53.0, 0.53, { 0.31f, 0.42f, 0.38f, 0.47f, 0.53f } };
    }
    if (id == "gpu") {
        return { 29.0, 0.29, { 0.18f, 0.24f, 0.22f, 0.33f, 0.29f } };
    }
    if (id == "gtp") {
        return { 62.0, 62.0 / 120.0, { 0.45f, 0.50f, 0.48f, 0.55f, 0.52f } };
    }
    if (id == "vram") {
        return { 45.0, 0.45, { 0.40f, 0.42f, 0.41f, 0.44f, 0.45f } };
    }
    if (id == "mem") {
        return { 71.0, 0.71, { 0.60f, 0.64f, 0.66f, 0.70f, 0.71f } };
    }
    if (id == "net.down") {
        return { 25.0, 0.25, { 0.10f, 0.30f, 0.20f, 0.40f, 0.25f } };
    }
    if (id == "net.up") {
        return { 181.0, 0.45, { 0.20f, 0.50f, 0.30f, 0.60f, 0.45f } };
    }
    if (id == "tmp") {
        return { 67.0, 67.0 / 120.0, { 0.50f, 0.55f, 0.52f, 0.60f, 0.56f } };
    }
    if (id == "bat") {
        return { 18.0, 0.18, { 0.30f, 0.26f, 0.24f, 0.20f, 0.18f } };
    }
    return { 0.0, 0.0, { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f } };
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

// The state word of the icon (VtState): 1 warning, 2 critical, 3 unavailable, 4 no thresholds. Battery is inverted:
// at or below the thresholds (contracts.md, "States").
std::uint8_t StateOf(const IndicatorPolicy& policy, const IndicatorView& view, double value, bool available)
{
    if (!available) {
        return 3;
    }
    if (!policy.thresholds) {
        return 4;
    }
    if (!view.warn || !view.crit) {
        return 0;
    }
    if (policy.inverted) {
        if (value <= *view.crit) {
            return 2;
        }
        return value <= *view.warn ? 1 : 0;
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

// The spec of one visible indicator with its sample reading.
TrayIconSpec SpecOf(const IndicatorView& view, const IndicatorPolicy& policy, const Availability& availability,
                    const json::JsonArray& disks)
{
    const Sample sample = SampleOf(view.id);
    TrayIconSpec spec;
    if (const auto slot = DiskSlotOf(view.id)) {
        spec.label = DiskLabel(disks, *slot);
    } else {
        spec.label = std::wstring(policy.trayLabel);
    }
    // The digits inside the tray icon are not grouped: the icon has room for four characters at most (owner decision,
    // 2026-12-06). Only text such as the tooltip and the panels follows the regional format.
    spec.text = std::to_wstring(static_cast<long long>(std::lround(sample.value)));
    if (view.id == "net.down" || view.id == "net.up") {
        spec.arrow = view.id == "net.down" ? vitalis::NetArrow::Down : vitalis::NetArrow::Up;
        spec.text += L"K";  // the binary unit letter of the rate, glued to the value ("25K")
    }
    spec.style = StyleOfName(view.style);
    spec.level = static_cast<float>(sample.level);
    for (std::size_t i = 0; i < 5; ++i) {
        spec.columns[i] = sample.columns[i];
    }
    spec.state = StateOf(policy, view, sample.value, availability.available);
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

IndicatorView ReadIndicator(const json::JsonObject& object)
{
    IndicatorView view;
    if (const auto id = StringMember(object, L"id")) {
        view.id = winrt::to_string(*id);
    }
    view.visible = BoolMember(object, L"visible").value_or(false);
    if (const auto style = StringMember(object, L"style_windows")) {
        view.style = winrt::to_string(*style);
    }
    view.warn = NumberMember(object, L"warn");
    view.crit = NumberMember(object, L"crit");
    view.alertColor = BoolMember(object, L"alert_color").value_or(true);
    view.keepHistory = BoolMember(object, L"keep_history_hidden").value_or(false);
    return view;
}

Availability AvailabilityOf(const IndicatorPolicy& policy, const std::optional<vitalis::Capabilities>& capabilities)
{
    Availability result;
    if (!capabilities) {
        return result;
    }
    const auto found = capabilities->modules.find(std::string(policy.module));
    if (found == capabilities->modules.end()) {
        return result;
    }
    result.available = found->second.available;
    result.reason = found->second.reason;
    return result;
}

unsigned ReasonStringId(std::string_view reason)
{
    if (reason == "no_hardware") {
        return vitalis::strings::IDS_REASON_NO_HARDWARE;
    }
    if (reason == "no_sensor") {
        return vitalis::strings::IDS_REASON_NO_SENSOR;
    }
    if (reason == "needs_perf_log_users") {
        return vitalis::strings::IDS_REASON_NEEDS_PERF_LOG_USERS;
    }
    if (reason == "unsupported_os") {
        return vitalis::strings::IDS_REASON_UNSUPPORTED_OS;
    }
    if (reason == "disk_disconnected") {
        return vitalis::strings::IDS_REASON_DISK_DISCONNECTED;
    }
    if (reason == "offline") {
        return vitalis::strings::IDS_REASON_OFFLINE;
    }
    if (reason == "not_configured") {
        return vitalis::strings::IDS_REASON_NOT_CONFIGURED;
    }
    if (reason == "driver_missing_field") {
        return vitalis::strings::IDS_REASON_DRIVER_MISSING_FIELD;
    }
    return 0;
}

std::vector<TrayIconSpec> PreviewSpecs(const json::JsonArray& indicators, const json::JsonArray& disks,
                                       const std::optional<vitalis::Capabilities>& capabilities)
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
        specs.push_back(SpecOf(view, *policy, AvailabilityOf(*policy, capabilities), disks));
    }
    return specs;
}

json::JsonArray CopyArray(const json::JsonArray& array)
{
    return json::JsonArray::Parse(array.Stringify());
}

std::string IndicatorsPatch(const json::JsonArray& indicators)
{
    return "{\"indicators\":" + winrt::to_string(indicators.Stringify()) + "}";
}

std::wstring FormatText(std::wstring_view text, std::initializer_list<std::wstring> values)
{
    std::wstring out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        const bool placeholder = text[i] == L'{' && i + 2 < text.size() && text[i + 2] == L'}' &&
                                 text[i + 1] >= L'0' && text[i + 1] <= L'9';
        if (placeholder) {
            const std::size_t index = static_cast<std::size_t>(text[i + 1] - L'0');
            if (index < values.size()) {
                out += *(values.begin() + index);
                i += 3;
                continue;
            }
        }
        out += text[i];
        ++i;
    }
    return out;
}

}  // namespace vitalis::settings
