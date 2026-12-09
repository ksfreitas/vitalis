// Tests of the disk list geometry (Platform/DiskRowsLayout.h): the selection pill around each row, the row pitch, the card
// height (three rows are shown at a time and the rest scroll), the list viewport and its scroll range, the keyboard focus
// ring and the hit test with the scroll offset. The card metrics are the panel's own (Vitalis/Panels/PanelCommon.h).
#include "TestHarness.h"

#include "Platform/ChartGeometry.h"
#include "Platform/DiskRowsLayout.h"
#include "Vitalis/Panels/PanelGeometry.h"

#include <cmath>
#include <cstddef>

namespace {

using vitalis::disk_rows::Rect;

constexpr float kCardTop = 100.0f;                                                  // top of the card, DIP
constexpr float kCardLeft = vitalis::panel::kPad;                                   // 12
constexpr float kCardRight = vitalis::panel::kWidth - vitalis::panel::kPad;         // 328
constexpr float kTextLeft = 2.0f * vitalis::panel::kPad;                            // 24
constexpr float kTextRight = vitalis::panel::kWidth - 2.0f * vitalis::panel::kPad;  // 316
constexpr std::size_t kMaxRows = 8;

// The rows of the card start below its top padding, the section title and the gap: 144 for this card top.
float RowsTopOf()
{
    return vitalis::disk_rows::RowsTop(kCardTop, vitalis::panel::kPad, vitalis::panel::kTitleHeight,
                                       vitalis::panel::kGap);
}

// The bottom of the section title, from which the first pill is 8 DIP below.
float TitleBottom()
{
    return kCardTop + vitalis::panel::kPad + vitalis::panel::kTitleHeight;
}

float CardHeightOf(std::size_t rows)
{
    return vitalis::disk_rows::CardHeight(rows, vitalis::panel::kPad, vitalis::panel::kTitleHeight,
                                          vitalis::panel::kGap);
}

Rect CardOf(std::size_t rows)
{
    return Rect{kCardLeft, kCardTop, kCardRight, kCardTop + CardHeightOf(rows)};
}

// The selection pill of row index when the list is scrolled by offset, from the row's top and the text column.
Rect PillOf(std::size_t index, float offset = 0.0f)
{
    using namespace vitalis::disk_rows;
    return RowPill(RowContent(RowTop(RowsTopOf(), index) - offset, kTextLeft, kTextRight));
}

// The largest offset of a list of rows rows: its content less its viewport.
float MaxOffsetOf(std::size_t rows)
{
    return vitalis::disk_rows::ContentHeight(rows) - vitalis::disk_rows::ViewportHeight(rows);
}

// The outer edges of the focus ring of a control: 2 DIP outside the pill.
vitalis::panel::DipEdges RingOuterOf(const Rect& pill)
{
    const vitalis::panel::DipEdges control{pill.left, pill.top, pill.right, pill.bottom};
    const vitalis::panel::DipEdges centerline = vitalis::panel::FocusRingCenterline(control);
    const float half = vitalis::panel::kFocusRingWidth / 2.0f;
    return vitalis::panel::DipEdges{centerline.left - half, centerline.top - half, centerline.right + half,
                                    centerline.bottom + half};
}

}  // namespace

// The pill is the content inflated by 8 DIP on each side horizontally and 6 DIP above and below.
TEST(disk_row_pill_is_the_content_inflated_by_eight_and_six_dip)
{
    CHECK_EQ(vitalis::disk_rows::kPillPadX, 8.0f);
    CHECK_EQ(vitalis::disk_rows::kPillPadY, 6.0f);
    const Rect content = vitalis::disk_rows::RowContent(100.0f, kTextLeft, kTextRight);
    const Rect pill = vitalis::disk_rows::RowPill(content);
    CHECK_EQ(pill.left, 16.0f);
    CHECK_EQ(pill.top, 94.0f);
    CHECK_EQ(pill.right, 324.0f);
    CHECK_EQ(pill.bottom, 140.0f);
}

