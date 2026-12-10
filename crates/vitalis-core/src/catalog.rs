//! Static catalog of modules, indicators, metric keys, units and labels.
//!
//! This is the single vocabulary of contracts.md ("Metric catalog"), shared by the core, both
//! shells, `settings.json` and `history.vtr`. Ids, labels, codes and series keys are part of
//! contract version 1, so changing one needs an ADR.

pub use vitalis_sensors::Reason;

/// Module codes (`module` in contracts.md).
#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum Module {
    Cpu,
    Gpu,
    Mem,
    Disk,
    Net,
    Tmp,
}

impl Module {
    /// The module code, for example `"cpu"`.
    pub fn as_str(&self) -> &'static str {
        match self {
            Module::Cpu => "cpu",
            Module::Gpu => "gpu",
            Module::Mem => "mem",
            Module::Disk => "disk",
            Module::Net => "net",
            Module::Tmp => "tmp",
        }
    }

    /// Parses a module code. Returns `None` for any other string, including `"CPU"`.
    #[allow(clippy::should_implement_trait)] // Returns Option by design, not the FromStr Result.
    pub fn from_str(s: &str) -> Option<Module> {
        match s {
            "cpu" => Some(Module::Cpu),
            "gpu" => Some(Module::Gpu),
            "mem" => Some(Module::Mem),
            "disk" => Some(Module::Disk),
            "net" => Some(Module::Net),
            "tmp" => Some(Module::Tmp),
            _ => None,
        }
    }
}

/// Value units (`VtUnit` in contracts.md). The code is the ABI value.
#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum Unit {
    None = 0,
    Percent,
    Bytes,
    BytesPerS,
    Celsius,
    Hertz,
    Watts,
    Rpm,
    Fps,
    Milliseconds,
    Seconds,
}

impl Unit {
    /// The `VtUnit` code (0 to 10).
    pub fn code(self) -> u8 {
        self as u8
    }
}

/// Indicator states (`VtState` in contracts.md). The code is the ABI value.
#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum State {
    Normal = 0,
    Warning,
    Critical,
    Unavailable,
    NoThresholds,
}

impl State {
    /// The `VtState` code (0 to 4).
    pub fn code(self) -> u8 {
        self as u8
    }
}

/// Catalog definition of an indicator, before the user's settings are applied.
#[derive(Debug, Clone, PartialEq)]
pub struct IndicatorDef {
    /// Indicator id, for example `"cpu"` or `"disk:0"`.
    pub id: String,
    /// Module that produces the reading.
    pub module: Module,
    /// Tray label on Windows, before runtime replacement (see `gpu_label` and `disk_default_label`).
    pub label: String,
    /// Visibility in a fresh settings file.
    pub default_visible: bool,
    /// Default warning threshold, `None` for indicators without thresholds.
    pub default_warn: Option<f32>,
    /// Default critical threshold, `None` for indicators without thresholds.
    pub default_crit: Option<f32>,
    /// Unit of the indicator's value.
    pub value_unit: Unit,
}

/// Series key `cpu.user`.
pub const SERIES_CPU_USER: &str = "cpu.user";
/// Series key `cpu.system`.
pub const SERIES_CPU_SYSTEM: &str = "cpu.system";
/// Series key `gpu.fps`.
pub const SERIES_GPU_FPS: &str = "gpu.fps";
/// Series key `mem.used`.
pub const SERIES_MEM_USED: &str = "mem.used";
/// Series key `mem.app`. No longer published: the app row of the Memory panel charts `mem.used`, which holds the same
/// values. The key stays listed so that a history file written by an earlier version keeps its series.
pub const SERIES_MEM_APP: &str = "mem.app";
/// Series key `mem.compressed` (macOS; Windows uses `mem.cached`).
pub const SERIES_MEM_COMPRESSED: &str = "mem.compressed";
/// Series key `mem.cached` (Windows; macOS uses `mem.compressed`).
pub const SERIES_MEM_CACHED: &str = "mem.cached";
/// Series key `mem.wired` (macOS; Windows uses `mem.commit`).
pub const SERIES_MEM_WIRED: &str = "mem.wired";
/// Series key `mem.commit` (Windows; macOS uses `mem.wired`).
pub const SERIES_MEM_COMMIT: &str = "mem.commit";
/// Series key `net.rx`.
pub const SERIES_NET_RX: &str = "net.rx";
/// Series key `net.tx`.
pub const SERIES_NET_TX: &str = "net.tx";
/// Series key `net.latency`.
pub const SERIES_NET_LATENCY: &str = "net.latency";
/// Series key `tmp.max`. On Windows the value is the processor temperature when the sensor has one (AMD Tctl or
/// Intel package, read in elevated mode, ADR 0018), else the hottest zone. macOS sets no processor temperature, so
/// there the value is always the hottest zone.
pub const SERIES_TMP_MAX: &str = "tmp.max";

