// Pure rules of the General page of the settings window. See GeneralPageModel.h.
#include "GeneralPageModel.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>

namespace vitalis::general {

namespace {

// The choices for a stored interval: the stored value clamped to minS to maxS, added to the fixed list at its place in the
// order when the list does not have it. Shared by the update interval and the history interval.
template <std::size_t N>
std::vector<int> ChoicesWithStored(const int (&fixedChoices)[N], int minS, int maxS, int storedSeconds)
{
    const int stored = std::clamp(storedSeconds, minS, maxS);
    std::vector<int> choices(std::begin(fixedChoices), std::end(fixedChoices));
    if (std::find(choices.begin(), choices.end(), stored) == choices.end()) {
        // The list is sorted, so the stored value goes in front of the first larger choice.
        choices.insert(std::upper_bound(choices.begin(), choices.end(), stored), stored);
    }
    return choices;
}

// The index of the stored value (clamped as above) in ChoicesWithStored(fixedChoices, minS, maxS, storedSeconds).
template <std::size_t N>
int IndexOfStored(const int (&fixedChoices)[N], int minS, int maxS, int storedSeconds)
{
    const int stored = std::clamp(storedSeconds, minS, maxS);
    const std::vector<int> choices = ChoicesWithStored(fixedChoices, minS, maxS, stored);
    const auto found = std::find(choices.begin(), choices.end(), stored);
    return static_cast<int>(std::distance(choices.begin(), found));
}

}  // namespace

std::vector<int> IntervalChoices(int storedSeconds)
{
    return ChoicesWithStored(kIntervalChoicesS, kIntervalMinS, kIntervalMaxS, storedSeconds);
}

int SelectedIntervalIndex(int storedSeconds)
{
    return IndexOfStored(kIntervalChoicesS, kIntervalMinS, kIntervalMaxS, storedSeconds);
}

int IntervalAt(const std::vector<int>& choices, int index)
{
    if (index < 0 || static_cast<std::size_t>(index) >= choices.size()) {
        return -1;
    }
    return choices[static_cast<std::size_t>(index)];
}

bool NeedsRepopulate(const std::vector<int>& currentChoices, int storedSeconds)
{
    return IntervalChoices(storedSeconds) != currentChoices;
}

std::vector<int> HistoryIntervalChoices(int storedSeconds)
{
    return ChoicesWithStored(kHistoryIntervalChoicesS, kHistoryIntervalMinS, kHistoryIntervalMaxS, storedSeconds);
}

int SelectedHistoryIntervalIndex(int storedSeconds)
{
    return IndexOfStored(kHistoryIntervalChoicesS, kHistoryIntervalMinS, kHistoryIntervalMaxS, storedSeconds);
}

int HistoryIntervalAt(const std::vector<int>& choices, int index)
{
    return IntervalAt(choices, index);
}

bool NeedsHistoryRepopulate(const std::vector<int>& currentChoices, int storedSeconds)
{
    return HistoryIntervalChoices(storedSeconds) != currentChoices;
}

int StoredHistoryIntervalSeconds(double stored)
{
    if (!std::isfinite(stored)) {
        return kHistoryIntervalDefaultS;
    }
    // Truncate toward zero first, then clamp, so the value is in range before it is converted to int.
    const double truncated = std::trunc(stored);
    const double clamped = std::clamp(truncated, static_cast<double>(kHistoryIntervalMinS),
                                      static_cast<double>(kHistoryIntervalMaxS));
    return static_cast<int>(clamped);
}

int GpuModeIndex(bool perGpu)
{
    return perGpu ? kGpuModePerGpuIndex : kGpuModeBusiestIndex;
}

bool GpuModeIsPerGpu(int index)
{
    return index == kGpuModePerGpuIndex;
}

bool PerGpuSupported(std::optional<std::size_t> gpuCount)
{
    return !gpuCount || *gpuCount >= kMinGpusForPerGpu;
}

int DisplayItemIndex(bool storedTaskbar, bool taskbarSupported)
{
    return storedTaskbar && taskbarSupported ? kDisplayTaskbarIndex : kDisplayTrayIndex;
}

int PositionItemIndex(bool storedLeft)
{
    return storedLeft ? kPositionLeftIndex : kPositionRightIndex;
}

PositionCardState PositionCardStateFor(bool taskbarModeShown, bool centered)
{
    PositionCardState state;
    if (!taskbarModeShown) {
        return state;
    }
    state.enabled = centered;
    state.noteShown = !centered;
    return state;
}

std::string BoolPatch(std::string_view field, bool value)
{
    std::string patch = "{\"";
    patch += field;
    patch += value ? "\": true}" : "\": false}";
    return patch;
}

bool ProcessRowsInRange(double rows)
{
    return std::isfinite(rows) && std::floor(rows) == rows && rows >= static_cast<double>(kProcessRowsMin) &&
           rows <= static_cast<double>(kProcessRowsMax);
}

std::string IntervalPatch(int seconds)
{
    return "{\"update_interval_s\": " + std::to_string(seconds) + "}";
}

std::string HistoryIntervalPatch(int seconds)
{
    return "{\"history_interval_s\": " + std::to_string(seconds) + "}";
}

std::string ProcessRowsPatch(int rows)
{
    return "{\"process_rows\": " + std::to_string(rows) + "}";
}

std::string GpuModePatch(bool perGpu)
{
    return perGpu ? "{\"gpu_tray_mode\": \"per_gpu\"}" : "{\"gpu_tray_mode\": \"busiest\"}";
}

std::string DisplayModePatch(bool taskbar)
{
    return taskbar ? "{\"display_mode\": \"taskbar\"}" : "{\"display_mode\": \"tray\"}";
}

std::string TaskbarPositionPatch(bool left)
{
    return left ? "{\"taskbar_position\": \"left\"}" : "{\"taskbar_position\": \"right\"}";
}

std::string ResetGeneralPatch()
{
    return "{\"update_interval_s\": null, \"history_interval_s\": null, \"start_at_login\": null, "
           "\"crisp_icon\": null, \"gpu_tray_mode\": null, \"process_rows\": null, \"display_mode\": null, "
           "\"taskbar_position\": null}";
}

ElevatedOutcome ElevatedOutcomeFor(bool enableRequested, const elevated::ElevatedResult& result)
{
    ElevatedOutcome outcome;
    switch (result.status) {
    case elevated::ElevatedResult::Status::Ok:
        outcome.toggleOn = enableRequested;
        outcome.notice = enableRequested ? ElevatedNotice::Enabled : ElevatedNotice::Disabled;
        outcome.severity = NoticeSeverity::Success;
        return outcome;
    case elevated::ElevatedResult::Status::Cancelled:
        outcome.toggleOn = !enableRequested;
        outcome.notice = ElevatedNotice::Cancelled;
        outcome.severity = NoticeSeverity::Informational;
        return outcome;
    case elevated::ElevatedResult::Status::Failed:
        break;
    }
    outcome.toggleOn = !enableRequested;
    outcome.notice = ElevatedNotice::Failed;
    outcome.severity = NoticeSeverity::Error;
    outcome.exitCode = result.exitCode;
    return outcome;
}

std::string_view NoticeKey(ElevatedNotice notice)
{
    switch (notice) {
    case ElevatedNotice::Enabled: return "settings.general.elevated.enabled";
    case ElevatedNotice::Disabled: return "settings.general.elevated.disabled";
    case ElevatedNotice::Cancelled: return "settings.general.elevated.cancelled";
    case ElevatedNotice::Failed: return "settings.general.elevated.failed";
    }
    return "settings.general.elevated.failed";
}

namespace {

// The codes of contracts.md, "Capabilities", with the resource keys of Settings.General.resw. The shell maps the keys to its
// string ids (GeneralPage.xaml.cpp, SensorStateTextId).
struct SensorStateEntry {
    std::wstring_view code;
    std::wstring_view key;
};
constexpr SensorStateEntry kSensorStateEntries[] = {
    { L"ok", L"settings.general.elevated.sensors.ok" },
    { L"needs_elevation", L"settings.general.elevated.sensors.needs_elevation" },
    { L"driver_missing", L"settings.general.elevated.sensors.driver_missing" },
    { L"driver_blocked", L"settings.general.elevated.sensors.driver_blocked" },
    { L"unsupported", L"settings.general.elevated.sensors.unsupported" },
    { L"no_sensor", L"settings.general.elevated.sensors.no_sensor" },
};

}  // namespace

std::wstring SensorStateKey(const std::wstring& code)
{
    const std::wstring_view wanted(code);
    for (const SensorStateEntry& entry : kSensorStateEntries) {
        if (entry.code == wanted) {
            return std::wstring(entry.key);
        }
    }
    return std::wstring();
}

std::vector<std::wstring_view> SensorStateKeys()
{
    std::vector<std::wstring_view> keys;
    keys.reserve(std::size(kSensorStateEntries));
    for (const SensorStateEntry& entry : kSensorStateEntries) {
        keys.push_back(entry.key);
    }
    return keys;
}

}  // namespace vitalis::general
