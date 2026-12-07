// The General page of the settings window. It reads settings.json through its own settings core and writes each
// change as a minimal JSON merge patch (CoreSettings::Update), which validates it, writes it atomically and tells the
// resident process to reload.
#include "pch.h"

#include "GeneralPage.xaml.h"
#include "Platform/NumberFormat.h"
#include "Platform/Strings.h"
#include "StringIds.h"
#include "Strings.h"

#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Windows.Data.Json.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#if __has_include("GeneralPage.g.cpp")
#include "GeneralPage.g.cpp"
#endif

namespace {

namespace xaml = winrt::Microsoft::UI::Xaml;
namespace xc = winrt::Microsoft::UI::Xaml::Controls;
namespace json = winrt::Windows::Data::Json;

// Range and default of update_interval_s (contracts.md, settings.json). The core validates the same range.
constexpr int kIntervalMin = 1;
constexpr int kIntervalMax = 10;
constexpr int kIntervalDefault = 1;
// The per-GPU tray mode needs at least this many GPUs in capabilities.json.
constexpr std::size_t kMinGpusForPerGpu = 2;
// A typed number is clamped to this magnitude before it is sent, so the rounding stays defined. The core rejects
// every value outside 1 to 10 anyway.
constexpr double kPatchLimit = 1.0e6;

// Sets a flag for the length of one scope and restores its previous value afterwards.
class ScopedFlag {
public:
    ScopedFlag(bool& flag, bool value) : flag_(flag), previous_(flag) { flag_ = value; }
    ~ScopedFlag() { flag_ = previous_; }
    ScopedFlag(const ScopedFlag&) = delete;
    ScopedFlag& operator=(const ScopedFlag&) = delete;

private:
    bool& flag_;
    bool previous_;
};

winrt::hstring Loc(unsigned id)
{
    return winrt::hstring{ vitalis::settings::Str(id) };
}

// Sets the title and helper text of a row, and the accessible name and help text of its control.
void FillRow(xc::TextBlock const& title, xc::TextBlock const& help, xaml::DependencyObject const& control,
             unsigned titleId, unsigned helpId)
{
    const winrt::hstring titleText = Loc(titleId);
    const winrt::hstring helpText = Loc(helpId);
    title.Text(titleText);
    help.Text(helpText);
    xaml::Automation::AutomationProperties::SetName(control, titleText);
    xaml::Automation::AutomationProperties::SetHelpText(control, helpText);
}

// Replaces every occurrence of a placeholder such as "{0}" in a localized text with a value.
std::wstring ReplaceToken(std::wstring text, std::wstring_view token, std::wstring const& value)
{
    for (std::size_t at = text.find(token); at != std::wstring::npos; at = text.find(token, at + value.size())) {
        text.replace(at, token.size(), value);
    }
    return text;
}

// The value of a member of settings.json, or nullopt when the member is missing.
std::optional<json::IJsonValue> FindMember(json::JsonObject const& object, std::wstring_view name)
{
    const winrt::hstring key{ name };
    if (!object.HasKey(key)) {
        return std::nullopt;
    }
    return object.GetNamedValue(key);
}

// The stored boolean of a member, or the fallback when the member is missing or is not a boolean.
bool BoolMember(json::JsonObject const& object, std::wstring_view name, bool fallback)
{
    const std::optional<json::IJsonValue> value = FindMember(object, name);
    if (value && value->ValueType() == json::JsonValueType::Boolean) {
        return value->GetBoolean();
    }
    return fallback;
}

// The stored update interval, rounded and kept in the 1 to 10 range. The default when it is missing or not a number.
int IntervalMember(json::JsonObject const& object)
{
    const std::optional<json::IJsonValue> value = FindMember(object, L"update_interval_s");
    if (!value || value->ValueType() != json::JsonValueType::Number) {
        return kIntervalDefault;
    }
    const double number = value->GetNumber();
    if (!std::isfinite(number)) {
        return kIntervalDefault;
    }
    return static_cast<int>(std::clamp(std::round(number), static_cast<double>(kIntervalMin),
                                       static_cast<double>(kIntervalMax)));
}

// True when gpu_tray_mode is per_gpu. A missing or other value is busiest, the default.
bool PerGpuMember(json::JsonObject const& object)
{
    const std::optional<json::IJsonValue> value = FindMember(object, L"gpu_tray_mode");
    if (!value || value->ValueType() != json::JsonValueType::String) {
        return false;
    }
    const winrt::hstring mode = value->GetString();
    return std::wstring_view(mode) == L"per_gpu";
}

// The JSON merge patch that sets one field of settings.json, e.g. {"crisp_icon": true}. The field names and the
// value tokens are plain ASCII, so they are not escaped.
std::string BoolPatch(std::string_view field, bool value)
{
    std::string patch = "{\"";
    patch += field;
    patch += value ? "\": true}" : "\": false}";
    return patch;
}

std::string IntPatch(std::string_view field, int value)
{
    std::string patch = "{\"";
    patch += field;
    patch += "\": ";
    patch += std::to_string(value);
    patch += '}';
    return patch;
}

std::string GpuModePatch(bool perGpu)
{
    return perGpu ? "{\"gpu_tray_mode\": \"per_gpu\"}" : "{\"gpu_tray_mode\": \"busiest\"}";
}

}  // namespace