/// Series key `cpu.freq`: the clock of all cores, in hertz, where the platform reports no core classes.
pub const SERIES_CPU_FREQ: &str = "cpu.freq";
/// Series key `cpu.freq.p`: the clock of the performance cores, in hertz.
pub const SERIES_CPU_FREQ_P: &str = "cpu.freq.p";
/// Series key `cpu.freq.e`: the clock of the efficiency cores, in hertz.
pub const SERIES_CPU_FREQ_E: &str = "cpu.freq.e";
/// Series key `cpu.class.p`: the usage of the performance cores, in percent.
pub const SERIES_CPU_CLASS_P: &str = "cpu.class.p";
/// Series key `cpu.class.e`: the usage of the efficiency cores, in percent.
pub const SERIES_CPU_CLASS_E: &str = "cpu.class.e";
/// Series key `mem.free`, in percent of the total memory.
pub const SERIES_MEM_FREE: &str = "mem.free";
/// Series key `mem.swap`, in percent of the swap total.
pub const SERIES_MEM_SWAP: &str = "mem.swap";
/// Series key `mem.temp`, the memory temperature in degrees Celsius.
pub const SERIES_MEM_TEMP: &str = "mem.temp";
/// Series key `mem.pressure` (macOS), in percent.
pub const SERIES_MEM_PRESSURE: &str = "mem.pressure";
/// Series key `net.wifi_temp` (macOS), the Wi-Fi chip temperature in degrees Celsius.
pub const SERIES_NET_WIFI_TEMP: &str = "net.wifi_temp";
/// Series key `pwr.total`, the sum of the power rails in watts.
pub const SERIES_PWR_TOTAL: &str = "pwr.total";
/// Series key `pwr.system`, the whole-system power in watts.
pub const SERIES_PWR_SYSTEM: &str = "pwr.system";

/// Catalog definition of an indicator id, or `None` for an unknown id.
/// Accepts `disk:0` to `disk:7` as well as the fixed ids of contracts.md.
pub fn indicator(id: &str) -> Option<IndicatorDef> {
    if let Some(slot) = id.strip_prefix("disk:") {
        // Exactly one digit from 0 to 7: "disk:", "disk:01", "disk:+1" and "disk:8" are unknown.
        let is_slot = slot.len() == 1 && matches!(slot.as_bytes()[0], b'0'..=b'7');
        if !is_slot {
            return None;
        }
        return Some(IndicatorDef {
            id: id.to_string(),
            module: Module::Disk,
            // Catalog label; the shell replaces it with disk_default_label or the user's label.
            label: "SSD".to_string(),
            default_visible: slot == "0",
            default_warn: Some(70.0),
            default_crit: Some(90.0),
            value_unit: Unit::Percent,
        });
    }
    let (module, label, default_visible, default_warn, default_crit, value_unit) = match id {
        "cpu" => (
            Module::Cpu,
            "CPU",
            true,
            Some(70.0),
            Some(90.0),
            Unit::Percent,
        ),
        "gpu" => (
            Module::Gpu,
            "GPU",
            true,
            Some(70.0),
            Some(90.0),
            Unit::Percent,
        ),
        "gtp" => (
            Module::Gpu,
            "GTP",
            false,
            Some(80.0),
            Some(90.0),
            Unit::Celsius,
        ),
        "vram" => (
            Module::Gpu,
            "VRAM",
            false,
            Some(70.0),
            Some(90.0),
            Unit::Percent,
        ),
        "mem" => (
            Module::Mem,
            "MEM",
            true,
            Some(70.0),
            Some(90.0),
            Unit::Percent,
        ),
        // Windows tray labels (the macOS menu bar is unaffected). The shell draws the arrow for
        // the direction and puts the unit letter in the number row, so the label is plain text.
        "net.down" => (Module::Net, "DN", true, None, None, Unit::BytesPerS),
        "net.up" => (Module::Net, "UP", true, None, None, Unit::BytesPerS),
        "tmp" => (
            Module::Tmp,
            "TMP",
            false,
            Some(80.0),
            Some(95.0),
            Unit::Celsius,
        ),
        _ => return None,
    };
    Some(IndicatorDef {
        id: id.to_string(),
        module,
        label: label.to_string(),
        default_visible,
        default_warn,
        default_crit,
        value_unit,
    })
}

/// Default display order of the indicators (settings `indicators` before the user changes it).
/// It includes indicators hidden by default, such as `gtp`.
pub fn default_indicator_ids() -> Vec<&'static str> {
    vec![
        "cpu", "gpu", "gtp", "vram", "mem", "disk:0", "net.down", "net.up", "tmp",
    ]
}

