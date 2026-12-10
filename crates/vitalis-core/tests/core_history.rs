//! Integration tests for history, day totals and the first-run hint across pauses and restarts.

mod common;

use common::{cpu, gpu, memory_half_used, resident_options, settings_options, volume};
use common::{SharedFake, TempDir, BASE_WALL_MS};
use serde_json::{json, Value};
use std::fs;
use std::ops::RangeInclusive;
use vitalis_core::catalog::Module;
use vitalis_core::history::query::decode;
use vitalis_core::totals::StateFile;
use vitalis_core::{Activity, Core, CoreError};
use vitalis_sensors::{
    DiskReading, GpuInfo, GpuReading, Sampled, SourceSet, ThermalReading, VolumeInfo,
};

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

/// Thermal reading of test second `t`: the hottest zone is 50 degrees plus one per second.
fn thermal(t: u64) -> Sampled<ThermalReading> {
    let hottest_c = 50.0 + t as f32;
    Ok(ThermalReading {
        hottest_c,
        zones: vec![hottest_c],
        zone_names: Vec::new(),
        zone_kinds: Vec::new(),
        cpu_c: None,
    })
}

/// Sets `visible` and `keep_history_hidden` of the indicator `id`. The indicators array is replaced
/// whole by the patch, as the settings merge patch requires.
fn set_indicator(core: &mut Core, id: &str, visible: bool, keep_history_hidden: bool) {
    let mut settings: Value = serde_json::from_str(&core.settings_json()).expect("settings JSON");
    for item in settings["indicators"]
        .as_array_mut()
        .expect("indicators array")
    {
        if item["id"] == id {
            item["visible"] = json!(visible);
            item["keep_history_hidden"] = json!(keep_history_hidden);
        }
    }
    core.settings_update(&json!({ "indicators": settings["indicators"] }).to_string())
        .expect("the patch is valid");
}

/// The values of `series` over the 240 seconds that end at test second `second`, in 24 bars. A NaN
/// bar has no recorded value.
fn history_row(core: &Core, series: &str, second: u64) -> Vec<f32> {
    let bytes = core
        .history_query(series, 240, 24, wall(second))
        .expect("history query");
    let mut result = decode(&bytes).expect("decodable response");
    result.avg.remove(0)
}

#[test]
fn a_hidden_tmp_series_is_not_recorded_when_neither_cpu_nor_tmp_is_kept() {
    let dir = TempDir::new("panel-thermal-hidden");
    let fake = SharedFake::new();
    fake.with(|sampler| {
        sampler
            .script_cpu((0..=20).map(cpu).collect())
            .script_memory(vec![memory_half_used()])
            .script_thermal((0..=20).map(thermal).collect());
    });
    let mut core = Core::new(resident_options(dir.path()), fake.handle()).expect("resident core");
    // `tmp.max` is kept by `cpu` or `tmp` (popup-history-storage contracts, section 2).
    set_indicator(&mut core, "tmp", false, false);
    set_indicator(&mut core, "cpu", false, false);
    core.set_panel(Some(Module::Cpu));
    for second in 0..=20 {
        tick(&mut core, second);
    }

    let sampled = *fake.requests().last().expect("the sampler was called");
    assert!(
        sampled.contains(SourceSet::THERMAL),
        "the CPU panel samples THERMAL: {sampled:?}"
    );
    let row = history_row(&core, "tmp.max", 20);
    assert!(
        row.iter().all(|value| value.is_nan()),
        "FR-022d: with tmp and cpu hidden and not kept, no tmp.max is recorded: {row:?}"
    );
}

