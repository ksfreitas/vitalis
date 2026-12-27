#include "PanelFade.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cmath>

namespace vitalis {

void PanelFade::StartIn(std::int64_t nowMs)
{
    Start(0.0, 1.0, kInMs, nowMs);
}

void PanelFade::StartOut(std::int64_t nowMs)
{
    const double from = OpacityAt(nowMs);
    Start(from, 0.0, std::llround(static_cast<double>(kOutMs) * from), nowMs);
}

std::uint8_t PanelFade::Alpha(std::int64_t nowMs)
{
    if (active_ && nowMs - startMs_ >= durationMs_) {
        active_ = false;
    }
    return static_cast<std::uint8_t>(std::lround(OpacityAt(nowMs) * 255.0));
}

bool PanelFade::Active() const
{
    return active_;
}

double PanelFade::OpacityAt(std::int64_t nowMs) const
{
    // A finished run, or a new object, holds its end value.
    if (!active_) {
        return to_;
    }
    const std::int64_t elapsed = nowMs - startMs_;
    if (elapsed >= durationMs_) {
        return to_;
    }
    if (elapsed <= 0) {
        return from_;
    }
    // Here 0 < elapsed < durationMs_, so the division is safe.
    const double fraction = static_cast<double>(elapsed) / static_cast<double>(durationMs_);
    return from_ + (to_ - from_) * fraction;
}

void PanelFade::Start(double from, double to, std::int64_t durationMs, std::int64_t nowMs)
{
    from_ = from;
    to_ = to;
    startMs_ = nowMs;
    durationMs_ = durationMs;
    active_ = true;
}

PanelClosingMessage PanelClosingRoute(unsigned message)
{
    switch (message) {
    case WM_MOUSEMOVE:
    case WM_MOUSELEAVE:
    case WM_MOUSEWHEEL:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_KEYDOWN:
    case WM_VSCROLL:
    case WM_DPICHANGED:
        return PanelClosingMessage::Swallow;
    case WM_ACTIVATE:
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case WM_GETOBJECT:
        return PanelClosingMessage::SystemDefault;
    default:
        return PanelClosingMessage::Handle;
    }
}

}  // namespace vitalis