/// `true` when `id` is a catalog indicator id.
pub fn is_valid_indicator_id(id: &str) -> bool {
    indicator(id).is_some()
}

/// Windows display styles, the same for every indicator that has a tray icon.
pub fn windows_styles() -> &'static [&'static str] {
    &["number", "bar", "columns"]
}

/// macOS display styles allowed for a module.
pub fn macos_styles(module: Module) -> &'static [&'static str] {
    // The design preview (components/MenuBarItems/preview.html) lists no entry for GPU:
    // GPU follows CPU. The preview also lacks the temperature chart and ring and the disk ring,
    // which the owner added on 2026-12-08. `columns` is in no module's list.
    match module {
        Module::Cpu | Module::Gpu => &["chart", "bars", "ring", "glyph", "text"],
        Module::Mem => &["chart", "ring", "glyph", "text"],
        Module::Disk => &["read_write", "ring", "glyph", "text"],
        Module::Net => &["chart", "text"],
        Module::Tmp => &["chart", "ring", "glyph", "text"],
    }
}

/// The macOS style of a new indicator of `module`. It is always a member of `macos_styles(module)`.
/// It is not the first member of every list: the temperature keeps `glyph`, its default before
/// `chart` and `ring` were offered.
pub fn macos_default_style(module: Module) -> &'static str {
    match module {
        Module::Cpu | Module::Gpu | Module::Mem | Module::Net => "chart",
        Module::Disk => "read_write",
        Module::Tmp => "glyph",
    }
}

/// `true` when `style` is allowed for the indicator `indicator_id` on macOS.
/// Unknown indicator ids are never allowed.
pub fn is_style_allowed_macos(indicator_id: &str, style: &str) -> bool {
    indicator(indicator_id).is_some_and(|def| macos_styles(def.module).contains(&style))
}

/// Tray label of GPU `slot` in per-GPU mode: `GPU0` to `GPU3`.
pub fn gpu_label(slot: u8) -> String {
    format!("GPU{slot}")
}

/// Default tray label of a disk: `SSD` for the system volume, the drive letter with a colon
/// (`D:`) for a non-system volume with a drive letter, and `SSD` when neither applies.
pub fn disk_default_label(is_system: bool, mount: &str) -> String {
    if is_system {
        return "SSD".to_string();
    }
    let bytes = mount.as_bytes();
    if bytes.len() >= 2 && bytes[0].is_ascii_alphabetic() && bytes[1] == b':' {
        return format!("{}:", char::from(bytes[0]).to_ascii_uppercase());
    }
    "SSD".to_string()
}

/// History key of a GPU series, `gpu.<n>.<field>`; `field` is `usage`, `vram`, `temp`, `clock`,
/// `power` or `fan`.
pub fn series_gpu(slot: u8, field: &str) -> String {
    debug_assert!(slot < 4, "GPU slot must be 0 to 3");
    format!("gpu.{slot}.{field}")
}

/// History key of a disk series, `disk.<id>.<field>`; `field` is `used`, `read`, `write` or `temp`.
/// `id` is the volume id as the sensor gives it, and goes through [`series_disk_id`].
pub fn series_disk(id: &str, field: &str) -> String {
    format!("disk.{}.{field}", series_disk_id(id))
}

/// The form of a volume id that is part of a series key. The id can be the fallback `mount:<path>`, and a path can
/// hold any character. The history query splits its list on commas, so each `,` becomes `_`, and so does each control
/// character, which a key must not hold. An id without either is returned as it is.
pub fn series_disk_id(id: &str) -> std::borrow::Cow<'_, str> {
    if !id.chars().any(|c| c == ',' || c.is_control()) {
        return std::borrow::Cow::Borrowed(id);
    }
    std::borrow::Cow::Owned(
        id.chars()
            .map(|c| if c == ',' || c.is_control() { '_' } else { c })
            .collect(),
    )
}

/// History key of a temperature zone, `tmp.zone.<label>`. `label` is already sanitized with
/// [`crate::history_rows::LabelSet`].
pub fn series_tmp_zone(label: &str) -> String {
    format!("tmp.zone.{label}")
}

/// History key of a fan, `fan.<label>`. `label` is already sanitized.
pub fn series_fan(label: &str) -> String {
    format!("fan.{label}")
}

/// History key of a power rail, `pwr.<label>`. `label` is already sanitized.
pub fn series_pwr(label: &str) -> String {
    format!("pwr.{label}")
}

