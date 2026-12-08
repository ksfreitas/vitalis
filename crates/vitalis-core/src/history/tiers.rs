//! Resolution tiers that aggregate samples into 10 s, 1 min and 10 min buckets.
//!
//! Each series owns one [`Aggregator`]. Every tier keeps one open bucket, the one that
//! holds the newest accepted sample, and adds each sample to it directly. Coarser tiers
//! therefore take the samples rather than the completed finer buckets. The result is the
//! same as rolling the finer buckets up: the average of their averages weighted by sample
//! count, and the maximum of their maxima.
//!
//! Rules:
//! - a bucket is returned only when time moves on to a later bucket of its tier; an open
//!   bucket is returned by [`Aggregator::flush_partial`] as a snapshot, without closing it,
//!   so the completed bucket written later replaces the snapshot;
//! - a sample earlier than the open 10 s bucket is ignored, because the wall clock went
//!   backward, and so is a sample that is not finite or has a negative time. Ignored
//!   samples change no state, so nothing is corrupted. A step back of more than ten
//!   minutes is handled by the store, which starts the series again (see `store.rs`);
//! - a bucket skipped by a forward jump is not written. It reads as a gap, never as zero;
//! - [`Aggregator::mark_gap`] records a pause. The next accepted sample writes NaN gap
//!   buckets for the paused slots of each tier, at most one ring of each tier, so a long
//!   pause costs bounded work. Nothing is interpolated;
//! - state per series is three open buckets, a few dozen bytes each.

use super::file::{TIER_SLOTS, TIER_STEPS_S};

/// Number of tiers, the same as in the history file.
pub const TIER_COUNT: usize = 3;

/// One bucket of one tier, as written to the history file. A NaN `avg` is a gap.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Bucket {
    /// Index into [`TIER_STEPS_S`].
    pub tier: usize,
    /// Start of the bucket, in Unix seconds, a multiple of the tier step.
    pub start_s: u64,
    /// Average of the samples, or NaN for a gap.
    pub avg: f32,
    /// Maximum of the samples, or NaN for a gap.
    pub max: f32,
}

/// Aggregation state of one series.
#[derive(Debug, Clone, Default, PartialEq)]
pub struct Aggregator {
    open: [Option<Open>; TIER_COUNT],
    /// Wall time of the pause recorded by [`Aggregator::mark_gap`], until the next sample.
    paused_at_s: Option<u64>,
}

/// Running sums of the open bucket of one tier.
#[derive(Debug, Clone, Copy, PartialEq)]
struct Open {
    start_s: u64,
    count: u64,
    sum: f64,
    max: f32,
}

impl Aggregator {
    /// Creates an aggregator with no open buckets.
    pub fn new() -> Self {
        Self::default()
    }

    /// Adds one sample at `wall_s` (Unix seconds). Every bucket that time moves past is
    /// appended to `out`, and any gap buckets for a pause are appended when the sample
    /// resumes sampling.
    pub fn record(&mut self, wall_s: i64, value: f32, out: &mut Vec<Bucket>) {
        // Not a sample: a NaN or infinite value would poison the sums, and a negative
        // time is before the epoch.
        if !value.is_finite() {
            return;
        }
        let Ok(wall) = u64::try_from(wall_s) else {
            return;
        };
        // The wall clock went backward before the open 10 s bucket: drop the sample.
        // The coarser tiers see the same windows, so nothing else is touched.
        if let Some(open) = self.open[0] {
            if window_start(wall, 0) < open.start_s {
                return;
            }
        }
        let paused_at = self.paused_at_s.take();
        for (tier, slot) in self.open.iter_mut().enumerate() {
            let start_s = window_start(wall, tier);
            let next = match *slot {
                Some(mut open) if open.start_s == start_s => {
                    open.add(value);
                    open
                }
                Some(done) => {
                    out.push(done.bucket(tier));
                    if let Some(paused) = paused_at {
                        push_gaps(out, tier, done.start_s, paused, start_s);
                    }
                    Open::new(start_s, value)
                }
                None => Open::new(start_s, value),
            };
            *slot = Some(next);
        }
    }

    /// Records that sampling paused at `wall_s`. No bucket is written now.
    pub fn mark_gap(&mut self, wall_s: i64) {
        if let Ok(paused) = u64::try_from(wall_s) {
            if self.paused_at_s.is_none() {
                self.paused_at_s = Some(paused);
            }
        }
    }

