// Measure tests of the taskbar widget items (T040, measure part of WidgetLayout). The text goes through a fake
// ITextMeasure, so the expected numbers follow from the sizes in Tokens.h and the rules of
// specs/archived/taskbar-widget/contracts.md ("Widget drawing"). Where the contract is silent, the numbers follow the macOS
// menu bar that the widget mirrors (native/macos/Vitalis/MenuBarRendererDrawing.swift).
//
// The fake font is half an em per character: a text of n characters at size s measures 0.5 x n x s DIP. The
// reference values of a column have four characters, so the stack column is 4 x 0.5 x 11 = 22 DIP and the glyph
// value column is 4 x 0.5 x 13 = 26 DIP. A label of n letters at 8 bold adds 0.6 DIP of tracking per gap.

#include "TestHarness.h"
#include "Platform/WidgetLayout.h"

#include <cmath>
#include <cstddef>
#include <string_view>

namespace {

using vitalis::ITextMeasure;
using vitalis::ItemMeasure;
using vitalis::ItemSpec;
using vitalis::WidgetItemKind;
using vitalis::WidgetPart;
using vitalis::WidgetPartKind;
using vitalis::WidgetRect;

// Every character is half an em wide, whatever the weight.
class HalfEmMeasure final : public ITextMeasure {
public:
    float Width(std::wstring_view text, float sizeDip, int) const override
    {
        return static_cast<float>(text.size()) * 0.5f * sizeDip;
    }
};

bool Near(float a, float b)
{
    return std::fabs(a - b) < 0.01f;
}

bool SameRect(const WidgetRect& rect, float left, float top, float right, float bottom)
{
    return Near(rect.left, left) && Near(rect.top, top) && Near(rect.right, right) && Near(rect.bottom, bottom);
}

ItemSpec MakeSpec(WidgetItemKind kind, std::wstring_view label, std::wstring_view value)
{
    ItemSpec spec;
    spec.kind = kind;
    spec.label = label;
    spec.value = value;
    return spec;
}

// The first part of the kind and the row, or nullptr.
const WidgetPart* FindPart(const ItemMeasure& item, WidgetPartKind kind, int row = 0)
{
    for (std::size_t i = 0; i < item.partCount; ++i) {
        const WidgetPart& part = item.parts[i];
        if (part.kind == kind && part.row == row) {
            return &part;
        }
    }
    return nullptr;
}

}  // namespace

// Stack column = max(label, reference values). MEMORY at 8 bold: 6 x 4 + 5 x 0.6 = 27 DIP, wider than 22.
TEST(WidgetLayoutStackColumnTakesWiderLabel)
{
    const HalfEmMeasure measure{};
    const ItemMeasure item = vitalis::MeasureItem(MakeSpec(WidgetItemKind::Text, L"MEMORY", L"42%"), measure, false);
    const WidgetPart* label = FindPart(item, WidgetPartKind::Label);
    const WidgetPart* value = FindPart(item, WidgetPartKind::Value);
    CHECK(Near(item.width, 27.0f));
    CHECK(Near(item.height, 18.0f));
    CHECK_EQ(item.partCount, static_cast<std::size_t>(2));
    CHECK(label != nullptr && SameRect(label->rect, 0.0f, 0.0f, 27.0f, 18.0f));
    CHECK(value != nullptr && SameRect(value->rect, 0.0f, 0.0f, 27.0f, 18.0f));
    CHECK(value != nullptr && Near(value->fontSizeDip, 11.0f) && !value->clipped);
}

// CPU at 8 bold: 3 x 4 + 2 x 0.6 = 13.2 DIP, narrower than the reference values (22 DIP), so the reference values set the column.
TEST(WidgetLayoutStackColumnTakesWiderReferenceValue)
{
    const HalfEmMeasure measure{};
    const ItemMeasure item = vitalis::MeasureItem(MakeSpec(WidgetItemKind::Text, L"CPU", L"42%"), measure, false);
    const WidgetPart* label = FindPart(item, WidgetPartKind::Label);
    CHECK(Near(item.width, 22.0f));
    CHECK(label != nullptr && SameRect(label->rect, 0.0f, 0.0f, 22.0f, 18.0f));

    // "1234" is exactly the column (4 x 5.5 = 22 DIP): it is drawn at the full 11 DIP.
    const ItemMeasure exact = vitalis::MeasureItem(MakeSpec(WidgetItemKind::Text, L"CPU", L"1234"), measure, false);
    const WidgetPart* value = FindPart(exact, WidgetPartKind::Value);
    CHECK(value != nullptr && Near(value->fontSizeDip, 11.0f) && !value->clipped);
}

