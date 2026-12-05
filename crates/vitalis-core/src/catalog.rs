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
    Bat,
    Weather,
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
            Module::Bat => "bat",
            Module::Weather => "weather",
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
            "bat" => Some(Module::Bat),
            "weather" => Some(Module::Weather),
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
    /// Visibility in a fresh settings file. Battery is visible by default only when a battery exists;
    /// the shell applies that condition.
    pub default_visible: bool,
    /// Default warning threshold, `None` for indicators without thresholds.
    pub default_warn: Option<f32>,
    /// Default critical threshold, `None` for indicators without thresholds.
    pub default_crit: Option<f32>,
    /// `true` when lower values are worse (battery charge): thresholds are "at or below".
    pub inverted: bool,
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
/// Series key `mem.app`.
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
/// Series key `tmp.max`.
pub const SERIES_TMP_MAX: &str = "tmp.max";
/// Series key `bat.charge`.
pub const SERIES_BAT_CHARGE: &str = "bat.charge";
/// Series key `weather.temp`.
pub const SERIES_WEATHER_TEMP: &str = "weather.temp";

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
            inverted: false,
            value_unit: Unit::Percent,
        });
    }
    let (module, label, default_visible, default_warn, default_crit, inverted, value_unit) =
        match id {
            "cpu" => (
                Module::Cpu,
                "CPU",
                true,
                Some(70.0),
                Some(90.0),
                false,
                Unit::Percent,
            ),
            "gpu" => (
                Module::Gpu,
                "GPU",
                true,
                Some(70.0),
                Some(90.0),
                false,
                Unit::Percent,
            ),
            "gtp" => (
                Module::Gpu,
                "GTP",
                false,
                Some(80.0),
                Some(90.0),
                false,
                Unit::Celsius,
            ),
            "vram" => (
                Module::Gpu,
                "VRAM",
                false,
                Some(70.0),
                Some(90.0),
                false,
                Unit::Percent,
            ),
            "mem" => (
                Module::Mem,
                "MEM",
                true,
                Some(70.0),
                Some(90.0),
                false,
                Unit::Percent,
            ),
            "net.down" => (Module::Net, "↓", true, None, None, false, Unit::BytesPerS),
            "net.up" => (Module::Net, "↑", true, None, None, false, Unit::BytesPerS),
            "tmp" => (
                Module::Tmp,
                "TMP",
                false,
                Some(80.0),
                Some(95.0),
                false,
                Unit::Celsius,
            ),
            "bat" => (
                Module::Bat,
                "BAT",
                true,
                Some(20.0),
                Some(10.0),
                true,
                Unit::Percent,
            ),
            "weather" => (
                Module::Weather,
                "EXT",
                false,
                None,
                None,
                false,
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
        inverted,
        value_unit,
    })
}

