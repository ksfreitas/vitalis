// Widget series tests (T036): the quantized level of a sample, the 30-sample ring of one item and the network scales.
// The rules come from contracts.md ("Widget drawing") and Decision 13 of architecture.md. The quantization matches the
// macOS menu bar: round of value times 64, limited to 0 .. 64, with NaN and infinity as 0.
#include "TestHarness.h"

#include "Platform/WidgetSeries.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <type_traits>
#include <vector>

using vitalis::FusedNetworkScale;
using vitalis::Quantize;
using vitalis::ScaledLevel;
using vitalis::SingleNetworkScale;
using vitalis::WidgetSeries;

namespace {

constexpr std::size_t kCount = WidgetSeries::kSampleCount;

// The levels as one string, oldest first. The harness prints strings and numbers, not byte arrays.
std::string Text(const std::vector<int>& levels)
{
    std::string text;
    for (std::size_t i = 0; i < levels.size(); ++i) {
        if (i > 0) {
            text += ',';
        }
        text += std::to_string(levels[i]);
    }
    return text;
}

std::vector<int> ToInts(const WidgetSeries::Levels& levels)
{
    return std::vector<int>(levels.begin(), levels.end());
}

// The expected window: the given levels at the newest end, zeros before them (missing samples are leading zeros).
std::vector<int> Window(const std::vector<int>& newest)
{
    std::vector<int> window(kCount - newest.size(), 0);
    window.insert(window.end(), newest.begin(), newest.end());
    return window;
}

}  // namespace

TEST(widget_series_quantize_rounds_to_64ths)
{
    CHECK_EQ(static_cast<int>(Quantize(0.0f)), 0);
    CHECK_EQ(static_cast<int>(Quantize(0.25f)), 16);
    CHECK_EQ(static_cast<int>(Quantize(0.5f)), 32);
    CHECK_EQ(static_cast<int>(Quantize(1.0f)), 64);
}

TEST(widget_series_quantize_rounds_halves_away_from_zero)
{
    // Half a step rounds up, as the macOS rounded() does; a little less than half rounds down.
    CHECK_EQ(static_cast<int>(Quantize(0.5f / 64.0f)), 1);
    CHECK_EQ(static_cast<int>(Quantize(1.5f / 64.0f)), 2);
    CHECK_EQ(static_cast<int>(Quantize(0.4f / 64.0f)), 0);
}

TEST(widget_series_quantize_clamps_to_0_and_64)
{
    CHECK_EQ(static_cast<int>(Quantize(-0.5f)), 0);
    CHECK_EQ(static_cast<int>(Quantize(2.0f)), 64);
    CHECK_EQ(static_cast<int>(Quantize(1.0e30f)), 64);
}

TEST(widget_series_quantize_nan_and_infinity_give_zero)
{
    CHECK_EQ(static_cast<int>(Quantize(std::numeric_limits<float>::quiet_NaN())), 0);
    CHECK_EQ(static_cast<int>(Quantize(std::numeric_limits<float>::infinity())), 0);
    CHECK_EQ(static_cast<int>(Quantize(-std::numeric_limits<float>::infinity())), 0);
}

TEST(widget_series_ring_starts_with_leading_zeros)
{
    WidgetSeries series;
    CHECK_EQ(Text(ToInts(series.Samples())), Text(Window({})));
    series.Push(0.5f);
    series.Push(0.25f);
    CHECK_EQ(Text(ToInts(series.Samples())), Text(Window({32, 16})));
}

TEST(widget_series_ring_holds_exactly_30_before_it_drops_any)
{
    WidgetSeries series;
    for (int k = 1; k <= 30; ++k) {
        series.Push(static_cast<float>(k) / 64.0f);
    }
    std::vector<int> expected;
    for (int k = 1; k <= 30; ++k) {
        expected.push_back(k);
    }
    CHECK_EQ(Text(ToInts(series.Samples())), Text(expected));
}

TEST(widget_series_ring_keeps_the_newest_30_in_order_after_more_pushes)
{
    // 40 pushes of k/64 give the levels 1 to 40; the window keeps 11 to 40, oldest first.
    WidgetSeries series;
    for (int k = 1; k <= 40; ++k) {
        series.Push(static_cast<float>(k) / 64.0f);
    }
    std::vector<int> expected;
    for (int k = 11; k <= 40; ++k) {
        expected.push_back(k);
    }
    CHECK_EQ(Text(ToInts(series.Samples())), Text(expected));
}

TEST(widget_series_scaled_level_is_value_over_scale_clamped_to_0_1)
{
    CHECK(ScaledLevel(4096.0f, 8192.0f) == 0.5f);
    CHECK(ScaledLevel(16384.0f, 8192.0f) == 1.0f);
    CHECK(ScaledLevel(-5.0f, 8192.0f) == 0.0f);
    CHECK(ScaledLevel(std::numeric_limits<float>::quiet_NaN(), 8192.0f) == 0.0f);
    CHECK(ScaledLevel(std::numeric_limits<float>::infinity(), 8192.0f) == 0.0f);
    CHECK(ScaledLevel(4096.0f, 0.0f) == 0.0f);
}

TEST(widget_series_scaled_samples_use_one_scale_for_the_window)
{
    WidgetSeries series;
    series.Push(4096.0f);
    series.Push(8192.0f);
    CHECK_EQ(Text(ToInts(series.ScaledSamples(8192.0f))), Text(Window({32, 64})));
    CHECK_EQ(Text(ToInts(series.ScaledSamples(16384.0f))), Text(Window({16, 32})));
}

