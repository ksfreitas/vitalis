#pragma once
// Pure rules of the taskbar widget that the host applies: the display mode of the settings, the effective mode on this
// Windows build, the side of the taskbar, the application icon, the tray mode in taskbar mode, the auto-hide test, the
// effect of a probe snapshot, the state of a reading and of a fused item, the accent color of a registry value, and the
// sanitizing of a chart sample. Each rule is a function of its inputs: no OS call, no window, no thread and no clock. The
// host reads the inputs and keeps the calls. Tests: native/windows/Tests/taskbar_rules_tests.cpp.

#include "TaskbarGeometry.h"
#include "TaskbarProbeModel.h"
#include "Tokens.h"
#include "TrayModel.h"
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

// The side that the taskbar_position member of settings.json selects. Only the exact text "left" selects Left; any other
// text, an empty one included, gives Right.
WidgetSide WidgetSideOf(std::wstring_view text);

// The side the widget is placed on: the stored side, but the right on a left-aligned taskbar, where the Start button
// leaves no room before it. The stored value is not changed.
WidgetSide SideInEffect(WidgetSide stored, bool centered);

// True when the application icon is wanted: while the widget starts, and in the phases that name it (showsApplicationIcon,
// from WidgetState::ShowsApplicationIcon). The hidden phases want it only when showsApplicationIcon is true.
bool ApplicationIconWanted(WidgetPhase phase, bool showsApplicationIcon);

// The tray mode while the taskbar mode is in effect. A full-screen hide (FullscreenRule::Hidden) brings the per-indicator
// icons back, so the numbers are not lost under the app; otherwise the application icon follows applicationIconWanted.
TrayMode TrayModeInTaskbarMode(bool fullscreenHidden, bool applicationIconWanted);

// True when the taskbar widget failed to start: it is not started and its retries are used up. The host then shows the
// tray icons (TaskbarHost::StartFailed).
bool TaskbarStartFailed(bool started, std::uint32_t retries, std::uint32_t maxRetries);

// True when the first-run balloon about the hidden tray icons is due: the widget is not active and the tray has icons.
bool FirstRunHintDue(bool widgetActive, bool hasTrayIcons);

// True when the About page shows its tray hint: the taskbar mode is not in effect (not stored, or not supported here).
bool AboutTrayHintShown(bool taskbarModeStored, bool taskbarSupported);

// The visible thickness of the taskbar window: the part of its thickness across the edge that lies on its monitor. window
// is the rectangle of the taskbar window, monitor the rectangle of its monitor. Along a left or right edge the visible part
// is measured by the width, along a top or bottom edge by the height. No overlap gives 0.
long VisibleThickness(const PixelRect& window, const PixelRect& monitor, TaskbarEdge edge);

// True when auto-hide has moved any part of the taskbar off its monitor. The taskbar counts as shown only when its whole
// thickness is on the monitor, so the widget leaves as soon as the taskbar starts to leave and waits for the full show.
// No direction or history is needed, so a taskbar that starts to hide and turns back cannot leave the widget in the wrong
// state. visible is the VisibleThickness of this read, thickness the taskbar size across its edge (TaskbarThickness).
bool IsTaskbarHidden(long visible, long thickness);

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