#[test]
fn a_hidden_tmp_series_with_keep_history_hidden_is_recorded_while_the_cpu_panel_samples_thermal() {
    let dir = TempDir::new("panel-thermal-kept");
    let fake = SharedFake::new();
    fake.with(|sampler| {
        sampler
            .script_cpu((0..=20).map(cpu).collect())
            .script_memory(vec![memory_half_used()])
            .script_thermal((0..=20).map(thermal).collect());
    });
    let mut core = Core::new(resident_options(dir.path()), fake.handle()).expect("resident core");
    set_indicator(&mut core, "tmp", false, true);
    core.set_panel(Some(Module::Cpu));
    for second in 0..=20 {
        tick(&mut core, second);
    }

    let row = history_row(&core, "tmp.max", 20);
    assert!(
        row.iter().any(|value| !value.is_nan()),
        "keep_history_hidden keeps tmp.max in history: {row:?}"
    );
}

#[test]
fn a_hidden_tmp_series_is_recorded_by_default_while_the_cpu_panel_samples_thermal() {
    // Owner decision (2026-12-06): no set_indicator call, so the default keep_history_hidden applies.
    let dir = TempDir::new("panel-thermal-default");
    let fake = SharedFake::new();
    fake.with(|sampler| {
        sampler
            .script_cpu((0..=20).map(cpu).collect())
            .script_memory(vec![memory_half_used()])
            .script_thermal((0..=20).map(thermal).collect());
    });
    let mut core = Core::new(resident_options(dir.path()), fake.handle()).expect("resident core");
    core.set_panel(Some(Module::Cpu));
    for second in 0..=20 {
        tick(&mut core, second);
    }

    let row = history_row(&core, "tmp.max", 20);
    assert!(
        row.iter().any(|value| !value.is_nan()),
        "the default keeps the history of the hidden tmp indicator: {row:?}"
    );
}

#[test]
fn a_hidden_gpu_module_records_no_gpu_series_while_its_panel_is_open() {
    let dir = TempDir::new("panel-gpu-hidden");
    let fake = SharedFake::new();
    fake.with(|sampler| {
        sampler.script_gpu(
            (0..=20)
                .map(|_| {
                    Ok(GpuReading {
                        gpus: vec![gpu(0, "GPU")],
                    })
                })
                .collect(),
        );
    });
    let mut core = Core::new(resident_options(dir.path()), fake.handle()).expect("resident core");
    for id in ["gpu", "gtp", "vram"] {
        set_indicator(&mut core, id, false, false);
    }
    core.set_panel(Some(Module::Gpu));
    for second in 0..=20 {
        tick(&mut core, second);
    }

    let sampled = *fake.requests().last().expect("the sampler was called");
    assert!(
        sampled.contains(SourceSet::GPU),
        "the GPU panel samples the GPU source: {sampled:?}"
    );
    let row = history_row(&core, "gpu.0.usage", 20);
    assert!(
        row.iter().all(|value| value.is_nan()),
        "FR-022d: no gpu indicator is visible or kept, so no gpu.* series is recorded: {row:?}"
    );
}

#[test]
fn a_hidden_vram_indicator_records_no_vram_series_while_the_gpu_indicator_is_shown() {
    let dir = TempDir::new("gpu-vram-hidden");
    let fake = SharedFake::new();
    // A GPU with video memory readings, so that the vram series would have values.
    let with_vram = GpuInfo {
        vram_used_bytes: Some(2 << 30),
        vram_total_bytes: Some(8 << 30),
        ..gpu(0, "GPU")
    };
    fake.with(|sampler| {
        sampler.script_gpu(
            (0..=20)
                .map(|_| {
                    Ok(GpuReading {
                        gpus: vec![with_vram.clone()],
                    })
                })
                .collect(),
        );
    });
    let mut core = Core::new(resident_options(dir.path()), fake.handle()).expect("resident core");
    set_indicator(&mut core, "vram", false, false);
    core.set_panel(Some(Module::Gpu));
    for second in 0..=20 {
        tick(&mut core, second);
    }

    let sampled = *fake.requests().last().expect("the sampler was called");
    assert!(
        sampled.contains(SourceSet::GPU_VRAM),
        "the GPU panel samples the video memory: {sampled:?}"
    );
    let usage = history_row(&core, "gpu.0.usage", 20);
    assert!(
        usage.iter().any(|value| !value.is_nan()),
        "the shown gpu indicator keeps its usage: {usage:?}"
    );
    let vram = history_row(&core, "gpu.0.vram", 20);
    assert!(
        vram.iter().all(|value| value.is_nan()),
        "FR-022d: the hidden vram indicator records no vram series: {vram:?}"
    );
}

