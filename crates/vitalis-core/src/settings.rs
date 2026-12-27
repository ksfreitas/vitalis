//! Settings schema, validation, clamp-on-load and `.corrupt` file handling.
//!
//! `settings.json` holds every user choice (contracts.md, "settings.json"). The core owns the file:
//! [`load`] reads it and clamps stored values, [`store`] validates and then writes it through a
//! temporary file and a rename, and [`apply_patch`] turns a JSON merge patch from a shell into new
//! settings without writing anything. Unknown fields are ignored on read and kept on write, so a
//! file written by a newer version keeps its extra members.

use crate::catalog::{
    default_indicator_ids, indicator, is_style_allowed_macos, macos_default_style, windows_styles,
    IndicatorDef, Module, Unit,
};
use crate::strict_json;
use serde::{Deserialize, Deserializer, Serialize};
use serde_json::{Map, Value};
use std::fmt;
use std::fs;
use std::io::{self, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

/// Name of the settings file inside the per-user app data folder.
pub const SETTINGS_FILE: &str = "settings.json";

/// Schema version of `settings.json`. The only version so far.
const SCHEMA_VERSION: u32 = 1;
/// Largest settings file or patch accepted, in bytes.
const MAX_JSON_BYTES: usize = 256 * 1024;
/// Most disks the settings may list. Slots run from 0 to 7, so each slot appears at most once.
const MAX_DISKS: usize = 8;
/// Highest disk slot; `disk:<slot>` indicators use the same range.
const MAX_DISK_SLOT: u8 = 7;
/// Longest disk label, in characters.
const MAX_DISK_LABEL_CHARS: usize = 4;
/// Longest disk id, in characters. A volume GUID path has 49.
const MAX_DISK_ID_CHARS: usize = 128;
/// Longest latency target, in characters.
const MAX_TARGET_CHARS: usize = 253;
/// Latency target used when the stored one is unusable.
const DEFAULT_TARGET: &str = "gateway";

/// Default sampling interval in seconds, used when the member is absent, when `settings.json` is corrupt and by a
/// reset: 3 on macOS, where a longer interval keeps the menu bar app lighter, and 1 on Windows. The compile target picks
/// it, because [`load`], [`apply_patch`] and [`Settings::default`] take no platform argument.
pub const DEFAULT_UPDATE_INTERVAL_S: u32 = if cfg!(target_os = "macos") { 3 } else { 1 };

/// Default history interval in seconds, used when the member is absent, when `settings.json` is corrupt and by a
/// reset: 10 on both platforms.
pub const DEFAULT_HISTORY_INTERVAL_S: u32 = 10;

/// Processes that each detail panel lists when the setting is absent, invalid or reset: 4 on Windows and 10 on macOS.
/// The compile target picks it, the same as [`DEFAULT_UPDATE_INTERVAL_S`].
pub const DEFAULT_PROCESS_ROWS: u32 = if cfg!(target_os = "macos") { 10 } else { 4 };

/// The largest `process_rows`: the range of the setting is 1 to this value. The sensors keep at most this many rows
/// per ranking (`MAX_PROCESS_ROWS` in `vitalis-sensors`).
pub const MAX_PROCESS_ROWS: u32 = 50;
/// Disk label used when the stored one is empty.
const DEFAULT_DISK_LABEL: &str = "SSD";
/// Highest warning or critical threshold for percentages.
const MAX_PERCENT_THRESHOLD: f32 = 100.0;
/// Highest warning or critical threshold for temperatures in degrees Celsius.
const MAX_TEMPERATURE_THRESHOLD: f32 = 120.0;
/// `true` for the indicators with a temperature scale: the temperature (`tmp`) and the GPU temperature
/// (`gtp`). Every rule of the scale members goes through this one predicate.
pub fn is_temperature_indicator(id: &str) -> bool {
    matches!(id, "tmp" | "gtp")
}
/// Default lower end of the temperature scale in degrees Celsius, when `scale_min_c` is absent.
pub const DEFAULT_SCALE_MIN_C: i32 = 0;
/// Default upper end of the temperature scale in degrees Celsius, when `scale_max_c` is absent.
pub const DEFAULT_SCALE_MAX_C: i32 = 95;
/// Range of `scale_min_c`, in degrees Celsius, inclusive.
const SCALE_MIN_RANGE: std::ops::RangeInclusive<i32> = -20..=100;
/// Range of `scale_max_c`, in degrees Celsius, inclusive.
const SCALE_MAX_RANGE: std::ops::RangeInclusive<i32> = 20..=150;
/// Least number of degrees between `scale_min_c` and `scale_max_c`.
const SCALE_MIN_SPAN_C: i32 = 20;

/// The UTF-8 byte order mark, which PowerShell 5.1 writes with `-Encoding utf8`.
const UTF8_BOM: &[u8] = &[0xEF, 0xBB, 0xBF];

/// Distinguishes the temporary files of concurrent stores in one process.
static TEMP_COUNTER: AtomicU64 = AtomicU64::new(0);

/// Every user choice stored in `settings.json`.
///
/// Missing members take the value of [`Settings::default`], except `display_mode`, which reads as
/// the tray. Members that the schema does not know are kept in `extra` and written back unchanged.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct Settings {
    /// Schema version, always 1.
    pub schema: u32,
    /// Sampling interval in seconds, 1 to 10. The default is [`DEFAULT_UPDATE_INTERVAL_S`]: 3 on macOS, 1 on Windows.
    #[serde(deserialize_with = "saturating_u32")]
    pub update_interval_s: u32,
    /// Spacing in seconds of the background history reads while the panel is closed, 1 to 60, whole seconds. The
    /// default is [`DEFAULT_HISTORY_INTERVAL_S`]: 10 on both systems. Missing members read as the default.
    #[serde(deserialize_with = "lenient_history_interval")]
    pub history_interval_s: u32,
    /// Processes that each detail panel lists, 1 to 50. The rest of the list scrolls. The default is
    /// [`DEFAULT_PROCESS_ROWS`]: 4 on Windows, 10 on macOS. The value applies on both systems.
    #[serde(deserialize_with = "lenient_process_rows")]
    pub process_rows: u32,
    /// Start the app when the user signs in.
    pub start_at_login: bool,
    /// Windows only: render the tray icon at the crisp size.
    pub crisp_icon: bool,
    /// How the GPU indicator picks its reading when several GPUs exist.
    pub gpu_tray_mode: GpuTrayMode,
    /// Windows only: where the indicators are shown, the notification area (`"tray"`) or the taskbar
    /// widget (`"taskbar"`). The default is the taskbar, for a new installation. A file without the
    /// member, or with an unknown value, means the tray: it belongs to an installation that already
    /// shows the tray icons.
    #[serde(
        default = "display_mode_when_absent",
        deserialize_with = "lenient_display_mode"
    )]
    pub display_mode: DisplayMode,
    /// Windows only: the side of the taskbar the widget is placed on, next to the notification area
    /// (`"right"`, the default) or at the left (`"left"`). It keeps the user's choice; the Windows shell
    /// decides the side in effect. Absent or unknown in a file means the right.
    #[serde(deserialize_with = "lenient_taskbar_position")]
    pub taskbar_position: TaskbarPosition,
    /// Indicators in display order.
    pub indicators: Vec<IndicatorSetting>,
    /// Monitored disks, at most 8, with unique slots from 0 to 7.
    pub disks: Vec<DiskSetting>,
    /// Optional latency reading.
    pub latency: LatencySettings,
    /// Optional frame-rate reading.
    pub fps: FpsSettings,
    /// Members this version does not know, kept for the next writer.
    #[serde(flatten)]
    pub extra: Map<String, Value>,
}

