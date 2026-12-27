// The General page of the settings window. It opens a settings core for each read and each write, so it never works from a
// copy of settings.json that another page has changed since. Each change is written as a minimal JSON merge patch
// (CoreSettings::Update), which validates it, writes it atomically and tells the resident process to reload. The elevated
// mode (ADR 0010) is read and changed through Platform/ElevatedMode.h on background threads.
#include "pch.h"

#include "GeneralPage.xaml.h"
#include "ElevatedModeCard.h"
#include "IconGeometry.h"
#include "Platform/ElevatedMode.h"
#include "Platform/GeneralPageModel.h"
#include "Platform/NumberFormat.h"
#include "Platform/SettingsLayout.h"
#include "Platform/TaskbarSupport.h"
#include "SettingsControls.h"
#include "StringIds.h"
#include "Strings.h"

#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Shapes.h>
#include <winrt/Windows.Data.Json.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#if __has_include("GeneralPage.g.cpp")
#include "GeneralPage.g.cpp"
#endif

namespace {

namespace xaml = winrt::Microsoft::UI::Xaml;
namespace xc = winrt::Microsoft::UI::Xaml::Controls;
namespace json = winrt::Windows::Data::Json;
namespace general = vitalis::general;

// Range and default of update_interval_s (contracts.md, settings.json). The core validates the same range.
constexpr int kIntervalMin = general::kIntervalMinS;
constexpr int kIntervalMax = general::kIntervalMaxS;
constexpr int kIntervalDefault = 1;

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

// The core of one read or one write, created on the UI thread and dropped when the operation ends. A core kept from an
// earlier call would apply a patch to the settings it read back then, and would write those stale values over changes that
// other pages made since (the same rule as OptionalPage's OpenCore).
std::optional<vitalis::settings::CoreSettings> OpenCore()
{
    return vitalis::settings::CoreSettings::Create();
}

// The status code of sensors.cpu_temperature in capabilities.json, read through a new settings core. Empty when the file is
// missing or unreadable, or when the source is not listed (contracts.md, "Capabilities").
std::wstring CpuTemperatureCode()
{
    std::optional<vitalis::settings::CoreSettings> core = OpenCore();
    if (!core) {
        return std::wstring();
    }
    const std::optional<vitalis::Capabilities> capabilities = core->Capabilities();
    if (!capabilities) {
        return std::wstring();
    }
    const auto found = capabilities->sensors.find(L"cpu_temperature");
    return found == capabilities->sensors.end() ? std::wstring() : found->second;
}

// The string id of a key of general::SensorStateKey (Settings.General.resw). Nothing for any other key.
std::optional<unsigned> SensorStateTextId(std::wstring_view key)
{
    if (key == L"settings.general.elevated.sensors.ok") {
        return vitalis::strings::IDS_SETTINGS_GENERAL_ELEVATED_SENSORS_OK;
    }
    if (key == L"settings.general.elevated.sensors.needs_elevation") {
        return vitalis::strings::IDS_SETTINGS_GENERAL_ELEVATED_SENSORS_NEEDS_ELEVATION;
    }
    if (key == L"settings.general.elevated.sensors.driver_missing") {
        return vitalis::strings::IDS_SETTINGS_GENERAL_ELEVATED_SENSORS_DRIVER_MISSING;
    }
    if (key == L"settings.general.elevated.sensors.driver_blocked") {
        return vitalis::strings::IDS_SETTINGS_GENERAL_ELEVATED_SENSORS_DRIVER_BLOCKED;
    }
    if (key == L"settings.general.elevated.sensors.unsupported") {
        return vitalis::strings::IDS_SETTINGS_GENERAL_ELEVATED_SENSORS_UNSUPPORTED;
    }
    if (key == L"settings.general.elevated.sensors.no_sensor") {
        return vitalis::strings::IDS_SETTINGS_GENERAL_ELEVATED_SENSORS_NO_SENSOR;
    }
    return std::nullopt;
}

// Replaces every occurrence of a placeholder such as "{0}" in a localized text with a value.
std::wstring ReplaceToken(std::wstring text, std::wstring_view token, std::wstring const& value)
{
    for (std::size_t at = text.find(token); at != std::wstring::npos; at = text.find(token, at + value.size())) {
        text.replace(at, token.size(), value);
    }
    return text;
}

// The interval as the list shows it: the number in the user's format and the unit, e.g. "5 s" (Settings.General.resw).
winrt::hstring IntervalText(int seconds)
{
    const std::wstring text = ReplaceToken(vitalis::settings::Str(vitalis::strings::IDS_SETTINGS_GENERAL_UPDATE_INTERVAL_SECONDS),
                                           L"{0}", vitalis::FormatInteger(seconds, vitalis::CurrentNumberStyle()));
    return winrt::hstring{ text };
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

// The stored background history interval, truncated and kept in the 1 to 60 range as the core keeps it. The default when it is
// missing or not a finite number (general::StoredHistoryIntervalSeconds).
int HistoryIntervalMember(json::JsonObject const& object)
{
    const std::optional<json::IJsonValue> value = FindMember(object, L"history_interval_s");
    if (!value || value->ValueType() != json::JsonValueType::Number) {
        return general::kHistoryIntervalDefaultS;
    }
    return general::StoredHistoryIntervalSeconds(value->GetNumber());
}

// The stored process rows, rounded and kept in the 1 to 50 range. The default when it is missing or not a number.
int ProcessRowsMember(json::JsonObject const& object)
{
    const std::optional<json::IJsonValue> value = FindMember(object, L"process_rows");
    if (!value || value->ValueType() != json::JsonValueType::Number) {
        return general::kProcessRowsDefault;
    }
    const double number = value->GetNumber();
    if (!std::isfinite(number)) {
        return general::kProcessRowsDefault;
    }
    return static_cast<int>(std::clamp(std::round(number), static_cast<double>(general::kProcessRowsMin),
                                       static_cast<double>(general::kProcessRowsMax)));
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

// True when display_mode is taskbar. A missing or other value is tray, as the core reads a file without the member.
bool TaskbarModeMember(json::JsonObject const& object)
{
    const std::optional<json::IJsonValue> value = FindMember(object, L"display_mode");
    if (!value || value->ValueType() != json::JsonValueType::String) {
        return false;
    }
    const winrt::hstring mode = value->GetString();
    return std::wstring_view(mode) == L"taskbar";
}

// True when taskbar_position is left. A missing or other value is false.
bool TaskbarPositionLeftMember(json::JsonObject const& object)
{
    const std::optional<json::IJsonValue> value = FindMember(object, L"taskbar_position");
    if (!value || value->ValueType() != json::JsonValueType::String) {
        return false;
    }
    const winrt::hstring position = value->GetString();
    return std::wstring_view(position) == L"left";
}

// The application resources resolve the theme keys (SettingsControls.cpp, ElevatedModeCard.cpp). Looked up at each use, so
// a theme change is seen.
xaml::Style StyleOf(xaml::ResourceDictionary const& resources, std::wstring_view key)
{
    return resources.Lookup(winrt::box_value(winrt::hstring{ key })).as<xaml::Style>();
}

// A header icon of a card: a Canvas of 16 view box units holding one path per kind of ink, scaled to the icon size by a
// Viewbox (the pattern of UiIcons.xaml). A stroke takes the width of its own key; a fill takes no width. An empty key
// leaves that path out. The geometries come from IconGeometry.h, the colour from the styles of the page.
xaml::UIElement HeaderIcon(xaml::ResourceDictionary const& resources, std::wstring_view strokeKey,
                           std::wstring_view strokeWidthKey, std::wstring_view fillKey)
{
    xc::Canvas canvas;
    canvas.Width(16);
    canvas.Height(16);
    if (!strokeKey.empty()) {
        xaml::Shapes::Path stroke;
            stroke.Data(vitalis::settings::ui::IconGeometryOf(strokeKey));
        stroke.Style(StyleOf(resources, L"GeneralIconStrokeStyle"));
        stroke.StrokeThickness(vitalis::settings::ui::IconNumberOf(strokeWidthKey));
        canvas.Children().Append(stroke);
    }
    if (!fillKey.empty()) {
        xaml::Shapes::Path fill;
        fill.Data(vitalis::settings::ui::IconGeometryOf(fillKey));
        fill.Style(StyleOf(resources, L"GeneralIconFillStyle"));
        canvas.Children().Append(fill);
    }
    xc::Viewbox viewbox;
    viewbox.Child(canvas);
    return viewbox;
}

// One card of the page: the icon, the header and the description, and the control at the right (SettingsCard).
xc::Border Card(xaml::UIElement const& icon, winrt::hstring const& header, winrt::hstring const& description,
                xaml::UIElement const& control)
{
    vitalis::settings::ui::SettingsCardSpec spec;
    spec.headerIcon = icon;
    spec.headerIconDip = vitalis::kHeaderIconDip;
    spec.header = header;
    spec.description = description;
    spec.control = control;
    return vitalis::settings::ui::MakeSettingsCard(spec);
}

// The accessible name and help of a control. A card is not focusable, so the control carries the name.
void NameControl(xaml::DependencyObject const& control, winrt::hstring const& name, winrt::hstring const& help)
{
    xaml::Automation::AutomationProperties::SetName(control, name);
    xaml::Automation::AutomationProperties::SetHelpText(control, help);
}

// A short line under a card: the caption style of the page (secondary text colour, wrapped), indented to the header text of
// the card above it (NestedIndentDip). It starts collapsed; the caller shows it when it applies.
xc::TextBlock MakeNote(winrt::hstring const& text, xaml::Style const& style)
{
    xc::TextBlock note;
    note.Text(text);
    note.Style(style);
    const double indent = static_cast<double>(vitalis::NestedIndentDip(vitalis::kHeaderIconDip, vitalis::kControlGapDip));
    note.Margin(xaml::Thickness{ indent, 0, 0, 0 });
    note.Visibility(xaml::Visibility::Collapsed);
    return note;
}

// A section title with an optional control at its right, on one row. The title keeps its own margins from
// MakeSectionTitle; the control is centered on the row.
xc::Grid SectionRow(xc::TextBlock const& title, xaml::UIElement const& trailing)
{
    xc::Grid row;
    xc::ColumnDefinition titleColumn;
    titleColumn.Width(xaml::GridLength{ 1, xaml::GridUnitType::Star });
    xc::ColumnDefinition trailingColumn;
    trailingColumn.Width(xaml::GridLength{ 0, xaml::GridUnitType::Auto });
    row.ColumnDefinitions().Append(titleColumn);
    row.ColumnDefinitions().Append(trailingColumn);

    xc::Grid::SetColumn(title, 0);
    title.VerticalAlignment(xaml::VerticalAlignment::Center);
    row.Children().Append(title);
    if (trailing) {
        const auto element = trailing.as<xaml::FrameworkElement>();
        xc::Grid::SetColumn(element, 1);
        element.VerticalAlignment(xaml::VerticalAlignment::Center);
        row.Children().Append(element);
    }
    return row;
}

}  // namespace

namespace winrt::VitalisSettings::implementation
{
    GeneralPage::GeneralPage()
    {
        InitializeComponent();
        BuildLayout();
        // The page shows settings.json and the elevated mode each time it is shown, so a change saved elsewhere is picked up.
        Loaded([this](auto const&, auto const&) { OnLoaded(); });
    }

    void GeneralPage::BuildLayout()
    {
        // The colours of the page come from its own styles (GeneralPage.xaml), so they follow the theme of the page.
        const xaml::ResourceDictionary pageResources = Resources();
        const xaml::Style captionStyle = StyleOf(pageResources, L"GeneralCaptionStyle");

        // The save error bar sits under the title; the user closes it.
        saveBar_ = xc::InfoBar();
        saveBar_.Severity(xc::InfoBarSeverity::Error);
        saveBar_.IsClosable(true);
        saveBar_.IsOpen(false);

        // Startup: start with Windows, the update interval and the background history interval.
        startAtLoginToggle_ = xc::ToggleSwitch();
        NameControl(startAtLoginToggle_, Loc(vitalis::strings::IDS_SETTINGS_GENERAL_START_AT_LOGIN_NAME),
                    Loc(vitalis::strings::IDS_SETTINGS_GENERAL_START_AT_LOGIN_HELP));
        startAtLoginToggle_.Toggled([this](auto const&, auto const&) { OnStartAtLoginToggled(); });

        // Display: the tray icons or the taskbar. The taskbar option is disabled below Windows 11, and the reason
        // is shown under the box.
        taskbarSupported_ = vitalis::IsTaskbarModeSupported(vitalis::CurrentBuild());
        displayBox_ = xc::ComboBox();
        displayBox_.MinWidth(160);
        xc::ComboBoxItem trayItem;
        trayItem.Content(winrt::box_value(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_DISPLAY_TRAY)));
        taskbarItem_ = xc::ComboBoxItem();
        taskbarItem_.Content(winrt::box_value(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_DISPLAY_TASKBAR)));
        displayBox_.Items().Append(trayItem);
        displayBox_.Items().Append(taskbarItem_);
        NameControl(displayBox_, Loc(vitalis::strings::IDS_SETTINGS_GENERAL_DISPLAY_NAME),
                    Loc(vitalis::strings::IDS_SETTINGS_GENERAL_DISPLAY_HELP));
        displayBox_.SelectionChanged([this](auto const&, xc::SelectionChangedEventArgs const&) {
            OnDisplayModeSelected(displayBox_.SelectedIndex());
        });
        displayUnavailable_ = MakeNote(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_DISPLAY_TASKBAR_UNAVAILABLE), captionStyle);
        displayUnavailable_.Visibility(taskbarSupported_ ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);

