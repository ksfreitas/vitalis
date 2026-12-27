//! Tests of the reset of one settings section (contracts.md, "Reset a section"): a merge patch that
//! sets the member to `null` gives the default of that member, and leaves every other member alone.

mod common;

use common::TempDir;
use serde_json::{json, Value};
use vitalis_core::settings::{self, DisplayMode, Settings};

/// Applies `patch` to `current`, which must be accepted.
fn apply(current: &Settings, patch: &Value) -> Settings {
    settings::apply_patch(current, &patch.to_string()).expect("the patch must be accepted")
}

/// A settings document that uses every part of the settings window: general options changed, the
/// indicators reordered, hidden, re-thresholded, restyled and with a network unit, a second disk
/// with its indicator, both readings on, and unknown members at the top level, in an indicator and
/// in a disk.
fn customized() -> Settings {
    let mut value = serde_json::to_value(Settings::default()).expect("the defaults serialize");
    value["update_interval_s"] = json!(5);
    value["start_at_login"] = json!(false);
    value["crisp_icon"] = json!(true);
    value["gpu_tray_mode"] = json!("per_gpu");
    value["display_mode"] = json!("tray");
    value["taskbar_position"] = json!("left");
    value["latency"] = json!({"enabled": true, "target": "1.1.1.1"});
    value["fps"] = json!({"enabled": true});
    value["vendor_note"] = json!("keep me");

    let mut indicators: Vec<Value> = value["indicators"].as_array().expect("indicators").clone();
    // Memory first, CPU hidden with its own thresholds, temperature with history off.
    let memory = indicators
        .iter()
        .position(|item| item["id"] == "mem")
        .expect("mem");
    let memory = indicators.remove(memory);
    indicators.insert(0, memory);
    for item in indicators.iter_mut() {
        match item["id"].as_str() {
            Some("cpu") => {
                item["visible"] = json!(false);
                item["warn"] = json!(60);
                item["crit"] = json!(85);
                item["vendor_flag"] = json!(true);
            }
            Some("gpu") => item["style_macos"] = json!("ring"),
            Some("net.down") => item["unit"] = json!("kib"),
            Some("tmp") => {
                item["keep_history_hidden"] = json!(false);
                item["warn"] = json!(81);
                item["crit"] = json!(96);
            }
            Some("disk:0") => item["style_windows"] = json!("columns"),
            _ => {}
        }
    }
    indicators.push(json!({
        "id": "disk:1",
        "visible": true,
        "style_windows": "bar",
        "style_macos": "read_write",
        "warn": 75,
        "crit": 95,
        "alert_color": false,
        "keep_history_hidden": true
    }));
    value["indicators"] = json!(indicators);
    value["disks"] = json!([
        {"slot": 0, "id": "", "label": "SSD"},
        {"slot": 1, "id": "vol-data", "label": "D:", "vendor": 1}
    ]);
    apply(&Settings::default(), &value)
}

/// The settings as a JSON value, for comparing one member.
fn member(settings: &Settings, name: &str) -> Value {
    serde_json::to_value(settings).expect("the settings serialize")[name].clone()
}

/// The indicators of `settings` other than the disk with `slot`.
fn without_disk(settings: &Settings, slot: u8) -> Vec<settings::IndicatorSetting> {
    let id = format!("disk:{slot}");
    settings
        .indicators
        .iter()
        .filter(|item| item.id != id)
        .cloned()
        .collect()
}

#[test]
fn the_customized_document_is_valid_and_holds_every_customization() {
    let custom = customized();
    assert_eq!(custom.update_interval_s, 5);
    assert_eq!(custom.indicators[0].id, "mem", "custom order");
    assert!(
        !custom
            .indicators
            .iter()
            .find(|i| i.id == "cpu")
            .unwrap()
            .visible
    );
    assert_eq!(custom.disks.len(), 2);
    assert!(custom.latency.enabled && custom.fps.enabled);
    assert_eq!(custom.extra.get("vendor_note"), Some(&json!("keep me")));
}