TEST(widget_series_single_scale_is_the_series_max_with_an_8192_floor)
{
    WidgetSeries quiet;
    CHECK(SingleNetworkScale(quiet) == 8192.0f);
    quiet.Push(100.0f);
    quiet.Push(2000.0f);
    CHECK(SingleNetworkScale(quiet) == 8192.0f);

    WidgetSeries busy;
    busy.Push(4000.0f);
    busy.Push(50000.0f);
    CHECK(SingleNetworkScale(busy) == 50000.0f);
}

TEST(widget_series_fused_scale_is_the_larger_series_max_with_an_8192_floor)
{
    WidgetSeries up;
    WidgetSeries down;
    CHECK(FusedNetworkScale(up, down) == 8192.0f);

    up.Push(100.0f);
    down.Push(300.0f);
    CHECK(FusedNetworkScale(up, down) == 8192.0f);

    up.Push(10000.0f);
    down.Push(9000.0f);
    CHECK(FusedNetworkScale(up, down) == 10000.0f);

    WidgetSeries quietUp;
    WidgetSeries fastDown;
    quietUp.Push(1000.0f);
    fastDown.Push(50000.0f);
    CHECK(FusedNetworkScale(quietUp, fastDown) == 50000.0f);
}

TEST(widget_series_scale_ignores_non_finite_samples)
{
    WidgetSeries series;
    series.Push(std::numeric_limits<float>::quiet_NaN());
    series.Push(std::numeric_limits<float>::infinity());
    series.Push(9000.0f);
    CHECK(series.MaxRaw() == 9000.0f);
    CHECK(SingleNetworkScale(series) == 9000.0f);
}

TEST(widget_series_scale_only_sees_the_30_newest_samples)
{
    // The 1e6 sample is pushed out by 30 later pushes, so it no longer sets the scale.
    WidgetSeries series;
    series.Push(1.0e6f);
    for (int i = 0; i < 30; ++i) {
        series.Push(1000.0f);
    }
    CHECK(series.MaxRaw() == 1000.0f);
    CHECK(SingleNetworkScale(series) == 8192.0f);
}

TEST(widget_series_take_changed_reads_once_per_push_or_clear)
{
    // A push counts only when the window changes (WidgetSeries.h). Until the 30 samples are filled with one value, an equal
    // push still moves a level into view, so the second push below counts too.
    WidgetSeries series;
    CHECK(!series.TakeChanged());
    series.Push(0.5f);
    CHECK(series.TakeChanged());
    series.Push(0.5f);
    CHECK(series.TakeChanged());
    CHECK(!series.TakeChanged());
    series.Clear();
    CHECK(series.TakeChanged());
}

TEST(widget_series_percent_flat_window_pushes_no_change)
{
    WidgetSeries series;
    CHECK(!series.TakeChanged());
    series.Push(0.0f);  // zeros before and after: nothing is drawn differently
    CHECK(!series.TakeChanged());
    for (int i = 0; i < 30; ++i) {
        series.Push(0.5f);
    }
    CHECK(series.TakeChanged());  // the window was not flat until the last push filled it
    series.Push(0.5f);            // equal to every sample: no change
    CHECK(!series.TakeChanged());
}

TEST(widget_series_percent_sub_level_change_pushes_no_change)
{
    WidgetSeries series;
    for (int i = 0; i < 30; ++i) {
        series.Push(0.5f);
    }
    CHECK(series.TakeChanged());
    series.Push(0.501f);  // 0.501 * 64 is 32.06, level 32 as 0.5: the quantized window is flat
    CHECK(!series.TakeChanged());
    series.Push(0.75f);  // level 48: the window changes
    CHECK(series.TakeChanged());
}

TEST(widget_series_raw_scaled_flat_window_pushes_no_change)
{
    WidgetSeries series;
    series.SetRawScaled(true);
    CHECK(!series.TakeChanged());
    for (int i = 0; i < 30; ++i) {
        series.Push(8192.0f);
    }
    CHECK(series.TakeChanged());
    series.Push(8192.0f);  // equal rates in every sample: no change
    CHECK(!series.TakeChanged());
}

TEST(widget_series_raw_scaled_sub_level_change_gives_change)
{
    // 8192 and 8200 bytes per second both quantize to level 64, but the scaled chart draws them differently.
    WidgetSeries series;
    series.SetRawScaled(true);
    for (int i = 0; i < 30; ++i) {
        series.Push(8192.0f);
    }
    CHECK(series.TakeChanged());
    series.Push(8200.0f);
    CHECK(series.TakeChanged());
}

TEST(widget_series_raw_scaled_zero_to_nonzero_gives_change)
{
    WidgetSeries series;
    series.SetRawScaled(true);
    series.Push(0.0f);  // zeros before and after
    CHECK(!series.TakeChanged());
    series.Push(1000.0f);
    CHECK(series.TakeChanged());
}

TEST(widget_series_clear_empties_the_window)
{
    WidgetSeries series;
    series.Push(1.0e6f);
    series.Push(0.5f);
    series.Clear();
    CHECK_EQ(Text(ToInts(series.Samples())), Text(Window({})));
    CHECK(series.MaxRaw() == 0.0f);
    CHECK(SingleNetworkScale(series) == 8192.0f);
}

TEST(widget_series_storage_is_fixed_so_a_push_does_not_allocate)
{
    // The rings are std::array members and the cursor is an index, so the class owns no heap memory.
    CHECK(std::is_trivially_copyable<WidgetSeries>::value);
    CHECK_EQ(static_cast<int>(WidgetSeries::kSampleCount), 30);
}