namespace winrt::VitalisSettings::implementation
{
    GeneralPage::GeneralPage()
    {
        InitializeComponent();

        // Every text comes from the string table (Strings/<locale>/Settings.General.resw).
        PageTitle().Text(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_TITLE));
        GroupHeader().Text(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_GROUP));
        FillRow(StartAtLoginTitle(), StartAtLoginHelp(), StartAtLoginToggle(),
                vitalis::strings::IDS_SETTINGS_GENERAL_START_AT_LOGIN_NAME,
                vitalis::strings::IDS_SETTINGS_GENERAL_START_AT_LOGIN_HELP);
        FillRow(UpdateIntervalTitle(), UpdateIntervalHelp(), UpdateIntervalBox(),
                vitalis::strings::IDS_SETTINGS_GENERAL_UPDATE_INTERVAL_NAME,
                vitalis::strings::IDS_SETTINGS_GENERAL_UPDATE_INTERVAL_HELP);
        UpdateIntervalUnit().Text(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_UPDATE_INTERVAL_UNIT));
        FillRow(CrispIconTitle(), CrispIconHelp(), CrispIconToggle(),
                vitalis::strings::IDS_SETTINGS_GENERAL_CRISP_ICON_NAME,
                vitalis::strings::IDS_SETTINGS_GENERAL_CRISP_ICON_HELP);
        GpuModeTitle().Text(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_GPU_MODE_NAME));
        GpuModeHelp().Text(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_GPU_MODE_HELP));
        GpuBusiestRadio().Content(winrt::box_value(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_GPU_MODE_BUSIEST)));
        GpuPerGpuRadio().Content(winrt::box_value(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_GPU_MODE_PER_GPU)));
        const winrt::hstring perGpuUnavailable = Loc(vitalis::strings::IDS_SETTINGS_GENERAL_GPU_MODE_PER_GPU_UNAVAILABLE);
        GpuPerGpuUnavailable().Text(perGpuUnavailable);
        xaml::Automation::AutomationProperties::SetHelpText(GpuPerGpuRadio(), perGpuUnavailable);

        // The page shows settings.json each time it is shown, so a change saved elsewhere is picked up.
        Loaded([this](auto const&, auto const&) {
            ErrorBar().IsOpen(false);
            ShowStoredSettings();
        });
        StartAtLoginToggle().Toggled([this](auto const&, auto const&) { OnStartAtLoginToggled(); });
        CrispIconToggle().Toggled([this](auto const&, auto const&) { OnCrispIconToggled(); });
        UpdateIntervalBox().ValueChanged([this](xc::NumberBox const&, xc::NumberBoxValueChangedEventArgs const& args) {
            OnUpdateIntervalChanged(args.NewValue());
        });
        GpuBusiestRadio().Checked([this](auto const&, auto const&) { OnGpuModeChecked(false); });
        GpuPerGpuRadio().Checked([this](auto const&, auto const&) { OnGpuModeChecked(true); });
    }

    void GeneralPage::OnCapabilitiesChanged()
    {
        UpdateGpuAvailability();
    }

    bool GeneralPage::EnsureCore()
    {
        if (!core_) {
            // This page keeps its own settings core, created on first use; the other pages keep their own.
            core_ = vitalis::settings::CoreSettings::Create();
        }
        return core_.has_value();
    }

    void GeneralPage::ShowStoredSettings()
    {
        std::optional<json::JsonObject> settings;
        if (EnsureCore()) {
            settings = core_->Get();
        }
        if (!settings) {
            SetAvailable(false);
            ShowErrorMessage(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_ERROR_UNAVAILABLE));
            return;
        }

        SetAvailable(true);
        stored_.startAtLogin = BoolMember(*settings, L"start_at_login", true);
        stored_.crispIcon = BoolMember(*settings, L"crisp_icon", false);
        stored_.updateIntervalS = IntervalMember(*settings);
        stored_.perGpu = PerGpuMember(*settings);

        // The controls take the stored values with their change events suppressed, so nothing is saved back.
        const ScopedFlag populating(populating_, true);
        StartAtLoginToggle().IsOn(stored_.startAtLogin);
        CrispIconToggle().IsOn(stored_.crispIcon);
        UpdateIntervalBox().Value(stored_.updateIntervalS);
        GpuBusiestRadio().IsChecked(!stored_.perGpu);
        GpuPerGpuRadio().IsChecked(stored_.perGpu);
        UpdateGpuAvailability();
    }

    void GeneralPage::SetAvailable(bool available)
    {
        available_ = available;
        StartAtLoginToggle().IsEnabled(available);
        CrispIconToggle().IsEnabled(available);
        UpdateIntervalBox().IsEnabled(available);
        GpuBusiestRadio().IsEnabled(available);
        GpuPerGpuRadio().IsEnabled(available && perGpuSupported_);
    }

    void GeneralPage::UpdateGpuAvailability()
    {
        if (!core_) {
            return;
        }
        // When capabilities.json cannot be read, the last known answer stands, so a read error never disables the option.
        if (const std::optional<vitalis::Capabilities> capabilities = core_->Capabilities()) {
            perGpuSupported_ = capabilities->gpus.size() >= kMinGpusForPerGpu;
        }
        GpuPerGpuUnavailable().Visibility(perGpuSupported_ ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);
        GpuPerGpuRadio().IsEnabled(available_ && perGpuSupported_);
    }

    bool GeneralPage::SavePatch(std::string const& patchJson)
    {
        if (!EnsureCore()) {
            // ShowStoredSettings shows the unavailable message and disables the controls.
            ShowStoredSettings();
            return false;
        }
        const vitalis::settings::UpdateResult result = core_->Update(patchJson);
        if (result.ok) {
            ErrorBar().IsOpen(false);
            return true;
        }
        ShowError(result);
        // A rejected patch leaves the file unchanged, so the controls go back to the stored values.
        ShowStoredSettings();
        return false;
    }

    void GeneralPage::ShowError(vitalis::settings::UpdateResult const& result)
    {
        if (result.status != VT_ERR_VALIDATION) {
            ShowErrorMessage(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_ERROR_SAVE_FAILED));
            return;
        }
        if (result.error && result.error->code == "out_of_range") {
            // The bounds come from the core's error; the interval range is the fallback.
            const long low = std::lround(result.error->min.value_or(static_cast<double>(kIntervalMin)));
            const long high = std::lround(result.error->max.value_or(static_cast<double>(kIntervalMax)));
            const vitalis::NumberStyle& style = vitalis::CurrentNumberStyle();
            std::wstring text = vitalis::settings::Str(vitalis::strings::IDS_SETTINGS_GENERAL_ERROR_OUT_OF_RANGE);
            text = ReplaceToken(text, L"{0}", vitalis::FormatInteger(low, style));
            text = ReplaceToken(text, L"{1}", vitalis::FormatInteger(high, style));
            ShowErrorMessage(winrt::hstring{ text });
            return;
        }
        ShowErrorMessage(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_ERROR_REJECTED));
    }

    void GeneralPage::ShowErrorMessage(winrt::hstring const& message)
    {
        ErrorBar().Title(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_ERROR_TITLE));
        ErrorBar().Message(message);
        ErrorBar().IsOpen(true);
    }

    void GeneralPage::OnStartAtLoginToggled()
    {
        const bool value = StartAtLoginToggle().IsOn();
        if (populating_ || value == stored_.startAtLogin) {
            return;
        }
        if (SavePatch(BoolPatch("start_at_login", value))) {
            stored_.startAtLogin = value;
        }
    }

    void GeneralPage::OnCrispIconToggled()
    {
        const bool value = CrispIconToggle().IsOn();
        if (populating_ || value == stored_.crispIcon) {
            return;
        }
        if (SavePatch(BoolPatch("crisp_icon", value))) {
            stored_.crispIcon = value;
        }
    }

    void GeneralPage::OnUpdateIntervalChanged(double value)
    {
        // NaN while the box is empty: nothing is saved until a number is entered.
        if (populating_ || !std::isfinite(value)) {
            return;
        }
        const int seconds = static_cast<int>(std::clamp(std::round(value), -kPatchLimit, kPatchLimit));
        if (seconds == stored_.updateIntervalS) {
            return;
        }
        if (SavePatch(IntPatch("update_interval_s", seconds))) {
            stored_.updateIntervalS = seconds;
        }
    }

    void GeneralPage::OnGpuModeChecked(bool perGpu)
    {
        if (populating_ || perGpu == stored_.perGpu) {
            return;
        }
        if (SavePatch(GpuModePatch(perGpu))) {
            stored_.perGpu = perGpu;
        }
    }
}
