#pragma once
// Sample rings of the taskbar widget (architecture Decision 13; contracts.md "Widget drawing").
//
// A WidgetSeries keeps the newest 30 samples of one drawn item in fixed arrays. Each sample keeps its raw value and
// its quantized level, round(value * 64) limited to 0 .. 64. Percent and temperature items draw Samples(), whose
// pushed values are already 0 to 1. The network items push bytes per second and draw ScaledSamples() on a common
// scale: FusedNetworkScale for the upload and download of the fused item, SingleNetworkScale for one rate. Missing
// samples are leading zeros. Pure: no window, no OS call and no heap; a push writes two array slots.
//
// The change flag tells the host that the drawn chart may differ, so an item is drawn again only then. A percent series
// (the default) changes when its quantized levels change. A raw-scaled series (SetRawScaled) changes when its raw values
// change: its levels saturate for bytes per second (any rate of 1/128 B/s or more gives 64), so the levels cannot show a
// change of the rate that the scaled chart does show.

#include <array>
#include <cstddef>
#include <cstdint>

namespace vitalis {

// Floor of every network scale: 8 KiB/s, in bytes per second. A quiet link still draws a small chart.
inline constexpr float kNetworkScaleFloor = 8192.0f;

// Quantized level of a value: round(value * 64) limited to 0 .. 64. NaN and infinity give 0.
std::uint8_t Quantize(float normalized);

// value / scale limited to 0 .. 1. NaN, infinity and a scale that is not above zero give 0.
float ScaledLevel(float value, float scale);

class WidgetSeries {
public:
    static constexpr std::size_t kSampleCount = 30;
    using Levels = std::array<std::uint8_t, kSampleCount>;

    // Appends one sample and drops the oldest. A percent or temperature item pushes its 0 to 1 level; a network
    // item pushes its rate in bytes per second. The change flag is set as described at TakeChanged.
    void Push(float value);

    // Chooses the change rule of the flag: false (the default) for a percent series, true for a raw-scaled series
    // (see the top of this file). Set it before the first push.
    void SetRawScaled(bool rawScaled);

    // The quantized levels of the pushed values, oldest first.
    Levels Samples() const;

    // The levels of the raw values divided by one common scale (ScaledLevel, then Quantize), oldest first.
    Levels ScaledSamples(float scale) const;

    // Largest finite raw value of the window; 0 when there is none. NaN and infinity are ignored.
    float MaxRaw() const;

    // True when the drawn window changed since the last call; the call clears the flag. A push changes the window when
    // the 30 samples after it differ from the 30 before it, the shift moving every sample one place. For a percent series
    // the samples compared are the quantized levels, so equal values and sub-level changes change nothing. For a
    // raw-scaled series they are the raw values, so a flat window of equal rates changes nothing and any rate change does.
    // Clear always changes the window.
    bool TakeChanged();

    // Empties the window back to leading zeros and sets the flag.
    void Clear();

private:
    std::array<std::uint8_t, kSampleCount> levels_{};
    std::array<float, kSampleCount> raw_{};
    std::size_t next_ = 0;  // slot of the next push, which is also the oldest sample
    bool changed_ = false;
    bool rawScaled_ = false;
};

// Scale of the fused network item: max(upload max, download max, 8192 B/s).
float FusedNetworkScale(const WidgetSeries& upload, const WidgetSeries& download);

// Scale of a single network item: max(series max, 8192 B/s).
float SingleNetworkScale(const WidgetSeries& series);

}  // namespace vitalis
