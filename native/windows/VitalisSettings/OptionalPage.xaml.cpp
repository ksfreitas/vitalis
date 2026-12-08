// The Optional page of the settings window (T103): the frame rate card and the latency expander, under the section
// "Optional measurements" with its own line. The page is built in code from the factories of SettingsControls.h. The
// rules that every method keeps are described in OptionalPage.xaml.h. Every write is one merge patch through a fresh
// settings core, so the patch never applies to a stale copy of settings.json.
#include "pch.h"

#include "OptionalPage.xaml.h"
#include "CoreSettings.h"
#include "IconGeometry.h"
#include "SettingsControls.h"
#include "StringIds.h"
#include "Strings.h"
#include "Platform/OptionalPageModel.h"
#include "Platform/SettingsLayout.h"

#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Shapes.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.System.h>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#if __has_include("OptionalPage.g.cpp")
#include "OptionalPage.g.cpp"
#endif

namespace {

namespace ids = vitalis::strings;
namespace json = winrt::Windows::Data::Json;
namespace ui = vitalis::settings::ui;
namespace xaml = winrt::Microsoft::UI::Xaml;
namespace xc = winrt::Microsoft::UI::Xaml::Controls;
using vitalis::settings::CoreSettings;
using vitalis::settings::FpsStatus;
using vitalis::settings::HostCheck;
using vitalis::settings::HostMessage;
using vitalis::settings::LatencyDestination;
using winrt::Microsoft::UI::Xaml::Automation::AutomationProperties;
// Not named Visibility: inside the page, that name is the inherited UIElement.Visibility property.
using UiVisibility = winrt::Microsoft::UI::Xaml::Visibility;

// The localized text of a string id, as an hstring for the controls.
winrt::hstring LocalText(unsigned id)
{
    return winrt::hstring{ vitalis::settings::Str(id) };
}

std::wstring ToWide(winrt::hstring const& text)
{
    return std::wstring{ text.c_str(), text.size() };
}

// A style of SettingsStyles.xaml by key. Its colours are theme resources, so they follow the theme of the element.
xaml::Style ThemeStyle(std::wstring_view key)
{
    return xaml::Application::Current().Resources().Lookup(winrt::box_value(winrt::hstring{ key })).as<xaml::Style>();
}

// A card's header glyph: a fill-only UI icon of the UiIcon.* key (UiIcons.xaml) in a Viewbox. The Viewbox takes the size
// that the card gives its icon column, and scales the 16 by 16 units of the icon to it.
xaml::UIElement UiGlyph(std::wstring_view key)
{
    xaml::Shapes::Path path;
    // A copy of the geometry: the resource itself cannot be set as Data (IconGeometry.h).
    path.Data(ui::IconGeometryOf(key));
    path.Style(ThemeStyle(L"SettingsIconFillStyle"));
    // The icons are drawn in a 16 by 16 view box (UiIcon.ViewBox); the Viewbox scales it to the card's icon size.
    xc::Canvas canvas;
    canvas.Width(16);
    canvas.Height(16);
    canvas.Children().Append(path);
    xc::Viewbox viewbox;
    viewbox.Child(canvas);
    return viewbox;
}

// The frame of a block under a card: the card look, with the card radius and padding.
xc::Border CardFrame()
{
    const double radius = vitalis::kCardRadiusDip;
    const double padX = vitalis::kCardPaddingXDip;
    const double padY = vitalis::kCardPaddingYDip;
    xc::Border frame;
    frame.Style(ThemeStyle(L"SettingsCardStyle"));
    frame.BorderThickness(xaml::Thickness{ 1, 1, 1, 1 });
    frame.CornerRadius(xaml::CornerRadius{ radius, radius, radius, radius });
    frame.Padding(xaml::Thickness{ padX, padY, padX, padY });
    return frame;
}

// The string id of the reason line for a status that has one.
unsigned FpsReasonId(FpsStatus status)
{
    if (status == FpsStatus::NeedsPerfLogUsers) {
        return ids::IDS_SETTINGS_OPTIONAL_FPS_REASON_NEEDS_PERF_LOG_USERS;
    }
    if (status == FpsStatus::UnsupportedOs) {
        return ids::IDS_SETTINGS_OPTIONAL_FPS_REASON_UNSUPPORTED_OS;
    }
    return ids::IDS_SETTINGS_OPTIONAL_FPS_REASON_UNKNOWN;
}

// The status of a capabilities document, as the card sees it.
FpsStatus StatusOf(std::optional<vitalis::Capabilities> const& capabilities)
{
    const bool known = capabilities.has_value();
    const bool available = known && capabilities->fps.available;
    const std::string reason = known ? capabilities->fps.reason : std::string{};
    return vitalis::settings::FpsStatusOf(known, available, reason);
}

// The one-time command for the missing group: the instructions, the command as selectable text and a Copy button that
// copies the command to the clipboard. The command also stays selectable if the clipboard is busy.
xaml::UIElement MakeCommandRow()
{
    const winrt::hstring instructions = LocalText(ids::IDS_SETTINGS_OPTIONAL_FPS_INSTRUCTIONS);

    xc::TextBlock text;
    text.Text(instructions);
    text.TextWrapping(xaml::TextWrapping::Wrap);

    xc::TextBox command;
    command.Text(LocalText(ids::IDS_SETTINGS_OPTIONAL_FPS_COMMAND));
    command.IsReadOnly(true);
    command.TextWrapping(xaml::TextWrapping::Wrap);
    command.FontFamily(xaml::Media::FontFamily{ L"Cascadia Mono" });
    AutomationProperties::SetName(command, instructions);

    xc::TextBlock copied;
    copied.VerticalAlignment(xaml::VerticalAlignment::Center);

    xc::Button copy;
    copy.Content(winrt::box_value(LocalText(ids::IDS_SETTINGS_OPTIONAL_FPS_COPY)));
    copy.Click([copied](auto const&, auto const&) {
        winrt::Windows::ApplicationModel::DataTransfer::DataPackage package;
        package.SetText(LocalText(ids::IDS_SETTINGS_OPTIONAL_FPS_COMMAND));
        try {
            winrt::Windows::ApplicationModel::DataTransfer::Clipboard::SetContent(package);
            copied.Text(LocalText(ids::IDS_SETTINGS_OPTIONAL_FPS_COPIED));
        }
        catch (const winrt::hresult_error&) {
            // The clipboard can be busy in another program. The command stays selectable in the box above.
            copied.Text(winrt::hstring{});
        }
    });

    xc::StackPanel buttons;
    buttons.Orientation(xc::Orientation::Horizontal);
    buttons.Spacing(8);
    buttons.Children().Append(copy);
    buttons.Children().Append(copied);

    xc::StackPanel body;
    body.Spacing(8);
    body.Children().Append(text);
    body.Children().Append(command);
    body.Children().Append(buttons);

    xc::Border frame = CardFrame();
    frame.Child(body);
    return frame;
}

// The core of one read or one write, created on the UI thread and dropped when the operation ends. It reads settings.json
// as it is now: a core kept from an earlier call would apply a patch to the settings it read back then, and would write
// those stale values over changes that other pages made since.
std::optional<CoreSettings> OpenCore()
{
    return CoreSettings::Create();
}

// The object under name, or an empty object when the member is missing or is not an object.
json::JsonObject ObjectMember(json::JsonObject const& parent, winrt::hstring const& name)
{
    if (parent.HasKey(name)) {
        const json::IJsonValue value = parent.GetNamedValue(name);
        if (value.ValueType() == json::JsonValueType::Object) {
            return value.GetObject();
        }
    }
    return json::JsonObject{};
}

bool BoolMember(json::JsonObject const& object, winrt::hstring const& name, bool fallback)
{
    if (object.HasKey(name)) {
        const json::IJsonValue value = object.GetNamedValue(name);
        if (value.ValueType() == json::JsonValueType::Boolean) {
            return value.GetBoolean();
        }
    }
    return fallback;
}

// The string under name; empty when the member is missing or is not a string.
std::wstring StringMember(json::JsonObject const& object, winrt::hstring const& name)
{
    if (object.HasKey(name)) {
        const json::IJsonValue value = object.GetNamedValue(name);
        if (value.ValueType() == json::JsonValueType::String) {
            return ToWide(value.GetString());
        }
    }
    return {};
}

// The merge patch {"section": {"name": value}}, as the JSON text that vt_settings_update takes.
std::string MemberPatch(winrt::hstring const& section, winrt::hstring const& name, json::IJsonValue const& value)
{
    json::JsonObject inner;
    inner.SetNamedValue(name, value);
    json::JsonObject outer;
    outer.SetNamedValue(section, inner);
    return winrt::to_string(outer.Stringify());
}

}  // namespace