/// GPU tray mode (`gpu_tray_mode`). `Busiest` shows the busiest GPU; `PerGpu` shows one indicator
/// per GPU.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum GpuTrayMode {
    /// Show the busiest GPU (`"busiest"`).
    #[default]
    Busiest,
    /// Show one indicator per GPU (`"per_gpu"`).
    PerGpu,
}

/// Where the indicators are shown on Windows (`display_mode`): the notification area or the taskbar
/// widget.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum DisplayMode {
    /// The notification area (`"tray"`).
    Tray,
    /// The taskbar widget (`"taskbar"`). The default.
    #[default]
    Taskbar,
}

/// `display_mode` of a settings file without the member, and of a file that cannot be used: the tray,
/// not the default of a new installation.
fn display_mode_when_absent() -> DisplayMode {
    DisplayMode::Tray
}

/// The side of the taskbar the widget is placed on (`taskbar_position`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum TaskbarPosition {
    /// Next to the notification area (`"right"`). The default.
    #[default]
    Right,
    /// At the left of the taskbar (`"left"`).
    Left,
}

/// One entry of `indicators`: visibility, styles, thresholds and alert options of an indicator.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct IndicatorSetting {
    /// Catalog id, for example `cpu` or `disk:0`.
    pub id: String,
    /// Shown in the tray or menu bar.
    pub visible: bool,
    /// Windows display style: `number`, `bar` or `columns`.
    pub style_windows: String,
    /// macOS display style, one of the styles allowed for the module.
    pub style_macos: String,
    /// Warning threshold; `None` for modules without thresholds.
    pub warn: Option<f32>,
    /// Critical threshold; `None` for modules without thresholds.
    pub crit: Option<f32>,
    /// Color the value when it reaches a threshold.
    pub alert_color: bool,
    /// Record the history while the indicator is hidden. Off means a hidden indicator is free: no
    /// sampling and no history write. On by default for every indicator, and a stored value is kept.
    #[serde(default = "keep_history_by_default")]
    pub keep_history_hidden: bool,
    /// Unit of the tray number of `net.down` and `net.up`: `"auto"`, `"kib"`, `"mib"` or `"bit"`.
    /// A fresh settings file defaults both to `"bit"`; an absent member in an existing file still
    /// means automatic. Absent is never written. Every other indicator must leave it absent.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub unit: Option<String>,
    /// Lower end of the temperature scale in degrees Celsius, from -20 to 100. `tmp` and `gtp` only; absent means 0.
    #[serde(
        default,
        skip_serializing_if = "Option::is_none",
        deserialize_with = "lenient_whole_number"
    )]
    pub scale_min_c: Option<i32>,
    /// Upper end of the temperature scale in degrees Celsius, from 20 to 150. `tmp` and `gtp` only; absent means 95.
    #[serde(
        default,
        skip_serializing_if = "Option::is_none",
        deserialize_with = "lenient_whole_number"
    )]
    pub scale_max_c: Option<i32>,
    /// Members this version does not know, kept for the next writer.
    #[serde(flatten)]
    pub extra: Map<String, Value>,
}

/// Fixed unit of a network tray number (`unit` of `net.down` and `net.up`). `Auto` is the absent
/// member: the unit follows the rate, as in contracts.md ("Network labels").
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum NetUnit {
    /// The unit follows the rate: KiB/s, MiB/s or GiB/s. This is the absent member, which is also
    /// how a user's Automatic choice is stored: an `auto` value in a file is dropped on load.
    #[default]
    Auto,
    /// KiB/s, shown with the letter `K`.
    Kib,
    /// MiB/s, shown with the letter `M`.
    Mib,
    /// bit/s with decimal steps, shown with the lowercase letters `k`, `m`, `g` and `t`. A fresh
    /// settings file uses it on both network indicators.
    Bit,
}

impl NetUnit {
    /// Parses a member value: `auto`, `kib`, `mib` or `bit`. Any other text gives `None`.
    pub fn from_member(text: &str) -> Option<NetUnit> {
        match text {
            "auto" => Some(NetUnit::Auto),
            "kib" => Some(NetUnit::Kib),
            "mib" => Some(NetUnit::Mib),
            "bit" => Some(NetUnit::Bit),
            _ => None,
        }
    }
}

impl IndicatorSetting {
    /// The tray unit of this indicator: the `unit` member for `net.down` and `net.up`, `Auto` for any
    /// other indicator, for an absent member and for an unknown value.
    pub fn net_unit(&self) -> NetUnit {
        if !indicator(&self.id).is_some_and(|def| def.module == Module::Net) {
            return NetUnit::Auto;
        }
        self.unit
            .as_deref()
            .and_then(NetUnit::from_member)
            .unwrap_or_default()
    }

    /// The temperature scale of this indicator as (minimum, maximum) in degrees Celsius. Only `tmp` and
    /// `gtp` have one: any other indicator, and a temperature without the members, uses the defaults 0
    /// and 95.
    pub fn scale_c(&self) -> (i32, i32) {
        if !is_temperature_indicator(&self.id) {
            return (DEFAULT_SCALE_MIN_C, DEFAULT_SCALE_MAX_C);
        }
        (
            self.scale_min_c.unwrap_or(DEFAULT_SCALE_MIN_C),
            self.scale_max_c.unwrap_or(DEFAULT_SCALE_MAX_C),
        )
    }
}

/// `true` when the minimum and the maximum of a temperature scale leave at least 20 degrees between
/// them. An absent bound is its default.
fn scale_span_is_wide_enough(min: Option<i32>, max: Option<i32>) -> bool {
    let (min, max) = (
        min.unwrap_or(DEFAULT_SCALE_MIN_C),
        max.unwrap_or(DEFAULT_SCALE_MAX_C),
    );
    max - min >= SCALE_MIN_SPAN_C
}

/// One entry of `disks`: a monitored volume and the label of its indicator.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct DiskSetting {
    /// Slot from 0 to 7; matches the indicator `disk:<slot>`.
    #[serde(deserialize_with = "saturating_slot")]
    pub slot: u8,
    /// Volume id: a volume GUID path on Windows, a volume UUID on macOS. The empty string is the
    /// system volume, resolved at runtime. At most 128 characters.
    pub id: String,
    /// Tray label, 1 to 4 characters.
    pub label: String,
    /// Members this version does not know, kept for the next writer.
    #[serde(flatten)]
    pub extra: Map<String, Value>,
}

/// The latency reading (`latency`).
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct LatencySettings {
    /// Measure latency. Disabled means no probe and no timer.
    pub enabled: bool,
    /// `gateway`, a host name or an IP address.
    pub target: String,
    /// Members this version does not know, kept for the next writer.
    #[serde(flatten)]
    pub extra: Map<String, Value>,
}

