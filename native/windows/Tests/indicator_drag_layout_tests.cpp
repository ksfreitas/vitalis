// Tests of the pure geometry of a drag on the Indicators page (Platform/IndicatorDragLayout.h): the position a dragged row
// takes from the centers of the rows, the offset that opens the gap of the other rows, and the clamp of the dragged row
// to the list. The last test checks the offsets against the final order of MovedOrderTo, which is the order a drop writes.

#include "TestHarness.h"

#include "Platform/IndicatorDragLayout.h"
#include "Platform/IndicatorsRowModel.h"

#include <cstddef>
#include <vector>

namespace {

using vitalis::settings::ClampDragOffset;
using vitalis::settings::DragRowOffset;
using vitalis::settings::DragTargetIndex;
using vitalis::settings::MovedOrderTo;

// Three rows of 20 DIP with a 4 DIP gap between them: the centers are 10, 30 and 50, and the pitch is 24.
const std::vector<double> kCenters = {10.0, 30.0, 50.0};
constexpr double kPitch = 24.0;

}  // namespace

// A dragged row whose center stays at its own place keeps its index.
TEST(indicator_drag_target_keeps_place)
{
    CHECK_EQ(DragTargetIndex(kCenters, 0, 10.0), std::size_t{0});
    CHECK_EQ(DragTargetIndex(kCenters, 1, 30.0), std::size_t{1});
    CHECK_EQ(DragTargetIndex(kCenters, 2, 50.0), std::size_t{2});
}

// The first row dragged below the center of the second takes position 1, and below the last one position 2.
TEST(indicator_drag_target_moves_down)
{
    CHECK_EQ(DragTargetIndex(kCenters, 0, 35.0), std::size_t{1});
    CHECK_EQ(DragTargetIndex(kCenters, 0, 55.0), std::size_t{2});
}

// The last row dragged above the center of the second takes position 1, and above the first one position 0.
TEST(indicator_drag_target_moves_up)
{
    CHECK_EQ(DragTargetIndex(kCenters, 2, 25.0), std::size_t{1});
    CHECK_EQ(DragTargetIndex(kCenters, 2, 5.0), std::size_t{0});
    CHECK_EQ(DragTargetIndex(kCenters, 1, 5.0), std::size_t{0});
}

// Far above the list the row takes the first place, far below it the last place (the index among the other rows).
TEST(indicator_drag_target_first_and_last)
{
    CHECK_EQ(DragTargetIndex(kCenters, 1, -100.0), std::size_t{0});
    CHECK_EQ(DragTargetIndex(kCenters, 0, 1000.0), std::size_t{2});
    CHECK_EQ(DragTargetIndex(kCenters, 1, 1000.0), std::size_t{2});
}

// A neighbour whose center equals the dragged center is not above it: the row goes before that neighbour.
TEST(indicator_drag_target_equal_center_is_not_above)
{
    CHECK_EQ(DragTargetIndex(kCenters, 0, 30.0), std::size_t{0});
    CHECK_EQ(DragTargetIndex(kCenters, 2, 30.0), std::size_t{1});
}

// No rows give position 0.
TEST(indicator_drag_target_empty_list)
{
    CHECK_EQ(DragTargetIndex(std::vector<double>{}, 0, 5.0), std::size_t{0});
}

// Dragged down from 0 to 2: the rows 1 and 2 move up by one pitch.
TEST(indicator_drag_offset_moving_down)
{
    CHECK_EQ(DragRowOffset(1, 0, 2, kPitch), -kPitch);
    CHECK_EQ(DragRowOffset(2, 0, 2, kPitch), -kPitch);
}

// Dragged up from 2 to 0: the rows 0 and 1 move down by one pitch.
TEST(indicator_drag_offset_moving_up)
{
    CHECK_EQ(DragRowOffset(0, 2, 0, kPitch), kPitch);
    CHECK_EQ(DragRowOffset(1, 2, 0, kPitch), kPitch);
}

// A short move touches only the rows it passes: 0 to 1 moves row 1 up, and 2 to 1 moves row 1 down.
TEST(indicator_drag_offset_short_move)
{
    CHECK_EQ(DragRowOffset(1, 0, 1, kPitch), -kPitch);
    CHECK_EQ(DragRowOffset(2, 0, 1, kPitch), 0.0);
    CHECK_EQ(DragRowOffset(0, 2, 1, kPitch), 0.0);
    CHECK_EQ(DragRowOffset(1, 2, 1, kPitch), kPitch);
}

// The row stays where it is: every offset is zero, the dragged row included.
TEST(indicator_drag_offset_no_move)
{
    CHECK_EQ(DragRowOffset(0, 1, 1, kPitch), 0.0);
    CHECK_EQ(DragRowOffset(1, 1, 1, kPitch), 0.0);
    CHECK_EQ(DragRowOffset(2, 1, 1, kPitch), 0.0);
}

// A dragged row (top 40, 40 DIP high) in a 200 DIP list moves at most up to the top edge and down to the bottom edge.
TEST(indicator_drag_clamp_to_list)
{
    CHECK_EQ(ClampDragOffset(-500.0, 40.0, 40.0, 200.0), -40.0);
    CHECK_EQ(ClampDragOffset(500.0, 40.0, 40.0, 200.0), 120.0);
    CHECK_EQ(ClampDragOffset(10.0, 40.0, 40.0, 200.0), 10.0);
    CHECK_EQ(ClampDragOffset(-40.0, 40.0, 40.0, 200.0), -40.0);
    CHECK_EQ(ClampDragOffset(120.0, 40.0, 40.0, 200.0), 120.0);
}

// A row taller than the list cannot fit in it: it stays at the top of the list.
TEST(indicator_drag_clamp_row_taller_than_list)
{
    CHECK_EQ(ClampDragOffset(50.0, 0.0, 300.0, 200.0), 0.0);
    CHECK_EQ(ClampDragOffset(50.0, 40.0, 300.0, 200.0), -40.0);
}

// The offsets open the gap of the order a drop writes: a row that ends at position p, from the old index r, moves by
// (p - r) pitches. Checked for every move in a five row list, with MovedOrderTo as the drop does.
TEST(indicator_drag_offsets_match_final_order)
{
    constexpr std::size_t count = 5;
    for (std::size_t from = 0; from < count; ++from) {
        for (std::size_t to = 0; to < count; ++to) {
            if (from == to) {
                continue;
            }
            const std::vector<std::size_t> order = MovedOrderTo(count, from, to);
            CHECK_EQ(order.size(), count);
            if (order.size() != count) {
                continue;
            }
            for (std::size_t position = 0; position < count; ++position) {
                const std::size_t row = order[position];
                if (row == from) {
                    continue;
                }
                const long long steps = static_cast<long long>(position) - static_cast<long long>(row);
                CHECK_EQ(DragRowOffset(row, from, to, kPitch), static_cast<double>(steps) * kPitch);
            }
        }
    }
}
