// Tests for the mirrored disk chart source (Platform/DiskMirrorSource.{h,cpp}; contracts.md, "Disk mirrored data";
// architecture Decision 13). A fake history stands in for the core: it records each query and returns the response the
// test has set, so the rules are checked without a core handle or a clock.

#include "TestHarness.h"

#include "Platform/DiskMirrorSource.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInfinity = std::numeric_limits<float>::infinity();
constexpr float kMiB = 1048576.0f;
constexpr std::int64_t kStartWallMs = 1800000000000;
constexpr std::size_t kBars = 30;

// The history seam as a fake: each call is recorded, and the call returns the response set by the test, or nothing
// while fail is true.
class FakeHistory final : public vitalis::IHistoryQuery {
public:
    std::optional<vitalis::HistoryResult> Query(const std::string& seriesCsv, std::uint32_t rangeS,
                                                std::uint32_t bars) override
    {
        ++calls;
        lastSeriesCsv = seriesCsv;
        lastRangeS = rangeS;
        lastBars = bars;
        if (fail) {
            return std::nullopt;
        }
        return response;
    }

    int calls = 0;
    std::string lastSeriesCsv;
    std::uint32_t lastRangeS = 0;
    std::uint32_t lastBars = 0;
    bool fail = false;
    vitalis::HistoryResult response;
};

// kBars buckets of zero: a quiet disk.
std::vector<float> Quiet()
{
    return std::vector<float>(kBars, 0.0f);
}

// The chart samples of one series, with avg and max set to the same value.
std::vector<vitalis::ChartSample> ToSamples(const std::vector<float>& avgs)
{
    std::vector<vitalis::ChartSample> samples;
    samples.reserve(avgs.size());
    for (const float avg : avgs) {
        vitalis::ChartSample sample;
        sample.avg = avg;
        sample.max = avg;
        samples.push_back(sample);
    }
    return samples;
}

// A two-series response in request order: read first, then write. The bucket count is the length of the vectors.
vitalis::HistoryResult DiskResponse(const std::vector<float>& read, const std::vector<float>& write)
{
    vitalis::HistoryResult result;
    result.bars = static_cast<std::uint32_t>(read.size());
    result.series = 2;
    result.startWallMs = kStartWallMs;
    result.stepMs = 2000;
    result.samples.push_back(ToSamples(read));
    result.samples.push_back(ToSamples(write));
    result.peaks = {0.0f, 0.0f};
    return result;
}

}  // namespace

TEST(disk_mirror_starts_empty_before_the_first_update)
{
    FakeHistory fake;
    vitalis::DiskMirrorSource source(fake, "vol-c");
    CHECK_EQ(fake.calls, 0);
    CHECK_EQ(source.Count(), std::size_t{0});
    CHECK_EQ(source.Scale(), kMiB);
    CHECK_EQ(source.ReadBars()[0], 0.0f);
    CHECK_EQ(source.WriteBars()[kBars - 1], 0.0f);
}

TEST(disk_mirror_queries_once_per_two_second_bucket)
{
    FakeHistory fake;
    fake.response = DiskResponse(Quiet(), Quiet());
    vitalis::DiskMirrorSource source(fake, "vol-c");
    CHECK(source.Update(0));
    CHECK(!source.Update(1));
    CHECK(!source.Update(1999));
    CHECK_EQ(fake.calls, 1);
    CHECK(source.Update(2000));
    CHECK(!source.Update(3999));
    CHECK_EQ(fake.calls, 2);
    CHECK(source.Update(4000));
    CHECK_EQ(fake.calls, 3);
}

TEST(disk_mirror_asks_for_both_disk_series_in_one_query)
{
    FakeHistory fake;
    fake.response = DiskResponse(Quiet(), Quiet());
    vitalis::DiskMirrorSource source(fake, "vol-c");
    CHECK(source.Update(0));
    CHECK_EQ(fake.lastSeriesCsv, std::string("disk.vol-c.read,disk.vol-c.write"));
    CHECK_EQ(fake.lastRangeS, std::uint32_t{60});
    CHECK_EQ(fake.lastBars, std::uint32_t{30});
}