#[test]
fn a_hidden_net_up_indicator_records_no_net_tx_series_while_net_down_is_shown() {
    let dir = TempDir::new("net-up-hidden");
    let fake = SharedFake::new();
    // Received and sent bytes both grow, so both series would have values.
    let counters: Vec<(u64, u64)> = (0..=20)
        .map(|second| (1_000 * (second + 1), 500 * (second + 1)))
        .collect();
    fake.with(|sampler| {
        sampler.script_network_counters(1, &counters);
    });
    let mut core = Core::new(resident_options(dir.path()), fake.handle()).expect("resident core");
    set_indicator(&mut core, "net.up", false, false);
    for second in 0..=20 {
        tick(&mut core, second);
    }

    let rx = history_row(&core, "net.rx", 20);
    assert!(
        rx.iter().any(|value| !value.is_nan()),
        "the shown net.down indicator keeps net.rx: {rx:?}"
    );
    let tx = history_row(&core, "net.tx", 20);
    assert!(
        tx.iter().all(|value| value.is_nan()),
        "FR-022d: the hidden net.up indicator records no net.tx: {tx:?}"
    );
}

/// Adds the disk setting `slot` on the volume `id`, with its indicator `disk:<slot>` hidden and not
/// kept. The indicator is a copy of `disk:0`, so its styles and thresholds are valid.
fn add_hidden_disk(core: &mut Core, slot: u8, id: &str) {
    let settings: Value = serde_json::from_str(&core.settings_json()).expect("settings JSON");
    let mut disks = settings["disks"].clone();
    disks
        .as_array_mut()
        .expect("disks array")
        .push(json!({ "slot": slot, "id": id, "label": "D:" }));
    let mut indicators = settings["indicators"].clone();
    let list = indicators.as_array_mut().expect("indicators array");
    let mut item = list
        .iter()
        .find(|item| item["id"] == "disk:0")
        .expect("the disk:0 indicator")
        .clone();
    item["id"] = json!(format!("disk:{slot}"));
    item["visible"] = json!(false);
    item["keep_history_hidden"] = json!(false);
    list.push(item);
    core.settings_update(&json!({ "disks": disks, "indicators": indicators }).to_string())
        .expect("the patch is valid");
}

#[test]
fn a_hidden_disk_indicator_records_no_series_of_its_disk_while_another_disk_is_shown() {
    let dir = TempDir::new("disk-hidden");
    let fake = SharedFake::new();
    let system = VolumeInfo {
        system: true,
        ..volume("vol-c")
    };
    let data = volume("vol-d");
    let reading = DiskReading {
        volumes: vec![system.clone(), data.clone()],
        io: Vec::new(),
    };
    fake.with(|sampler| {
        sampler
            .add_volume(system.clone())
            .add_volume(data.clone())
            .script_disk((0..=5).map(|_| Ok(reading.clone())).collect());
    });
    let mut core = Core::new(resident_options(dir.path()), fake.handle()).expect("resident core");
    add_hidden_disk(&mut core, 1, "vol-d");
    for second in 0..=5 {
        tick(&mut core, second);
    }

    let system_row = history_row(&core, "disk.vol-c.used", 5);
    assert!(
        system_row.iter().any(|value| !value.is_nan()),
        "the shown disk:0 indicator keeps the space of its volume: {system_row:?}"
    );
    let data_row = history_row(&core, "disk.vol-d.used", 5);
    assert!(
        data_row.iter().all(|value| value.is_nan()),
        "FR-022d: the hidden disk:1 indicator records no series of vol-d: {data_row:?}"
    );
}