/// The unit in which the history of series `key` is stored, or `None` for a key that names no
/// known series. Memory series store a percentage of their total, and clocks store hertz.
pub fn series_unit(key: &str) -> Option<Unit> {
    let unit = match key {
        SERIES_CPU_USER | SERIES_CPU_SYSTEM | SERIES_CPU_CLASS_P | SERIES_CPU_CLASS_E => {
            Unit::Percent
        }
        SERIES_CPU_FREQ | SERIES_CPU_FREQ_P | SERIES_CPU_FREQ_E => Unit::Hertz,
        SERIES_GPU_FPS => Unit::Fps,
        SERIES_NET_RX | SERIES_NET_TX => Unit::BytesPerS,
        SERIES_NET_LATENCY => Unit::Milliseconds,
        SERIES_NET_WIFI_TEMP | SERIES_MEM_TEMP | SERIES_TMP_MAX => Unit::Celsius,
        SERIES_PWR_TOTAL | SERIES_PWR_SYSTEM => Unit::Watts,
        _ => return series_unit_by_prefix(key),
    };
    Some(unit)
}

/// [`series_unit`] for the families that have a prefix: `mem.*`, `gpu.<n>.*`, `disk.<id>.*`,
/// `tmp.zone.*`, `fan.*` and `pwr.*`.
fn series_unit_by_prefix(key: &str) -> Option<Unit> {
    if key.starts_with("mem.") {
        return Some(Unit::Percent);
    }
    if let Some(rest) = key.strip_prefix("gpu.") {
        let (slot, field) = rest.split_once('.')?;
        if slot.is_empty() || !slot.bytes().all(|byte| byte.is_ascii_digit()) {
            return None;
        }
        return match field {
            "usage" | "vram" => Some(Unit::Percent),
            "temp" => Some(Unit::Celsius),
            "clock" => Some(Unit::Hertz),
            "power" => Some(Unit::Watts),
            "fan" => Some(Unit::Rpm),
            _ => None,
        };
    }
    if let Some(rest) = key.strip_prefix("disk.") {
        // The volume id may hold dots, so the field is the part after the last one.
        let (_, field) = rest.rsplit_once('.')?;
        return match field {
            "used" => Some(Unit::Percent),
            "read" | "write" => Some(Unit::BytesPerS),
            "temp" => Some(Unit::Celsius),
            _ => None,
        };
    }
    if key.strip_prefix("tmp.zone.").is_some_and(|l| !l.is_empty()) {
        return Some(Unit::Celsius);
    }
    if key.strip_prefix("fan.").is_some_and(|l| !l.is_empty()) {
        return Some(Unit::Rpm);
    }
    if key.strip_prefix("pwr.").is_some_and(|l| !l.is_empty()) {
        return Some(Unit::Watts);
    }
    None
}

/// The static series keys that the history of panel readings adds to [`all_static_series`]. They
/// are listed apart because they are published only when their reading is sampled.
pub fn all_panel_static_series() -> Vec<&'static str> {
    vec![
        SERIES_CPU_FREQ,
        SERIES_CPU_FREQ_P,
        SERIES_CPU_FREQ_E,
        SERIES_CPU_CLASS_P,
        SERIES_CPU_CLASS_E,
        SERIES_MEM_FREE,
        SERIES_MEM_SWAP,
        SERIES_MEM_TEMP,
        SERIES_MEM_PRESSURE,
        SERIES_NET_WIFI_TEMP,
        SERIES_PWR_TOTAL,
        SERIES_PWR_SYSTEM,
    ]
}

/// Every series key without a per-GPU or per-disk part, including both the macOS and the
/// Windows memory keys.
pub fn all_static_series() -> Vec<&'static str> {
    vec![
        SERIES_CPU_USER,
        SERIES_CPU_SYSTEM,
        SERIES_GPU_FPS,
        SERIES_MEM_USED,
        SERIES_MEM_APP,
        SERIES_MEM_COMPRESSED,
        SERIES_MEM_CACHED,
        SERIES_MEM_WIRED,
        SERIES_MEM_COMMIT,
        SERIES_NET_RX,
        SERIES_NET_TX,
        SERIES_NET_LATENCY,
        SERIES_TMP_MAX,
    ]
}

#[cfg(test)]
mod tests {
    use super::*;

    /// One row of the indicator table in contracts.md: id, module, label, default visible,
    /// default warn, default crit, value unit.
    type Row = (
        &'static str,
        Module,
        &'static str,
        bool,
        Option<f32>,
        Option<f32>,
        Unit,
    );