#[test]
fn indicators_reset_gives_the_catalog_defaults_and_keeps_the_rest() {
    let custom = customized();
    let after = apply(&custom, &json!({"indicators": null}));

    let defaults = Settings::default();
    assert_eq!(after.indicators, defaults.indicators);
    assert!(after.indicators.iter().all(|item| item.keep_history_hidden));
    assert_eq!(after.update_interval_s, custom.update_interval_s);
    assert_eq!(after.start_at_login, custom.start_at_login);
    assert_eq!(after.crisp_icon, custom.crisp_icon);
    assert_eq!(after.gpu_tray_mode, custom.gpu_tray_mode);
    assert_eq!(after.disks, custom.disks);
    assert_eq!(after.latency, custom.latency);
    assert_eq!(after.fps, custom.fps);
    assert_eq!(after.extra, custom.extra);
}

/// The `unit` member of the indicator `id`.
fn unit_of(settings: &Settings, id: &str) -> Option<String> {
    settings
        .indicators
        .iter()
        .find(|item| item.id == id)
        .expect("the indicator is listed")
        .unit
        .clone()
}

/// `current` with the automatic unit on `net.down`, as a user who chose `auto` has it: the member
/// is stored as absent.
fn with_automatic_net_down(current: &Settings) -> Settings {
    let mut value = serde_json::to_value(current).expect("the settings serialize");
    for item in value["indicators"].as_array_mut().expect("indicators") {
        if item["id"] == "net.down" {
            item["unit"] = json!("auto");
        }
    }
    apply(&Settings::default(), &value)
}

#[test]
fn indicators_reset_gives_bit_again_after_the_user_chose_automatic() {
    let chose_auto = with_automatic_net_down(&Settings::default());
    assert_eq!(
        unit_of(&chose_auto, "net.down"),
        None,
        "automatic is stored as absent"
    );

    let after = apply(&chose_auto, &json!({"indicators": null}));
    assert_eq!(unit_of(&after, "net.down").as_deref(), Some("bit"));
    assert_eq!(unit_of(&after, "net.up").as_deref(), Some("bit"));
    assert_eq!(after.indicators, Settings::default().indicators);
}

#[test]
fn indicators_reset_drops_the_default_disk_entry_when_no_disk_zero_exists() {
    // A document whose only disk is slot 1: the default list has disk:0, which would have no disk.
    let mut value = serde_json::to_value(customized()).expect("serialize");
    value["disks"] = json!([{"slot": 1, "id": "vol-data", "label": "D:"}]);
    let indicators: Vec<Value> = value["indicators"]
        .as_array()
        .expect("indicators")
        .iter()
        .filter(|item| item["id"] != "disk:0")
        .cloned()
        .collect();
    value["indicators"] = json!(indicators);
    let no_zero = apply(&Settings::default(), &value);

    let after = apply(&no_zero, &json!({"indicators": null}));
    let expected: Vec<_> = Settings::default()
        .indicators
        .into_iter()
        .filter(|item| item.id != "disk:0")
        .collect();
    assert_eq!(after.indicators, expected);
    assert_eq!(after.disks, no_zero.disks);
}

#[test]
fn general_reset_with_null_members_restores_only_the_general_keys() {
    let custom = customized();
    let after = apply(
        &custom,
        &json!({
            "update_interval_s": null,
            "start_at_login": null,
            "crisp_icon": null,
            "gpu_tray_mode": null
        }),
    );

    let defaults = Settings::default();
    assert_eq!(after.update_interval_s, defaults.update_interval_s);
    assert_eq!(after.start_at_login, defaults.start_at_login);
    assert_eq!(after.crisp_icon, defaults.crisp_icon);
    assert_eq!(after.gpu_tray_mode, defaults.gpu_tray_mode);
    assert_eq!(after.indicators, custom.indicators);
    assert_eq!(after.disks, custom.disks);
    assert_eq!(after.latency, custom.latency);
    assert_eq!(after.fps, custom.fps);
    assert_eq!(after.extra, custom.extra);
}

#[test]
fn general_reset_of_the_display_mode_restores_the_taskbar_after_the_tray() {
    let custom = customized();
    let tray = apply(&custom, &json!({"display_mode": "tray"}));
    assert_eq!(tray.display_mode, DisplayMode::Tray);

    let after = apply(&tray, &json!({"display_mode": null}));
    assert_eq!(after.display_mode, DisplayMode::Taskbar);
    assert_eq!(after.update_interval_s, custom.update_interval_s);
    assert_eq!(after.indicators, custom.indicators);
    assert_eq!(after.disks, custom.disks);
    assert_eq!(after.latency, custom.latency);
    assert_eq!(after.fps, custom.fps);
    assert_eq!(after.extra, custom.extra);
}

