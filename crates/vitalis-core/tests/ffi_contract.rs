//! C ABI contract test: every call goes through the exported functions with raw pointers, on a
//! temporary data folder. A resident handle with a fake sampler is made by the Rust-only
//! `ffi::create_with_sampler`; every other handle is made by `vt_create`.

use std::ffi::{c_char, CStr, CString};
use std::path::{Path, PathBuf};
use std::ptr::{self, NonNull};
use std::slice;
use std::sync::{Mutex, MutexGuard, PoisonError};
use std::time::{SystemTime, UNIX_EPOCH};

use serde_json::{json, Value};
use vitalis_core::ffi::{
    self, VtBuffer, VtCore, VtStatus, VT_ACTIVE, VT_ERR_INVALID_ARGUMENT, VT_ERR_INVALID_HANDLE,
    VT_ERR_UNSUPPORTED, VT_ERR_VALIDATION, VT_OK, VT_PAUSED,
};
use vitalis_core::frame::{VtFrame, VtReading};
use vitalis_core::history::file::{HistoryFile, TIER_STEPS_S};
use vitalis_core::history::query;
use vitalis_sensors::fake::FakeSampler;
use vitalis_sensors::{CpuReading, MemoryReading, Sampler};

/// The open-meteo answer that the weather tests pass back to the core.
const OK_CLEAR: &[u8] = include_bytes!("fixtures/open-meteo/ok_clear.json");

/// The tests of this file share the process-wide handle registry. Running them one at a time keeps a
/// stale pointer from meeting a handle that another test created at the same address.
static SERIAL: Mutex<()> = Mutex::new(());

fn serial() -> MutexGuard<'static, ()> {
    SERIAL.lock().unwrap_or_else(PoisonError::into_inner)
}

/// A temporary data folder, removed when the test ends.
struct DataDir {
    path: PathBuf,
}

impl DataDir {
    fn new(name: &str) -> DataDir {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map_or(0, |elapsed| elapsed.as_nanos());
        let path =
            std::env::temp_dir().join(format!("vitalis-ffi-{name}-{}-{nanos}", std::process::id()));
        DataDir { path }
    }
}

impl Drop for DataDir {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.path);
    }
}

/// Options of `vt_create` for `role` on `dir`.
fn options(dir: &Path, role: &str) -> String {
    json!({
        "data_dir": dir.to_string_lossy(),
        "role": role,
        "decimal_sep": ",",
        "group_sep": ".",
        "os": "windows",
    })
    .to_string()
}

/// A fake sampler with scripted CPU and memory readings; the other sources report "no sensor".
fn fake_sampler() -> Box<dyn Sampler> {
    let mut fake = FakeSampler::new();
    fake.script_cpu(vec![Ok(CpuReading {
        idle_ticks: 1_000,
        kernel_ticks: 500,
        user_ticks: 500,
        cores: Vec::new(),
        frequency_mhz: None,
        max_frequency_mhz: None,
    })]);
    fake.script_memory(vec![Ok(MemoryReading {
        total_bytes: 8 << 30,
        used_bytes: 4 << 30,
        available_bytes: 4 << 30,
        cached_bytes: 0,
        commit_used_bytes: 0,
        commit_limit_bytes: 0,
        swap_used_bytes: 0,
        swap_total_bytes: 0,
    })]);
    Box::new(fake)
}

/// A resident handle on `dir`, made by the Rust-only constructor with the fake sampler.
fn resident(dir: &DataDir) -> *mut VtCore {
    ffi::create_with_sampler(&options(&dir.path, "resident"), fake_sampler())
        .expect("the resident handle is created")
}

/// The current wall-clock time in milliseconds. The history tests use it so that the stored times
/// stay within the seven days that the restart keeps.
fn now_ms() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map_or(0, |elapsed| i64::try_from(elapsed.as_millis()).unwrap_or(0))
}

/// Calls `vt_create` with `json`, returning the status and the handle.
fn create_from_c(json: &str) -> (VtStatus, *mut VtCore) {
    let text = CString::new(json).expect("the options have no NUL byte");
    let mut out: *mut VtCore = ptr::null_mut();
    // SAFETY: `text` is NUL-terminated for the call and `out` is a valid out pointer.
    let status = unsafe { ffi::vt_create(text.as_ptr(), &mut out) };
    (status, out)
}

