//! In-memory store that feeds the history file: per-series aggregators and the completed
//! buckets that wait for the next write.
//!
//! Samples go to memory only, and a series reaches the file when it is first flushed.
//! [`HistoryStore::flush`] writes every completed bucket in one batch. It runs every five
//! minutes and on demand, such as a pause. [`HistoryStore::close`] also writes the open
//! buckets, for exit; [`HistoryStore::close_kept`] writes them only for the series that are
//! still kept. A series not seen for seven days is dropped the next time the index
//! is rewritten. A clock that steps back by more than ten minutes starts the series again,
//! and a bucket stamped after the current time is never written.

use std::collections::BTreeMap;
use std::io;
use std::path::Path;

use super::file::{HistoryFile, SlotWrite, TIER_SLOTS, TIER_STEPS_S};
use super::tiers::{Aggregator, Bucket, TIER_COUNT};

/// Time between two periodic flushes, in seconds.
pub const FLUSH_INTERVAL_S: i64 = 5 * 60;
/// A series not seen for this long is dropped when the index is rewritten, in seconds.
pub const SERIES_IDLE_LIMIT_S: i64 = 7 * 24 * 60 * 60;
/// A backward clock step larger than this, in seconds, starts a series again. A smaller step
/// only drops the samples until the clock catches up.
const CLOCK_STEP_TOLERANCE_S: i64 = 10 * 60;

/// Memory of one series: its aggregator, the completed buckets not yet written and the
/// newest sample time.
#[derive(Debug, Default)]
struct SeriesState {
    aggregator: Aggregator,
    pending: Vec<Bucket>,
    last_seen_s: i64,
}

/// Samples in memory on top of the history file.
#[derive(Debug)]
pub struct HistoryStore {
    file: HistoryFile,
    series: BTreeMap<String, SeriesState>,
    last_flush_s: i64,
}

impl HistoryStore {
    /// Opens the history file in `dir`. The flag is true when a damaged file was moved
    /// aside (see [`HistoryFile::open`]).
    pub fn open(dir: &Path, now_unix_s: u64) -> io::Result<(HistoryStore, bool)> {
        let opened = HistoryFile::open(dir, now_unix_s)?;
        let store = HistoryStore {
            file: opened.file,
            series: BTreeMap::new(),
            last_flush_s: i64::try_from(now_unix_s).unwrap_or(i64::MAX),
        };
        Ok((store, opened.moved_corrupt))
    }

    /// Adds a sample for `series` at `wall_s`. Nothing is written to disk.
    pub fn record(&mut self, series: &str, wall_s: i64, value: f32) {
        if let Some(state) = self.series.get_mut(series) {
            state.record(wall_s, value);
            return;
        }
        let mut state = SeriesState::default();
        state.record(wall_s, value);
        self.series.insert(series.to_owned(), state);
    }

    /// Records a pause at `wall_s` for every series. Gap buckets are written at the next
    /// sample of each series.
    pub fn mark_gap(&mut self, wall_s: i64) {
        for state in self.series.values_mut() {
            state.aggregator.mark_gap(wall_s);
        }
    }

    /// Writes every completed bucket in one batch, after adding the series that are new
    /// to the file. Pending buckets are kept if the write fails.
    pub fn flush(&mut self, wall_s: i64) -> io::Result<()> {
        self.write_pending(wall_s, None)
    }

    /// Exit path: writes the open buckets as snapshots as well, then flushes. An open
    /// bucket written here is replaced when its bucket completes in a later session.
    pub fn close(&mut self, wall_s: i64) -> io::Result<()> {
        self.close_kept(wall_s, &|_: &str| true)
    }

    /// Exit path like [`HistoryStore::close`], but the open buckets are written only for the
    /// series that `keeps` allows. A series hidden during the session gets no write at exit
    /// (FR-022d, AGENTS.md: disabled means no history write).
    pub fn close_kept(&mut self, wall_s: i64, keeps: &dyn Fn(&str) -> bool) -> io::Result<()> {
        self.write_pending(wall_s, Some(keeps))
    }

    /// Writes the pending buckets, and the open buckets of the series that `open` allows, in one
    /// batch. Clears the pending buckets on success; on failure it trims them to one ring per tier.
    fn write_pending(
        &mut self,
        wall_s: i64,
        open: Option<&dyn Fn(&str) -> bool>,
    ) -> io::Result<()> {
        self.last_flush_s = wall_s;
        match self.write_batch(wall_s, open) {
            Ok(()) => {
                for state in self.series.values_mut() {
                    clear_pending(&mut state.pending);
                }
                Ok(())
            }
            Err(err) => {
                for state in self.series.values_mut() {
                    trim_pending(&mut state.pending);
                }
                Err(err)
            }
        }
    }

