#include "PanelScrollInput.h"

namespace vitalis {
namespace {

// Virtual-key codes of the keys that scroll, as the Windows SDK defines them. They are written out here, as in
// Platform/RangeSelection.h, so this file needs no windows.h.
constexpr unsigned int kVkPrior = 0x21;  // VK_PRIOR, Page Up
constexpr unsigned int kVkNext = 0x22;   // VK_NEXT, Page Down
constexpr unsigned int kVkEnd = 0x23;
constexpr unsigned int kVkHome = 0x24;
constexpr unsigned int kVkUp = 0x26;
constexpr unsigned int kVkDown = 0x28;

// The share of the viewport that one page moves. It is the step of scroll::Page, measured on a copy of the state, so the
// wheel and the keys share one rule.
float PageStepDip(const scroll::ScrollState& state)
{
    scroll::ScrollState probe{state.viewport, state.viewport * 2.0f, 0.0f};
    scroll::Page(probe, 1);
    return probe.offset;
}

}  // namespace

ScrollKey KeyToScroll(unsigned virtualKey)
{
    switch (virtualKey) {
    case kVkUp:
        return ScrollKey::LineUp;
    case kVkDown:
        return ScrollKey::LineDown;
    case kVkPrior:
        return ScrollKey::PageUp;
    case kVkNext:
        return ScrollKey::PageDown;
    case kVkHome:
        return ScrollKey::Home;
    case kVkEnd:
        return ScrollKey::End;
    default:
        return ScrollKey::None;
    }
}

bool ApplyScrollKey(scroll::ScrollState& state, ScrollKey key, float lineHeightDip)
{
    switch (key) {
    case ScrollKey::LineUp:
        return scroll::ScrollBy(state, -lineHeightDip);
    case ScrollKey::LineDown:
        return scroll::ScrollBy(state, lineHeightDip);
    case ScrollKey::PageUp:
        return scroll::Page(state, -1);
    case ScrollKey::PageDown:
        return scroll::Page(state, 1);
    case ScrollKey::Home:
        return scroll::Home(state);
    case ScrollKey::End:
        return scroll::End(state);
    case ScrollKey::None:
        break;
    }
    return false;
}

bool ApplyWheel(scroll::ScrollState& state, int wheelDelta, unsigned linesPerNotch, float lineHeightDip)
{
    if (linesPerNotch == kWheelPageScroll) {
        // One notch is one page: the page step is the line of WheelDelta, so a part of a notch moves a part of a page.
        return scroll::ScrollBy(state, scroll::WheelDelta(wheelDelta, 1u, PageStepDip(state)));
    }
    return scroll::ScrollBy(state, scroll::WheelDelta(wheelDelta, linesPerNotch, lineHeightDip));
}

WheelTarget ChooseWheelTarget(bool overInner, const scroll::ScrollState& inner, int wheelDelta)
{
    // A list that fits has no room to move, and a zero delta moves nothing: both go to the window.
    if (!overInner || wheelDelta == 0 || !scroll::CanScroll(inner)) {
        return WheelTarget::Window;
    }
    // Wheel up (positive) moves the list up, so it is at its end at the top; wheel down is at its end at the bottom.
    const bool up = wheelDelta > 0;
    const bool atEnd = up ? inner.offset <= 0.0f : inner.offset >= scroll::MaxOffset(inner);
    return atEnd ? WheelTarget::Window : WheelTarget::Inner;
}

}  // namespace vitalis
