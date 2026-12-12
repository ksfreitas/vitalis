#include "WidgetAnimation.h"

#include <cmath>

namespace vitalis {
namespace {

// The owner's decision of 2026-12-11: hide fades out in 100 ms; show fades in over 100 ms once the taskbar is fully
// shown and stable. No movement.
constexpr std::int64_t kHideRunMs = 100;
constexpr std::int64_t kShowRunMs = 100;

}  // namespace

void WidgetAnimation::Start(AnimationDirection direction, std::int64_t nowMs, std::int64_t delayMs)
{
    direction_ = direction;
    // Hide goes from shown (0) to hidden (1); Show goes from hidden back to shown.
    const bool hiding = direction == AnimationDirection::Hide;
    fromHidden_ = hiding ? 0.0 : 1.0;
    toHidden_ = hiding ? 1.0 : 0.0;
    // The run begins after the delay; until then the widget keeps its starting alpha.
    startMs_ = nowMs + delayMs;
    durationMs_ = hiding ? kHideRunMs : kShowRunMs;
    active_ = true;
}

void WidgetAnimation::Reverse(std::int64_t nowMs)
{
    if (!active_) {
        return;
    }
    // Continue from the hidden fraction the widget has at this instant, so the position does not jump.
    const double current = HiddenAt(nowMs);
    direction_ = direction_ == AnimationDirection::Hide ? AnimationDirection::Show : AnimationDirection::Hide;
    fromHidden_ = current;
    toHidden_ = direction_ == AnimationDirection::Hide ? 1.0 : 0.0;
    startMs_ = nowMs;
    // The return runs at the full pace of its new direction, so it lasts only as long as the distance left.
    const std::int64_t fullRunMs = direction_ == AnimationDirection::Hide ? kHideRunMs : kShowRunMs;
    durationMs_ = std::llround(static_cast<double>(fullRunMs) * std::fabs(toHidden_ - fromHidden_));
}

AnimationSample WidgetAnimation::Sample(std::int64_t nowMs)
{
    if (!active_ || nowMs - startMs_ >= durationMs_) {
        active_ = false;
        return SampleAt(toHidden_, true);
    }
    return SampleAt(HiddenAt(nowMs), false);
}

bool WidgetAnimation::Active() const
{
    return active_;
}

double WidgetAnimation::HiddenAt(std::int64_t nowMs) const
{
    const std::int64_t elapsed = nowMs - startMs_;
    if (elapsed >= durationMs_) {
        return toHidden_;
    }
    if (elapsed <= 0) {
        return fromHidden_;
    }
    // Here 0 < elapsed < durationMs_, so the division is safe.
    const double fraction = static_cast<double>(elapsed) / static_cast<double>(durationMs_);
    return fromHidden_ + (toHidden_ - fromHidden_) * fraction;
}

AnimationSample WidgetAnimation::SampleAt(double hidden, bool done) const
{
    // The widget does not move, so both offsets are zero.
    AnimationSample sample{0, 0, 0, done};
    // Alpha is 255 when shown and 0 when hidden.
    sample.alpha = static_cast<std::uint8_t>(std::lround((1.0 - hidden) * 255.0));
    return sample;
}

}  // namespace vitalis
