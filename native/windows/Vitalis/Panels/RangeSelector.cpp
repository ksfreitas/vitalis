#include "RangeSelector.h"

#include "Platform/PanelWordIds.h"

#include <utility>

namespace vitalis::panel {

RangeSelector::RangeSelector(std::string module)
    : module_(std::move(module)), selection_(RememberedRange(module_))
{
}

RangeSelector::RangeSelector(std::size_t initialIndex)
    : selection_(initialIndex), memory_(RangeMemoryKind::None)
{
}

void RangeSelector::SetOnSelect(std::function<void(std::size_t)> onSelect)
{
    onSelect_ = std::move(onSelect);
}

unsigned RangeSelector::LabelId(std::size_t index)
{
    return RangeLabelId(index);
}

unsigned RangeSelector::SinceLabelId(std::size_t index)
{
    return RangeSinceLabelId(index);
}

void RangeSelector::Layout(float x, float y, float width)
{
    x_ = x;
    y_ = y;
    width_ = width;
}

void RangeSelector::Draw(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, const TextStyles& styles,
                         const tokens::ThemeColors& theme, bool keyboardFocus)
{
    if (rt == nullptr || !styles.caption) {
        return;
    }
    const std::size_t selected = Index();
    for (std::size_t i = 0; i < kRangeCount; ++i) {
        const D2D1_RECT_F rect = SegmentRect(i);
        tokens::Rgba textColor = theme.kInk;
        if (i == selected) {
            FillRect(rt, rect, theme.kBrand, kSmallRadius);
            textColor = theme.kOnBrand;
        } else if (pressed_ == i) {
            FillRect(rt, rect, theme.kBorder, kSmallRadius);
        } else if (hover_ == i) {
            FillRect(rt, rect, theme.kSurfaceSunken, kSmallRadius);
        } else {
            // Inset by half the 1 DIP stroke so the outline stays inside the segment.
            const D2D1_RECT_F outline =
                D2D1::RectF(rect.left + 0.5f, rect.top + 0.5f, rect.right - 0.5f, rect.bottom - 0.5f);
            StrokeRect(rt, outline, theme.kBorder, kSmallRadius, 1.0f);
        }

        const D2D1_RECT_F labelRect = D2D1::RectF(rect.left, rect.top + 5.0f, rect.right, rect.top + 19.0f);
        DrawLine(rt, dwrite, styles.caption.Get(), Text(LabelId(i)), labelRect, textColor, Align::Center);
    }

    if (keyboardFocus && selection_.Focus() < kRangeCount) {
        // Drawn last and outside the segment, so the ring never covers a fill and is not hidden by a neighbour.
        DrawOutsideFocusRing(rt, SegmentRect(selection_.Focus()), theme, kSmallRadius);
    }
}

bool RangeSelector::OnMouseMove(float x, float y)
{
    const std::size_t index = HitIndex(x, y);
    const bool changed = index != hover_;
    hover_ = index;
    return changed;
}

void RangeSelector::OnMouseLeave()
{
    // No window capture: the release after a leave never arrives, so the press ends with the leave.
    hover_ = kNone;
    pressed_ = kNone;
}

bool RangeSelector::OnMouseDown(float x, float y)
{
    pressed_ = HitIndex(x, y);
    return pressed_ != kNone;
}

void RangeSelector::OnMouseUp()
{
    pressed_ = kNone;
}

bool RangeSelector::OnClick(float x, float y)
{
    // A click selects only the segment the press began on: a press on one segment released on another selects nothing.
    const std::size_t index = HitIndex(x, y);
    const bool matchesPress = index != kNone && index == pressed_;
    pressed_ = kNone;
    if (!matchesPress) {
        return false;
    }
    const bool changed = selection_.Select(index);
    if (changed) {
        NotifySelected();
    }
    return changed;
}

bool RangeSelector::Select(std::size_t index)
{
    const bool changed = selection_.Select(index);
    if (changed) {
        NotifySelected();
    }
    return changed;
}

bool RangeSelector::OnKey(unsigned int virtualKey)
{
    const RangeSelection::KeyOutcome outcome = selection_.OnKey(virtualKey);
    if (outcome.changed) {
        NotifySelected();
    }
    return outcome.handled;
}

void RangeSelector::NotifySelected()
{
    RememberPick(memory_, module_, selection_.Selected());
    if (onSelect_) {
        onSelect_(selection_.Selected());
    }
}

std::size_t RangeSelector::HitIndex(float x, float y) const
{
    const std::size_t index = RangeSegmentAt(x, y, x_, y_, width_, kRangeCount);
    return index < kRangeCount ? index : kNone;
}

D2D1_RECT_F RangeSelector::SegmentRect(std::size_t index) const
{
    const float count = static_cast<float>(kRangeCount);
    const float segment = (width_ - (count - 1.0f) * kGap) / count;
    const float left = x_ + static_cast<float>(index) * (segment + kGap);
    return D2D1::RectF(left, y_, left + segment, y_ + kHeight);
}

}  // namespace vitalis::panel
