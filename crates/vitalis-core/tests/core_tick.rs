//! Integration tests for `Core::tick` and the calls around it: the sources the planner asks the
//! sampler for, the frame flags, the layout and the settings round trip.

mod common;

use common::{cpu, gpu, memory_half_used, resident_options, settings_options, volume};
use common::{SharedFake, TempDir, BASE_WALL_MS};
use serde_json::{json, Value};
use std::fs;
use vitalis_core::capabilities;
use vitalis_core::catalog::Module;
use vitalis_core::frame::{VT_FRAME_CAPABILITIES_CHANGED, VT_FRAME_WEATHER_DUE};
use vitalis_core::settings::{self, Settings};
use vitalis_core::{Core, CoreError};
use vitalis_sensors::{FpsReading, LatencyReading, Reason, SourceSet};

/// The Open-Meteo answer of a clear day (tests/fixtures/open-meteo/ok_clear.json: 24.6 degrees).
const OK_CLEAR: &[u8] = include_bytes!("fixtures/open-meteo/ok_clear.json");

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

/// Settings patch that hides every indicator.
fn hide_all(core: &mut Core) {
    let mut settings: Value = serde_json::from_str(&core.settings_json()).expect("settings JSON");
    for item in settings["indicators"]
        .as_array_mut()
        .expect("indicators array")
    {
        item["visible"] = json!(false);
    }
    set_settings(core, json!({ "indicators": settings["indicators"] }));
}

const LISBOA: &str =
    r#"{"name": "Lisboa", "country": "Portugal", "latitude": 38.7223, "longitude": -9.1393}"#;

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
    assert!(core.layout_revision() > revision, "the layout changed");
    assert_eq!(slot_of(&core, "mem"), None);

    tick(&mut core, 1);
    assert!(
        !last_request(&fake).contains(SourceSet::MEMORY),
        "a hidden indicator reads nothing"
    );
    assert!(
        last_request(&fake).contains(SourceSet::CPU),
        "CPU is still shown"
    );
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
fn disabled_latency_fps_and_weather_make_no_requests_and_raise_no_weather_flag() {
    let dir = TempDir::new("optional-off");
    let fake = SharedFake::new();
    let mut core = resident(&dir, &fake);
    for second in 0..3 {
        let (flags, _) = tick(&mut core, second);
        assert_eq!(flags & VT_FRAME_WEATHER_DUE, 0, "weather is off by default");
    }

    // Weather enabled without a place is still off: no place, no request.
    set_settings(
        &mut core,
        json!({"weather": {"enabled": true, "place": null}}),
    );
    let (flags, _) = tick(&mut core, 3);
    assert_eq!(flags & VT_FRAME_WEATHER_DUE, 0);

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

#[test]
fn weather_is_due_on_the_first_tick_then_only_after_the_answer_and_its_interval() {
    let dir = TempDir::new("weather-due");
    let fake = SharedFake::new();
    let mut core = resident(&dir, &fake);
    set_settings(
        &mut core,
        json!({"weather": {"enabled": true, "place": serde_json::from_str::<Value>(LISBOA).expect("place")}}),
    );
    set_visible(&mut core, "weather", true);
    assert!(core
        .weather_request_url()
        .expect("a place is set")
        .contains("latitude=38.7223&longitude=-9.1393"));

    let (first, _) = tick(&mut core, 0);
    assert_ne!(
        first & VT_FRAME_WEATHER_DUE,
        0,
        "the first tick asks for the forecast"
    );
    let slot = slot_of(&core, "weather").expect("the weather slot is shown");
    assert_eq!(
        core.readings()[slot].reason,
        Reason::Offline.code(),
        "no answer yet"
    );

    let (second, _) = tick(&mut core, 1);
    assert_eq!(
        second & VT_FRAME_WEATHER_DUE,
        0,
        "the request is still in flight"
    );

    core.weather_response(200, OK_CLEAR, wall(2));
    tick(&mut core, 3);
    let reading = core.readings()[slot];
    assert!(
        (reading.value - 24.6).abs() < 0.01,
        "the answer is shown: {}",
        reading.value
    );

    let (early, _) = tick(&mut core, 2 + 1_799);
    assert_eq!(early & VT_FRAME_WEATHER_DUE, 0, "not due before 30 minutes");
    let (due, _) = tick(&mut core, 2 + 1_800);
    assert_ne!(
        due & VT_FRAME_WEATHER_DUE,
        0,
        "due 30 minutes after the answer"
    );
}

#[test]
fn a_failed_weather_answer_waits_five_minutes_before_asking_again() {
    let dir = TempDir::new("weather-backoff");
    let fake = SharedFake::new();
    let mut core = resident(&dir, &fake);
    set_settings(
        &mut core,
        json!({"weather": {"enabled": true, "place": serde_json::from_str::<Value>(LISBOA).expect("place")}}),
    );

    let (first, _) = tick(&mut core, 0);
    assert_ne!(first & VT_FRAME_WEATHER_DUE, 0);
    core.weather_response(500, b"", wall(1));

    let (early, _) = tick(&mut core, 1 + 299);
    assert_eq!(
        early & VT_FRAME_WEATHER_DUE,
        0,
        "backoff: not yet five minutes"
    );
    let (due, _) = tick(&mut core, 1 + 300);
    assert_ne!(
        due & VT_FRAME_WEATHER_DUE,
        0,
        "five minutes after the failure"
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
    assert!(core.capabilities_json().contains("Test GPU"));

    let (flags, _) = tick(&mut core, 61);
    assert_eq!(
        flags & VT_FRAME_CAPABILITIES_CHANGED,
        0,
        "the flag is for one frame"
    );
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
    assert!(!dir.path().join("settings.json").exists());
    let loaded: Settings = serde_json::from_str(&core.settings_json()).expect("settings JSON");
    assert_eq!(loaded, Settings::default());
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

    let capabilities_json = settings_core.capabilities_json();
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
