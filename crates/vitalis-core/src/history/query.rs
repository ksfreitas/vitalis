//! History queries that serve the panel charts (`vt_history_query`).
//!
//! A query picks the smallest tier whose ring covers the range ([`choose_tier`]), reads the
//! source buckets of that tier that cover the range from the history file, merges the
//! buckets still in memory on top (completed pending buckets and the open partial bucket),
//! and downsamples them into the requested number of bars. [`query`] returns the binary
//! response of `contracts.md` ("vt_history_query"), little-endian:
//!
//! - header, 24 bytes: `u32 bars`, `u32 series`, `i64 start_wall_ms`, `u32 step_ms`,
//!   `u32 flags` (bit 0, [`FLAG_STATS`], is always set);
//! - one block per series, in request order: `bars` pairs of `f32 avg`, `f32 max`;
//! - then one `f32 period_peak` per series, in request order;
//! - then one `f32 period_min` per series: the lowest finite source-bucket average in the
//!   window;
//! - then one `f32 period_avg` per series: the mean of the finite source-bucket averages in
//!   the window.
//!
//! The size is `24 + series * (bars * 8 + 12)`.
//!
//! A NaN marks a gap: a bar with no valid source bucket, a paused stretch, or an unknown
//! series. `period_min` and `period_avg` are NaN when the window has no valid source bucket. With at least as many source buckets as bars, each source bucket belongs to
//! exactly one bar; with fewer, each bar takes the source bucket at its start.

use std::io;

use super::file::{TIER_SLOTS, TIER_STEPS_S};
use super::store::HistoryStore;

/// Longest range a query serves, in seconds: the seven-day ring of tier 2.
pub const MAX_RANGE_S: u32 = 7 * 24 * 60 * 60;
/// Most bars one response carries.
pub const MAX_BARS: u32 = 2_000;
/// Size of the fixed response header, in bytes.
const HEADER_LEN: usize = 24;
/// Bit 0 of the header `flags`: the period minimum and average arrays are present. The core
/// always sets it.
pub const FLAG_STATS: u32 = 1;
/// Bytes per series after the bars: `period_peak`, `period_min` and `period_avg`.
const STATS_LEN: usize = 12;

/// A decoded `vt_history_query` response. Series blocks are indexed `[series][bar]`.
#[derive(Debug, Clone)]
pub struct QueryResult {
    pub bars: u32,
    pub series: u32,
    pub start_wall_ms: i64,
    pub step_ms: u32,
    /// Header `flags`; bit 0 ([`FLAG_STATS`]) means the minimum and average arrays are present.
    pub flags: u32,
    pub avg: Vec<Vec<f32>>,
    pub max: Vec<Vec<f32>>,
    pub peaks: Vec<f32>,
    /// Lowest finite source-bucket average of the window, per series; NaN without data.
    pub mins: Vec<f32>,
    /// Mean of the finite source-bucket averages of the window, per series; NaN without data.
    pub means: Vec<f32>,
}

/// One series of a response: its bars and the statistics of its source buckets.
struct Row {
    /// `(avg, max)` per bar.
    bars: Vec<(f32, f32)>,
    /// Lowest finite source-bucket average of the window, NaN when there is none.
    min: f32,
    /// Mean of the finite source-bucket averages of the window, NaN when there is none.
    mean: f32,
}

impl Row {
    fn gaps(bars: usize) -> Self {
        Self {
            bars: vec![(f32::NAN, f32::NAN); bars],
            min: f32::NAN,
            mean: f32::NAN,
        }
    }
}

/// Smallest tier whose ring covers `range_s` seconds: tier 0 (10 s) up to 1 h, tier 1
/// (1 min) up to 24 h, tier 2 (10 min) up to 7 days. Longer ranges are clamped to 7 days.
pub fn choose_tier(range_s: u32) -> usize {
    let range = range_s.min(MAX_RANGE_S);
    (0..TIER_STEPS_S.len())
        .find(|&tier| range <= TIER_STEPS_S[tier] * TIER_SLOTS[tier])
        .unwrap_or(TIER_STEPS_S.len() - 1)
}

/// Binary response of a query over `series` for the `range_s` seconds that end at
/// `now_wall_s` (rounded up to the tier step), downsampled to `bars` bars (clamped to
/// 1 to 2000). Unknown series and unavailable data read as gaps. A history file that cannot
/// be read gives gaps for the part on disk, while the buckets still in memory are shown;
/// [`query_checked`] returns the read error instead.
pub fn query(
    store: &HistoryStore,
    series: &[&str],
    range_s: u32,
    bars: u32,
    now_wall_s: i64,
) -> Vec<u8> {
    let window = Window::new(range_s, bars, now_wall_s);
    // Lenient reads never fail. The gap fallback only keeps the function total.
    let rows = series_rows(store, series, &window, false)
        .unwrap_or_else(|_| gap_rows(series.len(), &window));
    encode(&window, &rows)
}