    const CONTRACT_ROWS: &[Row] = &[
        (
            "cpu",
            Module::Cpu,
            "CPU",
            true,
            Some(70.0),
            Some(90.0),
            Unit::Percent,
        ),
        (
            "gpu",
            Module::Gpu,
            "GPU",
            true,
            Some(70.0),
            Some(90.0),
            Unit::Percent,
        ),
        (
            "gtp",
            Module::Gpu,
            "GTP",
            false,
            Some(80.0),
            Some(90.0),
            Unit::Celsius,
        ),
        (
            "vram",
            Module::Gpu,
            "VRAM",
            false,
            Some(70.0),
            Some(90.0),
            Unit::Percent,
        ),
        (
            "mem",
            Module::Mem,
            "MEM",
            true,
            Some(70.0),
            Some(90.0),
            Unit::Percent,
        ),
        (
            "net.down",
            Module::Net,
            "DN",
            true,
            None,
            None,
            Unit::BytesPerS,
        ),
        (
            "net.up",
            Module::Net,
            "UP",
            true,
            None,
            None,
            Unit::BytesPerS,
        ),
        (
            "tmp",
            Module::Tmp,
            "TMP",
            false,
            Some(80.0),
            Some(95.0),
            Unit::Celsius,
        ),
    ];

    const ALL_MODULES: [Module; 6] = [
        Module::Cpu,
        Module::Gpu,
        Module::Mem,
        Module::Disk,
        Module::Net,
        Module::Tmp,
    ];

    /// Asserts that `macos_styles(module)` contains exactly the expected styles.
    fn assert_macos_styles(module: Module, expected: &[&str]) {
        let actual = macos_styles(module);
        assert_eq!(actual.len(), expected.len(), "style count for {module:?}");
        for style in expected {
            assert!(
                actual.iter().any(|allowed| allowed == style),
                "{module:?} must allow {style}"
            );
        }
    }

    #[test]
    fn indicator_table_matches_contract() {
        for &(id, module, label, visible, warn, crit, unit) in CONTRACT_ROWS {
            let def = indicator(id).unwrap_or_else(|| panic!("missing indicator {id}"));
            assert_eq!(def.id, id);
            assert_eq!(def.module, module, "module of {id}");
            assert_eq!(def.label, label, "label of {id}");
            assert_eq!(def.default_visible, visible, "default visibility of {id}");
            assert_eq!(def.default_warn, warn, "default warn of {id}");
            assert_eq!(def.default_crit, crit, "default crit of {id}");
            assert_eq!(def.value_unit, unit, "value unit of {id}");
        }
    }

    #[test]
    fn removed_battery_is_not_a_catalog_indicator() {
        // The battery indicator was removed by owner decision (2026-12-06): Windows and macOS have a native one.
        // `bat` is an unknown id now, so no settings entry, source or series belongs to it.
        assert!(indicator("bat").is_none());
        assert!(!default_indicator_ids().contains(&"bat"));
        assert!(!all_static_series()
            .iter()
            .any(|key| key.starts_with("bat.")));
        assert!(Module::from_str("bat").is_none());
    }

    #[test]
    fn network_labels_are_dn_and_up_in_ascii() {
        // The direction is carried by the id. The shell draws the arrow, so the label has no arrow
        // character; the unit letter is not part of the label either (it is `unit_letter`).
        for (id, expected) in [("net.down", "DN"), ("net.up", "UP")] {
            let def = indicator(id).unwrap_or_else(|| panic!("missing indicator {id}"));
            assert_eq!(def.label, expected, "label of {id}");
            assert!(def.label.is_ascii(), "label of {id} must be ASCII");
        }
    }

    #[test]
    fn disk_slots_zero_to_seven() {
        for slot in 0..8u8 {
            let id = format!("disk:{slot}");
            let def = indicator(&id).unwrap_or_else(|| panic!("missing {id}"));
            assert_eq!(def.id, id);
            assert_eq!(def.module, Module::Disk, "module of {id}");
            assert_eq!(def.label, "SSD", "label of {id}");
            assert_eq!(def.default_visible, slot == 0, "default visibility of {id}");
            assert_eq!(def.default_warn, Some(70.0), "default warn of {id}");
            assert_eq!(def.default_crit, Some(90.0), "default crit of {id}");
            assert_eq!(def.value_unit, Unit::Percent, "value unit of {id}");
        }
        for id in [
            "disk:8", "disk:9", "disk:", "disk:-1", "disk:+1", "disk:01", "disk:a", "disk",
        ] {
            assert!(indicator(id).is_none(), "{id} must be unknown");
            assert!(!is_valid_indicator_id(id), "{id} must be invalid");
        }
    }

    #[test]
    fn disk_default_label_rule() {
        assert_eq!(disk_default_label(true, "C:\\"), "SSD");
        assert_eq!(disk_default_label(true, "/"), "SSD");
        assert_eq!(disk_default_label(false, "D:\\"), "D:");
        assert_eq!(disk_default_label(false, "e:\\"), "E:");
        assert_eq!(disk_default_label(false, "/Volumes/Data"), "SSD");
        assert_eq!(disk_default_label(false, ""), "SSD");
    }

