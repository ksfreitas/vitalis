#pragma once
// Pure rules of the module panels: the string ids of the codes the core sends, the words of the sensor rows of the
// Temperature panel (zones, fans and power), the label of the power total, and the view an unavailable module shows.
// Header only, with no window and no Direct2D, so tests.exe can compile it (Tests/panel_wording_tests.cpp). It needs only
// the generated string ids.
//
// The code tables are in crates/vitalis-core/src/panel.rs and contracts.md: reason codes 1 to 9
// (vitalis_sensors::Reason) and VtState 3 for an unavailable module.

#include "Platform/ProcessEmptyText.h"
#include "StringIds.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace vitalis::panels {

// VtState of an unavailable module.
inline constexpr std::uint8_t kUnavailableState = 3;

// What the panel body shows: the details (value, state, numbers and history) or the unavailable view (the reason).
enum class PanelView { Details, Unavailable };

inline PanelView ViewFor(std::uint8_t heroState)
{
    return heroState == kUnavailableState ? PanelView::Unavailable : PanelView::Details;
}

// The string id of the words of a sensor row, by the key that ClassifySensor (Platform/SensorNames.h) gives its raw id, or
// SensorNameOf (Platform/PanelRules.h) for an entry with no label. Zero for an empty key or for a key the panel has no
// words for.
inline unsigned SensorLabelId(std::wstring_view key)
{
    if (key == L"panel.tmp.zone.unnamed") {
        return strings::IDS_PANEL_TMP_ZONE_UNNAMED;
    }
    if (key == L"panel.tmp.zone.cpu") {
        return strings::IDS_PANEL_TMP_ZONE_CPU;
    }
    if (key == L"panel.tmp.zone.ccd") {
        return strings::IDS_PANEL_TMP_ZONE_CCD;
    }
    if (key == L"panel.tmp.zone.board") {
        return strings::IDS_PANEL_TMP_ZONE_BOARD;
    }
    if (key == L"panel.tmp.zone.memory") {
        return strings::IDS_PANEL_TMP_ZONE_MEMORY;
    }
    if (key == L"panel.tmp.fan") {
        return strings::IDS_PANEL_TMP_FAN;
    }
    if (key == L"panel.tmp.power.package") {
        return strings::IDS_PANEL_TMP_POWER_PACKAGE;
    }
    if (key == L"panel.tmp.power.cores") {
        return strings::IDS_PANEL_TMP_POWER_CORES;
    }
    if (key == L"panel.tmp.power.dram") {
        return strings::IDS_PANEL_TMP_POWER_DRAM;
    }
    if (key == L"panel.tmp.power.gpu") {
        return strings::IDS_PANEL_TMP_POWER_GPU;
    }
    return 0;
}

// The label of the power total: "Total (measured)" when the total is the sum of the measured parts, else "Total".
inline unsigned PowerTotalLabelId(bool measured)
{
    if (measured) {
        return strings::IDS_PANEL_TMP_POWER_TOTAL_MEASURED;
    }
    return strings::IDS_PANEL_TMP_POWER_TOTAL;
}

// The words of a sensor row with its number in place of {0}. A negative number, or words without the placeholder, give the
// words unchanged.
inline std::wstring WithNumber(std::wstring text, int number)
{
    const std::size_t at = text.find(L"{0}");
    if (number < 0 || at == std::wstring::npos) {
        return text;
    }
    text.replace(at, 3, std::to_wstring(number));
    return text;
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
    case 9:
        return strings::IDS_REASON_NEEDS_ELEVATION;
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
