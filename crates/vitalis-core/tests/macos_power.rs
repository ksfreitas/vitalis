//! The power, the memory temperature and the disk temperature on macOS, read through the real core with the real
//! macOS sampler: a resident handle on a temporary data folder, ticked with a monotonic clock that advances 1000 ms
//! per tick, the way the menu bar app ticks it. The order of the power rows is the one exception: its test scripts the
//! energy reading through the fake sampler, because no machine can be asked for given watts.
//!
//! What a machine offers depends on the machine: the processor power needs IOReport energy channels that move,
//! the system power needs the SMC, and a virtual machine has neither. Each test asserts the shape in both cases,
//! and that no row is ever missing its unit.

#![cfg(target_os = "macos")]

use std::ffi::CString;
use std::path::PathBuf;
use std::ptr;
use std::slice;
use std::sync::{Mutex, MutexGuard, PoisonError};
use std::time::{SystemTime, UNIX_EPOCH};

use serde_json::{json, Value};
use vitalis_core::catalog::Module;
use vitalis_core::ffi::{self, VtBuffer, VtCore, VT_OK};
use vitalis_core::frame::VtFrame;
use vitalis_core::panel::details_json;
use vitalis_core::{Core, CoreOptions, Os, Role};
use vitalis_sensors::fake::FakeSampler;
use vitalis_sensors::{EnergyReading, PowerComponent};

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
            "vitalis-power-{name}-{}-{nanos}",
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

/// The text of the number `key`, when the details have it.
fn text_of(details: &Value, key: &str) -> Option<String> {
    details["numbers"].as_array().and_then(|list| {
        list.iter()
            .find(|entry| entry["key"] == json!(key))
            .and_then(|entry| entry["text"].as_str().map(str::to_owned))
    })
}

/// The details of `module` after two ticks.
fn panel_details(name: &str, module: &str) -> Value {
    let dir = DataDir::new(name);
    let core = open(&dir);
    set_panel(core, Some(module));
    tick(core, 1);
    tick(core, 2);
    let result = details(core);
    // SAFETY: the handle is live and destroyed once.
    unsafe { ffi::vt_destroy(core) };
    result
}

#[test]
#[ignore = "needs a Mac that reports power (IOReport energy channels or the SMC): run with --ignored there"]
fn the_temperature_panel_lists_power_rows_in_watts() {
    let _serial = serial();
    let details = panel_details("tmp", "tmp");
    let keys = number_keys(&details);
    println!("numbers on this machine: {keys:?}");
    let power: Vec<&String> = keys
        .iter()
        .filter(|key| key.starts_with("power_"))
        .collect();
    assert!(
        !power.is_empty(),
        "this machine reports no power, so this test does not apply here: {keys:?}"
    );
    for key in &power {
        let text = text_of(&details, key).expect("a text");
        println!("{key}: {text}");
        assert!(text.ends_with(" W"), "{key} {text}");
        assert!(
            text.chars().next().is_some_and(|c| c.is_ascii_digit()),
            "{text}"
        );
    }
    // The components are numbered from zero in the order of their watts, and the total and the system power keep
    // their names wherever they fall in the list.
    let mut indices: Vec<usize> = power
        .iter()
        .filter_map(|key| key.strip_prefix("power_").and_then(|n| n.parse().ok()))
        .collect();
    indices.sort_unstable();
    assert_eq!(indices, (0..indices.len()).collect::<Vec<_>>());
    // The rows run from the largest to the smallest, the total and the system power included: the values are read
    // back in the order of the list, and each one must be a number.
    let watts: Vec<f64> = power
        .iter()
        .filter_map(|key| text_of(&details, key))
        .filter_map(|text| {
            text.strip_suffix(" W")
                .and_then(|number| number.replace(',', "").parse().ok())
        })
        .collect();
    assert_eq!(watts.len(), power.len(), "every power row has its watts");
    assert!(watts.windows(2).all(|pair| pair[0] >= pair[1]), "{watts:?}");
    let named: Vec<&String> = power
        .iter()
        .copied()
        .filter(|key| !key[6..].chars().all(|c| c.is_ascii_digit()))
        .collect();
    assert!(
        named
            .iter()
            .all(|key| *key == "power_total" || *key == "power_system"),
        "{named:?}"
    );
    if named.iter().any(|key| *key == "power_total") {
        assert!(
            keys.iter().any(|key| key == "power_0"),
            "a total needs the components it adds"
        );
    }
    // Every component names itself, so that the shell can map it to a word.
    for entry in details["numbers"].as_array().expect("a list") {
        let key = entry["key"].as_str().unwrap_or_default();
        if key.starts_with("power_") && key[6..].chars().all(|c| c.is_ascii_digit()) {
            assert!(
                entry["label"].as_str().is_some_and(|l| !l.is_empty()),
                "{entry}"
            );
        }
    }
}

#[test]
fn the_cpu_panel_lists_no_component_power_rows() {
    let _serial = serial();
    let details = panel_details("cpu", "cpu");
    assert!(
        number_keys(&details)
            .iter()
            .all(|key| !key.starts_with("power_")),
        "the CPU panel lists no component rows"
    );
}