/// The frame-rate reading (`fps`).
#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct FpsSettings {
    /// Read the frame rate. Disabled means no reading.
    pub enabled: bool,
    /// Members this version does not know, kept for the next writer.
    #[serde(flatten)]
    pub extra: Map<String, Value>,
}

/// One validation failure, with the field path and the code the shells translate.
#[derive(Debug, Clone, PartialEq)]
pub struct ValidationError {
    /// Path of the field, for example `indicators[2].warn`.
    pub field: String,
    /// Code: `out_of_range`, `invalid_value`, `duplicate`, `unknown_indicator`, `invalid_json`,
    /// `too_long` or `not_supported` (a `unit` on an indicator that has none, or a temperature scale on an
    /// indicator other than `tmp` and `gtp`).
    pub code: String,
    /// Lowest allowed value or length, when the rule has one.
    pub min: Option<f64>,
    /// Highest allowed value or length, when the rule has one.
    pub max: Option<f64>,
}

impl ValidationError {
    /// Serializes the error as one JSON object. Whole numbers print without a fraction, and
    /// `min` and `max` are left out when they are `None`.
    pub fn to_json(&self) -> String {
        #[derive(Serialize)]
        struct Wire<'a> {
            field: &'a str,
            code: &'a str,
            #[serde(skip_serializing_if = "Option::is_none")]
            min: Option<Value>,
            #[serde(skip_serializing_if = "Option::is_none")]
            max: Option<Value>,
        }
        let wire = Wire {
            field: &self.field,
            code: &self.code,
            min: self.min.map(whole_or_fraction),
            max: self.max.map(whole_or_fraction),
        };
        serde_json::to_string(&wire).unwrap_or_else(|_| "{}".to_string())
    }
}

impl fmt::Display for ValidationError {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(formatter, "{}: {}", self.field, self.code)
    }
}

impl std::error::Error for ValidationError {}

/// Result of [`load`].
#[derive(Debug, Clone, PartialEq)]
pub struct LoadOutcome {
    /// The settings to use: the stored ones after clamping, or the defaults.
    pub settings: Settings,
    /// `true` when an invalid file was moved to `settings.json.corrupt`.
    pub corrupt_backup: bool,
    /// `true` when an invalid file could not be moved aside, so it stays in place. Never set
    /// together with `corrupt_backup`.
    pub corrupt_not_moved: bool,
    /// `true` when `settings.json` exists but cannot be read. The settings are the defaults, and
    /// the handle must not store over the file until a read succeeds.
    pub unreadable: bool,
}

impl Default for Settings {
    fn default() -> Self {
        Self {
            schema: SCHEMA_VERSION,
            update_interval_s: DEFAULT_UPDATE_INTERVAL_S,
            history_interval_s: DEFAULT_HISTORY_INTERVAL_S,
            process_rows: DEFAULT_PROCESS_ROWS,
            start_at_login: true,
            crisp_icon: false,
            gpu_tray_mode: GpuTrayMode::Busiest,
            display_mode: DisplayMode::Taskbar,
            taskbar_position: TaskbarPosition::Right,
            indicators: default_indicators(),
            disks: vec![DiskSetting::default()],
            latency: LatencySettings::default(),
            fps: FpsSettings::default(),
            extra: Map::new(),
        }
    }
}

impl Default for IndicatorSetting {
    fn default() -> Self {
        Self {
            id: String::new(),
            visible: false,
            style_windows: "number".to_string(),
            style_macos: String::new(),
            warn: None,
            crit: None,
            alert_color: true,
            keep_history_hidden: keep_history_by_default(),
            unit: None,
            scale_min_c: None,
            scale_max_c: None,
            extra: Map::new(),
        }
    }
}

impl Default for DiskSetting {
    fn default() -> Self {
        Self {
            slot: 0,
            id: String::new(),
            label: DEFAULT_DISK_LABEL.to_string(),
            extra: Map::new(),
        }
    }
}

impl Default for LatencySettings {
    fn default() -> Self {
        Self {
            enabled: false,
            target: DEFAULT_TARGET.to_string(),
            extra: Map::new(),
        }
    }
}

/// Clamps stored values into their ranges. Used on load; [`apply_patch`] does not call it.
///
/// Changes made here: the schema becomes 1; the interval goes into 1 to 10; the history interval goes into 1 to 60;
/// a `process_rows` outside 1 to 50 takes the default; disks with a slot
/// outside 0 to 7, a repeated slot or an id with an ASCII control character are dropped, labels are cut to 4
/// characters (an empty label becomes `SSD`) and ids to 128 characters; indicators with an unknown id, a repeated id or
/// a `disk:<slot>` without a matching disk are dropped; styles outside the allowed set take the default; thresholds are
/// clamped (0 to 100, or 0 to 120 for temperatures), a missing one takes the default, and a pair in
/// the wrong order is swapped; latency targets that are empty or contain disallowed characters
/// become `gateway`; a `unit` other than `kib`, `mib` or `bit`, or any `unit` on an indicator
/// without one, is dropped (the rate is automatic); a temperature scale bound out of its range takes its default, a
/// scale narrower than 20 degrees takes the defaults for both bounds, and the scale of any other
/// indicator is dropped.
pub fn clamp(settings: &mut Settings) {
    settings.schema = SCHEMA_VERSION;
    settings.update_interval_s = settings.update_interval_s.clamp(1, 10);
    settings.history_interval_s = settings.history_interval_s.clamp(1, 60);
    if !(1..=MAX_PROCESS_ROWS).contains(&settings.process_rows) {
        settings.process_rows = DEFAULT_PROCESS_ROWS;
    }
    clamp_disks(settings);
    clamp_indicators(settings);
    clamp_latency(&mut settings.latency);
}

/// Checks every rule of contracts.md and the size limit of the file. Returns the first failure, with
/// its field path.
pub fn validate(settings: &Settings) -> Result<(), ValidationError> {
    if settings.schema != SCHEMA_VERSION {
        return Err(out_of_range("schema", 1.0, 1.0));
    }
    if !(1..=10).contains(&settings.update_interval_s) {
        return Err(out_of_range("update_interval_s", 1.0, 10.0));
    }
    if !(1..=60).contains(&settings.history_interval_s) {
        return Err(out_of_range("history_interval_s", 1.0, 60.0));
    }
    if !(1..=MAX_PROCESS_ROWS).contains(&settings.process_rows) {
        return Err(out_of_range(
            "process_rows",
            1.0,
            f64::from(MAX_PROCESS_ROWS),
        ));
    }
    validate_disks(&settings.disks)?;
    validate_indicators(&settings.indicators, &settings.disks)?;
    validate_latency(&settings.latency)?;
    validate_file_size(settings)
}

