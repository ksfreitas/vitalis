#pragma once
// Fade of a panel as it opens and closes (ADR 0023). The panel changes opacity only and never moves. Pure: time is
// passed in as milliseconds and no timer runs here. The window runs its timer only while Active() is true and reads
// Alpha() on each tick, so a late tick skips steps and does not make the fade longer.
// Panels/PanelWindow drives it with a window timer and the window opacity.

#include <cstdint>

namespace vitalis {

class PanelFade {
public:
    static constexpr std::int64_t kInMs = 150;
    static constexpr std::int64_t kOutMs = 100;

    // Starts a fade from hidden (0) to shown (255) that takes kInMs.
    void StartIn(std::int64_t nowMs);

    // Starts a fade from the opacity at nowMs to hidden (0). It takes the part of kOutMs that matches that opacity, so a
    // panel that closes during its fade in leaves sooner and without a jump.
    void StartOut(std::int64_t nowMs);

    // The window opacity at nowMs. Times before the start count as the start and times after the end count as the end.
    // The first call at or after the end clears Active(). A new object answers 255.
    std::uint8_t Alpha(std::int64_t nowMs);

    // True from StartIn or StartOut until Alpha reaches the end.
    bool Active() const;

private:
    // The opacity at nowMs as a fraction: 0 is hidden, 1 is shown.
    double OpacityAt(std::int64_t nowMs) const;

    void Start(double from, double to, std::int64_t durationMs, std::int64_t nowMs);

    bool active_ = false;
    double from_ = 1.0;
    double to_ = 1.0;
    std::int64_t startMs_ = 0;
    std::int64_t durationMs_ = 0;
};

// What a panel window that is fading out does with a message (ADR 0023): it takes no input, changes nothing it shows and is
// not offered to UI Automation.
enum class PanelClosingMessage { Swallow, SystemDefault, Handle };
PanelClosingMessage PanelClosingRoute(unsigned message);

}  // namespace vitalis
