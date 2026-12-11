#pragma once
// Slide and fade of the taskbar widget while auto-hide hides or shows the taskbar
// (design/vitalis-design-system/components/TaskbarWidget/README.md, "Hide and fade"; architecture Decision 6,
// Path B). Pure: time is passed in as milliseconds and no timer runs here. The host
// runs its timer only while Active() is true and calls Sample() on each tick.

#include "TaskbarGeometry.h"

#include <cstdint>

namespace vitalis {

// Hide moves the widget from shown to hidden; Show moves it back.
enum class AnimationDirection { Hide, Show };

// The widget at one instant: its offset from the shown position in pixels, its alpha (255 shown, 0 hidden), and
// whether the run has reached its rest position (done). A finished run also clears Active().
struct AnimationSample {
    int offsetX;
    int offsetY;
    std::uint8_t alpha;
    bool done;
};

class WidgetAnimation {
public:
    // Starts a run of 167 ms from the rest position of direction: Hide from shown, Show from hidden. The offset
    // at the hidden position is thicknessPx toward the edge: +y bottom, -y top, -x left, +x right. Start always
    // begins from the rest position, even during a run, so it can jump; use Reverse to change direction.
    void Start(AnimationDirection direction, std::int64_t nowMs, int thicknessPx, TaskbarEdge edge);

    // Turns an active run around at its current position, without a jump. The return lasts 167 ms times the
    // distance left, so it never takes longer than a full run. Does nothing when the run is not active.
    void Reverse(std::int64_t nowMs);

    // The widget at nowMs. Times before the start count as the start and times after the end count as the end.
    // The first sample at or after the end reports done and clears Active().
    AnimationSample Sample(std::int64_t nowMs);

    // True from Start or Reverse until Sample reports done. A new object is not active.
    bool Active() const;

private:
    // The hidden fraction at nowMs: 0 is shown, 1 is hidden. It follows the run and clamps to its ends.
    double HiddenAt(std::int64_t nowMs) const;

    // The sample for a hidden fraction, with the slide toward the edge and the alpha that goes with it.
    AnimationSample SampleAt(double hidden, bool done) const;

    bool active_ = false;
    AnimationDirection direction_ = AnimationDirection::Hide;
    TaskbarEdge edge_ = TaskbarEdge::Bottom;
    int thicknessPx_ = 0;
    double fromHidden_ = 0.0;
    double toHidden_ = 0.0;
    std::int64_t startMs_ = 0;
    std::int64_t durationMs_ = 0;
};

}  // namespace vitalis