namespace winrt::VitalisSettings::implementation
{
    OptionalPage::OptionalPage()
    {
        InitializeComponent();

        // The error bar: a write was refused or the settings core is not available. The user can close it.
        errorBar_ = xc::InfoBar();
        errorBar_.Severity(xc::InfoBarSeverity::Error);
        errorBar_.IsClosable(true);
        errorBar_.IsOpen(false);

        // The frame rate card and its command row. Rebuilt when the reason changes (BuildFpsCard).
        fpsHost_ = xc::StackPanel();
        fpsHost_.Spacing(vitalis::kCardGapDip);

        // The section line under the section title. The text is a caption, as the descriptions of the cards.
        xc::TextBlock sectionText;
        sectionText.Text(LocalText(ids::IDS_SETTINGS_OPTIONAL_SECTION_DESCRIPTION));
        sectionText.Style(ThemeStyle(L"SettingsCaptionStyle"));
        sectionText.TextWrapping(xaml::TextWrapping::Wrap);

        // Latency: the switch in the header; the destination and the address in the expanded rows.
        latencyToggle_ = xc::ToggleSwitch();
        AutomationProperties::SetName(latencyToggle_, LocalText(ids::IDS_SETTINGS_OPTIONAL_LATENCY_TOGGLE));
        latencyToggle_.Toggled([this](auto const&, auto const&) {
            if (!loading_) {
                Write(MemberPatch(L"latency", L"enabled", json::JsonValue::CreateBooleanValue(latencyToggle_.IsOn())));
            }
        });

        destinationBox_ = xc::ComboBox();
        destinationBox_.Items().Append(winrt::box_value(LocalText(ids::IDS_SETTINGS_OPTIONAL_LATENCY_GATEWAY)));
        destinationBox_.Items().Append(winrt::box_value(LocalText(ids::IDS_SETTINGS_OPTIONAL_LATENCY_HOST)));
        destinationBox_.MinWidth(160);
        AutomationProperties::SetName(destinationBox_, LocalText(ids::IDS_SETTINGS_OPTIONAL_LATENCY_TARGET));
        destinationBox_.SelectionChanged([this](auto const&, auto const&) {
            if (loading_) {
                return;
            }
            const LatencyDestination destination = vitalis::settings::DestinationFromIndex(destinationBox_.SelectedIndex());
            UpdateAddressState();
            if (destination == LatencyDestination::Gateway) {
                if (std::wstring_view{ latencyTarget_ } != vitalis::settings::kGatewayTarget &&
                    Write(MemberPatch(L"latency", L"target",
                                      json::JsonValue::CreateStringValue(winrt::hstring{ vitalis::settings::kGatewayTarget })))) {
                    latencyTarget_ = std::wstring{ vitalis::settings::kGatewayTarget };
                }
            }
            else {
                ValidateHost();
                CommitHost();
            }
        });

        addressBox_ = xc::TextBox();
        addressBox_.Width(220);
        addressBox_.PlaceholderText(LocalText(ids::IDS_SETTINGS_OPTIONAL_LATENCY_HOST_PLACEHOLDER));
        AutomationProperties::SetName(addressBox_, LocalText(ids::IDS_SETTINGS_OPTIONAL_LATENCY_HOST_BOX));
        addressBox_.TextChanged([this](auto const&, auto const&) {
            if (!loading_) {
                ValidateHost();
            }
        });
        addressBox_.LostFocus([this](auto const&, auto const&) {
            if (!loading_) {
                CommitHost();
            }
        });
        addressBox_.KeyDown([this](auto const&, xaml::Input::KeyRoutedEventArgs const& args) {
            if (args.Key() == winrt::Windows::System::VirtualKey::Enter) {
                args.Handled(true);
                if (!loading_) {
                    CommitHost();
                }
            }
        });

        addressError_ = xc::TextBlock();
        addressError_.Style(ThemeStyle(L"SettingsErrorTextStyle"));
        addressError_.TextWrapping(xaml::TextWrapping::Wrap);
        addressError_.Visibility(UiVisibility::Collapsed);

        const xaml::FrameworkElement destinationRow =
            ui::MakeSettingsRow(LocalText(ids::IDS_SETTINGS_OPTIONAL_LATENCY_TARGET), winrt::hstring{}, destinationBox_);
        xc::StackPanel addressStack;
        addressStack.Children().Append(
            ui::MakeSettingsRow(LocalText(ids::IDS_SETTINGS_OPTIONAL_LATENCY_HOST_BOX), winrt::hstring{}, addressBox_));
        addressStack.Children().Append(addressError_);

        ui::SettingsExpanderSpec latency;
        latency.headerIcon = UiGlyph(L"UiIcon.ui.ping");
        latency.header = LocalText(ids::IDS_SETTINGS_OPTIONAL_LATENCY_HEADING);
        latency.description = LocalText(ids::IDS_SETTINGS_OPTIONAL_LATENCY_DESCRIPTION);
        latency.headerControl = latencyToggle_;
        latency.items = std::vector<xaml::UIElement>{ destinationRow, addressStack };
        latency.expanded = false;

        // The section: a title, its own line, the frame rate card and the latency expander.
        std::vector<xaml::UIElement> children{
            ui::MakePageTitle(LocalText(ids::IDS_SETTINGS_OPTIONAL_TITLE)),
            errorBar_,
            ui::MakeSectionTitle(LocalText(ids::IDS_SETTINGS_OPTIONAL_SECTION_TITLE)),
            sectionText,
            fpsHost_,
            ui::MakeSettingsExpander(latency),
        };
        Content(ui::MakeSettingsPage(children));

        // Each control writes its own value. Writes are skipped while Refresh sets the controls (loading_).
        Loaded([this](auto const&, auto const&) {
            Refresh();
        });

        Refresh();
    }

