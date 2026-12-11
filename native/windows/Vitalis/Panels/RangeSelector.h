#pragma once
// History range selector of a module panel (design ModuleDetails): five app-drawn segmented buttons, 1 h (default), 6 h,
// 12 h, 24 h and 7 days. Pointer and keys drive the RangeSelection state (Platform/RangeSelection.h).
// The selected range is remembered per module for the process lifetime, unless the selector is made with a start index
// only (the history card of a floating window), which reads and writes no memory.

#include "PanelCommon.h"
#include "Platform/RangeSelection.h"

#include <d2d1.h>
#include <dwrite.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace vitalis::panel {

class RangeSelector {
public:
    static constexpr float kHeight = 24.0f;  // segment height
    static constexpr float kGap = 4.0f;      // space between segments

    // Loads the range remembered for module (default 1 h) and remembers each change for it.
    explicit RangeSelector(std::string module);
    // Starts at initialIndex (clamped to the ranges). Reads and writes no per-module memory: no module is named and no change
    // is remembered.
    explicit RangeSelector(std::size_t initialIndex);

    // Called after the selected range changed by a click, a key or Select, with the new index.
    void SetOnSelect(std::function<void(std::size_t)> onSelect);

    std::size_t Index() const { return selection_.Selected(); }
    std::uint32_t Seconds() const { return selection_.Seconds(); }
    RangeSelection& Selection() { return selection_; }  // focus stops and keyboard state; the owner drives Tab
    const RangeSelection& Selection() const { return selection_; }

    // String id of a button label (strings::IDS_PANEL_RANGE_H1, _H6, _H12, _H24, _D7) and of the axis text
    // "since" (strings::IDS_PANEL_AXIS_SINCE_H1 .. _D7). Index outside 0..4 gives the 12 h id.
    static unsigned LabelId(std::size_t index);
    static unsigned SinceLabelId(std::size_t index);

    // Five equal segments across width, kGap apart, kHeight high, left at x and top at y.
    void Layout(float x, float y, float width);
    // Paints the segments. keyboardFocus draws the 2 DIP focus ring outside the focused segment.
    void Draw(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextStyles& styles, const tokens::ThemeColors& theme,
              bool keyboardFocus);

    // Pointer. The pointer methods return true when the visual state changed (repaint).
    bool OnMouseMove(float x, float y);
    void OnMouseLeave();
    bool OnMouseDown(float x, float y);
    void OnMouseUp();
    // Selects the segment under (x, y). Returns true when the selection changed; the change is remembered and reported.
    bool OnClick(float x, float y);
    // Keys through RangeSelection::OnKey. Returns true when the key was used; a change is remembered and reported.
    bool OnKey(unsigned int virtualKey);

    // Selects a button from an accessibility action (UI Automation Invoke or Select), as a click does. Returns true
    // when the selection changed; the change is remembered and reported.
    bool Select(std::size_t index);
    // The rectangle of a button in DIP, as Layout placed it (for the accessible items of the panel).
    D2D1_RECT_F Segment(std::size_t index) const { return SegmentRect(index); }

private:
    static constexpr std::size_t kNone = static_cast<std::size_t>(-1);
    std::size_t HitIndex(float x, float y) const;  // kNone outside the segments
    D2D1_RECT_F SegmentRect(std::size_t index) const;
    // Called after the selection changed: remembers the range for the module (unless the selector has no memory), then calls
    // the callback.
    void NotifySelected();

    std::string module_;
    RangeSelection selection_;
    RangeMemoryKind memory_ = RangeMemoryKind::PerModule;  // None for the selector that was started with an index
    float x_ = 0.0f;
    float y_ = 0.0f;
    float width_ = 0.0f;
    std::size_t hover_ = kNone;
    std::size_t pressed_ = kNone;
    std::function<void(std::size_t)> onSelect_;
};

// Index of the segment of a row of count segments that holds (x, y), or count when none does. The row starts at left and is
// width DIP wide, with RangeSelector::kGap between the segments, and it spans RangeSelector::kHeight DIP down from top. The
// left and top edges belong to the segment; the right and bottom edges do not.
inline std::size_t RangeSegmentAt(float x, float y, float left, float top, float width, std::size_t count)
{
    if (count == 0 || y < top || y >= top + RangeSelector::kHeight) {
        return count;
    }
    const float countF = static_cast<float>(count);
    const float segment = (width - (countF - 1.0f) * RangeSelector::kGap) / countF;
    for (std::size_t i = 0; i < count; ++i) {
        const float segmentLeft = left + static_cast<float>(i) * (segment + RangeSelector::kGap);
        if (x >= segmentLeft && x < segmentLeft + segment) {
            return i;
        }
    }
    return count;
}

}  // namespace vitalis::panel
