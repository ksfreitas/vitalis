#pragma once
// Interpretation of the taskbar UI Automation probe (specs/archived/taskbar-widget/architecture.md, Decision 7; ProbeSnapshot
// in contracts.md). Pure: no UI Automation call, no OS call and no thread. The probe thread reads the elements from
// the cached tree and passes them here as a flat list. Elements are matched by class name and automation id, never
// by the localized name.

#include <cstdint>
#include <span>
#include <string_view>

namespace vitalis {

// Status of a probe. The names are the ones of ProbeSnapshot in contracts.md.
enum class ProbeStatus : std::uint8_t { Ok, NoTaskbar, ElementMissing, Timeout, ComError };

// The contract name of a status: "ok", "no_taskbar", "element_missing", "timeout" or "com_error".
std::string_view ProbeStatusName(ProbeStatus status);

// A rectangle in whole screen pixels, with the same layout as the UI Automation bounding rectangle.
struct ProbeRect {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t width = 0;
    std::int32_t height = 0;
};

// One element of the probe. The name is not carried: matching never uses it. The views must outlive the call.
struct ProbedElement {
    std::wstring_view className;
    std::wstring_view automationId;
    std::wstring_view controlType;
    ProbeRect bounds;
};

// What Interpret found. Unless the status is ok, every rectangle and coordinate is zero.
struct ProbeResultModel {
    ProbeStatus status = ProbeStatus::ElementMissing;
    ProbeRect startRect;            // Start button, in screen pixels
    ProbeRect appAreaRect;          // union of the task buttons; with none, union of Start and Widgets
    ProbeRect trayStartRect;        // bounding rectangle of the tray start element (SystemTrayIcon)
    std::int32_t appAreaEnd = 0;    // right edge (x) of the app area, in screen pixels
    std::int32_t trayStart = 0;     // left edge (x) of the tray, in screen pixels
};

// Finds the Start button, the app area and the tray start in one probe's elements. The app area is the union of the
// task buttons that have a width and a height; with none, the union of Start and Widgets (Widgets only when present).
// appAreaEnd is the right edge of that union. The tray start is the SystemTrayIcon element with the smallest x, then
// the smallest y, whatever the list order. Status ok needs the Start button and the tray start. A missing one, or an
// empty list, gives element_missing. buildNumber selects the element table of the build (see the .cpp file).
ProbeResultModel Interpret(std::span<const ProbedElement> elements, std::uint32_t buildNumber);

// Drops probe snapshots that are older than the last accepted one (ProbeSnapshot.sequence). A sequence equal to the
// last accepted one is not older and is accepted.
class SnapshotGate {
public:
    // Returns true when the snapshot is accepted and moves the mark to its sequence. Returns false when it is stale;
    // a stale snapshot does not move the mark.
    bool Accept(std::uint32_t sequence);

private:
    bool hasAccepted_ = false;
    std::uint32_t last_ = 0;
};

}  // namespace vitalis
