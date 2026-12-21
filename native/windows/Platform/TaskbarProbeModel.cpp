// Interpretation of the taskbar UI Automation probe (Decision 7). Declarations and the public contract are in
// TaskbarProbeModel.h. Pure: no OS or UI Automation calls.

#include "TaskbarProbeModel.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace vitalis {

namespace {

// How an element is found. The class name and the automation id must both match when the rule names them; an
// empty field matches any value.
struct ElementRule {
    std::wstring_view className;
    std::wstring_view automationId;
};

// The rules that find the elements of one build.
struct ElementTable {
    ElementRule start;
    ElementRule widgets;
    ElementRule taskButton;
    ElementRule trayStart;
};

// Build 26300 (spike record of 2026-12-10, the owner's PC). The element names of this table were read from the
// real element list of that build. The spike did not check any other build.
const ElementTable kTable26300 = {
    // Start button: class ToggleButton, automation id StartButton.
    ElementRule{L"ToggleButton", L"StartButton"},
    // Widgets button: class ToggleButton, automation id WidgetsButton.
    ElementRule{L"ToggleButton", L"WidgetsButton"},
    // Task buttons: the class alone. Build 26300 has no task list container; the app area comes from these buttons.
    ElementRule{L"Taskbar.TaskListButtonAutomationPeer", L""},
    // Tray start: the SystemTrayIcon element with the smallest x, then the smallest y (any class; the chevron on 26300).
    ElementRule{L"", L"SystemTrayIcon"},
};

// Returns the element table of a build. Every build uses the build 26300 table by default: no other build was
// checked. A build with other names gives element_missing from Interpret, never a crash.
const ElementTable& TableForBuild(std::uint32_t /*buildNumber*/)
{
    return kTable26300;
}

// True when the element is the one the rule names.
bool Matches(const ElementRule& rule, const ProbedElement& element)
{
    if (!rule.className.empty() && element.className != rule.className) {
        return false;
    }
    return rule.automationId.empty() || element.automationId == rule.automationId;
}

// True when a is left of b, or at the same x and above b. The tray start is the earliest matching element in this order.
bool IsEarlier(const ProbeRect& a, const ProbeRect& b)
{
    return a.x < b.x || (a.x == b.x && a.y < b.y);
}

// Right edge (x) of a rectangle in screen pixels.
std::int32_t RightEdge(const ProbeRect& rect)
{
    return rect.x + rect.width;
}

// Bottom edge (y) of a rectangle in screen pixels.
std::int32_t BottomEdge(const ProbeRect& rect)
{
    return rect.y + rect.height;
}

// Smallest rectangle that contains both rectangles.
ProbeRect Union(const ProbeRect& a, const ProbeRect& b)
{
    const std::int32_t left = std::min(a.x, b.x);
    const std::int32_t top = std::min(a.y, b.y);
    const std::int32_t right = std::max(RightEdge(a), RightEdge(b));
    const std::int32_t bottom = std::max(BottomEdge(a), BottomEdge(b));
    return ProbeRect{left, top, right - left, bottom - top};
}

// True when two probe rectangles are equal.
bool SameRect(const ProbeRect& a, const ProbeRect& b)
{
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

}  // namespace

std::string_view ProbeStatusName(ProbeStatus status)
{
    switch (status) {
    case ProbeStatus::Ok:
        return "ok";
    case ProbeStatus::NoTaskbar:
        return "no_taskbar";
    case ProbeStatus::ElementMissing:
        return "element_missing";
    case ProbeStatus::Timeout:
        return "timeout";
    case ProbeStatus::ComError:
        return "com_error";
    }
    // Values outside the enumeration have no contract name.
    return {};
}

ProbeResultModel Interpret(std::span<const ProbedElement> elements, std::uint32_t buildNumber)
{
    const ElementTable& table = TableForBuild(buildNumber);

    // The first element of the Start and Widgets rules, in list order. The tray start is the matching element with the
    // smallest x, then the smallest y, whatever the list order. The task buttons give the union of their rectangles.
    const ProbedElement* start = nullptr;
    const ProbedElement* widgets = nullptr;
    const ProbedElement* trayStart = nullptr;
    std::optional<ProbeRect> taskArea;

    for (const ProbedElement& element : elements) {
        if (start == nullptr && Matches(table.start, element)) {
            start = &element;
        }
        if (widgets == nullptr && Matches(table.widgets, element)) {
            widgets = &element;
        }
        if (Matches(table.trayStart, element) &&
            (trayStart == nullptr || IsEarlier(element.bounds, trayStart->bounds))) {
            trayStart = &element;
        }
        // A task button with no width or no height is not drawn, so it does not extend the app area.
        if (Matches(table.taskButton, element) && element.bounds.width > 0 && element.bounds.height > 0) {
            if (taskArea) {
                taskArea = Union(*taskArea, element.bounds);
            } else {
                taskArea = element.bounds;
            }
        }
    }

    // Defaults: status element_missing and zero rectangles.
    ProbeResultModel result;
    if (start == nullptr || trayStart == nullptr) {
        return result;
    }

    // The app area: the union of the task buttons. With none, the union of Start and Widgets (Widgets when present).
    ProbeRect appAreaRect = start->bounds;
    if (taskArea) {
        appAreaRect = *taskArea;
    } else if (widgets != nullptr) {
        appAreaRect = Union(start->bounds, widgets->bounds);
    }

    result.status = ProbeStatus::Ok;
    result.startRect = start->bounds;
    result.appAreaRect = appAreaRect;
    result.trayStartRect = trayStart->bounds;
    result.appAreaEnd = RightEdge(appAreaRect);
    result.trayStart = trayStart->bounds.x;
    return result;
}

bool SnapshotGate::Accept(std::uint32_t sequence)
{
    if (hasAccepted_ && sequence < last_) {
        return false;
    }
    hasAccepted_ = true;
    last_ = sequence;
    return true;
}

void ProbeSettle::Begin()
{
    active_ = true;
    hasPrevious_ = false;
    reads_ = 0;
}

bool ProbeSettle::After(const ProbeResultModel& model)
{
    if (!active_) {
        return false;
    }
    // A failed reading ends the run: the host counts or ignores it, and a later event or request starts a new run.
    if (model.status != ProbeStatus::Ok) {
        active_ = false;
        return false;
    }
    ++reads_;
    // Two equal readings in a row: the taskbar has settled.
    if (hasPrevious_ && SameRect(model.startRect, previous_.startRect) && SameRect(model.appAreaRect, previous_.appAreaRect) &&
        SameRect(model.trayStartRect, previous_.trayStartRect)) {
        active_ = false;
        return false;
    }
    previous_ = model;
    hasPrevious_ = true;
    // The cap bounds a taskbar that keeps moving: the run ends with this reading.
    if (reads_ >= kProbeSettleMaxReads) {
        active_ = false;
        return false;
    }
    return true;
}

std::uint32_t ProbeWaitMs(std::uint64_t nowMs, bool pending, std::uint64_t debounceDueMs, std::uint64_t settleDueMs)
{
    // The time left until a due time, capped below kProbeWaitInfinite so a far due time never reads as "nothing due".
    const auto remaining = [nowMs](std::uint64_t due) {
        if (due <= nowMs) {
            return std::uint32_t{0};
        }
        return static_cast<std::uint32_t>(std::min<std::uint64_t>(due - nowMs, kProbeWaitInfinite - 1u));
    };
    std::uint32_t wait = kProbeWaitInfinite;
    if (pending) {
        wait = std::min(wait, remaining(debounceDueMs));
    }
    if (settleDueMs != 0) {
        wait = std::min(wait, remaining(settleDueMs));
    }
    return wait;
}

}  // namespace vitalis