// "12345" is 27.5 DIP at 11, wider than the 22 DIP column: the size becomes 11 x 22 / 27.5 = 8.8 DIP and the text fills the column.
TEST(WidgetLayoutValueWiderThanColumnScalesDown)
{
    const HalfEmMeasure measure{};
    const ItemMeasure item = vitalis::MeasureItem(MakeSpec(WidgetItemKind::Text, L"CPU", L"12345"), measure, false);
    const WidgetPart* value = FindPart(item, WidgetPartKind::Value);
    CHECK(Near(item.width, 22.0f));
    CHECK(value != nullptr && Near(value->fontSizeDip, 8.8f) && !value->clipped);
}

// "123456" is 33 DIP at 11. The fit would need 67 percent, so the size stops at 70 percent (7.7 DIP). The text is still
// 23.1 DIP, wider than the column, so it is clipped at the column edge.
TEST(WidgetLayoutValueScalesDownToSeventyPercentThenClips)
{
    const HalfEmMeasure measure{};
    const ItemMeasure item = vitalis::MeasureItem(MakeSpec(WidgetItemKind::Text, L"CPU", L"123456"), measure, false);
    const WidgetPart* value = FindPart(item, WidgetPartKind::Value);
    CHECK(Near(item.width, 22.0f));
    CHECK(value != nullptr && Near(value->fontSizeDip, 7.7f));
    CHECK(value != nullptr && value->clipped);
}

// Glyph item: the 13 DIP value in a column of 26 DIP (4 x 6.5), 5 DIP gap, the 16 DIP glyph at y 1: 26 + 5 + 16 = 47 DIP.
TEST(WidgetLayoutGlyphItemWidth)
{
    const HalfEmMeasure measure{};
    const ItemMeasure item = vitalis::MeasureItem(MakeSpec(WidgetItemKind::Glyph, L"", L"42%"), measure, false);
    const WidgetPart* value = FindPart(item, WidgetPartKind::Value);
    const WidgetPart* glyph = FindPart(item, WidgetPartKind::Glyph);
    CHECK(Near(item.width, 47.0f));
    CHECK(Near(item.height, 18.0f));
    CHECK_EQ(item.partCount, static_cast<std::size_t>(2));
    CHECK(value != nullptr && SameRect(value->rect, 0.0f, 0.0f, 26.0f, 18.0f) && Near(value->fontSizeDip, 13.0f));
    CHECK(glyph != nullptr && SameRect(glyph->rect, 31.0f, 1.0f, 47.0f, 17.0f));
}

// Ring item: stack column 22 DIP. The ring ink starts 5 DIP after the column; the ring is centered at x + 8 with
// radius 6 and stroke 2, so its ink starts 1 DIP into its 16 DIP box. The box is at 26, so the item is 42 DIP wide.
TEST(WidgetLayoutRingItemWidth)
{
    const HalfEmMeasure measure{};
    const ItemMeasure item = vitalis::MeasureItem(MakeSpec(WidgetItemKind::Ring, L"CPU", L"42%"), measure, false);
    const WidgetPart* ring = FindPart(item, WidgetPartKind::Ring);
    CHECK(Near(item.width, 42.0f));
    CHECK(Near(item.height, 18.0f));
    CHECK_EQ(item.partCount, static_cast<std::size_t>(3));
    CHECK(ring != nullptr && SameRect(ring->rect, 26.0f, 1.0f, 42.0f, 17.0f));
}

// Area item: stack column 22 DIP, 5 DIP gap, the 32 by 16 chart at y 1: 22 + 5 + 32 = 59 DIP.
TEST(WidgetLayoutAreaItemWidth)
{
    const HalfEmMeasure measure{};
    const ItemMeasure item = vitalis::MeasureItem(MakeSpec(WidgetItemKind::Area, L"CPU", L"42%"), measure, false);
    const WidgetPart* chart = FindPart(item, WidgetPartKind::Chart);
    CHECK(Near(item.width, 59.0f));
    CHECK(Near(item.height, 18.0f));
    CHECK_EQ(item.partCount, static_cast<std::size_t>(3));
    CHECK(chart != nullptr && SameRect(chart->rect, 27.0f, 1.0f, 59.0f, 17.0f));
}

// Mirrored item: the same box as the area chart, so the same width.
TEST(WidgetLayoutMirroredItemWidth)
{
    const HalfEmMeasure measure{};
    const ItemMeasure item = vitalis::MeasureItem(MakeSpec(WidgetItemKind::MirroredArea, L"DISK", L"1.2M"), measure, false);
    const WidgetPart* chart = FindPart(item, WidgetPartKind::MirroredChart);
    CHECK(Near(item.width, 59.0f));
    CHECK(chart != nullptr && SameRect(chart->rect, 27.0f, 1.0f, 59.0f, 17.0f));
}

