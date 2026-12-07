//! Machine state in `state.json` and the daily network totals (FR-006; contracts.md, "state.json").
//!
//! [`StateFile`] is the whole file: the first-run flag, today's network totals and the update
//! cache. Top-level members this version does not know are kept in `extra` and
//! written back, so data from a newer writer survives a rewrite. Unknown members nested inside
//! those objects are not kept.
//!
//! [`StateWriter`] decides when the file is written: at most every five minutes while the state is
//! dirty, and at once through [`StateWriter::flush_if_dirty`] on pause and destroy. A write goes to
//! a temporary file that is renamed over `state.json`, so a reader sees the old or the new file. A
//! file that cannot be read, or that has a schema this version does not know, is never replaced:
//! the writes stay blocked until a later read succeeds.
//!
//! [`DayTotals`] keeps the received and sent bytes of the local day. The local date is computed
//! from the UTC offset that the shell passes with each tick, so no time-zone data is needed. The
//! functions here read and write only `state.json` in the directory they are given.

use crate::net::update::UpdateCache;
use crate::settings::without_bom;
use crate::strict_json;
use serde::{Deserialize, Serialize};
use serde_json::{Map, Value};
use std::fs;
use std::io::{self, Read, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

/// Name of the state file inside the per-user app data folder.
pub const STATE_FILE: &str = "state.json";
/// Schema version of `state.json`. The only version so far.
const SCHEMA_VERSION: u32 = 1;
/// Largest state file accepted, in bytes. A larger file is treated as corrupt.
const MAX_STATE_BYTES: usize = 64 * 1024;
/// Shortest time between two writes of a dirty state, in milliseconds.
const WRITE_INTERVAL_MS: i64 = 5 * 60 * 1000;
const MS_PER_MINUTE: i64 = 60 * 1000;
const MS_PER_DAY: i64 = 24 * 60 * 60 * 1000;

/// Distinguishes the temporary files of concurrent stores in one process.
static TEMP_COUNTER: AtomicU64 = AtomicU64::new(0);

/// Received and sent bytes of one local day (`net_today`).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct NetToday {
    /// Local calendar date, `YYYY-MM-DD`.
    pub local_date: String,
    pub rx_bytes: u64,
    pub tx_bytes: u64,
}

/// The whole of `state.json`. Missing members take their default; unknown top-level members are
/// kept in `extra` and written back unchanged.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct StateFile {
    /// Schema version, 1 for this build.
    pub schema: u32,
    /// `true` once the first-run hint has been shown.
    pub first_run_hint_shown: bool,
    pub net_today: Option<NetToday>,
    pub update_cache: Option<UpdateCache>,
    /// Top-level members this version does not know, kept for the next writer.
    #[serde(flatten)]
    pub extra: Map<String, Value>,
}

impl Default for StateFile {
    fn default() -> Self {
        Self {
            schema: SCHEMA_VERSION,
            first_run_hint_shown: false,
            net_today: None,
            update_cache: None,
            extra: Map::new(),
        }
    }
}

/// What reading `state.json` found. Only a missing file, a loaded one and a damaged one let a write
/// replace the file; the other two block the writes (see [`StateWriter::block`]).
#[derive(Debug, Clone, PartialEq)]
pub enum StateRead {
    /// No file: the first run. A write creates it.
    Missing,
    /// A file of this version, with its members.
    Loaded(StateFile),
    /// A damaged file or one larger than the limit. `moved` is `true` when it was moved to
    /// `state.json.corrupt`; otherwise the next write replaces it.
    Corrupt { moved: bool },
    /// The file exists but cannot be read, for example because it is locked or is a directory. It
    /// is left alone and the writes are blocked.
    Unreadable,
    /// The file has a schema this version does not know. It is kept as it is and the writes are
    /// blocked, because a newer writer owns its content.
    UnknownSchema,
}

impl StateFile {
    /// Reads `dir/state.json` for a writer. See [`StateRead`] for each outcome.
    ///
    /// A file that is not one strict JSON object of the expected types, or that is larger than
    /// 64 KiB, is damaged and is moved to `state.json.corrupt` (replacing an older one). At most
    /// one byte past the limit is read, so a large file is not read whole.
    pub fn read(dir: &Path) -> StateRead {
        let path = dir.join(STATE_FILE);
        let bytes = match read_limited(&path) {
            Ok(bytes) => bytes,
            Err(error) if error.kind() == io::ErrorKind::NotFound => return StateRead::Missing,
            Err(_) => return StateRead::Unreadable,
        };
        if bytes.len() > MAX_STATE_BYTES {
            return StateRead::Corrupt {
                moved: move_aside(&path),
            };
        }
        match parse_state(&bytes) {
            Some(state) if state.schema == SCHEMA_VERSION => StateRead::Loaded(state),
            Some(_) => StateRead::UnknownSchema,
            None => StateRead::Corrupt {
                moved: move_aside(&path),
            },
        }
    }

