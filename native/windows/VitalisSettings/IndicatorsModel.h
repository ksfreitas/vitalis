#pragma once
// Model of the Indicators page of VitalisSettings.exe, free of XAML: the catalog facts of each indicator, the reading
// of one entry of settings.json, the sample icons of the live preview and the tray icon of one row. The rules that need
// no WinRT (the summary line, the order, the patches, the availability) are in Platform/IndicatorsRowModel.h.
//
// The catalog facts mirror crates/vitalis-core/src/catalog.rs and contracts.md; the core stays the authority for
// every rule (the page only shows what it stores). A settings patch replaces arrays as a whole, so the page writes the
// complete "indicators" array built by CopyArray and IndicatorsPatch.

#include "Platform/CoreJson.h"
#include "Platform/DiskPreviewUsage.h"
#include "Platform/IndicatorsRowModel.h"
#include "Platform/TrayRenderer.h"
#include "StringIds.h"

#include <winrt/Windows.Data.Json.h>

#include <map>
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
    std::string unit = "auto";  // net.down and net.up only: "auto", "kib", "mib" or "bit" (absent means auto; a fresh file has "bit")
};

// The display mode of settings.json: true for taskbar. A missing or other value is tray, as the core reads a file without the member (contracts.md).
bool TaskbarModeOf(const winrt::Windows::Data::Json::JsonObject& settings);

// The entry of one indicator. Its style is read from style_macos in taskbar mode and from style_windows otherwise.
IndicatorView ReadIndicator(const winrt::Windows::Data::Json::JsonObject& object, bool taskbar = false);

// The state of the module of an indicator (capabilities.json, see ModuleStatus). Unknown without a readable document: the
// indicator is then normal and editable.
ModuleState AvailabilityOf(const IndicatorPolicy& policy, const std::optional<vitalis::Capabilities>& capabilities);

// The disks of the "disks" array of settings.json, as the disk rule of the preview reads them (slot and volume id).
std::vector<vitalis::MonitoredDisk> MonitoredDisksOf(const winrt::Windows::Data::Json::JsonArray& disks);

// The icons of the visible indicators, in display order, for TrayRenderer. The specs carry no taskbar theme and no size:
// the preview sets both. Sample values stand in for the readings. An unavailable indicator is drawn in state 3, the
// dash of the tray. Unknown and hidden indicators are skipped. diskPercent maps a disk slot to its real used percent
// (DiskUsedPercentFor). A monitored disk without an entry shows 0 percent; a disk slot with no monitored volume keeps its sample.
std::vector<TrayIconSpec> PreviewSpecs(const winrt::Windows::Data::Json::JsonArray& indicators,
                                       const winrt::Windows::Data::Json::JsonArray& disks,
                                       const std::optional<vitalis::Capabilities>& capabilities,
                                       const std::map<int, int>& diskPercent = {});

// The icon of one indicator with its sample reading, whatever its visibility: the chip of its row draws it. Nullopt for
// an id the catalog does not know. diskPercent is as in PreviewSpecs.
std::optional<TrayIconSpec> IndicatorSpec(const winrt::Windows::Data::Json::JsonObject& entry,
                                          const winrt::Windows::Data::Json::JsonArray& disks,
                                          const std::optional<vitalis::Capabilities>& capabilities,
                                          const std::map<int, int>& diskPercent = {});

// A deep copy of a JSON array, so that an edit never changes the array it was copied from.
winrt::Windows::Data::Json::JsonArray CopyArray(const winrt::Windows::Data::Json::JsonArray& array);

// The merge patch that replaces the indicators: {"indicators": [...]}.
std::string IndicatorsPatch(const winrt::Windows::Data::Json::JsonArray& indicators);

}  // namespace vitalis::settings
