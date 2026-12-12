#include "DiskMirrorSource.h"

#include "ChartGeometry.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace vitalis {
namespace {

// Series of a disk response, in request order: read first, then write.
constexpr std::size_t kSeriesCount = 2;

// The index of the bucket that holds nowMs. Floor division, so a time before 1970 falls in the bucket below zero.
std::int64_t BucketOf(std::int64_t nowMs)
{
    const std::int64_t bucket = nowMs / DiskMirrorSource::kBucketMs;
    return nowMs % DiskMirrorSource::kBucketMs < 0 ? bucket - 1 : bucket;
}

// True when the response holds exactly two series, each of kBarCount buckets. Checked before any bar is read.
bool HasDiskShape(const HistoryResult& history)
{
    if (history.series != kSeriesCount || history.bars != DiskMirrorSource::kBarCount ||
        history.samples.size() != kSeriesCount) {
        return false;
    }
    return std::all_of(history.samples.begin(), history.samples.end(), [](const std::vector<ChartSample>& row) {
        return row.size() == DiskMirrorSource::kBarCount;
    });
}

// A value as a share of the scale, limited to 0..1. A NaN or infinite value gives 0.
float Normalize(float value, float scale)
{
    if (!std::isfinite(value)) {
        return 0.0f;
    }
    return std::clamp(value / scale, 0.0f, 1.0f);
}

}  // namespace

DiskMirrorSource::DiskMirrorSource(IHistoryQuery& query, std::string diskId)
    : query_(&query),
      seriesCsv_(std::string("disk.") + diskId + ".read,disk." + diskId + ".write")
{
}

bool DiskMirrorSource::Update(std::int64_t nowMs)
{
    const std::int64_t bucket = BucketOf(nowMs);
    if (queried_ && bucket == bucket_) {
        return false;
    }
    // The bucket is recorded before the query, so a failed query is not repeated inside the same bucket.
    queried_ = true;
    bucket_ = bucket;
    const std::optional<HistoryResult> result =
        query_->Query(seriesCsv_, kRangeS, static_cast<std::uint32_t>(kBarCount));
    Apply(result);
    return true;
}

void DiskMirrorSource::Apply(const std::optional<HistoryResult>& result)
{
    // A failed query, or a response that is not two series of kBarCount buckets, gives no data.
    if (!result.has_value() || !HasDiskShape(*result)) {
        count_ = 0;
        scale_ = kScaleFloor;
        readBars_.fill(0.0f);
        writeBars_.fill(0.0f);
        return;
    }
    const HistoryResult& history = *result;

    // Scale: the largest finite bucket average of both series, with the 1 MiB/s floor. Bars use the same averages.
    float scale = kScaleFloor;
    for (const std::vector<ChartSample>& row : history.samples) {
        for (const ChartSample& sample : row) {
            if (std::isfinite(sample.avg) && sample.avg > scale) {
                scale = sample.avg;
            }
        }
    }
    for (std::size_t i = 0; i < kBarCount; ++i) {
        readBars_[i] = Normalize(history.samples[0][i].avg, scale);
        writeBars_[i] = Normalize(history.samples[1][i].avg, scale);
    }
    scale_ = scale;
    count_ = kBarCount;
}

}  // namespace vitalis