#[test]
#[ignore = "needs a Mac that reports the processor power (IOReport energy channels): run with --ignored there"]
fn the_cpu_panel_shows_the_processor_power_in_watts() {
    let _serial = serial();
    let details = panel_details("cpu-power", "cpu");
    let text = text_of(&details, "power").expect("this machine reports no processor power");
    println!("cpu power: {text}");
    assert!(text.ends_with(" W"), "{text}");
}

#[test]
fn another_panel_lists_no_power() {
    let _serial = serial();
    for module in ["gpu", "mem", "disk", "net"] {
        let details = panel_details(&format!("other-{module}"), module);
        assert!(
            number_keys(&details)
                .iter()
                .all(|key| key != "power" && !key.starts_with("power_")),
            "{module}"
        );
    }
}

#[test]
fn the_cpu_panel_lists_no_memory_temperature() {
    let _serial = serial();
    let cpu = panel_details("mem-other", "cpu");
    assert_eq!(text_of(&cpu, "temperature"), None);
}

#[test]
#[ignore = "needs a Mac that reports a memory temperature (SMC): run with --ignored there"]
fn the_memory_panel_shows_the_temperature_in_degrees() {
    let _serial = serial();
    let details = panel_details("mem", "mem");
    let text =
        text_of(&details, "temperature").expect("this machine reports no memory temperature");
    println!("memory temperature: {text}");
    assert!(text.ends_with('°'), "{text}");
}

#[test]
fn the_disk_panel_lists_at_most_one_disk_temperature() {
    let _serial = serial();
    let details = panel_details("disk", "disk");
    let entries = details["disks"].as_array().cloned().unwrap_or_default();
    let temps: Vec<&str> = entries
        .iter()
        .filter_map(|entry| entry["temp_text"].as_str())
        .collect();
    println!(
        "disk temperatures: {temps:?}; numbers {:?}",
        number_keys(&details)
    );
    for text in &temps {
        assert!(text.ends_with('°'), "{text}");
    }
    // At most the system volume has one. Without a reading the Disk panel has no temperature number either.
    assert!(temps.len() <= 1, "{temps:?}");
    if temps.is_empty() {
        assert_eq!(text_of(&details, "temperature"), None);
    }
}

#[test]
#[ignore = "needs a Mac that reports the internal disk temperature: run with --ignored there"]
fn the_disk_panel_shows_the_internal_disk_temperature_in_degrees() {
    let _serial = serial();
    let details = panel_details("disk-temp", "disk");
    let temps: Vec<&str> = details["disks"]
        .as_array()
        .map(|entries| {
            entries
                .iter()
                .filter_map(|entry| entry["temp_text"].as_str())
                .collect()
        })
        .unwrap_or_default();
    assert_eq!(
        temps.len(),
        1,
        "the internal volume has one temperature: {temps:?}"
    );
    assert!(temps[0].ends_with('°'), "{}", temps[0]);
}

/// The power rows run from the largest to the smallest, the total and the system power included, whatever order the
/// components come in: here they arrive in ascending order and the system power is the largest. The reading is
/// scripted, because no machine can be asked for given watts.
#[test]
fn the_temperature_panel_orders_the_power_rows_from_the_largest() {
    let _serial = serial();
    let dir = DataDir::new("power-order");
    let mut fake = FakeSampler::new();
    fake.script_energy(vec![Ok(EnergyReading {
        components: vec![
            PowerComponent {
                name: "ANE".to_owned(),
                watts: 0.0,
            },
            PowerComponent {
                name: "GPU Energy".to_owned(),
                watts: 1.5,
            },
            PowerComponent {
                name: "CPU Energy".to_owned(),
                watts: 4.0,
            },
        ],
        system_w: Some(18.5),
    })]);
    let options = CoreOptions {
        data_dir: dir.0.clone(),
        role: Role::Resident,
        decimal_sep: ".".to_owned(),
        group_sep: ",".to_owned(),
        os: Os::Macos,
        taskbar_supported: true,
    };
    let mut core = Core::new(options, Some(Box::new(fake))).expect("a resident core");
    core.set_panel(Some(Module::Tmp));
    core.tick(1_000, wall_ms(), 0).expect("tick");
    core.tick(2_000, wall_ms(), 0).expect("tick");
    let details: Value = serde_json::from_str(&details_json(&core)).expect("the details are JSON");

    let power: Vec<String> = number_keys(&details)
        .into_iter()
        .filter(|key| key.starts_with("power_"))
        .collect();
    assert_eq!(
        power,
        vec![
            "power_system",
            "power_total",
            "power_0",
            "power_1",
            "power_2"
        ]
    );
    // The label is the component's own name, so the shell can map it: it travels with its watts. The components are
    // numbered in their sorted order, so `power_0` is the processor.
    let expected = [
        ("power_system", "18.5 W", None),
        ("power_total", "5.5 W", None),
        ("power_0", "4 W", Some("CPU Energy")),
        ("power_1", "1.5 W", Some("GPU Energy")),
        ("power_2", "0 W", Some("ANE")),
    ];
    for (key, text, label) in expected {
        assert_eq!(text_of(&details, key).as_deref(), Some(text), "{key}");
        let entry = details["numbers"]
            .as_array()
            .and_then(|list| list.iter().find(|entry| entry["key"] == json!(key)));
        assert_eq!(
            entry.and_then(|entry| entry["label"].as_str()),
            label,
            "{key}"
        );
    }
}
