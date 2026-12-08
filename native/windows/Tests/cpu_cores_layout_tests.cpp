// Tests for the CPU cores card (Platform/CpuCoresLayout): the balanced ring grid, the ring placement and diameter, the
// display order (efficiency first), the arc of a ring, the state kept between ticks (the gap reading, the unavailable
// reason and the reserved rows), the card layout with its legend, and the accessible items of the card.
#include "TestHarness.h"

#include "Platform/CoreJson.h"
#include "Platform/CpuCoresLayout.h"
#include "Platform/NumberFormat.h"
#include "Platform/PanelA11yModel.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <vector>

namespace {

using vitalis::A11yRect;
using vitalis::CoreCardLayout;
using vitalis::CoreCardStrings;
using vitalis::CoreClass;
using vitalis::CoreRingGrid;
using vitalis::CpuCoresState;
using vitalis::PanelCore;
using vitalis::PanelData;

bool Near(float a, float b)
{
    return std::fabs(a - b) < 1e-3f;
}

// The English strings of the card, as the string table holds them.
CoreCardStrings EnglishStrings()
{
    CoreCardStrings strings;
    strings.group = L"Processor cores";
    strings.efficiency = L"Efficiency cores";
    strings.performance = L"Performance cores";
    strings.single = L"Cores";
    strings.ring = L"Core {0}, {1}";
    return strings;
}

// count rings, the first efficiencyCount of them efficiency cores (processor order: efficiency last), each with usage
// 5 * processor index.
std::vector<PanelCore> MakeCores(std::size_t count, std::size_t efficiencyFrom)
{
    std::vector<PanelCore> cores;
    for (std::size_t i = 0; i < count; ++i) {
        PanelCore core;
        core.usage = 5.0 * static_cast<double>(i);
        core.cls = i >= efficiencyFrom ? CoreClass::Efficiency : CoreClass::Performance;
        cores.push_back(core);
    }
    return cores;
}

// A reading with rings and the group means, as the core sends it on a tick with the panel open.
PanelData ReadingWith(const std::vector<PanelCore>& cores, std::optional<double> performance,
                      std::optional<double> efficiency)
{
    PanelData data;
    data.module = "cpu";
    data.cores = cores;
    data.coreGroups.performance = performance;
    data.coreGroups.efficiency = efficiency;
    return data;
}

}  // namespace

// ---- The ring grid ----

TEST(cpu_cores_grid_balances_rows_of_at_most_eight)
{
    const CoreRingGrid g16 = vitalis::CoreRingGridFor(16);
    CHECK_EQ(g16.rows, static_cast<std::size_t>(2));
    CHECK_EQ(g16.columns, static_cast<std::size_t>(8));
    const CoreRingGrid g14 = vitalis::CoreRingGridFor(14);
    CHECK_EQ(g14.rows, static_cast<std::size_t>(2));
    CHECK_EQ(g14.columns, static_cast<std::size_t>(7));
    const CoreRingGrid g12 = vitalis::CoreRingGridFor(12);
    CHECK_EQ(g12.rows, static_cast<std::size_t>(2));
    CHECK_EQ(g12.columns, static_cast<std::size_t>(6));
    const CoreRingGrid g24 = vitalis::CoreRingGridFor(24);
    CHECK_EQ(g24.rows, static_cast<std::size_t>(3));
    CHECK_EQ(g24.columns, static_cast<std::size_t>(8));
    const CoreRingGrid g5 = vitalis::CoreRingGridFor(5);
    CHECK_EQ(g5.rows, static_cast<std::size_t>(1));
    CHECK_EQ(g5.columns, static_cast<std::size_t>(5));
    const CoreRingGrid g9 = vitalis::CoreRingGridFor(9);
    CHECK_EQ(g9.rows, static_cast<std::size_t>(2));
    CHECK_EQ(g9.columns, static_cast<std::size_t>(5));
    const CoreRingGrid g0 = vitalis::CoreRingGridFor(0);
    CHECK_EQ(g0.rows, static_cast<std::size_t>(0));
    CHECK(Near(g0.diameter, 0.0f));
}