// Fused network item: arrow room 9 (arrow 6, 3 DIP gap), value column 22 DIP (the standard 11 DIP column), 5 DIP gap,
// chart 32: 9 + 22 + 5 + 32 = 68 DIP. The 10 DIP values fit the column, so they are not scaled.
TEST(WidgetLayoutFusedNetworkItemWidth)
{
    const HalfEmMeasure measure{};
    ItemSpec spec = MakeSpec(WidgetItemKind::FusedNetwork, L"", L"205k");
    spec.secondValue = L"1.2M";
    const ItemMeasure item = vitalis::MeasureItem(spec, measure, false);
    const WidgetPart* upArrow = FindPart(item, WidgetPartKind::Arrow, 0);
    const WidgetPart* upValue = FindPart(item, WidgetPartKind::Value, 0);
    const WidgetPart* downArrow = FindPart(item, WidgetPartKind::Arrow, 1);
    const WidgetPart* downValue = FindPart(item, WidgetPartKind::Value, 1);
    const WidgetPart* chart = FindPart(item, WidgetPartKind::MirroredChart);
    CHECK(Near(item.width, 68.0f));
    CHECK(Near(item.height, 18.0f));
    CHECK_EQ(item.partCount, static_cast<std::size_t>(5));
    CHECK(upArrow != nullptr && SameRect(upArrow->rect, 0.0f, 0.0f, 6.0f, 18.0f));
    CHECK(upValue != nullptr && SameRect(upValue->rect, 9.0f, 0.0f, 31.0f, 18.0f) && Near(upValue->fontSizeDip, 10.0f));
    CHECK(downArrow != nullptr && SameRect(downArrow->rect, 0.0f, 0.0f, 6.0f, 18.0f));
    CHECK(downValue != nullptr && SameRect(downValue->rect, 9.0f, 0.0f, 31.0f, 18.0f) && Near(downValue->fontSizeDip, 10.0f));
    CHECK(chart != nullptr && SameRect(chart->rect, 36.0f, 1.0f, 68.0f, 17.0f));
}

// The text style of the fused item has no mirrored chart: the rows alone, 9 + 22 = 31 DIP.
TEST(WidgetLayoutFusedNetworkTextStyleHasNoChart)
{
    const HalfEmMeasure measure{};
    ItemSpec spec = MakeSpec(WidgetItemKind::FusedNetwork, L"", L"205k");
    spec.secondValue = L"1.2M";
    spec.chart = false;
    const ItemMeasure item = vitalis::MeasureItem(spec, measure, false);
    CHECK(Near(item.width, 31.0f));
    CHECK(Near(item.height, 18.0f));
    CHECK_EQ(item.partCount, static_cast<std::size_t>(4));
}

// Compact area item (vertical taskbar): the stack above the chart, 18 + 16 high. Width is the wider of the stack
// (22 DIP) and the chart (32 DIP). Every part starts at x 0.
TEST(WidgetLayoutCompactAreaStacksAboveChart)
{
    const HalfEmMeasure measure{};
    const ItemMeasure item = vitalis::MeasureItem(MakeSpec(WidgetItemKind::Area, L"CPU", L"42%"), measure, true);
    const WidgetPart* label = FindPart(item, WidgetPartKind::Label);
    const WidgetPart* value = FindPart(item, WidgetPartKind::Value);
    const WidgetPart* chart = FindPart(item, WidgetPartKind::Chart);
    CHECK(Near(item.width, 32.0f));
    CHECK(Near(item.height, 34.0f));
    CHECK_EQ(item.partCount, static_cast<std::size_t>(3));
    CHECK(label != nullptr && SameRect(label->rect, 0.0f, 0.0f, 22.0f, 18.0f));
    CHECK(value != nullptr && SameRect(value->rect, 0.0f, 0.0f, 22.0f, 18.0f));
    CHECK(chart != nullptr && SameRect(chart->rect, 0.0f, 18.0f, 32.0f, 34.0f));
}