    #[test]
    fn gpu_labels_are_gpu0_to_gpu3() {
        assert_eq!(gpu_label(0), "GPU0");
        assert_eq!(gpu_label(1), "GPU1");
        assert_eq!(gpu_label(2), "GPU2");
        assert_eq!(gpu_label(3), "GPU3");
    }

    #[test]
    fn default_order_and_validity() {
        assert_eq!(
            default_indicator_ids(),
            ["cpu", "gpu", "gtp", "vram", "mem", "disk:0", "net.down", "net.up", "tmp"]
        );
        for id in default_indicator_ids() {
            assert!(is_valid_indicator_id(id), "{id} must be valid");
        }
        for id in [
            "", "CPU", "gpu0", "gpu.0", "net", "net.rx", "sensors", "bat",
        ] {
            assert!(!is_valid_indicator_id(id), "{id} must be invalid");
        }
    }

    #[test]
    fn windows_styles_are_number_bar_columns() {
        assert_eq!(windows_styles(), ["number", "bar", "columns"]);
    }

    #[test]
    fn macos_styles_per_module() {
        assert_macos_styles(Module::Cpu, &["chart", "bars", "ring", "glyph", "text"]);
        assert_macos_styles(Module::Gpu, &["chart", "bars", "ring", "glyph", "text"]);
        assert_macos_styles(Module::Mem, &["chart", "ring", "glyph", "text"]);
        assert_macos_styles(Module::Disk, &["read_write", "ring", "glyph", "text"]);
        assert_macos_styles(Module::Net, &["chart", "text"]);
        assert_macos_styles(Module::Tmp, &["chart", "ring", "glyph", "text"]);
        for module in ALL_MODULES {
            assert!(
                !macos_styles(module).contains(&"columns"),
                "columns is not a macOS style of {module:?}"
            );
        }
    }

    #[test]
    fn macos_defaults_are_members_of_their_lists() {
        // Temperature keeps `glyph`, its default before `chart` and `ring` were offered, although
        // `chart` now comes first in its list.
        for (module, expected) in [
            (Module::Cpu, "chart"),
            (Module::Gpu, "chart"),
            (Module::Mem, "chart"),
            (Module::Disk, "read_write"),
            (Module::Net, "chart"),
            (Module::Tmp, "glyph"),
        ] {
            assert_eq!(
                macos_default_style(module),
                expected,
                "default of {module:?}"
            );
            assert!(
                macos_styles(module).contains(&expected),
                "{expected} must be a style of {module:?}"
            );
        }
    }

    #[test]
    fn macos_style_check_uses_the_indicator_module() {
        assert!(is_style_allowed_macos("cpu", "chart"));
        assert!(!is_style_allowed_macos("cpu", "read_write"));
        assert!(!is_style_allowed_macos("cpu", "columns"));
        assert!(is_style_allowed_macos("disk:0", "read_write"));
        assert!(is_style_allowed_macos("disk:7", "read_write"));
        assert!(
            is_style_allowed_macos("disk:0", "ring"),
            "the SSD offers the ring"
        );
        assert!(
            !is_style_allowed_macos("disk:0", "bars"),
            "the SSD no longer offers bars"
        );
        assert!(is_style_allowed_macos("mem", "chart"));
        assert!(
            !is_style_allowed_macos("mem", "bars"),
            "the memory no longer offers bars"
        );
        assert!(
            is_style_allowed_macos("tmp", "chart"),
            "the temperature offers the chart"
        );
        assert!(
            is_style_allowed_macos("tmp", "ring"),
            "the temperature offers the ring"
        );
        assert!(is_style_allowed_macos("tmp", "glyph"));
        assert!(is_style_allowed_macos("net.down", "chart"));
        assert!(is_style_allowed_macos("net.up", "text"));
        assert!(!is_style_allowed_macos("net.up", "ring"));
        assert!(
            !is_style_allowed_macos("bat", "ring"),
            "bat is an unknown id"
        );
        assert!(!is_style_allowed_macos("nope", "text"));
    }

    #[test]
    fn module_codes_round_trip() {
        let codes = [
            (Module::Cpu, "cpu"),
            (Module::Gpu, "gpu"),
            (Module::Mem, "mem"),
            (Module::Disk, "disk"),
            (Module::Net, "net"),
            (Module::Tmp, "tmp"),
        ];
        for (module, code) in codes {
            assert_eq!(module.as_str(), code);
            assert_eq!(Module::from_str(code), Some(module));
        }
        for bad in ["", "CPU", "gpu0", "sensors", "battery", "bat"] {
            assert_eq!(Module::from_str(bad), None, "{bad} must be unknown");
        }
    }