TEST(cpu_cores_grid_diameter_comes_from_the_card_width_and_is_capped)
{
    // 292 DIP text column, 8 DIP gap: (292 - (columns - 1) * 8) / columns, capped at 36 DIP.
    CHECK(Near(vitalis::CoreRingGridFor(16).diameter, 29.5f));
    CHECK(Near(vitalis::CoreRingGridFor(16).pitch, 37.5f));
    CHECK(Near(vitalis::CoreRingGridFor(14).diameter, (292.0f - 6 * 8.0f) / 7.0f));
    CHECK(Near(vitalis::CoreRingGridFor(12).diameter, 36.0f));  // 42 before the cap
    CHECK(Near(vitalis::CoreRingGridFor(5).diameter, 36.0f));   // 52 before the cap
    CHECK(Near(vitalis::CoreRingsHeight(vitalis::CoreRingGridFor(16)), 2 * 29.5f + 8.0f));
    CHECK(Near(vitalis::CoreRingsHeight(vitalis::CoreRingGridFor(24)), 3 * 29.5f + 2 * 8.0f));
}

TEST(cpu_cores_grid_rings_per_row_follow_the_balance)
{
    const CoreRingGrid g14 = vitalis::CoreRingGridFor(14);
    CHECK_EQ(vitalis::CoreRingsInRow(g14, 14, 0), static_cast<std::size_t>(7));
    CHECK_EQ(vitalis::CoreRingsInRow(g14, 14, 1), static_cast<std::size_t>(7));
    CHECK_EQ(vitalis::CoreRingsInRow(g14, 14, 2), static_cast<std::size_t>(0));
    const CoreRingGrid g9 = vitalis::CoreRingGridFor(9);
    CHECK_EQ(vitalis::CoreRingsInRow(g9, 9, 0), static_cast<std::size_t>(5));
    CHECK_EQ(vitalis::CoreRingsInRow(g9, 9, 1), static_cast<std::size_t>(4));
    const CoreRingGrid g17 = vitalis::CoreRingGridFor(17);
    CHECK_EQ(vitalis::CoreRingsInRow(g17, 17, 2), static_cast<std::size_t>(5));
}

TEST(cpu_cores_grid_spreads_the_rings_when_the_count_does_not_divide)
{
    // 25 rings in four rows: the rows differ by at most one ring and the first row takes the extra ring: 7, 6, 6, 6.
    const CoreRingGrid g25 = vitalis::CoreRingGridFor(25);
    CHECK_EQ(g25.rows, static_cast<std::size_t>(4));
    CHECK_EQ(vitalis::CoreRingsInRow(g25, 25, 0), static_cast<std::size_t>(7));
    CHECK_EQ(vitalis::CoreRingsInRow(g25, 25, 1), static_cast<std::size_t>(6));
    CHECK_EQ(vitalis::CoreRingsInRow(g25, 25, 2), static_cast<std::size_t>(6));
    CHECK_EQ(vitalis::CoreRingsInRow(g25, 25, 3), static_cast<std::size_t>(6));
    // The last ring of 25 is the sixth ring of the last row.
    const A11yRect last = vitalis::CoreRingRect(g25, 25, 24, 24.0f, 316.0f, 100.0f);
    CHECK(Near(last.top, 100.0f + 3.0f * g25.pitch));

    // 19 rings in three rows: 7, 6, 6.
    const CoreRingGrid g19 = vitalis::CoreRingGridFor(19);
    CHECK_EQ(vitalis::CoreRingsInRow(g19, 19, 0), static_cast<std::size_t>(7));
    CHECK_EQ(vitalis::CoreRingsInRow(g19, 19, 1), static_cast<std::size_t>(6));
    CHECK_EQ(vitalis::CoreRingsInRow(g19, 19, 2), static_cast<std::size_t>(6));

    // Every count from 1 to 40: the rows add up to the count, differ by at most one and the widest row is the grid's columns.
    for (std::size_t count = 1; count <= 40; ++count) {
        const CoreRingGrid grid = vitalis::CoreRingGridFor(count);
        std::size_t total = 0;
        std::size_t most = 0;
        std::size_t fewest = count;
        for (std::size_t row = 0; row < grid.rows; ++row) {
            const std::size_t inRow = vitalis::CoreRingsInRow(grid, count, row);
            total += inRow;
            most = std::max(most, inRow);
            fewest = std::min(fewest, inRow);
        }
        CHECK_EQ(total, count);
        CHECK(most <= fewest + 1);
        CHECK_EQ(most, grid.columns);
    }
}

