//! Due state of the background history reads (popup-history-storage, architecture Decision 2).
//!
//! The history sources of a monitored module stay open while its panel is closed and are read once
//! per background history interval (FR-022a). [`BackgroundDue`] says on which tick that read is
//! due. It is pure state: the planner owns one and passes it the clock, so the core starts no timer
//! and no thread. It follows the disk-space limiter of the planner: a timestamp, a latch and a
//! backward clock step that counts as due.
//!
//! [`HeldValues`] holds the last value of each recorded series across a slow interval (Decision 3).

use std::collections::HashMap;

/// Tells whether the background read is due on a tick.
///
/// The reads follow a grid of one read per interval. A read that lands late, because the shell ticks
/// less often than the interval or the tick was delayed, does not move the grid, so a 3 s tick and a
/// 10 s interval read at most one tick after every 10 s mark and never drift (FR-022a, FR-022b).
#[derive(Debug, Default)]
pub struct BackgroundDue {
    /// Monotonic time of the grid mark of the last due tick, `None` before the first one. It is the
    /// time that the read was due, not the time of the tick, unless the read came a full interval late.
    last_ms: Option<u64>,
    /// Set when a read is due whatever the interval says, for example when a module becomes
    /// monitored or the app resumes. It stays set until a tick reports due.
    latched: bool,
}

impl BackgroundDue {
    /// A state with no history. Its first check is due.
    pub fn new() -> Self {
        Self::default()
    }

    /// Makes the next check due whatever the interval says.
    pub fn request(&mut self) {
        self.latched = true;
    }

    /// True when the read is due on the tick at `now_ms`, the shell's monotonic clock in
    /// milliseconds. It is due when it was never taken, when it was requested, when `interval_ms`
    /// has passed since the last grid mark, or when the clock went back.
    ///
    /// A due check moves the grid to the next mark, `last + interval_ms`. When the tick is late by a
    /// full interval or more, when the read was requested or when the clock went back, the grid starts
    /// again at `now_ms`. A due check also clears the request.
    pub fn check(&mut self, now_ms: u64, interval_ms: u64) -> bool {
        let mark = match self.last_ms {
            _ if self.latched => now_ms,
            None => now_ms,
            Some(last) if now_ms < last => now_ms,
            Some(last) => {
                let due_at = last.saturating_add(interval_ms);
                if now_ms < due_at {
                    return false;
                }
                if now_ms - due_at >= interval_ms {
                    now_ms
                } else {
                    due_at
                }
            }
        };
        self.last_ms = Some(mark);
        self.latched = false;
        true
    }

    /// The monotonic time of the next grid mark, `None` when the next check is due whatever the clock
    /// says (nothing read yet, or a request is pending).
    pub fn next_due_ms(&self, interval_ms: u64) -> Option<u64> {
        if self.latched {
            return None;
        }
        self.last_ms.map(|last| last.saturating_add(interval_ms))
    }
}

/// Length of the finest history bucket, in seconds (`TIER_STEPS_S[0]` of the history file). A held
/// value is recorded at most once per such window.
pub const HOLD_WINDOW_S: u32 = 10;

/// The last value of one series that a read published.
#[derive(Debug)]
struct Held {
    value: f32,
    /// Monotonic time of the real read, in milliseconds.
    read_ms: u64,
    /// The 10 s window that this series was last recorded in, by a real read or by the hold.
    window: i64,
}

/// The last value of each series that the engine recorded, kept so that a slow background interval
/// leaves no empty 10 s bucket between two reads (architecture Decision 3, FR-022b).
///
/// A real read replaces the held value and marks its window as recorded, so a window never gets a
/// held sample after a real one. On the other ticks [`HeldValues::due_held`] gives the value once per
/// new window, until it expires. The map holds one entry per kept series, so a tick
/// allocates only when a series appears for the first time.
#[derive(Debug, Default)]
pub struct HeldValues {
    map: HashMap<String, Held>,
}