// Compact ring: the 27 DIP label is wider than the 16 DIP ring, so the stack sets the width.
TEST(WidgetLayoutCompactRingWiderStackSetsWidth)
{
    const HalfEmMeasure measure{};
    const ItemMeasure item = vitalis::MeasureItem(MakeSpec(WidgetItemKind::Ring, L"MEMORY", L"42%"), measure, true);
    const WidgetPart* ring = FindPart(item, WidgetPartKind::Ring);
    CHECK(Near(item.width, 27.0f));
    CHECK(Near(item.height, 34.0f));
    CHECK(ring != nullptr && SameRect(ring->rect, 0.0f, 18.0f, 16.0f, 34.0f));
}

// Compact fused item: the two rows (31 DIP) above the mirrored chart (32 DIP), 34 high in all.
TEST(WidgetLayoutCompactFusedStacksRowsAboveChart)
{
    const HalfEmMeasure measure{};
    ItemSpec spec = MakeSpec(WidgetItemKind::FusedNetwork, L"", L"205k");
    spec.secondValue = L"1.2M";
    const ItemMeasure item = vitalis::MeasureItem(spec, measure, true);
    const WidgetPart* chart = FindPart(item, WidgetPartKind::MirroredChart);
    CHECK(Near(item.width, 32.0f));
    CHECK(Near(item.height, 34.0f));
    CHECK_EQ(item.partCount, static_cast<std::size_t>(5));
    CHECK(chart != nullptr && SameRect(chart->rect, 0.0f, 18.0f, 32.0f, 34.0f));
}

// The contract gives no compact form for text and glyph items: the flag leaves them as they are.
TEST(WidgetLayoutCompactHasNoEffectOnTextAndGlyph)
{
    const HalfEmMeasure measure{};
    const ItemMeasure text = vitalis::MeasureItem(MakeSpec(WidgetItemKind::Text, L"CPU", L"42%"), measure, true);
    CHECK(Near(text.width, 22.0f));
    CHECK(Near(text.height, 18.0f));
    CHECK_EQ(text.partCount, static_cast<std::size_t>(2));

    const ItemMeasure glyph = vitalis::MeasureItem(MakeSpec(WidgetItemKind::Glyph, L"", L"42%"), measure, true);
    CHECK(Near(glyph.width, 47.0f));
    CHECK(Near(glyph.height, 18.0f));
    CHECK_EQ(glyph.partCount, static_cast<std::size_t>(2));
}

// ---- Placement (T057) ----
//
// The placement takes the measured items in layout order and the free span of the taskbar. Rectangles are in the
// taskbar frame, DIP from the taskbar's top-left corner. Horizontal: items left to right, the last one ending at
// spanEnd (the tray side), 14 DIP apart, centered across the thickness. Vertical: items top to bottom, the last one
// ending at spanEnd, the compact form for an item wider than the thickness minus 2 x 4 DIP (architecture Decision 8).

namespace {

// An input with the given orientation and span; items are added with AddItem.
vitalis::PlacementInput MakeInput(bool vertical, float spanBegin, float spanEnd, float thickness)
{
    vitalis::PlacementInput input;
    input.vertical = vertical;
    input.spanBegin = spanBegin;
    input.spanEnd = spanEnd;
    input.thickness = thickness;
    return input;
}

// Appends an item after the ones already in the input.
void AddItem(vitalis::PlacementInput& input, float width, float height, float compactWidth, float compactHeight)
{
    vitalis::PlacementItem& item = input.items[input.itemCount];
    item.width = width;
    item.height = height;
    item.compactWidth = compactWidth;
    item.compactHeight = compactHeight;
    ++input.itemCount;
}

// Appends an item whose compact form has the same size as its normal form (text and glyph items).
void AddPlainItem(vitalis::PlacementInput& input, float width, float height)
{
    AddItem(input, width, height, width, height);
}

}  // namespace

// Horizontal: the last item ends at the tray side (300), the first one ends 14 DIP before the last one starts. Both are
// centered on the 48 DIP thickness: top (48 - 18) / 2 = 15.
TEST(WidgetPlacerHorizontalItemsRightAlignedAndCentered)
{
    vitalis::PlacementInput input = MakeInput(false, 100.0f, 300.0f, 48.0f);
    AddPlainItem(input, 20.0f, 18.0f);
    AddPlainItem(input, 30.0f, 18.0f);
    vitalis::WidgetPlacer placer;
    const vitalis::PlacementResult result = placer.Place(input, 0);
    CHECK_EQ(result.count, static_cast<std::size_t>(2));
    CHECK_EQ(result.slots[0].index, static_cast<std::size_t>(0));
    CHECK_EQ(result.slots[1].index, static_cast<std::size_t>(1));
    CHECK(!result.slots[0].compact && !result.slots[1].compact);
    CHECK(SameRect(result.slots[1].rect, 270.0f, 15.0f, 300.0f, 33.0f));
    CHECK(SameRect(result.slots[0].rect, 236.0f, 15.0f, 256.0f, 33.0f));
    CHECK(Near(result.slots[1].rect.left - result.slots[0].rect.right, 14.0f));
}