TEST(disk_mirror_buckets_floor_before_1970)
{
    // -1 ms and -2000 ms share the bucket -1; the bucket of 0 is the next one.
    FakeHistory fake;
    fake.response = DiskResponse(Quiet(), Quiet());
    vitalis::DiskMirrorSource source(fake, "vol-c");
    CHECK(source.Update(-1));
    CHECK(!source.Update(-2000));
    CHECK_EQ(fake.calls, 1);
    CHECK(source.Update(0));
    CHECK_EQ(fake.calls, 2);
}

TEST(disk_mirror_scale_has_a_one_mib_floor)
{
    FakeHistory fake;
    std::vector<float> read = Quiet();
    read[4] = 1000.0f;
    std::vector<float> write = Quiet();
    write[9] = 512.0f;
    fake.response = DiskResponse(read, write);
    vitalis::DiskMirrorSource source(fake, "vol-c");
    CHECK(source.Update(0));
    CHECK_EQ(source.Scale(), kMiB);
    CHECK(source.ReadBars()[4] > 0.0f && source.ReadBars()[4] < 0.01f);
}

TEST(disk_mirror_scale_is_the_largest_finite_value_of_both_series)
{
    FakeHistory fake;
    std::vector<float> read = Quiet();
    read[10] = 4.0f * kMiB;
    std::vector<float> write = Quiet();
    write[20] = 2.0f * kMiB;
    fake.response = DiskResponse(read, write);
    vitalis::DiskMirrorSource source(fake, "vol-c");
    CHECK(source.Update(0));
    CHECK_EQ(source.Scale(), 4.0f * kMiB);

    // The write series sets the scale in the next bucket.
    std::vector<float> nextRead = Quiet();
    nextRead[3] = 1.0f * kMiB;
    std::vector<float> nextWrite = Quiet();
    nextWrite[3] = 6.0f * kMiB;
    fake.response = DiskResponse(nextRead, nextWrite);
    CHECK(source.Update(2000));
    CHECK_EQ(source.Scale(), 6.0f * kMiB);
}

// The scale and the bars use the bucket average, not the bucket maximum: the max of 8 MiB is ignored, so the scale is the
// average of 2 MiB and the bar of that bucket is full.
TEST(disk_mirror_scale_and_bars_use_the_average_not_the_max)
{
    FakeHistory fake;
    std::vector<float> read = Quiet();
    read[3] = 2.0f * kMiB;
    fake.response = DiskResponse(read, Quiet());
    fake.response.samples[0][3].max = 8.0f * kMiB;
    vitalis::DiskMirrorSource source(fake, "vol-c");
    CHECK(source.Update(0));
    CHECK_EQ(source.Scale(), 2.0f * kMiB);
    CHECK_EQ(source.ReadBars()[3], 1.0f);
}

// A bucket of exactly 1 MiB/s is not above the floor, so the scale stays 1 MiB/s and the bar is full.
TEST(disk_mirror_value_of_exactly_one_mib_keeps_the_scale_at_one_mib)
{
    FakeHistory fake;
    std::vector<float> read = Quiet();
    read[2] = kMiB;
    fake.response = DiskResponse(read, Quiet());
    vitalis::DiskMirrorSource source(fake, "vol-c");
    CHECK(source.Update(0));
    CHECK_EQ(source.Scale(), kMiB);
    CHECK_EQ(source.ReadBars()[2], 1.0f);
}

TEST(disk_mirror_bars_are_the_share_of_scale_oldest_first)
{
    FakeHistory fake;
    std::vector<float> read = Quiet();
    read[0] = 0.5f * kMiB;
    read[kBars - 1] = 2.0f * kMiB;
    std::vector<float> write = Quiet();
    write[7] = 1.0f * kMiB;
    fake.response = DiskResponse(read, write);
    vitalis::DiskMirrorSource source(fake, "vol-c");
    CHECK(source.Update(0));
    CHECK_EQ(source.Count(), kBars);
    CHECK_EQ(source.Scale(), 2.0f * kMiB);
    CHECK_EQ(source.ReadBars()[kBars - 1], 1.0f);
    CHECK_EQ(source.ReadBars()[0], 0.25f);
    CHECK_EQ(source.WriteBars()[7], 0.5f);
    CHECK_EQ(source.WriteBars()[0], 0.0f);
}

