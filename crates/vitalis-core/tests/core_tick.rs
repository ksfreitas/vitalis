//! Integration tests for `Core::tick` and the calls around it: the sources the planner asks the
//! sampler for, the frame flags, the layout and the settings round trip.

mod common;

use common::{cpu, gpu, memory_half_used, resident_options, settings_options, volume};
use common::{SharedFake, TempDir, BASE_WALL_MS};
use serde_json::{json, Value};
use std::fs;
use vitalis_core::capabilities;
use vitalis_core::catalog::Module;
use vitalis_core::frame::VT_FRAME_CAPABILITIES_CHANGED;
use vitalis_core::history::query::decode;
use vitalis_core::settings::{self, DisplayMode, Settings};
use vitalis_core::{Activity, Core, CoreError};
use vitalis_sensors::{
    FpsReading, LatencyReading, MemoryPressure, ProbeResult, Reason, SensorStatus, SensorStatuses,
    SourceSet,
};

/// Monotonic milliseconds of test second `second`.
fn mono(second: u64) -> u64 {
    second * 1_000
}

/// Wall-clock milliseconds of test second `second`.
fn wall(second: u64) -> i64 {
    BASE_WALL_MS + second as i64 * 1_000
}

/// A resident core on `dir` whose sampler is `fake`.
fn resident(dir: &TempDir, fake: &SharedFake) -> Core {
    Core::new(resident_options(dir.path()), fake.handle()).expect("resident core")
}

/// Ticks once at test second `second`; returns the frame's flags and reading count.
fn tick(core: &mut Core, second: u64) -> (u32, u32) {
    let frame = core
        .tick(mono(second), wall(second), 0)
        .expect("tick of a resident core");
    (frame.flags, frame.count)
}

/// The `wanted` set of the last tick.
fn last_request(fake: &SharedFake) -> SourceSet {
    *fake.requests().last().expect("the sampler was called")
}

/// How many times the core called `suspend_optional` on the sampler.
fn suspend_calls(fake: &SharedFake) -> usize {
    fake.with(|sampler| sampler.suspend_calls())
}

/// Applies a settings patch through the core and checks that it was accepted.
fn set_settings(core: &mut Core, patch: Value) {
    core.settings_update(&patch.to_string())
        .expect("the patch is valid");
}

/// Shows or hides the indicator `id`. The indicators array is replaced whole by the patch.
fn set_visible(core: &mut Core, id: &str, visible: bool) {
    let mut settings: Value = serde_json::from_str(&core.settings_json()).expect("settings JSON");
    for item in settings["indicators"]
        .as_array_mut()
        .expect("indicators array")
    {
        if item["id"] == id {
            item["visible"] = json!(visible);
        }
    }
    set_settings(core, json!({ "indicators": settings["indicators"] }));
}

/// Layout slot number of the indicator `indicator`, if it is shown.
fn slot_of(core: &Core, indicator: &str) -> Option<usize> {
    let layout: Value = serde_json::from_str(&core.layout_json()).expect("layout JSON");
    layout["slots"]
        .as_array()
        .expect("slots array")
        .iter()
        .find(|slot| slot["indicator"] == indicator)
        .map(|slot| slot["slot"].as_u64().expect("slot number") as usize)
}

/// Number of slots in the layout.
fn slot_count(core: &Core) -> usize {
    let layout: Value = serde_json::from_str(&core.layout_json()).expect("layout JSON");
    layout["slots"].as_array().expect("slots array").len()
}

/// The value of the `net.down` reading after the last tick.
fn net_down_value(core: &Core) -> f32 {
    let slot = slot_of(core, "net.down").expect("net.down is shown by default");
    core.readings()[slot].value
}

/// Sets `keep_history_hidden` of the indicator `id`. The indicators array is replaced whole by the patch.
fn set_keep_history(core: &mut Core, id: &str, keep: bool) {
    let mut settings: Value = serde_json::from_str(&core.settings_json()).expect("settings JSON");
    for item in settings["indicators"]
        .as_array_mut()
        .expect("indicators array")
    {
        if item["id"] == id {
            item["keep_history_hidden"] = json!(keep);
        }
    }
    set_settings(core, json!({ "indicators": settings["indicators"] }));
}

/// Settings patch that hides every indicator and turns off the history of every one, so that
/// nothing is read (the default keeps the history of a hidden indicator).
fn hide_all(core: &mut Core) {
    let mut settings: Value = serde_json::from_str(&core.settings_json()).expect("settings JSON");
    for item in settings["indicators"]
        .as_array_mut()
        .expect("indicators array")
    {
        item["visible"] = json!(false);
        item["keep_history_hidden"] = json!(false);
    }
    set_settings(core, json!({ "indicators": settings["indicators"] }));
}

