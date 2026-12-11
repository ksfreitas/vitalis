// Tests for the stats block of the vt_history_query decoder (Platform/HistoryResult.{h,cpp}: the period min and
// avg, flags bit 0) and for ScaleHistory (Platform/PanelDetailViews.cpp). The responses are built here byte by
// byte, as in history_result_tests.cpp. Layout, little-endian: u32 bars, u32 series, i64 start_wall_ms, u32 step_ms,
// u32 flags; then for each series bars pairs of f32 avg and f32 max; then one f32 period peak per series, one f32
// period min per series and one f32 period avg per series.

#include "TestHarness.h"

#include "Platform/HistoryResult.h"
#include "Platform/PanelDetailViews.h"

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr std::int64_t kStartWallMs = 1800000000000;
constexpr std::uint32_t kStepMs = 60000;
constexpr std::size_t kHeaderBytes = 24;
// Flags bit 0: the period min and avg blocks are present.
constexpr std::uint32_t kFlagStats = 1u;

void AppendU32(std::string& out, std::uint32_t value)
{
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<char>((value >> shift) & 0xFFu));
    }
}

void AppendI64(std::string& out, std::int64_t value)
{
    const auto bits = static_cast<std::uint64_t>(value);
    AppendU32(out, static_cast<std::uint32_t>(bits & 0xFFFFFFFFu));
    AppendU32(out, static_cast<std::uint32_t>(bits >> 32));
}

void AppendF32(std::string& out, float value)
{
    AppendU32(out, std::bit_cast<std::uint32_t>(value));
}

// The 24-byte header with the given flags.
std::string Header(std::uint32_t bars, std::uint32_t series, std::uint32_t flags)
{
    std::string out;
    AppendU32(out, bars);
    AppendU32(out, series);
    AppendI64(out, kStartWallMs);
    AppendU32(out, kStepMs);
    AppendU32(out, flags);
    return out;
}

// A reply with the full new layout and the given flags. Its body holds series * (bars * 2 + 3) floats, so its
// size is 24 + series * (bars * 8 + 12). The values are 0, 1, 2, ... so the bytes differ.
std::string FullReply(std::uint32_t bars, std::uint32_t series, std::uint32_t flags)
{
    std::string out = Header(bars, series, flags);
    const std::uint32_t floats = series * (bars * 2u + 3u);
    for (std::uint32_t i = 0; i < floats; ++i) {
        AppendF32(out, static_cast<float>(i));
    }
    return out;
}

// Records a failed check unless the response decoded to the given number of series with the stats present.
// A false return means the test must stop, so it never indexes past the end of a wrong result.
bool ExpectStats(const std::optional<vitalis::HistoryResult>& result, std::size_t series)
{
    const bool ok = result.has_value() && result->periodMin.size() == series && result->periodAvg.size() == series;
    CHECK(ok);
    return ok;
}

}  // namespace

TEST(history_stats_decodes_period_min_and_avg_per_series)
{
    // Two series of two buckets, each bucket an (avg, max) pair. Series 0: (1,2) (3,4); series 1: (5,6) (7,8).
    // Peaks 4 and 8; minimums 0.5 and 2.5; averages 1.5 and 3.5.
    std::string bytes = Header(2, 2, kFlagStats);
    AppendF32(bytes, 1.0f);
    AppendF32(bytes, 2.0f);
    AppendF32(bytes, 3.0f);
    AppendF32(bytes, 4.0f);
    AppendF32(bytes, 5.0f);
    AppendF32(bytes, 6.0f);
    AppendF32(bytes, 7.0f);
    AppendF32(bytes, 8.0f);
    AppendF32(bytes, 4.0f);
    AppendF32(bytes, 8.0f);
    AppendF32(bytes, 0.5f);
    AppendF32(bytes, 2.5f);
    AppendF32(bytes, 1.5f);
    AppendF32(bytes, 3.5f);

    const auto result = vitalis::DecodeHistoryResult(bytes);
    if (!ExpectStats(result, 2)) {
        return;
    }
    CHECK_EQ(result->flags, kFlagStats);
    CHECK_EQ(result->peaks[1], 8.0f);
    CHECK_EQ(result->periodMin[0], 0.5f);
    CHECK_EQ(result->periodMin[1], 2.5f);
    CHECK_EQ(result->periodAvg[0], 1.5f);
    CHECK_EQ(result->periodAvg[1], 3.5f);
}

