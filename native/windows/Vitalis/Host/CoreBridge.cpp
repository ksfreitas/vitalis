#include "CoreBridge.h"

#include "Platform/TaskbarRules.h"
#include "Platform/TaskbarSupport.h"

#include <windows.h>

#include <winrt/base.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace vitalis::host {
namespace {

// Milliseconds between 1601-01-01 (FILETIME epoch) and 1970-01-01 (Unix epoch).
constexpr std::int64_t kFileTimeToUnixMs = 11644473600000LL;

// Range of update_interval_s (contracts.md, "settings.json"); the default is the lower bound.
constexpr std::uint32_t kMinIntervalS = 1;
constexpr std::uint32_t kMaxIntervalS = 10;

// UTF-16 to UTF-8. Nullopt when the conversion fails.
std::optional<std::string> ToUtf8(std::wstring_view text)
{
    if (text.empty()) {
        return std::string{};
    }
    const int length = static_cast<int>(text.size());
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        return std::nullopt;
    }
    std::string out(static_cast<std::size_t>(size), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, text.data(), length, out.data(), size, nullptr, nullptr) <= 0) {
        return std::nullopt;
    }
    return out;
}

// A JSON string literal. Quotes, backslashes and control characters are escaped.
std::string JsonQuote(std::string_view text)
{
    constexpr char kHex[] = "0123456789abcdef";
    std::string out = "\"";
    for (const char c : text) {
        const auto code = static_cast<unsigned char>(c);
        if (c == '"') {
            out += "\\\"";
        } else if (c == '\\') {
            out += "\\\\";
        } else if (code < 0x20) {
            out += "\\u00";
            out += kHex[code >> 4];
            out += kHex[code & 0x0f];
        } else {
            out += c;
        }
    }
    out += '"';
    return out;
}

// One separator of the user's locale. An empty separator is a valid answer; the fallback is used
// only when the system does not report the value at all.
std::string LocaleSeparator(LCTYPE type, std::string_view fallback)
{
    wchar_t buffer[16] = {};
    // The count includes the terminating NUL.
    const int count = GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, type, buffer, static_cast<int>(std::size(buffer)));
    if (count <= 0) {
        return std::string(fallback);
    }
    return ToUtf8(std::wstring_view(buffer, static_cast<std::size_t>(count - 1))).value_or(std::string(fallback));
}

// The options document of vt_create (contracts.md, "C ABI"): data_dir, role, decimal_sep, group_sep, os and
// taskbar_supported.
std::optional<std::string> BuildOptionsJson(const CoreBridgeOptions& options, const std::string& decimalSep,
                                            const std::string& groupSep)
{
    const std::optional<std::string> dataDir = ToUtf8(options.dataDir.native());
    if (!dataDir) {
        return std::nullopt;
    }
    const std::string role = options.role == CoreRole::Settings ? "settings" : "resident";
    const std::string taskbarSupported = vitalis::IsTaskbarModeSupported(vitalis::CurrentBuild()) ? "true" : "false";
    return "{\"data_dir\":" + JsonQuote(*dataDir) + ",\"role\":\"" + role + "\",\"decimal_sep\":" + JsonQuote(decimalSep) +
           ",\"group_sep\":" + JsonQuote(groupSep) + ",\"os\":\"windows\",\"taskbar_supported\":" + taskbarSupported + "}";
}

// Starts a multithreaded apartment on this thread unless it has one already. RPC_E_CHANGED_MODE means
// the caller's apartment is in place, which parsing accepts. Same rule as the JSON parsers of CoreJson.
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

namespace json = winrt::Windows::Data::Json;

// The named member, or nullopt when it is absent or null.
std::optional<json::IJsonValue> MemberOf(const json::JsonObject& object, const wchar_t* name)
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