/// True when the read cadence can leave a 10 s window without a read: the gap between two reads is
/// at most the interval plus the tick period minus one second, because a read lands on the first tick
/// at or after its grid mark. Only a gap above one bucket can skip a window, so the hold is needed when
/// `interval_s + tick_s - 1` exceeds the bucket length. An interval of 10 s on a 1 s tick holds nothing;
/// a 3 s tick with the same interval does (FR-022b).
pub fn hold_needed(interval_s: u32, tick_s: u32) -> bool {
    interval_s.saturating_add(tick_s.max(1)) > HOLD_WINDOW_S + 1
}

/// How long a held value stays valid after its read, in milliseconds: the background interval plus
/// one bucket, or the tick period when that is longer, because a read can land a tick late
/// (architecture Decision 3).
pub fn hold_span_ms(interval_s: u32, tick_s: u32) -> u64 {
    (u64::from(interval_s) + u64::from(HOLD_WINDOW_S.max(tick_s))) * 1_000
}

/// The 10 s window in which the next background read is expected to land: the first tick at or after
/// `next_due_ms` when the ticks come every `tick_ms` from the tick at `mono_ms` and `wall_s`. The hold
/// leaves that window to the real read, so no window gets a held and a real sample (FR-022b).
pub fn next_read_window(next_due_ms: u64, mono_ms: u64, wall_s: i64, tick_ms: u64) -> i64 {
    let tick_ms = tick_ms.max(1);
    let ticks_ahead = next_due_ms.saturating_sub(mono_ms).div_ceil(tick_ms).max(1);
    let ahead_s = i64::try_from(ticks_ahead.saturating_mul(tick_ms) / 1_000).unwrap_or(i64::MAX);
    wall_s
        .saturating_add(ahead_s)
        .div_euclid(i64::from(HOLD_WINDOW_S))
}

impl HeldValues {
    /// An empty map.
    pub fn new() -> Self {
        Self::default()
    }

    /// Stores the value that a read published at `now_ms` (monotonic) and recorded in `window`. It
    /// replaces the held value of `key`. A value that is not finite is not a sample and is ignored.
    pub fn observe(&mut self, key: &str, value: f32, now_ms: u64, window: i64) {
        if !value.is_finite() {
            return;
        }
        if let Some(held) = self.map.get_mut(key) {
            *held = Held {
                value,
                read_ms: now_ms,
                window,
            };
        } else {
            self.map.insert(
                key.to_owned(),
                Held {
                    value,
                    read_ms: now_ms,
                    window,
                },
            );
        }
    }

    /// Drops the series that `keeps` no longer allows, the values older than `span_ms` and the values
    /// from a clock that has since gone back.
    pub fn retain(&mut self, now_ms: u64, span_ms: u64, keeps: &dyn Fn(&str) -> bool) {
        self.map.retain(|key, held| {
            now_ms
                .checked_sub(held.read_ms)
                .is_some_and(|age| age <= span_ms)
                && keeps(key)
        });
    }

    /// The held values to record on the tick at `now_ms` in `window`: those not yet recorded in
    /// `window` and not older than `span_ms`. Each one is marked as recorded in `window`, so the next
    /// call in the same window yields nothing. The iterator must be consumed to mark every value.
    pub fn due_held(
        &mut self,
        now_ms: u64,
        window: i64,
        span_ms: u64,
    ) -> impl Iterator<Item = (&str, f32)> {
        self.map.iter_mut().filter_map(move |(key, held)| {
            let fresh = now_ms
                .checked_sub(held.read_ms)
                .is_some_and(|age| age <= span_ms);
            if fresh && held.window != window {
                held.window = window;
                Some((key.as_str(), held.value))
            } else {
                None
            }
        })
    }

    /// Drops every held value, for a pause.
    pub fn clear(&mut self) {
        self.map.clear();
    }

    /// True when nothing is held.
    pub fn is_empty(&self) -> bool {
        self.map.is_empty()
    }

    /// The number of held series.
    #[cfg(test)]
    pub fn len(&self) -> usize {
        self.map.len()
    }
}

#[cfg(test)]
mod tests {
    use super::{
        hold_needed, hold_span_ms, next_read_window, BackgroundDue, HeldValues, HOLD_WINDOW_S,
    };
    use std::collections::BTreeMap;

    #[test]
    fn the_first_check_is_due() {
        assert!(BackgroundDue::new().check(0, 10_000));
        assert!(BackgroundDue::new().check(123_456, 10_000));
    }

