#pragma once
// Pure rules of the taskbar widget that the host applies: the display mode of the settings, the effective mode on this
// Windows build, the application icon, the auto-hide test, the effect of a probe snapshot, the state of a reading and of
// a fused item, the accent color of a registry value, and the sanitizing of a chart sample. Each rule is a function of its
// inputs: no OS call, no window, no thread and no clock. The host reads the inputs and keeps the calls. Tests:
// native/windows/Tests/taskbar_rules_tests.cpp.

#include "TaskbarGeometry.h"
#include "TaskbarProbeModel.h"
#include "Tokens.h"
#include "WidgetState.h"

#include <cstdint>
#include <string_view>

namespace vitalis {

// The display mode of the settings: the tray indicators (Tray) or the taskbar widget (Taskbar).
enum class DisplayModeValue { Tray, Taskbar };

// The mode that the display_mode member of settings.json selects. Only the exact text "taskbar" selects Taskbar; any
// other text, an empty one included, gives Tray.
DisplayModeValue DisplayModeOf(std::wstring_view text);

// The mode the shell runs: Taskbar only when it is requested and the Windows build supports it (IsTaskbarModeSupported,
// build 22000 or later). Otherwise Tray.
DisplayModeValue EffectiveDisplayMode(DisplayModeValue requested, unsigned long build);

// True when the application icon is wanted: while the widget starts, and in the phases that name it (showsApplicationIcon,
// from WidgetState::ShowsApplicationIcon). The hidden phases want it only when showsApplicationIcon is true.
bool ApplicationIconWanted(WidgetPhase phase, bool showsApplicationIcon);

// The visible thickness of the taskbar window: the part of its thickness across the edge that lies on its monitor. window
// is the rectangle of the taskbar window, monitor the rectangle of its monitor. Along a left or right edge the visible part
// is measured by the width, along a top or bottom edge by the height. No overlap gives 0.
long VisibleThickness(const PixelRect& window, const PixelRect& monitor, TaskbarEdge edge);

// True when auto-hide counts the taskbar as hidden (architecture Decision 6, Path B). visible is the VisibleThickness of
// this read, previousVisible that of the last read, thickness the taskbar size across its edge (TaskbarThickness), and
// wasHidden the result of the last read. The rule, in this order:
//   - visible at least 9/10 of thickness (10 * visible >= 9 * thickness): shown;
//   - visible below previousVisible (leaving): hidden, so the widget starts to leave with the taskbar;
//   - visible above previousVisible (arriving): shown again once half of the thickness is visible, so exactly half is shown;
//   - visible equal to previousVisible: wasHidden, the result of the last read.
// The direction of travel removes any flicker between 50% and 90%: a leaving taskbar stays hidden there and an arriving
// one stays shown there. A previousVisible of -1 means no earlier read. No visible value equals -1, so it takes the
// arriving branch, which is the rule of the first version: hidden when less than half is visible.
bool IsTaskbarHidden(long visible, long previousVisible, long thickness, bool wasHidden);

// What one probe snapshot does to the widget state.
enum class ProbeEffect { Ignore, CountFailure, Accept };

// The effect of a snapshot. newer is false for a stale sequence (SnapshotGate::Accept gave false): ignored. An ok status is
// accepted. A failure counts toward the 3 s rule while the taskbar is shown, and is ignored while it is hidden, because the
// tree may be reduced then.
ProbeEffect ProbeEffectOf(bool newer, ProbeStatus status, bool taskbarHidden);

// The state of one drawn value of the widget.
enum class RuleItemState { Normal, Warning, Critical, Unavailable };

// The state of a core reading code: 0 and 4 are normal, 1 warning, 2 critical and 3 unavailable. Any other code is
// unavailable, as the tray's state words read it (TaskbarHost's WidgetStateOf).
RuleItemState ItemStateOfCore(int coreState);

// The state of a fused network item from its two rows: the worse of the two (Critical over Warning over Normal). An
// unavailable row does not make the item unavailable: it is unavailable only when both rows are.
RuleItemState FusedState(RuleItemState up, RuleItemState down);

// A value pushed into a chart series. NaN and infinity give 0, and so does a negative value. A network rate (bytes per
// second, network true) has no upper limit; any other level is limited to 0 .. 1.
float SanitizeSample(float value, bool network);

// The accent color of a registry DWORD in the 0xAABBGGRR order of the accent values (StartColorMenu and the DWM AccentColor):
// the red is the low byte and the blue the third byte. The alpha byte is ignored, and the result is opaque.
tokens::Rgba AccentOfAbgr(std::uint32_t abgr);

}  // namespace vitalis
