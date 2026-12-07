// Tests for the vt_history_query decoder (Platform/HistoryResult.{h,cpp}; contracts.md, "vt_history_query").
//
// The responses are built here byte by byte, so the tests check the layout itself and not the decoder's
// own helpers. Layout, little-endian: u32 bars, u32 series, i64 start_wall_ms, u32 step_ms, u32 reserved;
// then for each series bars pairs of f32 avg and f32 max; then one f32 peak per series.

#include "TestHarness.h"

#include "Platform/HistoryResult.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr std::int64_t kStartWallMs = 1800000000000;
constexpr std::uint32_t kStepMs = 60000;
constexpr std::size_t kHeaderBytes = 24;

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

// The 24-byte header. The reserved word is zero.
std::string Header(std::uint32_t bars, std::uint32_t series, std::int64_t startWallMs, std::uint32_t stepMs)
{
    std::string out;
    AppendU32(out, bars);
    AppendU32(out, series);
    AppendI64(out, startWallMs);
    AppendU32(out, stepMs);
    AppendU32(out, 0);
    return out;
}

// Records a failed check unless the response decoded to the given shape. A false return means the test
// must stop, so it never indexes past the end of a wrong result.
bool ExpectShape(const std::optional<vitalis::HistoryResult>& result, std::size_t series, std::size_t bars)
{
    const bool ok = result.has_value() && result->samples.size() == series && result->peaks.size() == series &&
                    std::all_of(result->samples.begin(), result->samples.end(),
                                [bars](const std::vector<vitalis::ChartSample>& row) { return row.size() == bars; });
    CHECK(ok);
    return ok;
}

// Two series of three buckets in request order. Series 0: (1,2) (3,4) (5,6). Series 1: a gap, then
// (7,8) (9,10). Peaks: 6 and 10.
std::string SampleResponse()
{
    std::string out = Header(3, 2, kStartWallMs, kStepMs);
    AppendF32(out, 1.0f);
    AppendF32(out, 2.0f);
    AppendF32(out, 3.0f);
    AppendF32(out, 4.0f);
    AppendF32(out, 5.0f);
    AppendF32(out, 6.0f);
    AppendF32(out, kNaN);
    AppendF32(out, kNaN);
    AppendF32(out, 7.0f);
    AppendF32(out, 8.0f);
    AppendF32(out, 9.0f);
    AppendF32(out, 10.0f);
    AppendF32(out, 6.0f);
    AppendF32(out, 10.0f);
    return out;
}

}  // namespace

TEST(history_decode_reads_header_fields)
{
    const auto result = vitalis::DecodeHistoryResult(SampleResponse());
    if (!ExpectShape(result, 2, 3)) {
        return;
    }
    const vitalis::HistoryResult& decoded = *result;
    CHECK_EQ(decoded.bars, 3u);
    CHECK_EQ(decoded.series, 2u);
    CHECK_EQ(decoded.startWallMs, kStartWallMs);
    CHECK_EQ(decoded.stepMs, kStepMs);
    CHECK_EQ(decoded.samples[0][2].avg, 5.0f);
    CHECK_EQ(decoded.samples[1][1].max, 8.0f);
    CHECK_EQ(decoded.peaks[0], 6.0f);
    CHECK_EQ(decoded.peaks[1], 10.0f);
}

TEST(history_decode_keeps_nan_gaps)
{
    const auto result = vitalis::DecodeHistoryResult(SampleResponse());
    if (!ExpectShape(result, 2, 3)) {
        return;
    }
    CHECK(std::isnan(result->samples[1][0].avg));
    CHECK(std::isnan(result->samples[1][0].max));
    CHECK_EQ(result->samples[0][0].avg, 1.0f);
}

TEST(history_decode_keeps_nan_peak)
{
    // One series of two gap buckets: it has no data, so its peak is NaN.
    std::string bytes = Header(2, 1, kStartWallMs, kStepMs);
    for (int i = 0; i < 5; ++i) {
        AppendF32(bytes, kNaN);
    }
    const auto result = vitalis::DecodeHistoryResult(bytes);
    if (!ExpectShape(result, 1, 2)) {
        return;
    }
    CHECK(std::isnan(result->peaks[0]));
}

TEST(history_decode_empty_response)
{
    const auto result = vitalis::DecodeHistoryResult(Header(0, 0, kStartWallMs, kStepMs));
    if (!ExpectShape(result, 0, 0)) {
        return;
    }
    CHECK_EQ(result->bars, 0u);
    CHECK_EQ(result->series, 0u);
    CHECK(result->samples.empty());
    CHECK(result->peaks.empty());
}

TEST(history_decode_rejects_truncated)
{
    const std::string full = SampleResponse();
    CHECK(!vitalis::DecodeHistoryResult(full.substr(0, full.size() - 1)).has_value());
    CHECK(!vitalis::DecodeHistoryResult(full.substr(0, 23)).has_value());
    CHECK(!vitalis::DecodeHistoryResult(std::string_view{}).has_value());
}

TEST(history_decode_rejects_padded)
{
    std::string padded = SampleResponse();
    padded.push_back('\0');
    CHECK(!vitalis::DecodeHistoryResult(padded).has_value());
}

TEST(history_decode_rejects_an_oversize_header_without_allocating)
{
    // Counts that could never fit in the body are rejected before anything is sized from them.
    const auto huge = vitalis::DecodeHistoryResult(Header(0xFFFFFFFFu, 0xFFFFFFFFu, kStartWallMs, kStepMs));
    CHECK(!huge.has_value());
    const auto one = vitalis::DecodeHistoryResult(Header(0xFFFFFFFFu, 1, kStartWallMs, kStepMs));
    CHECK(!one.has_value());
}

TEST(history_decode_is_little_endian)
{
    // Hand-written header: bars = 1 (bytes 01 00 00 00), series = 0, the rest zero. A big-endian
    // reading would give 16777216 bars.
    std::string bytes = {'\x01', '\0', '\0', '\0'};
    bytes.resize(kHeaderBytes, '\0');
    const auto result = vitalis::DecodeHistoryResult(bytes);
    CHECK(result.has_value());
    if (!result.has_value()) {
        return;
    }
    CHECK_EQ(result->bars, 1u);
    CHECK_EQ(result->series, 0u);
    CHECK(result->samples.empty());
}
