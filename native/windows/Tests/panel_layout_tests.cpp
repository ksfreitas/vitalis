// Tests of the card heights of the module panels (Vitalis/Panels/PanelGeometry.h). The process card always reserves
// the same rows, so the height of the panel does not change from tick to tick when the number of processes changes.
// The focus ring tests cover the keyboard focus ring of the range selector segments.
#include "TestHarness.h"

#include "Platform/ChartGeometry.h"
#include "Vitalis/Panels/PanelGeometry.h"
#include "Vitalis/Panels/RangeSelector.h"

#include <cmath>
#include <cstddef>

// The card reserves the rows the process_rows setting asks for, whatever the number of processes: for each count the
// reserved rows are that count.
TEST(panel_process_card_reserves_the_setting_rows)
{
    for (std::size_t rows : {std::size_t{1}, std::size_t{4}, std::size_t{10}, std::size_t{50}}) {
        CHECK_EQ(vitalis::panel::ProcessRowsReserved(rows), rows);
    }
}

// Each row adds one row pitch (22 DIP) to the card, from one row up to the largest setting.
TEST(panel_process_card_height_grows_by_one_row_pitch)
{
    for (std::size_t rows = 1; rows < 50; ++rows) {
        const float grown = vitalis::panel::ProcessCardHeight(rows + 1) - vitalis::panel::ProcessCardHeight(rows);
        CHECK(std::fabs(grown - vitalis::panel::kProcessRowPitch) < 1e-4f);
    }
}

// Four rows give the height of the earlier fixed layout: padding 12, title 18, padding 12, gap 8 and 4 rows of 22 DIP.
TEST(panel_process_card_four_rows_is_138_dip)
{
    CHECK(vitalis::panel::ProcessCardHeight(4) == 138.0f);
}

// The rows of a numbers card start below the card's padding; a titled card starts them below its title and the gap too.
// The untitled zones of the Temperature panel use the first form (PanelGeometry.h, shared by the module and coded panels).
TEST(panel_card_rows_top_is_below_the_padding_and_the_title)
{
    CHECK_EQ(vitalis::panel::RowsTopOf(100.0f, false), 112.0f);  // 100 + 12
    CHECK_EQ(vitalis::panel::RowsTopOf(100.0f, true), 138.0f);   // 100 + 12 + 18 + 8
}

// Each numbers row takes one pitch (18 DIP).
TEST(panel_card_rows_height_is_one_pitch_per_row)
{
    CHECK_EQ(vitalis::panel::RowsHeightOf(std::size_t{0}), 0.0f);
    CHECK_EQ(vitalis::panel::RowsHeightOf(std::size_t{3}), 54.0f);
}

// The bottom padding of a numbers card is 10 DIP.
TEST(panel_numbers_card_bottom_pad_is_ten_dip)
{
    CHECK_EQ(vitalis::panel::kNumbersBottomPad, 10.0f);
}

// A dynamic card is its rows top, its rows and its bottom padding: 12 + 2 x 18 + 10 untitled, and 12 + 18 + 8 + 2 x 18 + 10
// titled. Its height is the rows top below the card's top, less that top, plus the rows and the bottom padding.
TEST(panel_dynamic_card_height_is_the_rows_top_the_rows_and_the_bottom_pad)
{
    CHECK_EQ(vitalis::panel::DynamicCardHeight(std::size_t{2}, false), 58.0f);
    CHECK_EQ(vitalis::panel::DynamicCardHeight(std::size_t{2}, true), 84.0f);
    CHECK_EQ(vitalis::panel::DynamicCardHeight(std::size_t{0}, false), 22.0f);
    const float top = 50.0f;
    CHECK_EQ(vitalis::panel::DynamicCardHeight(std::size_t{3}, true),
             vitalis::panel::RowsTopOf(top, true) - top + vitalis::panel::RowsHeightOf(std::size_t{3}) +
                 vitalis::panel::kNumbersBottomPad);
}

// The 2 DIP ring is centered on the centerline, which lies 1 DIP outside the control on every side.
TEST(panel_focus_ring_centerline_inflates_by_one_dip)
{
    const vitalis::panel::DipEdges control{24.0f, 104.0f, 80.0f, 128.0f};
    const vitalis::panel::DipEdges centerline = vitalis::panel::FocusRingCenterline(control);
    CHECK_EQ(centerline.left, 23.0f);
    CHECK_EQ(centerline.top, 103.0f);
    CHECK_EQ(centerline.right, 81.0f);
    CHECK_EQ(centerline.bottom, 129.0f);
}

// The inner edge of the stroke is half the stroke width inside the centerline, so it lands on the control edge.
TEST(panel_focus_ring_inner_edge_touches_control)
{
    const vitalis::panel::DipEdges control{24.0f, 104.0f, 80.0f, 128.0f};
    const vitalis::panel::DipEdges centerline = vitalis::panel::FocusRingCenterline(control);
    const float half = vitalis::panel::kFocusRingWidth / 2.0f;
    CHECK_EQ(centerline.left + half, control.left);
    CHECK_EQ(centerline.top + half, control.top);
    CHECK_EQ(centerline.right - half, control.right);
    CHECK_EQ(centerline.bottom - half, control.bottom);
}

