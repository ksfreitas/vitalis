#pragma once
// Pure rules of the Temperature panel: the string ids of the codes the core sends, the labels of the numbers
// the shell adds, and the view an unavailable module shows. Header only, with no window and no Direct2D, so
// tests.exe can compile it (Tests/panel_wording_tests.cpp). It needs only the generated string ids.
//
// The code tables are in crates/vitalis-core/src/panel.rs and contracts.md: reason codes 1 to 8
// (vitalis_sensors::Reason) and VtState 3 for an unavailable module.

#include "Platform/ProcessEmptyText.h"
#include "StringIds.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace vitalis::panels {

// VtState of an unavailable module.
inline constexpr std::uint8_t kUnavailableState = 3;

// The Temperature panel labels the zones zone_0 ... zone_7. A zone beyond these is left out of the numbers.
inline constexpr std::size_t kZoneLabelCount = 8;

// What the panel body shows: the details (value, state, numbers and history) or the unavailable view (the reason).
enum class PanelView { Details, Unavailable };

inline PanelView ViewFor(std::uint8_t heroState)
{
    return heroState == kUnavailableState ? PanelView::Unavailable : PanelView::Details;
}

// The label of temperature zone number index (0 is the first zone). Zero beyond kZoneLabelCount zones.
inline unsigned ZoneLabelId(std::size_t index)
{
    static constexpr unsigned kZoneIds[kZoneLabelCount] = {
        strings::IDS_PANEL_TMP_ZONE_1, strings::IDS_PANEL_TMP_ZONE_2, strings::IDS_PANEL_TMP_ZONE_3,
        strings::IDS_PANEL_TMP_ZONE_4, strings::IDS_PANEL_TMP_ZONE_5, strings::IDS_PANEL_TMP_ZONE_6,
        strings::IDS_PANEL_TMP_ZONE_7, strings::IDS_PANEL_TMP_ZONE_8,
    };
    return index < kZoneLabelCount ? kZoneIds[index] : 0;
}

// The reason text of an unavailable module (reason.*). Zero (no reason) and unknown codes give the generic
// unavailable word.
inline unsigned ReasonWordId(std::uint8_t reason)
{
    switch (reason) {
    case 1:
        return strings::IDS_REASON_NO_HARDWARE;
    case 2:
        return strings::IDS_REASON_NO_SENSOR;
    case 3:
        return strings::IDS_REASON_NEEDS_PERF_LOG_USERS;
    case 4:
        return strings::IDS_REASON_UNSUPPORTED_OS;
    case 5:
        return strings::IDS_REASON_DISK_DISCONNECTED;
    case 6:
        return strings::IDS_REASON_OFFLINE;
    case 7:
        return strings::IDS_REASON_NOT_CONFIGURED;
    case 8:
        return strings::IDS_REASON_DRIVER_MISSING_FIELD;
    default:
        return strings::IDS_STATE_UNAVAILABLE;
    }
}

// The line of an empty process card, by module (panel.<module>.processes.empty). Zero when the kind is None.
inline unsigned ProcessEmptyWordId(vitalis::ProcessEmptyText kind)
{
    switch (kind) {
    case vitalis::ProcessEmptyText::Cpu:
        return strings::IDS_PANEL_CPU_PROCESSES_EMPTY;
    case vitalis::ProcessEmptyText::Memory:
        return strings::IDS_PANEL_MEM_PROCESSES_EMPTY;
    case vitalis::ProcessEmptyText::Gpu:
        return strings::IDS_PANEL_GPU_PROCESSES_EMPTY;
    case vitalis::ProcessEmptyText::Disk:
        return strings::IDS_PANEL_DISK_PROCESSES_EMPTY;
    case vitalis::ProcessEmptyText::Network:
        return strings::IDS_PANEL_NET_PROCESSES_EMPTY;
    case vitalis::ProcessEmptyText::None:
    default:
        return 0;
    }
}

}  // namespace vitalis::panels