// The text keeps its column and its rows: the content starts at the row top, 24 to 316, and is 34 DIP high.
TEST(disk_row_content_keeps_the_text_column)
{
    const float rowsTop = 100.0f;
    const Rect row0 = vitalis::disk_rows::RowContent(vitalis::disk_rows::RowTop(rowsTop, 0), kTextLeft, kTextRight);
    CHECK_EQ(row0.left, 24.0f);
    CHECK_EQ(row0.top, 100.0f);
    CHECK_EQ(row0.right, 316.0f);
    CHECK_EQ(row0.bottom, 134.0f);
    CHECK_EQ(vitalis::disk_rows::kContentHeight, 34.0f);
    CHECK_EQ(vitalis::disk_rows::RowTop(rowsTop, 1), 148.0f);
}

// The padding scales with the DPI like the other DIP lengths: 96 DPI gives 8 and 6 px, 120 DPI 10 and 7.5 px, 144 DPI 12 and 9 px.
TEST(disk_row_pill_padding_scales_with_dpi)
{
    const Rect content = vitalis::disk_rows::RowContent(100.0f, kTextLeft, kTextRight);
    const Rect pill = vitalis::disk_rows::RowPill(content);
    struct Case {
        float dpi;
        float padXPx;
        float padYPx;
    };
    const Case cases[] = {{96.0f, 8.0f, 6.0f}, {120.0f, 10.0f, 7.5f}, {144.0f, 12.0f, 9.0f}};
    for (const Case& c : cases) {
        CHECK(std::fabs(vitalis::DipsToPixels(content.left - pill.left, c.dpi) - c.padXPx) < 1e-4f);
        CHECK(std::fabs(vitalis::DipsToPixels(content.top - pill.top, c.dpi) - c.padYPx) < 1e-4f);
    }
}

// The pitch holds the content, the padding above and below it, and the 2 DIP gap between two pills: 34 + 12 + 2 = 48.
TEST(disk_row_pitch_holds_the_content_the_padding_and_the_gap)
{
    CHECK_EQ(vitalis::disk_rows::kPillGap, 2.0f);
    CHECK_EQ(vitalis::disk_rows::RowPitch(), 48.0f);
    CHECK(vitalis::disk_rows::RowPitch() >=
          vitalis::disk_rows::kContentHeight + 2.0f * vitalis::disk_rows::kPillPadY + vitalis::disk_rows::kPillGap);
}

// Consecutive pills never overlap, and they are exactly the row gap apart.
TEST(disk_row_pills_do_not_overlap_and_are_one_gap_apart)
{
    for (std::size_t i = 0; i + 1 < kMaxRows; ++i) {
        const Rect upper = PillOf(i);
        const Rect lower = PillOf(i + 1);
        CHECK(lower.top >= upper.bottom);
        CHECK_EQ(lower.top - upper.bottom, vitalis::disk_rows::kPillGap);
    }
}

// The card shows three rows at a time: one, two and three disks give 92, 140 and 188 DIP, and four to eight disks give
// the same 188 DIP card, the rest scrolling inside it (ADR 0016).
TEST(disk_card_height_holds_at_most_three_visible_rows)
{
    CHECK_EQ(CardHeightOf(1), 92.0f);
    CHECK_EQ(CardHeightOf(2), 140.0f);
    CHECK_EQ(CardHeightOf(3), 188.0f);
    for (std::size_t rows = 4; rows <= kMaxRows; ++rows) {
        CHECK_EQ(CardHeightOf(rows), 188.0f);
    }
    // The height is the top padding, the title, the gap, the pill's outset and the viewport, and the bottom padding.
    for (std::size_t rows = 1; rows <= kMaxRows; ++rows) {
        const float expected = vitalis::panel::kPad + vitalis::panel::kTitleHeight + vitalis::panel::kGap +
                               vitalis::disk_rows::kPillPadY + vitalis::disk_rows::ViewportHeight(rows) +
                               vitalis::disk_rows::kCardPadBottom;
        CHECK(CardHeightOf(rows) == expected);
    }
}