    /// Snapshot of the open bucket of `tier`, without closing it. `None` when the tier
    /// has no open bucket or `tier` is out of range.
    pub fn partial(&self, tier: usize) -> Option<Bucket> {
        self.open
            .get(tier)
            .copied()
            .flatten()
            .map(|open| open.bucket(tier))
    }

    /// Appends a snapshot of every open bucket to `out`, leaving the buckets open.
    pub fn flush_partial(&self, out: &mut Vec<Bucket>) {
        out.extend((0..TIER_COUNT).filter_map(|tier| self.partial(tier)));
    }
}

impl Open {
    fn new(start_s: u64, value: f32) -> Self {
        Self {
            start_s,
            count: 1,
            sum: f64::from(value),
            max: value,
        }
    }

    fn add(&mut self, value: f32) {
        self.count += 1;
        self.sum += f64::from(value);
        self.max = self.max.max(value);
    }

    fn bucket(self, tier: usize) -> Bucket {
        Bucket {
            tier,
            start_s: self.start_s,
            avg: (self.sum / self.count as f64) as f32,
            max: self.max,
        }
    }
}

/// Start of the bucket of `tier` that holds `wall_s`.
fn window_start(wall_s: u64, tier: usize) -> u64 {
    let step = u64::from(TIER_STEPS_S[tier]);
    wall_s - wall_s % step
}

