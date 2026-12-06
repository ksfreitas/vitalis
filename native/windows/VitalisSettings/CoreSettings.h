#pragma once
// The core handle of VitalisSettings.exe (settings process, Decision 1 and Decision 8). It is created with
// role "settings": it reads settings.json and capabilities.json, validates and writes settings through
// vt_settings_update, and does the update-check evaluation. It never samples (vt_tick returns
// VT_ERR_UNSUPPORTED on this role) and never writes history or state.
//
// Threading: single-threaded use on the UI thread that created the handle, as the C ABI requires. The JSON
// returned by Get() is parsed with Windows.Data.Json, so the thread needs an apartment; main() starts one.
//
// Lifetimes: each method returns owned values; no core buffer or pointer escapes.

#include "Platform/CoreJson.h"
#include "vitalis_core.h"

#include <windows.h>

#include <winrt/Windows.Data.Json.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace vitalis::settings {

// The outcome of Update.
struct UpdateResult {
    // True when the core accepted and wrote the patch.
    bool ok = false;
    // The status the core returned (VT_OK when ok).
    VtStatus status = VT_OK;
    // Set when the core rejected the patch (status VT_ERR_VALIDATION) and its error object parsed. It names the
    // first invalid field, e.g. {"field": "indicators[2].warn", "code": "out_of_range", "min": 0, "max": 100}.
    std::optional<vitalis::ValidationError> error;
};

class CoreSettings {
public:
    // Creates the settings core in the per-user data folder (AppPaths). Nullopt when the data folder cannot be
    // resolved or created, the ABI version differs or vt_create fails.
    static std::optional<CoreSettings> Create();

    CoreSettings(CoreSettings&& other) noexcept;
    CoreSettings& operator=(CoreSettings&& other) noexcept;
    CoreSettings(const CoreSettings&) = delete;
    CoreSettings& operator=(const CoreSettings&) = delete;
    ~CoreSettings();

    // The settings document (vt_settings_get) parsed as a JSON object. Nullopt when the call or the parse fails.
    std::optional<winrt::Windows::Data::Json::JsonObject> Get();

    // Applies a JSON patch (vt_settings_update). On success the resident process is told to reload
    // (Vitalis.SettingsChanged, through Platform/SettingsIpc). On a rejected patch the file is unchanged.
    UpdateResult Update(std::string_view patchJson);

    // The capabilities document (vt_capabilities) parsed with CoreJson. Nullopt when the call or the parse fails.
    std::optional<vitalis::Capabilities> Capabilities();

    // The release check URL (vt_update_request). An empty string means the build has no repository: "not configured",
    // and no request may be made. Nullopt when the call fails.
    std::optional<std::string> UpdateRequestUrl();

    // Evaluates an update-check response (vt_update_evaluate) at nowMs and returns the result JSON. Nullopt when the
    // call fails.
    std::optional<std::string> UpdateEvaluate(std::uint16_t httpStatus, std::string_view body, std::int64_t nowMs);

private:
    explicit CoreSettings(VtCore* core) : core_(core) {}
    void Destroy();

    VtCore* core_ = nullptr;
};

}  // namespace vitalis::settings