#[test]
fn default_settings_tick_returns_one_reading_per_layout_slot() {
    let dir = TempDir::new("default-count");
    let fake = SharedFake::new();
    fake.with(|sampler| {
        sampler
            .script_cpu(vec![cpu(0)])
            .script_memory(vec![memory_half_used()]);
    });
    let mut core = resident(&dir, &fake);

    let (_, count) = tick(&mut core, 0);

    assert!(count > 0, "the default settings show indicators");
    assert_eq!(count as usize, slot_count(&core));
    assert_eq!(core.readings().len(), count as usize);
}

#[test]
fn hiding_every_indicator_with_nothing_optional_samples_nothing() {
    let dir = TempDir::new("all-hidden");
    let fake = SharedFake::new();
    let mut core = resident(&dir, &fake);
    hide_all(&mut core);

    for second in 0..3 {
        let (_, count) = tick(&mut core, second);
        assert_eq!(count, 0, "no slot is shown");
    }

    let requests = fake.requests();
    assert_eq!(
        requests.len(),
        3,
        "the sampler is still called on each tick"
    );
    assert!(
        requests.iter().all(|wanted| wanted.is_empty()),
        "FR-029: nothing is read, got {requests:?}"
    );
}

#[test]
fn hiding_an_indicator_stops_its_source_on_the_next_tick_and_bumps_the_layout_revision() {
    let dir = TempDir::new("hide-one");
    let fake = SharedFake::new();
    fake.with(|sampler| {
        sampler
            .script_cpu(vec![cpu(0), cpu(1), cpu(2)])
            .script_memory(vec![memory_half_used()]);
    });
    let mut core = resident(&dir, &fake);
    tick(&mut core, 0);
    assert!(last_request(&fake).contains(SourceSet::MEMORY));
    let revision = core.layout_revision();

    set_visible(&mut core, "mem", false);
    // The history of a hidden mem is off too: with it on (the default) the memory is still read.
    set_keep_history(&mut core, "mem", false);
    assert!(core.layout_revision() > revision, "the layout changed");
    assert_eq!(slot_of(&core, "mem"), None);

    tick(&mut core, 1);
    assert!(
        !last_request(&fake).contains(SourceSet::MEMORY),
        "a hidden indicator without its history reads nothing"
    );
    assert!(
        last_request(&fake).contains(SourceSet::CPU),
        "CPU is still shown"
    );
}

#[test]
fn a_hidden_indicator_keeps_reading_its_source_while_its_history_is_kept_by_default() {
    // Owner decision (2026-12-06): the default keeps the history of a hidden indicator, so it still
    // reads its value source. The layout leaves it out.
    let dir = TempDir::new("keep-default");
    let fake = SharedFake::new();
    fake.with(|sampler| {
        sampler
            .script_cpu(vec![cpu(0), cpu(1)])
            .script_memory(vec![memory_half_used()]);
    });
    let mut core = resident(&dir, &fake);
    set_visible(&mut core, "mem", false);

    tick(&mut core, 0);

    assert!(
        last_request(&fake).contains(SourceSet::MEMORY),
        "the default keeps the history of a hidden mem: {:?}",
        last_request(&fake)
    );
    assert_eq!(slot_of(&core, "mem"), None, "hidden: not in the layout");
}

#[test]
fn turning_history_off_makes_a_hidden_indicator_free() {
    // Disabled means free: once the history of a hidden tmp is off, no tick asks for thermal data.
    let dir = TempDir::new("history-off");
    let fake = SharedFake::new();
    let mut core = resident(&dir, &fake);

    tick(&mut core, 0);
    assert!(
        last_request(&fake).contains(SourceSet::THERMAL),
        "the default keeps the history of a hidden tmp"
    );

    set_keep_history(&mut core, "tmp", false);
    let before = fake.requests().len();
    for second in 1..=3 {
        tick(&mut core, second);
    }
    for wanted in &fake.requests()[before..] {
        assert!(!wanted.contains(SourceSet::THERMAL), "{wanted:?}");
    }
}

