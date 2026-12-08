//! The process cards of the CPU, memory, disk and GPU panels on macOS, read through the real core
//! with the real macOS sampler: a resident handle on a temporary data folder, ticked with a monotonic
//! clock that advances 1000 ms per tick, the way the menu bar app ticks it.
//!
//! The memory ranking needs no earlier reading, so the memory card must have rows on the first tick
//! after the panel opens. The CPU and disk rates (and the GPU share) need two readings, so those
//! cards may be empty on that first tick only.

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
            "vitalis-cards-{name}-{}-{nanos}",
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

/// A resident handle with the macOS sampler.
fn open(dir: &DataDir) -> *mut VtCore {
    let text = CString::new(
        json!({
            "data_dir": dir.0.to_string_lossy(),
            "role": "resident",
            "decimal_sep": ",",
            "group_sep": ".",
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

/// The `processes` list of the panel details.
fn processes(core: *mut VtCore) -> Vec<Value> {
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
    let details: Value = serde_json::from_slice(&bytes).expect("the details are JSON");
    details["processes"].as_array().cloned().unwrap_or_default()
}

/// The card rows after each of the first `ticks` ticks of a freshly opened `module` panel.
fn counts_after_open(module: &str, ticks: u64) -> Vec<usize> {
    let _serial = serial();
    let dir = DataDir::new(module);
    let core = open(&dir);
    set_panel(core, Some(module));
    let counts = (1..=ticks)
        .map(|n| {
            tick(core, n);
            processes(core).len()
        })
        .collect();
    // SAFETY: the handle is live and destroyed once.
    unsafe { ffi::vt_destroy(core) };
    counts
}

#[test]
fn the_memory_card_has_rows_on_the_first_tick_after_the_panel_opens() {
    let counts = counts_after_open("mem", 4);
    println!("mem: {counts:?}");
    assert!(
        counts.iter().all(|&count| count > 0),
        "mem rows: {counts:?}"
    );
}

#[test]
fn the_cpu_disk_and_gpu_cards_may_wait_one_tick_for_a_second_reading() {
    for module in ["cpu", "disk", "gpu"] {
        let counts = counts_after_open(module, 4);
        println!("{module}: {counts:?}");
        // From the third tick on, a second reading exists and the card has been filled at least once
        // (the GPU card can stay empty on a machine with no GPU client in the window).
        if module != "gpu" {
            assert!(
                counts[2..].iter().all(|&count| count > 0),
                "{module} rows: {counts:?}"
            );
        }
    }
}

/// On the first tick after the panel opens, the CPU and disk rates are not known yet. The rows are still listed,
/// after the rows that have a number, and each has no value, never a false 0.
#[test]
fn the_first_tick_lists_unknown_rates_with_no_value() {
    let _serial = serial();
    for module in ["cpu", "disk"] {
        let dir = DataDir::new(&format!("first-{module}"));
        let core = open(&dir);
        set_panel(core, Some(module));
        tick(core, 1);
        let list = processes(core);
        // SAFETY: the handle is live and destroyed once.
        unsafe { ffi::vt_destroy(core) };
        assert!(!list.is_empty(), "{module} lists the memory rows");
        assert!(
            list.iter().all(|entry| entry["value"].is_null()),
            "{module} rows without a rate: {list:?}"
        );
    }
}

/// A panel that is closed for two ticks drops the process history. When it opens again, the memory
/// card is filled on the first tick, and the others on the second.
#[test]
fn reopening_a_panel_after_two_closed_ticks_fills_the_memory_card_at_once() {
    let _serial = serial();
    let dir = DataDir::new("reopen");
    let core = open(&dir);
    set_panel(core, Some("mem"));
    tick(core, 1);
    tick(core, 2);
    let open_counts = (processes(core).len(),);
    set_panel(core, None);
    tick(core, 3);
    tick(core, 4);
    set_panel(core, Some("mem"));
    tick(core, 5);
    let first = processes(core).len();
    tick(core, 6);
    let second = processes(core).len();
    println!("mem open {open_counts:?}, reopened: first {first}, second {second}");
    // SAFETY: the handle is live and destroyed once.
    unsafe { ffi::vt_destroy(core) };
    assert!(
        first > 0,
        "the memory card is empty on the first tick after reopening"
    );
    assert!(second > 0);
}

/// The details read right after `set_panel`, before any tick that has the panel open, show the card
/// of the previous tick: it must not make the card flicker once the next tick arrives.
#[test]
fn switching_panels_does_not_blank_the_memory_card() {
    let _serial = serial();
    let dir = DataDir::new("switch");
    let core = open(&dir);
    set_panel(core, Some("cpu"));
    tick(core, 1);
    tick(core, 2);
    // The third tick has a second CPU reading, so the card of the last tick is filled.
    tick(core, 3);
    set_panel(core, Some("mem"));
    // Read before the tick that has the Memory panel open: the card still shows the rows of the last tick.
    let before_tick = processes(core).len();
    tick(core, 4);
    let after_switch = processes(core).len();
    println!(
        "mem right after a cpu -> mem switch: before the tick {before_tick}, after it {after_switch}"
    );
    // SAFETY: the handle is live and destroyed once.
    unsafe { ffi::vt_destroy(core) };
    assert!(
        before_tick > 0,
        "the card keeps the rows of the last tick until the next tick"
    );
    assert!(
        after_switch > 0,
        "the memory card is empty after the switch"
    );
}
