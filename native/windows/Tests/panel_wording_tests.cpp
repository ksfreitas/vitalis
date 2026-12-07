// Tests for the pure rules of the Temperature panel (Vitalis/Panels/PanelWording.h): the temperature zone
// labels, the reason words and the view an unavailable module shows. The rules map codes to generated string ids,
// so the tests compare ids; the words themselves are checked by strings_parity_tests.cpp.
#include "TestHarness.h"

#include "StringIds.h"
#include "Vitalis/Panels/PanelWording.h"

#include <cstdint>

namespace {

namespace str = vitalis::strings;
namespace panels = vitalis::panels;

}  // namespace

TEST(panel_wording_temperature_zone_labels_number_the_zones)
{
    CHECK_EQ(panels::ZoneLabelId(0), static_cast<unsigned>(str::IDS_PANEL_TMP_ZONE_1));
    CHECK_EQ(panels::ZoneLabelId(7), static_cast<unsigned>(str::IDS_PANEL_TMP_ZONE_8));
    // The panel has labels for eight zones; a ninth zone is left out of the numbers.
    CHECK_EQ(panels::ZoneLabelId(8), 0u);
}

TEST(panel_wording_reason_codes_map_to_reason_strings)
{
    CHECK_EQ(panels::ReasonWordId(1), static_cast<unsigned>(str::IDS_REASON_NO_HARDWARE));
    CHECK_EQ(panels::ReasonWordId(2), static_cast<unsigned>(str::IDS_REASON_NO_SENSOR));
    CHECK_EQ(panels::ReasonWordId(3), static_cast<unsigned>(str::IDS_REASON_NEEDS_PERF_LOG_USERS));
    CHECK_EQ(panels::ReasonWordId(4), static_cast<unsigned>(str::IDS_REASON_UNSUPPORTED_OS));
    CHECK_EQ(panels::ReasonWordId(5), static_cast<unsigned>(str::IDS_REASON_DISK_DISCONNECTED));
    CHECK_EQ(panels::ReasonWordId(6), static_cast<unsigned>(str::IDS_REASON_OFFLINE));
    CHECK_EQ(panels::ReasonWordId(7), static_cast<unsigned>(str::IDS_REASON_NOT_CONFIGURED));
    CHECK_EQ(panels::ReasonWordId(8), static_cast<unsigned>(str::IDS_REASON_DRIVER_MISSING_FIELD));
    // No reason (0), and code 9 (needs_elevation), which has no word of its own: the generic unavailable word.
    CHECK_EQ(panels::ReasonWordId(0), static_cast<unsigned>(str::IDS_STATE_UNAVAILABLE));
    CHECK_EQ(panels::ReasonWordId(9), static_cast<unsigned>(str::IDS_STATE_UNAVAILABLE));
}

TEST(panel_wording_unavailable_view_only_for_state_three)
{
    // VtState: 0 normal, 1 warning, 2 critical, 3 unavailable, 4 no thresholds.
    CHECK(panels::ViewFor(0) == panels::PanelView::Details);
    CHECK(panels::ViewFor(1) == panels::PanelView::Details);
    CHECK(panels::ViewFor(2) == panels::PanelView::Details);
    CHECK(panels::ViewFor(3) == panels::PanelView::Unavailable);
    CHECK(panels::ViewFor(4) == panels::PanelView::Details);
}