    #[test]
    fn it_is_due_again_only_after_the_interval() {
        let mut due = BackgroundDue::new();
        assert!(due.check(1_000, 10_000));
        assert!(!due.check(1_001, 10_000));
        assert!(!due.check(10_999, 10_000));
        assert!(due.check(11_000, 10_000));
        assert!(!due.check(20_999, 10_000));
        assert!(due.check(21_000, 10_000));
    }

    #[test]
    fn a_late_check_keeps_the_grid() {
        let mut due = BackgroundDue::new();
        assert!(due.check(0, 10_000));
        // Five seconds late: the next read is still due on the 20 s mark.
        assert!(due.check(15_000, 10_000));
        assert!(!due.check(19_999, 10_000));
        assert!(due.check(20_000, 10_000));
        assert_eq!(due.next_due_ms(10_000), Some(30_000));
    }

    #[test]
    fn a_3_s_tick_reads_once_per_10_s_mark_and_never_drifts() {
        let mut due = BackgroundDue::new();
        let reads: Vec<u64> = (0..=200u64)
            .map(|tick| tick * 3_000)
            .filter(|now| due.check(*now, 10_000))
            .collect();
        // Every read is the first tick at or after a 10 s mark, so the reads never drift apart.
        for (index, read) in reads.iter().enumerate() {
            let mark = index as u64 * 10_000;
            assert!(
                (mark..mark + 3_000).contains(read),
                "read {index} at {read}, mark {mark}: {reads:?}"
            );
        }
        assert!(reads.len() >= 60, "{}", reads.len());
    }

    #[test]
    fn a_check_late_by_a_full_interval_starts_the_grid_again() {
        let mut due = BackgroundDue::new();
        assert!(due.check(0, 10_000));
        assert!(due.check(25_000, 10_000));
        assert!(!due.check(34_999, 10_000));
        assert!(due.check(35_000, 10_000));
    }

    #[test]
    fn the_next_mark_is_unknown_until_a_read_and_while_a_request_is_pending() {
        let mut due = BackgroundDue::new();
        assert_eq!(due.next_due_ms(10_000), None);
        assert!(due.check(4_000, 10_000));
        assert_eq!(due.next_due_ms(10_000), Some(14_000));
        due.request();
        assert_eq!(due.next_due_ms(10_000), None);
    }

    #[test]
    fn a_clock_that_goes_back_is_due() {
        let mut due = BackgroundDue::new();
        assert!(due.check(100_000, 10_000));
        assert!(!due.check(100_500, 10_000));
        assert!(due.check(5_000, 10_000));
        assert!(!due.check(5_500, 10_000));
    }

    #[test]
    fn a_request_makes_the_next_check_due_once() {
        let mut due = BackgroundDue::new();
        assert!(due.check(0, 10_000));
        due.request();
        assert!(due.check(1_000, 10_000));
        assert!(!due.check(2_000, 10_000));
        assert!(due.check(11_000, 10_000));
    }

    #[test]
    fn a_request_stays_until_a_check_takes_it() {
        let mut due = BackgroundDue::new();
        due.request();
        due.request();
        assert!(due.check(0, 10_000));
        assert!(!due.check(1, 10_000));
    }

    #[test]
    fn a_new_interval_applies_to_the_next_check() {
        let mut due = BackgroundDue::new();
        assert!(due.check(0, 60_000));
        assert!(!due.check(5_000, 60_000));
        assert!(due.check(5_000, 1_000), "the shorter interval has passed");
        assert!(!due.check(5_500, 1_000));
        assert!(due.check(6_000, 1_000));
    }

    /// What one series records over a simulated run: how many samples fall in each 10 s window.
    struct Run {
        real: BTreeMap<i64, u32>,
        held: BTreeMap<i64, u32>,
    }