// The viewport holds three rows, or fewer when there are fewer; the content holds all of them, and the difference is the
// scroll range. The list starts at the top of the first pill.
TEST(disk_list_viewport_shows_three_rows_and_scrolls_the_rest)
{
    using namespace vitalis::disk_rows;
    CHECK_EQ(ViewportHeight(1), 48.0f);
    CHECK_EQ(ViewportHeight(2), 96.0f);
    CHECK_EQ(ViewportHeight(3), 144.0f);
    CHECK_EQ(ViewportHeight(8), 144.0f);
    CHECK_EQ(ContentHeight(3), 144.0f);
    CHECK_EQ(ContentHeight(8), 384.0f);
    CHECK_EQ(MaxOffsetOf(8), 240.0f);
    CHECK_EQ(MaxOffsetOf(3), 0.0f);
    CHECK_EQ(ListTop(RowsTopOf()), 138.0f);
    CHECK_EQ(ListRowTop(0), 0.0f);
    CHECK_EQ(ListRowTop(7), 336.0f);
    CHECK_EQ(PillHeight(), 46.0f);
    const Rect list = Viewport(RowsTopOf(), kMaxRows, kCardLeft, kCardRight);
    CHECK_EQ(list.top, 138.0f);
    CHECK_EQ(list.bottom, 282.0f);
    // The last row is wholly visible at the end of the scroll range.
    CHECK(ViewPill(RowsTopOf(), kMaxRows, kMaxRows - 1, kTextLeft, kTextRight, MaxOffsetOf(kMaxRows)).whole);
}

// The card keeps 8 DIP of background below the last visible pill and 8 DIP above the first one, so the margins hold with
// the viewport: the first pill is 8 DIP below the title and the last visible pill 8 DIP above the card bottom.
TEST(disk_card_rows_keep_their_margins)
{
    for (std::size_t rows = 1; rows <= kMaxRows; ++rows) {
        const Rect card = CardOf(rows);
        const std::size_t shown = rows < vitalis::disk_rows::kVisibleRows ? rows : vitalis::disk_rows::kVisibleRows;
        CHECK_EQ(PillOf(0).top - TitleBottom(), 8.0f);
        CHECK_EQ(card.bottom - PillOf(shown - 1).bottom, 8.0f);
        for (std::size_t i = 0; i < shown; ++i) {
            const Rect pill = PillOf(i);
            CHECK(pill.left - card.left >= 4.0f);
            CHECK(card.right - pill.right >= 4.0f);
        }
    }
}

// The focus ring is a 2 DIP stroke centered 1 DIP outside the pill, so its outer edge is 2 DIP outside the pill. It
// stays inside the card and does not reach the next pill. With the 8 DIP margins, the ring of the first row is 6 DIP
// below the title and the ring of the last visible row is 6 DIP above the card bottom.
TEST(disk_focus_ring_of_each_row_stays_inside_the_card)
{
    for (std::size_t rows = 1; rows <= kMaxRows; ++rows) {
        const Rect card = CardOf(rows);
        const std::size_t shown = rows < vitalis::disk_rows::kVisibleRows ? rows : vitalis::disk_rows::kVisibleRows;
        for (std::size_t i = 0; i < shown; ++i) {
            const Rect pill = PillOf(i);
            const vitalis::panel::DipEdges outer = RingOuterOf(pill);
            CHECK_EQ(outer.left, pill.left - 2.0f);
            CHECK_EQ(outer.top, pill.top - 2.0f);
            CHECK_EQ(outer.right, pill.right + 2.0f);
            CHECK_EQ(outer.bottom, pill.bottom + 2.0f);
            CHECK(outer.left >= card.left);
            CHECK(outer.top >= card.top);
            CHECK(outer.right <= card.right);
            CHECK(outer.bottom <= card.bottom);
            if (i + 1 < shown) {
                CHECK(outer.bottom <= PillOf(i + 1).top);
            }
            if (i == 0) {
                CHECK_EQ(outer.top - TitleBottom(), 6.0f);
            }
            if (i + 1 == shown) {
                CHECK_EQ(card.bottom - outer.bottom, 6.0f);
            }
        }
    }
}