// Vertical, thickness 48 leaves 40 DIP for an item. The 22 DIP item keeps its normal form. The 59 DIP item is wider than
// 40, so it takes its compact form, 32 x 34. The last item ends at the bottom tray side (400); the first one ends 14 DIP
// above it. Across the thickness each is centered: left (48 - 22) / 2 = 13 and (48 - 32) / 2 = 8.
TEST(WidgetPlacerVerticalItemsBottomAlignedWithCompactForm)
{
    vitalis::PlacementInput input = MakeInput(true, 0.0f, 400.0f, 48.0f);
    AddPlainItem(input, 22.0f, 18.0f);
    AddItem(input, 59.0f, 18.0f, 32.0f, 34.0f);
    vitalis::WidgetPlacer placer;
    const vitalis::PlacementResult result = placer.Place(input, 0);
    CHECK_EQ(result.count, static_cast<std::size_t>(2));
    CHECK(!result.slots[0].compact);
    CHECK(result.slots[1].compact);
    CHECK(SameRect(result.slots[1].rect, 8.0f, 366.0f, 40.0f, 400.0f));
    CHECK(SameRect(result.slots[0].rect, 13.0f, 334.0f, 35.0f, 352.0f));
}

// Vertical, thickness 48: an item whose compact form is still wider than 40 DIP cannot be drawn, so it is not shown.
TEST(WidgetPlacerVerticalItemTooWideEvenCompactIsNotShown)
{
    vitalis::PlacementInput input = MakeInput(true, 0.0f, 400.0f, 48.0f);
    AddItem(input, 60.0f, 18.0f, 50.0f, 34.0f);
    vitalis::WidgetPlacer placer;
    const vitalis::PlacementResult result = placer.Place(input, 0);
    CHECK_EQ(result.count, static_cast<std::size_t>(0));
}

// Three 100 DIP items need 328 DIP (two gaps of 14). A span of 214 DIP fits two: the last item is dropped, the first two
// keep their places, and the second one ends at the tray side.
TEST(WidgetPlacerDropsItemsFromTheEndOfTheOrder)
{
    vitalis::PlacementInput input = MakeInput(false, 0.0f, 400.0f, 48.0f);
    AddPlainItem(input, 100.0f, 18.0f);
    AddPlainItem(input, 100.0f, 18.0f);
    AddPlainItem(input, 100.0f, 18.0f);
    vitalis::WidgetPlacer placer;
    CHECK_EQ(placer.Place(input, 0).count, static_cast<std::size_t>(3));

    input.spanEnd = 214.0f;
    const vitalis::PlacementResult result = placer.Place(input, 0);
    CHECK_EQ(result.count, static_cast<std::size_t>(2));
    CHECK_EQ(result.slots[0].index, static_cast<std::size_t>(0));
    CHECK_EQ(result.slots[1].index, static_cast<std::size_t>(1));
    CHECK(SameRect(result.slots[0].rect, 0.0f, 15.0f, 100.0f, 33.0f));
    CHECK(SameRect(result.slots[1].rect, 114.0f, 15.0f, 214.0f, 33.0f));
}

// A span too short for the first item gives an empty result, and no point hits anything.
TEST(WidgetPlacerNoFittingItemGivesEmptyResult)
{
    vitalis::PlacementInput input = MakeInput(false, 0.0f, 50.0f, 48.0f);
    AddPlainItem(input, 100.0f, 18.0f);
    vitalis::WidgetPlacer placer;
    const vitalis::PlacementResult result = placer.Place(input, 0);
    CHECK_EQ(result.count, static_cast<std::size_t>(0));
    const auto hit = placer.HitTest(vitalis::WidgetPoint{25.0f, 24.0f});
    CHECK(!hit.has_value());
}

// Dropping is at once. A dropped item returns only after the span has had room for it for 1000 ms.
TEST(WidgetPlacerDroppedItemReturnsAfterOneSecondOfRoom)
{
    vitalis::PlacementInput input = MakeInput(false, 0.0f, 400.0f, 48.0f);
    AddPlainItem(input, 100.0f, 18.0f);
    AddPlainItem(input, 100.0f, 18.0f);
    AddPlainItem(input, 100.0f, 18.0f);
    vitalis::WidgetPlacer placer;
    CHECK_EQ(placer.Place(input, 0).count, static_cast<std::size_t>(3));

    // The span shrinks: two items fit, so the last one is dropped at once.
    input.spanEnd = 214.0f;
    CHECK_EQ(placer.Place(input, 1000).count, static_cast<std::size_t>(2));

    // Room for three returns: the third item comes back only after 1000 ms of it.
    input.spanEnd = 400.0f;
    CHECK_EQ(placer.Place(input, 2000).count, static_cast<std::size_t>(2));
    CHECK_EQ(placer.Place(input, 2999).count, static_cast<std::size_t>(2));
    CHECK_EQ(placer.Place(input, 3000).count, static_cast<std::size_t>(3));
}

