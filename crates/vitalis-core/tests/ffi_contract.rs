//! C ABI contract test: every call goes through the exported functions with raw pointers, on a
//! temporary data folder. A resident handle with a fake sampler is made by the Rust-only
//! `ffi::create_with_sampler`; every other handle is made by `vt_create`.

use std::cell::RefCell;
use std::ffi::{c_char, CStr, CString};
use std::path::{Path, PathBuf};
use std::ptr::{self, NonNull};
use std::rc::Rc;
use std::slice;
use std::sync::{Mutex, MutexGuard, PoisonError};
use std::time::{SystemTime, UNIX_EPOCH};

use serde_json::{json, Value};
use vitalis_core::capabilities;
use vitalis_core::ffi::{
    self, VtBuffer, VtCore, VtStatus, VT_ACTIVE, VT_ERR_INVALID_ARGUMENT, VT_ERR_INVALID_HANDLE,
    VT_ERR_IO, VT_ERR_UNSUPPORTED, VT_ERR_VALIDATION, VT_OK, VT_PAUSED,
};
use vitalis_core::frame::{VtFrame, VtReading, VT_FRAME_CAPABILITIES_CHANGED};
use vitalis_core::history::file::{HistoryFile, TIER_STEPS_S};
use vitalis_core::history::query;
use vitalis_core::{Core, CoreOptions, Os, Role};
use vitalis_sensors::fake::FakeSampler;
use vitalis_sensors::{
    CpuReading, GpuInfo, GpuKind, MemoryReading, ProbeResult, Reason, Sample, Sampler, SourceSet,
    VolumeInfo,
};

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
        class_frequency_mhz: Vec::new(),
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

/// A fake sampler whose network counters grow by 1,536 bytes a second from the second tick on, so
/// that the network reading has a fraction in its text.
fn network_sampler() -> Box<dyn Sampler> {
    let mut fake = FakeSampler::new();
    fake.script_network_counters(1, &[(1_000, 0), (2_536, 0), (4_072, 0)]);
    Box::new(fake)
}

/// A fake sampler whose probe reports no thermal sensor and one discrete GPU. Its document differs
/// from the default one, so a test can tell which of them a call returned.
fn probed_sampler() -> Box<dyn Sampler> {
    let mut fake = FakeSampler::new();
    fake.set_probe(ProbeResult {
        thermal: Err(Reason::NoSensor),
        gpus: vec![GpuInfo {
            slot: 0,
            name: "Probed GPU".to_string(),
            kind: GpuKind::Discrete,
            usage_pct: Some(5.0),
            vram_used_bytes: None,
            vram_total_bytes: None,
            temperature_c: None,
            clock_mhz: None,
            power_w: None,
            fan_rpm: None,
        }],
        ..ProbeResult::default()
    });
    Box::new(fake)
}

/// A resident handle on `dir` whose probe is `probed_sampler`. Its first probe writes the file.
fn probed_resident(dir: &DataDir) -> *mut VtCore {
    ffi::create_with_sampler(&options(&dir.path, "resident"), probed_sampler())
        .expect("the probed resident handle is created")
}

/// Asserts that `vt_capabilities` answers with the document of the probe made by `probed_sampler`.
fn assert_probed_document(core: *mut VtCore) {
    let (status, bytes) = read_buffer(|out| unsafe { ffi::vt_capabilities(core, out) });
    assert_eq!(
        status, VT_OK,
        "a resident handle answers from its own probe"
    );
    let document = json_of(&bytes);
    assert_eq!(document["schema"], 1);
    assert_eq!(
        document["modules"]["tmp"],
        json!({"available": false, "reason": "no_sensor"})
    );
    assert_eq!(document["gpus"][0]["name"], "Probed GPU");
}

/// An older capabilities file: it still lists the removed `bat` and `weather` modules, which the
/// parser keeps by name, and the modules of this version are read as before.
const OLDER_CAPABILITIES: &str = r#"{
    "schema": 1,
    "written_at_ms": 5,
    "modules": {
        "cpu": {"available": true},
        "tmp": {"available": false, "reason": "no_sensor"},
        "bat": {"available": false, "reason": "no_hardware"},
        "weather": {"available": true}
    },
    "gpus": [],
    "volumes": [],
    "fps": {"available": false, "reason": "needs_perf_log_users"}
}"#;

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