/// Reads `settings.json` from `dir`.
///
/// A missing file gives the plain defaults and creates nothing. Invalid JSON moves the file to
/// `settings.json.corrupt` (overwriting an older one), gives the defaults with `display_mode`
/// on the tray and writes them back, so a later load also gives the tray. When the move fails,
/// the file stays, nothing is written and `corrupt_not_moved` is set. A file that exists but
/// cannot be read (a sharing violation, access denied, a directory in its place) gives the
/// defaults with `display_mode` on the tray, is left alone and sets `unreadable`. Stored values
/// out of range are clamped.
pub fn load(dir: &Path) -> LoadOutcome {
    let path = dir.join(SETTINGS_FILE);
    let mut outcome = LoadOutcome {
        settings: Settings::default(),
        corrupt_backup: false,
        corrupt_not_moved: false,
        unreadable: false,
    };
    let bytes = match fs::read(&path) {
        Ok(bytes) => bytes,
        // A missing file is a first run and nothing is created.
        Err(error) if error.kind() == io::ErrorKind::NotFound => return outcome,
        Err(_) => {
            outcome.unreadable = true;
            outcome.settings.display_mode = display_mode_when_absent();
            return outcome;
        }
    };
    match parse_settings(&bytes) {
        Some(mut settings) => {
            clamp(&mut settings);
            outcome.settings = settings;
        }
        None => {
            outcome.settings.display_mode = display_mode_when_absent();
            let moved = move_aside(&path);
            // The next load must not read the missing file as a new installation.
            if moved {
                let _ = store(dir, &outcome.settings);
            }
            outcome.corrupt_backup = moved;
            outcome.corrupt_not_moved = !moved;
        }
    }
    outcome
}

/// Validates `settings` and writes them to `dir/settings.json`.
///
/// The write goes to a temporary file in the same directory, which is then renamed over the target.
/// A rejected value returns an `InvalidInput` error whose message is the [`ValidationError`] JSON,
/// and the file is left unchanged.
pub fn store(dir: &Path, settings: &Settings) -> Result<(), io::Error> {
    validate(settings)
        .map_err(|error| io::Error::new(io::ErrorKind::InvalidInput, error.to_json()))?;
    let bytes = serde_json::to_vec_pretty(settings).map_err(io::Error::other)?;
    fs::create_dir_all(dir)?;
    let temp_id = TEMP_COUNTER.fetch_add(1, Ordering::Relaxed);
    let tmp = dir.join(format!(
        "{SETTINGS_FILE}.{}.{temp_id}.tmp",
        std::process::id()
    ));
    let result = write_and_rename(&tmp, &dir.join(SETTINGS_FILE), &bytes);
    if result.is_err() {
        let _ = fs::remove_file(&tmp);
    }
    result
}

/// Applies a JSON merge patch (RFC 7386) to `current` and validates the result.
///
/// Objects merge member by member, arrays such as `indicators` and `disks` are replaced whole, and
/// `null` removes a member, so the member takes its default: a reset of a section is a patch that
/// sets the member to `null` (contracts.md, "Reset a section"). A reset of `indicators` or `disks`
/// also drops the `disk:<slot>` indicators whose disk is no longer listed; no other patch drops
/// anything. A network `unit` of `auto` is stored as absent. Out-of-range values are not clamped:
/// they return the [`ValidationError`] that names the field. A fraction in `update_interval_s`,
/// `history_interval_s` or a disk `slot`, a `display_mode` other than `tray` or `taskbar`, and a
/// `taskbar_position` other than `right` or `left`, is `invalid_value`, and a result above the file
/// limit is `too_long`. Nothing is written.
pub fn apply_patch(current: &Settings, patch_json: &str) -> Result<Settings, ValidationError> {
    let patch = parse_patch(patch_json.as_bytes())?;
    reject_fractions(&patch)?;
    reject_unknown_display_mode(&patch)?;
    reject_unknown_taskbar_position(&patch)?;
    let mut merged = serde_json::to_value(current).map_err(|_| invalid_value("settings"))?;
    merge_patch(&mut merged, &patch);
    let mut settings: Settings = match serde_json::from_value(merged.clone()) {
        Ok(settings) => settings,
        Err(_) => return Err(invalid_value(type_error_field(&merged))),
    };
    // The merge removes a member that the patch sets to `null`, and a missing `display_mode` reads as the
    // tray (see `display_mode_when_absent`). A reset asks for the default.
    if is_reset(&patch, "display_mode") {
        settings.display_mode = DisplayMode::default();
    }
    if is_reset(&patch, "indicators") || is_reset(&patch, "disks") {
        drop_disk_indicators_without_disk(&mut settings);
    }
    store_auto_units_as_absent(&mut settings);
    validate(&settings)?;
    Ok(settings)
}

/// `true` when the patch sets `member` to `null`, which resets that member to its default.
fn is_reset(patch: &Value, member: &str) -> bool {
    patch.get(member).is_some_and(Value::is_null)
}

/// Drops the `disk:<slot>` indicators whose slot is not in `settings.disks`. The defaults of a reset
/// include `disk:0`, and a reset of `disks` leaves the indicators of the removed disks behind; both
/// would fail validation, because an indicator needs its disk.
fn drop_disk_indicators_without_disk(settings: &mut Settings) {
    let slots: Vec<u8> = settings.disks.iter().map(|disk| disk.slot).collect();
    settings
        .indicators
        .retain(|item| match indicator(&item.id) {
            Some(def) if def.module == Module::Disk => {
                disk_slot_of(&item.id).is_some_and(|slot| slots.contains(&slot))
            }
            _ => true,
        });
}

/// Stores the automatic network unit as absent, so that a file never carries `"unit": "auto"`.
fn store_auto_units_as_absent(settings: &mut Settings) {
    for item in &mut settings.indicators {
        let is_net = indicator(&item.id).is_some_and(|def| def.module == Module::Net);
        if is_net && item.unit.as_deref() == Some("auto") {
            item.unit = None;
        }
    }
}

/// Applies `patch` to `target` as RFC 7386 describes.
fn merge_patch(target: &mut Value, patch: &Value) {
    match patch {
        Value::Object(patch_members) => {
            if !target.is_object() {
                *target = Value::Object(Map::new());
            }
            if let Value::Object(target_members) = target {
                for (key, value) in patch_members {
                    if value.is_null() {
                        target_members.remove(key);
                    } else {
                        let slot = target_members.entry(key.clone()).or_insert(Value::Null);
                        merge_patch(slot, value);
                    }
                }
            }
        }
        _ => *target = patch.clone(),
    }
}