#[test]
fn a_reset_after_loading_a_file_without_the_display_mode_gives_the_taskbar() {
    let scratch = TempDir::new("settings-restore-mode");
    let mut value = serde_json::to_value(Settings::default()).expect("the defaults serialize");
    value
        .as_object_mut()
        .expect("the settings are an object")
        .remove("display_mode");
    std::fs::write(
        scratch.path().join(settings::SETTINGS_FILE),
        value.to_string(),
    )
    .expect("write the file");
    let loaded = settings::load(scratch.path()).settings;
    assert_eq!(loaded.display_mode, DisplayMode::Tray);

    let after = apply(&loaded, &json!({"display_mode": null}));
    assert_eq!(after.display_mode, DisplayMode::Taskbar);
}

#[test]
fn disks_reset_gives_the_system_disk_and_drops_the_disk_indicators_without_a_disk() {
    let custom = customized();
    let after = apply(&custom, &json!({"disks": null}));

    assert_eq!(after.disks, Settings::default().disks);
    assert_eq!(after.indicators, without_disk(&custom, 1));
    assert!(after.indicators.iter().any(|item| item.id == "disk:0"));
    assert_eq!(after.update_interval_s, custom.update_interval_s);
    assert_eq!(after.latency, custom.latency);
    assert_eq!(after.fps, custom.fps);
    assert_eq!(after.extra, custom.extra);
}

#[test]
fn optional_reset_restores_latency_and_frame_rate_only() {
    let custom = customized();
    let after = apply(&custom, &json!({"latency": null, "fps": null}));

    assert_eq!(after.latency, Settings::default().latency);
    assert_eq!(after.fps, Settings::default().fps);
    assert_eq!(after.indicators, custom.indicators);
    assert_eq!(after.disks, custom.disks);
    assert_eq!(after.update_interval_s, custom.update_interval_s);
    assert_eq!(after.extra, custom.extra);
}

#[test]
fn a_null_on_each_top_level_member_restores_that_member_alone() {
    let custom = customized();
    let defaults = Settings::default();
    let members = [
        "schema",
        "update_interval_s",
        "start_at_login",
        "crisp_icon",
        "gpu_tray_mode",
        "display_mode",
        "taskbar_position",
        "indicators",
        "disks",
        "latency",
        "fps",
    ];
    for name in members {
        let after = apply(&custom, &json!({ name: null }));
        assert_eq!(
            member(&after, name),
            member(&defaults, name),
            "reset of {name}"
        );
        for other in members {
            if other == name || (name == "disks" && other == "indicators") {
                continue;
            }
            assert_eq!(
                member(&after, other),
                member(&custom, other),
                "{name} reset must leave {other}"
            );
        }
        assert_eq!(
            after.extra, custom.extra,
            "{name} reset must leave unknown members"
        );
    }
}

#[test]
fn a_null_on_an_unknown_member_removes_it_and_keeps_the_others() {
    let custom = customized();
    let after = apply(&custom, &json!({"vendor_note": null}));
    assert!(!after.extra.contains_key("vendor_note"));
    assert_eq!(after.indicators, custom.indicators);
    assert_eq!(after.disks, custom.disks);

    let with_other = apply(&custom, &json!({"vendor_other": 7}));
    let removed = apply(
        &with_other,
        &json!({"vendor_other": null, "vendor_note": null}),
    );
    assert!(removed.extra.is_empty(), "{:?}", removed.extra);
}

#[test]
fn a_reset_is_written_and_reloads_as_the_defaults_of_that_section() {
    let scratch = TempDir::new("settings-restore");
    let custom = customized();
    let after = apply(&custom, &json!({"indicators": null, "disks": null}));

    settings::store(scratch.path(), &after).expect("store the reset settings");
    let text = std::fs::read_to_string(scratch.path().join(settings::SETTINGS_FILE))
        .expect("read the file");
    assert!(
        !text.contains("vendor_flag"),
        "entries of the reset list are gone"
    );
    assert!(
        text.contains("vendor_note"),
        "unknown top-level members stay"
    );
    let loaded = settings::load(scratch.path());
    assert!(!loaded.corrupt_backup);
    assert_eq!(loaded.settings, after);
}