#[test]
fn an_open_panel_adds_its_sources_and_closing_it_removes_them() {
    let dir = TempDir::new("panel");
    let fake = SharedFake::new();
    let mut core = resident(&dir, &fake);

    core.set_panel(Some(Module::Cpu));
    tick(&mut core, 0);
    let opened = last_request(&fake);
    assert!(opened.contains(SourceSet::CPU_DETAIL), "{opened:?}");
    assert!(opened.contains(SourceSet::PROCESSES), "{opened:?}");

    core.set_panel(None);
    tick(&mut core, 1);
    let closed = last_request(&fake);
    assert!(!closed.contains(SourceSet::CPU_DETAIL), "{closed:?}");
    assert!(!closed.contains(SourceSet::PROCESSES), "{closed:?}");
    assert!(
        closed.contains(SourceSet::CPU),
        "the visible CPU indicator stays"
    );
}

#[test]
fn disabled_latency_and_fps_make_no_requests() {
    let dir = TempDir::new("optional-off");
    let fake = SharedFake::new();
    let mut core = resident(&dir, &fake);
    for second in 0..3 {
        tick(&mut core, second);
    }

    for wanted in fake.requests() {
        assert!(!wanted.contains(SourceSet::LATENCY), "{wanted:?}");
        assert!(!wanted.contains(SourceSet::FPS), "{wanted:?}");
    }
}

#[test]
fn enabled_latency_and_fps_are_requested_and_their_settings_reach_the_sampler() {
    let dir = TempDir::new("optional-on");
    let fake = SharedFake::new();
    fake.with(|sampler| {
        sampler
            .script_latency(vec![Ok(LatencyReading { ms: 12.5 })])
            .script_fps(vec![Ok(FpsReading { fps: 60.0 })]);
    });
    let mut core = resident(&dir, &fake);
    set_settings(
        &mut core,
        json!({"latency": {"enabled": true, "target": "gateway"}, "fps": {"enabled": true}}),
    );

    tick(&mut core, 0);

    let wanted = last_request(&fake);
    assert!(wanted.contains(SourceSet::LATENCY), "{wanted:?}");
    assert!(wanted.contains(SourceSet::FPS), "{wanted:?}");
    let (target, fps_enabled) = fake.with(|sampler| {
        (
            sampler.latency_target().map(str::to_owned),
            sampler.fps_enabled(),
        )
    });
    assert_eq!(target.as_deref(), Some("gateway"));
    assert!(fps_enabled);
}

/// The `process_rows` setting reaches the sampler: the default on the first tick, and the new value after a change.
#[test]
fn the_process_rows_setting_reaches_the_sampler() {
    let dir = TempDir::new("process-rows");
    let fake = SharedFake::new();
    let mut core = resident(&dir, &fake);

    tick(&mut core, 0);
    assert_eq!(
        fake.with(|sampler| sampler.process_rows()),
        Some(settings::DEFAULT_PROCESS_ROWS as usize),
        "the default reaches the sampler on the first tick"
    );

    set_settings(&mut core, json!({"process_rows": 7}));
    tick(&mut core, 1);
    assert_eq!(
        fake.with(|sampler| sampler.process_rows()),
        Some(7),
        "the new value reaches the sampler on the next tick"
    );
}

#[test]
fn capabilities_are_written_on_start_and_rewritten_with_a_flag_when_a_gpu_appears() {
    let dir = TempDir::new("capabilities");
    let fake = SharedFake::new();
    let mut core = resident(&dir, &fake);
    let path = dir.path().join("capabilities.json");
    assert!(path.exists(), "written on start");
    assert!(capabilities::read_file(dir.path())
        .expect("readable capabilities")
        .gpus
        .is_empty());

    let (flags, _) = tick(&mut core, 0);
    assert_eq!(flags & VT_FRAME_CAPABILITIES_CHANGED, 0);

    fake.with(|sampler| {
        sampler.add_gpu(gpu(0, "Test GPU"));
    });
    // The hardware is probed again once a minute of monotonic time.
    let (flags, _) = tick(&mut core, 60);
    assert_ne!(flags & VT_FRAME_CAPABILITIES_CHANGED, 0, "the GPU is new");
    assert!(fs::read_to_string(&path)
        .expect("file")
        .contains("Test GPU"));
    assert!(core
        .capabilities_json()
        .expect("the resident document")
        .contains("Test GPU"));

    let (flags, _) = tick(&mut core, 61);
    assert_eq!(
        flags & VT_FRAME_CAPABILITIES_CHANGED,
        0,
        "the flag is for one frame"
    );
}