/// Refuses a fraction in the members that must be whole numbers. On load a fraction is truncated
/// (see [`saturating_u32`] and [`saturating_slot`]), and a temperature scale bound that is not a whole
/// number reads as absent (see [`lenient_whole_number`]); a patch must not change a value silently, so
/// it refuses both.
fn reject_fractions(patch: &Value) -> Result<(), ValidationError> {
    if patch.get("update_interval_s").is_some_and(is_fraction) {
        return Err(invalid_value("update_interval_s"));
    }
    if patch.get("history_interval_s").is_some_and(is_fraction) {
        return Err(invalid_value("history_interval_s"));
    }
    // A text or a boolean is refused in a patch; the load reads it as the default instead.
    if patch
        .get("history_interval_s")
        .is_some_and(|value| !value.is_null() && !value.is_number())
    {
        return Err(invalid_value("history_interval_s"));
    }
    // A fraction or a text is refused in a patch; the load reads it as the default instead.
    if patch
        .get("process_rows")
        .is_some_and(|value| !value.is_null() && !is_whole_number(value))
    {
        return Err(invalid_value("process_rows"));
    }
    if let Some(Value::Array(disks)) = patch.get("disks") {
        for (index, disk) in disks.iter().enumerate() {
            if disk.get("slot").is_some_and(is_fraction) {
                return Err(invalid_value(format!("disks[{index}].slot")));
            }
        }
    }
    if let Some(Value::Array(indicators)) = patch.get("indicators") {
        for (index, item) in indicators.iter().enumerate() {
            for member in ["scale_min_c", "scale_max_c"] {
                let damaged = item
                    .get(member)
                    .is_some_and(|value| !value.is_null() && whole_i32(value).is_none());
                if damaged {
                    return Err(invalid_value(format!("indicators[{index}].{member}")));
                }
            }
        }
    }
    Ok(())
}

/// Refuses a `display_mode` that is neither `"tray"` nor `"taskbar"`. On load such a value reads as the
/// tray (see [`lenient_display_mode`]); a patch must not turn a bad value into the tray silently, so it
/// refuses it. `null` is allowed: it resets the member to its default.
fn reject_unknown_display_mode(patch: &Value) -> Result<(), ValidationError> {
    let unknown = patch.get("display_mode").is_some_and(|value| {
        !value.is_null() && !matches!(value.as_str(), Some("tray" | "taskbar"))
    });
    if unknown {
        return Err(invalid_value("display_mode"));
    }
    Ok(())
}

/// Refuses a `taskbar_position` that is neither `"right"` nor `"left"`, for the same reason as
/// [`reject_unknown_display_mode`]. `null` is allowed: it resets the member to its default.
fn reject_unknown_taskbar_position(patch: &Value) -> Result<(), ValidationError> {
    let unknown = patch
        .get("taskbar_position")
        .is_some_and(|value| !value.is_null() && !matches!(value.as_str(), Some("right" | "left")));
    if unknown {
        return Err(invalid_value("taskbar_position"));
    }
    Ok(())
}

/// `true` for a JSON number with a fraction part.
fn is_fraction(value: &Value) -> bool {
    value.as_f64().is_some_and(|number| number.fract() != 0.0)
}

/// `true` for a JSON number without a fraction part. A text, a boolean and a fraction are not whole numbers.
fn is_whole_number(value: &Value) -> bool {
    value.as_f64().is_some_and(|number| number.fract() == 0.0)
}

/// Drops a leading UTF-8 byte order mark, which the strict parser would refuse.
pub(crate) fn without_bom(bytes: &[u8]) -> &[u8] {
    bytes.strip_prefix(UTF8_BOM).unwrap_or(bytes)
}

/// Parses a patch as one strict JSON object. Repeated keys, trailing data and oversize input are
/// refused, so a merge never depends on which duplicate won.
fn parse_patch(bytes: &[u8]) -> Result<Value, ValidationError> {
    let bytes = without_bom(bytes);
    strict_json::parse_object(bytes, MAX_JSON_BYTES).map_err(|error| match error {
        strict_json::JsonError::InputTooLarge { .. } => too_long("patch", MAX_JSON_BYTES as f64),
        _ => coded("patch", "invalid_json", None, None),
    })?;
    serde_json::from_slice(bytes).map_err(|_| coded("patch", "invalid_json", None, None))
}

/// Parses a settings file as strict JSON. Any failure makes the file corrupt.
fn parse_settings(bytes: &[u8]) -> Option<Settings> {
    let bytes = without_bom(bytes);
    strict_json::parse_object(bytes, MAX_JSON_BYTES).ok()?;
    serde_json::from_slice(bytes).ok()
}

/// Moves `path` to `path.corrupt`, replacing an older backup. Returns `true` when it moved. A
/// failed rename leaves the file in place.
fn move_aside(path: &Path) -> bool {
    let mut backup = path.as_os_str().to_os_string();
    backup.push(".corrupt");
    fs::rename(path, PathBuf::from(backup)).is_ok()
}

/// Writes `bytes` to `tmp` and renames it over `target`.
fn write_and_rename(tmp: &Path, target: &Path, bytes: &[u8]) -> io::Result<()> {
    let mut file = fs::File::create(tmp)?;
    file.write_all(bytes)?;
    file.sync_all()?;
    // Windows cannot rename a file that is still open.
    drop(file);
    fs::rename(tmp, target)
}

/// Names the member of `merged` that stops it from reading as settings: the first member that
/// fails on its own over the defaults, or the first array element that fails.
fn type_error_field(merged: &Value) -> String {
    let Some(members) = merged.as_object() else {
        return "settings".to_string();
    };
    let Ok(defaults) = serde_json::to_value(Settings::default()) else {
        return "settings".to_string();
    };
    for (key, value) in members {
        if reads_alone(&defaults, key, value) {
            continue;
        }
        if let Value::Array(items) = value {
            for (index, item) in items.iter().enumerate() {
                if !reads_alone(&defaults, key, &Value::Array(vec![item.clone()])) {
                    return format!("{key}[{index}]");
                }
            }
        }
        return key.clone();
    }
    "settings".to_string()
}

/// `true` when the defaults with `key` replaced by `value` read back as settings.
fn reads_alone(defaults: &Value, key: &str, value: &Value) -> bool {
    let mut probe = defaults.clone();
    probe[key] = value.clone();
    serde_json::from_value::<Settings>(probe).is_ok()
}

/// A bound as JSON: a whole number without a fraction, otherwise the float.
fn whole_or_fraction(bound: f64) -> Value {
    if bound.fract() == 0.0 {
        Value::from(bound as i64)
    } else {
        Value::from(bound)
    }
}

/// Builds a validation error with an explicit code and bounds.
fn coded(
    field: impl Into<String>,
    code: &str,
    min: Option<f64>,
    max: Option<f64>,
) -> ValidationError {
    ValidationError {
        field: field.into(),
        code: code.to_string(),
        min,
        max,
    }
}

fn out_of_range(field: impl Into<String>, min: f64, max: f64) -> ValidationError {
    coded(field, "out_of_range", Some(min), Some(max))
}

fn invalid_value(field: impl Into<String>) -> ValidationError {
    coded(field, "invalid_value", None, None)
}

fn duplicate(field: impl Into<String>) -> ValidationError {
    coded(field, "duplicate", None, None)
}

fn unknown_indicator(field: impl Into<String>) -> ValidationError {
    coded(field, "unknown_indicator", None, None)
}

fn too_long(field: impl Into<String>, max: f64) -> ValidationError {
    coded(field, "too_long", None, Some(max))
}

/// The indicators of a fresh settings file, in catalog order.
fn default_indicators() -> Vec<IndicatorSetting> {
    default_indicator_ids()
        .into_iter()
        .map(default_indicator)
        .collect()
}