    void OptionalPage::OnCapabilitiesChanged()
    {
        auto core = OpenCore();
        if (!core) {
            return;
        }
        fpsCapabilities_ = core->Capabilities();
        // The card shows only the status, so it is rebuilt only when the status changes.
        if (StatusOf(fpsCapabilities_) != fpsStatus_) {
            BuildFpsCard();
        }
    }

    void OptionalPage::Refresh()
    {
        const bool wasLoading = loading_;
        loading_ = true;

        auto core = OpenCore();
        if (!core) {
            ShowError(ids::IDS_SETTINGS_OPTIONAL_ERROR_CORE);
            loading_ = wasLoading;
            return;
        }
        // Missing settings read as the defaults: every feature off and the gateway as target.
        const auto saved = core->Get();
        const json::JsonObject settings = saved ? *saved : json::JsonObject{};

        fpsOn_ = BoolMember(ObjectMember(settings, L"fps"), L"enabled", false);

        const json::JsonObject latency = ObjectMember(settings, L"latency");
        latencyToggle_.IsOn(BoolMember(latency, L"enabled", false));
        latencyTarget_ = StringMember(latency, L"target");
        if (latencyTarget_.empty()) {
            latencyTarget_ = std::wstring{ vitalis::settings::kGatewayTarget };
        }
        const LatencyDestination destination = vitalis::settings::LatencyDestinationOf(latencyTarget_);
        destinationBox_.SelectedIndex(vitalis::settings::DestinationIndexOf(destination));
        addressBox_.Text(destination == LatencyDestination::Host ? winrt::hstring{ latencyTarget_ } : winrt::hstring{});
        UpdateAddressState();
        ValidateHost();

        fpsCapabilities_ = core->Capabilities();
        BuildFpsCard();
        loading_ = wasLoading;
    }