/// Like [`query`], but a read error of the history file is returned instead of being turned
/// into gaps.
pub fn query_checked(
    store: &HistoryStore,
    series: &[&str],
    range_s: u32,
    bars: u32,
    now_wall_s: i64,
) -> io::Result<Vec<u8>> {
    let window = Window::new(range_s, bars, now_wall_s);
    let rows = series_rows(store, series, &window, true)?;
    Ok(encode(&window, &rows))
}

/// The time window of a query and the bar count of its response.
struct Window {
    tier: usize,
    step_s: u32,
    /// Number of source buckets in the window.
    count: u32,
    /// Length of the window in seconds: a whole number of buckets.
    window_s: u32,
    /// Start of the window in Unix seconds, a multiple of the tier step (possibly before
    /// the epoch).
    first: i64,
    bars: u32,
}

impl Window {
    fn new(range_s: u32, bars: u32, now_wall_s: i64) -> Self {
        let tier = choose_tier(range_s);
        let step_s = TIER_STEPS_S[tier];
        // The window is a whole number of tier buckets that covers the range, and it ends at
        // the bucket boundary at or after `now`.
        let count = range_s.clamp(1, MAX_RANGE_S).div_ceil(step_s);
        let window_s = count * step_s;
        let first =
            ceil_to_step(now_wall_s.max(0), i64::from(step_s)).saturating_sub(i64::from(window_s));
        Self {
            tier,
            step_s,
            count,
            window_s,
            first,
            bars: bars.clamp(1, MAX_BARS),
        }
    }
}

/// Downsampled rows, one per series in request order. With `strict` unset, a read error of
/// the file part leaves that part as gaps; with it set, the error is returned.
fn series_rows(
    store: &HistoryStore,
    series: &[&str],
    window: &Window,
    strict: bool,
) -> io::Result<Vec<Row>> {
    let mut rows = Vec::with_capacity(series.len());
    for &key in series {
        let mut source = match file_buckets(store, key, window) {
            Ok(source) => source,
            Err(err) if strict => return Err(err),
            Err(_) => vec![(f32::NAN, f32::NAN); window.count as usize],
        };
        overlay_memory(store, key, window, &mut source);
        let (min, mean) = source_stats(&source);
        rows.push(Row {
            bars: downsample(&source, window.bars as usize),
            min,
            mean,
        });
    }
    Ok(rows)
}

/// Rows of gaps for `series_count` series.
fn gap_rows(series_count: usize, window: &Window) -> Vec<Row> {
    (0..series_count)
        .map(|_| Row::gaps(window.bars as usize))
        .collect()
}

/// Lowest and mean of the finite source-bucket averages, both NaN when there is none. The
/// mean weighs every source bucket equally.
fn source_stats(source: &[(f32, f32)]) -> (f32, f32) {
    let mut min = f32::INFINITY;
    let mut sum = 0.0f64;
    let mut valid = 0u32;
    for &(avg, _) in source {
        if !avg.is_finite() {
            continue;
        }
        min = min.min(avg);
        sum += f64::from(avg);
        valid += 1;
    }
    if valid == 0 {
        (f32::NAN, f32::NAN)
    } else {
        (min, (sum / f64::from(valid)) as f32)
    }
}

/// Encodes the response for `rows` (one row of bars per series) in the layout of the module
/// documentation.
fn encode(window: &Window, rows: &[Row]) -> Vec<u8> {
    let bars = window.bars;
    let step_ms = u32::try_from(
        u64::from(window.window_s)
            .saturating_mul(1_000)
            .div_ceil(u64::from(bars)),
    )
    .unwrap_or(u32::MAX);
    let peaks: Vec<f32> = rows
        .iter()
        .map(|row| {
            row.bars
                .iter()
                .map(|&(_, max)| max)
                .fold(f32::NAN, f32::max)
        })
        .collect();

    let mut out = Vec::with_capacity(HEADER_LEN + rows.len() * (bars as usize * 8 + STATS_LEN));
    out.extend_from_slice(&bars.to_le_bytes());
    out.extend_from_slice(&(rows.len() as u32).to_le_bytes());
    out.extend_from_slice(&window.first.saturating_mul(1_000).to_le_bytes());
    out.extend_from_slice(&step_ms.to_le_bytes());
    out.extend_from_slice(&FLAG_STATS.to_le_bytes());
    for row in rows {
        for &(avg, max) in &row.bars {
            out.extend_from_slice(&avg.to_le_bytes());
            out.extend_from_slice(&max.to_le_bytes());
        }
    }
    for peak in peaks {
        out.extend_from_slice(&peak.to_le_bytes());
    }
    for row in rows {
        out.extend_from_slice(&row.min.to_le_bytes());
    }
    for row in rows {
        out.extend_from_slice(&row.mean.to_le_bytes());
    }
    out
}

