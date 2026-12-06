// The Optional page of the settings window (T103): frame rate and latency. The rules that every method keeps
// are described in OptionalPage.xaml.h.
#include "pch.h"

#include "OptionalPage.xaml.h"
#include "CoreSettings.h"
#include "StringIds.h"
#include "Strings.h"

#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.System.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#if __has_include("OptionalPage.g.cpp")
#include "OptionalPage.g.cpp"
#endif

namespace {

namespace ids = vitalis::strings;
namespace json = winrt::Windows::Data::Json;
using vitalis::settings::CoreSettings;
// Not named Visibility: inside the page, that name is the inherited UIElement.Visibility property.
using UiVisibility = winrt::Microsoft::UI::Xaml::Visibility;
using winrt::Microsoft::UI::Xaml::Automation::AutomationProperties;

// Longest latency target in characters (settings.json, contracts.md).
constexpr std::size_t kMaxTargetChars = 253;
// The latency target that means the default gateway.
constexpr std::wstring_view kGatewayTarget = L"gateway";
// The fps reasons that change the message (contracts.md, unavailable reasons).
constexpr std::string_view kReasonNeedsPerfLogUsers = "needs_perf_log_users";
constexpr std::string_view kReasonUnsupportedOs = "unsupported_os";

// The localized text of a string id, as an hstring for the controls.
winrt::hstring LocalText(unsigned id)
{
    return winrt::hstring{ vitalis::settings::Str(id) };
}

std::wstring ToWide(winrt::hstring const& text)
{
    return std::wstring{ text.c_str(), text.size() };
}

// The text without spaces, tabs and line breaks at either end.
std::wstring Trimmed(std::wstring_view text)
{
    const auto isSpace = [](wchar_t c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n'; };
    std::size_t first = 0;
    std::size_t last = text.size();
    while (first < last && isSpace(text[first])) {
        ++first;
    }
    while (last > first && isSpace(text[last - 1])) {
        --last;
    }
    return std::wstring{ text.substr(first, last - first) };
}

// A settings core for one read or one write, created on the UI thread and dropped when the operation ends. It reads
// settings.json as it is now: a core kept from an earlier call would apply a patch to the settings it read back then,
// and would write those stale values over changes that other pages made since.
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

// The result of checking a latency target typed by the user.
enum class HostCheck { Ok, Empty, Invalid, Reserved };

bool IsDigit(wchar_t c)
{
    return c >= L'0' && c <= L'9';
}

bool IsAsciiLetter(wchar_t c)
{
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
}

bool IsHexDigit(wchar_t c)
{
    return IsDigit(c) || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
}

// A dotted IPv4 address: four decimal parts from 0 to 255, without leading zeros.
bool IsIpv4(std::wstring_view text)
{
    std::size_t parts = 0;
    std::size_t start = 0;
    while (true) {
        const std::size_t dot = text.find(L'.', start);
        const std::size_t length = dot == std::wstring_view::npos ? std::wstring_view::npos : dot - start;
        const std::wstring_view part = text.substr(start, length);
        if (part.empty() || part.size() > 3) {
            return false;
        }
        unsigned value = 0;
        for (const wchar_t c : part) {
            if (!IsDigit(c)) {
                return false;
            }
            value = value * 10 + static_cast<unsigned>(c - L'0');
        }
        if (value > 255 || (part.size() > 1 && part[0] == L'0')) {
            return false;
        }
        ++parts;
        if (dot == std::wstring_view::npos) {
            break;
        }
        start = dot + 1;
    }
    return parts == 4;
}

// An IPv6 address: groups of one to four hex digits separated by colons, at most one "::" for zero groups, and an
// IPv4 address allowed as the last two groups.
bool IsIpv6(std::wstring_view text)
{
    const std::size_t gap = text.find(L"::");
    if (gap != std::wstring_view::npos && text.find(L"::", gap + 1) != std::wstring_view::npos) {
        return false;
    }
    // Checks one side of the gap and adds its number of groups. An IPv4 tail counts as two groups.
    const auto checkSide = [](std::wstring_view side, bool mayEndWithIpv4, std::size_t& groups) {
        if (side.empty()) {
            return true;
        }
        std::size_t start = 0;
        while (true) {
            const std::size_t colon = side.find(L':', start);
            const bool last = colon == std::wstring_view::npos;
            const std::size_t length = last ? std::wstring_view::npos : colon - start;
            const std::wstring_view token = side.substr(start, length);
            if (last && mayEndWithIpv4 && token.find(L'.') != std::wstring_view::npos) {
                if (!IsIpv4(token)) {
                    return false;
                }
                groups += 2;
            } else {
                if (token.empty() || token.size() > 4) {
                    return false;
                }
                for (const wchar_t c : token) {
                    if (!IsHexDigit(c)) {
                        return false;
                    }
                }
                groups += 1;
            }
            if (last) {
                return true;
            }
            start = colon + 1;
        }
    };
    std::size_t groups = 0;
    if (gap == std::wstring_view::npos) {
        return checkSide(text, true, groups) && groups == 8;
    }
    return checkSide(text.substr(0, gap), false, groups) && checkSide(text.substr(gap + 2), true, groups) &&
           groups <= 7;
}

// A host name: dot-separated labels of letters, digits, hyphens and underscores. A label has one to 63 characters
// and does not start or end with a hyphen. The core accepts the same characters.
bool IsHostName(std::wstring_view text)
{
    std::size_t start = 0;
    while (true) {
        const std::size_t dot = text.find(L'.', start);
        const std::size_t length = dot == std::wstring_view::npos ? std::wstring_view::npos : dot - start;
        const std::wstring_view label = text.substr(start, length);
        if (label.empty() || label.size() > 63 || label.front() == L'-' || label.back() == L'-') {
            return false;
        }
        for (const wchar_t c : label) {
            if (!IsDigit(c) && !IsAsciiLetter(c) && c != L'-' && c != L'_') {
                return false;
            }
        }
        if (dot == std::wstring_view::npos) {
            return true;
        }
        start = dot + 1;
    }
}

// Case-insensitive match of two ASCII texts of the same length.
bool EqualsAsciiIgnoreCase(std::wstring_view a, std::wstring_view b)
{
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        wchar_t x = a[i];
        wchar_t y = b[i];
        if (x >= L'A' && x <= L'Z') {
            x = static_cast<wchar_t>(x + (L'a' - L'A'));
        }
        if (y >= L'A' && y <= L'Z') {
            y = static_cast<wchar_t>(y + (L'a' - L'A'));
        }
        if (x != y) {
            return false;
        }
    }
    return true;
}

// Checks a latency target. An empty text is Empty. "gateway" is reserved for the default gateway. A text with colons
// is an IPv6 address, a text of digits and dots is an IPv4 address, and anything else must be a host name.
HostCheck CheckHost(std::wstring_view text)
{
    if (text.empty()) {
        return HostCheck::Empty;
    }
    if (text.size() > kMaxTargetChars) {
        return HostCheck::Invalid;
    }
    if (text.find(L':') != std::wstring_view::npos) {
        return IsIpv6(text) ? HostCheck::Ok : HostCheck::Invalid;
    }
    if (EqualsAsciiIgnoreCase(text, kGatewayTarget)) {
        return HostCheck::Reserved;
    }
    bool numeric = true;
    for (const wchar_t c : text) {
        if (!IsDigit(c) && c != L'.') {
            numeric = false;
            break;
        }
    }
    if (numeric) {
        return IsIpv4(text) ? HostCheck::Ok : HostCheck::Invalid;
    }
    return IsHostName(text) ? HostCheck::Ok : HostCheck::Invalid;
}

}  // namespace

