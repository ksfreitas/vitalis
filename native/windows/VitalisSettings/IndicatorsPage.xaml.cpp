#include "pch.h"

#include "IndicatorsPage.xaml.h"
#include "CoreSettings.h"
#include "IndicatorsModel.h"
#include "IndicatorsPreview.h"
#include "Platform/NumberFormat.h"
#include "Platform/Strings.h"
#include "Platform/Tokens.h"
#include "StringIds.h"
#include "Strings.h"

#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <utility>

#if __has_include("IndicatorsPage.g.cpp")
#include "IndicatorsPage.g.cpp"
#endif

namespace winrt::VitalisSettings::implementation
{
    namespace {
        namespace xaml = winrt::Microsoft::UI::Xaml;
        namespace xc = winrt::Microsoft::UI::Xaml::Controls;
        namespace json = winrt::Windows::Data::Json;
        namespace settings = vitalis::settings;

        // The style values of the ComboBox, in item order: the windows_styles() of the catalog (contracts.md).
        constexpr std::string_view kStyles[] = { "number", "bar", "columns" };
        constexpr unsigned kStyleNames[] = {
            vitalis::strings::IDS_SETTINGS_INDICATORS_STYLE_NUMBER,
            vitalis::strings::IDS_SETTINGS_INDICATORS_STYLE_BAR,
            vitalis::strings::IDS_SETTINGS_INDICATORS_STYLE_COLUMNS,
        };

        // Text of a string id, as the window's language selects it.
        winrt::hstring Localized(unsigned id)
        {
            return winrt::hstring{ settings::Str(id) };
        }

        std::wstring Wide(unsigned id)
        {
            return settings::Str(id);
        }

        // A string id with its {0} replaced by name, for example the accessible name of a button.
        winrt::hstring Named(unsigned id, std::wstring const& name)
        {
            return winrt::hstring{ settings::FormatText(Wide(id), { name }) };
        }

        // Theme resources of the window, looked up the way TelaViva's SettingRow does, so rows follow light, dark and
        // high contrast without a palette of their own.
        xaml::Media::Brush ThemeBrush(std::wstring_view key)
        {
            return xaml::Application::Current().Resources().Lookup(winrt::box_value(winrt::hstring{ key })).as<xaml::Media::Brush>();
        }

        xaml::Style ThemeStyle(std::wstring_view key)
        {
            return xaml::Application::Current().Resources().Lookup(winrt::box_value(winrt::hstring{ key })).as<xaml::Style>();
        }

        // The taskbar colors of the swatches are fixed, not the theme of the app: the preview shows both taskbars.
        winrt::Windows::UI::Color ToColor(vitalis::tokens::Rgba const& color)
        {
            return winrt::Windows::UI::Color{ color.a, color.r, color.g, color.b };
        }

        // The name of an indicator. A disk shows its slot, since its label is chosen in the Disks page.
        std::wstring IndicatorName(std::string_view id, settings::IndicatorPolicy const& policy)
        {
            if (const auto slot = settings::DiskSlotOf(id)) {
                return settings::FormatText(Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_NAME_DISK_SLOT),
                                            { Wide(policy.nameId), std::to_wstring(*slot) });
            }
            return Wide(policy.nameId);
        }