/// Decodes a response produced by [`query`]. Fails when the length does not match the
/// header.
pub fn decode(bytes: &[u8]) -> Result<QueryResult, String> {
    if bytes.len() < HEADER_LEN {
        return Err(format!(
            "response is {} bytes, shorter than the {HEADER_LEN}-byte header",
            bytes.len()
        ));
    }
    let bars = le_u32(bytes, 0);
    let series = le_u32(bytes, 4);
    let mut start = [0u8; 8];
    start.copy_from_slice(&bytes[8..16]);
    let expected = u64::from(series)
        .checked_mul(u64::from(bars) * 8 + STATS_LEN as u64)
        .and_then(|body| body.checked_add(HEADER_LEN as u64));
    if expected != Some(bytes.len() as u64) {
        return Err(format!(
            "header of {bars} bars and {series} series needs {expected:?} bytes, got {}",
            bytes.len()
        ));
    }

    let flags = le_u32(bytes, 20);
    if flags & FLAG_STATS == 0 {
        return Err(format!("header flags {flags:#x} lack the statistics bit"));
    }

    let (bars_n, series_n) = (bars as usize, series as usize);
    let mut at = HEADER_LEN;
    let mut avg = Vec::with_capacity(series_n);
    let mut max = Vec::with_capacity(series_n);
    for _ in 0..series_n {
        let mut avg_row = Vec::with_capacity(bars_n);
        let mut max_row = Vec::with_capacity(bars_n);
        for _ in 0..bars_n {
            avg_row.push(f32_at(bytes, at));
            max_row.push(f32_at(bytes, at + 4));
            at += 8;
        }
        avg.push(avg_row);
        max.push(max_row);
    }
    let mut stats_array = || -> Vec<f32> {
        (0..series_n)
            .map(|_| {
                let value = f32_at(bytes, at);
                at += 4;
                value
            })
            .collect()
    };
    let peaks = stats_array();
    let mins = stats_array();
    let means = stats_array();
    Ok(QueryResult {
        bars,
        series,
        start_wall_ms: i64::from_le_bytes(start),
        step_ms: le_u32(bytes, 16),
        flags: le_u32(bytes, 20),
        avg,
        max,
        peaks,
        mins,
        means,
    })
}

/// Smallest multiple of `step` that is at or after `now_s`, saturating at the top.
fn ceil_to_step(now_s: i64, step: i64) -> i64 {
    let rest = now_s % step;
    if rest == 0 {
        now_s
    } else {
        now_s.saturating_add(step - rest)
    }
}

/// Source buckets of one series and tier as the history file holds them, oldest first, as
/// `(avg, max)` pairs. The first bucket starts at `window.first`. A gap or a bucket before
/// the epoch is `(NaN, NaN)`. A read error is returned, never turned into values.
fn file_buckets(
    store: &HistoryStore,
    series: &str,
    window: &Window,
) -> io::Result<Vec<(f32, f32)>> {
    let step = i64::from(window.step_s);
    let count = window.count as usize;
    let mut out = vec![(f32::NAN, f32::NAN); count];

    // Buckets before the epoch do not exist, so only the rest is read from the file.
    let lead = usize::try_from((-window.first).max(0) / step)
        .unwrap_or(count)
        .min(count);
    if lead < count {
        let start = (window.first + lead as i64 * step) as u64;
        let read = store
            .file()
            .read_buckets(series, window.tier, start, count - lead)?;
        for (slot, value) in out[lead..].iter_mut().zip(read) {
            if let Some(pair) = value {
                *slot = pair;
            }
        }
    }
    Ok(out)
}

/// Lays the buckets still in memory over the file buckets: first the completed buckets
/// that wait for a flush, then the open bucket, which is the newest of all.
fn overlay_memory(store: &HistoryStore, series: &str, window: &Window, source: &mut [(f32, f32)]) {
    let step = i64::from(window.step_s);
    let count = window.count as usize;
    for (start, avg, max) in store.peek_pending(series, window.tier) {
        if let Some(index) = slot_of(start, window.first, step, count) {
            source[index] = (avg, max);
        }
    }
    if let Some((start, avg, max)) = store.current_partial(series, window.tier) {
        if let Some(index) = slot_of(start, window.first, step, count) {
            source[index] = (avg, max);
        }
    }
}

/// Index of the source bucket that starts at `start_s`, if it lies in the window.
fn slot_of(start_s: u64, first: i64, step: i64, count: usize) -> Option<usize> {
    let start = i64::try_from(start_s).ok()?;
    let offset = start.checked_sub(first)?;
    if offset < 0 || offset % step != 0 {
        return None;
    }
    let index = usize::try_from(offset / step).ok()?;
    (index < count).then_some(index)
}

/// Downsamples source buckets into `bars` bars. Bar `b` covers the source buckets from
/// `b * n / bars` up to `(b + 1) * n / bars`, and at least one, so every bar has a source.
fn downsample(source: &[(f32, f32)], bars: usize) -> Vec<(f32, f32)> {
    let count = source.len() as u64;
    let bar_count = bars as u64;
    (0..bar_count)
        .map(|bar| {
            let from = (bar * count / bar_count) as usize;
            let to = ((bar + 1) * count / bar_count).max(from as u64 + 1) as usize;
            aggregate(&source[from..to])
        })
        .collect()
}

