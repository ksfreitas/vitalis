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
    ProbeRect appAreaRect;          // union of the task buttons; with none, the Start button alone
    ProbeRect trayStartRect;        // bounding rectangle of the tray start element (SystemTrayIcon)
    std::int32_t appAreaEnd = 0;    // right edge (x) of the app area, in screen pixels
    std::int32_t trayStart = 0;     // left edge (x) of the tray, in screen pixels
    ProbeRect widgetsRect;          // the Widgets button when it is drawn (it has a width and a height); else all zero
    bool centered = true;           // the taskbar alignment read with the reading; Interpret leaves it true
};

// Finds the Start button, the app area and the tray start in one probe's elements. The app area is the union of the
// task buttons that have a width and a height; with none, the Start button alone.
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

// True when two probe rectangles are equal.
bool SameProbeRect(const ProbeRect& a, const ProbeRect& b);

// True when two readings have the same Start, app area, tray start and Widgets rectangles and the same centered flag. A and
// B are ProbeResultModel or any type with those members (the host compares its ProbeSnapshot this way).
template <class A, class B>
bool SameProbeLayout(const A& a, const B& b)
{
    return SameProbeRect(a.startRect, b.startRect) && SameProbeRect(a.appAreaRect, b.appAreaRect) &&
           SameProbeRect(a.trayStartRect, b.trayStartRect) && SameProbeRect(a.widgetsRect, b.widgetsRect) &&
           a.centered == b.centered;
}

// The pause between two settle readings, in ms, and the most readings one settle run may take, the first one included.
// The Windows 11 taskbar keeps moving its elements for about 300 ms after its last StructureChanged event and raises no
// BoundingRectangle event for that motion (measured on build 26300, 2026-12-21; ADR 0022, amendment of 2026-12-21).
inline constexpr std::uint32_t kProbeSettleIntervalMs = 150;
inline constexpr std::uint32_t kProbeSettleMaxReads = 8;

// Decides whether the probe takes one more reading after a reading that an event or a request caused: readings follow
// while two in a row differ in one of the five things they compare: the Start, app area, tray start and Widgets
// rectangles, or the taskbar alignment. At most kProbeSettleMaxReads readings make one run. A reading whose status is
// not ok ends the run. Pure: the probe thread owns the clock and the wait.
class ProbeSettle {
public:
    // Starts a run: the next reading is the first of the run.
    void Begin();
    // Takes one reading of the run. Returns true when another reading should follow after kProbeSettleIntervalMs, and false
    // when the run ends (two equal readings, a status that is not ok, the cap, or no run started).
    bool After(const ProbeResultModel& model);

private:
    bool active_ = false;
    bool hasPrevious_ = false;
    ProbeResultModel previous_;
    std::uint32_t reads_ = 0;
};

// The wait of the probe thread when nothing is due, the same value as the Win32 INFINITE.
inline constexpr std::uint32_t kProbeWaitInfinite = 0xFFFFFFFFu;

// The wait of the probe thread before its next check, in ms: the earliest of the debounce due time (only while an event is
// pending) and the settle due time (0 means no settle reading is due). A due time already reached gives 0, and nothing due
// gives kProbeWaitInfinite. Pure: the thread passes the clock.
std::uint32_t ProbeWaitMs(std::uint64_t nowMs, bool pending, std::uint64_t debounceDueMs, std::uint64_t settleDueMs);

}  // namespace vitalis