// Reads update_interval_s, start_at_login, crisp_icon, process_rows, display_mode and taskbar_position. A missing or mistyped
// member keeps its default, and an interval outside 1 to 10 or a count outside 1 to 50 is clamped (the core clamps them on
// load too). Nullopt for malformed JSON or a root that is not an object.
std::optional<SettingsSummary> ParseSettingsSummary(std::string_view text)
{
    if (!EnsureApartment()) {
        return std::nullopt;
    }
    try {
        json::JsonObject object{ nullptr };
        if (!json::JsonObject::TryParse(winrt::to_hstring(text), object)) {
            return std::nullopt;
        }

        SettingsSummary summary;
        summary.updateIntervalS = kMinIntervalS;
        if (const std::optional<json::IJsonValue> interval = MemberOf(object, L"update_interval_s");
            interval && interval->ValueType() == json::JsonValueType::Number) {
            const double seconds = interval->GetNumber();
            if (std::isfinite(seconds)) {
                const double clamped = std::clamp(std::round(seconds), static_cast<double>(kMinIntervalS),
                                                  static_cast<double>(kMaxIntervalS));
                summary.updateIntervalS = static_cast<std::uint32_t>(clamped);
            }
        }
        if (const std::optional<json::IJsonValue> startAtLogin = MemberOf(object, L"start_at_login");
            startAtLogin && startAtLogin->ValueType() == json::JsonValueType::Boolean) {
            summary.startAtLogin = startAtLogin->GetBoolean();
        }
        if (const std::optional<json::IJsonValue> crisp = MemberOf(object, L"crisp_icon");
            crisp && crisp->ValueType() == json::JsonValueType::Boolean) {
            summary.crispIcon = crisp->GetBoolean();
        }
        summary.processRows = kDefaultProcessRows;
        if (const std::optional<json::IJsonValue> rows = MemberOf(object, L"process_rows");
            rows && rows->ValueType() == json::JsonValueType::Number) {
            const double count = rows->GetNumber();
            if (std::isfinite(count)) {
                const double clamped = std::clamp(std::round(count), static_cast<double>(kMinProcessRows),
                                                  static_cast<double>(kMaxProcessRows));
                summary.processRows = static_cast<std::size_t>(clamped);
            }
        }
        // Only the exact value "taskbar" selects the widget; any other value keeps the tray.
        if (const std::optional<json::IJsonValue> mode = MemberOf(object, L"display_mode");
            mode && mode->ValueType() == json::JsonValueType::String) {
            const winrt::hstring modeText = mode->GetString();
            if (vitalis::DisplayModeOf(std::wstring_view(modeText)) == vitalis::DisplayModeValue::Taskbar) {
                summary.displayMode = DisplayMode::Taskbar;
            }
        }
        // Only the exact value "left" selects the left side; any other value keeps the right side.
        if (const std::optional<json::IJsonValue> position = MemberOf(object, L"taskbar_position");
            position && position->ValueType() == json::JsonValueType::String) {
            const winrt::hstring positionText = position->GetString();
            summary.taskbarPosition = vitalis::WidgetSideOf(std::wstring_view(positionText));
        }
        return summary;
    } catch (...) {
        // Malformed content must not take the process down; the caller keeps its defaults.
        return std::nullopt;
    }
}

}  // namespace

TickClock CurrentTickClock()
{
    TickClock clock;
    clock.monoMs = GetTickCount64();

    FILETIME fileTime{};
    GetSystemTimeAsFileTime(&fileTime);
    ULARGE_INTEGER ticks{};
    ticks.LowPart = fileTime.dwLowDateTime;
    ticks.HighPart = fileTime.dwHighDateTime;
    // FILETIME counts 100 ns intervals.
    clock.wallMs = static_cast<std::int64_t>(ticks.QuadPart / 10000ULL) - kFileTimeToUnixMs;

    // The bias is UTC minus local time. Daylight saving adds its own bias while it is in effect.
    TIME_ZONE_INFORMATION zone{};
    const DWORD state = GetTimeZoneInformation(&zone);
    LONG bias = zone.Bias;
    if (state == TIME_ZONE_ID_DAYLIGHT) {
        bias += zone.DaylightBias;
    }
    clock.utcOffsetMin = static_cast<std::int32_t>(-bias);
    return clock;
}

LocaleSeparators CoreBridge::UserLocaleSeparators()
{
    return LocaleSeparators{LocaleSeparator(LOCALE_SDECIMAL, "."), LocaleSeparator(LOCALE_STHOUSAND, ",")};
}

std::optional<CoreBridge> CoreBridge::Create(const CoreBridgeOptions& options, Log* log)
{
    if (AbiVersion() != VT_CORE_ABI_VERSION) {
        if (log != nullptr) {
            log->log(LogLevel::Error, "core ABI version mismatch");
        }
        return std::nullopt;
    }

    const LocaleSeparators separators = UserLocaleSeparators();
    const std::optional<std::string> json = BuildOptionsJson(options, separators.decimal, separators.group);
    if (!json) {
        if (log != nullptr) {
            log->log(LogLevel::Error, "core options could not be encoded");
        }
        return std::nullopt;
    }

    VtCore* core = nullptr;
    const VtStatus status = vt_create(json->c_str(), &core);
    if (status != VT_OK || core == nullptr) {
        if (log != nullptr) {
            log->log(LogLevel::Error, "vt_create failed with status " + std::to_string(static_cast<int>(status)));
        }
        return std::nullopt;
    }
    return CoreBridge(core, log);
}

CoreBridge::CoreBridge(CoreBridge&& other) noexcept
    : core_(std::exchange(other.core_, nullptr)), log_(other.log_)
{
}

CoreBridge& CoreBridge::operator=(CoreBridge&& other) noexcept
{
    if (this != &other) {
        Destroy();
        core_ = std::exchange(other.core_, nullptr);
        log_ = other.log_;
    }
    return *this;
}

CoreBridge::~CoreBridge()
{
    Destroy();
}

void CoreBridge::Destroy()
{
    if (core_ != nullptr) {
        vt_destroy(core_);
        core_ = nullptr;
    }
}

std::optional<FrameView> CoreBridge::Tick()
{
    const TickClock clock = CurrentTickClock();
    return Tick(clock.monoMs, clock.wallMs, clock.utcOffsetMin);
}