namespace winrt::VitalisSettings::implementation
{
    OptionalPage::OptionalPage()
    {
        InitializeComponent();

        // Every text, header, name and placeholder comes from the string table, never from the XAML.
        TitleText().Text(LocalText(ids::IDS_SETTINGS_OPTIONAL_TITLE));

        // Frame rate.
        FpsHeading().Text(LocalText(ids::IDS_SETTINGS_OPTIONAL_FPS_HEADING));
        FpsCostNote().Text(LocalText(ids::IDS_SETTINGS_OPTIONAL_COST_NOTE));
        FpsToggle().Header(winrt::box_value(LocalText(ids::IDS_SETTINGS_OPTIONAL_FPS_TOGGLE)));
        AutomationProperties::SetName(FpsToggle(), LocalText(ids::IDS_SETTINGS_OPTIONAL_FPS_TOGGLE));
        FpsCommand().Text(LocalText(ids::IDS_SETTINGS_OPTIONAL_FPS_COMMAND));
        AutomationProperties::SetName(FpsCommand(), LocalText(ids::IDS_SETTINGS_OPTIONAL_FPS_INSTRUCTIONS));
        FpsCopyButton().Content(winrt::box_value(LocalText(ids::IDS_SETTINGS_OPTIONAL_FPS_COPY)));

        // Latency.
        LatencyHeading().Text(LocalText(ids::IDS_SETTINGS_OPTIONAL_LATENCY_HEADING));
        LatencyCostNote().Text(LocalText(ids::IDS_SETTINGS_OPTIONAL_COST_NOTE));
        LatencyToggle().Header(winrt::box_value(LocalText(ids::IDS_SETTINGS_OPTIONAL_LATENCY_TOGGLE)));
        AutomationProperties::SetName(LatencyToggle(), LocalText(ids::IDS_SETTINGS_OPTIONAL_LATENCY_TOGGLE));
        LatencyInterval().Text(LocalText(ids::IDS_SETTINGS_OPTIONAL_LATENCY_INTERVAL));
        LatencyTargetLabel().Text(LocalText(ids::IDS_SETTINGS_OPTIONAL_LATENCY_TARGET));
        AutomationProperties::SetName(LatencyTargetLabel(), LocalText(ids::IDS_SETTINGS_OPTIONAL_LATENCY_TARGET));
        LatencyGatewayRadio().Content(winrt::box_value(LocalText(ids::IDS_SETTINGS_OPTIONAL_LATENCY_GATEWAY)));
        LatencyHostRadio().Content(winrt::box_value(LocalText(ids::IDS_SETTINGS_OPTIONAL_LATENCY_HOST)));
        LatencyHostBox().Header(winrt::box_value(LocalText(ids::IDS_SETTINGS_OPTIONAL_LATENCY_HOST_BOX)));
        LatencyHostBox().PlaceholderText(LocalText(ids::IDS_SETTINGS_OPTIONAL_LATENCY_HOST_PLACEHOLDER));
        AutomationProperties::SetName(LatencyHostBox(), LocalText(ids::IDS_SETTINGS_OPTIONAL_LATENCY_HOST_BOX));

        // Each control writes its own value. Writes are skipped while Refresh sets the controls (loading_).
        Loaded([this](auto const&, auto const&) {
            Refresh();
        });

        FpsToggle().Toggled([this](auto const&, auto const&) {
            if (!loading_) {
                Write(MemberPatch(L"fps", L"enabled", json::JsonValue::CreateBooleanValue(FpsToggle().IsOn())));
            }
        });
        FpsCopyButton().Click([this](auto const&, auto const&) {
            winrt::Windows::ApplicationModel::DataTransfer::DataPackage package;
            package.SetText(LocalText(ids::IDS_SETTINGS_OPTIONAL_FPS_COMMAND));
            try {
                winrt::Windows::ApplicationModel::DataTransfer::Clipboard::SetContent(package);
                FpsCopiedText().Text(LocalText(ids::IDS_SETTINGS_OPTIONAL_FPS_COPIED));
            } catch (const winrt::hresult_error&) {
                // The clipboard can be busy in another program. The command stays selectable in the box above.
                FpsCopiedText().Text(winrt::hstring{});
            }
        });

        LatencyToggle().Toggled([this](auto const&, auto const&) {
            if (!loading_) {
                Write(MemberPatch(L"latency", L"enabled", json::JsonValue::CreateBooleanValue(LatencyToggle().IsOn())));
            }
        });
        LatencyGatewayRadio().Checked([this](auto const&, auto const&) {
            if (loading_) {
                return;
            }
            UpdateHostState();
            if (std::wstring_view{ latencyTarget_ } != kGatewayTarget) {
                if (Write(MemberPatch(L"latency", L"target", json::JsonValue::CreateStringValue(L"gateway")))) {
                    latencyTarget_ = std::wstring{ kGatewayTarget };
                }
            }
        });
        LatencyHostRadio().Checked([this](auto const&, auto const&) {
            if (loading_) {
                return;
            }
            UpdateHostState();
            ValidateHost();
            CommitHost();
        });
        LatencyHostBox().TextChanged([this](auto const&, auto const&) {
            if (!loading_) {
                ValidateHost();
            }
        });
        LatencyHostBox().LostFocus([this](auto const&, auto const&) {
            if (!loading_) {
                CommitHost();
            }
        });
        LatencyHostBox().KeyDown([this](auto const&, winrt::Microsoft::UI::Xaml::Input::KeyRoutedEventArgs const& args) {
            if (args.Key() == winrt::Windows::System::VirtualKey::Enter) {
                args.Handled(true);
                if (!loading_) {
                    CommitHost();
                }
            }
        });

        Refresh();
    }

