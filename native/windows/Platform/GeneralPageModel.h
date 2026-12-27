#pragma once
// Pure rules of the General page of the settings window (VitalisSettings: GeneralPage). No WinUI and no window: the update
// interval choices, the GPU tray mode options, the JSON merge patches the page sends, and the result of a request to the
// elevated mode (ADR 0010) mapped to what the page shows. tests.exe checks them without a display or a UAC prompt.
#include "ElevatedMode.h"
#include "ProcessRows.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vitalis::general {

// The update interval choices of the General page, in seconds. FR-014 holds: the interval is never faster than once per
// second, so there is no 0.5 s choice. The core keeps update_interval_s between 1 and 10 (settings.rs).
inline constexpr int kIntervalChoicesS[] = {1, 2, 3, 5, 10};
inline constexpr int kIntervalMinS = 1;
inline constexpr int kIntervalMaxS = 10;

// The choices shown for a stored interval, in seconds. The stored value is clamped to 1 to 10 first. A stored value that
// is not in the fixed list is added at its place in the order, so 4 gives {1, 2, 3, 4, 5, 10} and 7 gives
// {1, 2, 3, 5, 7, 10}.
std::vector<int> IntervalChoices(int storedSeconds);

// The index of the stored interval (clamped as above) in IntervalChoices(storedSeconds).
int SelectedIntervalIndex(int storedSeconds);

// The choice at index, or -1 when index is outside choices.
int IntervalAt(const std::vector<int>& choices, int index);
// True when the list built for storedSeconds differs from the list now in the control (currentChoices), so the control
// must be filled again.
bool NeedsRepopulate(const std::vector<int>& currentChoices, int storedSeconds);

// The history interval choices of the General page, in seconds. history_interval_s is a whole number from 1 to 60, and its
// default is 10. The choices are fixed; a stored value outside them is added at its place, as for the update interval.
inline constexpr int kHistoryIntervalChoicesS[] = {1, 2, 5, 10, 30, 60};
inline constexpr int kHistoryIntervalMinS = 1;
inline constexpr int kHistoryIntervalMaxS = 60;
inline constexpr int kHistoryIntervalDefaultS = 10;

// The choices shown for a stored history interval, in seconds. The stored value is clamped to 1 to 60 first. A stored value
// that is not in the fixed list is added at its place in the order, so 7 gives {1, 2, 5, 7, 10, 30, 60}.
std::vector<int> HistoryIntervalChoices(int storedSeconds);

// The index of the stored history interval (clamped as above) in HistoryIntervalChoices(storedSeconds).
int SelectedHistoryIntervalIndex(int storedSeconds);

// The choice at index, or -1 when index is outside choices.
int HistoryIntervalAt(const std::vector<int>& choices, int index);
// True when the list built for storedSeconds differs from the list now in the control (currentChoices), so the control
// must be filled again.
bool NeedsHistoryRepopulate(const std::vector<int>& currentChoices, int storedSeconds);

// The stored history interval as the core reads it: a fraction is truncated toward zero (the core reads the number as u32), then
// the value is kept in 1 to 60. NaN and the infinities give kHistoryIntervalDefaultS. A missing value is the caller's default.
int StoredHistoryIntervalSeconds(double stored);

// The Listed processes row (process_rows): the core keeps the count from 1 to 50 and defaults to 4 (ProcessRows.h).
inline constexpr int kProcessRowsMin = static_cast<int>(kMinProcessRows);
inline constexpr int kProcessRowsMax = static_cast<int>(kMaxProcessRows);
inline constexpr int kProcessRowsDefault = static_cast<int>(kDefaultProcessRows);
// True for a whole number from kProcessRowsMin to kProcessRowsMax. NaN, infinities, fractions such as 2.5 and values outside
// the range give false; the page then shows the stored count again and saves nothing.
bool ProcessRowsInRange(double rows);

// The GPU tray mode options, in the order of the ComboBox: the busiest GPU in one icon, then one icon per GPU.
inline constexpr int kGpuModeBusiestIndex = 0;
inline constexpr int kGpuModePerGpuIndex = 1;
int GpuModeIndex(bool perGpu);
// True for the per-GPU option. Any other index is the busiest GPU, the default.
bool GpuModeIsPerGpu(int index);