    /// Simulates one series that only a background read feeds, ticked every second from second 0
    /// through `end_s`. A read happens every `interval_s`, and `skip_after_s` (when given) stops the
    /// reads from that second on, as a source that fails would. Wall time equals the tick second.
    fn simulate(interval_s: u32, end_s: u64, skip_after_s: Option<u64>) -> Run {
        let mut run = Run {
            real: BTreeMap::new(),
            held: BTreeMap::new(),
        };
        let mut hold = HeldValues::new();
        let span = hold_span_ms(interval_s, 1);
        for second in 0..=end_s {
            let now_ms = second * 1_000;
            let window = (second / u64::from(HOLD_WINDOW_S)) as i64;
            let reads =
                second % u64::from(interval_s) == 0 && skip_after_s.map_or(true, |s| second < s);
            if reads {
                hold.observe("series", second as f32, now_ms, window);
                *run.real.entry(window).or_default() += 1;
            }
            hold.retain(now_ms, span, &|_| true);
            for _ in hold.due_held(now_ms, window, span) {
                *run.held.entry(window).or_default() += 1;
            }
        }
        run
    }

    /// Asserts that every window from 0 through `last` has exactly one sample, real or held.
    fn assert_one_per_window(run: &Run, last: i64) {
        for window in 0..=last {
            let count = run.real.get(&window).copied().unwrap_or(0)
                + run.held.get(&window).copied().unwrap_or(0);
            assert_eq!(count, 1, "window {window} has {count} samples");
        }
    }

    #[test]
    fn the_hold_is_needed_when_the_read_cadence_can_skip_a_window() {
        // A 1 s tick reads exactly on the mark: an interval up to the bucket length skips nothing.
        assert!(!hold_needed(1, 1));
        assert!(!hold_needed(10, 1));
        assert!(hold_needed(11, 1));
        assert!(hold_needed(60, 1));
        // A 3 s tick can land two seconds late: the same 10 s interval can leave a window empty.
        assert!(hold_needed(10, 3));
        assert!(hold_needed(9, 3));
        assert!(!hold_needed(8, 3));
        assert!(!hold_needed(5, 3));
    }

    #[test]
    fn a_held_value_lasts_the_interval_plus_one_bucket() {
        assert_eq!(hold_span_ms(11, 1), 21_000);
        assert_eq!(hold_span_ms(30, 3), 40_000);
        assert_eq!(hold_span_ms(60, 1), 70_000);
        assert_eq!(hold_span_ms(10, 3), 20_000);
        // A tick longer than the bucket stretches it.
        assert_eq!(hold_span_ms(30, 12), 42_000);
    }

    #[test]
    fn the_next_read_window_is_that_of_the_first_tick_at_or_after_the_mark() {
        // Wall second 104 is mono 4 s, so wall = mono + 100. Ticks every 3 s: mono 7, 10, 13, ...
        assert_eq!(
            next_read_window(10_000, 4_000, 104, 3_000),
            11,
            "tick at 10 s"
        );
        assert_eq!(
            next_read_window(11_000, 4_000, 104, 3_000),
            11,
            "tick at 13 s"
        );
        assert_eq!(
            next_read_window(20_000, 4_000, 104, 3_000),
            12,
            "tick at 22 s"
        );
        // A mark that is already past still means the next tick.
        assert_eq!(next_read_window(0, 4_000, 109, 3_000), 11);
        // A zero tick does not divide by zero.
        assert_eq!(next_read_window(9_000, 4_000, 104, 0), 10);
    }

    #[test]
    fn a_held_value_is_recorded_once_per_new_window() {
        let mut hold = HeldValues::new();
        hold.observe("a", 5.0, 0, 0);
        // The window of the read is already recorded.
        assert_eq!(hold.due_held(1_000, 0, 40_000).count(), 0);
        // A new window gets the held value once.
        let due: Vec<_> = hold.due_held(10_000, 1, 40_000).collect();
        assert_eq!(due, vec![("a", 5.0)]);
        assert_eq!(hold.due_held(11_000, 1, 40_000).count(), 0);
        assert_eq!(hold.due_held(20_000, 2, 40_000).count(), 1);
    }

    #[test]
    fn a_held_value_stops_after_the_interval_plus_one_window() {
        let mut hold = HeldValues::new();
        hold.observe("a", 5.0, 0, 0);
        // Interval 30 s: valid through 40 s after the read.
        assert_eq!(hold.due_held(40_000, 4, 40_000).count(), 1);
        assert_eq!(hold.due_held(50_000, 5, 40_000).count(), 0);
        assert_eq!(hold.due_held(60_000, 6, 40_000).count(), 0);
    }

