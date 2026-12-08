#pragma once
// Scroll input of a panel as pure functions (ADR 0016, decision 4): which key scrolls, and how a key or a wheel notch moves
// the scroll state. The panel window (Vitalis/Panels/PanelWindow) reads the keys and the wheel and passes them here. Nothing
// here reads a window or a setting, so tests.exe checks the rules without a display. Sizes are in DIP (1/96 inch).

#include "ScrollModel.h"

namespace vitalis {

// The scroll a key asks for. None: the key does not scroll.
enum class ScrollKey { None, LineUp, LineDown, PageUp, PageDown, Home, End };

// The value of SPI_GETWHEELSCROLLLINES that means WHEEL_PAGESCROLL: a notch scrolls a page.
inline constexpr unsigned kWheelPageScroll = 0xFFFFFFFFu;

// The scroll of a virtual-key code: VK_UP and VK_DOWN move a line, VK_PRIOR and VK_NEXT a page, VK_HOME and VK_END go to the
// ends. Every other key is None.
ScrollKey KeyToScroll(unsigned virtualKey);

// Applies a key to state. A line is lineHeightDip, a page is the step of scroll::Page. Returns true when the offset changed.
// None changes nothing.
bool ApplyScrollKey(scroll::ScrollState& state, ScrollKey key, float lineHeightDip);

// Applies a wheel movement to state. wheelDelta is in units of WHEEL_DELTA (120 per notch), positive for wheel up.
// linesPerNotch comes from SPI_GETWHEELSCROLLLINES: each notch moves that many lines of lineHeightDip. kWheelPageScroll
// makes a notch move one page, and a part of a notch a part of a page. Returns true when the offset changed.
bool ApplyWheel(scroll::ScrollState& state, int wheelDelta, unsigned linesPerNotch, float lineHeightDip);

}  // namespace vitalis
