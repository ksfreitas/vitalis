#pragma once
// Source of the mirrored disk chart of the taskbar widget (contracts.md, "Disk mirrored data"; architecture
// Decision 13). The frame carries no read and write split, so this source asks the core history for the two disk
// series once per 2 s bucket and keeps 30 bars for each series.
//
// Pure: no window, no clock and no core handle. The caller passes the time in milliseconds and the history seam.
// tests.exe uses a fake; the host passes an adapter over CoreBridge::HistoryQuery.

#include "HistoryResult.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace vitalis {

// The history query seam. seriesCsv is a comma-separated list of series keys, rangeS the span in seconds and bars the
// number of buckets, oldest first. The result holds the series in request order, or nothing when the query fails.
class IHistoryQuery {
public:
    virtual ~IHistoryQuery() = default;
    virtual std::optional<HistoryResult> Query(const std::string& seriesCsv, std::uint32_t rangeS,
                                               std::uint32_t bars) = 0;
};

class DiskMirrorSource {
public:
    static constexpr std::size_t kBarCount = 30;                   // bars per series, oldest first
    static constexpr std::uint32_t kRangeS = 60;                   // span of one query, in seconds
    static constexpr std::int64_t kBucketMs = 2000;                // one query per bucket of this length
    static constexpr float kScaleFloor = 1048576.0f;               // 1 MiB/s, the floor of the common scale

    // diskId is the core disk id, the <id> of the series keys disk.<id>.read and disk.<id>.write; the class does not
    // interpret it. The query seam must outlive the source.
    DiskMirrorSource(IHistoryQuery& query, std::string diskId);

    // Runs one query when the 2 s bucket of nowMs differs from the bucket of the last query, and returns true then.
    // Inside the same bucket it queries nothing and returns false. A failed query still counts for its bucket, so
    // there is no retry until the next one. Buckets use floor division, so times before 1970 are handled.
    bool Update(std::int64_t nowMs);

    // Bars in 0..1, oldest first: the bucket average divided by Scale(), limited to 0..1; a NaN or infinite value
    // gives 0. Both arrays are all zero while Count() is 0.
    const std::array<float, kBarCount>& ReadBars() const { return readBars_; }
    const std::array<float, kBarCount>& WriteBars() const { return writeBars_; }

    // Valid buckets: kBarCount after a good response; 0 before the first query and after a failed or malformed one.
    std::size_t Count() const { return count_; }

    // max(largest finite bucket average of both series, 1 MiB/s) of the last good response; 1 MiB/s when there is none.
    float Scale() const { return scale_; }

private:
    IHistoryQuery* query_;
    std::string seriesCsv_;                                  // built once: "disk.<id>.read,disk.<id>.write"
    std::int64_t bucket_ = 0;                                // bucket of the last query
    bool queried_ = false;                                   // false until the first query
    std::size_t count_ = 0;
    float scale_ = kScaleFloor;
    std::array<float, kBarCount> readBars_{};
    std::array<float, kBarCount> writeBars_{};

    void Apply(const std::optional<HistoryResult>& result);
};

}  // namespace vitalis
