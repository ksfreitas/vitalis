//! The memory pressure of the Memory panel on macOS, read through the real core with the real macOS sampler: a
//! resident handle on a temporary data folder, ticked with a monotonic clock that advances 1000 ms per tick,
//! the way the menu bar app ticks it.
//!
//! The value depends on the machine and the moment, so the tests assert the shape: the entry exists while the
//! Memory panel is open, its state is a hero state code, its text is a percent, and no other panel carries it.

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
            "vitalis-pressure-{name}-{}-{nanos}",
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

/// The `pressure` entry of the numbers of the details, when there is one.
fn pressure_entry(details: &Value) -> Option<&Value> {
    details["numbers"]
        .as_array()?
        .iter()
        .find(|entry| entry["key"] == "pressure")
}

#[test]
fn the_memory_panel_lists_the_pressure_of_this_machine() {
    let _serial = serial();
    let dir = DataDir::new("panel");
    let core = open(&dir);
    set_panel(core, Some("mem"));
    tick(core, 1);
    tick(core, 2);
    let open_details = details(core);
    // SAFETY: the handle is live and destroyed once.
    unsafe { ffi::vt_destroy(core) };

    // The pressure comes from a public sysctl that every Mac answers, so a missing entry is a failure, not a skip.
    let entry =
        pressure_entry(&open_details).expect("the Memory panel lists the pressure of this machine");
    println!("pressure: {entry}");
    let state = entry["state"].as_u64().expect("the state is a number");
    assert!(state <= 2, "a normal, warning or critical state: {state}");
    let text = entry["text"].as_str().expect("the text is a string");
    assert!(
        text.is_empty() || (text.ends_with('%') && text[..text.len() - 1].parse::<u8>().is_ok()),
        "a percent or nothing: {text:?}"
    );
}

#[test]
fn another_panel_and_a_closed_panel_list_no_pressure() {
    let _serial = serial();
    let dir = DataDir::new("other");
    let core = open(&dir);
    set_panel(core, Some("cpu"));
    tick(core, 1);
    tick(core, 2);
    let cpu_details = details(core);
    set_panel(core, Some("mem"));
    tick(core, 3);
    set_panel(core, None);
    tick(core, 4);
    let closed_details = details(core);
    // SAFETY: the handle is live and destroyed once.
    unsafe { ffi::vt_destroy(core) };
    assert!(pressure_entry(&cpu_details).is_none());
    assert!(
        closed_details["module"].is_null(),
        "no panel is open: {closed_details}"
    );
}
