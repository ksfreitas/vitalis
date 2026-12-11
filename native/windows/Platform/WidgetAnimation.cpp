#include "WidgetAnimation.h"

#include <cmath>

namespace vitalis {
namespace {

// One run, from shown to hidden or back, lasts 167 ms (design/vitalis-design-system/components/TaskbarWidget/README.md,
// section "Hide and fade").
constexpr std::int64_t kRunMs = 167;

// Ease-out: the fastest part is at the start, and the widget slows into its rest position. The contract names
// ease-out without a formula, so the cubic 1 - (1 - t)^3 is used for t in [0, 1].
double EaseOutCubic(double t)
{
    const double remaining = 1.0 - t;
    return 1.0 - remaining * remaining * remaining;
}

}  // namespace

void WidgetAnimation::Start(AnimationDirection direction, std::int64_t nowMs, int thicknessPx, TaskbarEdge edge)
{
    direction_ = direction;
    edge_ = edge;
    thicknessPx_ = thicknessPx;
    // Hide goes from shown (0) to hidden (1); Show goes from hidden back to shown.
    const bool hiding = direction == AnimationDirection::Hide;
    fromHidden_ = hiding ? 0.0 : 1.0;
    toHidden_ = hiding ? 1.0 : 0.0;
    startMs_ = nowMs;
    durationMs_ = kRunMs;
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
    // The full run covers the whole range in 167 ms, so the return covers the distance left at the same pace.
    durationMs_ = std::llround(static_cast<double>(kRunMs) * std::fabs(toHidden_ - fromHidden_));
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
    return fromHidden_ + (toHidden_ - fromHidden_) * EaseOutCubic(fraction);
}

AnimationSample WidgetAnimation::SampleAt(double hidden, bool done) const
{
    const int slide = static_cast<int>(std::lround(hidden * static_cast<double>(thicknessPx_)));
    AnimationSample sample{0, 0, 0, done};
    switch (edge_) {
    case TaskbarEdge::Bottom:
        sample.offsetY = slide;
        break;
    case TaskbarEdge::Top:
        sample.offsetY = -slide;
        break;
    case TaskbarEdge::Left:
        sample.offsetX = -slide;
        break;
    case TaskbarEdge::Right:
        sample.offsetX = slide;
        break;
    }
    // Alpha is 255 when shown and 0 when hidden.
    sample.alpha = static_cast<std::uint8_t>(std::lround((1.0 - hidden) * 255.0));
    return sample;
}

}  // namespace vitalis
