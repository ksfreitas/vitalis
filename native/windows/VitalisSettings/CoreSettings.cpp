#include "pch.h"

#include "CoreSettings.h"

#include "Platform/AppPaths.h"
#include "Platform/SettingsIpc.h"
#include "Platform/TaskbarSupport.h"

#include <windows.h>

#include <winrt/Windows.Data.Json.h>

#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace vitalis::settings {
namespace {

namespace json = winrt::Windows::Data::Json;

// Owns a VtBuffer that the core wrote, and frees it exactly once when the guard is destroyed (as BufferGuard in
// Vitalis/Host/CoreBridge.h, which the resident process uses).
class VtBufferGuard {
public:
    VtBufferGuard() = default;
    ~VtBufferGuard() { Release(); }

    VtBufferGuard(const VtBufferGuard&) = delete;
    VtBufferGuard& operator=(const VtBufferGuard&) = delete;

    // The out parameter for one core call on an empty guard.
    VtBuffer* Out() { return &buffer_; }

    // The bytes the core wrote, valid while this guard lives.
    std::string_view Text() const
    {
        if (buffer_.data == nullptr) {
            return {};
        }
        return std::string_view(reinterpret_cast<const char*>(buffer_.data), buffer_.len);
    }

private:
    void Release()
    {
        if (buffer_.data != nullptr) {
            vt_buffer_free(&buffer_);
            buffer_ = VtBuffer{nullptr, 0};
        }
    }

    VtBuffer buffer_{nullptr, 0};
};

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

// One separator of the user's locale. The core refuses an empty separator, so an empty answer (some locales have
// no group separator) takes the fallback.
std::string LocaleSeparator(LCTYPE type, std::string_view fallback)
{
    wchar_t buffer[16] = {};
    // The count includes the terminating NUL.
    const int count = GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, type, buffer, static_cast<int>(std::size(buffer)));
    if (count <= 1) {
        return std::string(fallback);
    }
    return ToUtf8(std::wstring_view(buffer, static_cast<std::size_t>(count - 1))).value_or(std::string(fallback));
}

// The options document of vt_create (contracts.md, "C ABI") for role settings: data_dir, role, separators, os and
// taskbar_supported.
std::optional<std::string> BuildOptionsJson(const std::filesystem::path& dataDir)
{
    const std::optional<std::string> dataDirUtf8 = ToUtf8(dataDir.native());
    if (!dataDirUtf8) {
        return std::nullopt;
    }
    const std::string decimal = LocaleSeparator(LOCALE_SDECIMAL, ".");
    const std::string group = LocaleSeparator(LOCALE_STHOUSAND, ",");
    const std::string taskbarSupported = vitalis::IsTaskbarModeSupported(vitalis::CurrentBuild()) ? "true" : "false";
    return "{\"data_dir\":" + JsonQuote(*dataDirUtf8) + ",\"role\":\"settings\",\"decimal_sep\":" + JsonQuote(decimal) +
           ",\"group_sep\":" + JsonQuote(group) + ",\"os\":\"windows\",\"taskbar_supported\":" + taskbarSupported + "}";
}

}  // namespace

std::optional<CoreSettings> CoreSettings::Create()
{
    if (vt_abi_version() != VT_CORE_ABI_VERSION) {
        return std::nullopt;
    }
    try {
        // The default constructor applies VITALIS_DATA_DIR, the same as Vitalis.exe; it throws when the
        // Local AppData folder cannot be resolved.
        const vitalis::AppPaths paths;
        if (!paths.ensureCreated()) {
            return std::nullopt;
        }
        const std::optional<std::string> options = BuildOptionsJson(paths.root());
        if (!options) {
            return std::nullopt;
        }
        VtCore* core = nullptr;
        if (vt_create(options->c_str(), &core) != VT_OK || core == nullptr) {
            return std::nullopt;
        }
        return CoreSettings(core);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

CoreSettings::CoreSettings(CoreSettings&& other) noexcept
    : core_(std::exchange(other.core_, nullptr))
{
}

CoreSettings& CoreSettings::operator=(CoreSettings&& other) noexcept
{
    if (this != &other) {
        Destroy();
        core_ = std::exchange(other.core_, nullptr);
    }
    return *this;
}

CoreSettings::~CoreSettings()
{
    Destroy();
}

void CoreSettings::Destroy()
{
    if (core_ != nullptr) {
        vt_destroy(core_);
        core_ = nullptr;
    }
}

std::optional<json::JsonObject> CoreSettings::Get()
{
    if (core_ == nullptr) {
        return std::nullopt;
    }
    VtBufferGuard buffer;
    if (vt_settings_get(core_, buffer.Out()) != VT_OK) {
        return std::nullopt;
    }
    try {
        json::JsonObject object{ nullptr };
        if (!json::JsonObject::TryParse(winrt::to_hstring(buffer.Text()), object)) {
            return std::nullopt;
        }
        return object;
    } catch (...) {
        // Malformed content must not take the settings window down; the caller shows its defaults.
        return std::nullopt;
    }
}

UpdateResult CoreSettings::Update(std::string_view patchJson)
{
    UpdateResult result;
    if (core_ == nullptr) {
        result.status = VT_ERR_INVALID_HANDLE;
        return result;
    }
    // The C ABI takes a NUL-terminated string.
    const std::string patch(patchJson);
    VtBufferGuard error;
    result.status = vt_settings_update(core_, patch.c_str(), error.Out());
    result.ok = result.status == VT_OK;
    if (result.status == VT_ERR_VALIDATION) {
        result.error = vitalis::ParseValidationError(error.Text());
    }
    if (result.ok) {
        // The resident process reloads settings.json and re-lays out its icons on this message (Decision 8).
        vitalis::ipc::NotifySettingsChanged();
    }
    return result;
}

std::optional<vitalis::Capabilities> CoreSettings::Capabilities()
{
    if (core_ == nullptr) {
        return std::nullopt;
    }
    VtBufferGuard buffer;
    if (vt_capabilities(core_, buffer.Out()) != VT_OK) {
        return std::nullopt;
    }
    return vitalis::ParseCapabilities(buffer.Text());
}

std::optional<std::string> CoreSettings::UpdateRequestUrl()
{
    if (core_ == nullptr) {
        return std::nullopt;
    }
    VtBufferGuard url;
    if (vt_update_request(core_, url.Out()) != VT_OK) {
        return std::nullopt;
    }
    return std::string(url.Text());
}

std::optional<std::string> CoreSettings::UpdateEvaluate(std::uint16_t httpStatus, std::string_view body,
                                                        std::int64_t nowMs)
{
    if (core_ == nullptr) {
        return std::nullopt;
    }
    VtBufferGuard result;
    const VtStatus status = vt_update_evaluate(core_, httpStatus, reinterpret_cast<const std::uint8_t*>(body.data()),
                                               body.size(), nowMs, result.Out());
    if (status != VT_OK) {
        return std::nullopt;
    }
    return std::string(result.Text());
}

}  // namespace vitalis::settings