// A row that is wholly visible, at the top or at the end of the scroll range, keeps its focus ring inside the card and
// below the title, so the ring is never cut by the card.
TEST(disk_focus_ring_of_a_visible_row_stays_inside_the_card_when_scrolled)
{
    for (std::size_t rows = 1; rows <= kMaxRows; ++rows) {
        const Rect card = CardOf(rows);
        const float offsets[] = {0.0f, MaxOffsetOf(rows)};
        for (const float offset : offsets) {
            for (std::size_t i = 0; i < rows; ++i) {
                const vitalis::disk_rows::PillView view =
                    vitalis::disk_rows::ViewPill(RowsTopOf(), rows, i, kTextLeft, kTextRight, offset);
                if (!view.whole) {
                    continue;
                }
                const vitalis::panel::DipEdges outer = RingOuterOf(PillOf(i, offset));
                CHECK(outer.left >= card.left);
                CHECK(outer.right <= card.right);
                CHECK(outer.top >= TitleBottom());
                CHECK(outer.top >= card.top);
                CHECK(outer.bottom <= card.bottom);
            }
        }
    }
}

// The hit test uses the pill: the padding selects the row, the 2 DIP gap between two pills selects nothing.
TEST(disk_row_hit_test_uses_the_pill_not_the_content)
{
    using vitalis::disk_rows::kNoRow;
    using vitalis::disk_rows::RowAt;
    const float rowsTop = RowsTopOf();  // 144: row 0 content 144..178, pill 138..184; row 1 pill 186..232
    const std::size_t rows = 2;
    // Left padding of row 0 (pill starts at 16, text at 24).
    CHECK_EQ(RowAt(rowsTop, rows, kTextLeft, kTextRight, 18.0f, 148.0f), std::size_t{0});
    // Top padding of row 0 (the pill starts at 138, the content at 144).
    CHECK_EQ(RowAt(rowsTop, rows, kTextLeft, kTextRight, 200.0f, 138.5f), std::size_t{0});
    // Bottom padding of row 0 (content ends at 178, pill at 184).
    CHECK_EQ(RowAt(rowsTop, rows, kTextLeft, kTextRight, 200.0f, 183.5f), std::size_t{0});
    // The 2 DIP gap between the pills (184 to 186) selects nothing.
    CHECK_EQ(RowAt(rowsTop, rows, kTextLeft, kTextRight, 200.0f, 184.5f), kNoRow);
    // The first point of row 1 is its pill top.
    CHECK_EQ(RowAt(rowsTop, rows, kTextLeft, kTextRight, 200.0f, 186.0f), std::size_t{1});
    // Above the first pill, and outside the pill horizontally (left edge inclusive, right edge exclusive).
    CHECK_EQ(RowAt(rowsTop, rows, kTextLeft, kTextRight, 200.0f, 137.5f), kNoRow);
    CHECK_EQ(RowAt(rowsTop, rows, kTextLeft, kTextRight, 15.5f, 148.0f), kNoRow);
    CHECK_EQ(RowAt(rowsTop, rows, kTextLeft, kTextRight, 16.0f, 148.0f), std::size_t{0});
    CHECK_EQ(RowAt(rowsTop, rows, kTextLeft, kTextRight, 323.5f, 148.0f), std::size_t{0});
    CHECK_EQ(RowAt(rowsTop, rows, kTextLeft, kTextRight, 324.0f, 148.0f), kNoRow);
    // No rows, no hit.
    CHECK_EQ(RowAt(rowsTop, 0, kTextLeft, kTextRight, 200.0f, 148.0f), kNoRow);
}

