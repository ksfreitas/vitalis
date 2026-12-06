// Tests of the card heights of the module panels (Vitalis/Panels/PanelGeometry.h). The process card always reserves
// the same rows, so the height of the panel does not change from tick to tick when the number of processes changes.
#include "TestHarness.h"

#include "Vitalis/Panels/PanelGeometry.h"

#include <cstddef>

// The panel height does not depend on the number of processes in the data: 0, 1, 3 and 6 give one height.
TEST(panel_process_card_height_is_the_same_for_any_process_count)
{
    const float expected = vitalis::panel::ProcessCardHeight(0);
    for (std::size_t processes : {std::size_t{0}, std::size_t{1}, std::size_t{3}, std::size_t{6}}) {
        CHECK(vitalis::panel::ProcessCardHeight(processes) == expected);
        CHECK_EQ(vitalis::panel::ProcessRowsReserved(processes), vitalis::panel::kProcessRows);
    }
}

// The reserved rows are the rows the card draws, and the card height follows them.
TEST(panel_process_card_reserves_the_process_rows)
{
    CHECK_EQ(vitalis::panel::kProcessRows, std::size_t{4});
    CHECK(vitalis::panel::ProcessCardHeight(0) > vitalis::panel::kProcessRowPitch * 3.0f);
}