TEST(cpu_cores_placement_centers_each_row_in_the_text_column)
{
    // 16 rings: two full rows of eight, 292 DIP wide, so the first ring starts at the text column's left edge.
    const CoreRingGrid g16 = vitalis::CoreRingGridFor(16);
    const A11yRect first = vitalis::CoreRingRect(g16, 16, 0, 24.0f, 316.0f, 100.0f);
    CHECK(Near(first.left, 24.0f));
    CHECK(Near(first.top, 100.0f));
    CHECK(Near(first.right, 24.0f + 29.5f));
    CHECK(Near(first.bottom, 100.0f + 29.5f));
    const A11yRect second = vitalis::CoreRingRect(g16, 16, 1, 24.0f, 316.0f, 100.0f);
    CHECK(Near(second.left, 24.0f + 37.5f));
    const A11yRect firstOfRowTwo = vitalis::CoreRingRect(g16, 16, 8, 24.0f, 316.0f, 100.0f);
    CHECK(Near(firstOfRowTwo.left, 24.0f));
    CHECK(Near(firstOfRowTwo.top, 100.0f + 37.5f));

    // 5 rings of 36 DIP: the row is 212 DIP wide, centered in 292 DIP, so it starts 40 DIP in.
    const CoreRingGrid g5 = vitalis::CoreRingGridFor(5);
    const A11yRect five = vitalis::CoreRingRect(g5, 5, 0, 24.0f, 316.0f, 100.0f);
    CHECK(Near(five.left, 24.0f + 40.0f));
    CHECK(Near(five.right - five.left, 36.0f));
}

TEST(cpu_cores_grid_stays_classic_up_to_32_rings)
{
    // 32 rings: four rows of eight, 29.5 DIP rings with the classic 8 DIP gap, as before the dense grid.
    const CoreRingGrid g32 = vitalis::CoreRingGridFor(32);
    CHECK_EQ(g32.rows, static_cast<std::size_t>(4));
    CHECK_EQ(g32.columns, static_cast<std::size_t>(8));
    CHECK(Near(g32.diameter, 29.5f));
    CHECK(Near(g32.gap, vitalis::kCoreRingGap));
    CHECK(Near(g32.pitch, 37.5f));
    CHECK(Near(vitalis::CoreRingsHeight(g32), 4 * 29.5f + 3 * 8.0f));
    // 16 rings: two rows of eight with the classic gap, unchanged.
    const CoreRingGrid g16 = vitalis::CoreRingGridFor(16);
    CHECK_EQ(g16.rows, static_cast<std::size_t>(2));
    CHECK(Near(g16.gap, 8.0f));
}

TEST(cpu_cores_dense_grid_keeps_at_most_four_rows_for_33_and_64_rings)
{
    // 33 rings: the first dense count, nine columns (ceil(33 / 4)), a gap of 8 - 0.75 * (9 - 8) = 7.25 DIP and rings of
    // (292 - 8 * 7.25) / 9 = 26 DIP, so the pitch is 33.25 DIP.
    const CoreRingGrid g33 = vitalis::CoreRingGridFor(33);
    CHECK_EQ(g33.rows, static_cast<std::size_t>(4));
    CHECK_EQ(g33.columns, static_cast<std::size_t>(9));
    CHECK(Near(g33.gap, 7.25f));
    CHECK(Near(g33.diameter, 26.0f));
    CHECK(Near(g33.pitch, 33.25f));
    // 64 rings: 16 columns with the minimum gap of 2 DIP and rings of (292 - 15 * 2) / 16 = 16.375 DIP.
    const CoreRingGrid g64 = vitalis::CoreRingGridFor(64);
    CHECK_EQ(g64.rows, static_cast<std::size_t>(4));
    CHECK_EQ(g64.columns, static_cast<std::size_t>(16));
    CHECK(Near(g64.gap, 2.0f));
    CHECK(Near(g64.diameter, 16.375f));
    CHECK(Near(vitalis::CoreRingsHeight(g64), 4 * 16.375f + 3 * 2.0f));
    // The block of 64 processors is 71.5 DIP tall; the old grid was 292 DIP.
    CHECK(vitalis::CoreRingsHeight(g64) < 140.0f);
}

