#pragma once
// Fade of the taskbar widget while auto-hide hides or shows the taskbar (architecture Decision 6, Path B). The widget fades
// in opacity only and never moves: it has no link to the slide of the taskbar, so its offsets stay zero. Pure: time is
// passed in as milliseconds and no timer runs here. The host runs its timer only while Active() is true and calls
// Sample() on each tick.

#include <cstdint>

namespace vitalis {

// Hide fades the widget out; Show fades it back in.
enum class AnimationDirection { Hide, Show };

// The widget at one instant: its offsets from the shown position in pixels, which are always 0 (the host adds them to the
// window position), its alpha (255 shown, 0 hidden), and whether the run has reached its end (done). A finished run also
// clears Active().
struct AnimationSample {
    int offsetX;
    int offsetY;
    std::uint8_t alpha;
    bool done;
};

class WidgetAnimation {
public:
    // Starts a run from the rest position of direction: Hide from shown, Show from hidden. The run begins delayMs after
    // nowMs. Until then Sample reports the starting alpha and the run stays active. Hide lasts 100 ms, Show 100 ms.
    // Start always begins from the rest position, even during a run, so it can jump; use Reverse to change direction.
    void Start(AnimationDirection direction, std::int64_t nowMs, std::int64_t delayMs = 0);

    // Turns an active run around at its current alpha, without a jump. The return lasts the full time of its new direction
    // times the distance left, so it never takes longer than a full run. Does nothing when the run is not active.
    void Reverse(std::int64_t nowMs);

    // The widget at nowMs. Times before the start count as the start and times after the end count as the end.
    // The first sample at or after the end reports done and clears Active().
    AnimationSample Sample(std::int64_t nowMs);

    // True from Start or Reverse until Sample reports done. A new object is not active.
    bool Active() const;

private:
    // The hidden fraction at nowMs: 0 is shown, 1 is hidden. It follows the run linearly and clamps to its ends.
    double HiddenAt(std::int64_t nowMs) const;

    // The sample for a hidden fraction: no offset, and the alpha that goes with it.
    AnimationSample SampleAt(double hidden, bool done) const;

    bool active_ = false;
    AnimationDirection direction_ = AnimationDirection::Hide;
    double fromHidden_ = 0.0;
    double toHidden_ = 0.0;
    std::int64_t startMs_ = 0;
    std::int64_t durationMs_ = 0;
};

}  // namespace vitalis
