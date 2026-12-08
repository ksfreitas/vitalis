#include "ScrollModel.h"

#include <algorithm>

namespace vitalis::scroll {

namespace {

// A page keeps 10% of the old view on screen, so the reader keeps the place.
constexpr float kPageFraction = 0.9f;

// True when a and b differ. Only < and > are used, so the code makes no float equality compare.
bool Differs(float a, float b)
{
    return a < b || b < a;
}

// Sets the offset to value, kept inside [0, MaxOffset], and reports whether the offset moved.
bool MoveTo(ScrollState& state, float value)
{
    const float before = state.offset;
    state.offset = std::clamp(value, 0.0f, MaxOffset(state));
    return Differs(state.offset, before);
}

}  // namespace

float MaxOffset(const ScrollState& state)
{
    return std::max(0.0f, state.content - state.viewport);
}

bool CanScroll(const ScrollState& state)
{
    return MaxOffset(state) > 0.0f;
}

void Clamp(ScrollState& state)
{
    state.offset = std::clamp(state.offset, 0.0f, MaxOffset(state));
}

void SetSizes(ScrollState& state, float viewport, float content)
{
    state.viewport = viewport;
    state.content = content;
    Clamp(state);
}

bool ScrollBy(ScrollState& state, float delta)
{
    return MoveTo(state, state.offset + delta);
}

bool Page(ScrollState& state, int direction)
{
    if (direction == 0) {
        return false;
    }
    const float step = kPageFraction * state.viewport;
    return ScrollBy(state, direction > 0 ? step : -step);
}

bool Home(ScrollState& state)
{
    return MoveTo(state, 0.0f);
}

bool End(ScrollState& state)
{
    return MoveTo(state, MaxOffset(state));
}

float WheelDelta(int wheelDelta, unsigned linesPerNotch, float lineHeightDip)
{
    // Wheel up is a positive delta and moves the content down, so the offset falls: the result is negative for it.
    const float notches = static_cast<float>(wheelDelta) / static_cast<float>(kWheelDeltaPerNotch);
    return -notches * static_cast<float>(linesPerNotch) * lineHeightDip;
}

bool ScrollToRevealed(ScrollState& state, float top, float bottom)
{
    const float visibleBottom = state.offset + state.viewport;
    float target = state.offset;
    if (bottom - top > state.viewport) {
        // Taller than the viewport: its top is shown, so the start of the item is readable.
        target = top;
    } else if (top < state.offset) {
        target = top;
    } else if (bottom > visibleBottom) {
        target = bottom - state.viewport;
    }
    return MoveTo(state, target);
}

float Fraction(const ScrollState& state)
{
    if (!CanScroll(state)) {
        return 0.0f;
    }
    return std::clamp(state.offset / MaxOffset(state), 0.0f, 1.0f);
}

}  // namespace vitalis::scroll