TEST(cpu_cores_dense_grid_128_rings_need_five_rows_of_29_columns)
{
    // 128 rings: columns = min(ceil(128 / 4), 29) = 29, and rows = ceil(128 / 29) = 5, since four rows hold 116 rings.
    const CoreRingGrid g128 = vitalis::CoreRingGridFor(128);
    CHECK_EQ(g128.columns, static_cast<std::size_t>(29));
    CHECK_EQ(g128.rows, static_cast<std::size_t>(5));
    CHECK(Near(g128.gap, 2.0f));
    CHECK(g128.diameter >= vitalis::kCoreRingMinDiameter);
    // 128 = 3 * 26 + 2 * 25: the first three rows hold 26 rings, the last two 25.
    CHECK_EQ(vitalis::CoreRingsInRow(g128, 128, 0), static_cast<std::size_t>(26));
    CHECK_EQ(vitalis::CoreRingsInRow(g128, 128, 4), static_cast<std::size_t>(25));
}

TEST(cpu_cores_dense_grid_200_rings_fill_29_columns_at_the_minimum_geometry)
{
    // 200 rings: 29 columns, ceil(200 / 29) = 7 rows and rings of (292 - 28 * 2) / 29 = 8.138 DIP.
    const CoreRingGrid g200 = vitalis::CoreRingGridFor(200);
    CHECK_EQ(g200.columns, static_cast<std::size_t>(29));
    CHECK_EQ(g200.rows, static_cast<std::size_t>(7));
    CHECK(Near(g200.gap, 2.0f));
    CHECK(Near(g200.diameter, 236.0f / 29.0f));
    CHECK(g200.diameter >= vitalis::kCoreRingMinDiameter);
    // 200 = 4 * 29 + 3 * 28: the first four rows hold 29 rings, the last three 28.
    CHECK_EQ(vitalis::CoreRingsInRow(g200, 200, 0), static_cast<std::size_t>(29));
    CHECK_EQ(vitalis::CoreRingsInRow(g200, 200, 6), static_cast<std::size_t>(28));
}

TEST(cpu_cores_dense_grid_block_at_33_is_not_taller_than_at_32)
{
    // 32 rings: 4 * 29.5 + 3 * 8 = 142 DIP. 33 rings: 4 * 26 + 3 * 7.25 = 125.75 DIP.
    const float h32 = vitalis::CoreRingsHeight(vitalis::CoreRingGridFor(32));
    const float h33 = vitalis::CoreRingsHeight(vitalis::CoreRingGridFor(33));
    CHECK(Near(h32, 142.0f));
    CHECK(Near(h33, 125.75f));
    CHECK(h33 <= h32);
}

TEST(cpu_cores_grid_diameter_and_gap_never_fall_below_the_minimum)
{
    // Counts 1 to 200, classic and dense: the diameter is at least kCoreRingMinDiameter and the gap at least kCoreRingMinGap.
    bool diameterOk = true;
    bool gapOk = true;
    for (std::size_t count = 1; count <= 200; ++count) {
        const CoreRingGrid grid = vitalis::CoreRingGridFor(count);
        if (grid.diameter < vitalis::kCoreRingMinDiameter) {
            diameterOk = false;
        }
        if (grid.gap < vitalis::kCoreRingMinGap) {
            gapOk = false;
        }
    }
    CHECK(diameterOk);
    CHECK(gapOk);
}

TEST(cpu_cores_grid_rings_stay_in_the_column_and_do_not_overlap)
{
    // Counts 1 to 200, classic and dense: every ring lies inside the 292 DIP column and no two rings overlap.
    const float eps = 1e-3f;
    bool inside = true;
    bool apart = true;
    for (std::size_t count = 1; count <= 200; ++count) {
        const CoreRingGrid grid = vitalis::CoreRingGridFor(count);
        std::vector<A11yRect> rects;
        for (std::size_t index = 0; index < count; ++index) {
            rects.push_back(vitalis::CoreRingRect(grid, count, index, 0.0f, vitalis::kCoreCardWidth, 0.0f));
        }
        for (std::size_t i = 0; i < rects.size(); ++i) {
            const A11yRect& a = rects[i];
            if (a.left < -eps || a.right > vitalis::kCoreCardWidth + eps || a.top < -eps) {
                inside = false;
            }
            for (std::size_t j = i + 1; j < rects.size(); ++j) {
                const A11yRect& b = rects[j];
                const bool separated = a.right <= b.left + eps || b.right <= a.left + eps ||
                                       a.bottom <= b.top + eps || b.bottom <= a.top + eps;
                if (!separated) {
                    apart = false;
                }
            }
        }
    }
    CHECK(inside);
    CHECK(apart);
}