    fn write_batch(&mut self, wall_s: i64, open: Option<&dyn Fn(&str) -> bool>) -> io::Result<()> {
        // A bucket stamped after the current time comes from a clock that went back. It is
        // not written, because its ring slot may hold a valid bucket of the earlier time.
        let now = u64::try_from(wall_s).unwrap_or(0);
        // A series takes part in this write when it has a completed bucket stamped at or before
        // `now`, or when `open` allows its open buckets. A series with nothing to write gets no
        // index entry, so a series that is not kept at exit leaves no trace in the file.
        let carries = |key: &str, state: &SeriesState| {
            state.pending.iter().any(|bucket| bucket.start_s <= now)
                || open.is_some_and(|keeps| keeps(key))
        };
        // Series that the file does not list yet are added first. Only here, when the index
        // is rewritten anyway, are idle series dropped, in the same rewrite. The batch is built
        // afterwards, so it never names a series that was dropped.
        let new_series: Vec<String> = self
            .series
            .iter()
            .filter(|(key, state)| {
                !self.file.has_series(key.as_str()) && carries(key.as_str(), state)
            })
            .map(|(key, _)| key.clone())
            .collect();
        if !new_series.is_empty() {
            let idle = self.idle_series(wall_s)?;
            self.file.update_series(&idle, &new_series)?;
            for key in &idle {
                self.series.remove(key);
            }
        }

        // One series at a time, so that the batch in memory is one series long and each key
        // is named once. A resume after a long pause queues up to a ring of gap buckets per
        // series; building them all into one batch would hold every key per bucket.
        let mut slots: Vec<SlotWrite> = Vec::new();
        for (key, state) in &self.series {
            slots.clear();
            slots.extend(
                state
                    .pending
                    .iter()
                    .filter(|bucket| bucket.start_s <= now)
                    .map(|bucket| slot_write(*bucket)),
            );
            if open.is_some_and(|keeps| keeps(key.as_str())) {
                slots.extend(
                    (0..TIER_COUNT)
                        .filter_map(|tier| state.aggregator.partial(tier))
                        .filter(|bucket| bucket.start_s <= now)
                        .map(slot_write),
                );
            }
            self.file.write_series_buckets(key, &slots)?;
        }
        Ok(())
    }

    /// The series that the file lists but that were not seen within [`SERIES_IDLE_LIMIT_S`] of
    /// `wall_s`. A series from an earlier session is judged by the newest bucket it has in the
    /// file; those are read in one pass over the file (see [`HistoryFile::newest_stamps`]).
    fn idle_series(&self, wall_s: i64) -> io::Result<Vec<String>> {
        let cutoff = wall_s - SERIES_IDLE_LIMIT_S;
        let mut idle = Vec::new();
        let mut from_file = Vec::new();
        for key in self.file.series_keys() {
            match self.series.get(&key) {
                Some(state) if state.last_seen_s >= cutoff => {}
                Some(_) => idle.push(key),
                None => from_file.push(key),
            }
        }
        let stamps = self
            .file
            .newest_stamps(&from_file, u64::try_from(cutoff).unwrap_or(0))?;
        for (key, stamp) in from_file.into_iter().zip(stamps) {
            let seen = stamp.map(|stamp| i64::try_from(stamp).unwrap_or(i64::MAX));
            if !matches!(seen, Some(seen) if seen >= cutoff) {
                idle.push(key);
            }
        }
        Ok(idle)
    }

    /// True when [`FLUSH_INTERVAL_S`] has passed since the last flush. A clock that moved
    /// backward also asks for a flush, which resets the interval.
    pub fn should_flush(&self, wall_s: i64) -> bool {
        // A negative elapsed time (the clock went backward) also counts as due.
        let elapsed = wall_s - self.last_flush_s;
        !(0..FLUSH_INTERVAL_S).contains(&elapsed)
    }

    /// Number of completed buckets waiting for a flush, over all series and tiers.
    pub fn pending_len(&self) -> usize {
        self.series.values().map(|state| state.pending.len()).sum()
    }

    /// Completed buckets of `series` and `tier` not yet written, as (start, avg, max).
    /// Gap buckets have a NaN average.
    pub fn peek_pending(&self, series: &str, tier: usize) -> Vec<(u64, f32, f32)> {
        self.series.get(series).map_or_else(Vec::new, |state| {
            state
                .pending
                .iter()
                .filter(|bucket| bucket.tier == tier)
                .map(|bucket| (bucket.start_s, bucket.avg, bucket.max))
                .collect()
        })
    }

    /// Open bucket of `series` and `tier`, as (start, avg, max).
    pub fn current_partial(&self, series: &str, tier: usize) -> Option<(u64, f32, f32)> {
        self.series
            .get(series)?
            .aggregator
            .partial(tier)
            .map(|bucket| (bucket.start_s, bucket.avg, bucket.max))
    }

    /// The history file, for reads.
    pub fn file(&self) -> &HistoryFile {
        &self.file
    }
}