// Room that breaks before 1000 ms is lost: the wait starts again when the room returns.
TEST(WidgetPlacerRoomMustBeContinuousToRestore)
{
    vitalis::PlacementInput input = MakeInput(false, 0.0f, 400.0f, 48.0f);
    AddPlainItem(input, 100.0f, 18.0f);
    AddPlainItem(input, 100.0f, 18.0f);
    AddPlainItem(input, 100.0f, 18.0f);
    vitalis::WidgetPlacer placer;
    CHECK_EQ(placer.Place(input, 0).count, static_cast<std::size_t>(3));

    input.spanEnd = 214.0f;
    CHECK_EQ(placer.Place(input, 1000).count, static_cast<std::size_t>(2));

    // Room seen from 2000 ms, lost at 2500 ms, seen again from 3000 ms: the third item returns at 4000 ms only.
    input.spanEnd = 400.0f;
    CHECK_EQ(placer.Place(input, 2000).count, static_cast<std::size_t>(2));
    input.spanEnd = 214.0f;
    CHECK_EQ(placer.Place(input, 2500).count, static_cast<std::size_t>(2));
    input.spanEnd = 400.0f;
    CHECK_EQ(placer.Place(input, 3000).count, static_cast<std::size_t>(2));
    CHECK_EQ(placer.Place(input, 3999).count, static_cast<std::size_t>(2));
    CHECK_EQ(placer.Place(input, 4000).count, static_cast<std::size_t>(3));
}

// From empty, one item returns only after the span has fit it for 1000 ms.
TEST(WidgetPlacerEmptyReturnsOneItemAfterOneSecond)
{
    vitalis::PlacementInput input = MakeInput(false, 0.0f, 50.0f, 48.0f);
    AddPlainItem(input, 100.0f, 18.0f);
    vitalis::WidgetPlacer placer;
    CHECK_EQ(placer.Place(input, 0).count, static_cast<std::size_t>(0));

    input.spanEnd = 150.0f;
    CHECK_EQ(placer.Place(input, 100).count, static_cast<std::size_t>(0));
    CHECK_EQ(placer.Place(input, 1099).count, static_cast<std::size_t>(0));
    CHECK_EQ(placer.Place(input, 1100).count, static_cast<std::size_t>(1));
}

// Hit test: a point inside a shown item gives its index and rectangle. The 14 DIP gap, the band above the items and the
// area beyond the span give none. Before any Place there is nothing to hit.
TEST(WidgetPlacerHitTestFindsItemRectangle)
{
    vitalis::WidgetPlacer fresh;
    const auto beforePlace = fresh.HitTest(vitalis::WidgetPoint{350.0f, 24.0f});
    CHECK(!beforePlace.has_value());

    // Items at x 186 to 286 and 300 to 400, y 15 to 33.
    vitalis::PlacementInput input = MakeInput(false, 0.0f, 400.0f, 48.0f);
    AddPlainItem(input, 100.0f, 18.0f);
    AddPlainItem(input, 100.0f, 18.0f);
    vitalis::WidgetPlacer placer;
    placer.Place(input, 0);

    const auto later = placer.HitTest(vitalis::WidgetPoint{350.0f, 24.0f});
    CHECK(later.has_value());
    if (later.has_value()) {
        CHECK_EQ(later->index, static_cast<std::size_t>(1));
        CHECK(SameRect(later->rect, 300.0f, 15.0f, 400.0f, 33.0f));
    }
    const auto earlier = placer.HitTest(vitalis::WidgetPoint{200.0f, 20.0f});
    CHECK(earlier.has_value());
    if (earlier.has_value()) {
        CHECK_EQ(earlier->index, static_cast<std::size_t>(0));
        CHECK(SameRect(earlier->rect, 186.0f, 15.0f, 286.0f, 33.0f));
    }
    const auto inGap = placer.HitTest(vitalis::WidgetPoint{290.0f, 24.0f});
    const auto aboveItems = placer.HitTest(vitalis::WidgetPoint{350.0f, 5.0f});
    const auto beyondSpan = placer.HitTest(vitalis::WidgetPoint{450.0f, 24.0f});
    CHECK(!inGap.has_value());
    CHECK(!aboveItems.has_value());
    CHECK(!beyondSpan.has_value());
}

