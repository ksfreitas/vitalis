//! Tests for `settings.json` (T020): defaults, clamp on load, validation on update, the `.corrupt`
//! backup, the atomic write and the merge patch. Each test names the rule it checks.

mod common;

use common::{resident_options, SharedFake, TempDir};
use serde_json::{json, Value};
use std::fs;
use std::io;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};
use vitalis_core::catalog::{
    default_indicator_ids, indicator, is_style_allowed_macos, macos_default_style, windows_styles,
    Module,
};
use vitalis_core::settings::{
    self, DiskSetting, DisplayMode, GpuTrayMode, IndicatorSetting, NetUnit, Settings,
    ValidationError, SETTINGS_FILE,
};
use vitalis_core::{Core, CoreError, CoreOptions, Os, Role};

/// Positions of some indicators in the default list (catalog order).
const CPU: usize = 0;
const MEM: usize = 4;
const DISK0: usize = 5;

/// A scratch directory under the system temp folder, removed when the test ends.
struct Scratch(PathBuf);

impl Scratch {
    fn new(name: &str) -> Self {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map(|elapsed| elapsed.as_nanos())
            .unwrap_or_default();
        let dir = std::env::temp_dir().join(format!(
            "vitalis-settings-{name}-{}-{nanos}",
            std::process::id()
        ));
        fs::create_dir_all(&dir).expect("create the scratch directory");
        Self(dir)
    }

    fn path(&self) -> &Path {
        &self.0
    }

    fn file(&self) -> PathBuf {
        self.0.join(SETTINGS_FILE)
    }

    fn corrupt_file(&self) -> PathBuf {
        self.0.join("settings.json.corrupt")
    }
}

impl Drop for Scratch {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

/// The defaults as a JSON value, the starting point for edited settings files.
fn default_value() -> Value {
    serde_json::to_value(Settings::default()).expect("the defaults serialize")
}

/// The indicator object with `id` inside a settings JSON value.
fn indicator_mut<'a>(value: &'a mut Value, id: &str) -> &'a mut Value {
    value["indicators"]
        .as_array_mut()
        .expect("indicators is an array")
        .iter_mut()
        .find(|item| item["id"] == id)
        .expect("the indicator is present")
}

/// Sets the thresholds of one indicator in a settings JSON value.
fn set_thresholds(value: &mut Value, id: &str, warn: Value, crit: Value) {
    let item = indicator_mut(value, id);
    item["warn"] = warn;
    item["crit"] = crit;
}

/// The `indicators` member of a settings JSON value wrapped as a patch.
fn indicators_patch_with(id: &str, warn: Value, crit: Value) -> Value {
    let mut value = default_value();
    set_thresholds(&mut value, id, warn, crit);
    json!({ "indicators": value["indicators"] })
}

fn write_value(scratch: &Scratch, value: &Value) {
    fs::write(scratch.file(), value.to_string()).expect("write the settings file");
}

fn write_text(scratch: &Scratch, text: &str) {
    fs::write(scratch.file(), text).expect("write the settings file");
}

/// Writes `value` as the settings file, loads it and returns the settings. The file must be valid
/// JSON, so nothing is moved aside.
fn load_value(scratch: &Scratch, value: &Value) -> Settings {
    write_value(scratch, value);
    let outcome = settings::load(scratch.path());
    assert!(
        !outcome.corrupt_backup,
        "a readable file must not be moved aside"
    );
    outcome.settings
}

fn find<'a>(settings: &'a Settings, id: &str) -> &'a IndicatorSetting {
    settings
        .indicators
        .iter()
        .find(|item| item.id == id)
        .expect("the indicator is present")
}

fn thresholds(settings: &Settings, id: &str) -> (Option<f32>, Option<f32>) {
    let item = find(settings, id);
    (item.warn, item.crit)
}

fn error(field: &str, code: &str, min: Option<f64>, max: Option<f64>) -> ValidationError {
    ValidationError {
        field: field.to_string(),
        code: code.to_string(),
        min,
        max,
    }
}

/// Applies `patch` to `current`, which must be rejected, and returns the error.
fn rejected(current: &Settings, patch: &Value) -> ValidationError {
    settings::apply_patch(current, &patch.to_string()).expect_err("the patch must be rejected")
}

/// Applies `patch` to `current`, which must be accepted, and returns the new settings.
fn accepted(current: &Settings, patch: &Value) -> Settings {
    settings::apply_patch(current, &patch.to_string()).expect("the patch must be accepted")
}

/// Names of the entries in `dir`, sorted.
fn entry_names(dir: &Path) -> Vec<String> {
    let mut names: Vec<String> = fs::read_dir(dir)
        .expect("read the directory")
        .map(|entry| {
            entry
                .expect("directory entry")
                .file_name()
                .into_string()
                .expect("UTF-8 file name")
        })
        .collect();
    names.sort();
    names
}

// Defaults

#[test]
fn defaults_match_the_contract_example() {
    let defaults = Settings::default();
    assert_eq!(defaults.schema, 1);
    assert!(defaults.start_at_login);
    assert!(!defaults.crisp_icon);
    assert_eq!(defaults.gpu_tray_mode, GpuTrayMode::Busiest);

    let cpu = find(&defaults, "cpu");
    assert!(cpu.visible);
    assert_eq!(cpu.style_windows, "number");
    assert_eq!(cpu.style_macos, "chart");
    assert_eq!(cpu.warn, Some(70.0));
    assert_eq!(cpu.crit, Some(90.0));
    assert!(cpu.alert_color);
    assert!(cpu.keep_history_hidden);

    let disk = find(&defaults, "disk:0");
    assert_eq!(disk.style_windows, "bar");
    assert_eq!(disk.style_macos, "read_write");

    assert!(!defaults.latency.enabled);
    assert_eq!(defaults.latency.target, "gateway");
    assert!(!defaults.fps.enabled);
    assert!(settings::validate(&defaults).is_ok());
}

#[test]
fn default_indicators_follow_the_catalog() {
    let defaults = Settings::default();
    let ids: Vec<&str> = defaults
        .indicators
        .iter()
        .map(|item| item.id.as_str())
        .collect();
    assert_eq!(ids, default_indicator_ids());

    for item in &defaults.indicators {
        let def = indicator(&item.id).expect("a catalog indicator");
        assert_eq!(
            item.visible, def.default_visible,
            "visibility of {}",
            item.id
        );
        assert_eq!(item.warn, def.default_warn, "warn of {}", item.id);
        assert_eq!(item.crit, def.default_crit, "crit of {}", item.id);
        assert!(item.alert_color, "alert color of {}", item.id);
        assert!(item.keep_history_hidden, "history of {}", item.id);

        let windows = if def.module == Module::Disk {
            "bar"
        } else {
            "number"
        };
        assert_eq!(item.style_windows, windows, "Windows style of {}", item.id);
        assert!(windows_styles().contains(&item.style_windows.as_str()));

        assert_eq!(
            item.style_macos,
            macos_default_style(def.module),
            "macOS style of {}",
            item.id
        );
        assert!(is_style_allowed_macos(&item.id, &item.style_macos));
    }
}

#[test]
fn default_disks_are_the_system_volume_in_slot_zero() {
    let defaults = Settings::default();
    assert_eq!(defaults.disks.len(), 1);
    let disk = &defaults.disks[0];
    assert_eq!(disk.slot, 0);
    assert_eq!(disk.id, "");
    assert_eq!(disk.label, "SSD");
}

#[test]
fn missing_members_take_the_defaults() {
    let parsed: Settings = serde_json::from_str("{}").expect("an empty object is valid");
    // `display_mode` is the exception: absent from a file it means the tray, while a new installation
    // starts on the taskbar.
    let expected = Settings {
        display_mode: DisplayMode::Tray,
        ..Settings::default()
    };
    assert_eq!(parsed, expected);
}

// Missing file and store

#[test]
fn missing_file_gives_defaults_and_creates_nothing_until_a_store() {
    let scratch = Scratch::new("missing");
    let outcome = settings::load(scratch.path());
    assert_eq!(outcome.settings, Settings::default());
    assert_eq!(outcome.settings.display_mode, DisplayMode::Taskbar);
    assert!(!outcome.corrupt_backup);
    assert!(!scratch.file().exists());

    settings::store(scratch.path(), &outcome.settings).expect("store the defaults");
    assert!(scratch.file().is_file());
}

#[test]
fn store_creates_a_missing_directory() {
    let scratch = Scratch::new("create-dir");
    let nested = scratch.path().join("nested");
    settings::store(&nested, &Settings::default()).expect("store into a new directory");
    assert!(nested.join(SETTINGS_FILE).is_file());
    assert_eq!(settings::load(&nested).settings, Settings::default());
}

#[test]
fn store_then_load_round_trips() {
    let scratch = Scratch::new("round-trip");
    let mut settings = Settings {
        update_interval_s: 3,
        ..Default::default()
    };
    settings.start_at_login = false;
    settings.crisp_icon = true;
    settings.gpu_tray_mode = GpuTrayMode::PerGpu;
    settings.indicators[CPU].visible = false;
    settings.indicators.push(IndicatorSetting {
        id: "disk:2".to_string(),
        visible: true,
        style_windows: "bar".to_string(),
        style_macos: "read_write".to_string(),
        warn: Some(75.0),
        crit: Some(95.0),
        alert_color: false,
        keep_history_hidden: true,
        ..Default::default()
    });
    settings.disks.push(DiskSetting {
        slot: 2,
        id: r"\\?\Volume{0b1c}\".to_string(),
        label: "D:".to_string(),
        ..Default::default()
    });
    settings.latency.enabled = true;
    settings.latency.target = "1.1.1.1".to_string();
    settings.fps.enabled = true;

    settings::store(scratch.path(), &settings).expect("store");
    let outcome = settings::load(scratch.path());
    assert!(!outcome.corrupt_backup);
    assert_eq!(outcome.settings, settings);
}

#[test]
fn store_replaces_the_file_without_leaving_temporary_files() {
    let scratch = Scratch::new("atomic");
    settings::store(scratch.path(), &Settings::default()).expect("first store");

    let changed = Settings {
        update_interval_s: 5,
        ..Default::default()
    };
    settings::store(scratch.path(), &changed).expect("second store");

    assert_eq!(entry_names(scratch.path()), vec![SETTINGS_FILE.to_string()]);
    assert_eq!(settings::load(scratch.path()).settings, changed);
}