// The outer edge of the stroke is exactly 2 DIP outside the control on all four sides.
TEST(panel_focus_ring_outer_edge_two_dip_out)
{
    const vitalis::panel::DipEdges control{24.0f, 104.0f, 80.0f, 128.0f};
    const vitalis::panel::DipEdges centerline = vitalis::panel::FocusRingCenterline(control);
    const float half = vitalis::panel::kFocusRingWidth / 2.0f;
    CHECK_EQ(centerline.left - half, control.left - 2.0f);
    CHECK_EQ(centerline.top - half, control.top - 2.0f);
    CHECK_EQ(centerline.right + half, control.right + 2.0f);
    CHECK_EQ(centerline.bottom + half, control.bottom + 2.0f);
}

// Five segments of width 56 with kGap between them, the first one at x = 24 (as RangeSelector::Layout places them).
// The rings of two neighbouring segments must not reach the fill of the other segment.
TEST(panel_focus_ring_clears_neighbour)
{
    const float segmentWidth = 56.0f;
    const float firstLeft = 24.0f;
    const float gap = vitalis::panel::RangeSelector::kGap;
    const float top = 104.0f;
    const float bottom = top + vitalis::panel::RangeSelector::kHeight;
    const vitalis::panel::DipEdges segment0{firstLeft, top, firstLeft + segmentWidth, bottom};
    const float segment1Left = firstLeft + (segmentWidth + gap);
    const vitalis::panel::DipEdges segment1{segment1Left, top, segment1Left + segmentWidth, bottom};

    const float half = vitalis::panel::kFocusRingWidth / 2.0f;
    const vitalis::panel::DipEdges ring0 = vitalis::panel::FocusRingCenterline(segment0);
    const vitalis::panel::DipEdges ring1 = vitalis::panel::FocusRingCenterline(segment1);
    const float ring0OuterRight = ring0.right + half;
    const float ring1OuterLeft = ring1.left - half;

    CHECK(ring0OuterRight <= segment1.left);
    CHECK(ring1OuterLeft >= segment0.right);
}

// The 1 DIP offset and the 2 DIP outer edge scale with the DPI: 1, 1.25 and 1.5 px offset, 2, 2.5 and 3 px outer edge.
// The conversion is the Platform rule of DIP to pixels (DipsToPixels), not a copy of it.
TEST(panel_focus_ring_scales_with_dpi)
{
    const vitalis::panel::DipEdges control{24.0f, 104.0f, 80.0f, 128.0f};
    const vitalis::panel::DipEdges centerline = vitalis::panel::FocusRingCenterline(control);
    const float half = vitalis::panel::kFocusRingWidth / 2.0f;
    const float offsetDip = control.left - centerline.left;
    const float outerDip = control.left - (centerline.left - half);

    struct Case {
        float dpi;
        float offsetPx;
        float outerPx;
    };
    const Case cases[] = {{96.0f, 1.0f, 2.0f}, {120.0f, 1.25f, 2.5f}, {144.0f, 1.5f, 3.0f}};
    for (const Case& c : cases) {
        CHECK(std::fabs(vitalis::DipsToPixels(offsetDip, c.dpi) - c.offsetPx) < 1e-4f);
        CHECK(std::fabs(vitalis::DipsToPixels(outerDip, c.dpi) - c.outerPx) < 1e-4f);
    }
}

// A row of five range segments, 292 DIP wide at x = 24 and top = 104 (as ModulePanelContent lays them out): each segment is
// 55.2 DIP wide and 4 DIP from the next. A point on the left or top edge is in the segment; a point on the right or bottom
// edge is not. The gaps and the space around the row belong to no segment.
TEST(range_segment_hit_test_is_half_open)
{
    const std::size_t count = vitalis::kRangeCount;
    const float left = 24.0f;
    const float top = 104.0f;
    const float width = 292.0f;
    const float bottom = top + vitalis::panel::RangeSelector::kHeight;
    CHECK_EQ(vitalis::panel::RangeSegmentAt(30.0f, 110.0f, left, top, width, count), std::size_t{0});
    CHECK_EQ(vitalis::panel::RangeSegmentAt(100.0f, 110.0f, left, top, width, count), std::size_t{1});
    CHECK_EQ(vitalis::panel::RangeSegmentAt(290.0f, 110.0f, left, top, width, count), std::size_t{4});
    CHECK_EQ(vitalis::panel::RangeSegmentAt(81.0f, 110.0f, left, top, width, count), count);
    CHECK_EQ(vitalis::panel::RangeSegmentAt(23.5f, 110.0f, left, top, width, count), count);
    CHECK_EQ(vitalis::panel::RangeSegmentAt(316.5f, 110.0f, left, top, width, count), count);
    CHECK_EQ(vitalis::panel::RangeSegmentAt(30.0f, top, left, top, width, count), std::size_t{0});
    CHECK_EQ(vitalis::panel::RangeSegmentAt(30.0f, top - 0.5f, left, top, width, count), count);
    CHECK_EQ(vitalis::panel::RangeSegmentAt(30.0f, bottom - 0.5f, left, top, width, count), std::size_t{0});
    CHECK_EQ(vitalis::panel::RangeSegmentAt(30.0f, bottom, left, top, width, count), count);
}
