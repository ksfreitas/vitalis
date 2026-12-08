//! The fans of the Temperature panel on macOS, read through the real core with the real macOS sampler: a
//! resident handle on a temporary data folder, ticked with a monotonic clock that advances 1000 ms per tick,
//! the way the menu bar app ticks it.
//!
//! Whether the machine has fans depends on the machine: a MacBook Pro has them, a MacBook Air or a virtual
//! machine has none. The test asserts the shape in both cases, and that no fan is ever missing its unit.

#![cfg(target_os = "macos")]

use std::ffi::CString;
use std::path::PathBuf;
use std::ptr;
use std::slice;
use std::sync::{Mutex, MutexGuard, PoisonError};
use std::time::{SystemTime, UNIX_EPOCH};

use serde_json::{json, Value};
use vitalis_core::ffi::{self, VtBuffer, VtCore, VT_OK};
use vitalis_core::frame::VtFrame;

/// The tests share the process-wide handle registry, so they run one at a time.
static SERIAL: Mutex<()> = Mutex::new(());

fn serial() -> MutexGuard<'static, ()> {
    SERIAL.lock().unwrap_or_else(PoisonError::into_inner)
}

/// A temporary data folder, removed when the test ends.
struct DataDir(PathBuf);

impl DataDir {
    fn new(name: &str) -> DataDir {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map_or(0, |elapsed| elapsed.as_nanos());
        DataDir(std::env::temp_dir().join(format!(
            "vitalis-fans-{name}-{}-{nanos}",
            std::process::id()
        )))
    }
}

impl Drop for DataDir {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

fn wall_ms() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map_or(0, |elapsed| i64::try_from(elapsed.as_millis()).unwrap_or(0))
}

/// A resident handle with the macOS sampler, with the English separators.
fn open(dir: &DataDir) -> *mut VtCore {
    let text = CString::new(
        json!({
            "data_dir": dir.0.to_string_lossy(),
            "role": "resident",
            "decimal_sep": ".",
            "group_sep": ",",
            "os": "macos",
        })
        .to_string(),
    )
    .expect("no NUL byte");
    let mut core: *mut VtCore = ptr::null_mut();
    // SAFETY: `text` is NUL-terminated for the call and `core` is a valid out pointer.
    let status = unsafe { ffi::vt_create(text.as_ptr(), &mut core) };
    assert_eq!(status, VT_OK, "the macOS sampler is built");
    core
}

fn set_panel(core: *mut VtCore, module: Option<&str>) {
    let text = module.map(|name| CString::new(name).expect("no NUL byte"));
    let pointer = text.as_ref().map_or(ptr::null(), |name| name.as_ptr());
    // SAFETY: the handle is live; `pointer` is NULL or NUL-terminated for the call.
    assert_eq!(unsafe { ffi::vt_set_panel(core, pointer) }, VT_OK);
}

/// One tick at `tick_no` seconds of monotonic time.
fn tick(core: *mut VtCore, tick_no: u64) {
    let mut frame: *const VtFrame = ptr::null();
    // SAFETY: the handle is live and `frame` is a valid out pointer.
    let status = unsafe { ffi::vt_tick(core, tick_no * 1_000, wall_ms(), 0, &mut frame) };
    assert_eq!(status, VT_OK);
}

/// The panel details as JSON.
fn details(core: *mut VtCore) -> Value {
    let mut buffer = VtBuffer {
        data: ptr::null(),
        len: 0,
    };
    // SAFETY: the handle is live and `buffer` is a valid out pointer.
    assert_eq!(unsafe { ffi::vt_panel_details(core, &mut buffer) }, VT_OK);
    // SAFETY: the core wrote `len` bytes at `data`; the buffer is freed once below.
    let bytes = unsafe { slice::from_raw_parts(buffer.data, buffer.len) }.to_vec();
    // SAFETY: the buffer was written by the core and is released once.
    unsafe { ffi::vt_buffer_free(&mut buffer) };
    serde_json::from_slice(&bytes).expect("the details are JSON")
}

