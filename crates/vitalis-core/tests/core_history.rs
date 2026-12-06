//! Integration tests for history, day totals and the first-run hint across pauses and restarts.

mod common;

use common::{cpu, memory_half_used, resident_options, settings_options};
use common::{SharedFake, TempDir, BASE_WALL_MS};
use std::ops::RangeInclusive;
use vitalis_core::history::query::decode;
use vitalis_core::totals::StateFile;
use vitalis_core::{Activity, Core, CoreError};

/// Monotonic milliseconds of test second `second`.
fn mono(second: u64) -> u64 {
    second * 1_000
}

/// Wall-clock milliseconds of test second `second`.
fn wall(second: u64) -> i64 {
    BASE_WALL_MS + second as i64 * 1_000
}

/// Ticks once at test second `second`.
fn tick(core: &mut Core, second: u64) {
    core.tick(mono(second), wall(second), 0)
        .expect("tick of a resident core");
}

/// Starts a resident core on `dir`, ticks once per second through `seconds` with network counters
/// `(received, sent)` from `counters`, and closes it.
fn session(dir: &TempDir, seconds: RangeInclusive<u64>, received: impl Fn(u64) -> u64) {
    let fake = SharedFake::new();
    let counters: Vec<(u64, u64)> = seconds
        .clone()
        .map(|second| (received(second), 0))
        .collect();
    fake.with(|sampler| {
        sampler
            .script_cpu(seconds.clone().map(cpu).collect())
            .script_memory(vec![memory_half_used()])
            .script_network_counters(1, &counters);
    });
    let mut core = Core::new(resident_options(dir.path()), fake.handle()).expect("resident core");
    for second in seconds {
        tick(&mut core, second);
    }
    core.close();
}

#[test]
fn a_paused_core_does_not_sample_and_resuming_samples_once_and_leaves_a_gap_in_history() {
    let dir = TempDir::new("pause");
    let fake = SharedFake::new();
    fake.with(|sampler| {
        sampler
            .script_cpu((0..40).map(cpu).collect())
            .script_memory(vec![memory_half_used()]);
    });
    let mut core = Core::new(resident_options(dir.path()), fake.handle()).expect("resident core");
    for second in 0..=20 {
        tick(&mut core, second);
    }
    let before = fake.requests().len();

    core.set_activity(Activity::Paused);
    for second in 21..=30 {
        // A paused core hands back its last frame and reads nothing.
        core.tick(mono(second), wall(second), 0)
            .expect("a paused tick returns the last frame");
    }
    assert_eq!(fake.requests().len(), before, "no sampling while paused");

    core.set_activity(Activity::Active);
    tick(&mut core, 200);
    assert_eq!(
        fake.requests().len(),
        before + 1,
        "one sample on the first tick after resume, no catch-up"
    );

    // Window: 240 s ending at second 200, in 24 bars of 10 s. Bar 4 starts at second 0.
    let bytes = core
        .history_query("cpu.user", 240, 24, wall(200))
        .expect("history query");
    let mut result = decode(&bytes).expect("decodable response");
    let row = result.avg.remove(0);
    assert!(
        row[4..=6].iter().all(|value| value.is_finite()),
        "seconds 0 to 20 were sampled: {row:?}"
    );
    assert!(
        row[7..].iter().all(|value| value.is_nan()),
        "the paused seconds 30 to 190 read as a gap: {row:?}"
    );
}

#[test]
fn a_restart_serves_the_previous_history_and_continues_the_day_totals_on_the_same_day() {
    let dir = TempDir::new("restart");
    // Received bytes grow by 1000 every second. The first tick of a session has no delta.
    let received = |second: u64| 1_000 * (second + 1);
    session(&dir, 0..=5, received);
    session(&dir, 6..=10, received);

    // Session one adds 5 deltas (seconds 1 to 5), session two adds 4 (seconds 7 to 10).
    let today = StateFile::load(dir.path())
        .net_today
        .expect("the totals are stored");
    assert_eq!(today.local_date, "2026-12-05");
    assert_eq!(today.rx_bytes, 9_000);

    let core =
        Core::new(resident_options(dir.path()), SharedFake::new().handle()).expect("resident core");
    let bytes = core
        .history_query("mem.used", 120, 12, wall(20))
        .expect("history query");
    let mut result = decode(&bytes).expect("decodable response");
    let row = result.avg.remove(0);
    // Bar 10 starts at second 0 and bar 11 at second 10: one sample of each session.
    for bar in [10, 11] {
        assert!(
            (row[bar] - 50.0).abs() < 0.01,
            "bar {bar} holds the memory of an earlier session: {row:?}"
        );
    }
}

#[test]
fn the_first_run_hint_is_shown_once_and_stays_hidden_after_a_restart() {
    let dir = TempDir::new("hint");
    {
        let mut core = Core::new(resident_options(dir.path()), SharedFake::new().handle())
            .expect("resident core");
        assert!(core.take_first_run_hint(), "the first call shows the hint");
        assert!(
            !core.take_first_run_hint(),
            "and never again in this session"
        );
    }

    let mut core =
        Core::new(resident_options(dir.path()), SharedFake::new().handle()).expect("resident core");
    assert!(
        !core.take_first_run_hint(),
        "the state file remembers it after a restart"
    );
}

#[test]
fn the_settings_role_has_no_history_and_never_shows_the_hint() {
    let dir = TempDir::new("settings-history");
    let mut core = Core::new(settings_options(dir.path()), None).expect("settings core");

    assert_eq!(
        core.history_query("cpu.user", 60, 6, BASE_WALL_MS).err(),
        Some(CoreError::Unsupported)
    );
    assert!(!core.take_first_run_hint());
    assert_eq!(core.layout_revision(), 0, "the settings role has no layout");
}