/// Calls `vt_tick` and returns the status and the frame.
fn tick(core: *mut VtCore, mono_ms: u64, wall_ms: i64) -> (VtStatus, *const VtFrame) {
    let mut frame: *const VtFrame = ptr::null();
    // SAFETY: the tests pass handles they created and keep; `frame` is a valid out pointer.
    let status = unsafe { ffi::vt_tick(core, mono_ms, wall_ms, 0, &mut frame) };
    (status, frame)
}

/// Calls a buffer export and returns the status with a copy of the bytes. The buffer is freed
/// with `vt_buffer_free`, as the caller must.
fn read_buffer(call: impl FnOnce(*mut VtBuffer) -> VtStatus) -> (VtStatus, Vec<u8>) {
    let mut buffer = VtBuffer {
        data: ptr::null(),
        len: 0,
    };
    let status = call(&mut buffer);
    let bytes = if buffer.data.is_null() {
        Vec::new()
    } else {
        // SAFETY: the core wrote `len` bytes at `data` and the buffer is not freed yet.
        let written = unsafe { slice::from_raw_parts(buffer.data, buffer.len) };
        written.to_vec()
    };
    // SAFETY: the buffer was written by the core (or cleared) and is released once, here.
    unsafe { ffi::vt_buffer_free(&mut buffer) };
    (status, bytes)
}

fn json_of(bytes: &[u8]) -> Value {
    serde_json::from_slice(bytes).expect("the response is JSON")
}

fn layout_of(core: *mut VtCore) -> Value {
    let (status, bytes) = read_buffer(|out| unsafe { ffi::vt_layout(core, out) });
    assert_eq!(status, VT_OK);
    json_of(&bytes)
}

fn details_of(core: *mut VtCore) -> Value {
    let (status, bytes) = read_buffer(|out| unsafe { ffi::vt_panel_details(core, out) });
    assert_eq!(status, VT_OK);
    json_of(&bytes)
}

fn settings_get(core: *mut VtCore) -> Vec<u8> {
    let (status, bytes) = read_buffer(|out| unsafe { ffi::vt_settings_get(core, out) });
    assert_eq!(status, VT_OK);
    bytes
}

/// Calls `vt_settings_update` with the error buffer, returning the status and the error bytes.
fn settings_update(core: *mut VtCore, patch: &str) -> (VtStatus, Vec<u8>) {
    let text = CString::new(patch).expect("the patch has no NUL byte");
    read_buffer(|out| unsafe { ffi::vt_settings_update(core, text.as_ptr(), out) })
}

fn history_query(
    core: *mut VtCore,
    series_csv: &str,
    range_s: u32,
    bars: u32,
) -> (VtStatus, Vec<u8>) {
    let text = CString::new(series_csv).expect("the series names have no NUL byte");
    read_buffer(|out| unsafe { ffi::vt_history_query(core, text.as_ptr(), range_s, bars, out) })
}

fn set_panel(core: *mut VtCore, module: Option<&str>) -> VtStatus {
    let text = module.map(|name| CString::new(name).expect("no NUL byte"));
    let pointer = text.as_ref().map_or(ptr::null(), |name| name.as_ptr());
    // SAFETY: the test handle is live; `pointer` is NULL or NUL-terminated for the call.
    unsafe { ffi::vt_set_panel(core, pointer) }
}

fn set_locale(core: *mut VtCore, decimal_sep: *const c_char, group_sep: *const c_char) -> VtStatus {
    // SAFETY: the test handle is live; the separators are NULL or NUL-terminated for the call.
    unsafe { ffi::vt_set_locale(core, decimal_sep, group_sep) }
}

/// Feeds `count` ticks, one per second from `start_wall_ms`, and asserts that each succeeds.
fn feed_ticks(core: *mut VtCore, start_wall_ms: i64, count: u64) {
    for index in 0..count {
        let wall_ms = start_wall_ms + i64::try_from(index * 1_000).expect("small offset");
        let (status, _) = tick(core, 1_000 + index * 1_000, wall_ms);
        assert_eq!(status, VT_OK, "tick {index} succeeds");
    }
}