#[test]
fn store_rejects_invalid_settings_and_keeps_the_file() {
    let scratch = Scratch::new("store-invalid");
    settings::store(scratch.path(), &Settings::default()).expect("store the defaults");
    let before = fs::read(scratch.file()).expect("read the stored file");

    let broken = Settings {
        update_interval_s: 0,
        ..Default::default()
    };
    let err = settings::store(scratch.path(), &broken).expect_err("invalid settings are refused");
    assert_eq!(err.kind(), io::ErrorKind::InvalidInput);
    assert!(err.to_string().contains(r#""field":"update_interval_s""#));

    assert_eq!(fs::read(scratch.file()).expect("read the file"), before);
    assert_eq!(entry_names(scratch.path()), vec![SETTINGS_FILE.to_string()]);
}

// Update interval default: 3 s on macOS, 1 s on Windows (DEFAULT_UPDATE_INTERVAL_S)

#[cfg(target_os = "macos")]
#[test]
fn the_default_update_interval_is_three_seconds_on_macos() {
    assert_eq!(Settings::default().update_interval_s, 3);
    assert_eq!(settings::DEFAULT_UPDATE_INTERVAL_S, 3);
}

#[cfg(not(target_os = "macos"))]
#[test]
fn the_default_update_interval_is_one_second_off_macos() {
    assert_eq!(Settings::default().update_interval_s, 1);
    assert_eq!(settings::DEFAULT_UPDATE_INTERVAL_S, 1);
}

#[test]
fn a_stored_update_interval_is_kept_whatever_the_default_is() {
    let scratch = Scratch::new("interval-kept");
    // A value that differs from this platform's default, so the test cannot pass by accident.
    let stored: u32 = if cfg!(target_os = "macos") { 1 } else { 3 };
    let mut value = default_value();
    value["update_interval_s"] = json!(stored);
    assert_eq!(load_value(&scratch, &value).update_interval_s, stored);
}

#[test]
fn a_missing_update_interval_takes_the_platform_default() {
    let scratch = Scratch::new("interval-missing");
    let mut value = default_value();
    value
        .as_object_mut()
        .expect("the settings are an object")
        .remove("update_interval_s");
    assert_eq!(
        load_value(&scratch, &value).update_interval_s,
        settings::DEFAULT_UPDATE_INTERVAL_S
    );
}

#[test]
fn an_invalid_stored_update_interval_gives_the_platform_default() {
    let scratch = Scratch::new("interval-invalid");
    write_text(&scratch, r#"{"update_interval_s":"fast"}"#);
    let outcome = settings::load(scratch.path());
    assert!(
        outcome.corrupt_backup,
        "a text interval makes the file corrupt"
    );
    assert_eq!(
        outcome.settings.update_interval_s,
        settings::DEFAULT_UPDATE_INTERVAL_S
    );
}

// Clamp on load

#[test]
fn update_interval_is_clamped_on_load() {
    let scratch = Scratch::new("interval");
    let cases = [
        (json!(0), 1),
        (json!(-3), 1),
        (json!(4), 4),
        (json!(11), 10),
        (json!(5_000_000_000u64), 10),
    ];
    for (stored, expected) in cases {
        let mut value = default_value();
        value["update_interval_s"] = stored.clone();
        let loaded = load_value(&scratch, &value);
        assert_eq!(loaded.update_interval_s, expected, "stored {stored}");
    }
}

#[test]
fn a_missing_history_interval_reads_as_ten() {
    // The member is new: a file without it takes the default of 10 s.
    let scratch = Scratch::new("history-interval-missing");
    assert_eq!(Settings::default().history_interval_s, 10);
    assert_eq!(settings::DEFAULT_HISTORY_INTERVAL_S, 10);
    let mut value = default_value();
    value
        .as_object_mut()
        .expect("the settings are an object")
        .remove("history_interval_s");
    assert_eq!(load_value(&scratch, &value).history_interval_s, 10);
}

#[test]
fn history_interval_is_clamped_to_1_to_60_on_load() {
    let scratch = Scratch::new("history-interval-clamp");
    let cases = [
        (json!(0), 1),
        (json!(-3), 1),
        (json!(61), 60),
        (json!(5_000_000_000u64), 60),
        (json!(30), 30),
    ];
    for (stored, expected) in cases {
        let mut value = default_value();
        value["history_interval_s"] = stored.clone();
        let loaded = load_value(&scratch, &value);
        assert_eq!(loaded.history_interval_s, expected, "stored {stored}");
    }
}

#[test]
fn thresholds_are_clamped_to_their_range_on_load() {
    let scratch = Scratch::new("thresholds");
    let mut value = default_value();
    set_thresholds(&mut value, "cpu", json!(150), json!(100));
    set_thresholds(&mut value, "gtp", json!(150), json!(200));
    set_thresholds(&mut value, "mem", json!(-5), json!(90));
    let loaded = load_value(&scratch, &value);

    assert_eq!(thresholds(&loaded, "cpu"), (Some(100.0), Some(100.0)));
    assert_eq!(thresholds(&loaded, "gtp"), (Some(120.0), Some(120.0)));
    assert_eq!(thresholds(&loaded, "mem"), (Some(0.0), Some(90.0)));
}

#[test]
fn crit_below_warn_is_swapped_on_load() {
    let scratch = Scratch::new("swap");
    let mut value = default_value();
    set_thresholds(&mut value, "cpu", json!(90), json!(70));
    let loaded = load_value(&scratch, &value);
    assert_eq!(thresholds(&loaded, "cpu"), (Some(70.0), Some(90.0)));
}

#[test]
fn defaults_have_no_battery_indicator() {
    // The battery indicator was removed (owner decision, 2026-12-06): the default list has no `bat`.
    let defaults = Settings::default();
    assert!(defaults.indicators.iter().all(|item| item.id != "bat"));
    assert!(!default_indicator_ids().contains(&"bat"));
    assert_eq!(defaults.indicators.len(), 9);
}

#[test]
fn older_battery_entry_with_inverted_thresholds_loads_and_is_dropped() {
    // A settings.json written before the battery indicator was removed still has a `bat` entry, with the
    // thresholds 20 and 10 of the inverted rule. It loads without error and the entry is dropped like any
    // unknown id, so the next write has no `bat` entry and the other indicators are read as before.
    let scratch = Scratch::new("battery-compat");
    let mut value = default_value();
    value["indicators"]
        .as_array_mut()
        .expect("indicators is an array")
        .push(json!({
            "id": "bat",
            "visible": true,
            "style_windows": "number",
            "style_macos": "ring",
            "warn": 20,
            "crit": 10,
            "alert_color": true,
            "keep_history_hidden": true
        }));
    let loaded = load_value(&scratch, &value);

    let ids: Vec<&str> = loaded
        .indicators
        .iter()
        .map(|item| item.id.as_str())
        .collect();
    assert_eq!(ids, default_indicator_ids());
    assert_eq!(thresholds(&loaded, "cpu"), (Some(70.0), Some(90.0)));

    settings::store(scratch.path(), &loaded).expect("store");
    let written: Value =
        serde_json::from_slice(&fs::read(scratch.file()).expect("read the file")).expect("JSON");
    assert!(written["indicators"]
        .as_array()
        .expect("indicators is an array")
        .iter()
        .all(|item| item["id"] != "bat"));
}

#[test]
fn thresholds_follow_the_module_on_load() {
    let scratch = Scratch::new("module-thresholds");
    let mut value = default_value();
    set_thresholds(&mut value, "cpu", json!(null), json!(90));
    set_thresholds(&mut value, "net.down", json!(50), json!(null));
    let loaded = load_value(&scratch, &value);

    assert_eq!(thresholds(&loaded, "cpu"), (Some(70.0), Some(90.0)));
    assert_eq!(thresholds(&loaded, "net.down"), (None, None));
}

#[test]
fn styles_outside_the_allowed_set_take_the_default_on_load() {
    let scratch = Scratch::new("styles-load");
    let mut value = default_value();
    indicator_mut(&mut value, "cpu")["style_windows"] = json!("rainbow");
    indicator_mut(&mut value, "cpu")["style_macos"] = json!("read_write");
    indicator_mut(&mut value, "disk:0")["style_windows"] = json!("rainbow");
    let loaded = load_value(&scratch, &value);

    assert_eq!(find(&loaded, "cpu").style_windows, "number");
    assert_eq!(find(&loaded, "cpu").style_macos, "chart");
    assert_eq!(find(&loaded, "disk:0").style_windows, "bar");
}

#[test]
fn a_stored_bars_on_the_memory_or_the_disk_takes_the_default_on_load() {
    // The memory and the disk no longer list `bars`. A file written before that still loads, and each
    // takes the default of its module: the chart for the memory, `read_write` for the disk.
    let scratch = Scratch::new("bars-load");
    let mut value = default_value();
    indicator_mut(&mut value, "mem")["style_macos"] = json!("bars");
    indicator_mut(&mut value, "disk:0")["style_macos"] = json!("bars");
    let loaded = load_value(&scratch, &value);

    assert_eq!(find(&loaded, "mem").style_macos, "chart");
    assert_eq!(find(&loaded, "disk:0").style_macos, "read_write");
}

#[test]
fn unknown_and_duplicate_indicators_are_dropped_on_load() {
    let scratch = Scratch::new("indicator-drop");
    let mut value = default_value();
    let items = value["indicators"]
        .as_array_mut()
        .expect("indicators is an array");
    let cpu_copy = items[CPU].clone();
    items.push(json!({"id": "sensors", "visible": true}));
    items.push(cpu_copy);
    let loaded = load_value(&scratch, &value);

    let ids: Vec<&str> = loaded
        .indicators
        .iter()
        .map(|item| item.id.as_str())
        .collect();
    assert_eq!(ids, default_indicator_ids());
}

#[test]
fn disks_are_clamped_on_load() {
    let scratch = Scratch::new("disks-load");
    let mut value = default_value();
    value["disks"] = json!([
        {"slot": 0, "id": "", "label": ""},
        {"slot": 9, "id": "x", "label": "A"},
        {"slot": 300, "id": "y", "label": "B"},
        {"slot": 0, "id": "z", "label": "C"},
        {"slot": 2, "id": "vol2", "label": "ABCDEF"},
    ]);
    let loaded = load_value(&scratch, &value);

    let disks: Vec<(u8, &str, &str)> = loaded
        .disks
        .iter()
        .map(|disk| (disk.slot, disk.id.as_str(), disk.label.as_str()))
        .collect();
    assert_eq!(disks, vec![(0, "", "SSD"), (2, "vol2", "ABCD")]);
}

#[test]
fn disk_indicators_without_a_disk_are_dropped_on_load() {
    let scratch = Scratch::new("disk-indicator-drop");
    let mut value = default_value();
    value["disks"] = json!([]);
    let loaded = load_value(&scratch, &value);

    assert!(loaded.disks.is_empty());
    assert!(loaded.indicators.iter().all(|item| item.id != "disk:0"));
    assert_eq!(loaded.indicators.len(), default_indicator_ids().len() - 1);
}

#[test]
fn schema_and_latency_are_clamped_on_load() {
    let scratch = Scratch::new("misc-load");
    let mut value = default_value();
    value["schema"] = json!(2);
    value["latency"] = json!({"enabled": true, "target": "bad host"});
    let loaded = load_value(&scratch, &value);

    assert_eq!(loaded.schema, 1);
    assert_eq!(loaded.latency.target, "gateway");
}

#[test]
fn latency_target_is_cut_to_253_characters_on_load() {
    let scratch = Scratch::new("target-length");
    let mut value = default_value();
    value["latency"]["target"] = json!("a".repeat(300));
    let loaded = load_value(&scratch, &value);
    assert_eq!(loaded.latency.target.chars().count(), 253);
}

// Validation on update

#[test]
fn interval_out_of_range_is_rejected_not_clamped() {
    let defaults = Settings::default();
    assert_eq!(
        rejected(&defaults, &json!({"update_interval_s": 99})),
        error("update_interval_s", "out_of_range", Some(1.0), Some(10.0))
    );
    assert_eq!(
        accepted(&defaults, &json!({"update_interval_s": 10})).update_interval_s,
        10
    );
}

#[test]
fn a_null_or_text_history_interval_on_load_reads_as_ten_and_keeps_the_other_settings() {
    let scratch = Scratch::new("history-interval-lenient");
    for stored in [
        json!(null),
        json!("10"),
        json!("ten"),
        json!(true),
        json!([5]),
    ] {
        let mut value = default_value();
        value["history_interval_s"] = stored.clone();
        value["update_interval_s"] = json!(7);
        let loaded = load_value(&scratch, &value);
        assert_eq!(loaded.history_interval_s, 10, "stored {stored}");
        assert_eq!(
            loaded.update_interval_s, 7,
            "stored {stored}: the file is not damaged as a whole"
        );
    }
}

#[test]
fn a_text_history_interval_is_rejected_on_update() {
    let defaults = Settings::default();
    for patch in [json!("10"), json!(true), json!([5])] {
        assert_eq!(
            rejected(&defaults, &json!({ "history_interval_s": patch })),
            error("history_interval_s", "invalid_value", None, None),
            "patch {patch}"
        );
    }
}

#[test]
fn history_interval_out_of_range_or_fractional_is_rejected_on_update() {
    // The codes of update_interval_s: out_of_range for 0 and 61, invalid_value for a fraction.
    let defaults = Settings::default();
    assert_eq!(
        rejected(&defaults, &json!({"history_interval_s": 0})),
        error("history_interval_s", "out_of_range", Some(1.0), Some(60.0))
    );
    assert_eq!(
        rejected(&defaults, &json!({"history_interval_s": 61})),
        error("history_interval_s", "out_of_range", Some(1.0), Some(60.0))
    );
    assert_eq!(
        rejected(&defaults, &json!({"history_interval_s": 2.5})),
        error("history_interval_s", "invalid_value", None, None)
    );
    // The same codes for the interval of the update check.
    assert_eq!(
        rejected(&defaults, &json!({"update_interval_s": 0})).code,
        "out_of_range"
    );
    assert_eq!(
        rejected(&defaults, &json!({"update_interval_s": 2.5})).code,
        "invalid_value"
    );
}

#[test]
fn a_null_history_interval_resets_to_ten() {
    let defaults = Settings::default();
    let changed = accepted(&defaults, &json!({"history_interval_s": 30}));
    assert_eq!(changed.history_interval_s, 30);

    let reset = accepted(&changed, &json!({"history_interval_s": null}));
    assert_eq!(reset.history_interval_s, 10);
}

#[test]
fn a_valid_history_interval_round_trips_through_the_file() {
    let scratch = Scratch::new("history-interval-round-trip");
    let changed = accepted(&Settings::default(), &json!({"history_interval_s": 30}));

    settings::store(scratch.path(), &changed).expect("store");
    let written: Value =
        serde_json::from_slice(&fs::read(scratch.file()).expect("read the file")).expect("JSON");
    assert_eq!(written["history_interval_s"], json!(30));
    let outcome = settings::load(scratch.path());
    assert!(!outcome.corrupt_backup);
    assert_eq!(outcome.settings, changed);
}

#[test]
fn thresholds_are_range_checked_on_update() {
    let defaults = Settings::default();
    assert_eq!(
        rejected(
            &defaults,
            &indicators_patch_with("cpu", json!(101), json!(101))
        ),
        error("indicators[0].warn", "out_of_range", Some(0.0), Some(100.0))
    );
    assert_eq!(
        rejected(
            &defaults,
            &indicators_patch_with("gtp", json!(121), json!(121))
        ),
        error("indicators[2].warn", "out_of_range", Some(0.0), Some(120.0))
    );
    accepted(
        &defaults,
        &indicators_patch_with("gtp", json!(120), json!(120)),
    );
}

#[test]
fn null_threshold_on_a_thresholded_module_is_rejected() {
    let defaults = Settings::default();
    assert_eq!(
        rejected(
            &defaults,
            &indicators_patch_with("cpu", json!(null), json!(90))
        ),
        error("indicators[0].warn", "invalid_value", None, None)
    );
}

#[test]
fn thresholds_on_a_module_without_them_are_rejected() {
    let defaults = Settings::default();
    assert_eq!(
        rejected(
            &defaults,
            &indicators_patch_with("net.down", json!(50), json!(null))
        ),
        error("indicators[6].warn", "invalid_value", None, None)
    );
}

#[test]
fn crit_must_not_be_below_warn_on_update() {
    let defaults = Settings::default();
    assert_eq!(
        rejected(
            &defaults,
            &indicators_patch_with("cpu", json!(60), json!(50))
        ),
        error("indicators[0].crit", "invalid_value", None, None)
    );
    accepted(
        &defaults,
        &indicators_patch_with("cpu", json!(50), json!(50)),
    );
}

#[test]
fn battery_is_an_unknown_indicator_on_update() {
    // A patch that names the removed `bat` indicator is rejected like any unknown id.
    let defaults = Settings::default();
    let patch = json!({"indicators": [{
        "id": "bat",
        "visible": true,
        "style_windows": "number",
        "style_macos": "ring",
        "warn": 20,
        "crit": 10,
        "alert_color": true,
        "keep_history_hidden": true
    }]});
    assert_eq!(
        rejected(&defaults, &patch),
        error("indicators[0].id", "unknown_indicator", None, None)
    );
}

#[test]
fn unknown_and_duplicate_indicators_are_rejected_on_update() {
    let defaults = Settings::default();

    let mut unknown = default_value();
    unknown["indicators"][CPU]["id"] = json!("sensors");
    assert_eq!(
        rejected(&defaults, &json!({"indicators": unknown["indicators"]})),
        error("indicators[0].id", "unknown_indicator", None, None)
    );

    let mut disk8 = default_value();
    disk8["indicators"][DISK0]["id"] = json!("disk:8");
    assert_eq!(
        rejected(&defaults, &json!({"indicators": disk8["indicators"]})),
        error("indicators[5].id", "unknown_indicator", None, None)
    );

    let mut duplicate = default_value();
    let copy = duplicate["indicators"][CPU].clone();
    duplicate["indicators"]
        .as_array_mut()
        .expect("indicators is an array")
        .push(copy);
    assert_eq!(
        rejected(&defaults, &json!({"indicators": duplicate["indicators"]})),
        error("indicators[9].id", "duplicate", None, None)
    );
}

#[test]
fn styles_must_be_allowed_on_update() {
    let defaults = Settings::default();

    let mut macos = default_value();
    macos["indicators"][CPU]["style_macos"] = json!("read_write");
    assert_eq!(
        rejected(&defaults, &json!({"indicators": macos["indicators"]})),
        error("indicators[0].style_macos", "invalid_value", None, None)
    );

    let mut windows = default_value();
    windows["indicators"][CPU]["style_windows"] = json!("rainbow");
    assert_eq!(
        rejected(&defaults, &json!({"indicators": windows["indicators"]})),
        error("indicators[0].style_windows", "invalid_value", None, None)
    );

    let mut columns = default_value();
    columns["indicators"][CPU]["style_windows"] = json!("columns");
    accepted(&defaults, &json!({"indicators": columns["indicators"]}));
}

#[test]
fn the_ssd_ring_and_the_temperature_chart_and_ring_are_accepted_on_update() {
    let defaults = Settings::default();

    let mut ssd = default_value();
    indicator_mut(&mut ssd, "disk:0")["style_macos"] = json!("ring");
    let updated = accepted(&defaults, &json!({"indicators": ssd["indicators"]}));
    assert_eq!(find(&updated, "disk:0").style_macos, "ring");

    for style in ["chart", "ring"] {
        let mut temperature = default_value();
        indicator_mut(&mut temperature, "tmp")["style_macos"] = json!(style);
        let updated = accepted(&defaults, &json!({"indicators": temperature["indicators"]}));
        assert_eq!(find(&updated, "tmp").style_macos, style);
    }

    let mut memory = default_value();
    memory["indicators"][MEM]["style_macos"] = json!("bars");
    assert_eq!(
        rejected(&defaults, &json!({"indicators": memory["indicators"]})),
        error("indicators[4].style_macos", "invalid_value", None, None)
    );
}

#[test]
fn disk_slots_are_0_to_7_on_update() {
    let defaults = Settings::default();
    assert_eq!(
        rejected(
            &defaults,
            &json!({"disks": [{"slot": 8, "id": "", "label": "SSD"}]})
        ),
        error("disks[0].slot", "out_of_range", Some(0.0), Some(7.0))
    );
    assert_eq!(
        rejected(
            &defaults,
            &json!({"disks": [{"slot": 255, "id": "", "label": "SSD"}]})
        ),
        error("disks[0].slot", "out_of_range", Some(0.0), Some(7.0))
    );
}

#[test]
fn at_most_eight_disks_with_unique_slots_on_update() {
    let defaults = Settings::default();
    let nine: Vec<Value> = (0..9)
        .map(|index| json!({"slot": index % 8, "id": format!("v{index}"), "label": "D"}))
        .collect();
    assert_eq!(
        rejected(&defaults, &json!({ "disks": nine })),
        error("disks", "too_long", None, Some(8.0))
    );
    assert_eq!(
        rejected(
            &defaults,
            &json!({"disks": [{"slot": 0, "id": "", "label": "SSD"}, {"slot": 0, "id": "b", "label": "D"}]})
        ),
        error("disks[1].slot", "duplicate", None, None)
    );
}

#[test]
fn disk_indicator_needs_a_matching_disk_on_update() {
    let defaults = Settings::default();
    assert_eq!(
        rejected(&defaults, &json!({"disks": []})),
        error("indicators[5].id", "unknown_indicator", None, None)
    );
}

#[test]
fn disk_labels_are_1_to_4_characters_on_update() {
    let defaults = Settings::default();
    assert_eq!(
        rejected(
            &defaults,
            &json!({"disks": [{"slot": 0, "id": "", "label": ""}]})
        ),
        error("disks[0].label", "out_of_range", Some(1.0), Some(4.0))
    );
    assert_eq!(
        rejected(
            &defaults,
            &json!({"disks": [{"slot": 0, "id": "", "label": "ABCDE"}]})
        ),
        error("disks[0].label", "too_long", None, Some(4.0))
    );
    accepted(
        &defaults,
        &json!({"disks": [{"slot": 0, "id": "", "label": "D:"}]}),
    );
}

#[test]
fn latency_target_is_checked_on_update() {
    let defaults = Settings::default();
    assert_eq!(
        rejected(&defaults, &json!({"latency": {"target": ""}})),
        error("latency.target", "invalid_value", None, None)
    );
    assert_eq!(
        rejected(&defaults, &json!({"latency": {"target": "bad host"}})),
        error("latency.target", "invalid_value", None, None)
    );
    assert_eq!(
        rejected(&defaults, &json!({"latency": {"target": "a".repeat(254)}})),
        error("latency.target", "too_long", None, Some(253.0))
    );
    accepted(&defaults, &json!({"latency": {"target": "192.168.1.1"}}));
    accepted(&defaults, &json!({"latency": {"target": "2001:db8::1"}}));
}

#[test]
fn enum_and_type_errors_name_the_field() {
    let defaults = Settings::default();
    assert_eq!(
        rejected(&defaults, &json!({"update_interval_s": "fast"})),
        error("update_interval_s", "invalid_value", None, None)
    );
    assert_eq!(
        rejected(&defaults, &json!({"gpu_tray_mode": "per_disk"})),
        error("gpu_tray_mode", "invalid_value", None, None)
    );
    assert_eq!(
        rejected(
            &defaults,
            &json!({"indicators": [{"id": "cpu", "visible": "yes"}]})
        ),
        error("indicators[0]", "invalid_value", None, None)
    );
}

#[test]
fn patch_must_be_one_strict_json_object() {
    let defaults = Settings::default();
    for text in [
        r#"{"update_interval_s":2,"update_interval_s":3}"#,
        "[1]",
        r#"{"crisp_icon":"#,
    ] {
        let err = settings::apply_patch(&defaults, text).expect_err("malformed patch");
        assert_eq!(
            err,
            error("patch", "invalid_json", None, None),
            "patch {text}"
        );
    }

    let huge = format!(r#"{{"x":"{}"}}"#, "a".repeat(300 * 1024));
    let err = settings::apply_patch(&defaults, &huge).expect_err("patch over the limit");
    assert_eq!(err.code, "too_long");
    assert_eq!(err.field, "patch");
}

#[test]
fn patch_merges_objects_and_replaces_arrays() {
    let current = Settings::default();
    let with_latency = accepted(&current, &json!({"latency": {"enabled": true}}));
    assert!(with_latency.latency.enabled);
    assert_eq!(with_latency.latency.target, "gateway");

    // A member patch keeps the sibling members of the object.
    let with_target = accepted(&with_latency, &json!({"latency": {"target": "1.1.1.1"}}));
    assert!(with_target.latency.enabled);
    assert_eq!(with_target.latency.target, "1.1.1.1");

    // A null removes the member, so the default applies.
    let cleared = accepted(&with_target, &json!({"latency": {"target": null}}));
    assert_eq!(cleared.latency.target, "gateway");
    assert!(cleared.latency.enabled);

    let cpu = find(&current, "cpu").clone();
    let cpu_only = accepted(&cleared, &json!({ "indicators": [cpu] }));
    assert_eq!(cpu_only.indicators.len(), 1);
    assert!(cpu_only.latency.enabled);
}

#[test]
fn rejected_patch_leaves_the_file_and_the_settings_unchanged() {
    let scratch = Scratch::new("rejected-patch");
    settings::store(scratch.path(), &Settings::default()).expect("store the defaults");
    let before = fs::read(scratch.file()).expect("read the stored file");

    let loaded = settings::load(scratch.path()).settings;
    let snapshot = loaded.clone();
    let err = settings::apply_patch(&loaded, r#"{"update_interval_s": 99}"#)
        .expect_err("out of range must be rejected");
    assert_eq!(
        err,
        error("update_interval_s", "out_of_range", Some(1.0), Some(10.0))
    );
    assert_eq!(loaded, snapshot);
    assert_eq!(fs::read(scratch.file()).expect("read the file"), before);
}

// Unknown members

#[test]
fn unknown_members_are_ignored_on_read_and_kept_on_write() {
    let scratch = Scratch::new("unknown");
    let mut value = default_value();
    value["future_top"] = json!({"nested": [1, 2]});
    indicator_mut(&mut value, "cpu")["future_flag"] = json!(true);
    value["disks"][0]["future_disk"] = json!("x");
    value["latency"]["future_latency"] = json!(1);
    let loaded = load_value(&scratch, &value);

    assert!(find(&loaded, "cpu").visible);
    assert_eq!(
        loaded.extra.get("future_top"),
        Some(&json!({"nested": [1, 2]}))
    );

    settings::store(scratch.path(), &loaded).expect("store");
    let written: Value =
        serde_json::from_slice(&fs::read(scratch.file()).expect("read the file")).expect("JSON");
    assert_eq!(written["future_top"], json!({"nested": [1, 2]}));
    assert_eq!(written["indicators"][CPU]["future_flag"], json!(true));
    assert_eq!(written["disks"][0]["future_disk"], json!("x"));
    assert_eq!(written["latency"]["future_latency"], json!(1));

    let patched = accepted(&loaded, &json!({"crisp_icon": true}));
    assert_eq!(
        patched.extra.get("future_top"),
        Some(&json!({"nested": [1, 2]}))
    );
}

#[test]
fn older_weather_members_load_as_unknown_and_the_indicator_is_skipped() {
    // A settings.json written before the weather feature was removed still has a top-level
    // `weather` object and a `weather` entry in `indicators`. Both must load without error.
    let scratch = Scratch::new("weather-compat");
    let mut value = default_value();
    let weather = json!({
        "enabled": true,
        "place": {"name": "Lisboa", "country": "PT", "latitude": 38.72, "longitude": -9.14}
    });
    value["weather"] = weather.clone();
    value["indicators"]
        .as_array_mut()
        .expect("indicators is an array")
        .push(json!({
            "id": "weather",
            "visible": true,
            "style_windows": "number",
            "style_macos": "glyph",
            "warn": null,
            "crit": null,
            "alert_color": true,
            "keep_history_hidden": false
        }));
    let loaded = load_value(&scratch, &value);

    // The `weather` indicator is an unknown id now: it is dropped like any other.
    let ids: Vec<&str> = loaded
        .indicators
        .iter()
        .map(|item| item.id.as_str())
        .collect();
    assert_eq!(ids, default_indicator_ids());

    // The top-level object is an unknown member: it is kept, and written back unchanged.
    assert_eq!(loaded.extra.get("weather"), Some(&weather));
    settings::store(scratch.path(), &loaded).expect("store");
    let written: Value =
        serde_json::from_slice(&fs::read(scratch.file()).expect("read the file")).expect("JSON");
    assert_eq!(written["weather"], weather);
    assert!(written["indicators"]
        .as_array()
        .expect("indicators is an array")
        .iter()
        .all(|item| item["id"] != "weather"));
}

// Keep history while hidden (owner decision, 2026-12-06)

/// Removes `keep_history_hidden` from every indicator of a settings JSON value, as a file written
/// before the member existed has it.
fn without_keep_history(value: &mut Value) {
    for item in value["indicators"]
        .as_array_mut()
        .expect("indicators is an array")
    {
        item.as_object_mut()
            .expect("an indicator object")
            .remove("keep_history_hidden");
    }
}

/// The `keep_history_hidden` member of the indicator `id` in a settings JSON value.
fn keep_in(value: &Value, id: &str) -> Value {
    value["indicators"]
        .as_array()
        .expect("indicators is an array")
        .iter()
        .find(|item| item["id"] == id)
        .expect("the indicator is present")["keep_history_hidden"]
        .clone()
}

#[test]
fn a_file_without_the_keep_history_member_loads_as_true() {
    let scratch = Scratch::new("keep-missing");
    let mut value = default_value();
    without_keep_history(&mut value);
    let loaded = load_value(&scratch, &value);

    assert_eq!(loaded.indicators.len(), default_indicator_ids().len());
    for item in &loaded.indicators {
        assert!(item.keep_history_hidden, "history of {}", item.id);
        assert!(!item.extra.contains_key("keep_history_hidden"));
    }

    settings::store(scratch.path(), &loaded).expect("store");
    let written: Value =
        serde_json::from_slice(&fs::read(scratch.file()).expect("read the file")).expect("JSON");
    assert_eq!(keep_in(&written, "cpu"), json!(true));
    assert_eq!(keep_in(&written, "disk:0"), json!(true));
}

#[test]
fn a_new_disk_entry_without_the_member_keeps_history_by_default() {
    // Every disk slot is a catalog indicator: a shell that adds one without the member gets the
    // default, which keeps its history.
    let scratch = Scratch::new("disk-keep");
    let mut value = default_value();
    without_keep_history(&mut value);
    for slot in 1..=7u8 {
        value["disks"]
            .as_array_mut()
            .expect("disks is an array")
            .push(json!({"slot": slot, "id": format!("vol{slot}"), "label": "D"}));
        value["indicators"]
            .as_array_mut()
            .expect("indicators is an array")
            .push(json!({
                "id": format!("disk:{slot}"),
                "visible": false,
                "style_windows": "bar",
                "style_macos": "read_write",
                "warn": 70,
                "crit": 90,
                "alert_color": true
            }));
    }
    let loaded = load_value(&scratch, &value);

    for slot in 1..=7u8 {
        let id = format!("disk:{slot}");
        assert!(find(&loaded, &id).keep_history_hidden, "history of {id}");
        assert!(!find(&loaded, &id).visible);
    }
}

#[test]
fn an_explicit_false_in_a_file_stays_false() {
    let scratch = Scratch::new("keep-false");
    let mut value = default_value();
    indicator_mut(&mut value, "cpu")["keep_history_hidden"] = json!(false);
    indicator_mut(&mut value, "tmp")["keep_history_hidden"] = json!(false);
    let loaded = load_value(&scratch, &value);

    assert!(
        !find(&loaded, "cpu").keep_history_hidden,
        "the user's choice"
    );
    assert!(
        !find(&loaded, "tmp").keep_history_hidden,
        "the user's choice"
    );
    assert!(find(&loaded, "gtp").keep_history_hidden, "the default");
    assert!(find(&loaded, "disk:0").keep_history_hidden, "the default");
}

#[test]
fn keep_history_round_trips_both_true_and_false() {
    let scratch = Scratch::new("keep-round-trip");
    let mut settings = Settings::default();
    for item in &mut settings.indicators {
        item.keep_history_hidden = !matches!(item.id.as_str(), "tmp" | "disk:0");
    }

    settings::store(scratch.path(), &settings).expect("store");
    let outcome = settings::load(scratch.path());
    assert!(!outcome.corrupt_backup);
    assert_eq!(outcome.settings, settings);

    let written: Value =
        serde_json::from_slice(&fs::read(scratch.file()).expect("read the file")).expect("JSON");
    assert_eq!(keep_in(&written, "cpu"), json!(true));
    assert_eq!(keep_in(&written, "tmp"), json!(false));
    assert_eq!(keep_in(&written, "disk:0"), json!(false));
}

#[test]
fn a_patch_without_the_member_keeps_history_and_an_explicit_false_is_kept() {
    let mut value = default_value();
    without_keep_history(&mut value);
    let patched = accepted(
        &Settings::default(),
        &json!({ "indicators": value["indicators"] }),
    );
    assert!(patched
        .indicators
        .iter()
        .all(|item| item.keep_history_hidden));

    indicator_mut(&mut value, "tmp")["keep_history_hidden"] = json!(false);
    let patched = accepted(
        &Settings::default(),
        &json!({ "indicators": value["indicators"] }),
    );
    assert!(!find(&patched, "tmp").keep_history_hidden);
    assert!(find(&patched, "cpu").keep_history_hidden);
}

/// What a load of a corrupt or unreadable file gives: the defaults, but on the tray, because a file
/// was there.
fn defaults_after_a_bad_file() -> Settings {
    Settings {
        display_mode: DisplayMode::Tray,
        ..Settings::default()
    }
}

// Corrupt files

#[test]
fn invalid_json_moves_the_file_to_corrupt_and_loads_defaults() {
    let scratch = Scratch::new("corrupt");
    write_text(&scratch, r#"{"schema":1,"#);

    let outcome = settings::load(scratch.path());
    assert_eq!(outcome.settings, defaults_after_a_bad_file());
    assert!(outcome.corrupt_backup);
    assert!(
        scratch.file().is_file(),
        "the defaults are written back, so the next load gives the tray"
    );
    assert_eq!(
        fs::read_to_string(scratch.corrupt_file()).expect("the backup exists"),
        r#"{"schema":1,"#
    );
}

#[test]
fn a_corrupt_file_overwrites_an_older_backup() {
    let scratch = Scratch::new("corrupt-overwrite");
    fs::write(scratch.corrupt_file(), "older backup").expect("write the older backup");
    write_text(&scratch, "not json");

    let outcome = settings::load(scratch.path());
    assert!(outcome.corrupt_backup);
    assert_eq!(
        fs::read_to_string(scratch.corrupt_file()).expect("the backup exists"),
        "not json"
    );
}

#[test]
fn wrong_shapes_and_repeated_keys_are_treated_as_corrupt() {
    let scratch = Scratch::new("corrupt-shapes");
    for text in [
        "[1,2]",
        r#"{"schema":1,"schema":1}"#,
        r#"{"update_interval_s":"fast"}"#,
    ] {
        write_text(&scratch, text);
        let outcome = settings::load(scratch.path());
        assert_eq!(outcome.settings, defaults_after_a_bad_file(), "file {text}");
        assert!(outcome.corrupt_backup, "file {text}");
    }
}

#[test]
fn a_moved_aside_file_is_replaced_by_the_defaults_so_the_next_load_gives_the_tray() {
    let scratch = Scratch::new("corrupt-write-back");
    write_text(&scratch, r#"{"schema":1,"#);

    let first = settings::load(scratch.path());
    assert_eq!(first.settings, defaults_after_a_bad_file());
    assert!(first.corrupt_backup);
    assert!(!first.corrupt_not_moved);
    assert!(
        scratch.file().is_file(),
        "the loaded defaults are written to settings.json"
    );

    let second = settings::load(scratch.path());
    assert_eq!(second.settings, defaults_after_a_bad_file());
    assert!(!second.corrupt_backup, "the written file is valid JSON");
    assert!(!second.corrupt_not_moved);
    assert!(!second.unreadable);
    assert_eq!(
        fs::read_to_string(scratch.corrupt_file()).expect("the backup exists"),
        r#"{"schema":1,"#,
        "the backup keeps the damaged bytes"
    );
}

// Network tray unit (`unit` of `net.down` and `net.up`, contracts.md "settings.json").

/// Position of the indicator `id` in the settings list.
fn position_of(settings: &Settings, id: &str) -> usize {
    settings
        .indicators
        .iter()
        .position(|item| item.id == id)
        .expect("the indicator is present")
}

/// A patch of the whole `indicators` list in which the `unit` of `id` is `unit`.
fn unit_patch(current: &Settings, id: &str, unit: Value) -> Value {
    let mut value = serde_json::to_value(current).expect("the settings serialize");
    indicator_mut(&mut value, id)["unit"] = unit;
    json!({ "indicators": value["indicators"] })
}

#[test]
fn net_unit_is_bit_by_default_on_the_network_indicators_only() {
    let defaults = Settings::default();
    for item in &defaults.indicators {
        let expected = matches!(item.id.as_str(), "net.down" | "net.up").then_some("bit");
        assert_eq!(item.unit.as_deref(), expected, "unit of {}", item.id);
    }
    assert_eq!(
        IndicatorSetting::default().unit,
        None,
        "the struct default stays absent"
    );
}

#[test]
fn net_unit_is_bit_by_default_and_automatic_is_never_written() {
    let defaults = Settings::default();
    let scratch = Scratch::new("net-unit-default");
    settings::store(scratch.path(), &defaults).expect("store");
    let text = fs::read_to_string(scratch.file()).expect("read the file");
    assert_eq!(
        text.matches("\"unit\"").count(),
        2,
        "only net.down and net.up have a unit"
    );
    assert!(text.contains("\"unit\": \"bit\""), "{text}");

    // auto is the absent member: the patch removes the unit of net.down, and nothing is written.
    let patched = accepted(&defaults, &unit_patch(&defaults, "net.down", json!("auto")));
    assert_eq!(
        find(&patched, "net.down").unit,
        None,
        "auto is the absent member"
    );
    assert_eq!(find(&patched, "net.up").unit.as_deref(), Some("bit"));
    settings::store(scratch.path(), &patched).expect("store");
    let text = fs::read_to_string(scratch.file()).expect("read the file");
    assert!(
        !text.contains("\"auto\""),
        "automatic is never written: {text}"
    );
}

#[test]
fn net_unit_bit_is_accepted_on_both_network_indicators_and_round_trips() {
    let scratch = Scratch::new("net-unit-bit");
    let defaults = Settings::default();
    let stage = accepted(&defaults, &unit_patch(&defaults, "net.down", json!("kib")));
    let settings = accepted(&stage, &unit_patch(&stage, "net.up", json!("bit")));
    assert_eq!(find(&settings, "net.down").unit.as_deref(), Some("kib"));
    assert_eq!(find(&settings, "net.up").unit.as_deref(), Some("bit"));
    let back = accepted(&settings, &unit_patch(&settings, "net.down", json!("bit")));
    assert_eq!(find(&back, "net.down").unit.as_deref(), Some("bit"));

    settings::store(scratch.path(), &back).expect("store");
    let outcome = settings::load(scratch.path());
    assert!(!outcome.corrupt_backup);
    assert_eq!(outcome.settings, back);
}

#[test]
fn net_unit_auto_is_stored_as_absent_and_does_not_come_back_as_bit() {
    let scratch = Scratch::new("net-unit-auto");
    let defaults = Settings::default();
    let auto = accepted(&defaults, &unit_patch(&defaults, "net.down", json!("auto")));
    settings::store(scratch.path(), &auto).expect("store");
    let text = fs::read_to_string(scratch.file()).expect("read the file");
    assert!(!text.contains("\"auto\""), "{text}");

    let loaded = settings::load(scratch.path()).settings;
    assert_eq!(
        find(&loaded, "net.down").unit,
        None,
        "automatic survives a round trip"
    );
    assert_eq!(find(&loaded, "net.down").net_unit(), NetUnit::Auto);
    assert_eq!(loaded, auto);
}

#[test]
fn net_unit_kib_and_mib_round_trip_on_both_network_indicators() {
    let scratch = Scratch::new("net-unit-round-trip");
    let defaults = Settings::default();
    let stage = accepted(&defaults, &unit_patch(&defaults, "net.down", json!("kib")));
    let settings = accepted(&stage, &unit_patch(&stage, "net.up", json!("mib")));
    assert_eq!(find(&settings, "net.down").unit.as_deref(), Some("kib"));
    assert_eq!(find(&settings, "net.up").unit.as_deref(), Some("mib"));

    settings::store(scratch.path(), &settings).expect("store");
    let text = fs::read_to_string(scratch.file()).expect("read the file");
    assert!(text.contains("\"unit\": \"kib\""), "{text}");
    assert!(text.contains("\"unit\": \"mib\""), "{text}");
    let outcome = settings::load(scratch.path());
    assert!(!outcome.corrupt_backup);
    assert_eq!(outcome.settings, settings);
}

#[test]
fn net_unit_other_than_auto_kib_mib_or_bit_is_invalid_and_names_the_field() {
    let defaults = Settings::default();
    let index = position_of(&defaults, "net.down");
    assert_eq!(
        rejected(&defaults, &unit_patch(&defaults, "net.down", json!("gib"))),
        error(
            &format!("indicators[{index}].unit"),
            "invalid_value",
            None,
            None
        )
    );
    let error = rejected(&defaults, &unit_patch(&defaults, "net.up", json!(3)));
    assert_eq!(error.code, "invalid_value", "a number is not a unit");
    assert!(error.field.starts_with("indicators["), "{}", error.field);
}

#[test]
fn net_unit_on_another_indicator_is_not_supported_even_when_automatic() {
    let defaults = Settings::default();
    for (id, value) in [
        ("cpu", json!("kib")),
        ("cpu", json!("bit")),
        ("disk:0", json!("auto")),
    ] {
        let index = position_of(&defaults, id);
        assert_eq!(
            rejected(&defaults, &unit_patch(&defaults, id, value)),
            error(
                &format!("indicators[{index}].unit"),
                "not_supported",
                None,
                None
            ),
            "unit of {id}"
        );
    }
}

#[test]
fn net_unit_on_load_drops_unknown_and_misplaced_values() {
    let scratch = Scratch::new("net-unit-load");
    let mut value = default_value();
    indicator_mut(&mut value, "net.down")["unit"] = json!("gib");
    indicator_mut(&mut value, "cpu")["unit"] = json!("kib");
    indicator_mut(&mut value, "net.up")["unit"] = json!("mib");
    let loaded = load_value(&scratch, &value);
    assert_eq!(
        find(&loaded, "net.down").unit,
        None,
        "unknown unit is automatic"
    );
    assert_eq!(
        find(&loaded, "cpu").unit,
        None,
        "a misplaced unit is dropped"
    );
    assert_eq!(find(&loaded, "net.up").unit.as_deref(), Some("mib"));
}

#[test]
fn net_unit_bit_on_another_indicator_is_dropped_on_load_and_bit_on_a_network_indicator_stays() {
    let scratch = Scratch::new("net-unit-bit-load");
    let mut value = default_value();
    indicator_mut(&mut value, "cpu")["unit"] = json!("bit");
    indicator_mut(&mut value, "net.down")["unit"] = json!("auto");
    let loaded = load_value(&scratch, &value);
    assert_eq!(
        find(&loaded, "cpu").unit,
        None,
        "a bit unit on cpu is dropped"
    );
    assert_eq!(
        find(&loaded, "net.down").unit,
        None,
        "auto is dropped on load"
    );
    assert_eq!(find(&loaded, "net.up").unit.as_deref(), Some("bit"));
}

#[test]
fn net_unit_a_file_without_the_unit_member_keeps_it_absent_and_automatic() {
    let scratch = Scratch::new("net-unit-missing");
    let mut value = default_value();
    for id in ["net.down", "net.up"] {
        indicator_mut(&mut value, id)
            .as_object_mut()
            .expect("an indicator is an object")
            .remove("unit");
    }
    let loaded = load_value(&scratch, &value);
    assert_eq!(
        find(&loaded, "net.down").unit,
        None,
        "an old file keeps the absent member"
    );
    assert_eq!(find(&loaded, "net.up").unit, None);
    assert_eq!(
        find(&loaded, "net.down").net_unit(),
        NetUnit::Auto,
        "the rate stays automatic"
    );
    assert_eq!(find(&loaded, "net.up").net_unit(), NetUnit::Auto);

    // Nothing else changes: the file equals the defaults without the two units.
    let mut expected = Settings::default();
    for item in &mut expected.indicators {
        if item.id == "net.down" || item.id == "net.up" {
            item.unit = None;
        }
    }
    assert_eq!(loaded, expected);
}

// Unreadable, damaged and oversized files, byte order marks and whole-number fields

/// Options of a settings-role core on `dir`.
fn settings_core_options(dir: &Path) -> CoreOptions {
    CoreOptions {
        data_dir: dir.to_path_buf(),
        role: Role::Settings,
        decimal_sep: ",".to_string(),
        group_sep: ".".to_string(),
        os: Os::Windows,
        taskbar_supported: true,
    }
}

/// The settings a handle holds, read back from its JSON.
fn held(core: &Core) -> Settings {
    serde_json::from_str(&core.settings_json()).expect("the settings JSON reads back")
}

/// Replaces the settings file with a directory, which no read can open as a file.
fn directory_in_place_of_the_file(scratch: &Scratch) {
    fs::remove_file(scratch.file()).expect("remove the file");
    fs::create_dir(scratch.file()).expect("create the directory");
}

#[test]
fn history_interval_is_in_the_settings_json_and_the_core_accepts_it() {
    let scratch = Scratch::new("history-interval-core");
    let mut core = Core::new(settings_core_options(scratch.path()), None).expect("settings core");

    let text: Value =
        serde_json::from_str(&core.settings_json()).expect("the settings JSON reads back");
    assert_eq!(
        text["history_interval_s"],
        json!(10),
        "the default is in the JSON"
    );

    core.settings_update(r#"{"history_interval_s": 30}"#)
        .expect("30 s is accepted");
    assert_eq!(held(&core).history_interval_s, 30);
    assert_eq!(
        settings::load(scratch.path()).settings.history_interval_s,
        30
    );

    let refused = core
        .settings_update(r#"{"history_interval_s": 61}"#)
        .expect_err("61 s is refused");
    match refused {
        CoreError::Validation(found) => {
            assert_eq!(found.field, "history_interval_s");
            assert_eq!(found.code, "out_of_range");
        }
        other => panic!("expected a validation error, got {other:?}"),
    }
    assert_eq!(
        held(&core).history_interval_s,
        30,
        "a refused update changes nothing"
    );

    core.settings_update(r#"{"history_interval_s": null}"#)
        .expect("null resets");
    assert_eq!(held(&core).history_interval_s, 10);
}

#[test]
fn an_unreadable_settings_file_gives_the_defaults_and_is_left_alone() {
    let scratch = Scratch::new("unreadable");
    let stored = Settings {
        update_interval_s: 4,
        ..Default::default()
    };
    settings::store(scratch.path(), &stored).expect("store");
    directory_in_place_of_the_file(&scratch);

    let outcome = settings::load(scratch.path());
    assert_eq!(outcome.settings, defaults_after_a_bad_file());
    assert!(outcome.unreadable);
    assert!(!outcome.corrupt_backup);
    assert!(!outcome.corrupt_not_moved);
    assert!(scratch.file().is_dir(), "the entry is left in place");
}

#[test]
fn a_handle_keeps_its_settings_when_the_file_becomes_unreadable_and_writes_after_a_read() {
    let scratch = Scratch::new("handle-unreadable");
    let stored = Settings {
        update_interval_s: 4,
        ..Default::default()
    };
    settings::store(scratch.path(), &stored).expect("store");
    let mut core = Core::new(settings_core_options(scratch.path()), None).expect("settings core");

    directory_in_place_of_the_file(&scratch);
    core.settings_reload();
    assert_eq!(
        held(&core).update_interval_s,
        4,
        "the settings in use are kept"
    );
    let refused = core
        .settings_update(r#"{"update_interval_s": 2}"#)
        .expect_err("an unreadable file is not written over");
    assert!(matches!(refused, CoreError::Io(_)), "{refused:?}");
    assert!(scratch.file().is_dir(), "the entry is not replaced");
    let diagnostics = String::from_utf8(core.diagnostics_drain()).expect("UTF-8 lines");
    assert!(diagnostics.contains("settings_unreadable"), "{diagnostics}");

    // A read that succeeds again lifts the refusal.
    fs::remove_dir(scratch.file()).expect("remove the directory");
    let back = Settings {
        update_interval_s: 6,
        ..Default::default()
    };
    settings::store(scratch.path(), &back).expect("store");
    core.settings_reload();
    assert_eq!(held(&core).update_interval_s, 6);
    core.settings_update(r#"{"update_interval_s": 2}"#)
        .expect("writes resume");
    assert_eq!(settings::load(scratch.path()).settings.update_interval_s, 2);
}

#[cfg(windows)]
#[test]
fn a_settings_file_held_open_exclusively_is_not_written_over() {
    use std::os::windows::fs::OpenOptionsExt;

    let scratch = Scratch::new("locked");
    let stored = Settings {
        update_interval_s: 4,
        ..Default::default()
    };
    settings::store(scratch.path(), &stored).expect("store");
    let before = fs::read(scratch.file()).expect("read the file");
    // A share mode of zero refuses every other open of the file while the lock is held.
    let lock = fs::OpenOptions::new()
        .read(true)
        .share_mode(0)
        .open(scratch.file())
        .expect("lock the file");

    let mut core = Core::new(settings_core_options(scratch.path()), None).expect("settings core");
    assert_eq!(
        held(&core),
        defaults_after_a_bad_file(),
        "the file cannot be read"
    );
    assert!(core.settings_update(r#"{"update_interval_s": 2}"#).is_err());
    drop(lock);
    assert_eq!(fs::read(scratch.file()).expect("read the file"), before);
}

#[test]
fn a_damaged_settings_file_that_cannot_be_moved_aside_is_reported_and_kept() {
    let scratch = Scratch::new("corrupt-not-moved");
    write_text(&scratch, "not json");
    // A directory at the backup name makes the rename fail, as a locked backup would.
    fs::create_dir(scratch.corrupt_file()).expect("create the directory");

    let outcome = settings::load(scratch.path());
    assert!(!outcome.corrupt_backup);
    assert!(outcome.corrupt_not_moved);
    assert!(!outcome.unreadable);

    let mut core = Core::new(settings_core_options(scratch.path()), None).expect("settings core");
    assert_eq!(held(&core), defaults_after_a_bad_file());
    assert_eq!(
        fs::read_to_string(scratch.file()).expect("the file stays"),
        "not json"
    );
    let diagnostics = String::from_utf8(core.diagnostics_drain()).expect("UTF-8 lines");
    assert!(
        diagnostics.contains("settings_corrupt_not_moved"),
        "{diagnostics}"
    );
}

#[test]
fn a_byte_order_mark_does_not_make_a_settings_file_corrupt() {
    let scratch = Scratch::new("bom-file");
    let text = format!("\u{feff}{}", json!({"update_interval_s": 3}));
    fs::write(scratch.file(), text).expect("write the settings file");

    let outcome = settings::load(scratch.path());
    assert_eq!(outcome.settings.update_interval_s, 3);
    assert!(!outcome.corrupt_backup);
    assert!(!outcome.corrupt_not_moved);
    assert!(!outcome.unreadable);
    assert!(!scratch.corrupt_file().exists());
}

#[test]
fn a_byte_order_mark_does_not_make_a_patch_invalid() {
    let patched = settings::apply_patch(&Settings::default(), "\u{feff}{\"update_interval_s\": 3}")
        .expect("the patch is valid");
    assert_eq!(patched.update_interval_s, 3);
}

#[test]
fn fractions_are_rejected_on_update_for_the_interval_and_the_disk_slot() {
    let defaults = Settings::default();
    assert_eq!(
        rejected(&defaults, &json!({"update_interval_s": 2.9})),
        error("update_interval_s", "invalid_value", None, None)
    );
    assert_eq!(
        rejected(
            &defaults,
            &json!({"disks": [{"slot": 7.5, "id": "", "label": "SSD"}]})
        ),
        error("disks[0].slot", "invalid_value", None, None)
    );
    // A whole number written with a fraction part is whole.
    assert_eq!(
        accepted(&defaults, &json!({"update_interval_s": 2.0})).update_interval_s,
        2
    );
}

#[test]
fn a_patch_that_would_push_the_file_over_the_limit_is_rejected_and_the_file_is_unchanged() {
    let scratch = Scratch::new("size-cap");
    settings::store(scratch.path(), &Settings::default()).expect("store the defaults");
    let loaded = settings::load(scratch.path()).settings;
    // Unknown members are kept, so each patch can add to the file: the first 200 KiB fit.
    let first = accepted(&loaded, &json!({"future_a": "a".repeat(200 * 1024)}));
    settings::store(scratch.path(), &first).expect("the first growth fits");
    let before = fs::read(scratch.file()).expect("read the file");

    let refused = rejected(&first, &json!({"future_b": "b".repeat(200 * 1024)}));
    assert_eq!(
        refused,
        error("settings", "too_long", None, Some(262_144.0))
    );
    assert_eq!(fs::read(scratch.file()).expect("read the file"), before);
    assert_eq!(settings::load(scratch.path()).settings, first);
}

#[test]
fn disk_ids_are_at_most_128_characters_on_update() {
    let defaults = Settings::default();
    assert_eq!(
        rejected(
            &defaults,
            &json!({"disks": [{"slot": 0, "id": "a".repeat(129), "label": "SSD"}]})
        ),
        error("disks[0].id", "too_long", None, Some(128.0))
    );
    accepted(
        &defaults,
        &json!({"disks": [{"slot": 0, "id": "a".repeat(128), "label": "SSD"}]}),
    );
}

#[test]
fn disk_ids_with_a_control_character_are_invalid_on_update() {
    let defaults = Settings::default();
    assert_eq!(
        rejected(
            &defaults,
            &json!({"disks": [{"slot": 0, "id": "a\u{1}b", "label": "SSD"}]})
        ),
        error("disks[0].id", "invalid_value", None, None)
    );
}

#[test]
fn a_disk_id_with_a_comma_is_valid_on_update() {
    // The history series key of a fallback id (`mount:<path>`) is sanitized, so a comma is allowed.
    let defaults = Settings::default();
    accepted(
        &defaults,
        &json!({"disks": [{"slot": 0, "id": "mount:/Volumes/Backup, 2024", "label": "SSD"}]}),
    );
}

#[test]
fn a_disk_id_longer_than_the_limit_is_cut_on_load() {
    let scratch = Scratch::new("disk-id-load");
    let mut value = default_value();
    value["disks"][0]["id"] = json!("a".repeat(300));
    let loaded = load_value(&scratch, &value);
    assert_eq!(loaded.disks[0].id.chars().count(), 128);
}

#[test]
fn a_disk_id_with_a_control_character_does_not_fail_the_load() {
    // load_value fails the test when the file is moved aside, so the load succeeds. The disk with
    // the refused id is dropped, and its disk indicator goes with it; the other disk and the other
    // members stay.
    let scratch = Scratch::new("disk-id-chars-load");
    let mut value = default_value();
    value["update_interval_s"] = json!(4);
    value["disks"] = json!([
        {"slot": 0, "id": "a\u{1}b", "label": "SSD"},
        {"slot": 2, "id": "vol2", "label": "D"},
    ]);
    let loaded = load_value(&scratch, &value);

    assert_eq!(loaded.update_interval_s, 4);
    let disks: Vec<(u8, &str)> = loaded
        .disks
        .iter()
        .map(|disk| (disk.slot, disk.id.as_str()))
        .collect();
    assert_eq!(disks, vec![(2, "vol2")]);
    assert!(loaded.indicators.iter().all(|item| item.id != "disk:0"));
}

#[test]
fn a_disk_id_with_a_comma_is_kept_on_load() {
    // A comma is allowed in a disk id, so the disk with the comma id is kept on load.
    let scratch = Scratch::new("disk-id-comma-load");
    let mut value = default_value();
    value["disks"] = json!([{"slot": 0, "id": "mount:/Volumes/Backup, 2024", "label": "SSD"}]);
    let loaded = load_value(&scratch, &value);

    let disks: Vec<(u8, &str)> = loaded
        .disks
        .iter()
        .map(|disk| (disk.slot, disk.id.as_str()))
        .collect();
    assert_eq!(disks, vec![(0, "mount:/Volumes/Backup, 2024")]);
}

#[test]
fn a_reload_of_a_damaged_file_moves_it_aside_takes_the_defaults_and_writes_resume() {
    let scratch = Scratch::new("reload-corrupt");
    let stored = Settings {
        update_interval_s: 4,
        ..Default::default()
    };
    settings::store(scratch.path(), &stored).expect("store");
    let mut core = Core::new(settings_core_options(scratch.path()), None).expect("settings core");
    assert_eq!(held(&core).update_interval_s, 4);

    write_text(&scratch, "{ not json");
    core.settings_reload();

    assert_eq!(
        held(&core),
        defaults_after_a_bad_file(),
        "the defaults are in use"
    );
    assert!(
        scratch.corrupt_file().exists(),
        "the damaged file is moved aside"
    );
    assert!(
        scratch.file().is_file(),
        "the defaults are written back to the settings file"
    );
    let diagnostics = String::from_utf8(core.diagnostics_drain()).expect("UTF-8 lines");
    assert!(diagnostics.contains("settings_corrupt"), "{diagnostics}");

    core.settings_update(r#"{"update_interval_s": 2}"#)
        .expect("writes resume after the damaged file was moved aside");
    assert_eq!(settings::load(scratch.path()).settings.update_interval_s, 2);
}

#[test]
fn a_reload_after_the_file_is_deleted_takes_the_defaults_and_creates_nothing() {
    let scratch = Scratch::new("reload-missing");
    let stored = Settings {
        update_interval_s: 4,
        ..Default::default()
    };
    settings::store(scratch.path(), &stored).expect("store");
    let mut core = Core::new(settings_core_options(scratch.path()), None).expect("settings core");
    fs::remove_file(scratch.file()).expect("remove the file");

    core.settings_reload();

    assert_eq!(
        held(&core),
        Settings::default(),
        "a missing file is a first run: the defaults"
    );
    assert!(!scratch.file().exists(), "a reload creates no file");
    let diagnostics = String::from_utf8(core.diagnostics_drain()).expect("UTF-8 lines");
    assert!(
        !diagnostics.contains("settings_"),
        "a missing file is not reported: {diagnostics}"
    );
}

/// The two indicators with a temperature scale: the temperature and the GPU temperature.
const SCALE_IDS: [&str; 2] = ["tmp", "gtp"];

/// Sets the temperature scale members of the entry `id` in a settings JSON value. A `null` bound leaves
/// the member absent, which is the default.
fn set_scale(value: &mut Value, id: &str, min: Value, max: Value) {
    let item = indicator_mut(value, id);
    for (member, bound) in [("scale_min_c", min), ("scale_max_c", max)] {
        if bound.is_null() {
            item.as_object_mut()
                .expect("an indicator is an object")
                .remove(member);
        } else {
            item[member] = bound;
        }
    }
}

/// The position of the indicator `id` in the `indicators` array of a settings JSON value.
fn json_index_of(value: &Value, id: &str) -> usize {
    value["indicators"]
        .as_array()
        .expect("indicators is an array")
        .iter()
        .position(|item| item["id"] == id)
        .expect("the indicator is present")
}

#[test]
fn the_temperature_scale_is_absent_in_the_defaults_and_reads_as_0_to_95() {
    let scratch = Scratch::new("scale-defaults");
    assert!(
        !default_value().to_string().contains("scale_"),
        "the defaults keep the scale members absent"
    );
    let loaded = load_value(&scratch, &default_value());
    for id in SCALE_IDS {
        let item = find(&loaded, id);
        assert_eq!((item.scale_min_c, item.scale_max_c), (None, None), "{id}");
        assert_eq!(item.scale_c(), (0, 95), "{id}");
    }
}

#[test]
fn a_valid_temperature_scale_loads_as_stored() {
    let scratch = Scratch::new("scale-valid");
    for id in SCALE_IDS {
        let mut value = default_value();
        set_scale(&mut value, id, json!(20), json!(80));
        let loaded = load_value(&scratch, &value);
        assert_eq!(find(&loaded, id).scale_c(), (20, 80), "{id}");
    }
}

#[test]
fn a_scale_bound_out_of_its_range_falls_back_to_its_default_on_load() {
    let scratch = Scratch::new("scale-range-load");
    for id in SCALE_IDS {
        let mut value = default_value();
        set_scale(&mut value, id, json!(-30), json!(200));
        let loaded = load_value(&scratch, &value);
        assert_eq!(find(&loaded, id).scale_c(), (0, 95), "{id}");

        // The bound that is in range stays; only the one out of range takes its default.
        let mut value = default_value();
        set_scale(&mut value, id, json!(10), json!(200));
        let loaded = load_value(&scratch, &value);
        let item = find(&loaded, id);
        assert_eq!(
            (item.scale_min_c, item.scale_max_c),
            (Some(10), None),
            "{id}"
        );
        // The minimum stays and the maximum falls back to the default, so the scale loads as 10 to 95.
        assert_eq!(item.scale_c(), (10, 95), "{id}");
    }
}

#[test]
fn a_scale_narrower_than_20_degrees_falls_back_to_the_defaults_on_load() {
    let scratch = Scratch::new("scale-span-load");
    for id in SCALE_IDS {
        let mut value = default_value();
        set_scale(&mut value, id, json!(90), json!(100));
        let loaded = load_value(&scratch, &value);
        let item = find(&loaded, id);
        assert_eq!((item.scale_min_c, item.scale_max_c), (None, None), "{id}");

        let mut value = default_value();
        set_scale(&mut value, id, json!(20), json!(39));
        let loaded = load_value(&scratch, &value);
        assert_eq!(find(&loaded, id).scale_c(), (0, 95), "{id}");

        // Exactly 20 degrees is allowed.
        let mut value = default_value();
        set_scale(&mut value, id, json!(20), json!(40));
        let loaded = load_value(&scratch, &value);
        assert_eq!(find(&loaded, id).scale_c(), (20, 40), "{id}");
    }
}

#[test]
fn a_scale_bound_that_is_not_a_whole_number_loads_as_the_default() {
    let scratch = Scratch::new("scale-shape-load");
    for id in SCALE_IDS {
        let mut value = default_value();
        set_scale(&mut value, id, json!(12.5), json!("80"));
        let loaded = load_value(&scratch, &value);
        assert_eq!(find(&loaded, id).scale_c(), (0, 95), "{id}");
    }
}

#[test]
fn the_temperature_scale_is_dropped_on_any_other_indicator_on_load() {
    let scratch = Scratch::new("scale-other-load");
    let mut value = default_value();
    indicator_mut(&mut value, "cpu")["scale_min_c"] = json!(10);
    indicator_mut(&mut value, "mem")["scale_max_c"] = json!(90);
    let loaded = load_value(&scratch, &value);
    assert_eq!(find(&loaded, "cpu").scale_min_c, None);
    assert_eq!(find(&loaded, "mem").scale_max_c, None);
    assert_eq!(find(&loaded, "mem").scale_c(), (0, 95));
}

#[test]
fn a_stored_temperature_maximum_of_100_stays_100_on_load() {
    // 100 was the default before 95 became the default; a stored 100 is an explicit choice and stays.
    let scratch = Scratch::new("scale-max-100-load");
    for id in SCALE_IDS {
        let mut value = default_value();
        set_scale(&mut value, id, json!(0), json!(100));
        let loaded = load_value(&scratch, &value);
        assert_eq!(find(&loaded, id).scale_c(), (0, 100), "{id}");
    }
}

#[test]
fn an_absent_temperature_maximum_is_95_on_update() {
    let defaults = Settings::default();
    for id in SCALE_IDS {
        let mut value = default_value();
        set_scale(&mut value, id, json!(40), Value::Null);
        let updated = accepted(&defaults, &json!({"indicators": value["indicators"]}));
        assert_eq!(find(&updated, id).scale_max_c, None, "{id}");
        assert_eq!(find(&updated, id).scale_c(), (40, 95), "{id}");
    }
}

#[test]
fn a_temperature_scale_bound_is_range_checked_on_update() {
    let defaults = Settings::default();
    for id in SCALE_IDS {
        let index = json_index_of(&default_value(), id);

        let mut low = default_value();
        set_scale(&mut low, id, json!(-21), Value::Null);
        assert_eq!(
            rejected(&defaults, &json!({"indicators": low["indicators"]})),
            error(
                &format!("indicators[{index}].scale_min_c"),
                "out_of_range",
                Some(-20.0),
                Some(100.0)
            ),
            "{id}"
        );

        let mut high = default_value();
        set_scale(&mut high, id, Value::Null, json!(151));
        assert_eq!(
            rejected(&defaults, &json!({"indicators": high["indicators"]})),
            error(
                &format!("indicators[{index}].scale_max_c"),
                "out_of_range",
                Some(20.0),
                Some(150.0)
            ),
            "{id}"
        );

        let mut short = default_value();
        set_scale(&mut short, id, Value::Null, json!(19));
        assert_eq!(
            rejected(&defaults, &json!({"indicators": short["indicators"]})),
            error(
                &format!("indicators[{index}].scale_max_c"),
                "out_of_range",
                Some(20.0),
                Some(150.0)
            ),
            "{id}"
        );
    }
}

#[test]
fn a_temperature_scale_needs_at_least_20_degrees_on_update() {
    let defaults = Settings::default();
    for id in SCALE_IDS {
        let index = json_index_of(&default_value(), id);

        let mut narrow = default_value();
        set_scale(&mut narrow, id, json!(90), json!(100));
        assert_eq!(
            rejected(&defaults, &json!({"indicators": narrow["indicators"]})),
            error(
                &format!("indicators[{index}].scale_max_c"),
                "invalid_value",
                None,
                None
            ),
            "{id}"
        );

        let mut edge = default_value();
        set_scale(&mut edge, id, json!(100), json!(120));
        let updated = accepted(&defaults, &json!({"indicators": edge["indicators"]}));
        assert_eq!(find(&updated, id).scale_c(), (100, 120), "{id}");
    }
}

#[test]
fn a_scale_minimum_alone_is_checked_against_the_default_maximum() {
    // With no maximum the scale ends at the default, 95 degrees: a minimum of 80 leaves 15 degrees, and 75 leaves 20.
    let defaults = Settings::default();
    for id in SCALE_IDS {
        let index = json_index_of(&default_value(), id);

        let mut high = default_value();
        set_scale(&mut high, id, json!(80), Value::Null);
        assert_eq!(
            rejected(&defaults, &json!({"indicators": high["indicators"]})),
            error(
                &format!("indicators[{index}].scale_max_c"),
                "invalid_value",
                None,
                None
            ),
            "{id}"
        );

        let mut edge = default_value();
        set_scale(&mut edge, id, json!(75), Value::Null);
        let updated = accepted(&defaults, &json!({"indicators": edge["indicators"]}));
        assert_eq!(find(&updated, id).scale_c(), (75, 95), "{id}");
    }
}

#[test]
fn a_valid_temperature_scale_is_accepted_on_update_at_its_limits() {
    for id in SCALE_IDS {
        for (min, max) in [(-20, 20), (0, 100), (20, 150), (100, 120)] {
            let mut value = default_value();
            set_scale(&mut value, id, json!(min), json!(max));
            let updated = accepted(
                &Settings::default(),
                &json!({"indicators": value["indicators"]}),
            );
            assert_eq!(
                find(&updated, id).scale_c(),
                (min, max),
                "{id} {min} to {max}"
            );
        }
    }
}

#[test]
fn a_temperature_scale_on_another_indicator_is_refused_on_update() {
    let defaults = Settings::default();
    for id in ["cpu", "mem"] {
        let index = json_index_of(&default_value(), id);
        let mut value = default_value();
        indicator_mut(&mut value, id)["scale_min_c"] = json!(10);
        assert_eq!(
            rejected(&defaults, &json!({"indicators": value["indicators"]})),
            error(
                &format!("indicators[{index}].scale_min_c"),
                "not_supported",
                None,
                None
            ),
            "{id}"
        );
    }
}

#[test]
fn a_temperature_scale_bound_that_is_not_a_whole_number_is_refused_on_update() {
    let defaults = Settings::default();
    for id in SCALE_IDS {
        let index = json_index_of(&default_value(), id);

        let mut fraction = default_value();
        set_scale(&mut fraction, id, json!(12.5), Value::Null);
        assert_eq!(
            rejected(&defaults, &json!({"indicators": fraction["indicators"]})),
            error(
                &format!("indicators[{index}].scale_min_c"),
                "invalid_value",
                None,
                None
            ),
            "{id}"
        );

        let mut text = default_value();
        set_scale(&mut text, id, Value::Null, json!("80"));
        assert_eq!(
            rejected(&defaults, &json!({"indicators": text["indicators"]})),
            error(
                &format!("indicators[{index}].scale_max_c"),
                "invalid_value",
                None,
                None
            ),
            "{id}"
        );
    }
}

#[test]
fn a_null_temperature_scale_bound_takes_the_default_on_update() {
    let defaults = Settings::default();
    for id in SCALE_IDS {
        let mut set = default_value();
        set_scale(&mut set, id, json!(20), json!(80));
        let stored = accepted(&defaults, &json!({"indicators": set["indicators"]}));
        assert_eq!(find(&stored, id).scale_c(), (20, 80), "{id}");

        // The minimum goes back to its default with an explicit null; the maximum stays at 80.
        let mut reset = default_value();
        indicator_mut(&mut reset, id)["scale_min_c"] = Value::Null;
        indicator_mut(&mut reset, id)["scale_max_c"] = json!(80);
        let updated = accepted(&stored, &json!({"indicators": reset["indicators"]}));
        assert_eq!(find(&updated, id).scale_c(), (0, 80), "{id}");
    }
}

// The process rows of the detail panels

#[test]
fn process_rows_is_a_global_member_with_a_per_system_default() {
    // 4 on Windows and 10 on macOS, the value the compile target picks.
    let expected = if cfg!(target_os = "macos") { 10 } else { 4 };
    let defaults = Settings::default();
    assert_eq!(defaults.process_rows, expected);
    assert_eq!(settings::DEFAULT_PROCESS_ROWS, expected);
    let stored: Value = serde_json::to_value(&defaults).expect("settings as JSON");
    assert_eq!(
        stored["process_rows"],
        json!(expected),
        "a top-level member"
    );
}

#[test]
fn process_rows_on_load_keeps_one_to_fifty_and_falls_back_to_the_default() {
    let default_rows = settings::DEFAULT_PROCESS_ROWS;
    let scratch = Scratch::new("process-rows-load");
    let cases = [
        (json!(1), 1),
        (json!(25), 25),
        (json!(50), 50),
        (json!(0), default_rows),
        (json!(51), default_rows),
        (json!(-4), default_rows),
        (json!(5_000_000_000u64), default_rows),
        (json!(2.5), default_rows),
        (json!("twenty"), default_rows),
        (json!(true), default_rows),
        (json!(null), default_rows),
    ];
    for (stored, expected) in cases {
        let mut value = default_value();
        value["process_rows"] = stored.clone();
        let loaded = load_value(&scratch, &value);
        assert_eq!(loaded.process_rows, expected, "stored {stored}");
    }
    let mut value = default_value();
    value
        .as_object_mut()
        .expect("an object")
        .remove("process_rows");
    assert_eq!(
        load_value(&scratch, &value).process_rows,
        default_rows,
        "a missing member"
    );
}

#[test]
fn process_rows_on_update_accepts_one_to_fifty_and_rejects_the_rest() {
    let defaults = Settings::default();
    assert_eq!(
        accepted(&defaults, &json!({"process_rows": 25})).process_rows,
        25
    );
    assert_eq!(
        accepted(&defaults, &json!({"process_rows": 50})).process_rows,
        50
    );
    assert_eq!(
        rejected(&defaults, &json!({"process_rows": 0})),
        error("process_rows", "out_of_range", Some(1.0), Some(50.0))
    );
    assert_eq!(
        rejected(&defaults, &json!({"process_rows": 51})),
        error("process_rows", "out_of_range", Some(1.0), Some(50.0))
    );
    assert_eq!(
        rejected(&defaults, &json!({"process_rows": 2.5})),
        error("process_rows", "invalid_value", None, None)
    );
    assert_eq!(
        rejected(&defaults, &json!({"process_rows": "ten"})),
        error("process_rows", "invalid_value", None, None)
    );
}

#[test]
fn process_rows_reset_to_null_takes_the_default() {
    let defaults = Settings::default();
    let raised = accepted(&defaults, &json!({"process_rows": 25}));
    assert_eq!(
        accepted(&raised, &json!({"process_rows": null})).process_rows,
        settings::DEFAULT_PROCESS_ROWS
    );
}

// Display mode (`display_mode`: the tray or the taskbar)

#[test]
fn display_mode_defaults_to_the_taskbar() {
    assert_eq!(Settings::default().display_mode, DisplayMode::Taskbar);
}

#[test]
fn display_mode_taskbar_is_accepted_on_update() {
    let defaults = Settings::default();
    assert_eq!(
        accepted(&defaults, &json!({"display_mode": "taskbar"})).display_mode,
        DisplayMode::Taskbar
    );
}

#[test]
fn display_mode_other_than_tray_or_taskbar_is_invalid_on_update() {
    let defaults = Settings::default();
    assert_eq!(
        rejected(&defaults, &json!({"display_mode": "bogus"})),
        error("display_mode", "invalid_value", None, None)
    );
}

#[test]
fn an_unknown_display_mode_in_a_file_loads_as_the_tray() {
    // An unknown value is not corrupt: load_value fails the test if the file is moved aside.
    let scratch = Scratch::new("display-mode-unknown");
    let mut value = default_value();
    value["display_mode"] = json!("bogus");
    value["update_interval_s"] = json!(4);
    let loaded = load_value(&scratch, &value);
    assert_eq!(loaded.display_mode, DisplayMode::Tray);
    assert_eq!(loaded.update_interval_s, 4);
}

#[test]
fn a_missing_display_mode_in_a_file_loads_as_the_tray() {
    // A file without the member belongs to an installation that already shows the tray icons.
    let scratch = Scratch::new("display-mode-missing");
    let mut value = default_value();
    value
        .as_object_mut()
        .expect("the settings are an object")
        .remove("display_mode");
    assert_eq!(load_value(&scratch, &value).display_mode, DisplayMode::Tray);
}

#[test]
fn a_taskbar_in_a_file_loads_as_the_taskbar() {
    // A readable file with the taskbar keeps the other members: load_value fails the test if the
    // file is moved aside.
    let scratch = Scratch::new("display-mode-taskbar");
    let mut value = default_value();
    value["display_mode"] = json!("taskbar");
    value["update_interval_s"] = json!(4);
    let loaded = load_value(&scratch, &value);
    assert_eq!(loaded.display_mode, DisplayMode::Taskbar);
    assert_eq!(loaded.update_interval_s, 4);
}

#[test]
fn a_taskbar_patch_raises_the_layout_revision_of_a_resident_handle() {
    // A resident handle rebuilds the layout on each accepted patch, so the revision goes up.
    let dir = TempDir::new("display-mode-revision");
    let fake = SharedFake::new();
    let mut core = Core::new(resident_options(dir.path()), fake.handle()).expect("resident core");
    core.settings_update(r#"{"display_mode":"tray"}"#)
        .expect("the patch is valid");
    let revision = core.layout_revision();

    core.settings_update(r#"{"display_mode":"taskbar"}"#)
        .expect("the patch is valid");
    assert_eq!(held(&core).display_mode, DisplayMode::Taskbar);
    assert!(core.layout_revision() > revision, "the layout changed");
}

#[test]
fn a_tray_patch_raises_the_layout_revision_of_a_taskbar_handle() {
    // The other direction: a resident handle on the taskbar rebuilds the layout when the mode goes
    // back to the tray.
    let dir = TempDir::new("display-mode-revision-back");
    let fake = SharedFake::new();
    let mut core = Core::new(resident_options(dir.path()), fake.handle()).expect("resident core");
    core.settings_update(r#"{"display_mode":"taskbar"}"#)
        .expect("the patch is valid");
    let revision = core.layout_revision();

    core.settings_update(r#"{"display_mode":"tray"}"#)
        .expect("the patch is valid");
    assert_eq!(held(&core).display_mode, DisplayMode::Tray);
    assert!(core.layout_revision() > revision, "the layout changed");
}

// Position on the taskbar (`taskbar_position`: `"right"` or `"left"`)

/// The `taskbar_position` of `settings`, as the JSON holds it.
fn taskbar_position(settings: &Settings) -> Value {
    serde_json::to_value(settings).expect("the settings serialize")["taskbar_position"].clone()
}

#[test]
fn taskbar_position_defaults_to_the_right() {
    assert_eq!(taskbar_position(&Settings::default()), json!("right"));
}

#[test]
fn a_missing_taskbar_position_in_a_file_loads_as_the_right() {
    let scratch = Scratch::new("position-missing");
    let mut value = default_value();
    value
        .as_object_mut()
        .expect("the settings are an object")
        .remove("taskbar_position");
    assert_eq!(
        taskbar_position(&load_value(&scratch, &value)),
        json!("right")
    );
}

#[test]
fn an_unknown_taskbar_position_in_a_file_loads_as_the_right() {
    // An unknown value is not corrupt: load_value fails the test if the file is moved aside.
    let scratch = Scratch::new("position-unknown");
    let mut value = default_value();
    value["taskbar_position"] = json!("middle");
    value["update_interval_s"] = json!(4);
    let loaded = load_value(&scratch, &value);
    assert_eq!(taskbar_position(&loaded), json!("right"));
    assert_eq!(loaded.update_interval_s, 4);
}

#[test]
fn a_left_taskbar_position_survives_a_store_and_a_load() {
    let scratch = Scratch::new("position-left");
    let stored = accepted(&Settings::default(), &json!({"taskbar_position": "left"}));
    settings::store(scratch.path(), &stored).expect("store");
    assert_eq!(
        taskbar_position(&settings::load(scratch.path()).settings),
        json!("left")
    );
}

#[test]
fn taskbar_position_other_than_right_or_left_is_invalid_on_update() {
    let defaults = Settings::default();
    for value in [json!("middle"), json!(1), json!(true)] {
        assert_eq!(
            rejected(&defaults, &json!({ "taskbar_position": value })),
            error("taskbar_position", "invalid_value", None, None),
            "value {value}"
        );
    }
}
