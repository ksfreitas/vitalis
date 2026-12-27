#include "WidgetLayout.h"

#include "Tokens.h"

#include <algorithm>
#include <cstddef>
#include <string_view>

namespace vitalis {
namespace {

// Sizes in DIP. The widget sizes are tokens (Tokens.h). The others are numbers of contracts.md "Widget drawing",
// or of the macOS menu bar where the contract is silent (MenuBarRendererDrawing.swift).
constexpr float kItemHeight = static_cast<float>(tokens::kTaskbarWidgetItemHeight);
constexpr float kChartWidth = static_cast<float>(tokens::kTaskbarWidgetChartWidth);
constexpr float kChartHeight = static_cast<float>(tokens::kTaskbarWidgetChartHeight);
constexpr float kRingSize = static_cast<float>(tokens::kTaskbarWidgetRingSize);
constexpr float kPartGap = static_cast<float>(tokens::kTaskbarWidgetPartGap);

// The ring is centered at x + 8 with radius 6 and stroke 2, so its outer edge lies 7 DIP from the center. Its ink
// starts 1 DIP into its 16 DIP box.
constexpr float kRingRadius = 6.0f;
constexpr float kRingStroke = 2.0f;
constexpr float kRingInkInset = kRingSize / 2.0f - (kRingRadius + kRingStroke / 2.0f);
constexpr float kGraphicTop = 1.0f;  // the chart, ring and glyph boxes start at y 1
constexpr float kGlyphSize = 16.0f;
constexpr float kArrowSize = 6.0f;
// macOS puts 3 DIP between a fused arrow and its value column. The contract does not give that gap.
constexpr float kArrowRoom = kArrowSize + 3.0f;

// Text sizes and weights of contracts.md.
constexpr float kLabelSize = 8.0f;
constexpr int kBoldWeight = 700;
constexpr int kSemiboldWeight = 600;
constexpr int kMediumWeight = 500;
constexpr float kStackValueSize = 11.0f;
constexpr float kFusedValueSize = 10.0f;
constexpr float kGlyphValueSize = 13.0f;
constexpr float kLabelTracking = 0.6f;  // between letters, not after the last one (macOS)

// A value wider than its column scales down to 70 percent, then clips (contracts.md).
constexpr float kMinimumScale = 0.7f;
constexpr float kFitStep = 0.98f;      // the size steps down by 2 percent, as in macOS, since real advances are not linear
constexpr float kFitEpsilon = 0.001f;  // tolerance of the width comparisons

// The column of a value is as wide as the widest of these (contracts.md). The degree sign is a code unit, so the
// source stays ASCII.
constexpr wchar_t kDegreeSign = static_cast<wchar_t>(0x00B0);
constexpr wchar_t kHundredDegree[] = {L'1', L'0', L'0', kDegreeSign, L'\0'};
constexpr std::wstring_view kReferenceValues[] = {
    L"100%", kHundredDegree, L"999K", L"999M", L"999G", L"999k", L"999m", L"999g", L"999t"};

// A graphic beside a text stack. inkInset is the transparent margin on the left of the graphic box: the gap to the
// stack is measured on ink, so the box starts that much before the gap ends.
struct Graphic {
    WidgetPartKind kind;
    float width;
    float height;
    float inkInset;
};

constexpr Graphic kRingGraphic{WidgetPartKind::Ring, kRingSize, kRingSize, kRingInkInset};
constexpr Graphic kAreaGraphic{WidgetPartKind::Chart, kChartWidth, kChartHeight, 0.0f};
constexpr Graphic kMirroredGraphic{WidgetPartKind::MirroredChart, kChartWidth, kChartHeight, 0.0f};

struct ValueFit {
    float sizeDip = 0.0f;
    bool clipped = false;
};

// Advance width of the label: 8 bold, with the tracking between its letters.
float LabelWidth(std::wstring_view label, const ITextMeasure& measure)
{
    if (label.empty()) {
        return 0.0f;
    }
    const float gaps = static_cast<float>(label.size() - 1);
    return measure.Width(label, kLabelSize, kBoldWeight) + kLabelTracking * gaps;
}

// The widest reference value at a size and weight: the room of a value column.
float ReferenceWidth(const ITextMeasure& measure, float sizeDip, int weight)
{
    float widest = 0.0f;
    for (const std::wstring_view reference : kReferenceValues) {
        widest = std::max(widest, measure.Width(reference, sizeDip, weight));
    }
    return widest;
}

// Stack column: the wider of the label and the reference values, which are set at the stack value size.
float StackColumnWidth(std::wstring_view label, const ITextMeasure& measure)
{
    return std::max(LabelWidth(label, measure), ReferenceWidth(measure, kStackValueSize, kSemiboldWeight));
}

// The size a value is drawn at in its column: its own size, or down to 70 percent when it is wider. Still wider at
// 70 percent, it is clipped.
ValueFit FitValue(std::wstring_view text, float sizeDip, int weight, float columnWidth, const ITextMeasure& measure)
{
    const float limit = columnWidth + kFitEpsilon;
    const float natural = measure.Width(text, sizeDip, weight);
    if (natural <= limit) {
        return ValueFit{sizeDip, false};
    }
    const float floorSize = sizeDip * kMinimumScale;
    float size = std::max(floorSize, sizeDip * columnWidth / natural);
    float textWidth = measure.Width(text, size, weight);
    while (textWidth > limit && size > floorSize) {
        size = std::max(floorSize, size * kFitStep);
        textWidth = measure.Width(text, size, weight);
    }
    return ValueFit{size, textWidth > limit};
}

// Appends one part. An item has at most kMaxWidgetParts parts; the guard only protects the array.
void Append(ItemMeasure& item, WidgetPartKind kind, const WidgetRect& rect, int row = 0, float fontSizeDip = 0.0f,
            bool clipped = false)
{
    if (item.partCount >= kMaxWidgetParts) {
        return;
    }
    WidgetPart& part = item.parts[item.partCount];
    part.kind = kind;
    part.row = row;
    part.rect = rect;
    part.fontSizeDip = fontSizeDip;
    part.clipped = clipped;
    ++item.partCount;
}

// The label and the value in one right-aligned column at x 0, in the band of the stack.
void AppendStack(ItemMeasure& item, const ItemSpec& spec, const ITextMeasure& measure, float column)
{
    const WidgetRect band{0.0f, 0.0f, column, kItemHeight};
    const ValueFit fit = FitValue(spec.value, kStackValueSize, kSemiboldWeight, column, measure);
    Append(item, WidgetPartKind::Label, band, 0, kLabelSize);
    Append(item, WidgetPartKind::Value, band, 0, fit.sizeDip, fit.clipped);
}

// Text stack only: the column is the whole item. Compact does not apply: there is no graphic to stack.
ItemMeasure MeasureStackOnly(const ItemSpec& spec, const ITextMeasure& measure)
{
    ItemMeasure item;
    const float column = StackColumnWidth(spec.label, measure);
    AppendStack(item, spec, measure, column);
    item.width = column;
    item.height = kItemHeight;
    return item;
}

// A text stack beside a graphic (ring or chart). Normal: the graphic starts 5 DIP after the column, measured on ink,
// at y 1. Compact: the stack stays on top, the graphic sits below it at x 0, and the item is 18 + 16 DIP high.
ItemMeasure MeasureStackAndGraphic(const ItemSpec& spec, const ITextMeasure& measure, bool compact,
                                   const Graphic& graphic)
{
    ItemMeasure item;
    const float column = StackColumnWidth(spec.label, measure);
    AppendStack(item, spec, measure, column);
    if (compact) {
        item.width = std::max(column, graphic.width);
        item.height = kItemHeight + graphic.height;
        Append(item, graphic.kind,
               WidgetRect{0.0f, kItemHeight, graphic.width, kItemHeight + graphic.height});
        return item;
    }
    const float left = column + kPartGap - graphic.inkInset;
    item.width = left + graphic.width;
    item.height = kItemHeight;
    Append(item, graphic.kind,
           WidgetRect{left, kGraphicTop, left + graphic.width, kGraphicTop + graphic.height});
    return item;
}

// Glyph item: the value in a column of the 13 DIP reference values, then the 16 DIP glyph 5 DIP after it. The
// transparent left margin of each glyph art is not known here, so the glyph box starts at the gap.
ItemMeasure MeasureGlyph(const ItemSpec& spec, const ITextMeasure& measure)
{
    ItemMeasure item;
    const float column = ReferenceWidth(measure, kGlyphValueSize, kMediumWeight);
    const ValueFit fit = FitValue(spec.value, kGlyphValueSize, kMediumWeight, column, measure);
    const float left = column + kPartGap;
    Append(item, WidgetPartKind::Value, WidgetRect{0.0f, 0.0f, column, kItemHeight}, 0, fit.sizeDip, fit.clipped);
    Append(item, WidgetPartKind::Glyph, WidgetRect{left, kGraphicTop, left + kGlyphSize, kGraphicTop + kGlyphSize});
    item.width = left + kGlyphSize;
    item.height = kItemHeight;
    return item;
}

// Fused network item: an arrow and a value on each of two rows, then the mirrored chart unless the item is the text
// style. The values end at the right edge of the standard 11 DIP value column (macOS). Compact: the rows stay on
// top, the chart sits below them at x 0.
ItemMeasure MeasureFused(const ItemSpec& spec, const ITextMeasure& measure, bool compact)
{
    ItemMeasure item;
    const float column = ReferenceWidth(measure, kStackValueSize, kSemiboldWeight);
    const float rowsWidth = kArrowRoom + column;
    for (int row = 0; row < 2; ++row) {
        const std::wstring_view text = row == 0 ? spec.value : spec.secondValue;
        const ValueFit fit = FitValue(text, kFusedValueSize, kSemiboldWeight, column, measure);
        Append(item, WidgetPartKind::Arrow, WidgetRect{0.0f, 0.0f, kArrowSize, kItemHeight}, row);
        Append(item, WidgetPartKind::Value, WidgetRect{kArrowRoom, 0.0f, rowsWidth, kItemHeight}, row,
               fit.sizeDip, fit.clipped);
    }
    item.width = rowsWidth;
    item.height = kItemHeight;
    if (!spec.chart) {
        return item;
    }
    if (compact) {
        item.width = std::max(rowsWidth, kChartWidth);
        item.height = kItemHeight + kChartHeight;
        Append(item, WidgetPartKind::MirroredChart,
               WidgetRect{0.0f, kItemHeight, kChartWidth, kItemHeight + kChartHeight});
        return item;
    }
    const float left = rowsWidth + kPartGap;
    Append(item, WidgetPartKind::MirroredChart,
           WidgetRect{left, kGraphicTop, left + kChartWidth, kGraphicTop + kChartHeight});
    item.width = left + kChartWidth;
    return item;
}

}  // namespace

ItemMeasure MeasureItem(const ItemSpec& spec, const ITextMeasure& measure, bool compact)
{
    if (spec.kind == WidgetItemKind::Text) {
        return MeasureStackOnly(spec, measure);
    }
    if (spec.kind == WidgetItemKind::Glyph) {
        return MeasureGlyph(spec, measure);
    }
    if (spec.kind == WidgetItemKind::Ring) {
        return MeasureStackAndGraphic(spec, measure, compact, kRingGraphic);
    }
    if (spec.kind == WidgetItemKind::Area) {
        return MeasureStackAndGraphic(spec, measure, compact, kAreaGraphic);
    }
    if (spec.kind == WidgetItemKind::MirroredArea) {
        return MeasureStackAndGraphic(spec, measure, compact, kMirroredGraphic);
    }
    return MeasureFused(spec, measure, compact);
}

// ---- Placement (T058) ----

namespace {

// The gap between two items along the taskbar axis, and the inset of a vertical item from each side of the taskbar.
constexpr float kItemGap = static_cast<float>(tokens::kTaskbarWidgetItemGap);
constexpr float kVerticalInset = static_cast<float>(tokens::kTaskbarWidgetVerticalInset);

// An item's size along the taskbar axis (its length in the span) and across it, in the form it is drawn in. fits is
// false when the item cannot be drawn on this taskbar at all.
struct AxisSize {
    float along = 0.0f;
    float across = 0.0f;
    bool compact = false;
    bool fits = true;
};

// Horizontal: the measured size as it is. Vertical: the length is the height and the thickness is the width. The
// compact form is used when the width is wider than the thickness minus 2 x 4 DIP (Decision 8).
AxisSize MeasureAxis(const PlacementItem& item, bool vertical, float thickness)
{
    if (!vertical) {
        return AxisSize{item.width, item.height, false, true};
    }
    const float room = thickness - 2.0f * kVerticalInset;
    if (item.width <= room + kFitEpsilon) {
        return AxisSize{item.height, item.width, false, true};
    }
    const bool compactFits = item.compactWidth <= room + kFitEpsilon;
    return AxisSize{item.compactHeight, item.compactWidth, true, compactFits};
}

// The number of leading items that fit the span with their gaps. An item that cannot be drawn ends the count, because
// the items after it are dropped first.
std::size_t CountFitting(const std::array<AxisSize, kMaxWidgetItems>& sizes, std::size_t count, float length)
{
    float used = 0.0f;
    for (std::size_t i = 0; i < count; ++i) {
        if (!sizes[i].fits) {
            return i;
        }
        const float needed = (i == 0) ? sizes[i].along : used + kItemGap + sizes[i].along;
        if (needed > length + kFitEpsilon) {
            return i;
        }
        used = needed;
    }
    return count;
}

}  // namespace

PlacementResult WidgetPlacer::Place(const PlacementInput& input, std::int64_t nowMs)
{
    const std::size_t count = std::min(input.itemCount, kMaxWidgetItems);
    std::array<AxisSize, kMaxWidgetItems> sizes{};
    for (std::size_t i = 0; i < count; ++i) {
        sizes[i] = MeasureAxis(input.items[i], input.vertical, input.thickness);
    }
    const std::size_t fit = CountFitting(sizes, count, input.spanEnd - input.spanBegin);

    // Hysteresis: a drop happens at once; a return waits for the same room, seen continuously, for kRestoreDelayMs.
    if (!started_ || fit < shown_) {
        started_ = true;
        shown_ = fit;
        pending_ = false;
    } else if (fit == shown_) {
        pending_ = false;
    } else {
        if (!pending_ || pendingFit_ != fit) {
            pending_ = true;
            pendingFit_ = fit;
            pendingSinceMs_ = nowMs;
        }
        if (nowMs - pendingSinceMs_ >= kRestoreDelayMs) {
            shown_ = fit;
            pending_ = false;
        }
    }

    PlacementResult result;
    result.count = shown_;
    // One shown item from alongStart to alongEnd on the taskbar axis, centered across the thickness.
    const auto place = [&](std::size_t item, float alongStart, float alongEnd) {
        const AxisSize& size = sizes[item];
        const float acrossStart = (input.thickness - size.across) / 2.0f;
        WidgetSlot& slot = result.slots[item];
        slot.index = item;
        slot.compact = size.compact;
        if (input.vertical) {
            slot.rect = WidgetRect{acrossStart, alongStart, acrossStart + size.across, alongEnd};
        } else {
            slot.rect = WidgetRect{alongStart, acrossStart, alongEnd, acrossStart + size.across};
        }
    };
    if (input.fromBegin) {
        // The first item starts at spanBegin, each later one a gap after the one before.
        float cursor = input.spanBegin;
        for (std::size_t item = 0; item < shown_; ++item) {
            const float alongEnd = cursor + sizes[item].along;
            place(item, cursor, alongEnd);
            cursor = alongEnd + kItemGap;
        }
    } else {
        // The shown items stack back from the tray side: the last one ends at spanEnd, each earlier one ends a gap before.
        float cursor = input.spanEnd;
        for (std::size_t index = shown_; index > 0; --index) {
            const std::size_t item = index - 1;
            const float alongStart = cursor - sizes[item].along;
            place(item, alongStart, cursor);
            cursor = alongStart - kItemGap;
        }
    }
    last_ = result;
    return result;
}

std::optional<HitResult> WidgetPlacer::HitTest(WidgetPoint point) const
{
    for (std::size_t i = 0; i < last_.count; ++i) {
        const WidgetSlot& slot = last_.slots[i];
        const WidgetRect& rect = slot.rect;
        if (point.x >= rect.left && point.x < rect.right && point.y >= rect.top && point.y < rect.bottom) {
            return HitResult{slot.index, rect};
        }
    }
    return std::nullopt;
}

bool WidgetPlacer::RestorePending() const
{
    return pending_;
}

}  // namespace vitalis
