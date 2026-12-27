#pragma once
// Taskbar geometry of the taskbar widget, as pure functions (no OS calls): the edge and the thickness of the taskbar from
// its appbar data, the free span on the taskbar axis, at either side of the icons, and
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

// The side of the taskbar the widget is placed on: next to the notification area (Right) or before the Start button
// (Left). On a left or right taskbar, Left is the top and Right is the bottom.
enum class WidgetSide {
    Left,
    Right,
};

// The rectangles that the UI Automation probe reads (ProbeSnapshot in specs/archived/taskbar-widget/contracts.md), in pixels.
struct ProbeRects {
    // The end of the task list: the last app button or, when no app is open, the Start button.
    // On a top or bottom taskbar the end is the right edge; on a left or right taskbar it is the bottom edge.
    PixelRect taskAreaEnd;
    // The start of the tray: the first notification area element. On a top or bottom taskbar the start is the left
    // edge; on a left or right taskbar it is the top edge.
    PixelRect trayStart;
    // The Start button: the left side ends before it.
    PixelRect start;
    // The Widgets button; empty when it is not drawn. It limits the side it is on.
    PixelRect widgets;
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

// The free span of the widget on the taskbar at dpi (0 counts as 96), with the 8 DIP margin at both ends.
// Right: from the end of the task list to the start of the tray, or to the Widgets button when it lies between them.
// Left: from the begin of the taskbar, or the end of the Widgets button when it ends before the Start button, to the Start
// button. The span is invalid when the taskbar has no thickness, when the task list ends after the tray starts (Right),
// or when the Start button begins before the taskbar (Left). When the margins leave no room, the span is valid and empty
// (end equals begin).
FreeSpan ComputeFreeSpan(TaskbarEdge edge, PixelRect taskbarRect, const ProbeRects& probeRects, unsigned int dpi,
                         WidgetSide side = WidgetSide::Right);

// A length in DIP to physical pixels at dpi (0 counts as 96): dip * dpi / 96, rounded half away from zero, so 17.5 gives
// 18 and 1.25 gives 1.
long DipToPx(float dip, unsigned int dpi);

// A length in physical pixels to DIP at dpi (0 counts as 96): px * 96 / dpi, not rounded.
float PxToDip(long px, unsigned int dpi);

}  // namespace vitalis