// Hit test edges: the left and top edges of a rectangle are inside, the right and bottom edges are outside (half-open).
// The second item of the layout below is at x 300 to 400 and y 15 to 33.
TEST(WidgetPlacerHitTestHalfOpenEdges)
{
    vitalis::PlacementInput input = MakeInput(false, 0.0f, 400.0f, 48.0f);
    AddPlainItem(input, 100.0f, 18.0f);
    AddPlainItem(input, 100.0f, 18.0f);
    vitalis::WidgetPlacer placer;
    placer.Place(input, 0);

    const auto leftTopCorner = placer.HitTest(vitalis::WidgetPoint{300.0f, 15.0f});
    CHECK(leftTopCorner.has_value());
    if (leftTopCorner.has_value()) {
        CHECK_EQ(leftTopCorner->index, static_cast<std::size_t>(1));
    }
    const auto justInside = placer.HitTest(vitalis::WidgetPoint{399.5f, 32.5f});
    CHECK(justInside.has_value());
    if (justInside.has_value()) {
        CHECK_EQ(justInside->index, static_cast<std::size_t>(1));
    }
    CHECK(!placer.HitTest(vitalis::WidgetPoint{400.0f, 24.0f}).has_value());  // right edge is outside
    CHECK(!placer.HitTest(vitalis::WidgetPoint{350.0f, 33.0f}).has_value());  // bottom edge is outside
    CHECK(!placer.HitTest(vitalis::WidgetPoint{350.0f, 14.5f}).has_value());  // above the top edge
    CHECK(!placer.HitTest(vitalis::WidgetPoint{299.5f, 24.0f}).has_value());  // in the gap, left of the edge
}

// Vertical, thickness 48: the normal form is kept while the width is exactly the room (48 - 2 x 4 = 40 DIP); 0.5 DIP
// wider takes the compact form. The 18 DIP item stays at x 4 to 44 and y 382 to 400; the compact one is at x 8 to 40
// and y 366 to 400.
TEST(WidgetPlacerCompactThresholdAtExactRoomAndAbove)
{
    vitalis::PlacementInput atRoom = MakeInput(true, 0.0f, 400.0f, 48.0f);
    AddItem(atRoom, 40.0f, 18.0f, 32.0f, 34.0f);
    vitalis::WidgetPlacer exactPlacer;
    const vitalis::PlacementResult exact = exactPlacer.Place(atRoom, 0);
    CHECK_EQ(exact.count, static_cast<std::size_t>(1));
    CHECK(!exact.slots[0].compact);
    CHECK(SameRect(exact.slots[0].rect, 4.0f, 382.0f, 44.0f, 400.0f));

    vitalis::PlacementInput above = MakeInput(true, 0.0f, 400.0f, 48.0f);
    AddItem(above, 40.5f, 18.0f, 32.0f, 34.0f);
    vitalis::WidgetPlacer abovePlacer;
    const vitalis::PlacementResult compact = abovePlacer.Place(above, 0);
    CHECK_EQ(compact.count, static_cast<std::size_t>(1));
    CHECK(compact.slots[0].compact);
    CHECK(SameRect(compact.slots[0].rect, 8.0f, 366.0f, 40.0f, 400.0f));
}

// Zero items give an empty result, and no point hits anything, even at the origin.
TEST(WidgetPlacerZeroItemsGivesEmptyResultAndNoHit)
{
    const vitalis::PlacementInput input = MakeInput(false, 0.0f, 400.0f, 48.0f);
    vitalis::WidgetPlacer placer;
    const vitalis::PlacementResult result = placer.Place(input, 0);
    CHECK_EQ(result.count, static_cast<std::size_t>(0));
    CHECK(!placer.HitTest(vitalis::WidgetPoint{0.0f, 0.0f}).has_value());
    CHECK(!placer.HitTest(vitalis::WidgetPoint{24.0f, 24.0f}).has_value());
}

