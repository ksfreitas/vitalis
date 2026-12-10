//! Crash, damage and restart tests for the persistent history (T044, US-009).
//!
//! They cover the spec's edge case "the app is killed" and the checks SC-003, SC-010 and
//! FR-022c, through the public API of `vitalis_core::history::{file, store, query}` only.
//! Time is a parameter: every call passes its own Unix seconds, so nothing sleeps. A crash is
//! a store dropped without `close`, which is what a killed process leaves behind. Each test
//! works in a unique folder under the system temp directory and removes it, even after a
//! failed assertion. Each test names the rule it checks.

use std::collections::BTreeMap;
use std::fs;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

use vitalis_core::catalog;
use vitalis_core::history::file::{
    BucketWrite, HistoryFile, HISTORY_FILE, TIER_SLOTS, TIER_STEPS_S,
};
use vitalis_core::history::query::{decode, query};
use vitalis_core::history::store::HistoryStore;

/// A multiple of 600 s, so a bucket of every tier starts exactly here.
const BASE: i64 = 1_800_000_000;
const DAY_S: i64 = 24 * 60 * 60;
/// Bytes of the file header and of one record.
const HEADER_LEN: usize = 64;
const RECORD_LEN: usize = 12;
/// Records of one series block, all tiers together, and the block size in bytes.
const RECORDS_PER_SERIES: usize = (TIER_SLOTS[0] + TIER_SLOTS[1] + TIER_SLOTS[2]) as usize;
const BLOCK_LEN: usize = RECORDS_PER_SERIES * RECORD_LEN;
/// Series of the populated file used by the damage tests.
const KEYS: [&str; 2] = [catalog::SERIES_CPU_USER, catalog::SERIES_MEM_USED];
/// Pending buckets allowed per series between two flushes. In 300 s at most 31 ten-second,
/// 6 one-minute and 1 ten-minute bucket complete, so 38 is the real bound; 40 leaves a margin.
const PENDING_PER_SERIES: usize = 40;
/// Clock of every reopen after damage or a crash in the damage tests.
const REOPEN_S: i64 = BASE + 3_600;

/// Values written by the populated file: (series index in `KEYS`, tier, bucket start) to
/// (avg, max), or `None` for a gap written as NaN.
type Expected = BTreeMap<(usize, usize, u64), Option<(f32, f32)>>;

/// Where one flipped byte landed inside the series data.
#[derive(Debug, Clone, Copy)]
struct Hit {
    series: usize,
    tier: usize,
    slot: u64,
    /// True when the flip is in the stamp, false when it is in the avg or the max.
    stamp: bool,
}

/// A unique folder under the system temp directory, removed on drop.
struct TempDir(PathBuf);

impl TempDir {
    fn new(name: &str) -> Self {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map_or(0, |d| d.as_nanos());
        let dir = std::env::temp_dir().join(format!(
            "vitalis-history-crash-{name}-{}-{nanos}",
            std::process::id()
        ));
        fs::create_dir_all(&dir).expect("create test dir");
        Self(dir)
    }

    fn path(&self) -> &Path {
        &self.0
    }

    /// `history.vtr` in the folder.
    fn file(&self) -> PathBuf {
        self.0.join(HISTORY_FILE)
    }

    /// The file that a damaged history is moved to.
    fn corrupt_file(&self) -> PathBuf {
        self.0.join(format!("{HISTORY_FILE}.corrupt"))
    }
}

impl Drop for TempDir {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

/// Deterministic pseudo-random numbers: a 64-bit linear congruential generator with a fixed seed.
struct Lcg(u64);

impl Lcg {
    fn next_u64(&mut self) -> u64 {
        self.0 = self
            .0
            .wrapping_mul(6_364_136_223_846_793_005)
            .wrapping_add(1_442_695_040_888_963_407);
        self.0 >> 33
    }