/// The default entry of one catalog indicator. Unknown ids get the struct default.
fn default_indicator(id: &str) -> IndicatorSetting {
    let Some(def) = indicator(id) else {
        return IndicatorSetting {
            id: id.to_string(),
            ..Default::default()
        };
    };
    IndicatorSetting {
        id: id.to_string(),
        visible: def.default_visible,
        style_windows: default_style_windows(id).to_string(),
        style_macos: default_style_macos(def.module).to_string(),
        warn: def.default_warn,
        crit: def.default_crit,
        alert_color: true,
        keep_history_hidden: keep_history_by_default(),
        // A fresh file reads the network indicators in bit/s. An absent member in an existing
        // file stays automatic.
        unit: (def.module == Module::Net).then(|| "bit".to_string()),
        scale_min_c: None,
        scale_max_c: None,
        extra: Map::new(),
    }
}

/// Default of `keep_history_hidden`: every indicator keeps its history while it is hidden (owner
/// decision, 2026-12-06). A file that stores the member keeps its own value.
fn keep_history_by_default() -> bool {
    true
}

/// Windows style of a new indicator: `bar` for disks, `number` for everything else.
fn default_style_windows(id: &str) -> &'static str {
    if id.starts_with("disk:") {
        "bar"
    } else {
        "number"
    }
}

/// macOS style of a new indicator: the catalog's default for its module. A stored style that the
/// catalog does not allow for the module falls back to this on load.
fn default_style_macos(module: Module) -> &'static str {
    macos_default_style(module)
}

/// Disk slot of a `disk:<slot>` id, or `None` for any other id.
fn disk_slot_of(id: &str) -> Option<u8> {
    id.strip_prefix("disk:")?.parse().ok()
}

/// Highest threshold for an indicator: 120 for temperatures, 100 for everything else.
fn threshold_max(def: &IndicatorDef) -> f32 {
    if def.value_unit == Unit::Celsius {
        MAX_TEMPERATURE_THRESHOLD
    } else {
        MAX_PERCENT_THRESHOLD
    }
}

/// A latency target is `gateway`, a host name or an IP address: non-empty ASCII letters, digits,
/// dots, hyphens, colons and underscores.
fn is_valid_target(target: &str) -> bool {
    !target.is_empty()
        && target
            .chars()
            .all(|c| c.is_ascii_alphanumeric() || matches!(c, '.' | '-' | ':' | '_'))
}

/// `true` when a disk id holds an ASCII control character, which a disk id may not hold.
fn has_refused_disk_id_char(id: &str) -> bool {
    id.chars().any(|c| c.is_ascii_control())
}

fn clamp_disks(settings: &mut Settings) {
    let mut kept: Vec<DiskSetting> = Vec::new();
    for mut disk in std::mem::take(&mut settings.disks) {
        if disk.slot > MAX_DISK_SLOT
            || kept.iter().any(|earlier| earlier.slot == disk.slot)
            || has_refused_disk_id_char(&disk.id)
        {
            continue;
        }
        disk.label = clamp_disk_label(&disk.label);
        if disk.id.chars().count() > MAX_DISK_ID_CHARS {
            disk.id = disk.id.chars().take(MAX_DISK_ID_CHARS).collect();
        }
        kept.push(disk);
    }
    settings.disks = kept;
}

fn clamp_disk_label(label: &str) -> String {
    let cut: String = label.chars().take(MAX_DISK_LABEL_CHARS).collect();
    if cut.is_empty() {
        DEFAULT_DISK_LABEL.to_string()
    } else {
        cut
    }
}

fn clamp_indicators(settings: &mut Settings) {
    let disk_slots: Vec<u8> = settings.disks.iter().map(|disk| disk.slot).collect();
    let mut kept: Vec<IndicatorSetting> = Vec::new();
    for mut item in std::mem::take(&mut settings.indicators) {
        let Some(def) = indicator(&item.id) else {
            continue;
        };
        if kept.iter().any(|earlier| earlier.id == item.id) {
            continue;
        }
        if def.module == Module::Disk
            && !disk_slot_of(&item.id).is_some_and(|slot| disk_slots.contains(&slot))
        {
            continue;
        }
        if !windows_styles().contains(&item.style_windows.as_str()) {
            item.style_windows = default_style_windows(&item.id).to_string();
        }
        if !is_style_allowed_macos(&item.id, &item.style_macos) {
            item.style_macos = default_style_macos(def.module).to_string();
        }
        clamp_thresholds(&def, &mut item);
        item.unit = clamp_unit(&def, item.unit.take());
        clamp_scale(&mut item);
        kept.push(item);
    }
    settings.indicators = kept;
}

/// The `unit` member as it is kept on load: `kib`, `mib` or `bit` on a network indicator. Anything
/// else (`auto`, an unknown value, or any value on another indicator) is dropped, and the rate is
/// automatic.
fn clamp_unit(def: &IndicatorDef, unit: Option<String>) -> Option<String> {
    match unit.as_deref().and_then(NetUnit::from_member) {
        Some(NetUnit::Kib | NetUnit::Mib | NetUnit::Bit) if def.module == Module::Net => unit,
        _ => None,
    }
}

/// Keeps the temperature scale of `tmp` and `gtp` as far as it is valid. A bound out of its range takes
/// its default. A pair with less than 20 degrees between its ends takes the defaults for both. The
/// members of any other indicator are dropped.
fn clamp_scale(item: &mut IndicatorSetting) {
    if !is_temperature_indicator(&item.id) {
        item.scale_min_c = None;
        item.scale_max_c = None;
        return;
    }
    if !item
        .scale_min_c
        .is_some_and(|min| SCALE_MIN_RANGE.contains(&min))
    {
        item.scale_min_c = None;
    }
    if !item
        .scale_max_c
        .is_some_and(|max| SCALE_MAX_RANGE.contains(&max))
    {
        item.scale_max_c = None;
    }
    if !scale_span_is_wide_enough(item.scale_min_c, item.scale_max_c) {
        item.scale_min_c = None;
        item.scale_max_c = None;
    }
}

fn clamp_thresholds(def: &IndicatorDef, item: &mut IndicatorSetting) {
    match (def.default_warn, def.default_crit) {
        (Some(default_warn), Some(default_crit)) => {
            let max = threshold_max(def);
            let mut warn = clamp_threshold(item.warn, default_warn, max);
            let mut crit = clamp_threshold(item.crit, default_crit, max);
            let misordered = crit < warn;
            if misordered {
                std::mem::swap(&mut warn, &mut crit);
            }
            item.warn = Some(warn);
            item.crit = Some(crit);
        }
        _ => {
            item.warn = None;
            item.crit = None;
        }
    }
}

fn clamp_threshold(value: Option<f32>, fallback: f32, max: f32) -> f32 {
    match value {
        Some(value) if !value.is_nan() => value.clamp(0.0, max),
        _ => fallback,
    }
}

fn clamp_latency(latency: &mut LatencySettings) {
    if !is_valid_target(&latency.target) {
        latency.target = DEFAULT_TARGET.to_string();
    } else if latency.target.chars().count() > MAX_TARGET_CHARS {
        latency.target = latency.target.chars().take(MAX_TARGET_CHARS).collect();
    }
}