#[test]
fn a_series_hidden_during_the_session_writes_no_open_bucket_at_exit() {
    let dir = TempDir::new("exit-hidden");
    let fake = SharedFake::new();
    fake.with(|sampler| {
        sampler
            .script_cpu((0..=8).map(cpu).collect())
            .script_memory(vec![memory_half_used()]);
    });
    {
        let mut core =
            Core::new(resident_options(dir.path()), fake.handle()).expect("resident core");
        // Bucket 0 stays open: cpu.user has no completed bucket before the indicator is hidden.
        for second in 0..=5 {
            tick(&mut core, second);
        }
        set_indicator(&mut core, "cpu", false, false);
        for second in 6..=8 {
            tick(&mut core, second);
        }
        core.close();
    }

    let core =
        Core::new(resident_options(dir.path()), SharedFake::new().handle()).expect("resident core");
    let row = history_row(&core, "cpu.user", 8);
    assert!(
        row.iter().all(|value| value.is_nan()),
        "AGENTS.md: a hidden indicator without keep_history_hidden writes no open bucket at exit: {row:?}"
    );
}

#[test]
fn a_history_file_that_cannot_be_read_is_an_io_error_of_the_query() {
    let dir = TempDir::new("history-unreadable");
    session(&dir, 0..=5, |second| 1_000 * (second + 1));
    let path = dir.path().join("history.vtr");
    let core =
        Core::new(resident_options(dir.path()), SharedFake::new().handle()).expect("resident core");
    // The file is replaced by a folder after the core has opened it, so the next read fails.
    fs::remove_file(&path).expect("remove the history file");
    fs::create_dir(&path).expect("a folder in its place of the file");

    let result = core.history_query("cpu.user", 240, 24, wall(20));
    assert!(
        matches!(result, Err(CoreError::Io(_))),
        "a read error is reported, not turned into gaps: {result:?}"
    );
}

#[test]
fn a_second_close_writes_nothing_and_a_closed_core_refuses_ticks_and_updates() {
    let dir = TempDir::new("close-twice");
    let fake = SharedFake::new();
    fake.with(|sampler| {
        sampler
            .script_cpu((0..=5).map(cpu).collect())
            .script_memory(vec![memory_half_used()]);
    });
    let mut core = Core::new(resident_options(dir.path()), fake.handle()).expect("resident core");
    for second in 0..=5 {
        tick(&mut core, second);
    }
    core.close();
    core.close();

    let diagnostics = String::from_utf8(core.diagnostics_drain()).expect("UTF-8 lines");
    assert_eq!(
        diagnostics.matches("core_closed").count(),
        1,
        "the close is recorded once: {diagnostics}"
    );
    assert!(
        matches!(
            core.tick(mono(6), wall(6), 0),
            Err(CoreError::InvalidArgument(_))
        ),
        "a closed handle refuses ticks"
    );
    assert!(
        matches!(
            core.settings_update(r#"{"update_interval_s": 2}"#),
            Err(CoreError::InvalidArgument(_))
        ),
        "a closed handle refuses updates"
    );
}

#[test]
fn dropping_a_core_without_closing_it_writes_its_open_buckets() {
    let dir = TempDir::new("drop-flush");
    let fake = SharedFake::new();
    fake.with(|sampler| {
        sampler
            .script_cpu((0..=5).map(cpu).collect())
            .script_memory(vec![memory_half_used()]);
    });
    {
        let mut core =
            Core::new(resident_options(dir.path()), fake.handle()).expect("resident core");
        for second in 0..=5 {
            tick(&mut core, second);
        }
        // Bucket 0 is still open: no sample of bucket 10 has arrived, and no close was called.
    }

    let core =
        Core::new(resident_options(dir.path()), SharedFake::new().handle()).expect("resident core");
    let row = history_row(&core, "cpu.user", 8);
    assert!(
        row.iter().any(|value| !value.is_nan()),
        "the drop writes the open bucket of the kept series: {row:?}"
    );
}