/// Average of the valid source averages (equal weights) and the maximum of their maxima.
/// Both are NaN when no source bucket is valid.
fn aggregate(buckets: &[(f32, f32)]) -> (f32, f32) {
    let mut sum = 0.0f64;
    let mut valid = 0u32;
    let mut peak = f32::NAN;
    for &(avg, max) in buckets {
        if avg.is_nan() {
            continue;
        }
        sum += f64::from(avg);
        valid += 1;
        peak = peak.max(max);
    }
    if valid == 0 {
        (f32::NAN, f32::NAN)
    } else {
        ((sum / f64::from(valid)) as f32, peak)
    }
}

/// Reads a little-endian `u32` at `at`. The caller checks the bounds.
fn le_u32(bytes: &[u8], at: usize) -> u32 {
    u32::from_le_bytes(bytes[at..at + 4].try_into().expect("four bytes"))
}

/// Reads a little-endian `f32` at `at`. The caller checks the bounds.
fn f32_at(bytes: &[u8], at: usize) -> f32 {
    f32::from_bits(le_u32(bytes, at))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::catalog;
    use std::fs;
    use std::path::{Path, PathBuf};
    use std::time::Instant;

    /// A multiple of 3600 s, so every tier has a bucket starting exactly here.
    const BASE: i64 = 1_800_000_000;
    const CPU: &str = catalog::SERIES_CPU_USER;
    const MEM: &str = catalog::SERIES_MEM_USED;

    struct TempDir(PathBuf);

    impl TempDir {
        fn new(name: &str) -> Self {
            let dir =
                std::env::temp_dir().join(format!("vitalis-query-{name}-{}", std::process::id()));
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

    fn open(dir: &TempDir) -> HistoryStore {
        HistoryStore::open(dir.path(), BASE as u64)
            .expect("open store")
            .0
    }

    /// Records one sample per bucket: `values[k]` at the start of bucket `k`.
    fn record_buckets(
        store: &mut HistoryStore,
        series: &str,
        first_s: i64,
        step_s: i64,
        values: &[f32],
    ) {
        for (k, &value) in values.iter().enumerate() {
            store.record(series, first_s + k as i64 * step_s, value);
        }
    }

    fn decode_ok(bytes: &[u8]) -> QueryResult {
        decode(bytes).expect("valid response")
    }

    fn at_i64(bytes: &[u8], at: usize) -> i64 {
        i64::from_le_bytes(bytes[at..at + 8].try_into().expect("eight bytes"))
    }

    #[test]
    fn range_selects_the_smallest_tier_whose_ring_covers_it() {
        assert_eq!(choose_tier(3_600), 0, "1 h");
        assert_eq!(choose_tier(21_600), 1, "6 h");
        assert_eq!(choose_tier(43_200), 1, "12 h");
        assert_eq!(choose_tier(86_400), 1, "24 h");
        assert_eq!(choose_tier(604_800), 2, "7 days");
        assert_eq!(choose_tier(1), 0);
        assert_eq!(choose_tier(0), 0);
        assert_eq!(choose_tier(1_000), 0);
        assert_eq!(choose_tier(3_601), 1);
        assert_eq!(choose_tier(5_000), 1);
        assert_eq!(choose_tier(86_401), 2);
        assert_eq!(choose_tier(604_801), 2, "above 7 days is clamped");
        assert_eq!(choose_tier(u32::MAX), 2);
    }

    #[test]
    fn window_ends_at_now_rounded_up_to_the_tier_step() {
        let dir = TempDir::new("window-end");
        let store = open(&dir);
        // Ten-second buckets, now 5 s past a boundary: the window ends at the next one.
        let r = decode_ok(&query(&store, &[CPU], 3_600, 360, BASE + 3_605));
        assert_eq!(r.start_wall_ms, (BASE + 10) * 1_000);
        assert_eq!(r.step_ms, 10_000);
        // An odd range covers whole buckets: 1 001 s is 101 of them, a 1 010 s window.
        let r = decode_ok(&query(&store, &[CPU], 1_001, 101, BASE + 1_005));
        assert_eq!(r.start_wall_ms, BASE * 1_000);
        assert_eq!(r.step_ms, 10_000);
    }

    #[test]
    fn more_source_buckets_than_bars_are_averaged_and_maxed_per_bar() {
        let dir = TempDir::new("downsample-more");
        let mut store = open(&dir);
        let values: Vec<f32> = (0..360).map(|k| k as f32).collect();
        record_buckets(&mut store, CPU, BASE, 10, &values);
        // One hour in 12 bars: 30 ten-second buckets per bar, values 30b .. 30b + 29.
        let r = decode_ok(&query(&store, &[CPU], 3_600, 12, BASE + 3_600));
        assert_eq!(r.bars, 12);
        assert_eq!(r.step_ms, 300_000);
        for (bar, (&avg, &max)) in r.avg[0].iter().zip(&r.max[0]).enumerate() {
            let first = 30 * bar as u32;
            assert_eq!(avg, first as f32 + 14.5, "avg of bar {bar}");
            assert_eq!(max, (first + 29) as f32, "max of bar {bar}");
        }
    }

    #[test]
    fn fewer_source_buckets_than_bars_take_the_bucket_at_each_bar_start() {
        let dir = TempDir::new("downsample-fewer");
        let mut store = open(&dir);
        // 30 s holds three buckets; five bars start at buckets 0, 0.6, 1.2, 1.8 and 2.4.
        record_buckets(&mut store, CPU, BASE, 10, &[10.0, 20.0, 30.0]);
        let r = decode_ok(&query(&store, &[CPU], 30, 5, BASE + 30));
        assert_eq!(r.step_ms, 6_000);
        assert_eq!(r.avg[0], vec![10.0, 10.0, 20.0, 20.0, 30.0]);
        assert_eq!(r.max[0], vec![10.0, 10.0, 20.0, 20.0, 30.0]);
    }

    #[test]
    fn period_peak_is_the_largest_bar_maximum_and_nan_without_data() {
        let dir = TempDir::new("peak");
        let mut store = open(&dir);
        let mut values = vec![1.0f32; 360];
        values[100] = 50.0;
        values[200] = 7.0;
        record_buckets(&mut store, CPU, BASE, 10, &values);
        let r = decode_ok(&query(&store, &[CPU, MEM], 3_600, 12, BASE + 3_600));
        assert_eq!(r.peaks[0], 50.0);
        assert!(r.peaks[1].is_nan(), "a series without data has no peak");
    }

    #[test]
    fn unflushed_pending_buckets_merge_with_flushed_ones() {
        let dir = TempDir::new("merge");
        let mut store = open(&dir);
        let values: Vec<f32> = (0..200).map(|k| k as f32 + 1.0).collect();
        record_buckets(&mut store, CPU, BASE, 10, &values[..100]);
        store.flush(BASE + 1_000).expect("flush first half");
        assert_eq!(store.pending_len(), 0);
        record_buckets(&mut store, CPU, BASE + 1_000, 10, &values[100..]);
        assert!(store.pending_len() > 0, "the second half is still pending");

        let before = query(&store, &[CPU], 2_000, 200, BASE + 2_000);
        store.flush(BASE + 2_000).expect("flush second half");
        let after = query(&store, &[CPU], 2_000, 200, BASE + 2_000);
        assert_eq!(before, after, "pending and flushed buckets read the same");

        let r = decode_ok(&after);
        assert_eq!(r.step_ms, 10_000);
        for (bar, &avg) in r.avg[0].iter().enumerate() {
            assert_eq!(avg, bar as f32 + 1.0, "bar {bar}");
        }
    }

    #[test]
    fn completed_bucket_replaces_the_snapshot_written_at_close() {
        let dir = TempDir::new("snapshot");
        {
            let mut store = open(&dir);
            record_buckets(&mut store, CPU, BASE, 10, &[1.0, 2.0, 3.0]);
            // Bucket BASE + 20 is still open and is written as a snapshot.
            store.close(BASE + 25).expect("close");
        }
        let (mut store, _) = HistoryStore::open(dir.path(), (BASE + 30) as u64).expect("reopen");
        // The new session completes that bucket with one sample of 9.
        store.record(CPU, BASE + 22, 9.0);
        store.record(CPU, BASE + 30, 0.0);
        let r = decode_ok(&query(&store, &[CPU], 30, 3, BASE + 30));
        assert_eq!(r.avg[0], vec![1.0, 2.0, 9.0]);
        assert_eq!(r.max[0], vec![1.0, 2.0, 9.0]);
    }

    #[test]
    fn seven_day_range_is_served_from_tier_two_before_any_flush() {
        let dir = TempDir::new("seven-days");
        let mut store = open(&dir);
        // Twelve hours of samples every 10 minutes before BASE, held in memory only.
        record_buckets(&mut store, CPU, BASE - 43_200, 600, &[5.0f32; 72]);
        let before = query(&store, &[CPU], 604_800, 7, BASE);
        let r = decode_ok(&before);
        assert_eq!(r.step_ms, 86_400_000, "one day per bar");
        assert_eq!(r.start_wall_ms, (BASE - 604_800) * 1_000);
        assert!(r.avg[0][..6].iter().all(|v| v.is_nan()));
        assert_eq!(r.avg[0][6], 5.0);
        assert_eq!(r.max[0][6], 5.0);
        assert_eq!(r.peaks[0], 5.0);

        store.flush(BASE).expect("flush");
        let after = query(&store, &[CPU], 604_800, 7, BASE);
        assert_eq!(before, after);
    }

    #[test]
    fn ranges_above_seven_days_are_clamped_to_seven_days() {
        let dir = TempDir::new("clamp");
        let store = open(&dir);
        let clamped = query(&store, &[CPU], u32::MAX, 7, BASE);
        assert_eq!(clamped, query(&store, &[CPU], 604_800, 7, BASE));
        assert_eq!(decode_ok(&clamped).start_wall_ms, (BASE - 604_800) * 1_000);
    }

    #[test]
    fn gap_buckets_from_a_pause_stay_nan() {
        let dir = TempDir::new("gaps");
        let mut store = open(&dir);
        record_buckets(&mut store, CPU, BASE, 10, &[2.0f32; 5]);
        // Paused at BASE + 50; the sample at BASE + 80 makes buckets 5 to 7 gaps.
        store.mark_gap(BASE + 50);
        store.record(CPU, BASE + 80, 6.0);
        let r = decode_ok(&query(&store, &[CPU], 90, 9, BASE + 90));
        let avg = &r.avg[0];
        assert!(avg[..5].iter().all(|&v| v == 2.0));
        assert!(avg[5..8].iter().all(|v| v.is_nan()));
        assert_eq!(avg[8], 6.0);
        assert!(r.max[0][5..8].iter().all(|v| v.is_nan()));
        assert_eq!(r.peaks[0], 6.0);
    }

    #[test]
    fn empty_store_and_unknown_series_read_as_all_gaps() {
        let dir = TempDir::new("empty");
        let store = open(&dir);
        let bytes = query(&store, &[CPU, "no.such.series"], 3_600, 4, BASE + 3_600);
        assert_eq!(bytes.len(), HEADER_LEN + 2 * (4 * 8 + 12));
        let r = decode_ok(&bytes);
        assert_eq!((r.bars, r.series, r.step_ms), (4, 2, 900_000));
        assert_eq!(r.start_wall_ms, BASE * 1_000);
        for row in r.avg.iter().chain(r.max.iter()) {
            assert!(row.iter().all(|v| v.is_nan()));
        }
        assert!(r.peaks.iter().all(|v| v.is_nan()));
        assert!(r.mins.iter().all(|v| v.is_nan()));
        assert!(r.means.iter().all(|v| v.is_nan()));

        let none = query(&store, &[], 3_600, 4, BASE + 3_600);
        assert_eq!(none.len(), HEADER_LEN);
        assert_eq!(decode_ok(&none).series, 0);
    }

    #[test]
    fn bytes_follow_the_contract_layout() {
        let dir = TempDir::new("layout");
        let mut store = open(&dir);
        record_buckets(&mut store, CPU, BASE, 10, &[2.0, 4.0, 8.0]);
        let bytes = query(&store, &[CPU, MEM], 30, 3, BASE + 30);
        assert_eq!(bytes.len(), HEADER_LEN + 2 * (3 * 8 + 12));
        assert_eq!(le_u32(&bytes, 0), 3, "bars");
        assert_eq!(le_u32(&bytes, 4), 2, "series");
        assert_eq!(at_i64(&bytes, 8), BASE * 1_000, "start_wall_ms");
        assert_eq!(le_u32(&bytes, 16), 10_000, "step_ms");
        assert_eq!(le_u32(&bytes, 20), 1, "flags: statistics present");

        // Series 0 from byte 24: avg, max of each bar.
        assert_eq!(f32_at(&bytes, 24), 2.0);
        assert_eq!(f32_at(&bytes, 28), 2.0);
        assert_eq!(f32_at(&bytes, 32), 4.0);
        assert_eq!(f32_at(&bytes, 36), 4.0);
        assert_eq!(f32_at(&bytes, 40), 8.0);
        assert_eq!(f32_at(&bytes, 44), 8.0);
        // Series 1 has no data: six NaN values from byte 48.
        for at in (48..72).step_by(4) {
            assert!(f32_at(&bytes, at).is_nan(), "byte {at}");
        }
        // One peak per series after the blocks.
        assert_eq!(f32_at(&bytes, 72), 8.0);
        assert!(f32_at(&bytes, 76).is_nan());
        // Then one period minimum per series, then one period average per series.
        assert_eq!(f32_at(&bytes, 80), 2.0);
        assert!(f32_at(&bytes, 84).is_nan());
        assert_eq!(f32_at(&bytes, 88), (2.0 + 4.0 + 8.0) / 3.0);
        assert!(f32_at(&bytes, 92).is_nan());
        assert_eq!(bytes.len(), 96);
    }

    #[test]
    fn the_header_sets_the_statistics_flag_and_the_size_follows_the_formula() {
        let dir = TempDir::new("flags");
        let mut store = open(&dir);
        record_buckets(&mut store, CPU, BASE, 10, &[1.0, 2.0]);
        for (series, bars) in [(0usize, 1u32), (1, 4), (3, 12), (5, 360)] {
            let keys: Vec<&str> = [CPU, MEM, "a.b", "c.d", "e.f"]
                .into_iter()
                .cycle()
                .take(series)
                .collect();
            let bytes = query(&store, &keys, 3_600, bars, BASE + 3_600);
            assert_eq!(
                bytes.len(),
                24 + series * (bars as usize * 8 + 12),
                "{series} series, {bars} bars"
            );
            assert_eq!(le_u32(&bytes, 20) & 1, 1, "bit 0 of flags");
            let r = decode_ok(&bytes);
            assert_eq!(r.flags & FLAG_STATS, FLAG_STATS);
            assert_eq!(
                (r.peaks.len(), r.mins.len(), r.means.len()),
                (series, series, series)
            );
        }
    }

    #[test]
    fn decode_rejects_a_reply_without_the_statistics_flag() {
        let dir = TempDir::new("no-flag");
        let store = open(&dir);
        let mut bytes = query(&store, &[CPU], 3_600, 4, BASE + 3_600);
        bytes[20..24].copy_from_slice(&0u32.to_le_bytes());
        assert!(decode(&bytes).is_err());
    }

    #[test]
    fn period_min_is_the_lowest_finite_source_bucket_average_in_the_window() {
        let dir = TempDir::new("period-min");
        let mut store = open(&dir);
        // 360 source buckets in 6 bars: the lowest bucket (0.5) sits inside a bar whose own
        // average is far above it, so the minimum is not the lowest bar average.
        let mut values = vec![10.0f32; 360];
        values[100] = 0.5;
        values[250] = 3.0;
        record_buckets(&mut store, CPU, BASE, 10, &values);
        let r = decode_ok(&query(&store, &[CPU, MEM], 3_600, 6, BASE + 3_600));
        assert_eq!(r.mins[0], 0.5);
        assert!(r.avg[0].iter().all(|&bar| bar > 0.5));
        assert!(r.mins[1].is_nan(), "a series without data has no minimum");
    }

    #[test]
    fn period_min_and_avg_use_the_coarse_tier_buckets() {
        let dir = TempDir::new("period-coarse");
        let mut store = open(&dir);
        // 24 h is served by the one-minute tier: 1,440 source buckets, one sample each. One of
        // them is 0.5 and the others are 10, so the minimum is that bucket and not a bar average.
        let mut values = vec![10.0f32; 1_440];
        values[700] = 0.5;
        record_buckets(&mut store, CPU, BASE, 60, &values);
        store.flush(BASE + 86_400).expect("flush");
        let r = decode_ok(&query(&store, &[CPU], 86_400, 24, BASE + 86_400));
        assert_eq!(r.step_ms, 3_600_000, "24 bars of one hour");
        assert_eq!(r.mins[0], 0.5);
        assert!(r.avg[0].iter().all(|&bar| bar > 0.5));
        let expected = (1_439.0f32 * 10.0 + 0.5) / 1_440.0;
        assert!(
            (r.means[0] - expected).abs() < 1e-3,
            "mean {} expected {expected}",
            r.means[0]
        );
        assert_eq!(r.peaks[0], 10.0);
    }

    #[test]
    fn period_stats_ignore_gaps_and_do_not_depend_on_the_bar_count() {
        let dir = TempDir::new("period-min-gaps");
        let mut store = open(&dir);
        record_buckets(&mut store, CPU, BASE, 10, &[4.0, 9.0]);
        // Paused at BASE + 20, resumed at BASE + 50: buckets 2 to 4 are gaps.
        store.mark_gap(BASE + 20);
        store.record(CPU, BASE + 50, 7.0);
        store.record(CPU, BASE + 60, 7.0);
        // Nine bars over six source buckets still report the source-bucket statistics.
        let r = decode_ok(&query(&store, &[CPU], 60, 9, BASE + 60));
        assert_eq!(r.mins[0], 4.0);
        assert_eq!(r.means[0], (4.0 + 9.0 + 7.0) / 3.0);
    }

    #[test]
    fn period_avg_is_the_mean_of_the_finite_source_bucket_averages_in_the_window() {
        let dir = TempDir::new("period-avg");
        let mut store = open(&dir);
        let values: Vec<f32> = (0..360).map(|k| k as f32).collect();
        record_buckets(&mut store, CPU, BASE, 10, &values);
        // One bar over the hour: its own average equals the period average.
        let r = decode_ok(&query(&store, &[CPU], 3_600, 1, BASE + 3_600));
        assert_eq!(r.means[0], 179.5);
        assert_eq!(r.avg[0][0], 179.5);
        // Twelve bars average the same buckets, so the period average does not change.
        let r = decode_ok(&query(&store, &[CPU], 3_600, 12, BASE + 3_600));
        assert_eq!(r.means[0], 179.5);
        assert_eq!(r.mins[0], 0.0);
    }

    #[test]
    fn period_stats_weigh_each_source_bucket_equally_and_cover_only_the_window() {
        let dir = TempDir::new("period-window");
        let mut store = open(&dir);
        // Samples before the window must not count: record 10 buckets of 100 before the
        // one-minute window and 6 buckets of 2 inside it.
        record_buckets(&mut store, CPU, BASE - 100, 10, &[100.0; 10]);
        record_buckets(&mut store, CPU, BASE, 10, &[2.0, 2.0, 2.0, 2.0, 2.0, 8.0]);
        store.record(CPU, BASE + 60, 8.0);
        let r = decode_ok(&query(&store, &[CPU], 60, 6, BASE + 60));
        assert_eq!(r.mins[0], 2.0);
        assert_eq!(r.means[0], (5.0 * 2.0 + 8.0) / 6.0);
    }

    #[test]
    fn period_min_and_avg_are_nan_for_an_empty_window() {
        let dir = TempDir::new("period-empty");
        let mut store = open(&dir);
        // Data exists, but long before the one-hour window.
        record_buckets(&mut store, CPU, BASE - 40_000, 10, &[5.0; 10]);
        store.flush(BASE - 30_000).expect("flush");
        let r = decode_ok(&query(&store, &[CPU, MEM], 3_600, 6, BASE));
        for series in 0..2 {
            assert!(r.mins[series].is_nan(), "min of series {series}");
            assert!(r.means[series].is_nan(), "avg of series {series}");
            assert!(r.peaks[series].is_nan(), "peak of series {series}");
        }
    }

    #[test]
    fn bars_are_clamped_to_one_through_two_thousand() {
        let dir = TempDir::new("bars-clamp");
        let store = open(&dir);
        assert_eq!(decode_ok(&query(&store, &[CPU], 3_600, 0, BASE)).bars, 1);
        assert_eq!(
            decode_ok(&query(&store, &[CPU], 3_600, 5_000, BASE)).bars,
            2_000
        );
    }

    #[test]
    fn seven_day_query_over_ten_series_and_600_bars_is_fast() {
        let dir = TempDir::new("timing");
        let mut store = open(&dir);
        let keys: Vec<String> = (0..10)
            .map(|i| catalog::series_disk(&format!("d{i}"), "used"))
            .collect();
        for key in &keys {
            record_buckets(
                &mut store,
                key.as_str(),
                BASE - 604_800,
                600,
                &[1.0f32; 1008],
            );
        }
        store.flush(BASE).expect("flush");

        let names: Vec<&str> = keys.iter().map(String::as_str).collect();
        let started = Instant::now();
        let bytes = query(&store, &names, 604_800, 600, BASE);
        let elapsed = started.elapsed();
        // The release target is 50 ms; debug builds get 500 ms.
        let limit_ms = if cfg!(debug_assertions) { 500 } else { 50 };
        assert!(
            elapsed.as_millis() < limit_ms,
            "query took {elapsed:?}, limit {limit_ms} ms"
        );

        let r = decode_ok(&bytes);
        assert_eq!((r.bars, r.series), (600, 10));
        assert!(r.avg.iter().all(|row| row.iter().all(|&v| v == 1.0)));
    }

    #[test]
    fn decode_rejects_bytes_of_the_wrong_length() {
        let dir = TempDir::new("decode");
        let store = open(&dir);
        let bytes = query(&store, &[CPU], 3_600, 4, BASE + 3_600);
        assert!(decode(&bytes).is_ok());
        assert!(decode(&bytes[..bytes.len() - 1]).is_err());
        assert!(decode(&bytes[..10]).is_err());
        let mut longer = bytes.clone();
        longer.push(0);
        assert!(decode(&longer).is_err());
    }

    /// Records two samples of CPU, so that its first bucket is completed and written at the
    /// flush, and replaces the history file by a folder. Every read of the file then fails.
    fn store_with_unreadable_file(dir: &TempDir) -> HistoryStore {
        let mut store = open(dir);
        record_buckets(&mut store, CPU, BASE, 10, &[1.0, 1.0]);
        store
            .flush(BASE + 10)
            .expect("flush, so that CPU is in the file");
        let path = dir.path().join(crate::history::file::HISTORY_FILE);
        fs::remove_file(&path).expect("remove the history file");
        fs::create_dir(&path).expect("create a folder in its place");
        store
    }

    #[test]
    fn history_read_error_is_reported_by_query_checked() {
        let dir = TempDir::new("read-error");
        let store = store_with_unreadable_file(&dir);
        assert!(query_checked(&store, &[CPU], 3_600, 4, BASE + 3_600).is_err());
    }

    #[test]
    fn query_reads_an_unreadable_file_part_as_gaps_and_keeps_the_memory_part() {
        let dir = TempDir::new("read-gaps");
        let store = store_with_unreadable_file(&dir);
        // The bucket of BASE is on disk and cannot be read, so it is a gap. The open bucket
        // of BASE + 10 is still in memory, so it shows.
        let bytes = query(&store, &[CPU], 3_600, 4, BASE + 3_600);
        assert_eq!(bytes.len(), HEADER_LEN + 4 * 8 + 12);
        let r = decode_ok(&bytes);
        assert_eq!(r.avg[0][0], 1.0);
        assert_eq!(r.mins[0], 1.0);
        assert_eq!(r.means[0], 1.0);
        assert!(r.avg[0][1..].iter().all(|v| v.is_nan()));
    }

    #[test]
    fn a_window_that_starts_before_the_epoch_reads_only_the_buckets_after_it() {
        let dir = TempDir::new("before-epoch");
        let mut store = open(&dir);
        // Buckets at 0, 10 and 20 seconds after the epoch. The hour that ends at 30 s starts at
        // -3 570 s, so its first 357 buckets lie before the epoch and read as gaps.
        record_buckets(&mut store, CPU, 0, 10, &[1.0, 2.0, 3.0]);
        store
            .flush(30)
            .expect("flush the first two buckets into the file");
        let r = decode_ok(&query(&store, &[CPU], 3_600, 360, 30));
        assert_eq!(r.start_wall_ms, -3_570_000);
        assert!(r.avg[0][..357].iter().all(|v| v.is_nan()));
        assert_eq!(r.avg[0][357..].to_vec(), vec![1.0, 2.0, 3.0]);
    }
}