// ---- The display order and the arc ----

TEST(cpu_cores_display_order_puts_efficiency_first_and_keeps_each_class_in_order)
{
    std::vector<PanelCore> cores;
    const CoreClass classes[] = {CoreClass::Performance, CoreClass::Efficiency, CoreClass::Performance,
                                 CoreClass::Efficiency, CoreClass::Performance};
    for (CoreClass cls : classes) {
        PanelCore core;
        core.cls = cls;
        cores.push_back(core);
    }
    const std::vector<std::size_t> order = vitalis::CoreDisplayOrder(cores);
    CHECK_EQ(order.size(), static_cast<std::size_t>(5));
    if (order.size() == 5) {
        CHECK_EQ(order[0], static_cast<std::size_t>(1));
        CHECK_EQ(order[1], static_cast<std::size_t>(3));
        CHECK_EQ(order[2], static_cast<std::size_t>(0));
        CHECK_EQ(order[3], static_cast<std::size_t>(2));
        CHECK_EQ(order[4], static_cast<std::size_t>(4));
    }
}

TEST(cpu_cores_display_order_of_one_class_is_processor_order)
{
    const std::vector<std::size_t> order = vitalis::CoreDisplayOrder(MakeCores(6, 6));
    CHECK_EQ(order.size(), static_cast<std::size_t>(6));
    for (std::size_t i = 0; i < order.size(); ++i) {
        CHECK_EQ(order[i], i);
    }
}

TEST(cpu_cores_arc_end_starts_at_twelve_and_turns_clockwise)
{
    // Centered at (50, 50) with radius 10: 0 percent is the top, 25 the right, 50 the bottom and 75 the left.
    const vitalis::CorePoint top = vitalis::CoreArcEnd(0.0, 10.0f, 50.0f, 50.0f);
    CHECK(Near(top.x, 50.0f));
    CHECK(Near(top.y, 40.0f));
    const vitalis::CorePoint right = vitalis::CoreArcEnd(25.0, 10.0f, 50.0f, 50.0f);
    CHECK(Near(right.x, 60.0f));
    CHECK(Near(right.y, 50.0f));
    const vitalis::CorePoint bottom = vitalis::CoreArcEnd(50.0, 10.0f, 50.0f, 50.0f);
    CHECK(Near(bottom.x, 50.0f));
    CHECK(Near(bottom.y, 60.0f));
    const vitalis::CorePoint left = vitalis::CoreArcEnd(75.0, 10.0f, 50.0f, 50.0f);
    CHECK(Near(left.x, 40.0f));
    CHECK(Near(left.y, 50.0f));
}

// ---- The state between ticks ----

TEST(cpu_cores_state_is_hidden_before_the_first_reading_with_rings)
{
    CpuCoresState state;
    CHECK(!state.Visible());
    CHECK_EQ(state.ReservedCount(), static_cast<std::size_t>(0));
    state.Apply(ReadingWith({}, std::nullopt, std::nullopt));  // the gap reading
    CHECK(!state.Visible());
    CHECK_EQ(state.ReservedCount(), static_cast<std::size_t>(0));
}

TEST(cpu_cores_state_gap_keeps_the_previous_rings)
{
    CpuCoresState state;
    state.Apply(ReadingWith(MakeCores(16, 8), 51.0, 58.0));
    CHECK(state.Visible());
    CHECK_EQ(state.Rings().size(), static_cast<std::size_t>(16));
    state.Apply(ReadingWith({}, std::nullopt, std::nullopt));
    CHECK(state.Visible());
    CHECK_EQ(state.Rings().size(), static_cast<std::size_t>(16));
    CHECK(state.HasEfficiency());
    CHECK(state.Groups().performance.value_or(-1.0) == 51.0);
}

