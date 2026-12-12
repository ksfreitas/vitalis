#pragma once
// State machine of the taskbar widget (specs/archived/taskbar-widget/contracts.md, widget state table). Pure: no OS
// calls, no threads, no allocation. The shell feeds it probe results, layout counts, fullscreen and auto-hide
// facts and the time in integer milliseconds, and reads the phase back. Time matters for two rules only: the
// 3 s probe failure and the 1 s restore of an item in the empty phase.

#include <cstdint>

namespace vitalis {

// The phases of the widget. Starting, Shown, Empty and Unavailable are the live phases. FullscreenHidden and
// TaskbarHidden hide the widget on top of the live phase, which is kept underneath and comes back when they end.
enum class WidgetPhase : std::uint8_t { Starting, Shown, Empty, Unavailable, FullscreenHidden, TaskbarHidden };

class WidgetState {
public:
    // Settles the time-based rules at nowMs. The shell calls it on every tick, so a 3 s failure or a 1 s restore
    // takes effect on time even when no other input arrives.
    void Tick(std::int64_t nowMs);

    // The probe reported status ok and the taskbar rectangle was read. Starting and Unavailable become Shown.
    void OnProbeOk(std::int64_t nowMs);

    // The probe reported a status other than ok. The live phase becomes Unavailable after 3000 ms of continuous
    // failure. Repeated failed reports do not restart the count; OnProbeOk cancels it. While the taskbar is hidden
    // the report is not counted (see OnTaskbarHidden).
    void OnProbeFailed(std::int64_t nowMs);

    // The taskbar rectangle cannot be read. Starting, Shown and Empty become Unavailable at once.
    void OnTaskbarRectMissing();

    // The layout fits `count` items in the free span at nowMs. Zero takes Shown to Empty at once. One or more
    // takes Empty to Shown once the span has had room for 1000 ms without a gap. Starting and Unavailable ignore it.
    void OnItemsFit(std::uint32_t count, std::int64_t nowMs);

    // The same count, from a placer that has already waited its own restore delay (WidgetPlacer::Place). One or more
    // items take Empty to Shown at once, so the restore waits one second in total. Otherwise as OnItemsFit.
    void OnItemsFitSettled(std::uint32_t count, std::int64_t nowMs);

    // Fullscreen on the widget's monitor (true) or ended (false).
    void OnFullscreen(bool fullscreen);

    // Auto-hide hides the taskbar (true) or shows it again (false). While hidden the probe-failure count is paused and
    // cleared, so it starts again only from failures reported after the taskbar shows.
    void OnTaskbarHidden(bool hidden);

    // TaskbarCreated: Explorer restarted. The live phase becomes Starting and the running timers are cleared.
    void OnTaskbarCreated();

    // The phase to show. Fullscreen takes priority over taskbar hidden, and both take priority over the live phase.
    WidgetPhase Phase() const;

    // True in Unavailable and Empty: the single application icon is shown.
    bool ShowsApplicationIcon() const;

    // True only in Shown.
    bool WidgetVisible() const;

private:
    // Applies the timers that have expired at nowMs to the live phase.
    void Settle(std::int64_t nowMs);

    WidgetPhase live_ = WidgetPhase::Starting;
    bool fullscreen_ = false;
    bool taskbarHidden_ = false;  // the hidden state last reported by OnTaskbarHidden
    // Start time of each running timer, or -1 when it is not running. fitSinceMs_ is set only in Empty.
    std::int64_t failSinceMs_ = -1;
    std::int64_t fitSinceMs_ = -1;
};

}  // namespace vitalis