    #[test]
    fn unit_codes_match_vt_unit() {
        let expected = [
            (Unit::None, 0),
            (Unit::Percent, 1),
            (Unit::Bytes, 2),
            (Unit::BytesPerS, 3),
            (Unit::Celsius, 4),
            (Unit::Hertz, 5),
            (Unit::Watts, 6),
            (Unit::Rpm, 7),
            (Unit::Fps, 8),
            (Unit::Milliseconds, 9),
            (Unit::Seconds, 10),
        ];
        for (unit, code) in expected {
            assert_eq!(unit.code(), code, "code of {unit:?}");
        }
    }

    #[test]
    fn state_codes_match_vt_state() {
        let expected = [
            (State::Normal, 0),
            (State::Warning, 1),
            (State::Critical, 2),
            (State::Unavailable, 3),
            (State::NoThresholds, 4),
        ];
        for (state, code) in expected {
            assert_eq!(state.code(), code, "code of {state:?}");
        }
    }

    #[test]
    fn reason_codes_follow_contract_order() {
        // contracts.md order: no_hardware, no_sensor, needs_perf_log_users, unsupported_os,
        // disk_disconnected, offline, not_configured, driver_missing_field, needs_elevation.
        let expected = [
            Reason::NoHardware,
            Reason::NoSensor,
            Reason::NeedsPerfLogUsers,
            Reason::UnsupportedOs,
            Reason::DiskDisconnected,
            Reason::Offline,
            Reason::NotConfigured,
            Reason::DriverMissingField,
            Reason::NeedsElevation,
        ];
        for (index, reason) in expected.iter().enumerate() {
            assert_eq!(reason.code(), index as u8 + 1, "code of {reason:?}");
        }
    }

    #[test]
    fn static_series_keys_match_contract() {
        assert_eq!(SERIES_CPU_USER, "cpu.user");
        assert_eq!(SERIES_CPU_SYSTEM, "cpu.system");
        assert_eq!(SERIES_GPU_FPS, "gpu.fps");
        assert_eq!(SERIES_MEM_USED, "mem.used");
        assert_eq!(SERIES_MEM_APP, "mem.app");
        assert_eq!(SERIES_MEM_COMPRESSED, "mem.compressed");
        assert_eq!(SERIES_MEM_CACHED, "mem.cached");
        assert_eq!(SERIES_MEM_WIRED, "mem.wired");
        assert_eq!(SERIES_MEM_COMMIT, "mem.commit");
        assert_eq!(SERIES_NET_RX, "net.rx");
        assert_eq!(SERIES_NET_TX, "net.tx");
        assert_eq!(SERIES_NET_LATENCY, "net.latency");
        assert_eq!(SERIES_TMP_MAX, "tmp.max");

        let mut expected = [
            "cpu.user",
            "cpu.system",
            "gpu.fps",
            "mem.used",
            "mem.app",
            "mem.compressed",
            "mem.cached",
            "mem.wired",
            "mem.commit",
            "net.rx",
            "net.tx",
            "net.latency",
            "tmp.max",
        ];
        expected.sort_unstable();
        let mut actual = all_static_series();
        actual.sort_unstable();
        assert_eq!(actual, expected);
    }

    #[test]
    fn dynamic_series_keys() {
        assert_eq!(series_gpu(0, "usage"), "gpu.0.usage");
        assert_eq!(series_gpu(1, "vram"), "gpu.1.vram");
        assert_eq!(series_gpu(3, "temp"), "gpu.3.temp");
        assert_eq!(series_disk("d7", "used"), "disk.d7.used");
        assert_eq!(series_disk("d7", "read"), "disk.d7.read");
        assert_eq!(series_disk("d7", "write"), "disk.d7.write");
    }

    #[test]
    fn panel_series_keys_match_contract() {
        assert_eq!(SERIES_CPU_FREQ, "cpu.freq");
        assert_eq!(SERIES_CPU_FREQ_P, "cpu.freq.p");
        assert_eq!(SERIES_CPU_FREQ_E, "cpu.freq.e");
        assert_eq!(SERIES_CPU_CLASS_P, "cpu.class.p");
        assert_eq!(SERIES_CPU_CLASS_E, "cpu.class.e");
        assert_eq!(SERIES_MEM_FREE, "mem.free");
        assert_eq!(SERIES_MEM_SWAP, "mem.swap");
        assert_eq!(SERIES_MEM_TEMP, "mem.temp");
        assert_eq!(SERIES_MEM_PRESSURE, "mem.pressure");
        assert_eq!(SERIES_NET_WIFI_TEMP, "net.wifi_temp");
        assert_eq!(SERIES_PWR_TOTAL, "pwr.total");
        assert_eq!(SERIES_PWR_SYSTEM, "pwr.system");
        assert_eq!(all_panel_static_series().len(), 12);
        // Nothing here repeats a key of the older list.
        let older = all_static_series();
        assert!(all_panel_static_series()
            .iter()
            .all(|key| !older.contains(key)));
    }

