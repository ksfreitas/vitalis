#pragma once
// Model of the Indicators page of VitalisSettings.exe, free of XAML: the catalog facts of each indicator, the reading
// of one entry of settings.json, the sample icons of the live preview, and the text of a typed validation error.
//
// The catalog facts mirror crates/vitalis-core/src/catalog.rs and contracts.md; the core stays the authority for
// every rule (the page only shows what it stores). A settings patch replaces arrays as a whole, so the page writes the
// complete "indicators" array built by CopyArray and IndicatorsPatch.

#include "Platform/CoreJson.h"
#include "Platform/TrayRenderer.h"
#include "StringIds.h"

#include <winrt/Windows.Data.Json.h>

#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vitalis::settings {

// Catalog facts of one indicator. The tray labels are catalog data (contracts.md) and are not translated.
struct IndicatorPolicy {
    std::string_view id;          // catalog id, e.g. "cpu"; every "disk:N" uses the disk policy
    std::string_view module;      // module code of the availability in capabilities.json
    std::wstring_view trayLabel;  // label drawn in the tray
    unsigned nameId;              // string id of the display name (StringIds.h)
    bool thresholds;              // false for net.down and net.up
    bool inverted;                // battery: warning and critical are "at or below"
    double maxThreshold;          // upper bound of the thresholds: 100, or 120 for temperatures
};

// The policy of a catalog id, or nullptr for an id the catalog does not know.
const IndicatorPolicy* FindIndicatorPolicy(std::string_view id);

// The slot of a disk id ("disk:3" gives 3), or nullopt for any other id.
std::optional<int> DiskSlotOf(std::string_view id);

// One entry of the "indicators" array of settings.json. Missing members take the contract defaults.
struct IndicatorView {
    std::string id;
    bool visible = false;
    std::string style = "number";
    std::optional<double> warn;
    std::optional<double> crit;
    bool alertColor = true;
    bool keepHistory = false;
};

IndicatorView ReadIndicator(const winrt::Windows::Data::Json::JsonObject& object);

// Whether the module of an indicator is available (capabilities.json). Without capabilities, every module is available.
struct Availability {
    bool available = true;
    std::string reason;  // reason code of the contract ("no_sensor", ...), empty when available
};

Availability AvailabilityOf(const IndicatorPolicy& policy, const std::optional<vitalis::Capabilities>& capabilities);

// The string id of a reason code (reason.* in Resources.resw), or 0 for a code the page does not know.
unsigned ReasonStringId(std::string_view reason);

// The icons of the visible indicators, in display order, for TrayRenderer. The specs carry no taskbar theme and no size:
// the preview sets both. Sample values stand in for the readings. An unavailable indicator is drawn in state 3, the
// dash of the tray. Unknown and hidden indicators are skipped.
std::vector<TrayIconSpec> PreviewSpecs(const winrt::Windows::Data::Json::JsonArray& indicators,
                                       const winrt::Windows::Data::Json::JsonArray& disks,
                                       const std::optional<vitalis::Capabilities>& capabilities);

// A deep copy of a JSON array, so that an edit never changes the array it was copied from.
winrt::Windows::Data::Json::JsonArray CopyArray(const winrt::Windows::Data::Json::JsonArray& array);

// The merge patch that replaces the indicators: {"indicators": [...]}.
std::string IndicatorsPatch(const winrt::Windows::Data::Json::JsonArray& indicators);

// Replaces each {n} in text with the n-th value. A placeholder without a value stays as it is.
std::wstring FormatText(std::wstring_view text, std::initializer_list<std::wstring> values);

}  // namespace vitalis::settings