fn validate_disks(disks: &[DiskSetting]) -> Result<(), ValidationError> {
    if disks.len() > MAX_DISKS {
        return Err(too_long("disks", MAX_DISKS as f64));
    }
    for (index, disk) in disks.iter().enumerate() {
        if disk.slot > MAX_DISK_SLOT {
            return Err(out_of_range(
                format!("disks[{index}].slot"),
                0.0,
                f64::from(MAX_DISK_SLOT),
            ));
        }
        if disks[..index]
            .iter()
            .any(|earlier| earlier.slot == disk.slot)
        {
            return Err(duplicate(format!("disks[{index}].slot")));
        }
        let length = disk.label.chars().count();
        if length == 0 {
            return Err(out_of_range(
                format!("disks[{index}].label"),
                1.0,
                MAX_DISK_LABEL_CHARS as f64,
            ));
        }
        if length > MAX_DISK_LABEL_CHARS {
            return Err(too_long(
                format!("disks[{index}].label"),
                MAX_DISK_LABEL_CHARS as f64,
            ));
        }
        if disk.id.chars().count() > MAX_DISK_ID_CHARS {
            return Err(too_long(
                format!("disks[{index}].id"),
                MAX_DISK_ID_CHARS as f64,
            ));
        }
        if has_refused_disk_id_char(&disk.id) {
            return Err(invalid_value(format!("disks[{index}].id")));
        }
    }
    Ok(())
}

fn validate_indicators(
    indicators: &[IndicatorSetting],
    disks: &[DiskSetting],
) -> Result<(), ValidationError> {
    for (index, item) in indicators.iter().enumerate() {
        let prefix = format!("indicators[{index}]");
        let Some(def) = indicator(&item.id) else {
            return Err(unknown_indicator(format!("{prefix}.id")));
        };
        if indicators[..index]
            .iter()
            .any(|earlier| earlier.id == item.id)
        {
            return Err(duplicate(format!("{prefix}.id")));
        }
        if def.module == Module::Disk {
            let has_disk = disk_slot_of(&item.id)
                .is_some_and(|slot| disks.iter().any(|disk| disk.slot == slot));
            if !has_disk {
                return Err(unknown_indicator(format!("{prefix}.id")));
            }
        }
        if !windows_styles().contains(&item.style_windows.as_str()) {
            return Err(invalid_value(format!("{prefix}.style_windows")));
        }
        if !is_style_allowed_macos(&item.id, &item.style_macos) {
            return Err(invalid_value(format!("{prefix}.style_macos")));
        }
        validate_unit(item, def.module, &prefix)?;
        validate_thresholds(&def, item, &prefix)?;
        validate_scale(item, &prefix)?;
    }
    Ok(())
}

/// The temperature scale members: only `tmp` and `gtp` have them. Each bound that is present is in its
/// range, and at least 20 degrees lie between the two.
fn validate_scale(item: &IndicatorSetting, prefix: &str) -> Result<(), ValidationError> {
    if !is_temperature_indicator(&item.id) {
        for (member, bound) in [
            ("scale_min_c", item.scale_min_c),
            ("scale_max_c", item.scale_max_c),
        ] {
            if bound.is_some() {
                return Err(coded(
                    format!("{prefix}.{member}"),
                    "not_supported",
                    None,
                    None,
                ));
            }
        }
        return Ok(());
    }
    if item
        .scale_min_c
        .is_some_and(|min| !SCALE_MIN_RANGE.contains(&min))
    {
        return Err(out_of_range(
            format!("{prefix}.scale_min_c"),
            f64::from(*SCALE_MIN_RANGE.start()),
            f64::from(*SCALE_MIN_RANGE.end()),
        ));
    }
    if item
        .scale_max_c
        .is_some_and(|max| !SCALE_MAX_RANGE.contains(&max))
    {
        return Err(out_of_range(
            format!("{prefix}.scale_max_c"),
            f64::from(*SCALE_MAX_RANGE.start()),
            f64::from(*SCALE_MAX_RANGE.end()),
        ));
    }
    if scale_span_is_wide_enough(item.scale_min_c, item.scale_max_c) {
        Ok(())
    } else {
        Err(invalid_value(format!("{prefix}.scale_max_c")))
    }
}

/// The `unit` member: only network indicators have one, and it is `auto`, `kib`, `mib` or `bit`.
fn validate_unit(
    item: &IndicatorSetting,
    module: Module,
    prefix: &str,
) -> Result<(), ValidationError> {
    let Some(unit) = &item.unit else {
        return Ok(());
    };
    if module != Module::Net {
        return Err(coded(format!("{prefix}.unit"), "not_supported", None, None));
    }
    if NetUnit::from_member(unit).is_none() {
        return Err(invalid_value(format!("{prefix}.unit")));
    }
    Ok(())
}

fn validate_thresholds(
    def: &IndicatorDef,
    item: &IndicatorSetting,
    prefix: &str,
) -> Result<(), ValidationError> {
    if def.default_warn.is_none() {
        // Modules without thresholds must not carry any.
        if item.warn.is_some() {
            return Err(invalid_value(format!("{prefix}.warn")));
        }
        if item.crit.is_some() {
            return Err(invalid_value(format!("{prefix}.crit")));
        }
        return Ok(());
    }
    let max = f64::from(threshold_max(def));
    let warn = checked_threshold(format!("{prefix}.warn"), item.warn, max)?;
    let crit = checked_threshold(format!("{prefix}.crit"), item.crit, max)?;
    if crit >= warn {
        Ok(())
    } else {
        Err(invalid_value(format!("{prefix}.crit")))
    }
}

fn checked_threshold(field: String, value: Option<f32>, max: f64) -> Result<f32, ValidationError> {
    let Some(value) = value else {
        return Err(invalid_value(field));
    };
    if value.is_nan() {
        return Err(invalid_value(field));
    }
    if !(0.0..=max).contains(&f64::from(value)) {
        return Err(out_of_range(field, 0.0, max));
    }
    Ok(value)
}

fn validate_latency(latency: &LatencySettings) -> Result<(), ValidationError> {
    if latency.target.chars().count() > MAX_TARGET_CHARS {
        return Err(too_long("latency.target", MAX_TARGET_CHARS as f64));
    }
    if !is_valid_target(&latency.target) {
        return Err(invalid_value("latency.target"));
    }
    Ok(())
}

/// The file limit on the write side: the bytes `store` writes are the bytes `load` reads back, and
/// `load` refuses anything above [`MAX_JSON_BYTES`], so a larger file is never written.
fn validate_file_size(settings: &Settings) -> Result<(), ValidationError> {
    let bytes = serde_json::to_vec_pretty(settings).map_err(|_| invalid_value("settings"))?;
    if bytes.len() > MAX_JSON_BYTES {
        return Err(too_long("settings", MAX_JSON_BYTES as f64));
    }
    Ok(())
}

/// The whole number of a JSON value that fits an `i32`, or `None` for any other value (a fraction, a
/// text, a boolean, a number out of the `i32` range).
fn whole_i32(value: &Value) -> Option<i32> {
    let number = value.as_f64()?;
    (number.fract() == 0.0 && number.abs() <= f64::from(i32::MAX)).then_some(number as i32)
}