    void OptionalPage::BuildFpsCard()
    {
        fpsStatus_ = StatusOf(fpsCapabilities_);

        // The switch is set before its handler is attached, so building the card never writes.
        xc::ToggleSwitch toggle;
        toggle.IsOn(fpsOn_);
        AutomationProperties::SetName(toggle, LocalText(ids::IDS_SETTINGS_OPTIONAL_FPS_TOGGLE));
        toggle.Toggled([this](auto const& sender, auto const&) {
            if (loading_) {
                return;
            }
            const bool on = sender.as<xc::ToggleSwitch>().IsOn();
            fpsOn_ = on;
            Write(MemberPatch(L"fps", L"enabled", json::JsonValue::CreateBooleanValue(on)));
        });

        // The card text: the description, and for a reading that does not work, the reason on a second line.
        std::wstring reason;
        if (vitalis::settings::FpsShowsReason(fpsStatus_)) {
            reason = ToWide(LocalText(FpsReasonId(fpsStatus_)));
        }
        const std::wstring description = ToWide(LocalText(ids::IDS_SETTINGS_OPTIONAL_FPS_DESCRIPTION));

        ui::SettingsCardSpec card;
        card.headerIcon = UiGlyph(L"UiIcon.ui.frames");
        card.header = LocalText(ids::IDS_SETTINGS_OPTIONAL_FPS_HEADING);
        card.description = winrt::hstring{ vitalis::settings::ComposeCardText(description, reason) };
        card.control = toggle;
        // The latency card below this one is an expander: this card's switch lines up with its header switch.
        card.alignWithExpander = true;

        fpsHost_.Children().Clear();
        fpsHost_.Children().Append(ui::MakeSettingsCard(card));
        if (vitalis::settings::FpsShowsCommand(fpsStatus_)) {
            fpsHost_.Children().Append(MakeCommandRow());
        }
    }