    #[test]
    fn a_30_s_interval_leaves_no_gap_between_reads_on_schedule() {
        let run = simulate(30, 90, None);
        assert_one_per_window(&run, 9);
        // Reads on windows 0, 3, 6 and 9; the other windows hold.
        assert_eq!(run.real.len(), 4);
        assert_eq!(run.held.len(), 6);
    }

    #[test]
    fn a_60_s_interval_leaves_no_gap_between_reads_on_schedule() {
        let run = simulate(60, 180, None);
        assert_one_per_window(&run, 18);
        assert_eq!(run.real.len(), 4);
    }

    #[test]
    fn a_10_s_interval_records_no_held_value() {
        let run = simulate(10, 90, None);
        assert_one_per_window(&run, 9);
        assert!(run.held.is_empty(), "{:?}", run.held);
    }

    #[test]
    fn reads_that_stop_leave_a_gap_after_the_hold_expires() {
        // The last read is at 60 s. Interval 30 s: held through 100 s, so windows 6..=10 have a
        // sample and windows 11 and later none.
        let run = simulate(30, 160, Some(61));
        for window in 0..=10 {
            let count = run.real.get(&window).copied().unwrap_or(0)
                + run.held.get(&window).copied().unwrap_or(0);
            assert_eq!(count, 1, "window {window}");
        }
        for window in 11..=16 {
            assert!(!run.held.contains_key(&window), "window {window} is held");
        }
    }

    #[test]
    fn a_real_read_replaces_the_held_value() {
        let mut hold = HeldValues::new();
        hold.observe("a", 5.0, 0, 0);
        hold.observe("a", 9.0, 30_000, 3);
        let due: Vec<_> = hold.due_held(40_000, 4, 40_000).collect();
        assert_eq!(due, vec![("a", 9.0)]);
        assert_eq!(hold.len(), 1);
        // The real read marked its own window: nothing more is held for it.
        let mut hold = HeldValues::new();
        hold.observe("a", 5.0, 0, 0);
        hold.observe("a", 9.0, 31_000, 3);
        assert_eq!(hold.due_held(33_000, 3, 40_000).count(), 0);
    }

    #[test]
    fn a_value_that_is_not_finite_is_not_held() {
        let mut hold = HeldValues::new();
        hold.observe("a", f32::NAN, 0, 0);
        hold.observe("b", f32::INFINITY, 0, 0);
        assert!(hold.is_empty());
    }

    #[test]
    fn a_clear_drops_every_hold() {
        let mut hold = HeldValues::new();
        hold.observe("a", 5.0, 0, 0);
        hold.observe("b", 6.0, 0, 0);
        hold.clear();
        assert!(hold.is_empty());
        assert_eq!(hold.due_held(10_000, 1, 40_000).count(), 0);
    }

    #[test]
    fn retain_drops_the_series_that_are_no_longer_kept() {
        let mut hold = HeldValues::new();
        hold.observe("a", 5.0, 0, 0);
        hold.observe("b", 6.0, 0, 0);
        hold.retain(1_000, 40_000, &|key| key == "a");
        let due: Vec<_> = hold.due_held(10_000, 1, 40_000).collect();
        assert_eq!(due, vec![("a", 5.0)]);
    }

    #[test]
    fn retain_with_nothing_kept_empties_the_map() {
        let mut hold = HeldValues::new();
        hold.observe("a", 5.0, 0, 0);
        hold.retain(1_000, 40_000, &|_| false);
        assert!(hold.is_empty());
    }

    #[test]
    fn retain_drops_expired_values_and_values_from_a_clock_that_went_back() {
        let mut hold = HeldValues::new();
        hold.observe("old", 1.0, 0, 0);
        hold.observe("new", 2.0, 45_000, 4);
        hold.retain(50_000, 40_000, &|_| true);
        assert_eq!(hold.len(), 1);
        hold.retain(1_000, 40_000, &|_| true);
        assert!(hold.is_empty(), "the clock went back");
    }
}