    /// Reads `dir/state.json` and returns the state to use: the stored one, or the defaults for any
    /// other outcome of [`StateFile::read`].
    pub fn load(dir: &Path) -> StateFile {
        match StateFile::read(dir) {
            StateRead::Loaded(state) => state,
            _ => StateFile::default(),
        }
    }

    /// Writes the state to `dir/state.json` through a temporary file that is renamed over it.
    /// The directory is created when it is missing.
    pub fn store(&self, dir: &Path) -> io::Result<()> {
        let bytes = serde_json::to_vec_pretty(self).map_err(io::Error::other)?;
        fs::create_dir_all(dir)?;
        let temp_id = TEMP_COUNTER.fetch_add(1, Ordering::Relaxed);
        let tmp = dir.join(format!("{STATE_FILE}.{}.{temp_id}.tmp", std::process::id()));
        let result = write_and_rename(&tmp, &dir.join(STATE_FILE), &bytes);
        if result.is_err() {
            let _ = fs::remove_file(&tmp);
        }
        result
    }
}

/// Reads `path` but no more than one byte past [`MAX_STATE_BYTES`].
fn read_limited(path: &Path) -> io::Result<Vec<u8>> {
    let mut bytes = Vec::new();
    fs::File::open(path)?
        .take(MAX_STATE_BYTES as u64 + 1)
        .read_to_end(&mut bytes)?;
    Ok(bytes)
}

/// Parses `state.json` as strict JSON: one object with unique keys, of the expected types and
/// within the size limit. A leading byte order mark is skipped. `None` makes the file corrupt.
fn parse_state(bytes: &[u8]) -> Option<StateFile> {
    let bytes = without_bom(bytes);
    strict_json::parse_object(bytes, MAX_STATE_BYTES).ok()?;
    serde_json::from_slice(bytes).ok()
}

/// Moves `path` to `path.corrupt`, replacing an older backup. Returns `true` when it moved. A
/// failed rename leaves the file in place.
fn move_aside(path: &Path) -> bool {
    let mut backup = path.as_os_str().to_os_string();
    backup.push(".corrupt");
    fs::rename(path, PathBuf::from(backup)).is_ok()
}

/// Writes `bytes` to `tmp`, flushes it to disk and renames it over `target`.
fn write_and_rename(tmp: &Path, target: &Path, bytes: &[u8]) -> io::Result<()> {
    let mut file = fs::File::create(tmp)?;
    file.write_all(bytes)?;
    file.sync_all()?;
    // Windows cannot rename a file that is still open.
    drop(file);
    fs::rename(tmp, target)
}

/// Decides when a dirty state is written. It holds no state of its own beyond the dirty flag and
/// the time of the last attempt, so the shell keeps one for each core handle.
#[derive(Debug, Default)]
pub struct StateWriter {
    dirty: bool,
    last_attempt_ms: Option<i64>,
    /// Set while `state.json` cannot be read or has another schema: the writes are refused.
    blocked: bool,
}

impl StateWriter {
    /// Records that the state has changed since it was last written.
    pub fn mark_dirty(&mut self) {
        self.dirty = true;
    }

    /// `true` while the state has changes that are not written yet, whatever the interval says.
    pub fn is_dirty(&self) -> bool {
        self.dirty
    }

    /// Refuses the writes until [`StateWriter::unblock`], so the file in place is not replaced.
    pub fn block(&mut self) {
        self.blocked = true;
    }

    /// Lifts the block set by [`StateWriter::block`].
    pub fn unblock(&mut self) {
        self.blocked = false;
    }

    /// `true` while the writes are refused.
    pub fn is_blocked(&self) -> bool {
        self.blocked
    }

    /// `true` when the state is dirty and at least five minutes have passed since the last write
    /// attempt. A writer that has not written yet is due at once. A time stamped before the last
    /// attempt means the clock moved back, so the write is due too.
    pub fn should_write(&self, now_ms: i64) -> bool {
        if !self.dirty {
            return false;
        }
        let Some(last_attempt_ms) = self.last_attempt_ms else {
            return true;
        };
        let elapsed = now_ms.saturating_sub(last_attempt_ms);
        // A negative elapsed time is the clock moving back: due, as the doc comment says.
        !(0..WRITE_INTERVAL_MS).contains(&elapsed)
    }

    /// Writes `state` now, whatever the interval. A success clears the dirty flag. A failure keeps
    /// it set, and the next attempt waits for the usual interval. A blocked writer fails without
    /// writing and keeps the flag set.
    pub fn write(&mut self, state: &StateFile, dir: &Path, now_ms: i64) -> io::Result<()> {
        self.last_attempt_ms = Some(now_ms);
        if self.blocked {
            return Err(io::Error::other(
                "state.json is not written while it is blocked",
            ));
        }
        let result = state.store(dir);
        self.dirty = result.is_err();
        result
    }