    #[test]
    fn panel_dynamic_series_keys() {
        assert_eq!(series_gpu(0, "clock"), "gpu.0.clock");
        assert_eq!(series_gpu(2, "power"), "gpu.2.power");
        assert_eq!(series_gpu(1, "fan"), "gpu.1.fan");
        assert_eq!(series_disk("d7", "temp"), "disk.d7.temp");
        assert_eq!(series_tmp_zone("CPU Package"), "tmp.zone.CPU Package");
        assert_eq!(series_fan("Fan#2"), "fan.Fan#2");
        assert_eq!(series_pwr("CPU"), "pwr.CPU");
    }

    #[test]
    fn every_series_key_has_its_unit() {
        let hertz = [SERIES_CPU_FREQ, SERIES_CPU_FREQ_P, SERIES_CPU_FREQ_E];
        for key in hertz {
            assert_eq!(series_unit(key), Some(Unit::Hertz), "unit of {key}");
        }
        let percent = [
            SERIES_CPU_USER,
            SERIES_CPU_SYSTEM,
            SERIES_CPU_CLASS_P,
            SERIES_CPU_CLASS_E,
            SERIES_MEM_USED,
            SERIES_MEM_APP,
            SERIES_MEM_COMPRESSED,
            SERIES_MEM_CACHED,
            SERIES_MEM_WIRED,
            SERIES_MEM_COMMIT,
            SERIES_MEM_FREE,
            SERIES_MEM_SWAP,
            SERIES_MEM_PRESSURE,
        ];
        for key in percent {
            assert_eq!(series_unit(key), Some(Unit::Percent), "unit of {key}");
        }
        let celsius = [SERIES_TMP_MAX, SERIES_MEM_TEMP, SERIES_NET_WIFI_TEMP];
        for key in celsius {
            assert_eq!(series_unit(key), Some(Unit::Celsius), "unit of {key}");
        }
        assert_eq!(series_unit(SERIES_PWR_TOTAL), Some(Unit::Watts));
        assert_eq!(series_unit(SERIES_PWR_SYSTEM), Some(Unit::Watts));
        assert_eq!(series_unit(SERIES_GPU_FPS), Some(Unit::Fps));
        assert_eq!(series_unit(SERIES_NET_RX), Some(Unit::BytesPerS));
        assert_eq!(series_unit(SERIES_NET_TX), Some(Unit::BytesPerS));
        assert_eq!(series_unit(SERIES_NET_LATENCY), Some(Unit::Milliseconds));
        // Every key of both static lists has a unit.
        for key in all_static_series()
            .into_iter()
            .chain(all_panel_static_series())
        {
            assert!(series_unit(key).is_some(), "unit of {key}");
        }
    }

    #[test]
    fn dynamic_series_units() {
        assert_eq!(series_unit(&series_gpu(0, "usage")), Some(Unit::Percent));
        assert_eq!(series_unit(&series_gpu(0, "vram")), Some(Unit::Percent));
        assert_eq!(series_unit(&series_gpu(0, "temp")), Some(Unit::Celsius));
        assert_eq!(series_unit(&series_gpu(0, "clock")), Some(Unit::Hertz));
        assert_eq!(series_unit(&series_gpu(0, "power")), Some(Unit::Watts));
        assert_eq!(series_unit(&series_gpu(0, "fan")), Some(Unit::Rpm));
        assert_eq!(series_unit(&series_disk("d7", "used")), Some(Unit::Percent));
        assert_eq!(
            series_unit(&series_disk("d7", "read")),
            Some(Unit::BytesPerS)
        );
        assert_eq!(
            series_unit(&series_disk("d7", "write")),
            Some(Unit::BytesPerS)
        );
        assert_eq!(
            series_unit(&series_disk("d.7", "temp")),
            Some(Unit::Celsius)
        );
        assert_eq!(series_unit(&series_tmp_zone("PCH")), Some(Unit::Celsius));
        assert_eq!(series_unit(&series_fan("Fan 1")), Some(Unit::Rpm));
        assert_eq!(series_unit(&series_pwr("CPU")), Some(Unit::Watts));
    }

    #[test]
    fn unknown_keys_have_no_unit() {
        for key in [
            "",
            "cpu.usage",
            "cpu.class.x",
            "gpu.x.usage",
            "gpu.0.bogus",
            "gpu.0",
            "disk.d7",
            "disk.d7.bogus",
            "tmp.zone.",
            "fan.",
            "pwr.",
            "tmp.bogus",
        ] {
            assert_eq!(series_unit(key), None, "unit of {key:?}");
        }
    }
}