    /// A value in `0..bound`, for `bound` above zero.
    fn below(&mut self, bound: u64) -> u64 {
        self.next_u64() % bound
    }
}

/// Sample value of the restart and stale tests: constant over each 10-minute block, so every
/// tier aggregates it to the same number.
fn block_value(t: i64) -> f32 {
    ((t / 600) % 1000) as f32
}

/// Sample value of the crash test: constant over each ten-second bucket.
fn bucket_value(t: i64) -> f32 {
    ((t / 10) % 1000) as f32
}

/// Value written by `populate` for the bucket of `series` in `tier` starting at `start_s`.
/// Distinct for every bucket, so a number read from the wrong place shows up.
fn written_value(series: usize, tier: usize, start_s: u64) -> (f32, f32) {
    let k = (start_s / u64::from(TIER_STEPS_S[tier])) % 997;
    let avg = 1000.0 * tier as f32 + 100.0 * series as f32 + k as f32 + 0.5;
    (avg, avg + 2.0)
}

/// Average and maximum of the `bucket_value` samples in `[start_s, start_s + span_s)`.
fn sample_stats(start_s: i64, span_s: i64) -> (f32, f32) {
    let values: Vec<f32> = (start_s..start_s + span_s).map(bucket_value).collect();
    let sum: f64 = values.iter().map(|&v| f64::from(v)).sum();
    let max = values.iter().copied().fold(f32::NEG_INFINITY, f32::max);
    ((sum / values.len() as f64) as f32, max)
}

/// Bit-exact comparison of two (avg, max) pairs.
fn same_bits(a: (f32, f32), b: (f32, f32)) -> bool {
    a.0.to_bits() == b.0.to_bits() && a.1.to_bits() == b.1.to_bits()
}

/// Opens (creating it if needed) a store in `dir` with `now_s` as the clock.
fn open_store(dir: &Path, now_s: i64) -> HistoryStore {
    HistoryStore::open(dir, now_s as u64)
        .expect("open history store")
        .0
}

/// Opens a folder that may hold a damaged file: the flag says whether it was moved aside.
fn reopen_damaged(dir: &Path) -> (HistoryStore, bool) {
    HistoryStore::open(dir, REOPEN_S as u64).expect("opening a damaged file must not fail")
}

/// Records `value(t)` for every key once per second over `from..to`, flushing on the store's
/// own five-minute schedule. The store is left open.
fn run_second_by_second(
    store: &mut HistoryStore,
    keys: &[&str],
    from: i64,
    to: i64,
    value: impl Fn(i64) -> f32,
) {
    for t in from..to {
        for key in keys {
            store.record(key, t, value(t));
        }
        if store.should_flush(t) {
            store.flush(t).expect("periodic flush");
        }
    }
}

/// The 20 series of the seven-day run: the 15 static ones and 5 disks.
fn twenty_keys() -> Vec<String> {
    let mut keys: Vec<String> = catalog::all_static_series()
        .into_iter()
        .map(|key| key.to_owned())
        .collect();
    keys.extend((0..5).map(|i| catalog::series_disk(&format!("d{i}"), "used")));
    keys
}

/// Index of the first record of `tier` inside a series block; the earlier tiers come first.
fn tier_first_record(tier: usize) -> usize {
    TIER_SLOTS[..tier].iter().map(|&slots| slots as usize).sum()
}

/// Ring slot of the bucket that starts at `start_s` in `tier`.
fn slot_of(start_s: u64, tier: usize) -> u64 {
    (start_s / u64::from(TIER_STEPS_S[tier])) % u64::from(TIER_SLOTS[tier])
}

/// Byte offset of the record of `series`, `tier` and `slot` in the file.
fn record_offset(entries: &[(String, usize)], series: usize, tier: usize, slot: u64) -> usize {
    entries[series].1 + (tier_first_record(tier) + slot as usize) * RECORD_LEN
}

/// Keys and block offsets of a history file, read from its index as `file.rs` lays it out.
/// The test parses the bytes itself rather than reusing the crate's private parser.
fn index_entries(bytes: &[u8]) -> Vec<(String, usize)> {
    let count = u32::from_le_bytes(bytes[8..12].try_into().expect("four bytes")) as usize;
    let mut at = HEADER_LEN;
    let mut entries = Vec::with_capacity(count);
    for _ in 0..count {
        let len = u16::from_le_bytes([bytes[at], bytes[at + 1]]) as usize;
        let key = String::from_utf8(bytes[at + 2..at + 2 + len].to_vec()).expect("UTF-8 key");
        let offset = u64::from_le_bytes(
            bytes[at + 2 + len..at + 10 + len]
                .try_into()
                .expect("eight bytes"),
        );
        entries.push((key, offset as usize));
        at += 10 + len;
    }
    entries
}

/// Writes the populated file: two series, buckets in all three tiers and one NaN gap. Returns
/// what was written.
fn populate(dir: &Path) -> Expected {
    let mut file = HistoryFile::open(dir, BASE as u64)
        .expect("open history")
        .file;
    for key in KEYS {
        file.ensure_series(key).expect("add series");
    }
    let mut expected = Expected::new();
    let mut batch = Vec::new();
    for (series, key) in KEYS.iter().enumerate() {
        for (tier, buckets) in [(0usize, 30u64), (1, 10), (2, 5)] {
            let step = u64::from(TIER_STEPS_S[tier]);
            for k in 0..buckets {
                let start = BASE as u64 + k * step;
                let (avg, max) = written_value(series, tier, start);
                expected.insert((series, tier, start), Some((avg, max)));
                batch.push(BucketWrite {
                    series: (*key).to_owned(),
                    tier,
                    bucket_start_s: start,
                    avg,
                    max,
                });
            }
        }
    }
    // A pause written as NaN: it must read back as a gap, never as a number.
    let pause = BASE as u64 + 300;
    expected.insert((1, 0, pause), None);
    batch.push(BucketWrite {
        series: KEYS[1].to_owned(),
        tier: 0,
        bucket_start_s: pause,
        avg: f32::NAN,
        max: f32::NAN,
    });
    file.write_buckets(&batch).expect("write buckets");
    expected
}

/// Start of the newest bucket the populated file wrote, in any series or tier.
fn newest_written_s(expected: &Expected) -> u64 {
    expected
        .keys()
        .map(|&(_, _, start)| start)
        .max()
        .expect("the populated file wrote buckets")
}

/// The avg and max stored in the record at byte `at`, whatever its stamp says.
fn record_pair(bytes: &[u8], at: usize) -> (f32, f32) {
    let word = |from: usize| {
        f32::from_bits(u32::from_le_bytes(
            bytes[from..from + 4].try_into().expect("four bytes"),
        ))
    };
    (word(at + 4), word(at + 8))
}

/// Locates byte `pos` of the populated file. `None` means the header or the index.
fn locate(entries: &[(String, usize)], data_start: usize, pos: usize) -> Option<Hit> {
    if pos < data_start {
        return None;
    }
    let series = entries
        .iter()
        .position(|(_, offset)| (*offset..*offset + BLOCK_LEN).contains(&pos))
        .expect("a series data byte lies in a block");
    let within = pos - entries[series].1;
    let record = within / RECORD_LEN;
    let tier = (0..TIER_SLOTS.len())
        .rev()
        .find(|&tier| record >= tier_first_record(tier))
        .expect("tier 0 starts at record 0");
    Some(Hit {
        series,
        tier,
        slot: (record - tier_first_record(tier)) as u64,
        stamp: within % RECORD_LEN < 4,
    })
}

/// Checks one bucket against what was written. `got` is what the file returned. A gap is
/// always allowed. A value must be exactly the written one, and a bucket that was never
/// written must not read back a value at all.
///
/// A flip in the stamp must read as a gap. A flip in the avg or the max changes a number that
/// the format does not check (there is no CRC per record), so such a bucket is only checked
/// for not panicking.
fn check_bucket(
    expected: &Expected,
    hit: Option<Hit>,
    key: (usize, usize, u64),
    got: Option<(f32, f32)>,
) {
    let (series, tier, start) = key;
    let flipped_here =
        hit.filter(|h| h.series == series && h.tier == tier && h.slot == slot_of(start, tier));
    match flipped_here {
        Some(h) if h.stamp => assert!(
            got.is_none(),
            "{key:?}: a flipped stamp must read as a gap, read {got:?}"
        ),
        Some(_) => {}
        None => {
            let Some(value) = got else { return };
            let want = expected.get(&key).copied().flatten();
            assert!(
                want.is_some_and(|w| same_bits(w, value)),
                "{key:?}: read {value:?}, written {want:?}"
            );
        }
    }
}

/// Reads every ring of every series from `BASE` and checks each bucket with `check_bucket`.
fn assert_only_written_values(file: &HistoryFile, expected: &Expected, hit: Option<Hit>) {
    for (series, key) in KEYS.iter().enumerate() {
        for (tier, (&step, &slots)) in TIER_STEPS_S.iter().zip(&TIER_SLOTS).enumerate() {
            let values = file
                .read_buckets(key, tier, BASE as u64, slots as usize)
                .expect("a damaged file reads as gaps, not as errors");
            for (i, got) in values.into_iter().enumerate() {
                let start = BASE as u64 + i as u64 * u64::from(step);
                check_bucket(expected, hit, (series, tier, start), got);
            }
        }
    }
}

/// Runs the one-hour query one bar per ten-second bucket and checks every bar, then checks
/// that the 24 h and 7 d queries decode on the same store.
fn assert_queries(store: &HistoryStore, expected: &Expected, hit: Option<Hit>) {
    let now = BASE + 3_600;
    let hour = decode(&query(store, &KEYS, 3_600, 360, now)).expect("1 h response decodes");
    assert_eq!(hour.start_wall_ms, BASE * 1_000);
    for (series, (avg_row, max_row)) in hour.avg.iter().zip(&hour.max).enumerate() {
        for (bar, (&avg, &max)) in avg_row.iter().zip(max_row).enumerate() {
            let got = if avg.is_nan() { None } else { Some((avg, max)) };
            check_bucket(
                expected,
                hit,
                (series, 0, BASE as u64 + bar as u64 * 10),
                got,
            );
        }
    }
    decode(&query(store, &KEYS, 86_400, 1_440, now)).expect("24 h response decodes");
    decode(&query(store, &KEYS, 604_800, 1_008, now)).expect("7 d response decodes");
}

/// Reads the bucket of `series` in `tier` that starts at `start_s`.
fn read_one(store: &HistoryStore, series: usize, tier: usize, start_s: u64) -> Option<(f32, f32)> {
    store
        .file()
        .read_buckets(KEYS[series], tier, start_s, 1)
        .expect("read one bucket")[0]
}

/// Checks the buckets of `tier` that start at `starts` against the samples they hold. With
/// `must_exist` every one must be in the file; otherwise a missing one is allowed.
fn check_buckets(
    store: &HistoryStore,
    series: usize,
    tier: usize,
    starts: impl Iterator<Item = i64>,
    must_exist: bool,
) {
    let step = i64::from(TIER_STEPS_S[tier]);
    for start in starts {
        let want = sample_stats(start, step);
        match read_one(store, series, tier, start as u64) {
            Some((avg, max)) => assert!(
                (avg - want.0).abs() < 1e-3 && (max - want.1).abs() < 1e-3,
                "{key}: bucket {start} of tier {tier} reads ({avg}, {max}), samples give {want:?}",
                key = KEYS[series]
            ),
            None => assert!(
                !must_exist,
                "{key}: bucket {start} of tier {tier} is missing",
                key = KEYS[series]
            ),
        }
    }
}

/// Rule: a truncated history is moved aside when the header or index is cut, and otherwise
/// reads as gaps; records that end before the cut are still read back exactly.
#[test]
fn truncated_file_is_moved_aside_or_reads_gaps_at_every_cut() {
    let dir = TempDir::new("truncate");
    let expected = populate(dir.path());
    let original = fs::read(dir.file()).expect("read populated file");
    let entries = index_entries(&original);
    let data_start = entries[0].1;
    let block_a = entries[0].1;
    let block_b = entries[1].1;
    let cuts = [
        0,
        1,
        10,
        HEADER_LEN - 1,
        HEADER_LEN + 5,
        data_start - 4,
        data_start - 1,
        data_start,
        data_start + 5,
        block_a + 5 * RECORD_LEN + 5,
        block_a + (tier_first_record(1) + 7) * RECORD_LEN + 4,
        block_b,
        block_b + (tier_first_record(2) + 3) * RECORD_LEN + 1,
        original.len() - 1,
        original.len() - RECORD_LEN,
    ];
    for cut in cuts {
        let _ = fs::remove_file(dir.corrupt_file());
        fs::write(dir.file(), &original[..cut]).expect("write truncated file");

        let (store, moved) = reopen_damaged(dir.path());
        // Only a cut inside the header or the index damages what the store must read first.
        assert_eq!(moved, cut < data_start, "cut at byte {cut}");
        if moved {
            assert_eq!(
                fs::read(dir.corrupt_file()).expect("corrupt copy"),
                &original[..cut],
                "the damaged bytes are kept aside"
            );
            assert!(store.file().series_keys().is_empty());
        } else {
            for (&(series, tier, start), &value) in &expected {
                let Some(value) = value else { continue };
                let record_end =
                    record_offset(&entries, series, tier, slot_of(start, tier)) + RECORD_LEN;
                if record_end <= cut {
                    let got = read_one(&store, series, tier, start);
                    assert!(
                        got.is_some_and(|g| same_bits(g, value)),
                        "cut at {cut}: bucket {start} of series {series} ends before the cut and reads {got:?}"
                    );
                }
            }
        }
        assert_only_written_values(store.file(), &expected, None);
        assert_queries(&store, &expected, None);
    }
}

/// Rule: writes go out as runs of contiguous records (T014), so a file cut in the middle of
/// a run loses at most the buckets of that run that lie past the cut. The series before it
/// stay intact, the file opens, and every query still decodes with the statistics arrays.
///
/// The populated file writes, for the second series, 30 consecutive ten-second buckets and a
/// NaN gap bucket right after them: one run of 31 records at the start of its block.
#[test]
fn truncation_in_the_middle_of_a_coalesced_run_loses_at_most_that_runs_buckets() {
    let dir = TempDir::new("truncate-run");
    let expected = populate(dir.path());
    let original = fs::read(dir.file()).expect("read populated file");
    let entries = index_entries(&original);
    let data_start = entries[0].1;
    let run_start = record_offset(&entries, 1, 0, slot_of(BASE as u64, 0));
    let run_records = 31;

    let mut cuts = Vec::new();
    for record in 0..=run_records {
        cuts.push(run_start + record * RECORD_LEN);
        // A cut inside a record: that record and the ones after it are lost.
        cuts.push(run_start + record * RECORD_LEN + 5);
    }
    for cut in cuts {
        fs::write(dir.file(), &original[..cut]).expect("write truncated file");
        let (store, moved) = reopen_damaged(dir.path());
        assert!(
            !moved,
            "cut at byte {cut} lies after the index, so the file opens"
        );
        assert_eq!(store.file().series_keys().len(), KEYS.len());

        for (&(series, tier, start), &value) in &expected {
            let Some(value) = value else { continue };
            let record_end =
                record_offset(&entries, series, tier, slot_of(start, tier)) + RECORD_LEN;
            let got = read_one(&store, series, tier, start);
            if record_end <= cut {
                assert!(
                    got.is_some_and(|g| same_bits(g, value)),
                    "cut at {cut}: bucket {start} of series {series}, tier {tier}, ends before \
                     the cut and reads {got:?}"
                );
            } else {
                assert!(
                    got.is_none(),
                    "cut at {cut}: bucket {start} of series {series}, tier {tier}, lies past \
                     the cut and reads {got:?}"
                );
            }
        }
        // The first series is wholly before the cut: nothing of it is lost.
        for (&(series, tier, start), &value) in expected.iter().filter(|(k, _)| k.0 == 0) {
            let got = read_one(&store, series, tier, start);
            assert_eq!(got.is_some(), value.is_some(), "cut at {cut}: {start}");
        }
        assert!(cut >= data_start);
        assert_only_written_values(store.file(), &expected, None);
        assert_queries(&store, &expected, None);
    }
}

/// Rule: a single flipped byte never yields a wrong value. A flip in the header or the index
/// moves the file aside (the CRCs cover them). A flip in a stamp reads as a gap. A flip in a
/// value field may change that number, since nothing checks it; only no panic is required.
#[test]
fn byte_flips_never_yield_a_wrong_value_and_header_or_index_flips_move_the_file_aside() {
    let dir = TempDir::new("flip");
    let expected = populate(dir.path());
    let newest_s = newest_written_s(&expected);
    let original = fs::read(dir.file()).expect("read populated file");
    let entries = index_entries(&original);
    let data_start = entries[0].1;
    let mut rng = Lcg(0x5EED_0002);
    // (position, XOR mask) pairs. First a flip that random positions are unlikely to hit: byte 1
    // of the stamp of series 0, tier 0, slot 0 (bucket BASE, stamp 180_000_000 = 0x0ABA9500).
    // XOR 0x57 makes the stamp 0x0ABAC200 = 180_011_520, which is slot 0 again (a multiple of
    // 360 later), so the record would be taken for the bucket at 1_800_115_200.
    let mut flips: Vec<(usize, u8)> = vec![(data_start + 1, 0x57)];
    // Every header and index byte, then 200 pseudo-random positions over the whole file. The
    // masks are non-zero, so every byte really changes.
    for pos in 0..data_start {
        flips.push((pos, 1 + rng.below(255) as u8));
    }
    for _ in 0..200 {
        let pos = rng.below(original.len() as u64) as usize;
        flips.push((pos, 1 + rng.below(255) as u8));
    }
    for (pos, mask) in flips {
        let mut bytes = original.clone();
        bytes[pos] ^= mask;
        let _ = fs::remove_file(dir.corrupt_file());
        fs::write(dir.file(), &bytes).expect("write flipped file");

        let (store, moved) = reopen_damaged(dir.path());
        let hit = locate(&entries, data_start, pos);
        assert_eq!(moved, hit.is_none(), "flip at byte {pos}");
        if let Some(h) = hit.filter(|h| h.stamp) {
            // A flipped stamp that still matches its slot names another bucket, one lap
            // multiple away, and the record's value would be read for it. The format has no
            // per-record CRC, so this is the accepted limit (ADR 0005, amendment 2026-12-06).
            // Only buckets up to the newest written one are read here. A later lap lies after
            // the data written, and real queries never ask for a time after `now`, so it is not
            // queried. An earlier lap can only show the record's own value, since a stamp flip
            // changes no value, so the read must be that original value or a gap.
            let at = record_offset(&entries, h.series, h.tier, h.slot);
            let stamp = u32::from_le_bytes(bytes[at..at + 4].try_into().expect("four bytes"));
            if u64::from(stamp) % u64::from(TIER_SLOTS[h.tier]) == h.slot {
                let named = u64::from(stamp) * u64::from(TIER_STEPS_S[h.tier]);
                if named <= newest_s {
                    let original_value = record_pair(&original, at);
                    let got = read_one(&store, h.series, h.tier, named);
                    assert!(
                        got.is_none() || got.is_some_and(|g| same_bits(g, original_value)),
                        "flip at byte {pos}: the stamp names bucket {named}, which reads \
                         {got:?}, not the original {original_value:?} or a gap"
                    );
                }
            }
        }
        assert_only_written_values(store.file(), &expected, hit);
        assert_queries(&store, &expected, hit);
    }
}

/// Rule (SC-003 proxy): over seven simulated days with twelve crashes, the file size stays at
/// its day-1 value and the completed buckets held in memory stay below a fixed bound.
#[test]
fn seven_day_run_with_crashes_keeps_file_size_and_pending_memory_bounded() {
    let dir = TempDir::new("seven-days");
    let keys = twenty_keys();
    let start = BASE;
    let end = BASE + 7 * DAY_S;
    // Twelve crashes at random seconds of the run, from a fixed seed.
    let mut rng = Lcg(0x5EED_0003);
    let mut crash_times: Vec<i64> = (0..12)
        .map(|_| start + 1 + rng.below((7 * DAY_S - 2) as u64) as i64)
        .collect();
    crash_times.sort_unstable();
    crash_times.dedup();
    let planned = crash_times.len();
    let crash_list = crash_times.clone();
    let mut crash_times = crash_times.into_iter().peekable();

    let mut store = open_store(dir.path(), start);
    let mut max_pending = 0;
    let mut crashed = 0;
    let mut size_after_day_1 = None;
    for t in start..end {
        if crash_times.next_if_eq(&t).is_some() {
            crashed += 1;
            // Killed: the store is dropped without `close`, so its pending and open buckets
            // are lost. The reopened store starts with no memory of the run.
            let (reopened, moved) =
                HistoryStore::open(dir.path(), t as u64).expect("reopen after a crash");
            assert!(!moved, "a killed process must not damage the file");
            store = reopened;
        }
        for (i, key) in keys.iter().enumerate() {
            store.record(key, t, ((t + i as i64) % 97) as f32);
        }
        max_pending = max_pending.max(store.pending_len());
        if store.should_flush(t) {
            store.flush(t).expect("periodic flush");
            assert_eq!(
                store.pending_len(),
                0,
                "a flush writes every completed bucket"
            );
            let len = store.file().file_len().expect("file length");
            if t >= start + DAY_S {
                match size_after_day_1 {
                    None => size_after_day_1 = Some(len),
                    Some(size) => assert_eq!(len, size, "file size changed at {t}"),
                }
            }
        }
    }
    store.close(end).expect("close at the end");

    let index_len: usize = keys.iter().map(|key| 2 + key.len() + 8).sum();
    let expected_len = (HEADER_LEN + index_len + 4 + keys.len() * BLOCK_LEN) as u64;
    assert_eq!(
        size_after_day_1,
        Some(expected_len),
        "the file reaches its full size on day 1"
    );
    assert_eq!(
        store.file().file_len().expect("file length"),
        expected_len,
        "the file keeps that size after seven days"
    );
    assert_eq!(store.file().series_keys().len(), keys.len());
    assert_eq!(crashed, planned, "every planned crash happened");
    assert!(
        max_pending <= keys.len() * PENDING_PER_SERIES,
        "pending buckets peaked at {max_pending}"
    );

    // The data is really written: the last hour and the seven days of the first series. A
    // crash loses the completed buckets that were not flushed yet: at most 31 ten-second
    // buckets (five minutes) and at most one ten-minute bucket.
    let recent = crash_list.iter().filter(|&&c| c > end - 3_600).count();
    let hour = store
        .file()
        .read_buckets(&keys[0], 0, (end - 3_600) as u64, 360)
        .expect("read the last hour");
    let shown = hour.iter().flatten().count();
    assert!(
        shown + 31 * recent >= 360,
        "the last hour holds data: {shown} of 360 shown, {recent} crashes in it: {crash_list:?}"
    );
    let week = store
        .file()
        .read_buckets(&keys[0], 2, start as u64, 1008)
        .expect("read the seven days");
    assert!(
        week.iter().flatten().count() + crashed >= 1008,
        "the seven days hold data"
    );
}

/// Rule (SC-010): history written before a clean close and a restart is read back exactly
/// in the one-hour, one-day and seven-day ranges.
#[test]
fn history_before_a_restart_is_visible_in_the_one_hour_one_day_and_seven_day_ranges() {
    let dir = TempDir::new("restart");
    let (t0, t1) = (BASE, BASE + 2 * DAY_S);
    {
        let mut store = open_store(dir.path(), t0);
        run_second_by_second(&mut store, &KEYS, t0, t1, block_value);
        store.close(t1).expect("clean close");
    }
    // The restart: a store with no memory of the first session, opened at the same instant.
    let (store, moved) = HistoryStore::open(dir.path(), t1 as u64).expect("reopen");
    assert!(!moved);
    assert_eq!(store.file().series_keys(), KEYS.to_vec());

    // One bar per bucket of the range. Buckets from the two days before the restart must
    // hold their values; the rest of each window is a gap.
    let cases = [
        (3_600u32, 360u32, 360usize),
        (86_400, 1_440, 1_440),
        (604_800, 1_008, 288),
    ];
    for (range_s, bars, from_before) in cases {
        let result = decode(&query(&store, &KEYS, range_s, bars, t1)).expect("decode");
        let step_s = i64::from(range_s / bars);
        assert_eq!(result.start_wall_ms, (t1 - i64::from(range_s)) * 1_000);
        for (series, (avg_row, max_row)) in result.avg.iter().zip(&result.max).enumerate() {
            let mut present = 0;
            for (bar, (&avg, &max)) in avg_row.iter().zip(max_row).enumerate() {
                let start = t1 - i64::from(range_s) + bar as i64 * step_s;
                if start >= t0 {
                    assert!(
                        avg == block_value(start) && max == block_value(start),
                        "{range_s} s range, series {series}, bar {bar} (start {start}) reads ({avg}, {max})"
                    );
                    present += 1;
                } else {
                    assert!(
                        avg.is_nan(),
                        "{range_s} s range, bar {bar} is before the data"
                    );
                }
            }
            assert_eq!(present, from_before, "{range_s} s range, series {series}");
        }
    }
}

/// Rule: a crash loses at most the batch written after the last flush. Values flushed before
/// the crash are present and exact; values after it may be missing but never wrong. After the
/// restart the store keeps working and its history stays intact.
#[test]
fn a_crash_loses_at_most_the_unflushed_batch() {
    let dir = TempDir::new("crash-batch");
    let t0 = BASE;
    // Killed 7 s into a ten-second bucket; the last flush before that was at t0 + 900.
    let crash_at = t0 + 1_007;
    let mut last_flush = None;
    {
        let mut store = open_store(dir.path(), t0);
        for t in t0..crash_at {
            for key in KEYS {
                store.record(key, t, bucket_value(t));
            }
            if store.should_flush(t) {
                store.flush(t).expect("periodic flush");
                last_flush = Some(t);
            }
        }
        // Killed here: no close, so the pending and the open buckets never reach the file.
    }
    let flushed_until = last_flush.expect("a flush happened before the crash");
    assert_eq!(flushed_until, t0 + 900);

    let (mut store, moved) = HistoryStore::open(dir.path(), crash_at as u64).expect("reopen");
    assert!(!moved, "a killed process must not damage the file");
    for series in 0..KEYS.len() {
        // Every bucket completed before the last flush is in the file, exact.
        check_buckets(
            &store,
            series,
            0,
            (t0..=flushed_until - 10).step_by(10),
            true,
        );
        check_buckets(
            &store,
            series,
            1,
            (t0..=flushed_until - 60).step_by(60),
            true,
        );
        check_buckets(
            &store,
            series,
            2,
            (t0..=flushed_until - 600).step_by(600),
            true,
        );
        // What else is in the file reads back as the written value, or not at all.
        check_buckets(&store, series, 0, (t0..crash_at + 60).step_by(10), false);
    }

    // The restarted process carries on and closes cleanly.
    run_second_by_second(&mut store, &KEYS, crash_at, t0 + 1_800, bucket_value);
    store.close(t0 + 1_800).expect("close after the restart");
    for series in 0..KEYS.len() {
        // Buckets from the crash on are written in full; the one that was open at the crash
        // completes in the new session with the same value, since the value is constant in it.
        check_buckets(
            &store,
            series,
            0,
            (t0 + 1_000..t0 + 1_800).step_by(10),
            true,
        );
        // Buckets completed after the last flush and lost in the crash may be missing.
        check_buckets(&store, series, 0, (t0..t0 + 1_000).step_by(10), false);
        // Minutes that lie entirely after the crash.
        check_buckets(
            &store,
            series,
            1,
            (t0 + 1_020..t0 + 1_800).step_by(60),
            true,
        );
        check_buckets(&store, series, 2, std::iter::once(t0 + 1_200), true);
    }
}

/// Rule (FR-022a, stale data): a store file left eight days earlier is reused, and once new
/// laps have overwritten the rings, queries show only the new data.
#[test]
fn stale_file_from_eight_days_earlier_reads_only_new_data() {
    let dir = TempDir::new("stale");
    let old = BASE;
    {
        let mut store = open_store(dir.path(), old);
        run_second_by_second(&mut store, &KEYS, old, old + 3_600, |_| 111.0);
        store.close(old + 3_600).expect("close the old session");
    }
    let stale_len = fs::metadata(dir.file()).expect("metadata").len();

    // Eight days later the same folder is opened, and a day of samples laps every ring.
    let new = old + 8 * DAY_S;
    let end = new + DAY_S;
    let mut store = open_store(dir.path(), new);
    run_second_by_second(&mut store, &KEYS, new, end, |_| 222.0);
    store.close(end).expect("close the new session");
    assert_eq!(store.file().file_len().expect("length"), stale_len);

    // The old hour is gone from the ten-second ring and the old day from the minute ring.
    for key in KEYS {
        let fine = store
            .file()
            .read_buckets(key, 0, old as u64, 360)
            .expect("read");
        assert!(
            fine.iter().all(Option::is_none),
            "the old hour was overwritten in the 10 s ring"
        );
        let minutes = store
            .file()
            .read_buckets(key, 1, old as u64, 1440)
            .expect("read");
        assert!(
            minutes.iter().all(Option::is_none),
            "the old day was overwritten in the 1 min ring"
        );
    }

    let hour = decode(&query(&store, &KEYS, 3_600, 360, end)).expect("1 h");
    let day = decode(&query(&store, &KEYS, 86_400, 1_440, end)).expect("24 h");
    let week = decode(&query(&store, &KEYS, 604_800, 1_008, end)).expect("7 d");
    for ((hour_row, day_row), week_row) in hour.avg.iter().zip(&day.avg).zip(&week.avg) {
        assert!(
            hour_row.iter().all(|&v| v == 222.0),
            "1 h range holds only the new value"
        );
        assert!(
            day_row.iter().all(|&v| v == 222.0),
            "24 h range holds only the new value"
        );
        // The old data is 8 days back, outside the seven-day window: only the new day shows.
        let shown: Vec<f32> = week_row.iter().copied().filter(|v| !v.is_nan()).collect();
        assert_eq!(shown.len(), 144, "the new day is 144 ten-minute buckets");
        assert!(
            shown.iter().all(|&v| v == 222.0),
            "7 d range holds only the new value"
        );
    }
}

/// Self-check of the reference helper: `BASE / 10` is a multiple of 1000, so the ten-second
/// buckets of the first ten minutes hold the values 0 to 59, each over ten samples.
#[test]
fn reference_sample_stats_match_a_hand_count() {
    assert_eq!(BASE / 10 % 1_000, 0);
    assert_eq!(sample_stats(BASE, 10), (0.0, 0.0));
    assert_eq!(sample_stats(BASE, 600), (29.5, 59.0));
}