TEST(cpu_cores_state_unavailable_hides_the_card_and_a_later_reading_shows_it_again)
{
    CpuCoresState state;
    state.Apply(ReadingWith(MakeCores(8, 8), 40.0, std::nullopt));
    CHECK(state.Visible());
    PanelData unavailable;
    unavailable.module = "cpu";
    unavailable.coresReason = 2;
    state.Apply(unavailable);
    CHECK(!state.Visible());
    state.Apply(ReadingWith(MakeCores(8, 8), 40.0, std::nullopt));
    CHECK(state.Visible());
}

TEST(cpu_cores_state_reason_then_gap_stays_hidden)
{
    // A reason hides the card until a reading with rings; a gap reading after it must not show the old rings again.
    CpuCoresState state;
    state.Apply(ReadingWith(MakeCores(8, 8), 40.0, std::nullopt));
    CHECK(state.Visible());
    PanelData unavailable;
    unavailable.module = "cpu";
    unavailable.coresReason = 2;
    state.Apply(unavailable);
    CHECK(!state.Visible());
    state.Apply(ReadingWith({}, std::nullopt, std::nullopt));  // the gap reading
    CHECK(!state.Visible());
    CHECK_EQ(state.Rings().size(), static_cast<std::size_t>(8));
    state.Apply(ReadingWith(MakeCores(8, 8), 40.0, std::nullopt));
    CHECK(state.Visible());
}

TEST(cpu_cores_state_reserves_the_largest_count_seen)
{
    CpuCoresState state;
    state.Apply(ReadingWith(MakeCores(16, 8), 51.0, 58.0));
    CHECK_EQ(state.ReservedCount(), static_cast<std::size_t>(16));
    state.Apply(ReadingWith(MakeCores(8, 8), 40.0, std::nullopt));
    CHECK_EQ(state.ReservedCount(), static_cast<std::size_t>(16));
    CHECK(!state.HasEfficiency());
}

// ---- The card layout ----

TEST(cpu_cores_card_height_reserves_the_rows_of_the_largest_count)
{
    // 16 rings in two rows of 29.5 DIP with 8 DIP between them, two legend lines: 12 + 67 + 8 + 36 + 10 = 133 DIP.
    CHECK(Near(vitalis::CoreCardHeight(16, 2), 133.0f));
    // A symmetric processor: one legend line and eight rings in one row: 12 + 29.5 + 8 + 18 + 10 = 77.5 DIP.
    CHECK(Near(vitalis::CoreCardHeight(8, 1), 77.5f));
    CHECK(Near(vitalis::CoreCardHeight(0, 1), 0.0f));
}

TEST(cpu_cores_layout_hybrid_lists_efficiency_first_with_two_legend_lines)
{
    CpuCoresState state;
    state.Apply(ReadingWith(MakeCores(16, 8), 51.0, 58.0));
    const CoreCardLayout layout =
        vitalis::BuildCoreCardLayout(state, EnglishStrings(), vitalis::EnglishUnitedStatesStyle(), 12.0f, 328.0f, 100.0f);

    CHECK(Near(layout.card.top, 100.0f));
    CHECK(Near(layout.card.bottom, 233.0f));
    CHECK(Near(layout.card.left, 12.0f));
    CHECK(Near(layout.card.right, 328.0f));

    CHECK_EQ(layout.rings.size(), static_cast<std::size_t>(16));
    if (layout.rings.size() == 16) {
        // The first ring is the first efficiency core (processor 8), named by its processor number and its usage.
        CHECK_EQ(layout.rings[0].processor, static_cast<std::size_t>(8));
        CHECK(layout.rings[0].slot == vitalis::kCoreSlotEfficiency);
        CHECK_EQ(layout.rings[0].name, std::wstring(L"Core 9, 40%"));
        CHECK(Near(layout.rings[0].rect.left, 24.0f));
        CHECK(Near(layout.rings[0].rect.top, 112.0f));
        // Ring 8 of the reading order starts the second row; processor 0 is the first performance core.
        CHECK_EQ(layout.rings[8].processor, static_cast<std::size_t>(0));
        CHECK(layout.rings[8].slot == vitalis::kCoreSlotPerformance);
        CHECK_EQ(layout.rings[8].name, std::wstring(L"Core 1, 0%"));
        CHECK(Near(layout.rings[8].rect.top, 112.0f + 37.5f));
        CHECK(Near(layout.rings[8].radius, (29.5f - vitalis::kCoreRingStroke) / 2.0f));
    }

    CHECK_EQ(layout.legend.size(), static_cast<std::size_t>(2));
    if (layout.legend.size() == 2) {
        CHECK_EQ(layout.legend[0].label, std::wstring(L"Efficiency cores"));
        CHECK_EQ(layout.legend[0].value, std::wstring(L"58%"));
        CHECK(layout.legend[0].slot == vitalis::kCoreSlotEfficiency);
        CHECK_EQ(layout.legend[1].label, std::wstring(L"Performance cores"));
        CHECK_EQ(layout.legend[1].value, std::wstring(L"51%"));
        CHECK(layout.legend[1].slot == vitalis::kCoreSlotPerformance);
        // The legend starts one gap below the rings (112 + 67 + 8 = 187) and each line takes 18 DIP.
        CHECK(Near(layout.legend[0].rect.top, 187.0f));
        CHECK(Near(layout.legend[1].rect.top, 205.0f));
    }
}

