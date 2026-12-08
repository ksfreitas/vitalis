#pragma once
// Content of a panel window (T088; architecture Decision 2; design PopoverPanel and HoverDetail).
//
// The panel window draws the frame (its size, position, corners, backdrop and 1 px border) and asks the
// content for the height it needs and for its painting. The content draws the module's numbers, charts and
// process list with the design tokens. The placeholder content (PlaceholderPanelContent) shows only the module
// name and the hero value, for a module code without a layout (PanelModules.h).
//
// Coordinates are DIPs, relative to the top-left corner of the content rectangle.
// Threading: every call comes from the UI thread that owns the panel window.

#include "Platform/CoreJson.h"
#include "Platform/HistoryResult.h"
#include "Platform/PanelA11yModel.h"
#include "Platform/Tokens.h"

#include <d2d1.h>
#include <dwrite.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace vitalis {

// A history query the content needs: the series keys (comma-separated), the range in seconds and the bucket count.
struct PanelHistoryRequest {
    std::string seriesCsv;
    std::uint32_t rangeS = 0;
    std::uint32_t bars = 0;
};

// A list inside the content that scrolls on its own (the disk list, ADR 0016). rect is the visible area of the list in
// content DIP, contentHeight the height of the whole list and offset how far the list is scrolled, in DIP.
struct InnerScrollInfo {
    D2D1_RECT_F rect{};
    float contentHeight = 0.0f;
    float offset = 0.0f;
};

class IPanelContent {
public:
    virtual ~IPanelContent() = default;

    // The height in DIPs the content needs at widthDip. rt and dwrite may be null when the window has no
    // render target yet; the content then measures from its constants.
    virtual float Measure(float widthDip, ID2D1RenderTarget* rt, IDWriteFactory* dwrite) = 0;

    // Paints the content into rectDip. Called on every paint, so it keeps no drawing state between calls.
    virtual void Draw(ID2D1RenderTarget* rt, const D2D1_RECT_F& rectDip, const tokens::ThemeColors& theme) = 0;

    // Pointer events in DIPs relative to the content rectangle. OnMouseMove returns true when the picture changed (a hover
    // or a focus ring), so the window repaints only then.
    virtual bool OnMouseMove(float x, float y) = 0;
    virtual void OnMouseLeave() = 0;
    virtual void OnClick(float x, float y) = 0;
    // The button went down at (x, y), relative to the content rectangle (pressed visuals). Default: nothing.
    virtual void OnMouseDown(float, float) {}
    // The window gained (true) or lost (false) the keyboard. A lost keyboard clears the focus ring.
    virtual void OnKeyboardFocus(bool) {}
    // The history query due at monoMs (GetTickCount64 clock): the request to run now, or nullopt. Called on every
    // core tick and after every click or key the content used.
    virtual std::optional<PanelHistoryRequest> HistoryDue(std::uint64_t) { return std::nullopt; }
    // The decoded response of the last request.
    virtual void SetHistory(const HistoryResult&) {}

    // A key press (VK_*) in the panel. Returns true when the content used the key. Esc is not passed here:
    // the window reports it to the panel lifecycle (PanelController).
    virtual bool OnKey(unsigned int virtualKey) = 0;

    // The details of the open panel, from vt_panel_details on each core tick. Repaints happen through the window.
    virtual void Update(const PanelData& data) = 0;

    // The module code the content shows (the module field of the layout slot, e.g. "cpu").
    virtual void SetModule(const std::string& module) = 0;

    // The rows of the process card (the process_rows setting, 1 to 50). Called before Measure when the panel opens and
    // when the setting changes. The default does nothing: a content without a process card has no rows.
    virtual void SetProcessRows(int) {}

    // UI Automation (T094, FR-036): the accessible items of the panel, built from the current data and layout. It is
    // pulled when a client asks, so nothing is kept per tick. The default has no items and no name.
    virtual PanelA11yBuilder AccessibleModel(float widthDip, float heightDip) const
    {
        return PanelA11yBuilder(widthDip, heightDip);
    }
    // A range button was invoked or selected through UI Automation: the same change as a click on it. True when the
    // selected range changed.
    virtual bool AccessibleSelectRange(std::size_t) { return false; }
    // The keyboard focus moved to a range button through UI Automation (SetFocus).
    virtual void AccessibleFocusRange(std::size_t) {}
    // A list row of the content (the disk list) was invoked or selected through UI Automation: the same change as a
    // click on it. True when the selection changed.
    virtual bool AccessibleSelectRow(std::size_t) { return false; }
    // The keyboard focus moved to a list row through UI Automation.
    virtual void AccessibleFocusRow(std::size_t) {}
    // The keyboard focus moved to the history chart through UI Automation (SetFocus on the chart item).
    virtual void AccessibleFocusChart() {}

    // The list of the content that scrolls inside the panel (ADR 0016). Returns true and fills info when the content has
    // such a list now (the window then shows a scroll bar over info->rect and sends the wheel there first); false otherwise.
    virtual bool InnerScroll(InnerScrollInfo*) const { return false; }
    // Moves the inner list to offset, in DIP. The content keeps it in range.
    virtual void SetInnerOffset(float) {}
};

}  // namespace vitalis
