#pragma once
// Decodes the vt_history_query response. The layout is in crates\vitalis-core\src\history\query.rs.
//
// Pure: no window and no core handle, so tests.exe can check it. The decoder reads a byte buffer
// that the caller already holds and returns plain values.

#include "ChartGeometry.h"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace vitalis {

// One decoded history response. Series and buckets keep the request order; bucket 0 is the oldest.
struct HistoryResult {
    std::uint32_t bars = 0;                         // buckets per series
    std::uint32_t series = 0;                       // series in request order
    std::int64_t startWallMs = 0;                   // wall time of bucket 0, Unix milliseconds
    std::uint32_t stepMs = 0;                       // time covered by one bucket
    std::vector<std::vector<ChartSample>> samples;  // [series][bucket]; a NaN average is a gap
    std::vector<float> peaks;                       // [series] period peak; NaN when the series has no data
    std::uint32_t flags = 0;                        // reply flags; bit 0 = stats present
    std::vector<float> periodMin;                   // [series] period minimum; NaN without data; empty on hand-built results
    std::vector<float> periodAvg;                   // [series] period average; NaN without data; empty on hand-built results
};

// Decodes the response bytes. Layout, little-endian: u32 bars, u32 series, i64 start_wall_ms, u32 step_ms,
// u32 flags; then for each series bars pairs of f32 avg and f32 max; then one f32 period peak per series, one
// f32 period min per series and one f32 period avg per series. Flags bit 0 means the stats are present; a reply
// without it is rejected. Returns nullopt unless the size is exactly 24 + series * (bars * 8 + 12) bytes (a
// truncated or padded buffer is rejected). Check the size before any allocation. Never throws.
std::optional<HistoryResult> DecodeHistoryResult(std::string_view bytes);

}  // namespace vitalis