    bool OptionalPage::Write(const std::string& patchJson)
    {
        auto core = OpenCore();
        if (!core) {
            ShowError(ids::IDS_SETTINGS_OPTIONAL_ERROR_CORE);
            // Refresh rebuilds the frame rate card, which destroys the switch whose Toggled event may be the caller. The
            // rebuild runs after that handler has returned; the strong reference keeps the page alive until then.
            const auto strong = get_strong();
            DispatcherQueue().TryEnqueue([strong] { strong->Refresh(); });
            return false;
        }
        if (!core->Update(patchJson).ok) {
            ShowError(ids::IDS_SETTINGS_OPTIONAL_ERROR_NOT_SAVED);
            // The controls go back to the saved values. Refresh rebuilds the frame rate card, which destroys the switch whose
            // Toggled event may be the caller, so it runs after that handler has returned. The strong reference keeps the page
            // alive until then.
            const auto strong = get_strong();
            DispatcherQueue().TryEnqueue([strong] { strong->Refresh(); });
            return false;
        }
        errorBar_.IsOpen(false);
        return true;
    }

    void OptionalPage::ShowError(unsigned id)
    {
        errorBar_.Message(LocalText(id));
        errorBar_.IsOpen(true);
    }

    void OptionalPage::UpdateAddressState()
    {
        const LatencyDestination destination = vitalis::settings::DestinationFromIndex(destinationBox_.SelectedIndex());
        addressBox_.IsEnabled(vitalis::settings::AddressEnabled(destination));
        if (destination != LatencyDestination::Host) {
            addressError_.Visibility(UiVisibility::Collapsed);
        }
    }

    void OptionalPage::ValidateHost()
    {
        const LatencyDestination destination = vitalis::settings::DestinationFromIndex(destinationBox_.SelectedIndex());
        if (!vitalis::settings::AddressEnabled(destination)) {
            addressError_.Visibility(UiVisibility::Collapsed);
            return;
        }
        const std::wstring target = vitalis::settings::TrimmedTarget(ToWide(addressBox_.Text()));
        const HostMessage message = vitalis::settings::HostMessageOf(vitalis::settings::CheckLatencyTarget(target));
        if (message == HostMessage::None) {
            addressError_.Visibility(UiVisibility::Collapsed);
            return;
        }
        addressError_.Text(LocalText(message == HostMessage::Reserved ? ids::IDS_SETTINGS_OPTIONAL_LATENCY_HOST_RESERVED
                                                                      : ids::IDS_SETTINGS_OPTIONAL_LATENCY_HOST_INVALID));
        addressError_.Visibility(UiVisibility::Visible);
    }

    void OptionalPage::CommitHost()
    {
        if (loading_) {
            return;
        }
        const LatencyDestination destination = vitalis::settings::DestinationFromIndex(destinationBox_.SelectedIndex());
        const std::wstring target = vitalis::settings::TrimmedTarget(ToWide(addressBox_.Text()));
        const HostCheck check = vitalis::settings::CheckLatencyTarget(target);
        // An invalid or unchanged target is not written. The error is already shown by ValidateHost.
        if (!vitalis::settings::ShouldCommitHost(destination, check, target, latencyTarget_)) {
            return;
        }
        if (Write(MemberPatch(L"latency", L"target", json::JsonValue::CreateStringValue(winrt::hstring{ target })))) {
            latencyTarget_ = target;
        }
    }

}
