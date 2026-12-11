#include "HistoryResult.h"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace vitalis {
namespace {

// Fixed header: u32 bars, u32 series, i64 start_wall_ms, u32 step_ms, u32 flags.
constexpr std::size_t kHeaderBytes = 24;
// One bucket: f32 avg and f32 max.
constexpr std::uint64_t kBucketBytes = 8;
// The tail of one series: f32 period peak, f32 period min and f32 period avg.
constexpr std::uint64_t kPeakBytes = 12;
// Flags bit 0: the period min and avg blocks are present.
constexpr std::uint32_t kFlagStats = 1u;

// Reads a little-endian u32 at offset. The caller has checked that four bytes are present.
std::uint32_t ReadU32(std::string_view bytes, std::size_t offset)
{
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        const auto byte = static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[offset + i]));
        value |= byte << (8 * i);
    }
    return value;
}

// Reads a little-endian i64 at offset. The caller has checked that eight bytes are present.
std::int64_t ReadI64(std::string_view bytes, std::size_t offset)
{
    const auto low = static_cast<std::uint64_t>(ReadU32(bytes, offset));
    const auto high = static_cast<std::uint64_t>(ReadU32(bytes, offset + 4));
    return static_cast<std::int64_t>(low | (high << 32));
}

// Reads a little-endian f32 at offset. The caller has checked that four bytes are present.
float ReadF32(std::string_view bytes, std::size_t offset)
{
    return std::bit_cast<float>(ReadU32(bytes, offset));
}

}  // namespace

std::optional<HistoryResult> DecodeHistoryResult(std::string_view bytes)
{
    if (bytes.size() < kHeaderBytes) {
        return std::nullopt;
    }
    const std::uint32_t bars = ReadU32(bytes, 0);
    const std::uint32_t series = ReadU32(bytes, 4);
    const std::uint32_t flags = ReadU32(bytes, 20);
    // Only replies that carry the stats (period min and avg) are read.
    if ((flags & kFlagStats) == 0) {
        return std::nullopt;
    }

    // Expected size: the header, then series * bars buckets, then the tail of each series (peak, min, avg). The
    // size of one series fits in 64 bits because bars is 32-bit. The product with the series count is tested by
    // division first, so it cannot overflow. Any mismatch is rejected here, before anything is allocated.
    const auto body = static_cast<std::uint64_t>(bytes.size() - kHeaderBytes);
    const std::uint64_t perSeries = static_cast<std::uint64_t>(bars) * kBucketBytes + kPeakBytes;
    if (series != 0 && perSeries > body / series) {
        return std::nullopt;
    }
    if (static_cast<std::uint64_t>(series) * perSeries != body) {
        return std::nullopt;
    }

    HistoryResult result;
    result.bars = bars;
    result.series = series;
    result.startWallMs = ReadI64(bytes, 8);
    result.stepMs = ReadU32(bytes, 16);
    result.flags = flags;

    const auto seriesCount = static_cast<std::size_t>(series);
    const auto barCount = static_cast<std::size_t>(bars);
    result.samples.resize(seriesCount);
    std::size_t offset = kHeaderBytes;
    for (std::vector<ChartSample>& row : result.samples) {
        row.resize(barCount);
        for (ChartSample& sample : row) {
            sample.avg = ReadF32(bytes, offset);
            sample.max = ReadF32(bytes, offset + 4);
            offset += 8;
        }
    }
    result.peaks.resize(seriesCount);
    for (float& peak : result.peaks) {
        peak = ReadF32(bytes, offset);
        offset += 4;
    }
    result.periodMin.resize(seriesCount);
    for (float& minimum : result.periodMin) {
        minimum = ReadF32(bytes, offset);
        offset += 4;
    }
    result.periodAvg.resize(seriesCount);
    for (float& average : result.periodAvg) {
        average = ReadF32(bytes, offset);
        offset += 4;
    }
    return result;
}

}  // namespace vitalis
