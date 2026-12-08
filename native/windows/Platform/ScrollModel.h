#pragma once
// Scroll arithmetic of a scrolling region as pure functions, in DIP (1/96 inch). The panel window and the Disk card each
// hold one ScrollState. Nothing here reads a window or a setting, so tests.exe checks the rules without a display.
// The offset is the distance the content is scrolled, measured from the top of the content to the top of the viewport.
// Every function keeps it in [0, MaxOffset]. Sizes are not negative.

namespace vitalis::scroll {

// Units of a wheel notch: WHEEL_DELTA in the Windows SDK.
inline constexpr int kWheelDeltaPerNotch = 120;

struct ScrollState {
    float viewport = 0.0f;  // height of the visible area, DIP
    float content = 0.0f;   // height of the whole content, DIP
    float offset = 0.0f;    // how far the content is scrolled, DIP
};

// The largest offset: content - viewport, or 0 when the content is not taller than the viewport.
float MaxOffset(const ScrollState& state);

// True when the content is taller than the viewport, so the bar is shown.
bool CanScroll(const ScrollState& state);

// Moves the offset back into [0, MaxOffset].
void Clamp(ScrollState& state);

// Sets the viewport and content heights, then clamps the offset to the new range.
void SetSizes(ScrollState& state, float viewport, float content);

// Moves the offset by delta (positive scrolls down the content). Returns true when the offset changed.
bool ScrollBy(ScrollState& state, float delta);

// Moves by a page of 90% of the viewport: down for direction +1, up for -1, and nothing for 0. Returns true when the
// offset changed.
bool Page(ScrollState& state, int direction);

// Moves to the top (Home) or to the bottom (End). Each returns true when the offset changed.
bool Home(ScrollState& state);
bool End(ScrollState& state);

// The offset change for a wheel movement. wheelDelta is in units of kWheelDeltaPerNotch, positive for wheel up. Wheel up
// moves the content down, so the offset falls and the result is negative. linesPerNotch comes from
// SPI_GETWHEELSCROLLLINES and lineHeightDip is the height of one line. A linesPerNotch of WHEEL_PAGESCROLL (UINT_MAX) is
// not special-cased here: the shell turns it into a Page. The result is not clamped; pass it to ScrollBy.
float WheelDelta(int wheelDelta, unsigned linesPerNotch, float lineHeightDip);

// The smallest move that shows [top, bottom], in content coordinates. An item above the viewport is aligned to its top
// and an item below it to its bottom. An item taller than the viewport aligns its top. Returns true when the offset
// changed.
bool ScrollToRevealed(ScrollState& state, float top, float bottom);

// The offset as a share of MaxOffset, in [0, 1]. 0 when the content cannot scroll.
float Fraction(const ScrollState& state);

}  // namespace vitalis::scroll
