#include "TaskbarGeometry.h"

#include "Tokens.h"

#include <algorithm>
#include <cmath>

namespace vitalis {

namespace {

// The DPI of a DIP: 96 units per inch. An unknown DPI (0) counts as this value.
constexpr unsigned int kBaseDpi = 96;

// The values of the ABE_* edge constants of shellapi.h.
constexpr unsigned int kAbeLeft = 0;
constexpr unsigned int kAbeTop = 1;
constexpr unsigned int kAbeRight = 2;
constexpr unsigned int kAbeBottom = 3;

// The DPI to scale by: dpi, or kBaseDpi when dpi is 0.
unsigned int EffectiveDpi(unsigned int dpi)
{
    return dpi == 0 ? kBaseDpi : dpi;
}

// True for a taskbar along the top or the bottom of the screen, whose main axis is x.
bool IsHorizontal(TaskbarEdge edge)
{
    return edge == TaskbarEdge::Top || edge == TaskbarEdge::Bottom;
}

}  // namespace

std::optional<TaskbarEdge> EdgeFromAppBar(unsigned int abeEdge)
{
    switch (abeEdge) {
    case kAbeLeft:
        return TaskbarEdge::Left;
    case kAbeTop:
        return TaskbarEdge::Top;
    case kAbeRight:
        return TaskbarEdge::Right;
    case kAbeBottom:
        return TaskbarEdge::Bottom;
    default:
        return std::nullopt;
    }
}

long TaskbarThickness(TaskbarEdge edge, PixelRect taskbarRect)
{
    return IsHorizontal(edge) ? taskbarRect.bottom - taskbarRect.top : taskbarRect.right - taskbarRect.left;
}

FreeSpan ComputeFreeSpan(TaskbarEdge edge, PixelRect taskbarRect, const ProbeRects& probeRects, unsigned int dpi,
                         WidgetSide side)
{
    const bool horizontal = IsHorizontal(edge);
    const long thickness = TaskbarThickness(edge, taskbarRect);
    // The begin and the end of a rectangle along the taskbar.
    const auto beginOf = [horizontal](const PixelRect& rect) { return horizontal ? rect.left : rect.top; };
    const auto endOf = [horizontal](const PixelRect& rect) { return horizontal ? rect.right : rect.bottom; };
    const PixelRect& widgets = probeRects.widgets;
    const bool widgetsDrawn = widgets.right > widgets.left && widgets.bottom > widgets.top;

    FreeSpan span;
    if (thickness <= 0) {
        return span;
    }
    // The room, before the margins.
    long from = 0;
    long to = 0;
    if (side == WidgetSide::Left) {
        from = beginOf(taskbarRect);
        to = beginOf(probeRects.start);
        if (to < from) {
            return span;
        }
        if (widgetsDrawn && endOf(widgets) <= to) {
            from = endOf(widgets);
        }
    } else {
        from = endOf(probeRects.taskAreaEnd);
        to = beginOf(probeRects.trayStart);
        if (from > to) {
            return span;
        }
        if (widgetsDrawn && beginOf(widgets) >= from && beginOf(widgets) < to) {
            to = beginOf(widgets);
        }
    }

    const long margin = DipToPx(static_cast<float>(tokens::kTaskbarWidgetTrayMargin), dpi);
    span.begin = from + margin;
    span.end = std::max(span.begin, to - margin);
    span.valid = true;
    span.crossBegin = horizontal ? taskbarRect.top : taskbarRect.left;
    span.crossEnd = horizontal ? taskbarRect.bottom : taskbarRect.right;
    return span;
}

long DipToPx(float dip, unsigned int dpi)
{
    const double scaled = static_cast<double>(dip) * static_cast<double>(EffectiveDpi(dpi));
    return std::lround(scaled / static_cast<double>(kBaseDpi));
}

float PxToDip(long px, unsigned int dpi)
{
    return static_cast<float>(px) * static_cast<float>(kBaseDpi) / static_cast<float>(EffectiveDpi(dpi));
}

}  // namespace vitalis