#[test]
fn abi_version_is_one_and_the_core_version_is_static() {
    let _serial = serial();
    assert_eq!(ffi::vt_abi_version(), 1);
    let version = unsafe { CStr::from_ptr(ffi::vt_core_version()) };
    assert_eq!(version.to_str(), Ok(env!("CARGO_PKG_VERSION")));
}

#[test]
fn create_and_destroy_twice_on_the_same_folder() {
    let _serial = serial();
    let dir = DataDir::new("twice");
    let first = resident(&dir);
    assert!(!first.is_null());
    unsafe { ffi::vt_destroy(first) };

    let second = resident(&dir);
    let (status, frame) = tick(second, 1_000, now_ms());
    assert_eq!(status, VT_OK);
    assert!(!frame.is_null());
    unsafe { ffi::vt_destroy(second) };
    // A second destroy of the same handle, and destroy of NULL, do nothing.
    unsafe { ffi::vt_destroy(second) };
    unsafe { ffi::vt_destroy(ptr::null_mut()) };
}

#[test]
fn tick_returns_one_reading_per_layout_slot() {
    let _serial = serial();
    let dir = DataDir::new("tick");
    let core = resident(&dir);
    let (status, frame) = tick(core, 1_000, now_ms());
    assert_eq!(status, VT_OK);
    assert!(!frame.is_null());

    let layout = layout_of(core);
    assert!(
        layout["layout_revision"].is_u64(),
        "the layout has a revision"
    );
    let slots = layout["slots"].as_array().expect("the layout has slots");
    assert!(!slots.is_empty(), "the default settings show indicators");

    // SAFETY: `frame` is the frame of the last tick, and no tick or destroy has happened since.
    let frame = unsafe { &*frame };
    assert_eq!(frame.count as usize, slots.len());
    assert_eq!(
        u64::from(frame.layout_revision),
        layout["layout_revision"].as_u64().expect("a number")
    );
    // SAFETY: the frame holds `count` readings, valid until the next tick or destroy.
    let readings: &[VtReading] =
        unsafe { slice::from_raw_parts(frame.readings, frame.count as usize) };
    for (index, reading) in readings.iter().enumerate() {
        assert_eq!(
            usize::from(reading.slot),
            index,
            "readings follow the slot order"
        );
    }
    let memory_slot = slots
        .iter()
        .position(|slot| slot["indicator"] == "mem")
        .expect("memory is a default indicator");
    let memory = readings[memory_slot];
    assert!(
        (memory.value - 50.0).abs() < 0.01,
        "4 GiB of 8 GiB is 50 percent, got {}",
        memory.value
    );
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn null_stale_and_unknown_handles_are_reported_without_touching_memory() {
    let _serial = serial();
    let dir = DataDir::new("handles");
    let core = resident(&dir);
    let unknown = NonNull::<VtCore>::dangling().as_ptr();

    assert_eq!(
        tick(ptr::null_mut(), 1_000, now_ms()).0,
        VT_ERR_INVALID_ARGUMENT
    );
    assert_eq!(tick(unknown, 1_000, now_ms()).0, VT_ERR_INVALID_HANDLE);
    assert_eq!(
        read_buffer(|out| unsafe { ffi::vt_layout(unknown, out) }).0,
        VT_ERR_INVALID_HANDLE
    );

    unsafe { ffi::vt_destroy(core) };
    // The pointer is stale now: every call reports it, and nothing is dereferenced.
    assert_eq!(tick(core, 2_000, now_ms()).0, VT_ERR_INVALID_HANDLE);
    assert_eq!(
        read_buffer(|out| unsafe { ffi::vt_settings_get(core, out) }).0,
        VT_ERR_INVALID_HANDLE
    );
    assert_eq!(
        unsafe { ffi::vt_settings_reload(core) },
        VT_ERR_INVALID_HANDLE
    );
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn invalid_arguments_are_reported_as_invalid_argument() {
    let _serial = serial();
    let dir = DataDir::new("arguments");
    let core = resident(&dir);
    let now = now_ms();

    assert_eq!(
        unsafe { ffi::vt_tick(core, 1_000, now, 0, ptr::null_mut()) },
        VT_ERR_INVALID_ARGUMENT
    );
    assert_eq!(
        unsafe { ffi::vt_set_activity(core, 7) },
        VT_ERR_INVALID_ARGUMENT
    );
    assert_eq!(set_panel(core, Some("CPU")), VT_ERR_INVALID_ARGUMENT);
    assert_eq!(set_panel(core, Some("")), VT_ERR_INVALID_ARGUMENT);
    assert_eq!(
        set_locale(core, ptr::null(), c".".as_ptr()),
        VT_ERR_INVALID_ARGUMENT
    );
    assert_eq!(
        set_locale(core, c"".as_ptr(), c".".as_ptr()),
        VT_ERR_INVALID_ARGUMENT
    );
    assert_eq!(
        unsafe { ffi::vt_layout(core, ptr::null_mut()) },
        VT_ERR_INVALID_ARGUMENT
    );
    assert_eq!(
        unsafe { ffi::vt_settings_update(core, ptr::null(), ptr::null_mut()) },
        VT_ERR_INVALID_ARGUMENT
    );
    assert_eq!(
        unsafe { ffi::vt_take_first_run_hint(core, ptr::null_mut()) },
        VT_ERR_INVALID_ARGUMENT
    );
    assert_eq!(
        unsafe { ffi::vt_weather_response(core, 200, ptr::null(), 4) },
        VT_ERR_INVALID_ARGUMENT
    );
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn create_rejects_bad_options_and_leaves_the_handle_null() {
    let _serial = serial();
    let dir = DataDir::new("options");

    let mut out: *mut VtCore = ptr::null_mut();
    assert_eq!(
        unsafe { ffi::vt_create(ptr::null(), &mut out) },
        VT_ERR_INVALID_ARGUMENT
    );
    let valid = options(&dir.path, "settings");
    let text = CString::new(valid.as_str()).expect("no NUL byte");
    assert_eq!(
        unsafe { ffi::vt_create(text.as_ptr(), ptr::null_mut()) },
        VT_ERR_INVALID_ARGUMENT
    );

    let mut extra: Value = serde_json::from_str(&valid).expect("valid JSON");
    extra["theme"] = json!("dark");
    let (status, handle) = create_from_c(&extra.to_string());
    assert_eq!(
        status, VT_ERR_INVALID_ARGUMENT,
        "an unknown field is rejected"
    );
    assert!(handle.is_null());

    let mut missing: Value = serde_json::from_str(&valid).expect("valid JSON");
    missing.as_object_mut().expect("an object").remove("role");
    assert_eq!(
        create_from_c(&missing.to_string()).0,
        VT_ERR_INVALID_ARGUMENT
    );

    let mut unknown_role: Value = serde_json::from_str(&valid).expect("valid JSON");
    unknown_role["role"] = json!("lite");
    assert_eq!(
        create_from_c(&unknown_role.to_string()).0,
        VT_ERR_INVALID_ARGUMENT
    );

    assert_eq!(create_from_c("{not json").0, VT_ERR_INVALID_ARGUMENT);
    let (status, handle) = create_from_c(&valid);
    assert_eq!(status, VT_OK, "the valid options are accepted");
    unsafe { ffi::vt_destroy(handle) };
}

#[test]
fn oversized_options_are_rejected() {
    let _serial = serial();
    let big_folder = "x".repeat(65 * 1024);
    let text = json!({
        "data_dir": big_folder,
        "role": "settings",
        "decimal_sep": ",",
        "group_sep": ".",
        "os": "windows",
    })
    .to_string();
    assert!(text.len() > 64 * 1024);
    let (status, handle) = create_from_c(&text);
    assert_eq!(status, VT_ERR_INVALID_ARGUMENT);
    assert!(handle.is_null());
}

#[test]
fn the_resident_role_needs_the_platform_sampler() {
    let _serial = serial();
    let dir = DataDir::new("platform");
    let (status, handle) = create_from_c(&options(&dir.path, "resident"));
    if cfg!(windows) {
        assert_eq!(status, VT_OK, "the Windows sampler is built");
        unsafe { ffi::vt_destroy(handle) };
    } else {
        assert_eq!(
            status, VT_ERR_UNSUPPORTED,
            "no sampler exists on this platform yet"
        );
        assert!(handle.is_null());
    }
}

#[test]
fn set_panel_selects_the_module_until_it_is_cleared() {
    let _serial = serial();
    let dir = DataDir::new("panel");
    let core = resident(&dir);

    assert_eq!(set_panel(core, Some("cpu")), VT_OK);
    assert_eq!(tick(core, 1_000, now_ms()).0, VT_OK);
    assert_eq!(details_of(core)["module"], "cpu");

    assert_eq!(set_panel(core, None), VT_OK);
    assert_eq!(tick(core, 2_000, now_ms()).0, VT_OK);
    assert!(details_of(core)["module"].is_null());
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn a_valid_settings_patch_is_stored_and_survives_a_reload() {
    let _serial = serial();
    let dir = DataDir::new("patch");
    let core = resident(&dir);

    let (status, _) = settings_update(core, r#"{"update_interval_s": 2}"#);
    assert_eq!(status, VT_OK);
    assert_eq!(json_of(&settings_get(core))["update_interval_s"], 2);

    assert_eq!(unsafe { ffi::vt_settings_reload(core) }, VT_OK);
    assert_eq!(json_of(&settings_get(core))["update_interval_s"], 2);
    assert!(dir.path.join("settings.json").is_file());
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn a_rejected_settings_patch_returns_the_typed_error_and_keeps_the_settings() {
    let _serial = serial();
    let dir = DataDir::new("rejected");
    let core = resident(&dir);
    let before = settings_get(core);

    let (status, error) = settings_update(core, r#"{"update_interval_s": 99}"#);
    assert_eq!(status, VT_ERR_VALIDATION);
    let error = json_of(&error);
    assert_eq!(error["field"], "update_interval_s");
    assert_eq!(error["code"], "out_of_range");
    assert_eq!(error["min"], 1);
    assert_eq!(error["max"], 10);
    assert_eq!(settings_get(core), before, "the settings are unchanged");

    let text = CString::new(r#"{"update_interval_s": 99}"#).expect("no NUL byte");
    assert_eq!(
        unsafe { ffi::vt_settings_update(core, text.as_ptr(), ptr::null_mut()) },
        VT_ERR_VALIDATION,
        "the error object is optional"
    );
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn history_query_decodes_the_recorded_samples() {
    let _serial = serial();
    let dir = DataDir::new("query");
    let core = resident(&dir);
    feed_ticks(core, now_ms() - 60_000, 30);

    let (status, bytes) = history_query(core, "cpu.user,no.such.series", 3_600, 6);
    assert_eq!(status, VT_OK);
    let decoded = query::decode(&bytes).expect("the response decodes");
    assert_eq!(decoded.bars, 6);
    assert_eq!(decoded.series, 2);
    assert!(
        decoded.avg[0].iter().any(|value| !value.is_nan()),
        "the CPU series has samples"
    );
    assert!(
        decoded.avg[1].iter().all(|value| value.is_nan()),
        "an unknown series reads as gaps"
    );
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn history_survives_destroy_and_a_restart() {
    let _serial = serial();
    let dir = DataDir::new("restart");
    let start = now_ms() - 60_000;
    let first = resident(&dir);
    feed_ticks(first, start, 30);
    unsafe { ffi::vt_destroy(first) };

    let second = resident(&dir);
    assert_eq!(tick(second, 1_000, start + 31_000).0, VT_OK);
    let (status, bytes) = history_query(second, "cpu.user", 3_600, 6);
    assert_eq!(status, VT_OK);
    let decoded = query::decode(&bytes).expect("the response decodes");
    assert!(
        decoded.avg[0].iter().any(|value| !value.is_nan()),
        "the samples of the first run are read back after the restart"
    );
    assert!(dir.path.join("history.vtr").is_file());
    unsafe { ffi::vt_destroy(second) };
}

#[test]
fn pausing_flushes_the_completed_history_buckets() {
    let _serial = serial();
    let dir = DataDir::new("pause");
    let core = resident(&dir);
    let start = now_ms() - 60_000;
    feed_ticks(core, start, 30);

    assert_eq!(unsafe { ffi::vt_set_activity(core, VT_PAUSED) }, VT_OK);

    // The handle is still open: the completed buckets must already be in the file.
    let start_s = u64::try_from(start / 1_000).expect("a positive time");
    let step = u64::from(TIER_STEPS_S[0]);
    let first_bucket = start_s / step * step;
    let file = HistoryFile::open(&dir.path, start_s)
        .expect("the history file opens")
        .file;
    let buckets = file
        .read_buckets("cpu.user", 0, first_bucket, 6)
        .expect("the buckets read");
    assert!(
        buckets.iter().any(Option::is_some),
        "a completed bucket is stored after the pause"
    );

    assert_eq!(unsafe { ffi::vt_set_activity(core, VT_ACTIVE) }, VT_OK);
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn first_run_hint_is_shown_once_per_install() {
    let _serial = serial();
    let dir = DataDir::new("hint");
    let core = resident(&dir);

    let mut show: u8 = 9;
    assert_eq!(
        unsafe { ffi::vt_take_first_run_hint(core, &mut show) },
        VT_OK
    );
    assert_eq!(show, 1);
    assert_eq!(
        unsafe { ffi::vt_take_first_run_hint(core, &mut show) },
        VT_OK
    );
    assert_eq!(show, 0);
    unsafe { ffi::vt_destroy(core) };

    let restarted = resident(&dir);
    assert_eq!(
        unsafe { ffi::vt_take_first_run_hint(restarted, &mut show) },
        VT_OK
    );
    assert_eq!(show, 0, "the hint stays hidden after a restart");
    unsafe { ffi::vt_destroy(restarted) };
}

#[test]
fn weather_request_is_the_open_meteo_url_of_the_chosen_place() {
    let _serial = serial();
    let dir = DataDir::new("weather");
    let core = resident(&dir);

    let (status, url) = read_buffer(|out| unsafe { ffi::vt_weather_request(core, out) });
    assert_eq!(status, VT_OK, "without a place there is no request");
    assert!(url.is_empty());

    let patch = json!({
        "weather": {
            "enabled": true,
            "place": {
                "name": "Lisboa",
                "country": "PT",
                "latitude": 38.7223,
                "longitude": -9.1393,
            },
        },
    })
    .to_string();
    assert_eq!(settings_update(core, &patch).0, VT_OK);

    let (status, url) = read_buffer(|out| unsafe { ffi::vt_weather_request(core, out) });
    assert_eq!(status, VT_OK);
    assert_eq!(
        String::from_utf8(url).expect("the URL is UTF-8"),
        "https://api.open-meteo.com/v1/forecast?latitude=38.7223&longitude=-9.1393&current=temperature_2m,weather_code,relative_humidity_2m,wind_speed_10m&timezone=auto"
    );

    let status = unsafe { ffi::vt_weather_response(core, 200, OK_CLEAR.as_ptr(), OK_CLEAR.len()) };
    assert_eq!(status, VT_OK, "the forecast answer is accepted");
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn geocode_request_encodes_the_name_and_follows_the_separator_language() {
    let _serial = serial();
    let dir = DataDir::new("geocode");
    let core = resident(&dir);
    let request = |name: &str| {
        let text = CString::new(name).expect("no NUL byte");
        read_buffer(|out| unsafe { ffi::vt_geocode_request(core, text.as_ptr(), out) })
    };

    let (status, url) = request("São Paulo");
    assert_eq!(status, VT_OK);
    assert_eq!(
        String::from_utf8(url).expect("the URL is UTF-8"),
        "https://geocoding-api.open-meteo.com/v1/search?name=S%C3%A3o%20Paulo&count=5&language=pt&format=json"
    );

    assert_eq!(set_locale(core, c".".as_ptr(), c",".as_ptr()), VT_OK);
    let (_, url) = request("Lisboa");
    assert!(String::from_utf8(url)
        .expect("UTF-8")
        .ends_with("&language=en&format=json"));

    assert_eq!(
        request("   ").0,
        VT_ERR_INVALID_ARGUMENT,
        "an empty name is refused"
    );

    let body = br#"{"generationtime_ms": 0.4}"#;
    let (status, places) = read_buffer(|out| unsafe {
        ffi::vt_geocode_response(core, 200, body.as_ptr(), body.len(), out)
    });
    assert_eq!(status, VT_OK);
    assert!(
        json_of(&places).as_array().is_some_and(Vec::is_empty),
        "an answer without results gives an empty list"
    );

    let (status, _) = read_buffer(|out| unsafe {
        ffi::vt_geocode_response(core, 500, body.as_ptr(), body.len(), out)
    });
    assert_eq!(
        status, VT_ERR_INVALID_ARGUMENT,
        "a failed search is refused"
    );
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn update_evaluate_reports_not_configured_while_the_repository_is_empty() {
    let _serial = serial();
    let dir = DataDir::new("update");
    let core = resident(&dir);
    let body = br#"{"tag_name": "v9.9.9"}"#;

    let (status, outcome) = read_buffer(|out| unsafe {
        ffi::vt_update_evaluate(core, 200, body.as_ptr(), body.len(), now_ms(), out)
    });
    assert_eq!(status, VT_OK);
    assert_eq!(json_of(&outcome)["status"], "not_configured");
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn buffer_free_accepts_a_zeroed_buffer_and_frees_a_written_one_once() {
    let _serial = serial();
    let mut zeroed = VtBuffer {
        data: ptr::null(),
        len: 0,
    };
    unsafe { ffi::vt_buffer_free(&mut zeroed) };
    unsafe { ffi::vt_buffer_free(ptr::null_mut()) };

    let dir = DataDir::new("free");
    let core = resident(&dir);
    let mut buffer = zeroed;
    assert_eq!(unsafe { ffi::vt_layout(core, &mut buffer) }, VT_OK);
    assert!(!buffer.data.is_null());
    unsafe { ffi::vt_buffer_free(&mut buffer) };
    assert!(
        buffer.data.is_null() && buffer.len == 0,
        "the fields are cleared"
    );
    unsafe { ffi::vt_buffer_free(&mut buffer) };
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn settings_role_serves_settings_and_capabilities_but_not_ticks() {
    let _serial = serial();
    let dir = DataDir::new("settings-role");
    let (status, core) = create_from_c(&options(&dir.path, "settings"));
    assert_eq!(status, VT_OK);

    assert_eq!(tick(core, 1_000, now_ms()).0, VT_ERR_UNSUPPORTED);
    assert_eq!(json_of(&settings_get(core))["update_interval_s"], 1);

    let (status, capabilities) = read_buffer(|out| unsafe { ffi::vt_capabilities(core, out) });
    assert_eq!(status, VT_OK);
    assert_eq!(json_of(&capabilities)["schema"], 1);

    assert_eq!(
        history_query(core, "cpu.user", 3_600, 6).0,
        VT_ERR_UNSUPPORTED
    );
    let text = CString::new("Lisboa").expect("no NUL byte");
    let (status, _) =
        read_buffer(|out| unsafe { ffi::vt_geocode_request(core, text.as_ptr(), out) });
    assert_eq!(status, VT_OK, "geocoding works on the settings role");
    assert_eq!(unsafe { ffi::vt_settings_reload(core) }, VT_OK);
    unsafe { ffi::vt_destroy(core) };
}

/// A debug build checks that a handle stays on the thread that created it. A call from another
/// thread panics inside the export, and the export reports the panic as `VT_ERR_PANIC`.
#[cfg(debug_assertions)]
#[test]
fn a_panic_inside_an_export_is_reported_as_vt_err_panic() {
    let _serial = serial();
    let dir = DataDir::new("panic");
    let core = resident(&dir);
    let address = core as usize;

    let status = std::thread::spawn(move || {
        let (status, _) = tick(address as *mut VtCore, 2_000, now_ms());
        status
    })
    .join()
    .expect("the thread finishes");
    assert_eq!(status, ffi::VT_ERR_PANIC);

    assert_eq!(
        tick(core, 3_000, now_ms()).0,
        VT_OK,
        "the handle is still usable"
    );
    unsafe { ffi::vt_destroy(core) };
}