TEST(cpu_cores_layout_symmetric_processor_has_one_legend_line)
{
    CpuCoresState state;
    state.Apply(ReadingWith(MakeCores(8, 8), 40.0, std::nullopt));
    const CoreCardLayout layout =
        vitalis::BuildCoreCardLayout(state, EnglishStrings(), vitalis::PortugueseBrazilStyle(), 12.0f, 328.0f, 100.0f);
    CHECK(Near(layout.card.bottom - layout.card.top, 77.5f));
    CHECK_EQ(layout.legend.size(), static_cast<std::size_t>(1));
    if (layout.legend.size() == 1) {
        CHECK_EQ(layout.legend[0].label, std::wstring(L"Cores"));
        CHECK_EQ(layout.legend[0].value, std::wstring(L"40%"));
    }
}

TEST(cpu_cores_layout_percent_uses_the_locale_style_and_no_decimals)
{
    CpuCoresState state;
    state.Apply(ReadingWith(MakeCores(16, 8), 51.4, 58.5));
    const CoreCardLayout pt =
        vitalis::BuildCoreCardLayout(state, EnglishStrings(), vitalis::PortugueseBrazilStyle(), 12.0f, 328.0f, 0.0f);
    CHECK_EQ(pt.legend.size(), static_cast<std::size_t>(2));
    if (pt.legend.size() == 2) {
        CHECK_EQ(pt.legend[0].value, std::wstring(L"59%"));  // half away from zero
        CHECK_EQ(pt.legend[1].value, std::wstring(L"51%"));
    }
    CHECK_EQ(vitalis::CorePercentText(51.4, vitalis::PortugueseBrazilStyle()), std::wstring(L"51%"));
    CHECK_EQ(vitalis::CorePercentText(std::numeric_limits<double>::quiet_NaN(), vitalis::PortugueseBrazilStyle()),
             std::wstring(L"\u2014"));
    // A thousands group shows the locale's separator: "." in pt-BR, "," in en-US.
    CHECK_EQ(vitalis::CorePercentText(1234.0, vitalis::PortugueseBrazilStyle()), std::wstring(L"1.234%"));
    CHECK_EQ(vitalis::CorePercentText(1234.0, vitalis::EnglishUnitedStatesStyle()), std::wstring(L"1,234%"));
    CHECK_EQ(vitalis::CorePercentText(std::numeric_limits<double>::infinity(), vitalis::PortugueseBrazilStyle()),
             std::wstring(L"\u2014"));
}

TEST(cpu_cores_placement_of_a_partial_row_and_out_of_range_indices)
{
    // 9 rings: the second row holds 4 rings, so it is centered: its first ring starts 62 DIP in from the text column's
    // left edge at 24 (the row is 168 DIP wide in 292 DIP).
    const CoreRingGrid g9 = vitalis::CoreRingGridFor(9);
    const A11yRect partialFirst = vitalis::CoreRingRect(g9, 9, 5, 24.0f, 316.0f, 100.0f);
    CHECK(Near(partialFirst.left, 86.0f));
    // An index equal to the count, or past it, gives an empty rectangle.
    const A11yRect past = vitalis::CoreRingRect(g9, 9, 9, 24.0f, 316.0f, 100.0f);
    CHECK(Near(past.right - past.left, 0.0f));
    CHECK(Near(past.bottom - past.top, 0.0f));
}