        // Position: the side of the taskbar the widget is on. UpdatePositionCard decides when it is enabled.
        positionBox_ = xc::ComboBox();
        positionBox_.MinWidth(160);
        xc::ComboBoxItem leftItem;
        leftItem.Content(winrt::box_value(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_POSITION_LEFT)));
        xc::ComboBoxItem rightItem;
        rightItem.Content(winrt::box_value(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_POSITION_RIGHT)));
        positionBox_.Items().Append(leftItem);
        positionBox_.Items().Append(rightItem);
        NameControl(positionBox_, Loc(vitalis::strings::IDS_SETTINGS_GENERAL_POSITION_NAME),
                    Loc(vitalis::strings::IDS_SETTINGS_GENERAL_POSITION_HELP));
        positionBox_.SelectionChanged([this](auto const&, xc::SelectionChangedEventArgs const&) {
            OnPositionSelected(positionBox_.SelectedIndex());
        });
        positionNote_ = MakeNote(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_POSITION_NEEDS_CENTERED), captionStyle);

        intervalBox_ = xc::ComboBox();
        intervalBox_.MinWidth(160);
        NameControl(intervalBox_, Loc(vitalis::strings::IDS_SETTINGS_GENERAL_UPDATE_INTERVAL_NAME),
                    Loc(vitalis::strings::IDS_SETTINGS_GENERAL_UPDATE_INTERVAL_HELP));
        intervalBox_.SelectionChanged([this](auto const&, xc::SelectionChangedEventArgs const&) {
            OnIntervalSelected(intervalBox_.SelectedIndex());
        });

        historyIntervalBox_ = xc::ComboBox();
        historyIntervalBox_.MinWidth(160);
        NameControl(historyIntervalBox_, Loc(vitalis::strings::IDS_SETTINGS_GENERAL_HISTORY_INTERVAL_NAME),
                    Loc(vitalis::strings::IDS_SETTINGS_GENERAL_HISTORY_INTERVAL_HELP));
        historyIntervalBox_.SelectionChanged([this](auto const&, xc::SelectionChangedEventArgs const&) {
            OnHistoryIntervalSelected(historyIntervalBox_.SelectedIndex());
        });

        // Listed processes: a whole number of processes per panel card, 1 to 50. Other input is refused (OnProcessRowsChanged).
        processRowsBox_ = xc::NumberBox();
        processRowsBox_.MinWidth(160);
        processRowsBox_.Minimum(static_cast<double>(general::kProcessRowsMin));
        processRowsBox_.Maximum(static_cast<double>(general::kProcessRowsMax));
        processRowsBox_.SmallChange(1.0);
        processRowsBox_.SpinButtonPlacementMode(xc::NumberBoxSpinButtonPlacementMode::Compact);
        NameControl(processRowsBox_, Loc(vitalis::strings::IDS_SETTINGS_GENERAL_PROCESS_ROWS_NAME),
                    Loc(vitalis::strings::IDS_SETTINGS_GENERAL_PROCESS_ROWS_HELP));
        processRowsBox_.ValueChanged([this](xc::NumberBox const&, xc::NumberBoxValueChangedEventArgs const& args) {
            OnProcessRowsChanged(args.NewValue());
        });

        resetButton_ = xc::Button();
        resetButton_.Content(winrt::box_value(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_RESET_NAME)));
        NameControl(resetButton_, Loc(vitalis::strings::IDS_SETTINGS_GENERAL_RESET_NAME),
                    Loc(vitalis::strings::IDS_SETTINGS_GENERAL_RESET_HELP));
        resetButton_.Click([this](auto const&, auto const&) { OnResetClicked(); });

        // Tray: the GPU tray mode, and the crisp icon. The per-GPU option is disabled with fewer than two GPUs.
        gpuModeBox_ = xc::ComboBox();
        gpuModeBox_.MinWidth(160);
        xc::ComboBoxItem busiestItem;
        busiestItem.Content(winrt::box_value(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_GPU_MODE_BUSIEST)));
        perGpuItem_ = xc::ComboBoxItem();
        perGpuItem_.Content(winrt::box_value(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_GPU_MODE_PER_GPU)));
        gpuModeBox_.Items().Append(busiestItem);
        gpuModeBox_.Items().Append(perGpuItem_);
        NameControl(gpuModeBox_, Loc(vitalis::strings::IDS_SETTINGS_GENERAL_GPU_MODE_NAME),
                    Loc(vitalis::strings::IDS_SETTINGS_GENERAL_GPU_MODE_HELP));
        gpuModeBox_.SelectionChanged([this](auto const&, xc::SelectionChangedEventArgs const&) {
            OnGpuModeSelected(gpuModeBox_.SelectedIndex());
        });
        gpuModeUnavailable_ = MakeNote(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_GPU_MODE_PER_GPU_UNAVAILABLE), captionStyle);

        crispIconToggle_ = xc::ToggleSwitch();
        NameControl(crispIconToggle_, Loc(vitalis::strings::IDS_SETTINGS_GENERAL_CRISP_ICON_NAME),
                    Loc(vitalis::strings::IDS_SETTINGS_GENERAL_CRISP_ICON_HELP));
        crispIconToggle_.Toggled([this](auto const&, auto const&) { OnCrispIconToggled(); });

        // Administrator mode: the state is read when the page loads, so the switch starts off and disabled until then.
        elevatedBar_ = xc::InfoBar();
        elevatedBar_.IsClosable(true);
        elevatedBar_.IsOpen(false);
        elevated_ = vitalis::settings::ui::MakeElevatedModeControl(
            Loc(vitalis::strings::IDS_SETTINGS_GENERAL_ELEVATED_NAME),
            Loc(vitalis::strings::IDS_SETTINGS_GENERAL_ELEVATED_DESCRIPTION),
            Loc(vitalis::strings::IDS_SETTINGS_GENERAL_ELEVATED_WORKING));
        elevated_.toggle.IsEnabled(false);
        elevated_.toggle.Toggled([this](auto const&, auto const&) { OnElevatedToggled(); });
        elevatedOffNote_ = MakeNote(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_ELEVATED_OFF_NOTE), captionStyle);
        // The sensor state line sits under the switch; its text comes from ShowSensorState once the page has read capabilities.
        sensorNote_ = MakeNote(winrt::hstring{}, captionStyle);

        // The cards, in the order of the page. Each section title has 24 DIP above it with the card gap of the page.
        std::vector<xaml::UIElement> children;
        children.push_back(vitalis::settings::ui::MakePageTitle(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_TITLE)));
        children.push_back(saveBar_);
        children.push_back(SectionRow(vitalis::settings::ui::MakeSectionTitle(
                                          Loc(vitalis::strings::IDS_SETTINGS_GENERAL_SECTION_STARTUP)),
                                      resetButton_));
        children.push_back(Card(HeaderIcon(pageResources, L"", L"", L"Icon.Power"),
                                Loc(vitalis::strings::IDS_SETTINGS_GENERAL_START_AT_LOGIN_NAME),
                                Loc(vitalis::strings::IDS_SETTINGS_GENERAL_START_AT_LOGIN_HELP), startAtLoginToggle_));
        children.push_back(Card(HeaderIcon(pageResources, L"", L"", L"UiIcon.ui.display"),
                                Loc(vitalis::strings::IDS_SETTINGS_GENERAL_DISPLAY_NAME),
                                Loc(vitalis::strings::IDS_SETTINGS_GENERAL_DISPLAY_HELP), displayBox_));
        children.push_back(displayUnavailable_);
        children.push_back(Card(HeaderIcon(pageResources, L"", L"", L"UiIcon.ui.position"),
                                Loc(vitalis::strings::IDS_SETTINGS_GENERAL_POSITION_NAME),
                                Loc(vitalis::strings::IDS_SETTINGS_GENERAL_POSITION_HELP), positionBox_));
        children.push_back(positionNote_);
        children.push_back(Card(HeaderIcon(pageResources, L"Icon.Clock", L"Icon.Clock.StrokeWidth", L""),
                                Loc(vitalis::strings::IDS_SETTINGS_GENERAL_UPDATE_INTERVAL_NAME),
                                Loc(vitalis::strings::IDS_SETTINGS_GENERAL_UPDATE_INTERVAL_HELP), intervalBox_));
        children.push_back(Card(HeaderIcon(pageResources, L"Icon.Clock", L"Icon.Clock.StrokeWidth", L""),
                                Loc(vitalis::strings::IDS_SETTINGS_GENERAL_HISTORY_INTERVAL_NAME),
                                Loc(vitalis::strings::IDS_SETTINGS_GENERAL_HISTORY_INTERVAL_HELP), historyIntervalBox_));
        children.push_back(Card(HeaderIcon(pageResources, L"", L"", L"UiIcon.ui.list"),
                                Loc(vitalis::strings::IDS_SETTINGS_GENERAL_PROCESS_ROWS_NAME),
                                Loc(vitalis::strings::IDS_SETTINGS_GENERAL_PROCESS_ROWS_HELP), processRowsBox_));
        children.push_back(vitalis::settings::ui::MakeSectionTitle(
            Loc(vitalis::strings::IDS_SETTINGS_GENERAL_SECTION_TRAY)));
        children.push_back(Card(HeaderIcon(pageResources, L"Icon.Gpu.Stroke", L"Icon.Gpu.StrokeWidth", L"Icon.Gpu.Fill"),
                                Loc(vitalis::strings::IDS_SETTINGS_GENERAL_GPU_MODE_NAME),
                                Loc(vitalis::strings::IDS_SETTINGS_GENERAL_GPU_MODE_HELP), gpuModeBox_));
        children.push_back(gpuModeUnavailable_);
        children.push_back(Card(HeaderIcon(pageResources, L"", L"", L"UiIcon.ui.pixel"),
                                Loc(vitalis::strings::IDS_SETTINGS_GENERAL_CRISP_ICON_NAME),
                                Loc(vitalis::strings::IDS_SETTINGS_GENERAL_CRISP_ICON_HELP), crispIconToggle_));
        children.push_back(vitalis::settings::ui::MakeSectionTitle(
            Loc(vitalis::strings::IDS_SETTINGS_GENERAL_SECTION_ELEVATED)));
        children.push_back(elevatedBar_);
        children.push_back(Card(HeaderIcon(pageResources, L"Icon.Network", L"Icon.Network.StrokeWidth", L""),
                                Loc(vitalis::strings::IDS_SETTINGS_GENERAL_ELEVATED_NAME),
                                Loc(vitalis::strings::IDS_SETTINGS_GENERAL_ELEVATED_DESCRIPTION), elevated_.panel));
        children.push_back(sensorNote_);
        children.push_back(elevatedOffNote_);
        Content(vitalis::settings::ui::MakeSettingsPage(children));
    }

    void GeneralPage::OnLoaded()
    {
        saveBar_.IsOpen(false);
        ShowStoredSettings();
        ReadElevatedState();
    }

    void GeneralPage::OnCapabilitiesChanged()
    {
        UpdateGpuAvailability();
    }

    void GeneralPage::OnWindowActivated()
    {
        // The taskbar alignment may have changed in Windows Settings while the window was in the background.
        UpdatePositionCard();
    }

    void GeneralPage::ShowStoredSettings()
    {
        std::optional<json::JsonObject> settings;
        if (std::optional<vitalis::settings::CoreSettings> core = OpenCore()) {
            settings = core->Get();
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
        stored_.historyIntervalS = HistoryIntervalMember(*settings);
        stored_.processRows = ProcessRowsMember(*settings);
        stored_.perGpu = PerGpuMember(*settings);
        stored_.taskbarMode = TaskbarModeMember(*settings);
        stored_.positionLeft = TaskbarPositionLeftMember(*settings);

        // The controls take the stored values with their change events suppressed, so nothing is saved back.
        const ScopedFlag populating(populating_, true);
        startAtLoginToggle_.IsOn(stored_.startAtLogin);
        crispIconToggle_.IsOn(stored_.crispIcon);
        // Below Windows 11 the taskbar item is disabled and the tray item is selected. The stored value is left as it is.
        displayBox_.SelectedIndex(general::DisplayItemIndex(stored_.taskbarMode, taskbarSupported_));
        positionBox_.SelectedIndex(general::PositionItemIndex(stored_.positionLeft));
        PopulateIntervalChoices(stored_.updateIntervalS);
        PopulateHistoryIntervalChoices(stored_.historyIntervalS);
        ShowProcessRows(stored_.processRows);
        gpuModeBox_.SelectedIndex(general::GpuModeIndex(stored_.perGpu));
        UpdateGpuAvailability();
        UpdatePositionCard();
    }

    void GeneralPage::PopulateIntervalChoices(int storedSeconds)
    {
        const ScopedFlag populating(populating_, true);
        // The ComboBox must not be rebuilt inside its own SelectionChanged event: a rejected patch reloads the stored values
        // there. A list that still matches the stored value is kept, and only the selection moves.
        const bool sameList = !general::NeedsRepopulate(intervalChoices_, storedSeconds) &&
                              static_cast<std::size_t>(intervalBox_.Items().Size()) == intervalChoices_.size();
        if (sameList) {
            intervalBox_.SelectedIndex(general::SelectedIntervalIndex(storedSeconds));
            return;
        }

        intervalChoices_ = general::IntervalChoices(storedSeconds);
        intervalBox_.Items().Clear();
        for (const int seconds : intervalChoices_) {
            xc::ComboBoxItem item;
            item.Content(winrt::box_value(IntervalText(seconds)));
            intervalBox_.Items().Append(item);
        }
        intervalBox_.SelectedIndex(general::SelectedIntervalIndex(storedSeconds));
    }

    void GeneralPage::PopulateHistoryIntervalChoices(int storedSeconds)
    {
        const ScopedFlag populating(populating_, true);
        // Same rule as PopulateIntervalChoices: the list is not rebuilt inside its own SelectionChanged event. A list that
        // still matches the stored value is kept, and only the selection moves.
        const bool sameList = !general::NeedsHistoryRepopulate(historyIntervalChoices_, storedSeconds) &&
                              static_cast<std::size_t>(historyIntervalBox_.Items().Size()) == historyIntervalChoices_.size();
        if (sameList) {
            historyIntervalBox_.SelectedIndex(general::SelectedHistoryIntervalIndex(storedSeconds));
            return;
        }

        historyIntervalChoices_ = general::HistoryIntervalChoices(storedSeconds);
        historyIntervalBox_.Items().Clear();
        for (const int seconds : historyIntervalChoices_) {
            xc::ComboBoxItem item;
            item.Content(winrt::box_value(IntervalText(seconds)));
            historyIntervalBox_.Items().Append(item);
        }
        historyIntervalBox_.SelectedIndex(general::SelectedHistoryIntervalIndex(storedSeconds));
    }

    void GeneralPage::ShowProcessRows(int rows)
    {
        const ScopedFlag populating(populating_, true);
        processRowsBox_.Value(static_cast<double>(rows));
    }

    void GeneralPage::SetAvailable(bool available)
    {
        available_ = available;
        startAtLoginToggle_.IsEnabled(available);
        displayBox_.IsEnabled(available);
        crispIconToggle_.IsEnabled(available);
        intervalBox_.IsEnabled(available);
        historyIntervalBox_.IsEnabled(available);
        processRowsBox_.IsEnabled(available);
        gpuModeBox_.IsEnabled(available);
        resetButton_.IsEnabled(available);
        perGpuItem_.IsEnabled(available && perGpuSupported_);
        taskbarItem_.IsEnabled(available && taskbarSupported_);
        UpdatePositionCard();
    }

    void GeneralPage::UpdateGpuAvailability()
    {
        // The GPU count is read again on every call. A missing or unreadable capabilities.json is unknown: the option stays
        // enabled and no note is shown. A file that was read before and cannot be read now is unknown too, so it does not keep
        // the last answer.
        std::optional<std::size_t> gpuCount;
        if (std::optional<vitalis::settings::CoreSettings> core = OpenCore()) {
            if (const std::optional<vitalis::Capabilities> capabilities = core->Capabilities()) {
                gpuCount = capabilities->gpus.size();
            }
        }
        perGpuSupported_ = general::PerGpuSupported(gpuCount);
        gpuModeUnavailable_.Visibility(perGpuSupported_ ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);
        perGpuItem_.IsEnabled(available_ && perGpuSupported_);
    }

    void GeneralPage::UpdatePositionCard()
    {
        // The position applies to the taskbar widget only. A centered taskbar lets the widget sit at either end; on a
        // left-aligned taskbar the box is disabled and the note says why.
        const bool shown = stored_.taskbarMode && taskbarSupported_;
        const bool centered = vitalis::IsTaskbarCentered(vitalis::ReadTaskbarRegistryValues().alignment);
        const general::PositionCardState state = general::PositionCardStateFor(shown, centered);
        positionBox_.IsEnabled(available_ && state.enabled);
        positionNote_.Visibility(state.noteShown ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
    }

    bool GeneralPage::SavePatch(std::string const& patchJson)
    {
        std::optional<vitalis::settings::CoreSettings> core = OpenCore();
        if (!core) {
            // ShowStoredSettings shows the unavailable message and disables the controls.
            ShowStoredSettings();
            return false;
        }
        const vitalis::settings::UpdateResult result = core->Update(patchJson);
        if (result.ok) {
            saveBar_.IsOpen(false);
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
        saveBar_.Title(Loc(vitalis::strings::IDS_SETTINGS_GENERAL_ERROR_TITLE));
        saveBar_.Message(message);
        saveBar_.IsOpen(true);
    }

    void GeneralPage::OnStartAtLoginToggled()
    {
        const bool value = startAtLoginToggle_.IsOn();
        if (populating_ || value == stored_.startAtLogin) {
            return;
        }
        if (SavePatch(general::BoolPatch("start_at_login", value))) {
            stored_.startAtLogin = value;
        }
    }

    void GeneralPage::OnCrispIconToggled()
    {
        const bool value = crispIconToggle_.IsOn();
        if (populating_ || value == stored_.crispIcon) {
            return;
        }
        if (SavePatch(general::BoolPatch("crisp_icon", value))) {
            stored_.crispIcon = value;
        }
    }

    void GeneralPage::OnIntervalSelected(int index)
    {
        if (populating_) {
            return;
        }
        const int seconds = general::IntervalAt(intervalChoices_, index);
        if (seconds < 0 || seconds == stored_.updateIntervalS) {
            return;
        }
        if (SavePatch(general::IntervalPatch(seconds))) {
            stored_.updateIntervalS = seconds;
            // Clearing the list inside its own SelectionChanged event can fault the ComboBox, so the list is filled again after
            // this handler returns. A list that already shows the stored value is left alone. Once another value is stored, a
            // stored value outside the fixed choices is no longer listed.
            if (general::NeedsRepopulate(intervalChoices_, seconds)) {
                const auto strong = get_strong();
                DispatcherQueue().TryEnqueue([strong, seconds] { strong->PopulateIntervalChoices(seconds); });
            }
        }
    }

    void GeneralPage::OnHistoryIntervalSelected(int index)
    {
        if (populating_) {
            return;
        }
        const int seconds = general::HistoryIntervalAt(historyIntervalChoices_, index);
        if (seconds < 0 || seconds == stored_.historyIntervalS) {
            return;
        }
        if (SavePatch(general::HistoryIntervalPatch(seconds))) {
            stored_.historyIntervalS = seconds;
            // Same rule as OnIntervalSelected: a list that no longer shows the stored value is filled again after this handler
            // returns, not inside its own SelectionChanged event.
            if (general::NeedsHistoryRepopulate(historyIntervalChoices_, seconds)) {
                const auto strong = get_strong();
                DispatcherQueue().TryEnqueue([strong, seconds] { strong->PopulateHistoryIntervalChoices(seconds); });
            }
        }
    }

    void GeneralPage::OnProcessRowsChanged(double value)
    {
        if (populating_) {
            return;
        }
        if (!general::ProcessRowsInRange(value)) {
            // An empty, fractional or out-of-range entry is not saved. The stored count goes back into the box after this
            // handler returns, so the box is not written inside its own ValueChanged event.
            const auto strong = get_strong();
            const int stored = stored_.processRows;
            DispatcherQueue().TryEnqueue([strong, stored] { strong->ShowProcessRows(stored); });
            return;
        }
        const int rows = static_cast<int>(value);
        if (rows == stored_.processRows) {
            return;
        }
        if (SavePatch(general::ProcessRowsPatch(rows))) {
            stored_.processRows = rows;
        }
    }

    void GeneralPage::OnGpuModeSelected(int index)
    {
        if (populating_) {
            return;
        }
        const bool perGpu = general::GpuModeIsPerGpu(index);
        if (perGpu == stored_.perGpu) {
            return;
        }
        if (SavePatch(general::GpuModePatch(perGpu))) {
            stored_.perGpu = perGpu;
        }
    }

    void GeneralPage::OnDisplayModeSelected(int index)
    {
        if (populating_) {
            return;
        }
        const bool taskbar = index == general::kDisplayTaskbarIndex;
        if (taskbar == stored_.taskbarMode) {
            return;
        }
        if (SavePatch(general::DisplayModePatch(taskbar))) {
            stored_.taskbarMode = taskbar;
            UpdatePositionCard();
        }
    }

    void GeneralPage::OnPositionSelected(int index)
    {
        if (populating_ || index < 0) {
            return;
        }
        const bool left = index == general::kPositionLeftIndex;
        if (left == stored_.positionLeft) {
            return;
        }
        if (SavePatch(general::TaskbarPositionPatch(left))) {
            stored_.positionLeft = left;
        }
    }

    void GeneralPage::OnResetClicked()
    {
        // A rejected patch has shown its error and reloaded the controls. A saved reset reloads them to the defaults.
        if (SavePatch(general::ResetGeneralPatch())) {
            ShowStoredSettings();
        }
    }

    winrt::fire_and_forget GeneralPage::ReadElevatedState()
    {
        // The page stays alive while the query runs.
        const auto strong = get_strong();
        winrt::apartment_context uiThread;
        co_await winrt::resume_background();
        const bool installed = vitalis::elevated::QueryElevationState().taskInstalled;
        // The sensor state is read with the elevated state, from capabilities.json through a settings core.
        const std::wstring sensorCode = CpuTemperatureCode();
        co_await uiThread;
        // A request in progress or an open confirmation owns the switch; its result sets the state.
        if (!elevatedBusy_ && !confirming_) {
            ShowElevatedInstalled(installed);
        }
        ShowSensorState(sensorCode);
    }

    void GeneralPage::ShowElevatedInstalled(bool installed)
    {
        {
            const ScopedFlag populating(populating_, true);
            elevated_.toggle.IsOn(installed);
        }
        elevated_.toggle.IsEnabled(true);
        UpdateElevatedNote();
    }

    void GeneralPage::OnElevatedToggled()
    {
        if (populating_ || elevatedBusy_ || confirming_) {
            return;
        }
        ConfirmElevatedChange(elevated_.toggle.IsOn());
    }

    winrt::fire_and_forget GeneralPage::ConfirmElevatedChange(bool enable)
    {
        const auto strong = get_strong();
        confirming_ = true;

        xc::TextBlock body;
        body.Text(Loc(enable ? vitalis::strings::IDS_SETTINGS_GENERAL_ELEVATED_ENABLE_BODY
                             : vitalis::strings::IDS_SETTINGS_GENERAL_ELEVATED_DISABLE_BODY));
        body.TextWrapping(xaml::TextWrapping::Wrap);

        xc::ContentDialog dialog;
        dialog.XamlRoot(XamlRoot());
        dialog.Title(winrt::box_value(Loc(enable ? vitalis::strings::IDS_SETTINGS_GENERAL_ELEVATED_ENABLE_TITLE
                                                 : vitalis::strings::IDS_SETTINGS_GENERAL_ELEVATED_DISABLE_TITLE)));
        dialog.Content(body);
        dialog.PrimaryButtonText(Loc(vitalis::strings::IDS_SETTINGS_WINDOW_DIALOG_CONTINUE));
        dialog.CloseButtonText(Loc(vitalis::strings::IDS_SETTINGS_WINDOW_DIALOG_CANCEL));
        dialog.DefaultButton(xc::ContentDialogButton::Primary);

        xc::ContentDialogResult answer = xc::ContentDialogResult::None;
        try {
            answer = co_await dialog.ShowAsync();
        }
        catch (winrt::hresult_error const&) {
            // The dialog could not be shown: no change is made.
            answer = xc::ContentDialogResult::None;
        }
        confirming_ = false;

        if (answer == xc::ContentDialogResult::Primary) {
            RunElevatedChange(enable);
            co_return;
        }
        // Declined or closed: the switch goes back to the stored state, without a message.
        const ScopedFlag populating(populating_, true);
        elevated_.toggle.IsOn(!enable);
    }

    winrt::fire_and_forget GeneralPage::RunElevatedChange(bool enable)
    {
        const auto strong = get_strong();
        elevatedBusy_ = true;
        vitalis::settings::ui::SetElevatedModeBusy(elevated_, true);

        winrt::apartment_context uiThread;
        vitalis::elevated::ElevatedResult result;
        result.status = vitalis::elevated::ElevatedResult::Status::Failed;
        result.exitCode = vitalis::elevated::kExitNotStarted;
        co_await winrt::resume_background();
        try {
            // The request blocks up to 60 s while the Windows prompt is open, so it runs off the UI thread.
            result = enable ? vitalis::elevated::RequestEnableElevatedMode() : vitalis::elevated::RequestDisableElevatedMode();
        }
        catch (...) {
            // A failure is reported as the start failure, never left spinning.
            result.status = vitalis::elevated::ElevatedResult::Status::Failed;
            result.exitCode = vitalis::elevated::kExitNotStarted;
        }
        co_await uiThread;

        elevatedBusy_ = false;
        vitalis::settings::ui::SetElevatedModeBusy(elevated_, false);
        ShowElevatedOutcome(general::ElevatedOutcomeFor(enable, result));
    }

    void GeneralPage::ShowElevatedOutcome(vitalis::general::ElevatedOutcome const& outcome)
    {
        {
            const ScopedFlag populating(populating_, true);
            elevated_.toggle.IsOn(outcome.toggleOn);
        }
        ShowElevatedNotice(outcome);
        UpdateElevatedNote();
    }

    void GeneralPage::ShowElevatedNotice(vitalis::general::ElevatedOutcome const& outcome)
    {
        winrt::hstring message;
        switch (outcome.notice) {
        case general::ElevatedNotice::Enabled:
            message = Loc(vitalis::strings::IDS_SETTINGS_GENERAL_ELEVATED_ENABLED);
            break;
        case general::ElevatedNotice::Disabled:
            message = Loc(vitalis::strings::IDS_SETTINGS_GENERAL_ELEVATED_DISABLED);
            break;
        case general::ElevatedNotice::Cancelled:
            message = Loc(vitalis::strings::IDS_SETTINGS_GENERAL_ELEVATED_CANCELLED);
            break;
        case general::ElevatedNotice::Failed: {
            const std::wstring text = ReplaceToken(
                vitalis::settings::Str(vitalis::strings::IDS_SETTINGS_GENERAL_ELEVATED_FAILED), L"{0}",
                vitalis::FormatInteger(static_cast<std::int64_t>(outcome.exitCode), vitalis::CurrentNumberStyle()));
            message = winrt::hstring{ text };
            break;
        }
        }

        switch (outcome.severity) {
        case general::NoticeSeverity::Success:
            elevatedBar_.Severity(xc::InfoBarSeverity::Success);
            break;
        case general::NoticeSeverity::Informational:
            elevatedBar_.Severity(xc::InfoBarSeverity::Informational);
            break;
        case general::NoticeSeverity::Error:
            elevatedBar_.Severity(xc::InfoBarSeverity::Error);
            break;
        }
        elevatedBar_.Title(message);
        elevatedBar_.IsOpen(true);
    }

    void GeneralPage::UpdateElevatedNote()
    {
        // The note explains the switch when it is off; it is not needed while the mode is on.
        elevatedOffNote_.Visibility(elevated_.toggle.IsOn() ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);
    }

    void GeneralPage::ShowSensorState(std::wstring const& code)
    {
        // An empty or unknown code, or a key without a text, hides the line.
        const std::optional<unsigned> id = SensorStateTextId(general::SensorStateKey(code));
        if (!id) {
            sensorNote_.Visibility(xaml::Visibility::Collapsed);
            return;
        }
        sensorNote_.Text(Loc(*id));
        sensorNote_.Visibility(xaml::Visibility::Visible);
    }
}