impl SeriesState {
    fn record(&mut self, wall_s: i64, value: f32) {
        // A value that is not finite is not a sample, so it cannot start the series again.
        let stepped_back = self.last_seen_s.saturating_sub(wall_s) > CLOCK_STEP_TOLERANCE_S;
        if stepped_back && wall_s >= 0 && value.is_finite() {
            self.rebase(wall_s);
        }
        self.last_seen_s = self.last_seen_s.max(wall_s);
        self.aggregator.record(wall_s, value, &mut self.pending);
    }

    /// Starts the series again at `wall_s` after the clock went back by more than the
    /// tolerance. The open buckets and the completed ones stamped after `wall_s` belong to the
    /// clock before the step. They are dropped, so they read as gaps, and recording resumes
    /// at once instead of stalling until the clock catches up.
    fn rebase(&mut self, wall_s: i64) {
        self.aggregator = Aggregator::new();
        let now = u64::try_from(wall_s).unwrap_or(0);
        self.pending.retain(|bucket| bucket.start_s <= now);
        self.last_seen_s = wall_s;
    }
}

fn slot_write(bucket: Bucket) -> SlotWrite {
    SlotWrite {
        tier: bucket.tier,
        bucket_start_s: bucket.start_s,
        avg: bucket.avg,
        max: bucket.max,
    }
}

/// Empties a pending list after a write. A list that grew far past what a flush interval
/// needs, as after a long pause, gives its memory back instead of keeping it for good.
fn clear_pending(pending: &mut Vec<Bucket>) {
    const KEEP_CAPACITY: usize = 64;
    pending.clear();
    pending.shrink_to(KEEP_CAPACITY);
}