TEST(history_stats_keeps_nan_min_and_avg)
{
    // Two series of one bucket. Series 0 has data: bucket (2, 3), peak 3, minimum 1, average 2.5.
    // Series 1 has no data: bucket (NaN, NaN), and a NaN peak, minimum and average.
    std::string bytes = Header(1, 2, kFlagStats);
    AppendF32(bytes, 2.0f);
    AppendF32(bytes, 3.0f);
    AppendF32(bytes, kNaN);
    AppendF32(bytes, kNaN);
    AppendF32(bytes, 3.0f);
    AppendF32(bytes, kNaN);
    AppendF32(bytes, 1.0f);
    AppendF32(bytes, kNaN);
    AppendF32(bytes, 2.5f);
    AppendF32(bytes, kNaN);

    const auto result = vitalis::DecodeHistoryResult(bytes);
    if (!ExpectStats(result, 2)) {
        return;
    }
    CHECK_EQ(result->periodMin[0], 1.0f);
    CHECK(std::isnan(result->periodMin[1]));
    CHECK_EQ(result->periodAvg[0], 2.5f);
    CHECK(std::isnan(result->periodAvg[1]));
}

TEST(history_stats_rejects_a_reply_without_the_stats_flag)
{
    // The size is the full new size in every case, so only the flags decide. Flags 1 is the control.
    CHECK(vitalis::DecodeHistoryResult(FullReply(2, 1, kFlagStats)).has_value());
    CHECK(!vitalis::DecodeHistoryResult(FullReply(2, 1, 0)).has_value());
    CHECK(!vitalis::DecodeHistoryResult(FullReply(2, 1, 2)).has_value());
}

TEST(history_stats_rejects_the_old_layout)
{
    // The old reply has no min and avg blocks: 24 + series * (bars * 8 + 4) bytes. Its flags bit is set,
    // so only the size can reject it.
    const std::uint32_t bars = 2;
    const std::uint32_t series = 2;
    std::string legacy = Header(bars, series, kFlagStats);
    const std::uint32_t floats = series * (bars * 2u + 1u);
    for (std::uint32_t i = 0; i < floats; ++i) {
        AppendF32(legacy, 1.0f);
    }
    CHECK_EQ(legacy.size(), kHeaderBytes + series * (bars * 8u + 4u));
    CHECK(!vitalis::DecodeHistoryResult(legacy).has_value());
}

TEST(history_stats_accepts_the_exact_size_only)
{
    // 24 + series * (bars * 8 + 12) bytes is accepted; one byte more or one byte less is rejected.
    const std::uint32_t bars = 3;
    const std::uint32_t series = 2;
    const std::string exact = FullReply(bars, series, kFlagStats);
    CHECK_EQ(exact.size(), kHeaderBytes + series * (bars * 8u + 12u));
    ExpectStats(vitalis::DecodeHistoryResult(exact), series);
    CHECK(!vitalis::DecodeHistoryResult(exact + '\0').has_value());
    CHECK(!vitalis::DecodeHistoryResult(exact.substr(0, exact.size() - 1)).has_value());
}

TEST(history_stats_scale_multiplies_min_and_avg)
{
    vitalis::HistoryResult history;
    history.bars = 1;
    history.series = 2;
    history.peaks = {4096.0f, kNaN};
    history.periodMin = {2048.0f, kNaN};
    history.periodAvg = {1024.0f, kNaN};

    vitalis::ScaleHistory(history, 1.0f / 1024.0f);
    CHECK(std::fabs(history.periodMin[0] - 2.0f) < 1e-4f);
    CHECK(std::fabs(history.periodAvg[0] - 1.0f) < 1e-4f);
    CHECK(std::isnan(history.periodMin[1]));
    CHECK(std::isnan(history.periodAvg[1]));
    CHECK(std::fabs(history.peaks[0] - 4.0f) < 1e-4f);
}

TEST(history_stats_scale_keeps_empty_stats_empty)
{
    // A hand-built result without stats: the stats stay empty and the peaks are still scaled.
    vitalis::HistoryResult history;
    history.peaks = {4096.0f};

    vitalis::ScaleHistory(history, 1.0f / 1024.0f);
    CHECK(history.periodMin.empty());
    CHECK(history.periodAvg.empty());
    CHECK(std::fabs(history.peaks[0] - 4.0f) < 1e-4f);
}
