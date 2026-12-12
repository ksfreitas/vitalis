#pragma once
// Taskbar geometry of the taskbar widget, as pure functions (no OS calls): the edge and the thickness of the taskbar from
// its appbar data, the free span on the taskbar axis between the end of the task list and the start of the tray, and
// the conversion between DIP and pixels. Rectangles are in physical pixels, laid out as a Win32 RECT (right and bottom
// exclusive). DIP are 96 per inch. Tests: native/windows/Tests/taskbar_geometry_tests.cpp.

#include <optional>

namespace vitalis {

// The edge of the screen that the taskbar is docked to.
enum class TaskbarEdge {
    Left,
    Top,
    Right,
    Bottom,
};

// A rectangle in physical pixels, laid out as a Win32 RECT (right and bottom exclusive).
struct PixelRect {
    long left = 0;
    long top = 0;
    long right = 0;
    long bottom = 0;
};

// The rectangles that the UI Automation probe reads (ProbeSnapshot in specs/archived/taskbar-widget/contracts.md), in pixels.
struct ProbeRects {
    // The end of the task list: the last app button or, when no app is open, the Start button (or the widgets button).
    // On a top or bottom taskbar the end is the right edge; on a left or right taskbar it is the bottom edge.
    PixelRect taskAreaEnd;
    // The start of the tray: the first notification area element. On a top or bottom taskbar the start is the left
    // edge; on a left or right taskbar it is the top edge.
    PixelRect trayStart;
};

// The space that the widget may use along the taskbar, in pixels.
struct FreeSpan {
    // Along the main axis of the taskbar: x for a top or bottom taskbar, y for a left or right one. begin is inclusive
    // and end is exclusive. In a valid span end is never below begin; the length is end - begin.
    long begin = 0;
    long end = 0;
    // False when the inputs cannot give a span (see ComputeFreeSpan). An invalid span has every field at zero.
    bool valid = false;
    // The cross-axis band of the taskbar, which the widget is centered on: y for a top or bottom taskbar, x for a left
    // or right one. crossEnd is exclusive.
    long crossBegin = 0;
    long crossEnd = 0;
};

// The edge for an ABE_* value of ABM_GETTASKBARPOS: ABE_LEFT 0, ABE_TOP 1, ABE_RIGHT 2, ABE_BOTTOM 3. Any other value
// gives no edge.
std::optional<TaskbarEdge> EdgeFromAppBar(unsigned int abeEdge);

// The thickness of the taskbar across its edge, in pixels: the height of a top or bottom taskbar, the width of a left or
// right one. Zero or less when the rectangle is empty.
long TaskbarThickness(TaskbarEdge edge, PixelRect taskbarRect);

// The free span of the widget on the taskbar at dpi (0 counts as 96). It runs from the end of the task list plus the
// tray margin (8 DIP) to the start of the tray minus the same margin. The span is invalid when the taskbar has no
// thickness or when the task list ends after the tray starts. When the two margins leave no room, the span is valid and
// empty (end equals begin).
FreeSpan ComputeFreeSpan(TaskbarEdge edge, PixelRect taskbarRect, const ProbeRects& probeRects, unsigned int dpi);

// A length in DIP to physical pixels at dpi (0 counts as 96): dip * dpi / 96, rounded half away from zero, so 17.5 gives
// 18 and 1.25 gives 1.
long DipToPx(float dip, unsigned int dpi);

// A length in physical pixels to DIP at dpi (0 counts as 96): px * 96 / dpi, not rounded.
float PxToDip(long px, unsigned int dpi);

}  // namespace vitalis