// A row below the viewport is not hit: with eight rows the viewport ends 282 DIP from the top, so row 3 (pill 282 to 328)
// is out of view and selects nothing.
TEST(disk_row_below_the_viewport_is_not_hit)
{
    using vitalis::disk_rows::kNoRow;
    using vitalis::disk_rows::RowAt;
    const float rowsTop = RowsTopOf();
    CHECK_EQ(RowAt(rowsTop, kMaxRows, kTextLeft, kTextRight, 200.0f, 250.0f), std::size_t{2});
    CHECK_EQ(RowAt(rowsTop, kMaxRows, kTextLeft, kTextRight, 200.0f, 282.0f), kNoRow);
    CHECK_EQ(RowAt(rowsTop, kMaxRows, kTextLeft, kTextRight, 200.0f, 290.0f), kNoRow);
    CHECK_EQ(RowAt(rowsTop, kMaxRows, kTextLeft, kTextRight, 200.0f, 310.0f), kNoRow);
}

// With the list scrolled by one pitch, row 1 is at the top of the viewport and row 0 has scrolled out: the hit test finds
// the shifted row, not the row at its unscrolled place.
TEST(disk_row_hit_with_offset_finds_the_shifted_row)
{
    using vitalis::disk_rows::kNoRow;
    using vitalis::disk_rows::RowAt;
    const float rowsTop = RowsTopOf();
    const float offset = 48.0f;
    // Row 1 is at 138..184 after the scroll.
    CHECK_EQ(RowAt(rowsTop, kMaxRows, kTextLeft, kTextRight, 200.0f, 150.0f, offset), std::size_t{1});
    CHECK_EQ(RowAt(rowsTop, kMaxRows, kTextLeft, kTextRight, 200.0f, 183.5f, offset), std::size_t{1});
    // The 2 DIP gap below row 1 selects nothing; row 2 starts at 186.
    CHECK_EQ(RowAt(rowsTop, kMaxRows, kTextLeft, kTextRight, 200.0f, 184.5f, offset), kNoRow);
    CHECK_EQ(RowAt(rowsTop, kMaxRows, kTextLeft, kTextRight, 200.0f, 186.0f, offset), std::size_t{2});
    // Row 0 is above the viewport after the scroll: the point above the viewport selects nothing.
    CHECK_EQ(RowAt(rowsTop, kMaxRows, kTextLeft, kTextRight, 200.0f, 137.5f, offset), kNoRow);
    // Without the offset, the same point is row 0.
    CHECK_EQ(RowAt(rowsTop, kMaxRows, kTextLeft, kTextRight, 200.0f, 150.0f), std::size_t{0});
}

// The view of a row in the viewport: the whole pill of a row in view, the lower part of a row that is being scrolled off
// the top, and no view for a row below the viewport or past the row count.
TEST(disk_row_view_reports_the_visible_part)
{
    using vitalis::disk_rows::ViewPill;
    const float rowsTop = RowsTopOf();
    // Eight rows, not scrolled: row 2 (pill 234 to 280) is wholly in the viewport, row 3 (pill 282 to 328) is not in it.
    const auto row2 = ViewPill(rowsTop, kMaxRows, 2, kTextLeft, kTextRight, 0.0f);
    CHECK(row2.any);
    CHECK(row2.whole);
    CHECK(!ViewPill(rowsTop, kMaxRows, 3, kTextLeft, kTextRight, 0.0f).any);
    // Scrolled by 20 DIP, row 0 (pill 118 to 164) shows only 138 to 164.
    const auto row0 = ViewPill(rowsTop, kMaxRows, 0, kTextLeft, kTextRight, 20.0f);
    CHECK(row0.any);
    CHECK(!row0.whole);
    CHECK_EQ(row0.visible.top, 138.0f);
    CHECK_EQ(row0.visible.bottom, 164.0f);
    // A row past the row count has no view.
    CHECK(!ViewPill(rowsTop, kMaxRows, kMaxRows, kTextLeft, kTextRight, 0.0f).any);
}
