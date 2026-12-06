#include "RangeSelector.h"

#include "StringIds.h"

#include <utility>

namespace vitalis::panel {

RangeSelector::RangeSelector(std::string module)
    : module_(std::move(module)), selection_(RememberedRange(module_))
{
}

unsigned RangeSelector::LabelId(std::size_t index)
{
    switch (index) {
    case 0:
        return strings::IDS_PANEL_RANGE_H1;
    case 1:
        return strings::IDS_PANEL_RANGE_H6;
    case 2:
        return strings::IDS_PANEL_RANGE_H12;
    case 3:
        return strings::IDS_PANEL_RANGE_H24;
    case 4:
        return strings::IDS_PANEL_RANGE_D7;
    default:
        return strings::IDS_PANEL_RANGE_H12;
    }
}

unsigned RangeSelector::SinceLabelId(std::size_t index)
{
    switch (index) {
    case 0:
        return strings::IDS_PANEL_AXIS_SINCE_H1;
    case 1:
        return strings::IDS_PANEL_AXIS_SINCE_H6;
    case 2:
        return strings::IDS_PANEL_AXIS_SINCE_H12;
    case 3:
        return strings::IDS_PANEL_AXIS_SINCE_H24;
    case 4:
        return strings::IDS_PANEL_AXIS_SINCE_D7;
    default:
        return strings::IDS_PANEL_AXIS_SINCE_H12;
    }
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
    hover_ = kNone;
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
    const std::size_t index = HitIndex(x, y);
    pressed_ = kNone;
    if (index == kNone) {
        return false;
    }
    const bool changed = selection_.Select(index);
    if (changed) {
        RememberRange(module_, selection_.Selected());
    }
    return changed;
}

bool RangeSelector::Select(std::size_t index)
{
    const bool changed = selection_.Select(index);
    if (changed) {
        RememberRange(module_, selection_.Selected());
    }
    return changed;
}

bool RangeSelector::OnKey(unsigned int virtualKey)
{
    const RangeSelection::KeyOutcome outcome = selection_.OnKey(virtualKey);
    if (outcome.changed) {
        RememberRange(module_, selection_.Selected());
    }
    return outcome.handled;
}

std::size_t RangeSelector::HitIndex(float x, float y) const
{
    if (y < y_ || y > y_ + kHeight) {
        return kNone;
    }
    for (std::size_t i = 0; i < kRangeCount; ++i) {
        const D2D1_RECT_F rect = SegmentRect(i);
        if (x >= rect.left && x < rect.right) {
            return i;
        }
    }
    return kNone;
}

D2D1_RECT_F RangeSelector::SegmentRect(std::size_t index) const
{
    const float count = static_cast<float>(kRangeCount);
    const float segment = (width_ - (count - 1.0f) * kGap) / count;
    const float left = x_ + static_cast<float>(index) * (segment + kGap);
    return D2D1::RectF(left, y_, left + segment, y_ + kHeight);
}

}  // namespace vitalis::panel
