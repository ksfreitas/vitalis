#include "WidgetSeries.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace vitalis {
namespace {

// Levels per whole value: the top level 64 is the value 1.
constexpr float kQuantizeSteps = 64.0f;

// Two raw values are the same sample when they are equal or both NaN, so a NaN pushed into a flat window is no change.
bool SameRaw(float a, float b)
{
    return a == b || (std::isnan(a) && std::isnan(b));
}

}  // namespace

std::uint8_t Quantize(float normalized)
{
    if (!std::isfinite(normalized)) {
        return 0;
    }
    // std::round rounds halves away from zero, as Swift's rounded() does in the macOS menu bar.
    const float steps = std::round(normalized * kQuantizeSteps);
    if (steps <= 0.0f) {
        return 0;
    }
    if (steps >= kQuantizeSteps) {
        return static_cast<std::uint8_t>(kQuantizeSteps);
    }
    return static_cast<std::uint8_t>(steps);
}

float ScaledLevel(float value, float scale)
{
    // The comparison is false for a NaN scale too, so it gives 0 as well.
    if (!std::isfinite(value) || !(scale > 0.0f)) {
        return 0.0f;
    }
    return std::clamp(value / scale, 0.0f, 1.0f);
}

void WidgetSeries::Push(float value)
{
    // The window after the shift is the window before it moved one place, with the new sample at the newest end. The two
    // differ unless every sample before the push already equals the new one: then the shift moves nothing that is drawn.
    const std::uint8_t level = Quantize(value);
    bool same = true;
    if (rawScaled_) {
        for (const float sample : raw_) {
            if (!SameRaw(sample, value)) {
                same = false;
                break;
            }
        }
    } else {
        for (const std::uint8_t sample : levels_) {
            if (sample != level) {
                same = false;
                break;
            }
        }
    }
    if (!same) {
        changed_ = true;
    }
    // The slot of the next push holds the oldest sample, so the overwrite drops it.
    raw_[next_] = value;
    levels_[next_] = level;
    next_ = (next_ + 1) % kSampleCount;
}

void WidgetSeries::SetRawScaled(bool rawScaled)
{
    rawScaled_ = rawScaled;
}

WidgetSeries::Levels WidgetSeries::Samples() const
{
    Levels out{};
    for (std::size_t i = 0; i < kSampleCount; ++i) {
        out[i] = levels_[(next_ + i) % kSampleCount];
    }
    return out;
}

WidgetSeries::Levels WidgetSeries::ScaledSamples(float scale) const
{
    Levels out{};
    for (std::size_t i = 0; i < kSampleCount; ++i) {
        out[i] = Quantize(ScaledLevel(raw_[(next_ + i) % kSampleCount], scale));
    }
    return out;
}

float WidgetSeries::MaxRaw() const
{
    float peak = 0.0f;
    for (const float value : raw_) {
        if (std::isfinite(value) && value > peak) {
            peak = value;
        }
    }
    return peak;
}

bool WidgetSeries::TakeChanged()
{
    const bool changed = changed_;
    changed_ = false;
    return changed;
}

void WidgetSeries::Clear()
{
    levels_.fill(0);
    raw_.fill(0.0f);
    next_ = 0;
    changed_ = true;
}

float FusedNetworkScale(const WidgetSeries& upload, const WidgetSeries& download)
{
    return std::max({upload.MaxRaw(), download.MaxRaw(), kNetworkScaleFloor});
}

float SingleNetworkScale(const WidgetSeries& series)
{
    return std::max(series.MaxRaw(), kNetworkScaleFloor);
}

}  // namespace vitalis