    /// Writes `state` now when it is dirty, for pause and destroy. A clean state writes nothing.
    pub fn flush_if_dirty(&mut self, state: &StateFile, dir: &Path, now_ms: i64) -> io::Result<()> {
        if self.dirty {
            self.write(state, dir, now_ms)
        } else {
            Ok(())
        }
    }
}

/// Sets `first_run_hint_shown` and reports whether the hint was not shown before, so it returns
/// `true` exactly once per install. The caller stores the state afterwards, or the answer is
/// given again on the next start.
pub fn take_first_run_hint(state: &mut StateFile) -> bool {
    !std::mem::replace(&mut state.first_run_hint_shown, true)
}

/// The received and sent totals of the current local day, with the date they belong to.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DayTotals {
    /// Local date of the totals, `YYYY-MM-DD`. Empty until a date is known.
    date: String,
    rx_bytes: u64,
    tx_bytes: u64,
}

impl DayTotals {
    /// Starts from the stored `net_today`. A stored date that is not `YYYY-MM-DD` is discarded
    /// with its totals.
    pub fn from_state(stored: Option<NetToday>) -> DayTotals {
        match stored {
            Some(stored) if is_local_date(&stored.local_date) => DayTotals {
                date: stored.local_date,
                rx_bytes: stored.rx_bytes,
                tx_bytes: stored.tx_bytes,
            },
            _ => DayTotals {
                date: String::new(),
                rx_bytes: 0,
                tx_bytes: 0,
            },
        }
    }

    /// Adds a byte delta observed at wall-clock time `wall_ms`, with the shell's current UTC
    /// offset in minutes.
    ///
    /// When the local date is later than the stored one, the totals reset to zero before the
    /// delta is added, and the call returns `true`. When the date is the same, or earlier because
    /// the clock moved back or the offset changed, the delta is added to the stored date, nothing
    /// resets and the stored date is kept. The first call on an empty state takes its date
    /// without a reset and returns `false`.
    pub fn add(&mut self, rx_delta: u64, tx_delta: u64, wall_ms: i64, utc_offset_min: i32) -> bool {
        let date = local_date(wall_ms, utc_offset_min);
        // Dates are `YYYY-MM-DD`, so comparing the strings compares the days.
        let mut rolled_over = false;
        if self.date.is_empty() {
            self.date = date;
        } else if date > self.date {
            self.date = date;
            self.rx_bytes = 0;
            self.tx_bytes = 0;
            rolled_over = true;
        }
        self.rx_bytes = self.rx_bytes.saturating_add(rx_delta);
        self.tx_bytes = self.tx_bytes.saturating_add(tx_delta);
        rolled_over
    }

    /// The totals as they are stored in `state.json`.
    pub fn today(&self) -> NetToday {
        NetToday {
            local_date: self.date.clone(),
            rx_bytes: self.rx_bytes,
            tx_bytes: self.tx_bytes,
        }
    }
}

/// Local calendar date `YYYY-MM-DD` of `wall_ms` (Unix milliseconds) shifted by `utc_offset_min`.
/// Valid for years 0000 to 9999, which covers every clock the core can meet.
pub fn local_date(wall_ms: i64, utc_offset_min: i32) -> String {
    let local_ms = wall_ms.saturating_add(i64::from(utc_offset_min).saturating_mul(MS_PER_MINUTE));
    let (year, month, day) = civil_from_days(local_ms.div_euclid(MS_PER_DAY));
    format!("{year:04}-{month:02}-{day:02}")
}

/// Civil date (year, month, day) of a day number counted from 1970-01-01. Howard Hinnant's
/// algorithm: the year starts on 1 March, so the leap day closes it, and each 400-year cycle has
/// 146 097 days. Works for negative day numbers too.
fn civil_from_days(days: i64) -> (i64, u32, u32) {
    // Shift the epoch to 0000-03-01.
    let shifted = days + 719_468;
    let era = shifted.div_euclid(146_097);
    // Day of the 400-year cycle, 0 to 146 096.
    let day_of_era = shifted.rem_euclid(146_097);
    // Year of the cycle, 0 to 399.
    let year_of_era =
        (day_of_era - day_of_era / 1_460 + day_of_era / 36_524 - day_of_era / 146_096) / 365;
    // Day of the year counted from 1 March, 0 to 365.
    let day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    // Month counted from March: March is 0, February is 11.
    let month_from_march = (5 * day_of_year + 2) / 153;
    let day = day_of_year - (153 * month_from_march + 2) / 5 + 1;
    let month = if month_from_march < 10 {
        month_from_march + 3
    } else {
        month_from_march - 9
    };
    let year = year_of_era + era * 400 + i64::from(month <= 2);
    (year, month as u32, day as u32)
}