/// Reads an optional temperature scale bound. A value that is not a whole number reads as absent, so
/// a damaged bound takes its default on load and never fails the file; [`reject_fractions`] refuses
/// the same values in a patch.
fn lenient_whole_number<'de, D: Deserializer<'de>>(
    deserializer: D,
) -> Result<Option<i32>, D::Error> {
    let value = Option::<Value>::deserialize(deserializer)?;
    Ok(value.as_ref().and_then(whole_i32))
}

/// Reads any JSON number as `u32`, saturating: negatives become 0 and huge values `u32::MAX`, so
/// an out-of-range interval is clamped on load and rejected on update instead of failing the file.
fn saturating_u32<'de, D: Deserializer<'de>>(deserializer: D) -> Result<u32, D::Error> {
    let number = f64::deserialize(deserializer)?;
    Ok(number as u32)
}

/// Reads `history_interval_s` as [`saturating_u32`] does, and reads anything that is not a number (null, a text, a
/// boolean, a list) as the default, so a damaged member costs that member and not every setting of the file.
fn lenient_history_interval<'de, D: Deserializer<'de>>(deserializer: D) -> Result<u32, D::Error> {
    let value = Value::deserialize(deserializer)?;
    Ok(value
        .as_f64()
        .map_or(DEFAULT_HISTORY_INTERVAL_S, |number| number as u32))
}

/// Reads `process_rows`. A whole number is kept, saturated to `u32`, so that a value out of 1 to 50 is clamped on
/// load and rejected on update. Any other value (a fraction, a text, a boolean, null) reads as the default, so the
/// load never fails for it.
fn lenient_process_rows<'de, D: Deserializer<'de>>(deserializer: D) -> Result<u32, D::Error> {
    let value = Value::deserialize(deserializer)?;
    Ok(match value.as_f64() {
        Some(number) if number.fract() == 0.0 => number as u32,
        _ => DEFAULT_PROCESS_ROWS,
    })
}

/// Reads `display_mode`. Only the text `"taskbar"` gives the taskbar. Any other value (an unknown text, a
/// number, a boolean, null) reads as the tray, so the load never fails for it and keeps the other members.
fn lenient_display_mode<'de, D: Deserializer<'de>>(
    deserializer: D,
) -> Result<DisplayMode, D::Error> {
    let value = Value::deserialize(deserializer)?;
    Ok(match value.as_str() {
        Some("taskbar") => DisplayMode::Taskbar,
        _ => DisplayMode::Tray,
    })
}

/// Reads `taskbar_position`. Only the text `"left"` gives the left; any other value reads as the right, so
/// the load never fails for it.
fn lenient_taskbar_position<'de, D: Deserializer<'de>>(
    deserializer: D,
) -> Result<TaskbarPosition, D::Error> {
    let value = Value::deserialize(deserializer)?;
    Ok(match value.as_str() {
        Some("left") => TaskbarPosition::Left,
        _ => TaskbarPosition::Right,
    })
}

/// Reads any JSON number as a disk slot. Values outside 0 to 255 become 255, which is no valid
/// slot, so the disk is dropped on load and rejected on update.
fn saturating_slot<'de, D: Deserializer<'de>>(deserializer: D) -> Result<u8, D::Error> {
    let number = f64::deserialize(deserializer)?;
    Ok(if (0.0..=255.0).contains(&number) {
        number as u8
    } else {
        u8::MAX
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn validation_error_json_matches_contract() {
        let error = ValidationError {
            field: "indicators[2].warn".to_string(),
            code: "out_of_range".to_string(),
            min: Some(0.0),
            max: Some(100.0),
        };
        assert_eq!(
            error.to_json(),
            r#"{"field":"indicators[2].warn","code":"out_of_range","min":0,"max":100}"#
        );
    }

    #[test]
    fn validation_error_json_omits_missing_bounds() {
        let error = ValidationError {
            field: "disks".to_string(),
            code: "duplicate".to_string(),
            min: None,
            max: None,
        };
        assert_eq!(error.to_json(), r#"{"field":"disks","code":"duplicate"}"#);
    }

    #[test]
    fn validation_error_json_keeps_fractions() {
        let error = ValidationError {
            field: "example.value".to_string(),
            code: "out_of_range".to_string(),
            min: Some(-90.0),
            max: Some(90.5),
        };
        assert_eq!(
            error.to_json(),
            r#"{"field":"example.value","code":"out_of_range","min":-90,"max":90.5}"#
        );
    }

    #[test]
    fn every_catalog_indicator_keeps_history_by_default() {
        // Owner decision (2026-12-06): every indicator keeps its history while hidden, the disk
        // slots included. Unknown ids get the struct default, which is the same.
        let mut ids: Vec<String> = default_indicator_ids()
            .into_iter()
            .map(str::to_string)
            .collect();
        ids.extend((0..8u8).map(|slot| format!("disk:{slot}")));
        for id in &ids {
            assert!(default_indicator(id).keep_history_hidden, "history of {id}");
        }
        assert!(IndicatorSetting::default().keep_history_hidden);
        assert!(default_indicator("sensors").keep_history_hidden);
    }

    #[test]
    fn a_missing_keep_history_member_reads_as_true_and_an_explicit_false_stays() {
        // The field default comes from the new default, not from bool::default().
        let missing: IndicatorSetting =
            serde_json::from_str(r#"{"id": "tmp"}"#).expect("a partial entry reads");
        assert!(missing.keep_history_hidden);
        let explicit: IndicatorSetting =
            serde_json::from_str(r#"{"id": "tmp", "keep_history_hidden": false}"#)
                .expect("an explicit false reads");
        assert!(!explicit.keep_history_hidden);
    }

    #[test]
    fn merge_patch_follows_rfc_7386_examples() {
        let cases = [
            (json!({"a": "b"}), json!({"a": "c"}), json!({"a": "c"})),
            (
                json!({"a": "b"}),
                json!({"b": "c"}),
                json!({"a": "b", "b": "c"}),
            ),
            (json!({"a": "b"}), json!({"a": null}), json!({})),
            (
                json!({"a": "b", "b": "c"}),
                json!({"a": null}),
                json!({"b": "c"}),
            ),
            (json!({"a": ["b"]}), json!({"a": "c"}), json!({"a": "c"})),
            (json!({"a": "c"}), json!({"a": ["b"]}), json!({"a": ["b"]})),
            (
                json!({"a": {"b": "c"}}),
                json!({"a": {"b": "d", "c": null}}),
                json!({"a": {"b": "d"}}),
            ),
            (
                json!({"a": [{"b": "c"}]}),
                json!({"a": [1]}),
                json!({"a": [1]}),
            ),
            (json!(["a", "b"]), json!(["c", "d"]), json!(["c", "d"])),
            (json!({"a": "b"}), json!(["c"]), json!(["c"])),
            (json!({"a": "foo"}), json!("bar"), json!("bar")),
            (
                json!([1, 2]),
                json!({"a": "b", "c": null}),
                json!({"a": "b"}),
            ),
            (
                json!({}),
                json!({"a": {"bb": {"ccc": null}}}),
                json!({"a": {"bb": {}}}),
            ),
        ];
        for (mut target, patch, expected) in cases {
            merge_patch(&mut target, &patch);
            assert_eq!(target, expected, "patch {patch}");
        }
    }
}