/// The reading of the indicator `indicator` in `frame`, the frame of the last tick.
fn reading_of(core: *mut VtCore, frame: *const VtFrame, indicator: &str) -> VtReading {
    let layout = layout_of(core);
    let slot = layout["slots"]
        .as_array()
        .expect("the layout has slots")
        .iter()
        .position(|slot| slot["indicator"] == indicator)
        .expect("the indicator is in the layout");
    // SAFETY: `frame` is the frame of the last tick, and no tick or destroy has happened since.
    let frame = unsafe { &*frame };
    // SAFETY: the frame holds `count` readings, valid until the next tick or destroy.
    let readings: &[VtReading] =
        unsafe { slice::from_raw_parts(frame.readings, frame.count as usize) };
    readings[slot]
}

/// The long text of the reading of the indicator `indicator` in `frame`, the frame of the last tick.
fn long_text_of(core: *mut VtCore, frame: *const VtFrame, indicator: &str) -> String {
    let reading = reading_of(core, frame, indicator);
    let text = CStr::from_bytes_until_nul(&reading.long_text).expect("the text is NUL-terminated");
    text.to_str().expect("the text is UTF-8").to_owned()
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

/// The style of the CPU slot in the layout of `core`.
#[cfg(any(windows, target_os = "macos"))]
fn cpu_style_of(core: *mut VtCore) -> String {
    let layout = layout_of(core);
    let slot = layout["slots"]
        .as_array()
        .expect("the layout has slots")
        .iter()
        .find(|slot| slot["indicator"] == "cpu")
        .expect("the CPU is in the layout");
    slot["style"]
        .as_str()
        .expect("the style is text")
        .to_owned()
}

/// The taskbar on a Windows without taskbar support (Windows 10). `vt_create` takes
/// `taskbar_supported` false on a fresh data folder, which shows the taskbar. The tray runs there,
/// so the layout takes the Windows styles. Without the member, support is assumed (true) and the
/// taskbar takes the macOS styles.
#[test]
#[cfg(any(windows, target_os = "macos"))]
fn a_taskbar_without_taskbar_support_lays_out_with_the_windows_styles() {
    let _serial = serial();

    let unsupported = DataDir::new("taskbar-unsupported");
    let text = json!({
        "data_dir": unsupported.path.to_string_lossy(),
        "role": "resident",
        "decimal_sep": ",",
        "group_sep": ".",
        "os": "windows",
        "taskbar_supported": false,
    })
    .to_string();
    let (status, core) = create_from_c(&text);
    assert_eq!(status, VT_OK, "the taskbar_supported member is accepted");
    assert_eq!(
        json_of(&settings_get(core))["display_mode"],
        "taskbar",
        "a fresh data folder shows the taskbar"
    );
    assert_eq!(
        cpu_style_of(core),
        "number",
        "the tray runs without taskbar support"
    );
    unsafe { ffi::vt_destroy(core) };

    let supported = DataDir::new("taskbar-supported");
    let text = json!({
        "data_dir": supported.path.to_string_lossy(),
        "role": "resident",
        "decimal_sep": ",",
        "group_sep": ".",
        "os": "windows",
    })
    .to_string();
    let (status, core) = create_from_c(&text);
    assert_eq!(status, VT_OK, "the member is optional");
    assert_eq!(
        cpu_style_of(core),
        "chart",
        "the taskbar takes the macOS styles"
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
    // The battery module was removed (owner decision, 2026-12-06): its old code is an unknown module now.
    assert_eq!(set_panel(core, Some("bat")), VT_ERR_INVALID_ARGUMENT);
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
#[cfg(windows)]
fn the_resident_role_builds_the_windows_sampler() {
    let _serial = serial();
    let dir = DataDir::new("platform");
    let (status, handle) = create_from_c(&options(&dir.path, "resident"));
    assert_eq!(status, VT_OK, "the Windows sampler is built");
    unsafe { ffi::vt_destroy(handle) };
}

#[test]
#[cfg(not(any(windows, target_os = "macos")))]
fn the_resident_role_needs_the_platform_sampler() {
    let _serial = serial();
    let dir = DataDir::new("platform");
    let (status, handle) = create_from_c(&options(&dir.path, "resident"));
    assert_eq!(
        status, VT_ERR_UNSUPPORTED,
        "no sampler exists on this platform"
    );
    assert!(handle.is_null());
}

/// The resident role made by `vt_create` on macOS: the handle samples with the macOS sampler, one
/// tick answers, and the handle is destroyed. The data folder is temporary, so the real Application
/// Support folder is not touched.
#[test]
#[cfg(target_os = "macos")]
fn the_resident_role_samples_with_the_macos_sampler() {
    let _serial = serial();
    let dir = DataDir::new("macos-resident");
    let text = json!({
        "data_dir": dir.path.to_string_lossy(),
        "role": "resident",
        "decimal_sep": ",",
        "group_sep": ".",
        "os": "macos",
    })
    .to_string();
    let (status, core) = create_from_c(&text);
    assert_eq!(status, VT_OK, "the macOS sampler is built");
    assert!(!core.is_null());

    let (status, frame) = tick(core, 1_000, now_ms());
    assert_eq!(status, VT_OK, "a tick of the resident handle answers");
    assert!(!frame.is_null());

    unsafe { ffi::vt_destroy(core) };
}

/// The Network panel of a resident handle on macOS lists the processes that use the network (private
/// NetworkStatistics, ADR 0007): after a panel is set and two ticks, the details carry a `processes` array
/// that decodes, with the rates of the rows as text. A Mac without the framework leaves the key out with the
/// reason code, and the test then checks that instead. The traffic is a loopback transfer made inside the test.
/// On a GitHub Actions runner, an empty list is accepted, because the virtual machine has no process
/// traffic to report.
#[test]
#[cfg(target_os = "macos")]
fn the_macos_network_panel_lists_the_processes_that_use_the_network() {
    use std::io::{Read, Write};
    use std::net::{TcpListener, TcpStream};
    use std::sync::atomic::{AtomicBool, Ordering};
    use std::sync::Arc;
    use std::thread;
    use std::time::Duration;

    let _serial = serial();
    let dir = DataDir::new("macos-net-processes");
    let text = json!({
        "data_dir": dir.path.to_string_lossy(),
        "role": "resident",
        "decimal_sep": ".",
        "group_sep": ",",
        "os": "macos",
    })
    .to_string();
    let (status, core) = create_from_c(&text);
    assert_eq!(status, VT_OK, "the macOS sampler is built");
    assert_eq!(set_panel(core, Some("net")), VT_OK);

    let wall = now_ms();
    let (status, _) = tick(core, 1_000, wall);
    assert_eq!(status, VT_OK);

    // A loopback transfer inside this process, running across the second tick.
    let listener = TcpListener::bind("127.0.0.1:0").expect("a loopback port");
    let address = listener.local_addr().expect("the local address");
    let stop = Arc::new(AtomicBool::new(false));
    let reader_stop = Arc::clone(&stop);
    let reader = thread::spawn(move || {
        let (mut stream, _) = listener.accept().expect("the writer connects");
        stream
            .set_read_timeout(Some(Duration::from_millis(100)))
            .expect("a read timeout");
        let mut buffer = vec![0u8; 128 * 1024];
        while !reader_stop.load(Ordering::Relaxed) {
            if let Ok(0) = stream.read(&mut buffer) {
                break;
            }
        }
    });
    let writer_stop = Arc::clone(&stop);
    let writer = thread::spawn(move || {
        let mut stream = TcpStream::connect(address).expect("the reader accepts");
        let chunk = vec![0x5au8; 64 * 1024];
        while !writer_stop.load(Ordering::Relaxed) {
            if stream.write_all(&chunk).is_err() {
                return;
            }
            thread::sleep(Duration::from_millis(5));
        }
    });
    thread::sleep(Duration::from_millis(600));
    let (status, _) = tick(core, 2_000, wall + 1_000);
    assert_eq!(status, VT_OK);
    let details = details_of(core);
    stop.store(true, Ordering::Relaxed);
    let _ = writer.join();
    let _ = reader.join();

    assert_eq!(details["module"], "net");
    match details.get("processes") {
        Some(list) => {
            let rows = list.as_array().expect("`processes` is an array");
            // GitHub's macOS runners are virtual machines: the framework answers there but reports
            // no process traffic.
            // The row is skipped on that runner only, so a real Mac still has to show it.
            if rows.is_empty() && std::env::var_os("GITHUB_ACTIONS").is_some() {
                eprintln!("skipped: no process rows on a GitHub Actions runner: {details}");
                assert_eq!(set_panel(core, None), VT_OK);
                unsafe { ffi::vt_destroy(core) };
                return;
            }
            assert!(
                !rows.is_empty(),
                "the transfer makes this process a row: {details}"
            );
            assert!(
                rows.len() <= vitalis_core::settings::DEFAULT_PROCESS_ROWS as usize,
                "the panel shows at most the default process_rows rows"
            );
            for row in rows {
                assert!(
                    row["name"].as_str().is_some_and(|name| !name.is_empty()),
                    "{row}"
                );
                assert!(
                    row["value"].as_f64().is_some_and(|value| value > 0.0),
                    "{row}"
                );
                assert!(row["text"].is_string(), "{row}");
                assert!(row["down_text"].is_string(), "{row}");
                assert!(row["up_text"].is_string(), "{row}");
            }
            assert!(details.get("processes_reason").is_none());
        }
        None => assert_eq!(
            details["processes_reason"],
            json!(Reason::UnsupportedOs.code()),
            "without the list the reason code says why: {details}"
        ),
    }

    assert_eq!(set_panel(core, None), VT_OK);
    unsafe { ffi::vt_destroy(core) };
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
    // The reply is exactly 24 + series * (bars * 8 + 12) bytes and sets bit 0 of the flags.
    assert_eq!(bytes.len(), 24 + 2 * (6 * 8 + 12));
    assert_eq!(
        u32::from_le_bytes(bytes[20..24].try_into().expect("four bytes")) & 1,
        1,
        "the header flags say that the minimum and average arrays are present"
    );
    assert_eq!(decoded.flags & query::FLAG_STATS, query::FLAG_STATS);
    assert_eq!((decoded.mins.len(), decoded.means.len()), (2, 2));
    // The CPU series has samples, so its period minimum is at most its period average, and
    // both lie within the period peak. The unknown series has none of the three.
    let (min, mean, peak) = (decoded.mins[0], decoded.means[0], decoded.peaks[0]);
    assert!(min.is_finite() && mean.is_finite() && peak.is_finite());
    assert!(min <= mean && mean <= peak, "{min} <= {mean} <= {peak}");
    assert!(decoded.mins[1].is_nan() && decoded.means[1].is_nan());
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn a_history_query_naming_1000_series_is_an_invalid_argument() {
    let _serial = serial();
    let dir = DataDir::new("query-many");
    let core = resident(&dir);
    let names = vec!["cpu.user"; 1_000].join(",");
    let (status, _) = history_query(core, &names, 3_600, 6);
    assert_eq!(status, VT_ERR_INVALID_ARGUMENT);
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
fn update_request_is_the_releases_url_of_the_configured_repository() {
    let _serial = serial();
    let dir = DataDir::new("update-request");
    let core = resident(&dir);

    let (status, url) = read_buffer(|out| unsafe { ffi::vt_update_request(core, out) });
    assert_eq!(status, VT_OK, "a configured check is not an error");
    assert_eq!(
        String::from_utf8(url).expect("the request URL is UTF-8"),
        "https://api.github.com/repos/ksfreitas/vitalis/releases/latest"
    );
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn update_evaluate_reports_an_available_update_for_a_newer_tag() {
    let _serial = serial();
    let dir = DataDir::new("update");
    let core = resident(&dir);
    let body = br#"{"tag_name": "v9.9.9"}"#;

    let (status, outcome) = read_buffer(|out| unsafe {
        ffi::vt_update_evaluate(core, 200, body.as_ptr(), body.len(), now_ms(), out)
    });
    assert_eq!(status, VT_OK);
    assert_eq!(json_of(&outcome)["status"], "update_available");
    assert_eq!(json_of(&outcome)["latest"], "9.9.9");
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
    // The resident handle writes capabilities.json when it starts; the settings handle reads that file.
    let resident_core = resident(&dir);
    unsafe { ffi::vt_destroy(resident_core) };
    let (status, core) = create_from_c(&options(&dir.path, "settings"));
    assert_eq!(status, VT_OK);

    assert_eq!(tick(core, 1_000, now_ms()).0, VT_ERR_UNSUPPORTED);
    assert_eq!(
        json_of(&settings_get(core))["update_interval_s"],
        vitalis_core::settings::DEFAULT_UPDATE_INTERVAL_S
    );

    let (status, capabilities) = read_buffer(|out| unsafe { ffi::vt_capabilities(core, out) });
    assert_eq!(status, VT_OK);
    assert_eq!(json_of(&capabilities)["schema"], 1);

    assert_eq!(
        history_query(core, "cpu.user", 3_600, 6).0,
        VT_ERR_UNSUPPORTED
    );
    assert_eq!(unsafe { ffi::vt_settings_reload(core) }, VT_OK);
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn capabilities_of_a_settings_handle_without_a_document_are_an_io_error_and_an_empty_buffer() {
    let _serial = serial();
    let dir = DataDir::new("capabilities-missing");
    let (status, core) = create_from_c(&options(&dir.path, "settings"));
    assert_eq!(status, VT_OK);

    let (status, bytes) = read_buffer(|out| unsafe { ffi::vt_capabilities(core, out) });
    assert_eq!(
        status, VT_ERR_IO,
        "no document yet: the shells read this as unknown, not as unavailable"
    );
    assert!(bytes.is_empty(), "a failed call leaves the buffer empty");
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn capabilities_of_a_probed_resident_handle_are_the_probed_document() {
    let _serial = serial();
    let dir = DataDir::new("capabilities-probed");
    let core = probed_resident(&dir);
    assert!(dir.path.join(capabilities::CAPABILITIES_FILE).exists());
    assert_probed_document(core);
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn a_probed_resident_handle_answers_from_its_probe_when_the_file_is_missing_or_corrupt() {
    let _serial = serial();
    let dir = DataDir::new("capabilities-fallback");
    let core = probed_resident(&dir);
    let file = dir.path.join(capabilities::CAPABILITIES_FILE);

    std::fs::remove_file(&file).expect("the resident wrote the file at start");
    assert_probed_document(core);

    std::fs::write(&file, "{ not json").expect("damage the file");
    assert_probed_document(core);
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn a_corrupt_capabilities_file_is_an_io_error_on_the_settings_role_and_does_not_crash() {
    let _serial = serial();
    let dir = DataDir::new("capabilities-corrupt");
    std::fs::create_dir_all(&dir.path).expect("the folder exists");
    let (status, core) = create_from_c(&options(&dir.path, "settings"));
    assert_eq!(status, VT_OK);

    let file = dir.path.join(capabilities::CAPABILITIES_FILE);
    let damaged: [&[u8]; 3] = [
        b"{ not json",
        &[0xff, 0xfe, 0x00],
        br#"{"schema": 2, "written_at_ms": 0, "modules": {}, "gpus": [], "volumes": [], "fps": {"available": false}}"#,
    ];
    for document in damaged {
        std::fs::write(&file, document).expect("write the damaged file");
        let (status, bytes) = read_buffer(|out| unsafe { ffi::vt_capabilities(core, out) });
        assert_eq!(status, VT_ERR_IO, "a damaged document is not served");
        assert!(bytes.is_empty(), "a failed call leaves the buffer empty");
    }
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn an_older_capabilities_file_is_returned_unchanged_and_still_parses() {
    let _serial = serial();
    let dir = DataDir::new("capabilities-older");
    std::fs::create_dir_all(&dir.path).expect("the folder exists");
    std::fs::write(
        dir.path.join(capabilities::CAPABILITIES_FILE),
        OLDER_CAPABILITIES,
    )
    .expect("write the older file");
    let (status, core) = create_from_c(&options(&dir.path, "settings"));
    assert_eq!(status, VT_OK);

    let (status, bytes) = read_buffer(|out| unsafe { ffi::vt_capabilities(core, out) });
    assert_eq!(status, VT_OK);
    assert_eq!(json_of(&bytes)["modules"]["bat"]["reason"], "no_hardware");
    let text = std::str::from_utf8(&bytes).expect("the document is UTF-8");
    assert!(capabilities::parse(text).is_ok(), "{text}");
    unsafe { ffi::vt_destroy(core) };
}

/// A sampler with one volume whose connection the test changes between ticks.
struct VolumeSampler {
    volume: Rc<RefCell<VolumeInfo>>,
}

impl Sampler for VolumeSampler {
    fn probe(&mut self) -> ProbeResult {
        ProbeResult {
            volumes: vec![self.volume.borrow().clone()],
            ..ProbeResult::default()
        }
    }

    fn sample(&mut self, _wanted: SourceSet, _keep: SourceSet, _now_mono_ms: u64) -> Sample {
        Sample::default()
    }
}

/// The `connected` member of the first volume of the capabilities file at `path`.
fn connected_in_file(path: &Path) -> Value {
    let text = std::fs::read_to_string(path).expect("the capabilities file");
    let value: Value = serde_json::from_str(&text).expect("the file is JSON");
    value["volumes"][0]["connected"].clone()
}

#[test]
fn a_disconnected_volume_rewrites_the_capabilities_document_on_macos_only() {
    // The second tick is a minute later, so the resident core probes again and sees the disconnect.
    for (os, rewritten) in [(Os::Macos, true), (Os::Windows, false)] {
        let dir = DataDir::new(if rewritten {
            "volume-macos"
        } else {
            "volume-windows"
        });
        std::fs::create_dir_all(&dir.path).expect("the folder exists");
        let volume = Rc::new(RefCell::new(VolumeInfo {
            id: "vol-sys".to_owned(),
            mount: "/".to_owned(),
            name: "Macintosh HD".to_owned(),
            system: true,
            connected: true,
            total_bytes: 1 << 40,
            free_bytes: Some(1 << 39),
            physical_disk: Some(0),
        }));
        let options = CoreOptions {
            data_dir: dir.path.clone(),
            role: Role::Resident,
            decimal_sep: ",".to_owned(),
            group_sep: ".".to_owned(),
            os,
            taskbar_supported: true,
        };
        let sampler = VolumeSampler {
            volume: Rc::clone(&volume),
        };
        let mut core =
            Core::new(options, Some(Box::new(sampler))).expect("the resident core is created");
        let file = dir.path.join(capabilities::CAPABILITIES_FILE);
        core.tick(0, 1_000, 0).expect("tick");
        assert_eq!(
            connected_in_file(&file),
            json!(true),
            "the document at start"
        );

        volume.borrow_mut().connected = false;
        let flags = core.tick(60_000, 61_000, 0).expect("tick").flags;

        assert_eq!(
            (flags & VT_FRAME_CAPABILITIES_CHANGED) != 0,
            rewritten,
            "the changed flag, rewritten {rewritten}"
        );
        assert_eq!(
            connected_in_file(&file),
            json!(!rewritten),
            "the connected member, rewritten {rewritten}"
        );
    }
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

#[test]
fn diagnostics_drain_returns_the_pending_events_once() {
    let _serial = serial();
    let dir = DataDir::new("diagnostics");
    std::fs::create_dir_all(&dir.path).expect("the folder exists");
    // Damaged settings are moved aside when the handle starts, and that is recorded as a diagnostic.
    std::fs::write(dir.path.join("settings.json"), "{ not json").expect("write the damaged file");
    let (status, core) = create_from_c(&options(&dir.path, "settings"));
    assert_eq!(status, VT_OK);

    let (status, bytes) = read_buffer(|out| unsafe { ffi::vt_diagnostics_drain(core, out) });
    assert_eq!(status, VT_OK);
    let lines = String::from_utf8(bytes).expect("the diagnostic lines are UTF-8");
    let found = lines.lines().any(|line| {
        let event: Value = serde_json::from_str(line).expect("each line is one JSON object");
        event["code"] == "settings_corrupt"
    });
    assert!(found, "{lines}");

    let (status, again) = read_buffer(|out| unsafe { ffi::vt_diagnostics_drain(core, out) });
    assert_eq!(status, VT_OK);
    assert!(again.is_empty(), "a drain empties the queue");
    unsafe { ffi::vt_destroy(core) };
}

/// Writes the default settings with `net.down` on the automatic unit (`"auto"`, stored as absent).
/// The defaults of a fresh file read the network indicators in bit/s, so a test that checks the
/// byte text of `net.down` writes this file first.
fn write_settings_with_automatic_net_down(dir: &Path) {
    let mut settings = serde_json::to_value(vitalis_core::settings::Settings::default())
        .expect("the defaults serialize");
    for item in settings["indicators"]
        .as_array_mut()
        .expect("the defaults list the indicators")
    {
        if item["id"] == "net.down" {
            item["unit"] = json!("auto");
        }
    }
    std::fs::create_dir_all(dir).expect("the folder exists");
    std::fs::write(dir.join("settings.json"), settings.to_string()).expect("write the settings");
}

#[test]
fn set_locale_changes_the_separators_of_the_reading_text() {
    let _serial = serial();
    let dir = DataDir::new("locale");
    write_settings_with_automatic_net_down(&dir.path);
    let core = ffi::create_with_sampler(&options(&dir.path, "resident"), network_sampler())
        .expect("the resident handle is created");
    assert_eq!(tick(core, 1_000, now_ms()).0, VT_OK);
    let (status, frame) = tick(core, 2_000, now_ms());
    assert_eq!(status, VT_OK);
    assert_eq!(
        long_text_of(core, frame, "net.down"),
        "1,5 KiB/s",
        "the options name the Portuguese separators"
    );

    assert_eq!(set_locale(core, c".".as_ptr(), c",".as_ptr()), VT_OK);
    let (status, frame) = tick(core, 3_000, now_ms());
    assert_eq!(status, VT_OK);
    assert_eq!(long_text_of(core, frame, "net.down"), "1.5 KiB/s");
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn net_down_text_is_bit_per_second_from_the_default_settings() {
    let _serial = serial();
    // No settings file: the defaults apply, and they read the network indicators in bit/s.
    let dir = DataDir::new("net-default-unit");
    let core = ffi::create_with_sampler(&options(&dir.path, "resident"), network_sampler())
        .expect("the resident handle is created");
    assert_eq!(tick(core, 1_000, now_ms()).0, VT_OK);
    let (status, frame) = tick(core, 2_000, now_ms());
    assert_eq!(status, VT_OK);
    // 1 536 B/s is 12 288 bit/s, that is 12 kbit/s, and the tray letter is the lowercase `k`.
    assert_eq!(long_text_of(core, frame, "net.down"), "12 kbit/s");
    assert_eq!(reading_of(core, frame, "net.down").unit_letter, b'k');
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn a_history_query_without_series_or_with_a_zero_range_is_an_invalid_argument() {
    let _serial = serial();
    let dir = DataDir::new("query-empty");
    let core = resident(&dir);
    assert_eq!(
        history_query(core, "", 3_600, 6).0,
        VT_ERR_INVALID_ARGUMENT,
        "no series"
    );
    assert_eq!(
        history_query(core, " , ", 3_600, 6).0,
        VT_ERR_INVALID_ARGUMENT,
        "only separators name no series"
    );
    assert_eq!(
        history_query(core, "cpu.user", 0, 6).0,
        VT_ERR_INVALID_ARGUMENT,
        "the range is at least one second"
    );
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn a_history_query_whose_text_is_too_long_or_not_utf8_is_an_invalid_argument() {
    let _serial = serial();
    let dir = DataDir::new("query-text");
    let core = resident(&dir);
    // One byte more than the 64 KiB limit of a text argument.
    let too_long = "a".repeat(64 * 1024 + 1);
    assert_eq!(
        history_query(core, &too_long, 3_600, 6).0,
        VT_ERR_INVALID_ARGUMENT
    );

    // The bytes are not UTF-8; the text still ends with the NUL of every C string.
    let text = CString::new(vec![b'c', b'p', b'u', 0xff]).expect("no NUL byte inside");
    let (status, _) =
        read_buffer(|out| unsafe { ffi::vt_history_query(core, text.as_ptr(), 3_600, 6, out) });
    assert_eq!(status, VT_ERR_INVALID_ARGUMENT);
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn update_evaluate_refuses_a_missing_body_and_a_body_over_one_mib() {
    let _serial = serial();
    let dir = DataDir::new("update-body");
    let core = resident(&dir);
    let body = br#"{"tag_name": "v9.9.9"}"#;

    // The header allows a NULL body only with length 0. The core refuses this case without reading.
    let (status, _) = read_buffer(|out| unsafe {
        ffi::vt_update_evaluate(core, 200, ptr::null(), body.len(), now_ms(), out)
    });
    assert_eq!(status, VT_ERR_INVALID_ARGUMENT, "a NULL body with a length");

    let oversized = vec![b' '; 1024 * 1024 + 1];
    let (status, _) = read_buffer(|out| unsafe {
        ffi::vt_update_evaluate(
            core,
            200,
            oversized.as_ptr(),
            oversized.len(),
            now_ms(),
            out,
        )
    });
    assert_eq!(status, VT_ERR_INVALID_ARGUMENT, "a body over 1 MiB");
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn create_refuses_an_empty_folder_or_separator_and_an_unknown_os() {
    let _serial = serial();
    let dir = DataDir::new("options-values");
    let valid: Value = serde_json::from_str(&options(&dir.path, "settings")).expect("valid JSON");
    for (key, value) in [
        ("data_dir", json!("")),
        ("decimal_sep", json!("")),
        ("group_sep", json!("")),
        ("os", json!("linux")),
    ] {
        let mut changed = valid.clone();
        changed[key] = value;
        let (status, handle) = create_from_c(&changed.to_string());
        assert_eq!(status, VT_ERR_INVALID_ARGUMENT, "{key} is refused");
        assert!(handle.is_null(), "{key}: no handle is made");
    }
}

#[test]
fn a_settings_patch_that_cannot_be_stored_is_an_io_error_without_an_error_object() {
    let _serial = serial();
    let dir = DataDir::new("settings-io");
    std::fs::create_dir_all(&dir.path).expect("the folder exists");
    // A folder in place of settings.json: the file cannot be read, so nothing is written over it.
    std::fs::create_dir(dir.path.join("settings.json")).expect("create the folder");
    let (status, core) = create_from_c(&options(&dir.path, "settings"));
    assert_eq!(status, VT_OK);

    let (status, error) = settings_update(core, r#"{"update_interval_s": 2}"#);
    assert_eq!(status, VT_ERR_IO, "an unreadable file is not written over");
    assert!(
        error.is_empty(),
        "only a validation error has an error object"
    );
    assert!(
        dir.path.join("settings.json").is_dir(),
        "the entry is not replaced"
    );
    unsafe { ffi::vt_destroy(core) };
}

#[test]
fn a_tick_while_paused_returns_the_last_frame_without_a_new_one() {
    let _serial = serial();
    let dir = DataDir::new("tick-paused");
    let core = resident(&dir);
    let (status, first) = tick(core, 1_000, now_ms());
    assert_eq!(status, VT_OK);
    // SAFETY: `first` is the frame of the last tick, and no tick or destroy has happened since.
    let revision = unsafe { (*first).revision };

    assert_eq!(unsafe { ffi::vt_set_activity(core, VT_PAUSED) }, VT_OK);
    let (status, paused) = tick(core, 2_000, now_ms());
    assert_eq!(status, VT_OK, "a tick while paused succeeds");
    assert!(!paused.is_null(), "the last frame is returned");
    // SAFETY: `paused` is the frame of the last tick, and no tick or destroy has happened since.
    assert_eq!(
        unsafe { (*paused).revision },
        revision,
        "nothing is computed while paused"
    );

    assert_eq!(unsafe { ffi::vt_set_activity(core, VT_ACTIVE) }, VT_OK);
    let (status, resumed) = tick(core, 3_000, now_ms());
    assert_eq!(status, VT_OK);
    // SAFETY: `resumed` is the frame of the last tick, and no tick or destroy has happened since.
    assert_eq!(unsafe { (*resumed).revision }, revision + 1);
    unsafe { ffi::vt_destroy(core) };
}