/// `true` for text of the exact shape `YYYY-MM-DD`. It does not check the calendar.
fn is_local_date(text: &str) -> bool {
    text.len() == 10
        && text.bytes().enumerate().all(|(index, byte)| match index {
            4 | 7 => byte == b'-',
            _ => byte.is_ascii_digit(),
        })
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;
    use std::time::{SystemTime, UNIX_EPOCH};

    /// A directory under the system temp directory, removed when the guard is dropped.
    struct TempDir(PathBuf);

    impl TempDir {
        fn new(tag: &str) -> TempDir {
            let nanos = SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .unwrap()
                .as_nanos();
            let path = std::env::temp_dir().join(format!(
                "vitalis-totals-{tag}-{}-{nanos}",
                std::process::id()
            ));
            fs::create_dir_all(&path).unwrap();
            TempDir(path)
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

    // Day numbers counted from 1970-01-01, as used by the dates below.
    const MAR_08_2026: i64 = 20_520;
    const DEC_04_2026: i64 = 20_791;
    const DEC_05_2026: i64 = 20_792;
    const DEC_06_2026: i64 = 20_793;
    const DEC_31_2026: i64 = 20_818;

    /// Unix milliseconds of a UTC time given as a day number and a time of day.
    fn utc(day: i64, hour: i64, minute: i64) -> i64 {
        day * MS_PER_DAY + (hour * 60 + minute) * MS_PER_MINUTE
    }

    fn totals_on(date: &str, rx_bytes: u64, tx_bytes: u64) -> DayTotals {
        DayTotals::from_state(Some(NetToday {
            local_date: date.to_string(),
            rx_bytes,
            tx_bytes,
        }))
    }

    fn net_today(date: &str, rx_bytes: u64, tx_bytes: u64) -> NetToday {
        NetToday {
            local_date: date.to_string(),
            rx_bytes,
            tx_bytes,
        }
    }

    #[test]
    fn local_date_gives_the_civil_date_of_known_days() {
        assert_eq!(local_date(0, 0), "1970-01-01");
        assert_eq!(local_date(-1, 0), "1969-12-31");
        assert_eq!(local_date(951_782_400_000, 0), "2000-02-29");
        assert_eq!(local_date(951_868_800_000, 0), "2000-03-01");
        assert_eq!(local_date(1_709_164_800_000, 0), "2024-02-29");
        assert_eq!(local_date(1_835_395_200_000, 0), "2028-02-29");
        assert_eq!(local_date(1_835_395_199_999, 0), "2028-02-28");
        assert_eq!(local_date(1_835_481_600_000, 0), "2028-03-01");
        assert_eq!(local_date(4_107_456_000_000, 0), "2100-02-28");
        assert_eq!(local_date(4_107_542_400_000, 0), "2100-03-01");
        assert_eq!(local_date(1_796_475_900_000, 0), "2026-12-05");
    }

    #[test]
    fn local_date_applies_negative_and_positive_offsets() {
        // 01:00 UTC on 2026-12-05 is 22:00 on 2026-12-04 at UTC-3.
        assert_eq!(local_date(utc(DEC_05_2026, 1, 0), -180), "2026-12-04");
        // 20:00 UTC on 2026-12-04 is 01:30 on 2026-12-05 at UTC+5:30.
        assert_eq!(local_date(utc(DEC_04_2026, 20, 0), 330), "2026-12-05");
        assert_eq!(local_date(utc(DEC_04_2026, 20, 0), 0), "2026-12-04");
    }

    #[test]
    fn local_date_crosses_the_year_boundary() {
        // 23:30 UTC on 2026-12-31 is 00:30 on 2027-01-01 at UTC+1.
        assert_eq!(local_date(utc(DEC_31_2026, 23, 30), 60), "2027-01-01");
        assert_eq!(local_date(utc(DEC_31_2026, 23, 30), 0), "2026-12-31");
    }

    #[test]
    fn totals_accumulate_within_one_local_day() {
        let mut totals = DayTotals::from_state(None);
        assert!(!totals.add(10, 20, utc(DEC_05_2026, 9, 0), 0));
        assert!(!totals.add(5, 5, utc(DEC_05_2026, 23, 59), 0));
        assert_eq!(totals.today(), net_today("2026-12-05", 15, 25));
    }

    #[test]
    fn rollover_at_local_midnight_resets_the_totals() {
        let mut totals = DayTotals::from_state(None);
        totals.add(100, 200, utc(DEC_05_2026, 23, 59), 0);
        assert!(totals.add(3, 4, utc(DEC_06_2026, 0, 1), 0));
        assert_eq!(totals.today(), net_today("2026-12-06", 3, 4));
    }

    #[test]
    fn midnight_follows_the_utc_offset_not_utc() {
        // 02:59 UTC on 2026-12-06 is 23:59 on 2026-12-05 at UTC-3: no rollover yet.
        let mut totals = DayTotals::from_state(None);
        assert!(!totals.add(100, 100, utc(DEC_06_2026, 2, 59), -180));
        // 03:01 UTC is 00:01 local on 2026-12-06.
        assert!(totals.add(1, 1, utc(DEC_06_2026, 3, 1), -180));
        assert_eq!(totals.today(), net_today("2026-12-06", 1, 1));
    }

    #[test]
    fn skipping_several_days_resets_once() {
        let mut totals = totals_on("2026-12-05", 500, 600);
        assert!(totals.add(1, 2, utc(DEC_05_2026 + 3, 12, 0), 0));
        assert!(!totals.add(4, 8, utc(DEC_05_2026 + 3, 13, 0), 0));
        assert_eq!(totals.today(), net_today("2026-12-08", 5, 10));
    }

    #[test]
    fn an_offset_change_that_moves_the_date_forward_resets() {
        // 23:30 UTC on 2026-12-05 is still 2026-12-05 at offset 0, and 01:30 on 2026-12-06 at +120.
        let mut totals = DayTotals::from_state(None);
        assert!(!totals.add(100, 100, utc(DEC_05_2026, 23, 30), 0));
        assert!(totals.add(7, 8, utc(DEC_05_2026, 23, 30), 120));
        assert_eq!(totals.today(), net_today("2026-12-06", 7, 8));
    }

    #[test]
    fn an_offset_change_that_moves_the_date_back_keeps_the_stored_date() {
        // 01:00 UTC on 2026-12-06 at offset -720 is 13:00 on 2026-12-05, which is earlier.
        let mut totals = totals_on("2026-12-06", 40, 50);
        assert!(!totals.add(1, 2, utc(DEC_06_2026, 1, 0), -720));
        assert_eq!(totals.today(), net_today("2026-12-06", 41, 52));
    }

    #[test]
    fn a_dst_change_inside_the_day_keeps_the_totals() {
        // The offset moves from UTC-5 to UTC-4 on 2026-03-08 and the date stays the same.
        let mut totals = DayTotals::from_state(None);
        assert!(!totals.add(10, 10, utc(MAR_08_2026, 6, 0), -300));
        assert!(!totals.add(10, 10, utc(MAR_08_2026, 7, 0), -240));
        assert_eq!(totals.today(), net_today("2026-03-08", 20, 20));
    }

    #[test]
    fn a_clock_moved_back_keeps_accumulating_on_the_stored_date() {
        let mut totals = totals_on("2026-12-05", 100, 100);
        // The clock is a day behind: the delta joins the stored date and nothing resets.
        assert!(!totals.add(1, 1, utc(DEC_04_2026, 22, 0), 0));
        assert_eq!(totals.today(), net_today("2026-12-05", 101, 101));
        // Reaching the stored date again keeps the totals too.
        assert!(!totals.add(1, 1, utc(DEC_05_2026, 9, 0), 0));
        assert_eq!(totals.today(), net_today("2026-12-05", 102, 102));
        // Only a later date resets.
        assert!(totals.add(2, 2, utc(DEC_06_2026, 0, 0), 0));
        assert_eq!(totals.today(), net_today("2026-12-06", 2, 2));
    }

    #[test]
    fn a_stored_date_that_is_not_a_date_is_discarded() {
        let totals = totals_on("05/12/2026", 9, 9);
        assert_eq!(totals.today(), net_today("", 0, 0));
    }

    #[test]
    fn totals_continue_after_a_restart_on_the_same_day() {
        let dir = TempDir::new("same-day");
        let mut totals = DayTotals::from_state(None);
        totals.add(2_000, 300, utc(DEC_05_2026, 9, 0), 0);
        let state = StateFile {
            net_today: Some(totals.today()),
            ..StateFile::default()
        };
        state.store(dir.path()).expect("store");

        let loaded = StateFile::load(dir.path());
        let mut restarted = DayTotals::from_state(loaded.net_today);
        assert!(!restarted.add(500, 100, utc(DEC_05_2026, 18, 0), 0));
        assert_eq!(restarted.today(), net_today("2026-12-05", 2_500, 400));
    }

    #[test]
    fn totals_reset_after_a_restart_on_the_next_day() {
        let dir = TempDir::new("next-day");
        let mut totals = DayTotals::from_state(None);
        totals.add(2_000, 300, utc(DEC_05_2026, 9, 0), 0);
        let state = StateFile {
            net_today: Some(totals.today()),
            ..StateFile::default()
        };
        state.store(dir.path()).expect("store");

        let loaded = StateFile::load(dir.path());
        let mut restarted = DayTotals::from_state(loaded.net_today);
        assert!(restarted.add(500, 100, utc(DEC_06_2026, 8, 0), 0));
        assert_eq!(restarted.today(), net_today("2026-12-06", 500, 100));
    }

    #[test]
    fn a_missing_file_gives_the_defaults_and_creates_nothing() {
        let dir = TempDir::new("missing");
        let state = StateFile::load(dir.path());
        assert_eq!(state, StateFile::default());
        assert_eq!(state.schema, 1);
        assert!(!dir.path().join(STATE_FILE).exists());
    }

    #[test]
    fn an_invalid_file_is_moved_to_state_json_corrupt() {
        let dir = TempDir::new("corrupt");
        let path = dir.path().join(STATE_FILE);
        let damaged: [&[u8]; 4] = [
            b"{not json",
            b"{\"schema\": \"one\"}",
            b"{\"schema\": 1, \"schema\": 1}",
            b"[]",
        ];
        for content in damaged {
            fs::write(&path, content).unwrap();
            assert_eq!(StateFile::load(dir.path()), StateFile::default());
            assert!(!path.exists());
            let moved = dir.path().join("state.json.corrupt");
            assert_eq!(fs::read(&moved).unwrap(), content);
        }
    }

    #[test]
    fn missing_members_take_their_defaults() {
        let dir = TempDir::new("missing-members");
        fs::write(
            dir.path().join(STATE_FILE),
            br#"{"first_run_hint_shown": true}"#,
        )
        .unwrap();
        let state = StateFile::load(dir.path());
        assert!(state.first_run_hint_shown);
        assert_eq!(state.schema, 1);
        assert_eq!(state.net_today, None);
        assert_eq!(state.update_cache, None);
    }

    #[test]
    fn unknown_fields_are_preserved_on_rewrite() {
        let dir = TempDir::new("unknown");
        let path = dir.path().join(STATE_FILE);
        fs::write(
            &path,
            br#"{"schema": 1, "future_member": {"keep": [1, 2]}, "first_run_hint_shown": false}"#,
        )
        .unwrap();
        let mut state = StateFile::load(dir.path());
        state.first_run_hint_shown = true;
        state.store(dir.path()).expect("store");

        let rewritten: Value = serde_json::from_slice(&fs::read(&path).unwrap()).unwrap();
        assert_eq!(rewritten["future_member"], json!({"keep": [1, 2]}));
        assert_eq!(rewritten["first_run_hint_shown"], true);
    }

    #[test]
    fn an_older_weather_cache_member_loads_and_is_kept_as_unknown() {
        // A state.json written before the weather feature was removed still has `weather_cache`.
        let dir = TempDir::new("old-weather-cache");
        let path = dir.path().join(STATE_FILE);
        fs::write(
            &path,
            br#"{"schema": 1, "first_run_hint_shown": true, "weather_cache": {"fetched_at_ms": 1796475900000, "temperature_c": 23.5, "weather_code": 3}}"#,
        )
        .unwrap();
        let state = StateFile::load(dir.path());
        // The file is readable: it is not moved aside and the known members are read.
        assert!(state.first_run_hint_shown);
        assert!(!dir.path().join("state.json.corrupt").exists());
        // The removed member is an unknown top-level member now, so it is kept on the next write.
        let kept = json!({"fetched_at_ms": 1_796_475_900_000_i64, "temperature_c": 23.5, "weather_code": 3});
        assert_eq!(state.extra.get("weather_cache"), Some(&kept));
        state.store(dir.path()).expect("store");
        let rewritten: Value = serde_json::from_slice(&fs::read(&path).unwrap()).unwrap();
        assert_eq!(rewritten["weather_cache"], kept);
    }

    #[test]
    fn state_round_trips_and_matches_the_contract_shape() {
        let dir = TempDir::new("round-trip");
        let state = StateFile {
            schema: 1,
            first_run_hint_shown: true,
            net_today: Some(net_today("2026-12-05", 2_576_980_377, 325_058_560)),
            update_cache: Some(UpdateCache {
                checked_at_ms: 1_796_475_900_000,
                latest: Some("0.1.0".to_string()),
                ok: true,
            }),
            extra: Map::new(),
        };
        state.store(dir.path()).expect("store");
        assert_eq!(StateFile::load(dir.path()), state);
        assert_eq!(
            serde_json::to_value(&state).expect("state serializes"),
            json!({
                "schema": 1,
                "first_run_hint_shown": true,
                "net_today": {"local_date": "2026-12-05", "rx_bytes": 2_576_980_377_u64, "tx_bytes": 325_058_560_u64},
                "update_cache": {"checked_at_ms": 1_796_475_900_000_i64, "latest": "0.1.0", "ok": true},
            })
        );
    }

    #[test]
    fn an_atomic_write_leaves_no_temp_file_behind() {
        let dir = TempDir::new("atomic");
        let mut state = StateFile::default();
        state.store(dir.path()).expect("first store");
        state.first_run_hint_shown = true;
        state.store(dir.path()).expect("second store");
        let names: Vec<String> = fs::read_dir(dir.path())
            .unwrap()
            .map(|entry| entry.unwrap().file_name().to_string_lossy().into_owned())
            .collect();
        assert_eq!(names, vec![STATE_FILE.to_string()]);
    }

    #[test]
    fn writes_are_throttled_to_five_minutes() {
        let dir = TempDir::new("throttle");
        let state = StateFile::default();
        let mut writer = StateWriter::default();
        let t0 = utc(DEC_05_2026, 10, 0);

        writer.mark_dirty();
        assert!(
            writer.should_write(t0),
            "a first dirty state is due at once"
        );
        writer.write(&state, dir.path(), t0).expect("write");

        writer.mark_dirty();
        assert!(!writer.should_write(t0 + MS_PER_MINUTE));
        assert!(!writer.should_write(t0 + 5 * MS_PER_MINUTE - 1));
        assert!(writer.should_write(t0 + 5 * MS_PER_MINUTE));
    }

    #[test]
    fn a_clean_state_is_not_due_and_a_written_state_is_clean() {
        let dir = TempDir::new("clean");
        let state = StateFile::default();
        let mut writer = StateWriter::default();
        let t0 = utc(DEC_05_2026, 10, 0);
        assert!(!writer.should_write(t0));

        writer.mark_dirty();
        writer.write(&state, dir.path(), t0).expect("write");
        assert!(!writer.should_write(t0 + 60 * MS_PER_MINUTE));
    }

    #[test]
    fn a_clock_moved_back_makes_the_write_due() {
        let dir = TempDir::new("clock-back");
        let state = StateFile::default();
        let mut writer = StateWriter::default();
        let t0 = utc(DEC_05_2026, 10, 0);
        writer.mark_dirty();
        writer.write(&state, dir.path(), t0).expect("write");

        writer.mark_dirty();
        assert!(writer.should_write(t0 - MS_PER_MINUTE));
    }

    #[test]
    fn a_failed_write_stays_dirty_and_waits_the_interval() {
        let dir = TempDir::new("failed");
        // A regular file where the directory should be makes the write fail.
        let blocker = dir.path().join("blocked");
        fs::write(&blocker, b"x").unwrap();
        let state = StateFile::default();
        let mut writer = StateWriter::default();
        let t0 = utc(DEC_05_2026, 10, 0);

        writer.mark_dirty();
        assert!(writer.write(&state, &blocker, t0).is_err());
        assert!(!writer.should_write(t0 + MS_PER_MINUTE));
        assert!(writer.should_write(t0 + 5 * MS_PER_MINUTE));
    }

    #[test]
    fn flush_on_pause_writes_inside_the_interval() {
        let dir = TempDir::new("flush");
        let mut state = StateFile::default();
        let mut writer = StateWriter::default();
        let t0 = utc(DEC_05_2026, 10, 0);
        writer.mark_dirty();
        writer.write(&state, dir.path(), t0).expect("write");

        state.first_run_hint_shown = true;
        writer.mark_dirty();
        let pause = t0 + MS_PER_MINUTE;
        assert!(!writer.should_write(pause));
        writer
            .flush_if_dirty(&state, dir.path(), pause)
            .expect("flush");
        assert!(StateFile::load(dir.path()).first_run_hint_shown);

        // The flush cleared the dirty flag, so a later flush of a changed copy writes nothing.
        state.first_run_hint_shown = false;
        writer
            .flush_if_dirty(&state, dir.path(), pause)
            .expect("flush");
        assert!(StateFile::load(dir.path()).first_run_hint_shown);
    }

    #[test]
    fn flush_of_a_clean_state_writes_nothing() {
        let dir = TempDir::new("flush-clean");
        let mut writer = StateWriter::default();
        writer
            .flush_if_dirty(&StateFile::default(), dir.path(), utc(DEC_05_2026, 10, 0))
            .expect("flush");
        assert!(!dir.path().join(STATE_FILE).exists());
    }

    #[test]
    fn the_first_run_hint_is_true_once() {
        let mut state = StateFile::default();
        assert!(take_first_run_hint(&mut state));
        assert!(state.first_run_hint_shown);
        assert!(!take_first_run_hint(&mut state));
    }

    #[test]
    fn the_first_run_hint_stays_shown_across_a_reload() {
        let dir = TempDir::new("hint");
        let mut state = StateFile::load(dir.path());
        assert!(take_first_run_hint(&mut state));
        state.store(dir.path()).expect("store");

        let mut reloaded = StateFile::load(dir.path());
        assert!(!take_first_run_hint(&mut reloaded));
    }

    #[test]
    fn an_unreadable_state_file_is_not_overwritten_and_its_writes_are_blocked() {
        let dir = TempDir::new("unreadable");
        // A directory named state.json cannot be read as a file.
        let entry = dir.path().join(STATE_FILE);
        fs::create_dir(&entry).unwrap();
        fs::write(entry.join("kept.txt"), b"kept").unwrap();

        assert_eq!(StateFile::read(dir.path()), StateRead::Unreadable);
        let mut writer = StateWriter::default();
        writer.block();
        writer.mark_dirty();
        let now = utc(DEC_05_2026, 10, 0);
        assert!(writer
            .write(&StateFile::default(), dir.path(), now)
            .is_err());
        assert!(writer.is_dirty(), "the write stays due");
        assert_eq!(fs::read(entry.join("kept.txt")).unwrap(), b"kept");
    }

    #[test]
    fn a_state_file_of_70_kib_is_treated_as_corrupt_and_kept_whole_in_the_backup() {
        let dir = TempDir::new("oversize");
        let path = dir.path().join(STATE_FILE);
        // Valid JSON, but larger than the limit: the size alone makes it corrupt.
        let mut text = br#"{"schema": 1, "padding": ""#.to_vec();
        text.resize(70 * 1024, b'a');
        text.extend_from_slice(b"\"}");
        fs::write(&path, &text).unwrap();

        assert_eq!(
            StateFile::read(dir.path()),
            StateRead::Corrupt { moved: true }
        );
        assert!(!path.exists());
        assert_eq!(
            fs::read(dir.path().join("state.json.corrupt")).unwrap(),
            text
        );
    }

    #[test]
    fn a_damaged_state_file_that_cannot_be_moved_aside_is_reported_and_kept() {
        let dir = TempDir::new("corrupt-not-moved");
        let path = dir.path().join(STATE_FILE);
        fs::write(&path, b"{not json").unwrap();
        // A directory at the backup name makes the rename fail.
        fs::create_dir(dir.path().join("state.json.corrupt")).unwrap();

        assert_eq!(
            StateFile::read(dir.path()),
            StateRead::Corrupt { moved: false }
        );
        assert_eq!(fs::read(&path).unwrap(), b"{not json");
    }

    #[test]
    fn a_newer_schema_is_kept_as_it_is_and_reads_as_the_defaults() {
        let dir = TempDir::new("schema-2");
        let path = dir.path().join(STATE_FILE);
        let text: &[u8] = br#"{"schema": 2, "first_run_hint_shown": true}"#;
        fs::write(&path, text).unwrap();

        assert_eq!(StateFile::read(dir.path()), StateRead::UnknownSchema);
        assert_eq!(StateFile::load(dir.path()), StateFile::default());
        assert_eq!(fs::read(&path).unwrap(), text);
        assert!(!dir.path().join("state.json.corrupt").exists());
    }

    #[test]
    fn a_byte_order_mark_does_not_make_a_state_file_corrupt() {
        let dir = TempDir::new("bom");
        fs::write(
            dir.path().join(STATE_FILE),
            b"\xEF\xBB\xBF{\"first_run_hint_shown\": true}",
        )
        .unwrap();

        let expected = StateFile {
            first_run_hint_shown: true,
            ..StateFile::default()
        };
        assert_eq!(StateFile::read(dir.path()), StateRead::Loaded(expected));
        assert!(!dir.path().join("state.json.corrupt").exists());
    }

    #[test]
    fn a_state_file_of_exactly_the_limit_is_read_and_one_byte_more_is_corrupt() {
        let dir = TempDir::new("limit");
        let path = dir.path().join(STATE_FILE);
        // Valid JSON, padded to the limit with a string member.
        let tail: &[u8] = b"\"}";
        let mut text = br#"{"schema": 1, "padding": ""#.to_vec();
        text.resize(MAX_STATE_BYTES - tail.len(), b'a');
        text.extend_from_slice(tail);
        assert_eq!(text.len(), MAX_STATE_BYTES);
        fs::write(&path, &text).unwrap();
        assert!(
            matches!(StateFile::read(dir.path()), StateRead::Loaded(_)),
            "the limit itself is allowed"
        );

        text.insert(text.len() - tail.len(), b'a');
        fs::write(&path, &text).unwrap();
        assert_eq!(
            StateFile::read(dir.path()),
            StateRead::Corrupt { moved: true }
        );
        assert!(!path.exists());
    }
}
