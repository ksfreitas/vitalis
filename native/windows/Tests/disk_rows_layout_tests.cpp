// Tests of the disk list geometry (Platform/DiskRowsLayout.h): the selection pill around each row, the row pitch, the card
// height, the keyboard focus ring and the hit test. The card metrics are the panel's own (Vitalis/Panels/PanelCommon.h).
#include "TestHarness.h"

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

// The rows of the card start below its top padding, the section title and the gap.
float RowsTopOf()
{
    return vitalis::disk_rows::RowsTop(kCardTop, vitalis::panel::kPad, vitalis::panel::kTitleHeight,
                                       vitalis::panel::kGap);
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

// The selection pill of row index, from the row's top and the text column.
Rect PillOf(std::size_t index)
{
    using namespace vitalis::disk_rows;
    return RowPill(RowContent(RowTop(RowsTopOf(), index), kTextLeft, kTextRight));
}

// Converts a length in DIP to device pixels at the given DPI (96 DPI is 1 DIP per pixel).
float ToPixels(float dip, float dpi)
{
    return dip * dpi / 96.0f;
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
        CHECK(std::fabs(ToPixels(content.left - pill.left, c.dpi) - c.padXPx) < 1e-4f);
        CHECK(std::fabs(ToPixels(content.top - pill.top, c.dpi) - c.padYPx) < 1e-4f);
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

// The card height for N rows is the top padding, the title, the gap to the first pill, the pill's outset above its
// content, N pitches and the bottom padding. That is 92 DIP for one row, 140 for two and 428 for eight.
TEST(disk_card_height_is_padding_title_rows_and_bottom_padding)
{
    for (std::size_t rows = 1; rows <= kMaxRows; ++rows) {
        const float expected = vitalis::panel::kPad + vitalis::panel::kTitleHeight + vitalis::panel::kGap +
                               vitalis::disk_rows::kPillPadY +
                               vitalis::disk_rows::RowPitch() * static_cast<float>(rows) +
                               vitalis::disk_rows::kCardPadBottom;
        CHECK(CardHeightOf(rows) == expected);
    }
    CHECK_EQ(CardHeightOf(1), 92.0f);
    CHECK_EQ(CardHeightOf(2), 140.0f);
    CHECK_EQ(CardHeightOf(8), 428.0f);
}

// The first pill starts 8 DIP below the title, the last pill ends 8 DIP above the card bottom, and every pill keeps at
// least 4 DIP of card background on the left and on the right.
TEST(disk_card_rows_keep_their_margins)
{
    for (std::size_t rows = 1; rows <= kMaxRows; ++rows) {
        const Rect card = CardOf(rows);
        const float titleBottom = kCardTop + vitalis::panel::kPad + vitalis::panel::kTitleHeight;
        CHECK_EQ(PillOf(0).top - titleBottom, 8.0f);
        CHECK_EQ(card.bottom - PillOf(rows - 1).bottom, 8.0f);
        for (std::size_t i = 0; i < rows; ++i) {
            const Rect pill = PillOf(i);
            CHECK(pill.left - card.left >= 4.0f);
            CHECK(card.right - pill.right >= 4.0f);
        }
    }
}

// The focus ring is a 2 DIP stroke centered 1 DIP outside the pill, so its outer edge is 2 DIP outside the pill. It
// stays inside the card and does not reach the next pill. With the 8 DIP margins, the ring of the first row is 6 DIP
// below the title and the ring of the last row is 6 DIP above the card bottom.
TEST(disk_focus_ring_of_each_row_stays_inside_the_card)
{
    const float half = vitalis::panel::kFocusRingWidth / 2.0f;
    const float titleBottom = kCardTop + vitalis::panel::kPad + vitalis::panel::kTitleHeight;
    for (std::size_t rows = 1; rows <= kMaxRows; ++rows) {
        const Rect card = CardOf(rows);
        for (std::size_t i = 0; i < rows; ++i) {
            const Rect pill = PillOf(i);
            const vitalis::panel::DipEdges control{pill.left, pill.top, pill.right, pill.bottom};
            const vitalis::panel::DipEdges centerline = vitalis::panel::FocusRingCenterline(control);
            const vitalis::panel::DipEdges outer{centerline.left - half, centerline.top - half, centerline.right + half,
                                                 centerline.bottom + half};
            CHECK_EQ(outer.left, pill.left - 2.0f);
            CHECK_EQ(outer.top, pill.top - 2.0f);
            CHECK_EQ(outer.right, pill.right + 2.0f);
            CHECK_EQ(outer.bottom, pill.bottom + 2.0f);
            CHECK(outer.left >= card.left);
            CHECK(outer.top >= card.top);
            CHECK(outer.right <= card.right);
            CHECK(outer.bottom <= card.bottom);
            if (i + 1 < rows) {
                CHECK(outer.bottom <= PillOf(i + 1).top);
            }
            if (i == 0) {
                CHECK_EQ(outer.top - titleBottom, 6.0f);
            }
            if (i + 1 == rows) {
                CHECK_EQ(card.bottom - outer.bottom, 6.0f);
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