// The per-GPU option needs at least this many GPUs in capabilities.json.
inline constexpr std::size_t kMinGpusForPerGpu = 2;
// True when the per-GPU option can be chosen. gpuCount is the GPU count of capabilities.json, or nothing when that file is
// missing or cannot be read: an unknown count is not a count of one, so the option stays enabled.
bool PerGpuSupported(std::optional<std::size_t> gpuCount);

// The Display options of the ComboBox, in its order: the tray icons, then the taskbar.
inline constexpr int kDisplayTrayIndex = 0;
inline constexpr int kDisplayTaskbarIndex = 1;
// The ComboBox item to select for the stored display mode. The taskbar item is selected only when the taskbar is stored and
// supported (Windows 11 and later); otherwise the tray item is selected. The stored value itself is not changed by this rule.
int DisplayItemIndex(bool storedTaskbar, bool taskbarSupported);

// The Position options of the ComboBox, in its order: the left side of the taskbar, then the right side.
inline constexpr int kPositionLeftIndex = 0;
inline constexpr int kPositionRightIndex = 1;
// The ComboBox item to select for the stored taskbar position: the left item for true, the right item for false.
int PositionItemIndex(bool storedLeft);

// The state of the Position card. enabled: the ComboBox can be changed. noteShown: the note that says why it cannot.
struct PositionCardState {
    bool enabled = false;
    bool noteShown = false;
};
// The card applies to the taskbar mode only. When the taskbar mode is shown, the card is enabled on a centered
// taskbar. On a left-aligned taskbar it is disabled and the note is shown.
PositionCardState PositionCardStateFor(bool taskbarModeShown, bool centered);

// JSON merge patches the page sends (contracts.md, settings.json). Field names and value tokens are plain ASCII.
std::string BoolPatch(std::string_view field, bool value);
std::string IntervalPatch(int seconds);
std::string HistoryIntervalPatch(int seconds);
std::string ProcessRowsPatch(int rows);
std::string GpuModePatch(bool perGpu);
// The display mode (display_mode in settings.json): true for taskbar, false for tray. A new installation starts on the taskbar.
std::string DisplayModePatch(bool taskbar);
// The taskbar position (taskbar_position in settings.json): true for left, false for right.
std::string TaskbarPositionPatch(bool left);
// Resets the eight General members: the update interval, the background history interval, start with Windows, the crisp
// icon, the GPU tray mode, the listed processes, the display mode and the taskbar position. A null member is removed
// by the merge, so the core gives it its default (settings.rs, apply_patch). indicators, disks, latency, fps and the
// elevated mode are not part of it.
std::string ResetGeneralPatch();

// What the page shows after a request to the elevated mode (RequestEnableElevatedMode and RequestDisableElevatedMode).
enum class ElevatedNotice { Enabled, Disabled, Cancelled, Failed };
enum class NoticeSeverity { Success, Informational, Error };

struct ElevatedOutcome {
    // The state of the toggle after the request: the requested state on success, the old one otherwise.
    bool toggleOn = false;
    ElevatedNotice notice = ElevatedNotice::Failed;
    NoticeSeverity severity = NoticeSeverity::Error;
    // The exit code of a failure (Failed only; 0 otherwise).
    DWORD exitCode = 0;
};

// The outcome of a request. enableRequested is true for the enable request. A cancelled prompt (the user declined UAC) is
// a notice, not a failure, and the toggle goes back.
ElevatedOutcome ElevatedOutcomeFor(bool enableRequested, const elevated::ElevatedResult& result);

// The resource key of the message of a notice, in Strings/<locale>/Settings.General.resw.
std::string_view NoticeKey(ElevatedNotice notice);

// The resource key of the sensor state line under the elevated-mode switch, for a status code of sensors.cpu_temperature in
// capabilities.json (contracts.md, "Capabilities"): ok, needs_elevation, driver_missing, driver_blocked, unsupported or
// no_sensor. An empty or unknown code gives an empty key, and the line stays hidden.
std::wstring SensorStateKey(const std::wstring& code);

// The keys that SensorStateKey gives, one for each code of the contract, in the order of the codes. Each key has a text in
// both languages of Settings.General.resw. The shell maps each key to its string id in GeneralPage.xaml.cpp
// (SensorStateTextId).
std::vector<std::wstring_view> SensorStateKeys();

}  // namespace vitalis::general