        // Header of a threshold box, e.g. "Warning (%)" or "Critical, at or below (degrees C)".
        std::wstring ThresholdHeader(settings::IndicatorPolicy const& policy, bool warning)
        {
            unsigned label = 0;
            if (warning) {
                label = policy.inverted ? vitalis::strings::IDS_SETTINGS_INDICATORS_WARNING_LOW
                                        : vitalis::strings::IDS_SETTINGS_INDICATORS_WARNING;
            } else {
                label = policy.inverted ? vitalis::strings::IDS_SETTINGS_INDICATORS_CRITICAL_LOW
                                        : vitalis::strings::IDS_SETTINGS_INDICATORS_CRITICAL;
            }
            const unsigned unit = policy.maxThreshold > 100.0 ? vitalis::strings::IDS_SETTINGS_INDICATORS_UNIT_CELSIUS
                                                              : vitalis::strings::IDS_SETTINGS_INDICATORS_UNIT_PERCENT;
            return settings::FormatText(Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_THRESHOLD), { Wide(label), Wide(unit) });
        }

        int StyleIndex(std::string_view style)
        {
            for (std::size_t i = 0; i < std::size(kStyles); ++i) {
                if (kStyles[i] == style) {
                    return static_cast<int>(i);
                }
            }
            return 0;
        }

        // The "indicators" array of a settings object, or an empty array when it has none.
        json::JsonArray ArrayOf(json::JsonObject const& object, winrt::hstring const& name)
        {
            if (object.HasKey(name)) {
                return object.GetNamedArray(name);
            }
            return json::JsonArray{};
        }

        // Position of an indicator in the array, or nullopt.
        std::optional<std::uint32_t> IndexOfId(json::JsonArray const& indicators, std::string_view id)
        {
            for (std::uint32_t i = 0; i < indicators.Size(); ++i) {
                if (settings::ReadIndicator(indicators.GetObjectAt(i)).id == id) {
                    return i;
                }
            }
            return std::nullopt;
        }

        // The index and member of a validation field path such as "indicators[2].warn". Nullopt for any other path.
        struct FieldPath {
            std::size_t index = 0;
            std::string member;
        };

        std::optional<FieldPath> ParseFieldPath(std::string_view field)
        {
            constexpr std::string_view prefix = "indicators[";
            if (field.substr(0, prefix.size()) != prefix) {
                return std::nullopt;
            }
            std::size_t pos = prefix.size();
            std::size_t index = 0;
            bool digits = false;
            while (pos < field.size() && field[pos] >= '0' && field[pos] <= '9') {
                index = index * 10 + static_cast<std::size_t>(field[pos] - '0');
                digits = true;
                ++pos;
                if (index > 1000000) {
                    return std::nullopt;
                }
            }
            if (!digits || field.substr(pos, 2) != "].") {
                return std::nullopt;
            }
            return FieldPath{ index, std::string(field.substr(pos + 2)) };
        }

        // Raises a counter for the scope of the object, so that the page's own control changes are not written back.
        class QuietScope {
        public:
            explicit QuietScope(int& counter) : counter_(counter)
            {
                ++counter_;
            }
            ~QuietScope()
            {
                --counter_;
            }
            QuietScope(const QuietScope&) = delete;
            QuietScope& operator=(const QuietScope&) = delete;

        private:
            int& counter_;
        };

        xc::ToggleSwitch MakeToggle(winrt::hstring const& header, winrt::hstring const& accessibleName)
        {
            xc::ToggleSwitch toggle;
            toggle.Header(winrt::box_value(header));
            toggle.OnContent(winrt::box_value(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_ON)));
            toggle.OffContent(winrt::box_value(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_OFF)));
            // The default template reserves a wide track, which would crowd the row.
            toggle.MinWidth(0);
            xaml::Automation::AutomationProperties::SetName(toggle, accessibleName);
            return toggle;
        }

        xc::NumberBox MakeThresholdBox(winrt::hstring const& header, winrt::hstring const& accessibleName, double maximum)
        {
            xc::NumberBox box;
            box.Header(winrt::box_value(header));
            box.Minimum(0.0);
            box.Maximum(maximum);
            box.SmallChange(1.0);
            box.LargeChange(10.0);
            box.SpinButtonPlacementMode(xc::NumberBoxSpinButtonPlacementMode::Compact);
            box.Width(150);
            xaml::Automation::AutomationProperties::SetName(box, accessibleName);
            return box;
        }
    }

    IndicatorsPage::IndicatorsPage()
    {
        InitializeComponent();

        TitleText().Text(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_TITLE));
        PreviewHeading().Text(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_PREVIEW_HEADING));
        LightCaption().Text(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_PREVIEW_LIGHT));
        DarkCaption().Text(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_PREVIEW_DARK));
        PreviewEmpty().Text(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_PREVIEW_EMPTY));
        ListHeading().Text(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_LIST_HEADING));
        LightSwatch().Background(xaml::Media::SolidColorBrush{ ToColor(vitalis::tokens::kLight.kTaskbar) });
        DarkSwatch().Background(xaml::Media::SolidColorBrush{ ToColor(vitalis::tokens::kDark.kTaskbar) });

        preview_ = std::make_unique<settings::IndicatorsPreview>(LightIcons16(), LightIcons32(), DarkIcons16(),
                                                                 DarkIcons32());
        Reload();
    }

    void IndicatorsPage::OnCapabilitiesChanged()
    {
        Reload();
    }

    void IndicatorsPage::Reload()
    {
        // A fresh handle reads settings.json as it is now: the core merges a patch into the settings it holds, so a
        // handle kept from an earlier change could overwrite what another page wrote since.
        auto core = settings::CoreSettings::Create();
        if (!core) {
            ShowError(Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_READ));
            return;
        }
        const auto stored = core->Get();
        if (!stored) {
            ShowError(Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_READ));
            return;
        }
        Apply(*stored, core->Capabilities());
    }

    void IndicatorsPage::Apply(json::JsonObject const& stored, std::optional<vitalis::Capabilities> capabilities)
    {
        QuietScope quiet{ quiet_ };
        capabilities_ = std::move(capabilities);
        const json::JsonArray indicators = ArrayOf(stored, L"indicators");
        const json::JsonArray disks = ArrayOf(stored, L"disks");

        // Rows are kept by id, so the controls the user is working on remain the same objects.
        std::vector<IndicatorRow> previous = std::move(rows_);
        rows_.clear();
        for (std::uint32_t i = 0; i < indicators.Size(); ++i) {
            const std::string id = settings::ReadIndicator(indicators.GetObjectAt(i)).id;
            if (settings::FindIndicatorPolicy(id) == nullptr) {
                continue;  // the core rejects unknown ids, so this only skips a file written by another version
            }
            const auto found = std::find_if(previous.begin(), previous.end(),
                                            [&id](IndicatorRow const& row) { return row.id == id; });
            if (found != previous.end()) {
                rows_.push_back(std::move(*found));
                previous.erase(found);
            } else {
                rows_.push_back(CreateRow(id));
            }
        }

        // Cards of indicators that are gone leave the list; the others are put in the stored order.
        const auto children = RowsPanel().Children();
        for (IndicatorRow const& row : previous) {
            std::uint32_t index = 0;
            if (children.IndexOf(row.root, index)) {
                children.RemoveAt(index);
            }
        }
        for (std::uint32_t i = 0; i < rows_.size(); ++i) {
            std::uint32_t current = 0;
            if (children.IndexOf(rows_[i].root, current)) {
                if (current != i) {
                    children.RemoveAt(current);
                    children.InsertAt(i, rows_[i].root);
                }
            } else {
                children.InsertAt(i, rows_[i].root);
            }
        }

        const auto count = static_cast<std::uint32_t>(rows_.size());
        std::uint32_t position = 0;
        for (std::uint32_t i = 0; i < indicators.Size(); ++i) {
            const settings::IndicatorView view = settings::ReadIndicator(indicators.GetObjectAt(i));
            IndicatorRow* row = FindRow(view.id);
            if (row == nullptr) {
                continue;
            }
            ApplyRow(*row, view, position, count);
            ++position;
        }
        ShowPreview(indicators, disks);
    }

    void IndicatorsPage::ApplyRow(IndicatorRow& row, settings::IndicatorView const& view, std::uint32_t position,
                                  std::uint32_t count)
    {
        const settings::IndicatorPolicy* policy = settings::FindIndicatorPolicy(view.id);
        if (policy == nullptr) {
            return;
        }
        const settings::Availability availability = settings::AvailabilityOf(*policy, capabilities_);
        const bool available = availability.available;

        row.visible.IsOn(view.visible);
        row.style.SelectedIndex(StyleIndex(view.style));
        row.alert.IsOn(view.alertColor);
        row.keepHistory.IsOn(view.keepHistory);
        if (policy->thresholds) {
            constexpr double kNoValue = std::numeric_limits<double>::quiet_NaN();
            row.warn.Value(view.warn.value_or(kNoValue));
            row.crit.Value(view.crit.value_or(kNoValue));
        }

        // An unavailable indicator keeps its stored settings and shows why it is not available.
        row.visible.IsEnabled(available);
        row.style.IsEnabled(available);
        row.alert.IsEnabled(available);
        row.keepHistory.IsEnabled(available);
        row.warn.IsEnabled(available);
        row.crit.IsEnabled(available);
        row.up.IsEnabled(available && position > 0);
        row.down.IsEnabled(available && position + 1 < count);
        row.reason.Visibility(available ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);
        if (!available) {
            unsigned reasonId = settings::ReasonStringId(availability.reason);
            if (reasonId == 0) {
                reasonId = vitalis::strings::IDS_STATE_UNAVAILABLE;
            }
            row.reason.Text(Localized(reasonId));
        }
    }

    IndicatorsPage::IndicatorRow IndicatorsPage::CreateRow(std::string const& id)
    {
        const settings::IndicatorPolicy* policy = settings::FindIndicatorPolicy(id);
        const std::wstring name = IndicatorName(id, *policy);
        const winrt::hstring nameText{ name };

        IndicatorRow row;
        row.id = id;

        // Header: the name, the reason when unavailable, and the two order buttons.
        xc::TextBlock title;
        title.Text(nameText);
        title.Style(ThemeStyle(L"BodyStrongTextBlockStyle"));
        title.TextWrapping(xaml::TextWrapping::Wrap);

        row.reason = xc::TextBlock{};
        row.reason.Style(ThemeStyle(L"CaptionTextBlockStyle"));
        row.reason.Foreground(ThemeBrush(L"TextFillColorSecondaryBrush"));
        row.reason.TextWrapping(xaml::TextWrapping::Wrap);
        row.reason.Visibility(xaml::Visibility::Collapsed);

        xc::StackPanel labels;
        labels.Children().Append(title);
        labels.Children().Append(row.reason);

        const winrt::hstring upName = Named(vitalis::strings::IDS_SETTINGS_INDICATORS_MOVE_UP, name);
        const winrt::hstring downName = Named(vitalis::strings::IDS_SETTINGS_INDICATORS_MOVE_DOWN, name);
        // The arrows are symbols, not words: the accessible names carry the meaning (no translated text needed).
        row.up = xc::Button{};
        row.up.Content(winrt::box_value(winrt::hstring{ L"\u25B2" }));
        row.up.Click([this, id](auto const&, auto const&) { Move(id, -1); });
        xaml::Automation::AutomationProperties::SetName(row.up, upName);
        xc::ToolTipService::SetToolTip(row.up, winrt::box_value(upName));

        row.down = xc::Button{};
        row.down.Content(winrt::box_value(winrt::hstring{ L"\u25BC" }));
        row.down.Click([this, id](auto const&, auto const&) { Move(id, 1); });
        xaml::Automation::AutomationProperties::SetName(row.down, downName);
        xc::ToolTipService::SetToolTip(row.down, winrt::box_value(downName));

        xc::StackPanel buttons;
        buttons.Orientation(xc::Orientation::Horizontal);
        buttons.Spacing(4);
        buttons.Children().Append(row.up);
        buttons.Children().Append(row.down);

        xc::ColumnDefinition textColumn;
        textColumn.Width(xaml::GridLength{ 1, xaml::GridUnitType::Star });
        xc::ColumnDefinition buttonColumn;
        buttonColumn.Width(xaml::GridLength{ 0, xaml::GridUnitType::Auto });
        xc::Grid header;
        header.ColumnDefinitions().Append(textColumn);
        header.ColumnDefinitions().Append(buttonColumn);
        xc::Grid::SetColumn(labels, 0);
        xc::Grid::SetColumn(buttons, 1);
        header.Children().Append(labels);
        header.Children().Append(buttons);

        // First line of controls: visibility, style and alert color.
        row.visible = MakeToggle(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_VISIBLE),
                                 Named(vitalis::strings::IDS_SETTINGS_INDICATORS_VISIBLE_NAMED, name));
        row.visible.Toggled([this, id](auto const&, auto const&) {
            if (quiet_ > 0) {
                return;
            }
            const IndicatorRow* current = FindRow(id);
            if (current == nullptr) {
                return;
            }
            const bool on = current->visible.IsOn();
            Change(id, [on](json::JsonObject& entry) {
                entry.SetNamedValue(L"visible", json::JsonValue::CreateBooleanValue(on));
            });
        });

        row.style = xc::ComboBox{};
        row.style.Header(winrt::box_value(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_STYLE)));
        row.style.Width(160);
        for (const unsigned styleName : kStyleNames) {
            xc::ComboBoxItem item;
            item.Content(winrt::box_value(Localized(styleName)));
            row.style.Items().Append(item);
        }
        xaml::Automation::AutomationProperties::SetName(row.style, Named(vitalis::strings::IDS_SETTINGS_INDICATORS_STYLE_NAMED, name));
        row.style.SelectionChanged([this, id](auto const&, auto const&) {
            if (quiet_ > 0) {
                return;
            }
            const IndicatorRow* current = FindRow(id);
            if (current == nullptr) {
                return;
            }
            const int index = current->style.SelectedIndex();
            if (index < 0 || static_cast<std::size_t>(index) >= std::size(kStyles)) {
                return;
            }
            const winrt::hstring style = winrt::to_hstring(kStyles[static_cast<std::size_t>(index)]);
            Change(id, [style](json::JsonObject& entry) {
                entry.SetNamedValue(L"style_windows", json::JsonValue::CreateStringValue(style));
            });
        });

        row.alert = MakeToggle(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_ALERT_COLOR),
                               Named(vitalis::strings::IDS_SETTINGS_INDICATORS_ALERT_COLOR_NAMED, name));
        row.alert.Toggled([this, id](auto const&, auto const&) {
            if (quiet_ > 0) {
                return;
            }
            const IndicatorRow* current = FindRow(id);
            if (current == nullptr) {
                return;
            }
            const bool on = current->alert.IsOn();
            Change(id, [on](json::JsonObject& entry) {
                entry.SetNamedValue(L"alert_color", json::JsonValue::CreateBooleanValue(on));
            });
        });

        xc::StackPanel firstLine;
        firstLine.Orientation(xc::Orientation::Horizontal);
        firstLine.Spacing(16);
        firstLine.Margin(xaml::Thickness{ 0, 8, 0, 0 });
        firstLine.Children().Append(row.visible);
        firstLine.Children().Append(row.style);
        firstLine.Children().Append(row.alert);

        // Second line: the thresholds (none for rates) and the history while hidden.
        row.warn = MakeThresholdBox(winrt::hstring{ ThresholdHeader(*policy, true) },
                                    Named(vitalis::strings::IDS_SETTINGS_INDICATORS_WARNING_NAMED, name),
                                    policy->maxThreshold);
        row.warn.ValueChanged([this, id](xc::NumberBox const&, xc::NumberBoxValueChangedEventArgs const& args) {
            const double value = args.NewValue();
            if (quiet_ > 0 || std::isnan(value)) {
                return;
            }
            Change(id, [value](json::JsonObject& entry) {
                entry.SetNamedValue(L"warn", json::JsonValue::CreateNumberValue(value));
            });
        });

        row.crit = MakeThresholdBox(winrt::hstring{ ThresholdHeader(*policy, false) },
                                    Named(vitalis::strings::IDS_SETTINGS_INDICATORS_CRITICAL_NAMED, name),
                                    policy->maxThreshold);
        row.crit.ValueChanged([this, id](xc::NumberBox const&, xc::NumberBoxValueChangedEventArgs const& args) {
            const double value = args.NewValue();
            if (quiet_ > 0 || std::isnan(value)) {
                return;
            }
            Change(id, [value](json::JsonObject& entry) {
                entry.SetNamedValue(L"crit", json::JsonValue::CreateNumberValue(value));
            });
        });
        if (!policy->thresholds) {
            row.warn.Visibility(xaml::Visibility::Collapsed);
            row.crit.Visibility(xaml::Visibility::Collapsed);
        }

        row.keepHistory = MakeToggle(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_KEEP_HISTORY),
                                     Named(vitalis::strings::IDS_SETTINGS_INDICATORS_KEEP_HISTORY_NAMED, name));
        row.keepHistory.Toggled([this, id](auto const&, auto const&) {
            if (quiet_ > 0) {
                return;
            }
            const IndicatorRow* current = FindRow(id);
            if (current == nullptr) {
                return;
            }
            const bool on = current->keepHistory.IsOn();
            Change(id, [on](json::JsonObject& entry) {
                entry.SetNamedValue(L"keep_history_hidden", json::JsonValue::CreateBooleanValue(on));
            });
        });

        xc::StackPanel secondLine;
        secondLine.Orientation(xc::Orientation::Horizontal);
        secondLine.Spacing(16);
        secondLine.Margin(xaml::Thickness{ 0, 8, 0, 0 });
        secondLine.Children().Append(row.warn);
        secondLine.Children().Append(row.crit);
        secondLine.Children().Append(row.keepHistory);

        xc::StackPanel body;
        body.Spacing(4);
        body.Children().Append(header);
        body.Children().Append(firstLine);
        body.Children().Append(secondLine);

        xc::Border card;
        card.Background(ThemeBrush(L"CardBackgroundFillColorDefaultBrush"));
        card.BorderBrush(ThemeBrush(L"CardStrokeColorDefaultBrush"));
        card.BorderThickness(xaml::Thickness{ 1, 1, 1, 1 });
        card.CornerRadius(xaml::CornerRadius{ 4, 4, 4, 4 });
        card.Padding(xaml::Thickness{ 16, 12, 16, 12 });
        card.Child(body);
        xaml::Automation::AutomationProperties::SetName(card, nameText);
        row.root = card;
        return row;
    }

    IndicatorsPage::IndicatorRow* IndicatorsPage::FindRow(std::string_view id)
    {
        for (IndicatorRow& row : rows_) {
            if (row.id == id) {
                return &row;
            }
        }
        return nullptr;
    }

    void IndicatorsPage::Edit(std::function<bool(json::JsonArray&)> const& edit)
    {
        // A fresh handle for every change, as in Reload.
        auto core = settings::CoreSettings::Create();
        if (!core) {
            ShowError(Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_READ));
            return;
        }
        const auto stored = core->Get();
        if (!stored) {
            ShowError(Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_READ));
            return;
        }
        // The copy is the array of the patch: the stored settings are only changed by the core.
        json::JsonArray next = settings::CopyArray(ArrayOf(*stored, L"indicators"));
        if (!edit(next)) {
            return;
        }
        Commit(*core, *stored, next);
    }

    void IndicatorsPage::Change(std::string const& id, std::function<void(json::JsonObject&)> const& change)
    {
        Edit([&id, &change](json::JsonArray& next) {
            const auto index = IndexOfId(next, id);
            if (!index) {
                return false;
            }
            json::JsonObject entry = next.GetObjectAt(*index);
            change(entry);
            next.SetAt(*index, entry);
            return true;
        });
    }

    void IndicatorsPage::Move(std::string const& id, int delta)
    {
        Edit([&id, delta](json::JsonArray& next) {
            const auto index = IndexOfId(next, id);
            if (!index) {
                return false;
            }
            const std::int64_t target = static_cast<std::int64_t>(*index) + delta;
            if (target < 0 || target >= static_cast<std::int64_t>(next.Size())) {
                return false;
            }
            const auto other = static_cast<std::uint32_t>(target);
            const json::IJsonValue moved = next.GetAt(*index);
            next.SetAt(*index, next.GetAt(other));
            next.SetAt(other, moved);
            return true;
        });
        // The row moved, so its controls were rebuilt in place: the focus goes back to the button that still works.
        FocusMoveButton(id, delta);
    }

    void IndicatorsPage::Commit(settings::CoreSettings& core, json::JsonObject const& stored,
                                json::JsonArray const& next)
    {
        // The preview shows the change before the write; a rejected write shows the stored state again.
        ShowPreview(next, ArrayOf(stored, L"disks"));
        const settings::UpdateResult result = core.Update(settings::IndicatorsPatch(next));
        if (result.ok) {
            HideError();
        } else {
            ShowError(result.error ? ValidationText(*result.error, next) : Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_GENERIC));
        }
        if (const auto settled = core.Get()) {
            Apply(*settled, core.Capabilities());
        }
    }

    void IndicatorsPage::FocusMoveButton(std::string const& id, int delta)
    {
        const IndicatorRow* row = FindRow(id);
        if (row == nullptr) {
            return;
        }
        const xc::Button primary = delta < 0 ? row->up : row->down;
        const xc::Button secondary = delta < 0 ? row->down : row->up;
        if (primary.IsEnabled()) {
            primary.Focus(xaml::FocusState::Keyboard);
        } else if (secondary.IsEnabled()) {
            secondary.Focus(xaml::FocusState::Keyboard);
        }
    }

    void IndicatorsPage::ShowPreview(json::JsonArray const& indicators, json::JsonArray const& disks)
    {
        const std::vector<vitalis::TrayIconSpec> specs = settings::PreviewSpecs(indicators, disks, capabilities_);
        preview_->Show(specs);
        PreviewEmpty().Visibility(specs.empty() ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
    }

    void IndicatorsPage::ShowError(std::wstring const& message)
    {
        ErrorBar().Title(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_TITLE));
        ErrorBar().Message(winrt::hstring{ message });
        ErrorBar().IsOpen(true);
    }

    void IndicatorsPage::HideError()
    {
        ErrorBar().IsOpen(false);
    }

    std::wstring IndicatorsPage::ValidationText(vitalis::ValidationError const& error,
                                                json::JsonArray const& indicators)
    {
        const auto path = ParseFieldPath(error.field);
        if (path && path->index < indicators.Size()) {
            const settings::IndicatorView view = settings::ReadIndicator(indicators.GetObjectAt(static_cast<std::uint32_t>(path->index)));
            const settings::IndicatorPolicy* policy = settings::FindIndicatorPolicy(view.id);
            if (policy != nullptr) {
                const std::wstring name = IndicatorName(view.id, *policy);
                const bool warn = path->member == "warn";
                const bool crit = path->member == "crit";
                std::wstring field = Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_FIELD_OTHER);
                if (warn) {
                    field = Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_FIELD_WARN);
                } else if (crit) {
                    field = Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_FIELD_CRIT);
                } else if (path->member == "style_windows") {
                    field = Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_FIELD_STYLE);
                }
                if (error.code == "out_of_range" && (warn || crit)) {
                    const auto low = static_cast<long long>(std::llround(error.min.value_or(0.0)));
                    const auto high = static_cast<long long>(std::llround(error.max.value_or(policy->maxThreshold)));
                    const vitalis::NumberStyle& style = vitalis::CurrentNumberStyle();
                    return settings::FormatText(Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_RANGE),
                                                { field, name, vitalis::FormatInteger(low, style),
                                                  vitalis::FormatInteger(high, style) });
                }
                if (error.code == "invalid_value" && crit && policy->thresholds) {
                    return settings::FormatText(
                        Wide(policy->inverted ? vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_CRITICAL_LOW
                                              : vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_CRITICAL),
                        { name });
                }
                if (error.code == "invalid_value") {
                    return settings::FormatText(Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_INVALID), { field, name });
                }
            }
        }
        return Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_GENERIC);
    }
}