// RestorePending is true from the first room seen for more items than are shown, until the restore completes. The host
// places again on each tick while it is true.
TEST(WidgetPlacerRestorePendingWhileTheRestoreWaits)
{
    vitalis::PlacementInput input = MakeInput(false, 0.0f, 400.0f, 48.0f);
    AddPlainItem(input, 100.0f, 18.0f);
    AddPlainItem(input, 100.0f, 18.0f);
    AddPlainItem(input, 100.0f, 18.0f);
    vitalis::WidgetPlacer placer;
    CHECK_EQ(placer.Place(input, 0).count, static_cast<std::size_t>(3));
    CHECK(!placer.RestorePending());

    // A drop is at once and leaves nothing pending.
    input.spanEnd = 214.0f;
    CHECK_EQ(placer.Place(input, 1000).count, static_cast<std::size_t>(2));
    CHECK(!placer.RestorePending());

    // Room for the third item is seen at 2000 ms: pending until 3000 ms, when it is shown.
    input.spanEnd = 400.0f;
    CHECK_EQ(placer.Place(input, 2000).count, static_cast<std::size_t>(2));
    CHECK(placer.RestorePending());
    CHECK_EQ(placer.Place(input, 2999).count, static_cast<std::size_t>(2));
    CHECK(placer.RestorePending());
    CHECK_EQ(placer.Place(input, 3000).count, static_cast<std::size_t>(3));
    CHECK(!placer.RestorePending());
}

// ---- Stacking from the begin of the span (the left position) ----

TEST(WidgetPlacerFromBeginItemsStartAtTheSpanBeginAndAreCentered)
{
    vitalis::PlacementInput input = MakeInput(false, 100.0f, 400.0f, 48.0f);
    input.fromBegin = true;
    AddPlainItem(input, 20.0f, 18.0f);
    AddPlainItem(input, 30.0f, 18.0f);
    vitalis::WidgetPlacer placer;
    const vitalis::PlacementResult result = placer.Place(input, 0);
    CHECK_EQ(result.count, static_cast<std::size_t>(2));
    CHECK(SameRect(result.slots[0].rect, 100.0f, 15.0f, 120.0f, 33.0f));
    CHECK(SameRect(result.slots[1].rect, 134.0f, 15.0f, 164.0f, 33.0f));
    const auto first = placer.HitTest(vitalis::WidgetPoint{110.0f, 24.0f});
    CHECK(first.has_value());
    if (first.has_value()) {
        CHECK_EQ(first->index, static_cast<std::size_t>(0));
    }
    const auto second = placer.HitTest(vitalis::WidgetPoint{150.0f, 24.0f});
    CHECK(second.has_value());
    if (second.has_value()) {
        CHECK_EQ(second->index, static_cast<std::size_t>(1));
    }
    CHECK(!placer.HitTest(vitalis::WidgetPoint{127.0f, 24.0f}).has_value());
}

TEST(WidgetPlacerFromBeginDropsFromTheEndOfTheOrderAndRestoresAfterOneSecond)
{
    vitalis::PlacementInput input = MakeInput(false, 0.0f, 400.0f, 48.0f);
    input.fromBegin = true;
    AddPlainItem(input, 100.0f, 18.0f);
    AddPlainItem(input, 100.0f, 18.0f);
    AddPlainItem(input, 100.0f, 18.0f);
    vitalis::WidgetPlacer placer;
    CHECK_EQ(placer.Place(input, 0).count, static_cast<std::size_t>(3));

    input.spanEnd = 214.0f;
    const vitalis::PlacementResult dropped = placer.Place(input, 1000);
    CHECK_EQ(dropped.count, static_cast<std::size_t>(2));
    CHECK(SameRect(dropped.slots[0].rect, 0.0f, 15.0f, 100.0f, 33.0f));
    CHECK(SameRect(dropped.slots[1].rect, 114.0f, 15.0f, 214.0f, 33.0f));

    input.spanEnd = 400.0f;
    CHECK_EQ(placer.Place(input, 2000).count, static_cast<std::size_t>(2));
    CHECK_EQ(placer.Place(input, 3000).count, static_cast<std::size_t>(3));
}

TEST(WidgetPlacerFromBeginVerticalItemsStartAtTheTop)
{
    vitalis::PlacementInput input = MakeInput(true, 10.0f, 400.0f, 48.0f);
    input.fromBegin = true;
    AddPlainItem(input, 22.0f, 18.0f);
    AddItem(input, 59.0f, 18.0f, 32.0f, 34.0f);
    vitalis::WidgetPlacer placer;
    const vitalis::PlacementResult result = placer.Place(input, 0);
    CHECK_EQ(result.count, static_cast<std::size_t>(2));
    CHECK(result.slots[1].compact);
    CHECK(SameRect(result.slots[0].rect, 13.0f, 10.0f, 35.0f, 28.0f));
    CHECK(SameRect(result.slots[1].rect, 8.0f, 42.0f, 40.0f, 76.0f));
}