/// Default display order of the indicators (settings `indicators` before the user changes it).
/// It includes indicators hidden by default, such as `gtp`.
pub fn default_indicator_ids() -> Vec<&'static str> {
    vec![
        "cpu", "gpu", "gtp", "vram", "mem", "disk:0", "net.down", "net.up", "tmp", "bat", "weather",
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
    // The design preview (components/MenuBarItems/preview.html) lists no entry for GPU or weather:
    // GPU follows CPU and weather follows TMP. `columns` is in no module's list.
    match module {
        Module::Cpu | Module::Gpu => &["chart", "bars", "ring", "glyph", "text"],
        Module::Mem => &["bars", "ring", "glyph", "text"],
        Module::Disk => &["read_write", "bars", "glyph", "text"],
        Module::Net => &["chart", "text"],
        Module::Tmp | Module::Weather => &["glyph", "text"],
        Module::Bat => &["ring", "glyph", "text"],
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

/// History key of a GPU series, `gpu.<n>.<field>`; `field` is `usage`, `vram` or `temp`.
pub fn series_gpu(slot: u8, field: &str) -> String {
    debug_assert!(slot < 4, "GPU slot must be 0 to 3");
    format!("gpu.{slot}.{field}")
}

/// History key of a disk series, `disk.<id>.<field>`; `field` is `used`, `read` or `write`.
pub fn series_disk(id: &str, field: &str) -> String {
    format!("disk.{id}.{field}")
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
        SERIES_BAT_CHARGE,
        SERIES_WEATHER_TEMP,
    ]
}

#[cfg(test)]
mod tests {
    use super::*;

    /// One row of the indicator table in contracts.md: id, module, label, default visible,
    /// default warn, default crit, inverted, value unit.
    type Row = (
        &'static str,
        Module,
        &'static str,
        bool,
        Option<f32>,
        Option<f32>,
        bool,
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
            false,
            Unit::Percent,
        ),
        (
            "gpu",
            Module::Gpu,
            "GPU",
            true,
            Some(70.0),
            Some(90.0),
            false,
            Unit::Percent,
        ),
        (
            "gtp",
            Module::Gpu,
            "GTP",
            false,
            Some(80.0),
            Some(90.0),
            false,
            Unit::Celsius,
        ),
        (
            "vram",
            Module::Gpu,
            "VRAM",
            false,
            Some(70.0),
            Some(90.0),
            false,
            Unit::Percent,
        ),
        (
            "mem",
            Module::Mem,
            "MEM",
            true,
            Some(70.0),
            Some(90.0),
            false,
            Unit::Percent,
        ),
        (
            "net.down",
            Module::Net,
            "↓",
            true,
            None,
            None,
            false,
            Unit::BytesPerS,
        ),
        (
            "net.up",
            Module::Net,
            "↑",
            true,
            None,
            None,
            false,
            Unit::BytesPerS,
        ),
        (
            "tmp",
            Module::Tmp,
            "TMP",
            false,
            Some(80.0),
            Some(95.0),
            false,
            Unit::Celsius,
        ),
        (
            "bat",
            Module::Bat,
            "BAT",
            true,
            Some(20.0),
            Some(10.0),
            true,
            Unit::Percent,
        ),
        (
            "weather",
            Module::Weather,
            "EXT",
            false,
            None,
            None,
            false,
            Unit::Celsius,
        ),
    ];

    const ALL_MODULES: [Module; 8] = [
        Module::Cpu,
        Module::Gpu,
        Module::Mem,
        Module::Disk,
        Module::Net,
        Module::Tmp,
        Module::Bat,
        Module::Weather,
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
        for &(id, module, label, visible, warn, crit, inverted, unit) in CONTRACT_ROWS {
            let def = indicator(id).unwrap_or_else(|| panic!("missing indicator {id}"));
            assert_eq!(def.id, id);
            assert_eq!(def.module, module, "module of {id}");
            assert_eq!(def.label, label, "label of {id}");
            assert_eq!(def.default_visible, visible, "default visibility of {id}");
            assert_eq!(def.default_warn, warn, "default warn of {id}");
            assert_eq!(def.default_crit, crit, "default crit of {id}");
            assert_eq!(def.inverted, inverted, "inverted flag of {id}");
            assert_eq!(def.value_unit, unit, "value unit of {id}");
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
            assert!(!def.inverted, "inverted flag of {id}");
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
            [
                "cpu", "gpu", "gtp", "vram", "mem", "disk:0", "net.down", "net.up", "tmp", "bat",
                "weather",
            ]
        );
        for id in default_indicator_ids() {
            assert!(is_valid_indicator_id(id), "{id} must be valid");
        }
        for id in ["", "CPU", "gpu0", "gpu.0", "net", "net.rx", "sensors"] {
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
        assert_macos_styles(Module::Mem, &["bars", "ring", "glyph", "text"]);
        assert_macos_styles(Module::Disk, &["read_write", "bars", "glyph", "text"]);
        assert_macos_styles(Module::Net, &["chart", "text"]);
        assert_macos_styles(Module::Tmp, &["glyph", "text"]);
        assert_macos_styles(Module::Bat, &["ring", "glyph", "text"]);
        assert_macos_styles(Module::Weather, &["glyph", "text"]);
        for module in ALL_MODULES {
            assert!(
                !macos_styles(module).contains(&"columns"),
                "columns is not a macOS style of {module:?}"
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
        assert!(is_style_allowed_macos("net.down", "chart"));
        assert!(is_style_allowed_macos("net.up", "text"));
        assert!(!is_style_allowed_macos("net.up", "ring"));
        assert!(is_style_allowed_macos("bat", "ring"));
        assert!(!is_style_allowed_macos("bat", "chart"));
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
            (Module::Bat, "bat"),
            (Module::Weather, "weather"),
        ];
        for (module, code) in codes {
            assert_eq!(module.as_str(), code);
            assert_eq!(Module::from_str(code), Some(module));
        }
        for bad in ["", "CPU", "gpu0", "sensors", "battery"] {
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
        // disk_disconnected, offline, not_configured, driver_missing_field.
        let expected = [
            Reason::NoHardware,
            Reason::NoSensor,
            Reason::NeedsPerfLogUsers,
            Reason::UnsupportedOs,
            Reason::DiskDisconnected,
            Reason::Offline,
            Reason::NotConfigured,
            Reason::DriverMissingField,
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
        assert_eq!(SERIES_BAT_CHARGE, "bat.charge");
        assert_eq!(SERIES_WEATHER_TEMP, "weather.temp");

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
            "bat.charge",
            "weather.temp",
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
}