std::optional<FrameView> CoreBridge::Tick(std::uint64_t monoMs, std::int64_t wallMs, std::int32_t utcOffsetMin)
{
    if (core_ == nullptr) {
        return std::nullopt;
    }
    const VtFrame* frame = nullptr;
    if (vt_tick(core_, monoMs, wallMs, utcOffsetMin, &frame) != VT_OK || frame == nullptr) {
        return std::nullopt;
    }
    return FrameView(*frame);
}

bool CoreBridge::SetActivity(VtActivity activity)
{
    return core_ != nullptr && vt_set_activity(core_, activity) == VT_OK;
}

bool CoreBridge::SetPanel(const std::optional<std::string>& module)
{
    if (core_ == nullptr) {
        return false;
    }
    const char* name = module.has_value() ? module->c_str() : nullptr;
    return vt_set_panel(core_, name) == VT_OK;
}

bool CoreBridge::SetLocale(const std::string& decimalSep, const std::string& groupSep)
{
    return core_ != nullptr && vt_set_locale(core_, decimalSep.c_str(), groupSep.c_str()) == VT_OK;
}

std::optional<vitalis::Layout> CoreBridge::Layout()
{
    if (core_ == nullptr) {
        return std::nullopt;
    }
    BufferGuard buffer;
    if (vt_layout(core_, buffer.Out()) != VT_OK) {
        return std::nullopt;
    }
    std::optional<vitalis::Layout> layout = ParseLayout(buffer.Text());
    if (!layout && log_ != nullptr) {
        log_->log(LogLevel::Error, "layout response rejected");
    }
    return layout;
}

std::optional<vitalis::Capabilities> CoreBridge::Capabilities()
{
    if (core_ == nullptr) {
        return std::nullopt;
    }
    BufferGuard buffer;
    if (vt_capabilities(core_, buffer.Out()) != VT_OK) {
        return std::nullopt;
    }
    std::optional<vitalis::Capabilities> caps = ParseCapabilities(buffer.Text());
    if (!caps && log_ != nullptr) {
        log_->log(LogLevel::Error, "capabilities response rejected");
    }
    return caps;
}

std::optional<vitalis::PanelData> CoreBridge::PanelDetails()
{
    if (core_ == nullptr) {
        return std::nullopt;
    }
    BufferGuard buffer;
    if (vt_panel_details(core_, buffer.Out()) != VT_OK) {
        return std::nullopt;
    }
    std::optional<vitalis::PanelData> details = ParsePanelDetails(buffer.Text());
    if (!details && log_ != nullptr) {
        log_->log(LogLevel::Error, "panel details response rejected");
    }
    return details;
}

std::optional<vitalis::HistoryResult> CoreBridge::HistoryQuery(const std::string& seriesCsv, std::uint32_t rangeS,
                                                               std::uint32_t bars)
{
    if (core_ == nullptr) {
        return std::nullopt;
    }
    BufferGuard buffer;
    if (vt_history_query(core_, seriesCsv.c_str(), rangeS, bars, buffer.Out()) != VT_OK) {
        return std::nullopt;
    }
    std::optional<vitalis::HistoryResult> result = DecodeHistoryResult(buffer.Text());
    if (!result && log_ != nullptr) {
        log_->log(LogLevel::Error, "history response rejected");
    }
    return result;
}

bool CoreBridge::TakeFirstRunHint()
{
    if (core_ == nullptr) {
        return false;
    }
    std::uint8_t show = 0;
    if (vt_take_first_run_hint(core_, &show) != VT_OK) {
        return false;
    }
    return show != 0;
}

bool CoreBridge::SettingsReload()
{
    return core_ != nullptr && vt_settings_reload(core_) == VT_OK;
}

std::optional<SettingsSummary> CoreBridge::Settings()
{
    if (core_ == nullptr) {
        return std::nullopt;
    }
    BufferGuard buffer;
    if (vt_settings_get(core_, buffer.Out()) != VT_OK) {
        return std::nullopt;
    }
    std::optional<SettingsSummary> summary = ParseSettingsSummary(buffer.Text());
    if (!summary && log_ != nullptr) {
        log_->log(LogLevel::Error, "settings response rejected");
    }
    return summary;
}

std::size_t CoreBridge::DiagnosticsDrain(Log& log)
{
    if (core_ == nullptr) {
        return 0;
    }
    BufferGuard buffer;
    if (vt_diagnostics_drain(core_, buffer.Out()) != VT_OK) {
        return 0;
    }

    std::size_t written = 0;
    std::string_view rest = buffer.Text();
    while (!rest.empty()) {
        const std::size_t end = rest.find('\n');
        std::string_view line = rest.substr(0, end);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (!line.empty()) {
            log.log(LogLevel::Notice, line);
            ++written;
        }
        if (end == std::string_view::npos) {
            break;
        }
        rest.remove_prefix(end + 1);
    }
    return written;
}

std::uint32_t CoreBridge::AbiVersion()
{
    return vt_abi_version();
}

std::string CoreBridge::CoreVersion()
{
    const char* version = vt_core_version();
    return version != nullptr ? std::string(version) : std::string{};
}

}  // namespace vitalis::host