TEST(cpu_cores_arc_end_clamps_usage_and_maps_non_finite_to_zero)
{
    // Usage above 100 stops at the top again, and a NaN usage is drawn as 0 percent.
    const vitalis::CorePoint full = vitalis::CoreArcEnd(150.0, 10.0f, 50.0f, 50.0f);
    CHECK(Near(full.x, 50.0f));
    CHECK(Near(full.y, 40.0f));
    const vitalis::CorePoint nan = vitalis::CoreArcEnd(std::numeric_limits<double>::quiet_NaN(), 10.0f, 50.0f, 50.0f);
    CHECK(Near(nan.x, 50.0f));
    CHECK(Near(nan.y, 40.0f));
}

TEST(cpu_cores_layout_is_empty_while_hidden)
{
    CpuCoresState state;
    const CoreCardLayout layout =
        vitalis::BuildCoreCardLayout(state, EnglishStrings(), vitalis::EnglishUnitedStatesStyle(), 12.0f, 328.0f, 100.0f);
    CHECK(Near(layout.card.bottom - layout.card.top, 0.0f));
    CHECK(layout.rings.empty());
    CHECK(layout.legend.empty());
}

// ---- The accessible items ----

TEST(cpu_cores_a11y_lists_the_group_then_each_ring_then_each_legend_line)
{
    CpuCoresState state;
    state.Apply(ReadingWith(MakeCores(16, 8), 51.0, 58.0));
    const CoreCardLayout layout =
        vitalis::BuildCoreCardLayout(state, EnglishStrings(), vitalis::EnglishUnitedStatesStyle(), 12.0f, 328.0f, 100.0f);
    vitalis::PanelA11yBuilder builder(340.0f, 400.0f);
    vitalis::AppendCoreCardA11y(builder, layout, EnglishStrings().group);

    const std::vector<vitalis::A11yItem>& items = builder.Items();
    CHECK_EQ(items.size(), static_cast<std::size_t>(1 + 16 + 2));
    if (items.size() != 19) {
        return;
    }
    CHECK(items[0].role == vitalis::A11yRole::Image);
    CHECK_EQ(items[0].name, std::wstring(L"Processor cores"));
    CHECK(items[1].role == vitalis::A11yRole::Text);
    CHECK_EQ(items[1].name, std::wstring(L"Core 9, 40%"));
    CHECK(Near(items[1].rect.left, 24.0f));
    CHECK(Near(items[1].rect.top, 112.0f));
    CHECK(Near(items[1].rect.right, 24.0f + 29.5f));
    // Reading order: the efficiency cores (processors 8 to 15) first, so items[8] is processor 15 and items[16] is processor 7.
    CHECK_EQ(items[8].name, std::wstring(L"Core 16, 75%"));
    CHECK_EQ(items[16].name, std::wstring(L"Core 8, 35%"));
    CHECK_EQ(items[17].name, std::wstring(L"Efficiency cores: 58%"));
    CHECK_EQ(items[18].name, std::wstring(L"Performance cores: 51%"));
    CHECK(Near(items[18].rect.top, 205.0f));
}

TEST(cpu_cores_a11y_adds_nothing_while_hidden)
{
    CpuCoresState state;
    const CoreCardLayout layout =
        vitalis::BuildCoreCardLayout(state, EnglishStrings(), vitalis::EnglishUnitedStatesStyle(), 12.0f, 328.0f, 100.0f);
    vitalis::PanelA11yBuilder builder(340.0f, 400.0f);
    vitalis::AppendCoreCardA11y(builder, layout, EnglishStrings().group);
    CHECK(builder.Items().empty());
}

// ---- Text helpers ----

TEST(cpu_cores_fill_numbered_replaces_each_token_once)
{
    CHECK_EQ(vitalis::FillNumbered(L"Core {0}, {1}", {L"3", L"54%"}), std::wstring(L"Core 3, 54%"));
    CHECK_EQ(vitalis::FillNumbered(L"Core {0}", {}), std::wstring(L"Core {0}"));
    CHECK_EQ(vitalis::FillNumbered(L"Sem marcas", {L"x"}), std::wstring(L"Sem marcas"));
}