#[test]
fn a_new_sensor_status_rewrites_capabilities_on_the_next_probe() {
    // An elevated process can learn its sensor statuses after the start: the new status alone must rewrite the file.
    let dir = TempDir::new("capabilities-sensors");
    let fake = SharedFake::new();
    let mut core = resident(&dir, &fake);
    // The first tick only starts the probe interval.
    tick(&mut core, 0);
    let path = dir.path().join("capabilities.json");
    let before: Value =
        serde_json::from_str(&fs::read_to_string(&path).expect("file")).expect("JSON");
    assert!(before.get("sensors").is_none(), "no status yet, no object");

    fake.with(|sampler| {
        sampler.set_probe(ProbeResult {
            sensors: SensorStatuses {
                cpu_temperature: Some(SensorStatus::DriverMissing),
                ..SensorStatuses::default()
            },
            ..ProbeResult::default()
        });
    });
    // The hardware is probed again once a minute of monotonic time.
    let (flags, _) = tick(&mut core, 60);
    assert_ne!(
        flags & VT_FRAME_CAPABILITIES_CHANGED,
        0,
        "the sensor status is new"
    );
    let after: Value =
        serde_json::from_str(&fs::read_to_string(&path).expect("file")).expect("JSON");
    let status = &after["sensors"]["cpu_temperature"];
    assert_eq!(status, &json!("driver_missing"));
}

#[test]
fn a_volume_notice_probes_again_on_the_next_tick_and_requests_disk_space() {
    let dir = TempDir::new("volume-notice");
    let fake = SharedFake::new();
    let mut core = resident(&dir, &fake);
    tick(&mut core, 0);
    tick(&mut core, 1);
    assert!(
        !last_request(&fake).contains(SourceSet::DISK_SPACE),
        "once a minute at most"
    );

    fake.with(|sampler| {
        sampler.add_volume(volume("vol-d"));
    });
    core.notify_volume_change();
    let (flags, _) = tick(&mut core, 2);

    assert_ne!(
        flags & VT_FRAME_CAPABILITIES_CHANGED,
        0,
        "the volume is new"
    );
    assert!(last_request(&fake).contains(SourceSet::DISK_SPACE));
}

#[test]
fn invalid_settings_json_is_moved_aside_and_the_defaults_load_with_a_diagnostic() {
    let dir = TempDir::new("corrupt-settings");
    fs::write(dir.path().join("settings.json"), b"{ not json").expect("write");
    let fake = SharedFake::new();

    let mut core = resident(&dir, &fake);

    assert!(dir.path().join("settings.json.corrupt").exists());
    assert!(
        dir.path().join("settings.json").is_file(),
        "the defaults are written back, so the next load gives the tray"
    );
    let loaded: Settings = serde_json::from_str(&core.settings_json()).expect("settings JSON");
    // A file was there, so the installation is not new: the defaults apply, on the tray.
    let expected = Settings {
        display_mode: DisplayMode::Tray,
        ..Settings::default()
    };
    assert_eq!(loaded, expected);
    let diagnostics = String::from_utf8(core.diagnostics_drain()).expect("UTF-8 lines");
    assert!(diagnostics.contains("settings_corrupt"), "{diagnostics}");
}