/// The keys of the numbers of the details, in order.
fn number_keys(details: &Value) -> Vec<String> {
    details["numbers"]
        .as_array()
        .map(|list| {
            list.iter()
                .filter_map(|entry| entry["key"].as_str().map(str::to_owned))
                .collect()
        })
        .unwrap_or_default()
}

#[test]
fn the_temperature_panel_lists_the_fans_of_this_machine_or_none() {
    let _serial = serial();
    let dir = DataDir::new("panel");
    let core = open(&dir);
    set_panel(core, Some("tmp"));
    tick(core, 1);
    tick(core, 2);
    let open_details = details(core);
    // SAFETY: the handle is live and destroyed once.
    unsafe { ffi::vt_destroy(core) };

    let keys = number_keys(&open_details);
    let fans: Vec<&Value> = open_details["numbers"]
        .as_array()
        .map(|list| {
            list.iter()
                .filter(|entry| entry["key"].as_str().is_some_and(|k| k.starts_with("fan_")))
                .collect()
        })
        .unwrap_or_default();
    println!("numbers on this machine: {keys:?}");
    // No fan is a valid answer on this machine (a MacBook Air, a virtual machine): the checks below then cover nothing.
    for (index, entry) in fans.iter().enumerate() {
        assert_eq!(entry["key"], json!(format!("fan_{index}")));
        let text = entry["text"].as_str().expect("the text is a string");
        println!("fan_{index}: {text}");
        assert!(text.ends_with(" rpm"), "{text}");
        assert!(
            text.chars().next().is_some_and(|c| c.is_ascii_digit()),
            "{text}"
        );
    }
    // The fans follow the zones in the numbers, and only the power numbers come after them.
    if let Some(first_fan) = keys.iter().position(|key| key.starts_with("fan_")) {
        assert!(
            keys[first_fan..]
                .iter()
                .all(|key| key.starts_with("fan_") || key.starts_with("power_")),
            "{keys:?}"
        );
    }
}

#[test]
#[ignore = "needs a Mac with at least two fans, for example a MacBook Pro: run with --ignored there"]
fn the_temperature_panel_lists_the_fans_fastest_first() {
    let _serial = serial();
    let dir = DataDir::new("fans-order");
    let core = open(&dir);
    set_panel(core, Some("tmp"));
    tick(core, 1);
    tick(core, 2);
    let open_details = details(core);
    // SAFETY: the handle is live and destroyed once.
    unsafe { ffi::vt_destroy(core) };

    // The English separators: the comma groups the thousands, so "2,150 rpm" is 2150.
    let rpms: Vec<f64> = open_details["numbers"]
        .as_array()
        .map(|list| {
            list.iter()
                .filter(|entry| entry["key"].as_str().is_some_and(|k| k.starts_with("fan_")))
                .filter_map(|entry| entry["text"].as_str())
                .filter_map(|text| {
                    text.strip_suffix(" rpm")
                        .and_then(|number| number.replace(',', "").parse().ok())
                })
                .collect()
        })
        .unwrap_or_default();
    assert!(
        rpms.len() >= 2,
        "fewer than two fans on this machine: {rpms:?}"
    );
    assert!(
        rpms.windows(2).all(|pair| pair[0] >= pair[1]),
        "the fans are listed fastest first: {rpms:?}"
    );
}

#[test]
fn another_panel_lists_no_fan() {
    let _serial = serial();
    let dir = DataDir::new("other");
    let core = open(&dir);
    set_panel(core, Some("cpu"));
    tick(core, 1);
    tick(core, 2);
    let cpu_details = details(core);
    // SAFETY: the handle is live and destroyed once.
    unsafe { ffi::vt_destroy(core) };
    assert!(
        number_keys(&cpu_details)
            .iter()
            .all(|key| !key.starts_with("fan_")),
        "the CPU panel shows no fan"
    );
}