TEST(disk_mirror_clamps_negative_values_to_zero)
{
    FakeHistory fake;
    std::vector<float> read = Quiet();
    read[5] = -3.0f * kMiB;
    read[6] = 2.0f * kMiB;
    fake.response = DiskResponse(read, Quiet());
    vitalis::DiskMirrorSource source(fake, "vol-c");
    CHECK(source.Update(0));
    CHECK_EQ(source.Scale(), 2.0f * kMiB);
    CHECK_EQ(source.ReadBars()[5], 0.0f);
    CHECK_EQ(source.ReadBars()[6], 1.0f);
}

TEST(disk_mirror_nan_and_infinity_become_zero)
{
    FakeHistory fake;
    std::vector<float> read = Quiet();
    read[0] = 2.0f * kMiB;
    read[1] = kNaN;
    read[2] = kInfinity;
    read[3] = -kInfinity;
    std::vector<float> write = Quiet();
    write[4] = kNaN;
    fake.response = DiskResponse(read, write);
    vitalis::DiskMirrorSource source(fake, "vol-c");
    CHECK(source.Update(0));
    // Non-finite values neither set the scale nor draw a bar.
    CHECK_EQ(source.Scale(), 2.0f * kMiB);
    CHECK_EQ(source.ReadBars()[0], 1.0f);
    CHECK_EQ(source.ReadBars()[1], 0.0f);
    CHECK_EQ(source.ReadBars()[2], 0.0f);
    CHECK_EQ(source.ReadBars()[3], 0.0f);
    CHECK_EQ(source.WriteBars()[4], 0.0f);
}

TEST(disk_mirror_error_gives_no_data)
{
    FakeHistory fake;
    fake.fail = true;
    vitalis::DiskMirrorSource source(fake, "vol-c");
    CHECK(source.Update(0));
    CHECK_EQ(fake.calls, 1);
    CHECK_EQ(source.Count(), std::size_t{0});
    CHECK_EQ(source.Scale(), kMiB);
    CHECK_EQ(source.ReadBars()[kBars - 1], 0.0f);
    CHECK_EQ(source.WriteBars()[0], 0.0f);
}

TEST(disk_mirror_error_clears_the_last_good_bars)
{
    FakeHistory fake;
    std::vector<float> read = Quiet();
    read[kBars - 1] = 2.0f * kMiB;
    fake.response = DiskResponse(read, Quiet());
    vitalis::DiskMirrorSource source(fake, "vol-c");
    CHECK(source.Update(0));
    CHECK_EQ(source.ReadBars()[kBars - 1], 1.0f);

    fake.fail = true;
    CHECK(source.Update(2000));
    CHECK_EQ(source.Count(), std::size_t{0});
    CHECK_EQ(source.ReadBars()[kBars - 1], 0.0f);
    CHECK_EQ(source.Scale(), kMiB);
}

TEST(disk_mirror_failed_query_is_not_retried_in_its_bucket)
{
    FakeHistory fake;
    fake.fail = true;
    vitalis::DiskMirrorSource source(fake, "vol-c");
    CHECK(source.Update(0));
    CHECK(!source.Update(1999));
    CHECK_EQ(fake.calls, 1);

    fake.fail = false;
    fake.response = DiskResponse(Quiet(), Quiet());
    CHECK(source.Update(2000));
    CHECK_EQ(fake.calls, 2);
    CHECK_EQ(source.Count(), kBars);
}

TEST(disk_mirror_rejects_a_response_of_the_wrong_shape)
{
    FakeHistory fake;
    vitalis::DiskMirrorSource source(fake, "vol-c");

    // One series instead of two.
    vitalis::HistoryResult oneSeries = DiskResponse(Quiet(), Quiet());
    oneSeries.samples.pop_back();
    oneSeries.series = 1;
    fake.response = oneSeries;
    CHECK(source.Update(0));
    CHECK_EQ(source.Count(), std::size_t{0});

    // Two series of 29 buckets instead of 30.
    const std::vector<float> shortRow(kBars - 1, 0.0f);
    fake.response = DiskResponse(shortRow, shortRow);
    CHECK(source.Update(2000));
    CHECK_EQ(source.Count(), std::size_t{0});

    // A good response in the next bucket is accepted again.
    std::vector<float> read = Quiet();
    read[kBars - 1] = kMiB;
    fake.response = DiskResponse(read, Quiet());
    CHECK(source.Update(4000));
    CHECK_EQ(source.Count(), kBars);
}