/// Writes NaN gap buckets of `tier` for the paused slots between the last sampled bucket
/// (`last_s`, open and already emitted) and the bucket of the resumed sample (`next_s`).
/// The paused slots start at the pause (`paused_s`). At most one ring of the tier is
/// written, because older slots would be overwritten anyway.
fn push_gaps(out: &mut Vec<Bucket>, tier: usize, last_s: u64, paused_s: u64, next_s: u64) {
    let step = u64::from(TIER_STEPS_S[tier]);
    let ring = step * u64::from(TIER_SLOTS[tier]);
    let first = window_start(paused_s, tier)
        .max(last_s + step)
        .max(next_s.saturating_sub(ring));
    let mut start_s = first;
    while start_s < next_s {
        out.push(Bucket {
            tier,
            start_s,
            avg: f32::NAN,
            max: f32::NAN,
        });
        start_s += step;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Buckets of one tier, in emission order.
    fn of_tier(out: &[Bucket], tier: usize) -> Vec<Bucket> {
        out.iter().copied().filter(|b| b.tier == tier).collect()
    }

    fn starts(buckets: &[Bucket]) -> Vec<u64> {
        buckets.iter().map(|b| b.start_s).collect()
    }

    fn assert_close(actual: f32, expected: f32) {
        assert!(
            (actual - expected).abs() < 1e-4,
            "expected {expected}, got {actual}"
        );
    }

    #[test]
    fn ten_second_bucket_holds_average_and_maximum_of_its_samples() {
        let mut agg = Aggregator::new();
        let mut out = Vec::new();
        for (i, value) in (1..=10).map(|v| v as f32).enumerate() {
            agg.record(1_000 + i as i64, value, &mut out);
        }
        assert!(
            out.is_empty(),
            "a bucket is emitted only when time moves on"
        );
        agg.record(1_010, 0.0, &mut out);
        let tier0 = of_tier(&out, 0);
        assert_eq!(starts(&tier0), vec![1_000]);
        assert_close(tier0[0].avg, 5.5);
        assert_eq!(tier0[0].max, 10.0);
    }

    #[test]
    fn minute_bucket_averages_its_samples_weighted_by_count() {
        // Ten-second buckets 1200 (one sample of 10), 1210 (three of 2) and 1220 (two,
        // 4 and 7). The minute average is the sample mean, which is the count-weighted
        // mean of the bucket averages: (10 + 6 + 11) / 6 = 4.5.
        let mut agg = Aggregator::new();
        let mut out = Vec::new();
        agg.record(1_200, 10.0, &mut out);
        for t in [1_210, 1_215, 1_219] {
            agg.record(t, 2.0, &mut out);
        }
        agg.record(1_220, 4.0, &mut out);
        agg.record(1_225, 7.0, &mut out);
        assert!(of_tier(&out, 1).is_empty(), "the minute is still open");
        agg.record(1_260, 0.0, &mut out);
        let tier1 = of_tier(&out, 1);
        assert_eq!(starts(&tier1), vec![1_200]);
        assert_close(tier1[0].avg, 4.5);
        assert_eq!(tier1[0].max, 10.0);
    }

    #[test]
    fn ten_minute_bucket_weights_by_sample_count_across_ten_second_buckets() {
        // Bucket 1200 has two samples (10 and 0), then 59 buckets of one sample of 2.
        // (10 + 0 + 59 * 2) / 61 = 128 / 61.
        let mut agg = Aggregator::new();
        let mut out = Vec::new();
        agg.record(1_200, 10.0, &mut out);
        agg.record(1_205, 0.0, &mut out);
        for t in (1_210..1_800).step_by(10) {
            agg.record(t, 2.0, &mut out);
        }
        assert!(
            of_tier(&out, 2).is_empty(),
            "the ten-minute bucket is still open"
        );
        agg.record(1_800, 0.0, &mut out);
        let tier2 = of_tier(&out, 2);
        assert_eq!(starts(&tier2), vec![1_200]);
        assert_close(tier2[0].avg, 128.0 / 61.0);
        assert_eq!(tier2[0].max, 10.0);
    }

    #[test]
    fn pause_writes_nan_gaps_for_the_paused_slots_at_resume() {
        let mut agg = Aggregator::new();
        let mut out = Vec::new();
        for t in 6_000..6_010 {
            agg.record(t, 2.0, &mut out);
        }
        agg.mark_gap(6_015);
        assert!(out.is_empty(), "the pause itself writes nothing");
        agg.record(6_040, 6.0, &mut out);
        let tier0 = of_tier(&out, 0);
        assert_eq!(starts(&tier0), vec![6_000, 6_010, 6_020, 6_030]);
        assert_close(tier0[0].avg, 2.0);
        assert!(tier0[1..].iter().all(|b| b.avg.is_nan() && b.max.is_nan()));
        assert!(
            of_tier(&out, 1).is_empty(),
            "the resumed sample is in the same minute, which stays open"
        );
    }

    #[test]
    fn pause_longer_than_a_minute_writes_gaps_in_every_tier() {
        let mut agg = Aggregator::new();
        let mut out = Vec::new();
        agg.record(6_000, 4.0, &mut out);
        agg.mark_gap(6_010);
        agg.record(7_805, 1.0, &mut out);
        let gaps = |tier: usize| -> Vec<u64> {
            of_tier(&out, tier)
                .iter()
                .filter(|b| b.avg.is_nan())
                .map(|b| b.start_s)
                .collect()
        };
        // Tier 0: 6010 to 7790 every 10 s, 179 gaps. Tier 1: 6060 to 7740 every minute,
        // 29 gaps. Tier 2: 6600 and 7200.
        let tier0_gaps = gaps(0);
        assert_eq!(tier0_gaps.len(), 179);
        assert_eq!(tier0_gaps.first(), Some(&6_010));
        assert_eq!(tier0_gaps.last(), Some(&7_790));
        let tier1_gaps = gaps(1);
        assert_eq!(tier1_gaps.len(), 29);
        assert_eq!(tier1_gaps.first(), Some(&6_060));
        assert_eq!(tier1_gaps.last(), Some(&7_740));
        assert_eq!(gaps(2), vec![6_600, 7_200]);
        for tier in 0..TIER_COUNT {
            let first = of_tier(&out, tier)[0];
            assert_eq!(first.start_s, 6_000);
            assert_close(first.avg, 4.0);
        }
    }

    #[test]
    fn long_pause_writes_at_most_one_ring_of_gaps_per_tier() {
        let mut agg = Aggregator::new();
        let mut out = Vec::new();
        agg.record(1_000, 1.0, &mut out);
        agg.mark_gap(1_001);
        agg.record(1_000 + 30 * 86_400, 1.0, &mut out);
        let gap_count = |tier: usize| {
            of_tier(&out, tier)
                .iter()
                .filter(|b| b.avg.is_nan())
                .count()
        };
        assert_eq!(gap_count(0), TIER_SLOTS[0] as usize);
        assert_eq!(gap_count(1), TIER_SLOTS[1] as usize);
        assert_eq!(gap_count(2), TIER_SLOTS[2] as usize);
    }

    #[test]
    fn forward_jump_leaves_skipped_buckets_out_so_they_read_as_gaps() {
        let mut agg = Aggregator::new();
        let mut out = Vec::new();
        agg.record(1_000, 3.0, &mut out);
        agg.record(6_000, 5.0, &mut out);
        assert_eq!(starts(&of_tier(&out, 0)), vec![1_000]);
        assert_eq!(starts(&of_tier(&out, 1)), vec![960]);
        assert_eq!(starts(&of_tier(&out, 2)), vec![600]);
        assert!(
            out.iter().all(|b| b.avg == 3.0 && b.max == 3.0),
            "no zero or NaN bucket is written for the skipped time"
        );
    }

    #[test]
    fn backward_jump_ignores_the_sample_and_leaves_buckets_intact() {
        let mut agg = Aggregator::new();
        let mut out = Vec::new();
        agg.record(1_000, 2.0, &mut out);
        agg.record(1_005, 4.0, &mut out);
        agg.record(990, 100.0, &mut out); // before the open 10 s bucket: ignored
        agg.record(1_008, 6.0, &mut out);
        agg.record(1_010, 0.0, &mut out);
        agg.record(1_002, 50.0, &mut out); // bucket 1000 is already completed: ignored
        agg.record(1_015, 1.0, &mut out);
        let tier0 = of_tier(&out, 0);
        assert_eq!(starts(&tier0), vec![1_000]);
        assert_close(tier0[0].avg, 4.0);
        assert_eq!(tier0[0].max, 6.0);

        // The minute holds the five accepted samples only, so the 100 and 50 never reach it.
        let mut partial = Vec::new();
        agg.flush_partial(&mut partial);
        let minute = of_tier(&partial, 1)[0];
        assert_eq!(minute.start_s, 960);
        assert_close(minute.avg, 13.0 / 5.0);
        assert_eq!(minute.max, 6.0);
    }

    #[test]
    fn non_finite_values_and_negative_times_are_not_samples() {
        let mut agg = Aggregator::new();
        let mut out = Vec::new();
        agg.record(1_000, 2.0, &mut out);
        agg.record(1_001, f32::NAN, &mut out);
        agg.record(1_002, f32::INFINITY, &mut out);
        agg.record(-5, 9.0, &mut out);
        agg.record(1_010, 0.0, &mut out);
        let tier0 = of_tier(&out, 0);
        assert_eq!(starts(&tier0), vec![1_000]);
        assert_close(tier0[0].avg, 2.0);
        assert_eq!(tier0[0].max, 2.0);
    }

    #[test]
    fn flush_partial_snapshots_open_buckets_without_closing_them() {
        let mut agg = Aggregator::new();
        let mut out = Vec::new();
        agg.record(1_000, 1.0, &mut out);
        agg.record(1_003, 3.0, &mut out);
        agg.flush_partial(&mut out);
        assert_eq!(starts(&of_tier(&out, 0)), vec![1_000]);
        assert_close(of_tier(&out, 0)[0].avg, 2.0);
        assert_eq!(of_tier(&out, 0)[0].max, 3.0);
        assert_eq!(starts(&of_tier(&out, 1)), vec![960]);
        assert_eq!(starts(&of_tier(&out, 2)), vec![600]);

        // The buckets are still open: later samples join them and the completed bucket
        // holds all three samples.
        out.clear();
        agg.record(1_005, 5.0, &mut out);
        agg.record(1_010, 0.0, &mut out);
        let tier0 = of_tier(&out, 0);
        assert_eq!(starts(&tier0), vec![1_000]);
        assert_close(tier0[0].avg, 3.0);
        assert_eq!(tier0[0].max, 5.0);
    }

    #[test]
    fn open_buckets_are_aligned_to_each_tier_step() {
        let mut agg = Aggregator::new();
        agg.record(1_007, 1.0, &mut Vec::new());
        assert_eq!(agg.partial(0).map(|b| b.start_s), Some(1_000));
        assert_eq!(agg.partial(1).map(|b| b.start_s), Some(960));
        assert_eq!(agg.partial(2).map(|b| b.start_s), Some(600));
        assert!(agg.partial(TIER_COUNT).is_none());
    }

    #[test]
    fn state_is_a_few_dozen_bytes_per_tier() {
        assert!(std::mem::size_of::<Aggregator>() <= 3 * 48 + 16);
    }
}