/// Drops pending buckets that are more than one ring behind the newest pending bucket of
/// their tier. Those could not be read back once the ring is written again.
fn trim_pending(pending: &mut Vec<Bucket>) {
    for tier in 0..TIER_COUNT {
        let span = u64::from(TIER_STEPS_S[tier]) * u64::from(TIER_SLOTS[tier]);
        let newest = pending
            .iter()
            .filter(|bucket| bucket.tier == tier)
            .map(|bucket| bucket.start_s)
            .max();
        let Some(floor) = newest.and_then(|newest| newest.checked_sub(span)) else {
            continue;
        };
        pending.retain(|bucket| bucket.tier != tier || bucket.start_s > floor);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::catalog;
    use crate::history::file::{BucketWrite, HistoryFile, HISTORY_FILE};
    use std::fs;
    use std::path::PathBuf;
    use std::sync::atomic::Ordering;

    const DAY_S: i64 = 24 * 60 * 60;
    /// Pending buckets allowed per series between two flushes. In 300 s at most 31
    /// ten-second, 6 one-minute and 1 ten-minute bucket complete, so 40 leaves a margin.
    const PENDING_PER_SERIES: usize = 40;

    struct TempDir(PathBuf);

    impl TempDir {
        fn new(name: &str) -> Self {
            let dir =
                std::env::temp_dir().join(format!("vitalis-store-{name}-{}", std::process::id()));
            let _ = fs::remove_dir_all(&dir);
            fs::create_dir_all(&dir).expect("create test dir");
            Self(dir)
        }

        fn path(&self) -> &Path {
            &self.0
        }
    }

    impl Drop for TempDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    fn open(dir: &TempDir, now_unix_s: u64) -> HistoryStore {
        HistoryStore::open(dir.path(), now_unix_s)
            .expect("open store")
            .0
    }

    fn history_bytes(dir: &TempDir) -> Vec<u8> {
        fs::read(dir.path().join(HISTORY_FILE)).expect("read history file")
    }

    /// Bucket of `series` read back from the file; `None` is a gap.
    fn stored(store: &HistoryStore, series: &str, tier: usize, start_s: u64) -> Option<(f32, f32)> {
        store
            .file()
            .read_buckets(series, tier, start_s, 1)
            .expect("read bucket")[0]
    }

    fn entry(tier: usize, start_s: u64) -> Bucket {
        Bucket {
            tier,
            start_s,
            avg: 1.0,
            max: 1.0,
        }
    }

    #[test]
    fn periodic_flush_runs_every_five_minutes_only() {
        let dir = TempDir::new("cadence");
        let mut store = open(&dir, 1_000);
        assert!(!store.should_flush(1_000));
        assert!(!store.should_flush(1_299));
        assert!(store.should_flush(1_300));
        store.flush(1_300).expect("flush");
        assert!(!store.should_flush(1_301));
        assert!(!store.should_flush(1_599));
        assert!(store.should_flush(1_600));

        // A clock that moved backward asks for one flush, and that flush resets the interval.
        assert!(store.should_flush(900));
        store.flush(900).expect("flush after backward jump");
        assert!(!store.should_flush(901));
    }

    #[test]
    fn samples_stay_in_memory_until_a_flush_and_add_no_series_to_disk_before_it() {
        let dir = TempDir::new("lazy");
        let key = catalog::SERIES_CPU_USER;
        let mut store = open(&dir, 1_000);
        let before = history_bytes(&dir);
        for t in 1_000..1_020 {
            store.record(key, t, 2.0);
        }
        assert_eq!(history_bytes(&dir), before, "no disk write before a flush");
        assert!(!store.file().has_series(key));
        assert_eq!(
            store.pending_len(),
            1,
            "bucket 1000 is complete, bucket 1010 is open"
        );
        assert_eq!(store.peek_pending(key, 0), vec![(1_000, 2.0, 2.0)]);
        assert_eq!(store.current_partial(key, 0), Some((1_010, 2.0, 2.0)));

        store.flush(1_300).expect("flush");
        assert_eq!(store.pending_len(), 0);
        assert!(store.file().has_series(key));
        assert_eq!(stored(&store, key, 0, 1_000), Some((2.0, 2.0)));
    }

    #[test]
    fn a_flush_with_forty_new_keys_rewrites_the_index_once() {
        let dir = TempDir::new("batched-index");
        let mut store = open(&dir, 1_000);
        let keys: Vec<String> = (0..40).map(|i| format!("row.test{i}")).collect();
        for key in &keys {
            for t in 1_000..1_020 {
                store.record(key, t, 3.0);
            }
        }
        let before = store.file().test_stats();
        store.flush(1_300).expect("flush");
        let after = store.file().test_stats();
        assert_eq!(after.index_rewrites - before.index_rewrites, 1);
        // 40 completed ten-second buckets, one per series, each in its own ring.
        assert_eq!(after.bucket_writes - before.bucket_writes, 40);
        for key in &keys {
            assert!(store.file().has_series(key));
            assert_eq!(stored(&store, key, 0, 1_000), Some((3.0, 3.0)), "{key}");
        }

        // A later flush with no new key does not rewrite the index.
        for key in &keys {
            for t in 1_020..1_040 {
                store.record(key, t, 4.0);
            }
        }
        store.flush(1_600).expect("second flush");
        assert_eq!(
            store.file().test_stats().index_rewrites,
            after.index_rewrites
        );
    }

    #[test]
    fn a_flush_with_150_new_keys_rewrites_the_index_once() {
        // The popup row history (T031) can hold about 150 series; one flush still costs one index
        // rewrite, and the next flush with no new key costs none.
        let dir = TempDir::new("batched-index-150");
        let mut store = open(&dir, 1_000);
        let keys: Vec<String> = (0..150)
            .map(|i| format!("tmp.zone.Sensor {i:03}"))
            .collect();
        for key in &keys {
            for t in 1_000..1_020 {
                store.record(key, t, 3.0);
            }
        }
        let before = store.file().test_stats();
        store.flush(1_300).expect("flush");
        let after = store.file().test_stats();
        assert_eq!(after.index_rewrites - before.index_rewrites, 1);
        assert_eq!(after.bucket_writes - before.bucket_writes, 150);
        assert_eq!(store.file().series_keys().len(), 150);

        for key in &keys {
            for t in 1_020..1_040 {
                store.record(key, t, 4.0);
            }
        }
        store.flush(1_600).expect("second flush");
        assert_eq!(
            store.file().test_stats().index_rewrites,
            after.index_rewrites
        );
    }

    #[test]
    fn pause_and_destroy_flush_on_demand_and_close_writes_the_open_bucket() {
        let dir = TempDir::new("demand");
        let key = catalog::SERIES_CPU_USER;
        let mut store = open(&dir, 1_000);
        for t in 1_000..1_015 {
            store.record(key, t, 4.0);
        }
        // Bucket 1000 is complete; bucket 1010 is open with five samples.
        store.mark_gap(1_015);
        store.flush(1_015).expect("flush at pause");
        assert_eq!(store.pending_len(), 0);
        assert_eq!(stored(&store, key, 0, 1_000), Some((4.0, 4.0)));
        assert_eq!(
            stored(&store, key, 0, 1_010),
            None,
            "a pause flush writes completed buckets only"
        );

        store.close(1_016).expect("close at destroy");
        assert_eq!(stored(&store, key, 0, 1_010), Some((4.0, 4.0)));
    }

    #[test]
    fn a_record_after_reopen_sees_earlier_data_through_the_file() {
        let dir = TempDir::new("reopen");
        let key = catalog::SERIES_CPU_USER;
        {
            let mut store = open(&dir, 1_000);
            for t in 1_000..1_025 {
                store.record(key, t, 1.0);
            }
            store.flush(1_025).expect("flush");
        }
        let (mut store, moved_corrupt) = HistoryStore::open(dir.path(), 2_000).expect("reopen");
        assert!(!moved_corrupt);
        assert_eq!(stored(&store, key, 0, 1_000), Some((1.0, 1.0)));
        assert_eq!(stored(&store, key, 0, 1_010), Some((1.0, 1.0)));

        for t in 1_030..=1_040 {
            store.record(key, t, 3.0);
        }
        store.flush(1_041).expect("flush after reopen");
        assert_eq!(stored(&store, key, 0, 1_030), Some((3.0, 3.0)));
        assert_eq!(stored(&store, key, 0, 1_000), Some((1.0, 1.0)));
    }

    #[test]
    fn a_history_file_with_a_battery_series_opens_and_that_series_is_never_written() {
        // A history.vtr written before the battery indicator was removed lists the series `bat.charge`.
        // The file opens without being moved aside, the other series work as before, and the store writes
        // no battery bucket. The index keeps the old key: no slot is rebuilt and no file is migrated.
        let dir = TempDir::new("bat-series");
        let battery = "bat.charge";
        let cpu = catalog::SERIES_CPU_USER;
        {
            let mut file = HistoryFile::open(dir.path(), 1_000)
                .expect("create the file")
                .file;
            file.ensure_series(battery).expect("add the old series");
            file.write_buckets(&[BucketWrite {
                series: battery.to_owned(),
                tier: 0,
                bucket_start_s: 1_000,
                avg: 55.0,
                max: 60.0,
            }])
            .expect("write the old bucket");
        }

        let (mut store, moved_corrupt) =
            HistoryStore::open(dir.path(), 2_000).expect("open the old file");
        assert!(!moved_corrupt, "a readable file is not moved aside");
        assert!(store.file().has_series(battery), "the index keeps the key");
        assert_eq!(
            stored(&store, battery, 0, 1_000),
            Some((55.0, 60.0)),
            "the old battery bucket is still readable"
        );

        for t in 2_000..2_025 {
            store.record(cpu, t, 3.0);
        }
        store.flush(2_025).expect("flush");
        assert_eq!(stored(&store, cpu, 0, 2_000), Some((3.0, 3.0)));
        assert!(
            store.peek_pending(battery, 0).is_empty(),
            "nothing records the battery series any more"
        );
        assert_eq!(
            stored(&store, battery, 0, 1_000),
            Some((55.0, 60.0)),
            "the old battery bucket is unchanged"
        );
    }

    #[test]
    fn series_unseen_for_seven_days_are_dropped_when_the_index_is_rewritten() {
        let dir = TempDir::new("drop");
        let t0: i64 = 1_000_000;
        {
            let mut store = open(&dir, t0 as u64);
            store.record("old.series", t0, 1.0);
            store.record("old.series", t0 + 10, 1.0);
            store.flush(t0 + 20).expect("flush old");

            let recent = t0 + 2 * DAY_S;
            store.record("recent.series", recent, 1.0);
            store.record("recent.series", recent + 10, 1.0);
            store.flush(recent + 20).expect("flush recent");
        }
        // Eight days after the first sample, a new series rewrites the index. old.series
        // has been idle for eight days and goes; recent.series, idle for six, stays.
        let now = t0 + 8 * DAY_S;
        let mut store = HistoryStore::open(dir.path(), now as u64)
            .expect("reopen")
            .0;
        store.record("fresh.series", now, 2.0);
        store.record("fresh.series", now + 10, 2.0);
        let before = store.file().test_stats();
        store.flush(now + 20).expect("flush fresh");

        let mut keys = store.file().series_keys();
        keys.sort();
        assert_eq!(keys, vec!["fresh.series", "recent.series"]);
        assert_eq!(
            store.file().test_stats().index_rewrites - before.index_rewrites,
            1,
            "dropping the idle series and adding the new one is one index rewrite"
        );
    }

    #[test]
    fn the_idle_check_opens_the_file_once_and_reads_the_coarse_tier_first() {
        let dir = TempDir::new("idle-reads");
        let now: i64 = 20 * DAY_S;
        let ten_min = |age_s: i64| (now - age_s) as u64 / 600 * 600;
        {
            let mut file = HistoryFile::open(dir.path(), 1_000).expect("create").file;
            for key in ["coarse", "fine", "stale-coarse", "idle"] {
                file.ensure_series(key).expect("add");
            }
            let write = |series: &str, tier: usize, start_s: u64| BucketWrite {
                series: series.to_owned(),
                tier,
                bucket_start_s: start_s,
                avg: 1.0,
                max: 1.0,
            };
            file.write_buckets(&[
                // Recent in the coarse tier: one ring read is enough.
                write("coarse", 2, ten_min(2 * DAY_S)),
                // No coarse bucket, but a recent fine one: all three rings are read, and it stays.
                write("fine", 0, (now - 3 * DAY_S) as u64),
                // The coarse bucket is just past the limit, a finer one is inside it: it stays.
                write("stale-coarse", 2, ten_min(SERIES_IDLE_LIMIT_S + 300)),
                write("stale-coarse", 1, (now - 6 * DAY_S) as u64),
                // Nothing within seven days: it goes.
                write("idle", 2, ten_min(9 * DAY_S)),
                write("idle", 0, (now - 9 * DAY_S) as u64),
            ])
            .expect("write");
        }
        let mut store = open(&dir, now as u64);
        store.record("fresh", now, 2.0);
        store.record("fresh", now + 10, 2.0);
        let before_rewrites = store.file().test_stats().index_rewrites;
        store.flush(now + 20).expect("flush");

        let mut keys = store.file().series_keys();
        keys.sort();
        assert_eq!(keys, vec!["coarse", "fine", "fresh", "stale-coarse"]);
        assert_eq!(
            store.file().test_stats().index_rewrites - before_rewrites,
            1
        );
        let reads = store.file().test_read_stats();
        assert_eq!(reads.stamp_opens.load(Ordering::Relaxed), 1, "one open");
        // coarse: 1 ring; fine and idle: 3 rings; stale-coarse: 2 (coarse, then minute).
        assert_eq!(
            reads.stamp_ring_reads.load(Ordering::Relaxed),
            1 + 3 + 2 + 3
        );
    }

    #[test]
    fn a_resume_after_a_long_pause_writes_the_gap_buckets_one_series_at_a_time() {
        // T033: 150 series paused for eight hours queue one gap bucket per paused slot: about
        // 360 (10 s tier), 480 (1 min) and 48 (10 min) each. The write names each series once
        // and holds one series in memory at a time, not the whole queue.
        const SERIES: usize = 150;
        let dir = TempDir::new("gap-burst");
        let t0: i64 = 1_800_000_000;
        let resume = t0 + 8 * 3_600;
        let mut store = open(&dir, t0 as u64);
        let keys: Vec<String> = (0..SERIES).map(|i| format!("row.pause{i:03}")).collect();
        for key in &keys {
            for t in t0..t0 + 40 {
                store.record(key, t, 1.0);
            }
        }
        store.flush(t0 + 40).expect("first flush");
        store.mark_gap(t0 + 60);
        for key in &keys {
            store.record(key, resume, 2.0);
        }
        let queued = store.pending_len();
        let per_series = queued / SERIES;
        assert!(
            (850..=1_000).contains(&per_series),
            "{per_series} pending buckets per series"
        );

        let before = store.file().test_stats();
        store.flush(resume + 1).expect("flush after the resume");
        let after = store.file().test_stats();
        // Before the change the batch held every queued bucket with its own copy of the key,
        // about (size_of::<BucketWrite>() + key bytes) * queued; now it holds one series.
        let peak = after.peak_batch_records;
        assert!(
            peak <= per_series + 8,
            "peak batch of {peak} records for {per_series} per series"
        );
        assert!(peak * SERIES <= queued + 8 * SERIES);
        assert_eq!(after.index_rewrites, before.index_rewrites);
        for state in store.series.values() {
            assert!(
                state.pending.capacity() <= 64,
                "pending gives its memory back"
            );
        }
        // The gap reads as a gap, and the data around it is intact.
        let key = keys[0].as_str();
        let resume = resume as u64;
        // The eight hours fill the whole ten-second ring, so the data from before the pause is
        // only left in the ten-minute tier, which keeps seven days.
        assert_eq!(stored(&store, key, 2, t0 as u64), Some((1.0, 1.0)));
        assert_eq!(stored(&store, key, 0, resume - 1_800), None);
        assert_eq!(stored(&store, key, 1, resume - 7_200), None);
        assert_eq!(stored(&store, key, 2, resume - 3_600), None);
    }

    #[test]
    fn a_write_that_fails_halfway_keeps_the_pending_buckets_and_the_next_flush_writes_them() {
        let dir = TempDir::new("write-fault");
        let key = catalog::SERIES_CPU_USER;
        let mut store = open(&dir, 1_000);
        // Buckets 1000, 1010 and 1020 are complete; 1030 is open.
        for t in (1_000..=1_030).step_by(10) {
            store.record(key, t, (t / 10 % 100) as f32);
        }
        let pending = store.pending_len();
        assert!(pending >= 3);
        // The first write after the index rewrite stops inside the third 12-byte record.
        store.file.fail_next_write_after(2 * 12 + 4);
        assert!(store.flush(1_040).is_err(), "the write fails");
        assert_eq!(store.pending_len(), pending, "the buckets stay pending");
        assert_eq!(stored(&store, key, 0, 1_000), Some((0.0, 0.0)));
        assert_eq!(stored(&store, key, 0, 1_010), Some((1.0, 1.0)));
        assert_eq!(
            stored(&store, key, 0, 1_020),
            None,
            "a torn record is a gap"
        );

        store.flush(1_050).expect("the next flush works");
        assert_eq!(store.pending_len(), 0);
        assert_eq!(stored(&store, key, 0, 1_020), Some((2.0, 2.0)));
    }

    #[test]
    fn idle_series_in_memory_does_not_block_the_close_of_the_other_series() {
        let dir = TempDir::new("idle-close");
        let t0: i64 = 1_000_000;
        let old = "old.series";
        let mut store = open(&dir, t0 as u64);
        // old.series is written once, so the file lists it. It then stays in memory with an
        // open bucket.
        store.record(old, t0, 1.0);
        store.record(old, t0 + 10, 1.0);
        store.flush(t0 + 20).expect("flush old");

        // Eight days later a new series joins the file. That rewrites the index and drops
        // old.series, which has been idle for seven days, while its open bucket is in memory.
        let now = t0 + 8 * DAY_S;
        store.record("fresh.series", now, 2.0);
        store.record("fresh.series", now + 10, 2.0);
        store
            .close(now + 20)
            .expect("close with an idle series in memory");

        assert!(!store.file().has_series(old), "the idle series is dropped");
        assert_eq!(
            stored(&store, "fresh.series", 0, now as u64),
            Some((2.0, 2.0))
        );
    }

    #[test]
    fn a_close_that_does_not_keep_a_series_writes_neither_its_open_bucket_nor_its_index_entry() {
        let dir = TempDir::new("close-not-kept");
        let key = catalog::SERIES_CPU_USER;
        let mut store = open(&dir, 1_000);
        // Bucket 1000 stays open: no sample of bucket 1010 has arrived.
        store.record(key, 1_000, 1.0);
        store.record(key, 1_005, 1.0);
        store
            .close_kept(1_010, &|_: &str| false)
            .expect("close without the series");
        assert!(
            !store.file().has_series(key),
            "a series that is not kept gets no index entry at exit"
        );
        assert_eq!(stored(&store, key, 0, 1_000), None);
    }

    #[test]
    fn clock_step_back_by_a_day_keeps_the_earlier_buckets_and_refuses_the_future_ones() {
        let dir = TempDir::new("clock-back");
        let key = catalog::SERIES_CPU_USER;
        let t: i64 = 1_800_000_000;
        let future = t + DAY_S;
        let mut store = open(&dir, t as u64);
        store.record(key, t, 1.0);
        store.record(key, t + 10, 1.0);
        store.flush(t + 10).expect("flush the earlier era");

        // The clock jumps a day forward and completes one bucket there, which is still pending.
        store.record(key, future, 9.0);
        store.record(key, future + 10, 9.0);

        // The clock steps back to t + 60, a day behind the newest sample.
        store.record(key, t + 60, 2.0);
        store.record(key, t + 70, 2.0);
        store.flush(t + 70).expect("flush after the step back");

        assert_eq!(
            stored(&store, key, 0, t as u64),
            Some((1.0, 1.0)),
            "the earlier bucket is kept"
        );
        assert_eq!(
            stored(&store, key, 0, (t + 60) as u64),
            Some((2.0, 2.0)),
            "recording resumes at once"
        );
        assert_eq!(
            stored(&store, key, 0, future as u64),
            None,
            "no future bucket is written over the ring slot of the earlier one"
        );
    }

    #[test]
    fn flush_does_not_write_a_bucket_stamped_after_the_current_time() {
        let dir = TempDir::new("future-flush");
        let t: i64 = 1_800_000_000;
        let future = t + DAY_S;
        let mut store = open(&dir, t as u64);
        // The memory series completes a bucket in the future and is not recorded again, so no
        // step back rebases it. Its bucket must still not reach the file at this flush.
        store.record(catalog::SERIES_MEM_USED, future, 9.0);
        store.record(catalog::SERIES_MEM_USED, future + 10, 9.0);
        store.record(catalog::SERIES_CPU_USER, t, 1.0);
        store.record(catalog::SERIES_CPU_USER, t + 10, 1.0);
        store
            .flush(t + 20)
            .expect("flush with a bucket from the future");

        assert_eq!(
            stored(&store, catalog::SERIES_CPU_USER, 0, t as u64),
            Some((1.0, 1.0))
        );
        assert_eq!(
            stored(&store, catalog::SERIES_MEM_USED, 0, future as u64),
            None
        );
    }

    #[test]
    fn adding_a_series_keeps_the_data_of_the_existing_ones() {
        let dir = TempDir::new("add");
        let key = catalog::SERIES_CPU_USER;
        let mem = catalog::SERIES_MEM_USED;
        let mut store = open(&dir, 1_000);
        store.record(key, 1_000, 1.0);
        store.record(key, 1_010, 1.0);
        store.flush(1_020).expect("flush cpu");
        store.record(mem, 1_020, 5.0);
        store.record(mem, 1_030, 5.0);
        store.flush(1_040).expect("flush mem");
        assert_eq!(stored(&store, key, 0, 1_000), Some((1.0, 1.0)));
        assert_eq!(stored(&store, mem, 0, 1_020), Some((5.0, 5.0)));
        drop(store);

        let store = HistoryStore::open(dir.path(), 2_000).expect("reopen").0;
        assert_eq!(stored(&store, key, 0, 1_000), Some((1.0, 1.0)));
        assert_eq!(stored(&store, mem, 0, 1_020), Some((5.0, 5.0)));
    }

    #[test]
    fn pending_memory_and_file_size_stay_bounded_over_seven_simulated_days() {
        let dir = TempDir::new("seven-days");
        let mut keys: Vec<String> = catalog::all_static_series()
            .iter()
            .map(|key| (*key).to_owned())
            .collect();
        keys.extend((0..5).map(|i| catalog::series_disk(&format!("d{i}"), "used")));
        // 13 static series and 5 disk series.
        assert_eq!(keys.len(), 18);

        let start: i64 = 1_800_000_000;
        let end = start + 7 * DAY_S;
        let mut store = open(&dir, start as u64);
        let mut max_pending = 0;
        let mut first_len: Option<u64> = None;
        for t in start..end {
            for (i, key) in keys.iter().enumerate() {
                store.record(key, t, ((t + i as i64) % 97) as f32);
            }
            max_pending = max_pending.max(store.pending_len());
            if store.should_flush(t) {
                store.flush(t).expect("periodic flush");
                let len = store.file().file_len().expect("file length");
                match first_len {
                    None => first_len = Some(len),
                    Some(first) => assert_eq!(len, first, "file size changed at {t}"),
                }
            }
        }

        assert!(
            max_pending <= keys.len() * PENDING_PER_SERIES,
            "pending buckets grew to {max_pending}"
        );
        assert_eq!(store.file().series_keys().len(), keys.len());
        // Header, index (10 bytes per entry plus the key) and CRC, then one block set per series:
        // each set holds the records of every tier, 12 bytes each.
        let index_len: u64 = keys.iter().map(|key| 10 + key.len() as u64).sum();
        let records: u64 = TIER_SLOTS.iter().map(|&s| u64::from(s)).sum();
        let expected = 64 + index_len + 4 + keys.len() as u64 * records * 12;
        assert_eq!(first_len, Some(expected));
        // The newest hour of tier 0 and the seven-day tier 2 hold data from the run. Tier 0
        // is a one-hour ring, so an older 10 s bucket has been overwritten by now.
        assert!(stored(&store, &keys[0], 0, (start + 604_000) as u64).is_some());
        assert!(stored(&store, &keys[0], 2, (start + 600_000) as u64).is_some());
    }

    #[test]
    fn trim_keeps_only_what_one_ring_behind_the_newest_bucket_can_hold() {
        let mut pending = vec![
            entry(0, 996_400), // one full ring behind the newest bucket of tier 0
            entry(0, 996_410),
            entry(0, 1_000_000),
            entry(1, 913_500), // one full ring behind the newest bucket of tier 1
            entry(1, 913_600),
            entry(1, 999_960),
            entry(2, 395_400), // one full ring behind the newest bucket of tier 2
            entry(2, 395_600),
            entry(2, 1_000_200),
        ];
        trim_pending(&mut pending);
        let kept: Vec<(usize, u64)> = pending.iter().map(|b| (b.tier, b.start_s)).collect();
        assert_eq!(
            kept,
            vec![
                (0, 996_410),
                (0, 1_000_000),
                (1, 913_600),
                (1, 999_960),
                (2, 395_600),
                (2, 1_000_200),
            ]
        );
    }

    #[test]
    fn a_failed_flush_keeps_the_pending_buckets_and_the_next_flush_writes_them() {
        let dir = TempDir::new("flush-retry");
        let key = catalog::SERIES_CPU_USER;
        let mut store = open(&dir, 1_000);
        // The first flush writes bucket 1000 and lists the series in the file.
        store.record(key, 1_000, 1.0);
        store.record(key, 1_010, 1.0);
        store.flush(1_020).expect("first flush");
        // The sample at 1020 completes bucket 1010 and the minute bucket 960 (1020 is a minute
        // boundary), which wait for the next flush.
        store.record(key, 1_020, 2.0);
        let pending_before = store.pending_len();
        assert!(pending_before >= 1, "at least bucket 1010 is pending");
        let saved = history_bytes(&dir);

        // A folder in place of the file makes the write fail.
        let path = dir.path().join(HISTORY_FILE);
        fs::remove_file(&path).expect("remove the file");
        fs::create_dir(&path).expect("create a folder in its place");
        assert!(store.flush(1_030).is_err(), "the write fails");
        assert_eq!(
            store.pending_len(),
            pending_before,
            "the pending buckets are kept"
        );

        fs::remove_dir(&path).expect("remove the folder");
        fs::write(&path, &saved).expect("restore the file");
        store
            .flush(1_040)
            .expect("the next flush writes the kept bucket");
        assert_eq!(store.pending_len(), 0);
        assert_eq!(stored(&store, key, 0, 1_010), Some((1.0, 1.0)));
    }
}