    void OptionalPage::OnCapabilitiesChanged()
    {
        auto core = OpenCore();
        if (core) {
            ApplyFpsCapability(core->Capabilities());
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

        FpsToggle().IsOn(BoolMember(ObjectMember(settings, L"fps"), L"enabled", false));

        const json::JsonObject latency = ObjectMember(settings, L"latency");
        LatencyToggle().IsOn(BoolMember(latency, L"enabled", false));
        latencyTarget_ = StringMember(latency, L"target");
        if (latencyTarget_.empty()) {
            latencyTarget_ = std::wstring{ kGatewayTarget };
        }
        if (std::wstring_view{ latencyTarget_ } == kGatewayTarget) {
            LatencyGatewayRadio().IsChecked(true);
            LatencyHostBox().Text(winrt::hstring{});
        } else {
            LatencyHostRadio().IsChecked(true);
            LatencyHostBox().Text(winrt::hstring{ latencyTarget_ });
        }
        UpdateHostState();
        ValidateHost();

        ApplyFpsCapability(core->Capabilities());
        loading_ = wasLoading;
    }

    void OptionalPage::ApplyFpsCapability(const std::optional<vitalis::Capabilities>& capabilities)
    {
        if (!capabilities || capabilities->fps.available) {
            FpsBar().IsOpen(false);
            FpsHelp().Visibility(UiVisibility::Collapsed);
            return;
        }
        // The core reports the reason. Performance Log Users is the only one with one-time instructions.
        const std::string& reason = capabilities->fps.reason;
        const bool needsGroup = reason == kReasonNeedsPerfLogUsers;
        unsigned message = ids::IDS_SETTINGS_OPTIONAL_FPS_REASON_UNKNOWN;
        if (needsGroup) {
            message = ids::IDS_SETTINGS_OPTIONAL_FPS_REASON_NEEDS_PERF_LOG_USERS;
        } else if (reason == kReasonUnsupportedOs) {
            message = ids::IDS_SETTINGS_OPTIONAL_FPS_REASON_UNSUPPORTED_OS;
        }
        FpsBar().Message(LocalText(message));
        FpsBar().IsOpen(true);
        FpsInstructions().Text(LocalText(ids::IDS_SETTINGS_OPTIONAL_FPS_INSTRUCTIONS));
        FpsCommand().Text(LocalText(ids::IDS_SETTINGS_OPTIONAL_FPS_COMMAND));
        FpsHelp().Visibility(needsGroup ? UiVisibility::Visible : UiVisibility::Collapsed);
    }

    bool OptionalPage::Write(const std::string& patchJson)
    {
        auto core = OpenCore();
        if (!core) {
            ShowError(ids::IDS_SETTINGS_OPTIONAL_ERROR_CORE);
            Refresh();
            return false;
        }
        if (!core->Update(patchJson).ok) {
            ShowError(ids::IDS_SETTINGS_OPTIONAL_ERROR_NOT_SAVED);
            // The controls go back to the saved values.
            Refresh();
            return false;
        }
        ErrorBar().IsOpen(false);
        return true;
    }

    void OptionalPage::ShowError(unsigned id)
    {
        ErrorBar().Message(LocalText(id));
        ErrorBar().IsOpen(true);
    }

    bool OptionalPage::IsHostMode()
    {
        const auto checked = LatencyHostRadio().IsChecked();
        return checked && checked.Value();
    }

    void OptionalPage::UpdateHostState()
    {
        const bool hostMode = IsHostMode();
        LatencyHostBox().IsEnabled(hostMode);
        if (!hostMode) {
            LatencyHostError().Visibility(UiVisibility::Collapsed);
        }
    }

    void OptionalPage::ValidateHost()
    {
        if (!IsHostMode()) {
            LatencyHostError().Visibility(UiVisibility::Collapsed);
            return;
        }
        const HostCheck check = CheckHost(Trimmed(ToWide(LatencyHostBox().Text())));
        if (check == HostCheck::Ok) {
            LatencyHostError().Visibility(UiVisibility::Collapsed);
            return;
        }
        const unsigned message = check == HostCheck::Reserved ? ids::IDS_SETTINGS_OPTIONAL_LATENCY_HOST_RESERVED
                                                              : ids::IDS_SETTINGS_OPTIONAL_LATENCY_HOST_INVALID;
        LatencyHostError().Text(LocalText(message));
        LatencyHostError().Visibility(UiVisibility::Visible);
    }

    void OptionalPage::CommitHost()
    {
        if (loading_ || !IsHostMode()) {
            return;
        }
        // An invalid or unchanged target is not written. The error is already shown by ValidateHost.
        const std::wstring target = Trimmed(ToWide(LatencyHostBox().Text()));
        if (CheckHost(target) != HostCheck::Ok || target == latencyTarget_) {
            return;
        }
        if (Write(MemberPatch(L"latency", L"target", json::JsonValue::CreateStringValue(winrt::hstring{ target })))) {
            latencyTarget_ = target;
        }
    }

}