#[test]
fn the_settings_role_refuses_ticks_writes_settings_and_reads_the_capabilities_file() {
    let dir = TempDir::new("settings-role");
    {
        // The resident core writes capabilities.json when it starts.
        let fake = SharedFake::new();
        let _resident = resident(&dir, &fake);
    }
    let mut settings_core = Core::new(settings_options(dir.path()), None).expect("settings core");

    assert_eq!(
        settings_core.tick(0, BASE_WALL_MS, 0).err(),
        Some(CoreError::Unsupported)
    );
    settings_core
        .settings_update(r#"{"update_interval_s": 3}"#)
        .expect("the update is valid");
    assert_eq!(settings::load(dir.path()).settings.update_interval_s, 3);

    let capabilities_json = settings_core
        .capabilities_json()
        .expect("the resident wrote the document");
    assert!(
        capabilities::parse(&capabilities_json).is_ok(),
        "{capabilities_json}"
    );
    assert!(capabilities_json.contains("\"modules\""));
}

#[test]
fn a_rejected_settings_update_leaves_the_memory_and_the_file_unchanged() {
    let dir = TempDir::new("rejected-patch");
    let fake = SharedFake::new();
    let mut core = resident(&dir, &fake);
    set_settings(&mut core, json!({"update_interval_s": 2}));
    let file = dir.path().join("settings.json");
    let file_before = fs::read(&file).expect("settings file");
    let json_before = core.settings_json();
    let revision_before = core.layout_revision();

    let out_of_range = core.settings_update(r#"{"update_interval_s": 99}"#).err();
    assert!(
        matches!(&out_of_range, Some(CoreError::Validation(found)) if found.field == "update_interval_s"),
        "{out_of_range:?}"
    );
    let unknown = core
        .settings_update(r#"{"indicators": [{"id": "nope"}]}"#)
        .err();
    assert!(
        matches!(unknown, Some(CoreError::Validation(_))),
        "{unknown:?}"
    );
    let not_json = core.settings_update("{").err();
    assert!(
        matches!(not_json, Some(CoreError::Validation(_))),
        "{not_json:?}"
    );

    assert_eq!(core.settings_json(), json_before);
    assert_eq!(fs::read(&file).expect("settings file"), file_before);
    assert_eq!(core.layout_revision(), revision_before);
}

#[test]
fn settings_reload_applies_a_change_from_the_settings_role_and_bumps_the_revision_once() {
    let dir = TempDir::new("reload");
    let fake = SharedFake::new();
    let mut core = resident(&dir, &fake);
    let revision = core.layout_revision();

    let mut settings_core = Core::new(settings_options(dir.path()), None).expect("settings core");
    settings_core
        .settings_update(r#"{"update_interval_s": 4}"#)
        .expect("the update is valid");

    core.settings_reload();
    let loaded: Settings = serde_json::from_str(&core.settings_json()).expect("settings JSON");
    assert_eq!(loaded.update_interval_s, 4);
    assert_eq!(core.layout_revision(), revision + 1, "the content changed");

    core.settings_reload();
    assert_eq!(
        core.layout_revision(),
        revision + 1,
        "nothing changed since"
    );
}

#[test]
fn an_unreadable_state_file_is_kept_and_its_content_is_merged_once_it_reads_again() {
    let dir = TempDir::new("state-unreadable");
    // A directory named state.json cannot be read as a file.
    let state_path = dir.path().join("state.json");
    fs::create_dir(&state_path).expect("create the directory");
    let fake = SharedFake::new();
    let mut core = resident(&dir, &fake);
    let diagnostics = String::from_utf8(core.diagnostics_drain()).expect("UTF-8 lines");
    assert!(diagnostics.contains("state_unreadable"), "{diagnostics}");

    // The hint is a change: the write it asks for is refused while the file cannot be read.
    assert!(core.take_first_run_hint());
    assert!(state_path.is_dir(), "the entry is not replaced");

    // Once the file reads, the next write keeps its members and the hint given in memory.
    fs::remove_dir(&state_path).expect("remove the directory");
    fs::write(
        &state_path,
        r#"{"schema": 1, "first_run_hint_shown": false, "kept_by_a_newer_writer": 7}"#,
    )
    .expect("write the state file");
    core.close();

    let stored: Value =
        serde_json::from_str(&fs::read_to_string(&state_path).expect("read the state file"))
            .expect("the state file is JSON");
    assert_eq!(stored["first_run_hint_shown"], json!(true));
    assert_eq!(stored["kept_by_a_newer_writer"], json!(7));
}

#[test]
fn a_paused_tick_returns_the_last_frame_without_computing_a_new_one() {
    let dir = TempDir::new("paused-frame");
    let fake = SharedFake::new();
    fake.with(|sampler| {
        sampler
            .script_cpu((0..=2).map(cpu).collect())
            .script_memory(vec![memory_half_used()]);
    });
    let mut core = resident(&dir, &fake);
    let revision = core
        .tick(mono(0), wall(0), 0)
        .expect("tick of a resident core")
        .revision;

    core.set_activity(Activity::Paused);
    let frame = core
        .tick(mono(1), wall(1), 0)
        .expect("a paused tick returns the last frame");
    assert_eq!(
        frame.revision, revision,
        "no frame is computed while paused"
    );

    core.set_activity(Activity::Active);
    let frame = core.tick(mono(2), wall(2), 0).expect("tick after resume");
    assert_eq!(frame.revision, revision + 1, "one frame per active tick");
}

#[test]
fn a_pause_suspends_the_sampler_once_and_paused_ticks_do_not_repeat_it() {
    let dir = TempDir::new("suspend-once");
    let fake = SharedFake::new();
    fake.with(|sampler| {
        sampler.script_cpu((0..=4).map(cpu).collect());
    });
    let mut core = resident(&dir, &fake);
    tick(&mut core, 0);
    assert_eq!(suspend_calls(&fake), 0, "an active tick does not suspend");

    core.set_activity(Activity::Paused);
    assert_eq!(suspend_calls(&fake), 1, "the pause suspends once");

    let requests = fake.requests().len();
    core.set_activity(Activity::Paused);
    for second in 1..=3 {
        core.tick(mono(second), wall(second), 0)
            .expect("a paused tick returns the last frame");
    }
    assert_eq!(
        suspend_calls(&fake),
        1,
        "a repeated pause and paused ticks do not suspend again"
    );
    assert_eq!(
        fake.requests().len(),
        requests,
        "paused ticks ask the sampler for nothing"
    );
}

#[test]
fn resuming_samples_normally_and_the_next_pause_suspends_again() {
    let dir = TempDir::new("suspend-resume");
    let fake = SharedFake::new();
    fake.with(|sampler| {
        sampler.script_cpu((0..=5).map(cpu).collect());
    });
    let mut core = resident(&dir, &fake);
    tick(&mut core, 0);
    core.set_activity(Activity::Paused);
    core.tick(mono(1), wall(1), 0)
        .expect("a paused tick returns the last frame");

    core.set_activity(Activity::Active);
    assert_eq!(suspend_calls(&fake), 1, "resuming does not suspend");
    let requests = fake.requests().len();
    tick(&mut core, 2);
    assert_eq!(
        fake.requests().len(),
        requests + 1,
        "the first tick after the resume samples"
    );
    assert!(
        last_request(&fake).contains(SourceSet::CPU),
        "{:?}",
        last_request(&fake)
    );

    core.set_activity(Activity::Paused);
    assert_eq!(suspend_calls(&fake), 2, "a later pause suspends again");
}

#[test]
fn a_resumed_latency_probe_is_requested_again_on_the_first_tick() {
    let dir = TempDir::new("suspend-latency");
    let fake = SharedFake::new();
    fake.with(|sampler| {
        sampler.script_latency(vec![Ok(LatencyReading { ms: 12.5 })]);
    });
    let mut core = resident(&dir, &fake);
    set_settings(
        &mut core,
        json!({"latency": {"enabled": true, "target": "gateway"}}),
    );
    tick(&mut core, 0);
    assert!(last_request(&fake).contains(SourceSet::LATENCY));

    core.set_activity(Activity::Paused);
    assert_eq!(suspend_calls(&fake), 1, "the pause suspends the probe");
    core.tick(mono(1), wall(1), 0)
        .expect("a paused tick returns the last frame");

    core.set_activity(Activity::Active);
    tick(&mut core, 2);
    assert!(
        last_request(&fake).contains(SourceSet::LATENCY),
        "the probe is requested again after the resume: {:?}",
        last_request(&fake)
    );
}

#[test]
fn resuming_drops_the_network_counters_so_the_first_tick_shows_no_rate_spike() {
    let dir = TempDir::new("resume-rate");
    let fake = SharedFake::new();
    fake.with(|sampler| {
        // The third sample is read after the pause, and its counter is far ahead of the second.
        sampler.script_network_counters(1, &[(1_000, 0), (2_000, 0), (1_000_000, 0)]);
    });
    let mut core = resident(&dir, &fake);
    tick(&mut core, 0);
    tick(&mut core, 1);
    assert!((net_down_value(&core) - 1_000.0).abs() < 0.01);

    core.set_activity(Activity::Paused);
    core.set_activity(Activity::Active);
    tick(&mut core, 10);
    assert!(
        (net_down_value(&core) - 1_000.0).abs() < 0.01,
        "the first tick after a pause keeps the last rate instead of a rate over the pause: {}",
        net_down_value(&core)
    );
}

#[test]
fn resuming_a_core_that_was_not_paused_keeps_the_network_counters() {
    let dir = TempDir::new("resume-active");
    let fake = SharedFake::new();
    fake.with(|sampler| {
        sampler.script_network_counters(1, &[(1_000, 0), (2_000, 0), (4_000, 0)]);
    });
    let mut core = resident(&dir, &fake);
    tick(&mut core, 0);
    tick(&mut core, 1);

    core.set_activity(Activity::Active);
    tick(&mut core, 2);
    assert!(
        (net_down_value(&core) - 2_000.0).abs() < 0.01,
        "nothing was paused, so the rate is taken from the previous tick: {}",
        net_down_value(&core)
    );
}

#[test]
fn the_hardware_is_probed_again_only_after_a_full_minute_of_monotonic_time() {
    let dir = TempDir::new("probe-interval");
    let fake = SharedFake::new();
    let mut core = resident(&dir, &fake);
    tick(&mut core, 0);
    fake.with(|sampler| {
        sampler.add_gpu(gpu(0, "Late GPU"));
    });

    let (flags, _) = tick(&mut core, 59);
    assert_eq!(
        flags & VT_FRAME_CAPABILITIES_CHANGED,
        0,
        "59 s: the interval has not passed"
    );
    let (flags, _) = tick(&mut core, 60);
    assert_ne!(
        flags & VT_FRAME_CAPABILITIES_CHANGED,
        0,
        "60 s: the hardware is probed"
    );
}

#[test]
fn a_monotonic_clock_that_goes_back_probes_the_hardware_at_once() {
    let dir = TempDir::new("probe-clock-back");
    let fake = SharedFake::new();
    let mut core = resident(&dir, &fake);
    tick(&mut core, 0);
    // A timed probe at 120 s finds nothing new.
    tick(&mut core, 120);
    fake.with(|sampler| {
        sampler.add_gpu(gpu(0, "Late GPU"));
    });

    // The clock is back at 30 s: the interval counted from 120 s no longer holds.
    let (flags, _) = tick(&mut core, 30);
    assert_ne!(
        flags & VT_FRAME_CAPABILITIES_CHANGED,
        0,
        "the probe runs at once"
    );
    let (flags, _) = tick(&mut core, 31);
    assert_eq!(
        flags & VT_FRAME_CAPABILITIES_CHANGED,
        0,
        "the probe at 30 s starts a new interval"
    );
}

#[test]
fn a_failed_per_process_network_session_is_logged_again_only_after_it_recovers() {
    let dir = TempDir::new("net-processes-recover");
    let fake = SharedFake::new();
    fake.with(|sampler| {
        sampler.script_net_processes(vec![
            Err(Reason::UnsupportedOs),
            Err(Reason::UnsupportedOs),
            Ok(Vec::new()),
            Err(Reason::UnsupportedOs),
        ]);
    });
    let mut core = resident(&dir, &fake);
    core.set_panel(Some(Module::Net));
    for second in 0..4 {
        tick(&mut core, second);
    }

    let diagnostics = String::from_utf8(core.diagnostics_drain()).expect("UTF-8 lines");
    assert_eq!(
        diagnostics.matches("net_processes_failed").count(),
        2,
        "logged when the failure begins, and again after the list recovered: {diagnostics}"
    );
}

#[test]
fn a_per_process_network_list_that_needs_elevation_is_not_logged() {
    let dir = TempDir::new("net-processes-elevation");
    let fake = SharedFake::new();
    fake.with(|sampler| {
        sampler.script_net_processes(vec![Err(Reason::NeedsElevation)]);
    });
    let mut core = resident(&dir, &fake);
    core.set_panel(Some(Module::Net));
    for second in 0..3 {
        tick(&mut core, second);
    }

    let diagnostics = String::from_utf8(core.diagnostics_drain()).expect("UTF-8 lines");
    assert!(
        !diagnostics.contains("net_processes_failed"),
        "the normal case is not logged: {diagnostics}"
    );
}

/// Memory pressure that reads `10 + k` percent on read `k`, and after `reads` reads reports no
/// sensor. No indicator reads it, so it comes from the background read alone and each read has its
/// own value.
fn pressure_script(reads: usize) -> Vec<vitalis_sensors::Sampled<MemoryPressure>> {
    (0..reads)
        .map(|k| {
            Ok(MemoryPressure {
                level: 0,
                percent: Some(10 + k as u8),
            })
        })
        .chain(std::iter::once(Err(Reason::NoSensor)))
        .collect()
}

/// A resident core with `history_interval_s` set to `interval_s` and a 1 s tick (panel closed, the
/// default indicators monitored) whose memory pressure follows [`pressure_script`].
fn pressure_core(dir: &TempDir, fake: &SharedFake, interval_s: u32, reads: usize) -> Core {
    fake.with(|sampler| {
        sampler
            .script_cpu((0..200).map(cpu).collect())
            .script_memory(vec![memory_half_used()])
            .script_memory_pressure(pressure_script(reads));
    });
    let mut core = resident(dir, fake);
    set_settings(
        &mut core,
        json!({ "history_interval_s": interval_s, "update_interval_s": 1 }),
    );
    core
}

/// The 10 s bars of the memory pressure over `seconds` seconds of the run.
fn pressure_bars(core: &Core, seconds: u32) -> Vec<f32> {
    let bytes = core
        .history_query(
            "mem.pressure",
            seconds,
            seconds / 10,
            wall(u64::from(seconds)),
        )
        .expect("history query");
    decode(&bytes).expect("decodable response").avg.remove(0)
}

/// The test seconds at which the sampler was asked for the memory pressure, one request per tick
/// from second `first`.
fn pressure_reads(fake: &SharedFake, first: u64) -> Vec<u64> {
    fake.requests()
        .iter()
        .enumerate()
        .filter(|(_, set)| set.contains(SourceSet::MEMORY_PRESSURE))
        .map(|(index, _)| first + index as u64)
        .collect()
}

#[test]
fn a_slow_background_interval_leaves_no_empty_window_in_a_series_only_the_background_reads() {
    // Read `k` publishes 10 + k, so a window that shows the wrong read is seen at once.
    let cases: [(u32, Vec<f32>); 3] = [
        (10, (10..20).map(|v| v as f32).collect()),
        (
            30,
            [10.0, 10.0, 10.0, 11.0, 11.0, 11.0, 12.0, 12.0, 12.0, 13.0].to_vec(),
        ),
        (
            60,
            [10.0, 10.0, 10.0, 10.0, 10.0, 10.0, 11.0, 11.0, 11.0, 11.0].to_vec(),
        ),
    ];
    for (interval, expected) in cases {
        let dir = TempDir::new("hold-gaps");
        let fake = SharedFake::new();
        let mut core = pressure_core(&dir, &fake, interval, 20);
        for second in 0..100 {
            tick(&mut core, second);
        }
        let bars = pressure_bars(&core, 100);
        assert_eq!(bars, expected, "interval {interval}");
    }
}

#[test]
fn the_background_read_follows_the_interval_while_the_hold_adds_no_read() {
    // The memory pressure is a history source that no indicator reads: it is read once per interval.
    for (interval, reads) in [(10u32, 10usize), (30, 4), (60, 2)] {
        let dir = TempDir::new("hold-reads");
        let fake = SharedFake::new();
        let mut core = pressure_core(&dir, &fake, interval, 20);
        for second in 0..100 {
            tick(&mut core, second);
        }
        assert_eq!(pressure_reads(&fake, 0).len(), reads, "interval {interval}");
    }
}

#[test]
fn a_changed_interval_applies_on_the_next_read_without_a_restart() {
    // SC-009: the cadence changes with the setting. Reads at 0 on the 60 s interval; the interval
    // becomes 10 s before second 31, so the next read is the first tick after the change.
    let dir = TempDir::new("hold-change");
    let fake = SharedFake::new();
    let mut core = pressure_core(&dir, &fake, 60, 20);
    for second in 0..31 {
        tick(&mut core, second);
    }
    set_settings(&mut core, json!({ "history_interval_s": 10 }));
    for second in 31..100 {
        tick(&mut core, second);
    }
    let expected: Vec<u64> = std::iter::once(0)
        .chain((0..7).map(|k| 31 + 10 * k))
        .collect();
    assert_eq!(pressure_reads(&fake, 0), expected);
}

#[test]
fn resuming_reads_the_background_sources_on_the_first_tick() {
    // The pause releases the kept sources. A pause shorter than the interval must not wait for the
    // next mark to read them again: a delta source needs a read to set its baseline.
    let dir = TempDir::new("hold-resume");
    let fake = SharedFake::new();
    let mut core = pressure_core(&dir, &fake, 10, 20);
    for second in 0..=5 {
        tick(&mut core, second);
    }
    core.set_activity(Activity::Paused);
    core.set_activity(Activity::Active);
    tick(&mut core, 8);
    let reads = pressure_reads(&fake, 0);
    // Request 0 is the first tick; request 6 is the tick after the resume.
    assert_eq!(reads, vec![0, 6]);
}

#[test]
fn a_pause_leaves_its_gap_in_the_history_even_with_a_slow_interval() {
    let dir = TempDir::new("hold-pause");
    let fake = SharedFake::new();
    // One read at second 0; the read after the pause finds no sensor, so only a held value could
    // draw the windows after the resume.
    let mut core = pressure_core(&dir, &fake, 60, 1);
    for second in 0..=20 {
        tick(&mut core, second);
    }
    core.set_activity(Activity::Paused);
    core.set_activity(Activity::Active);
    for second in 40..=69 {
        tick(&mut core, second);
    }
    let row = pressure_bars(&core, 80);
    assert!(
        row[..3].iter().all(|value| value.is_finite()),
        "seconds 0 to 20 were sampled: {row:?}"
    );
    assert!(
        row[3..7].iter().all(|value| value.is_nan()),
        "the held value does not draw across the pause: {row:?}"
    );
}
