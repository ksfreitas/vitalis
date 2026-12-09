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

// Where a wheel notch goes when the panel has a list that scrolls inside it (the disk list, ADR 0016): Inner moves the list,
// Window moves the panel body.
enum class WheelTarget { Inner, Window };

// The target of a wheel movement. overInner says the pointer is over the inner list; inner is the list's scroll state and
// wheelDelta is in units of WHEEL_DELTA, positive for wheel up. The list takes the notch only when the pointer is over it and
// it can still move that way: a list that fits, a zero delta, a list at its top for wheel up and a list at its end for wheel
// down go to the window, so the notch chains to the body.
WheelTarget ChooseWheelTarget(bool overInner, const scroll::ScrollState& inner, int wheelDelta);

}  // namespace vitalis
