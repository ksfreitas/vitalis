//! Capability detection: which sensors and optional readings this machine can provide.
//!
//! The resident process turns a [`ProbeResult`] into the JSON of `capabilities.json` (contracts.md,
//! "capabilities.json (Windows)") with [`probe_to_json`] and writes it with [`write_file`]. The
//! settings process reads it back with [`read_file`] or [`parse`]. [`changed`] tells the resident
//! process when a new probe differs enough from the previous one to rewrite the file and raise
//! `VT_FRAME_CAPABILITIES_CHANGED`.

use crate::catalog::{Module, Reason};
use serde::{Deserialize, Deserializer, Serialize};
use std::collections::BTreeMap;
use std::fs;
use std::io::{self, Write};
use std::path::Path;
use std::sync::atomic::{AtomicU64, Ordering};
use vitalis_sensors::{
    GpuInfo, GpuKind, ProbeResult, Sampled, SensorStatus, SensorStatuses, VolumeInfo,
};

/// File name of the capabilities file inside the data directory.
pub const CAPABILITIES_FILE: &str = "capabilities.json";

/// Version of the capabilities file. [`parse`] refuses any other value.
pub const SCHEMA_VERSION: u32 = 1;

/// Counter that makes each temporary file name unique within the process.
static TEMP_COUNTER: AtomicU64 = AtomicU64::new(0);

/// Parsed `capabilities.json`. Unknown members are ignored, so a newer resident process can add
/// fields without breaking an older settings process.
#[derive(Debug, Clone, PartialEq, Deserialize)]
pub struct Capabilities {
    /// File version, always [`SCHEMA_VERSION`] for a value returned by [`parse`].
    pub schema: u32,
    /// Wall-clock time of the write, in milliseconds since the Unix epoch.
    pub written_at_ms: i64,
    /// Availability by module code (`cpu`, `gpu`, ...). Use [`Capabilities::module`] to look one up.
    pub modules: BTreeMap<String, Availability>,
    /// GPUs present when the file was written, in slot order.
    pub gpus: Vec<GpuCapability>,
    /// Volumes present when the file was written, sorted by id.
    pub volumes: Vec<VolumeCapability>,
    /// Frame-rate availability.
    pub fps: Availability,
}

impl Capabilities {
    /// The availability of `module`, or `None` when the file does not list it.
    pub fn module(&self, module: Module) -> Option<&Availability> {
        self.modules.get(module.as_str())
    }
}

/// Availability of one module or of the frame-rate feature.
#[derive(Debug, Clone, PartialEq, Deserialize)]
pub struct Availability {
    /// True when the source can be sampled.
    pub available: bool,
    /// Why the source is unavailable. `None` when it is available, and also when the file names a
    /// reason this version does not know.
    #[serde(default, deserialize_with = "deserialize_reason")]
    pub reason: Option<Reason>,
}

/// One GPU in `capabilities.json`.
#[derive(Debug, Clone, PartialEq, Deserialize)]
pub struct GpuCapability {
    /// Slot 0 to 3.
    pub slot: u8,
    /// Adapter name.
    pub name: String,
    /// `integrated` or `discrete`.
    pub kind: String,
    /// The readings the GPU reports, among `usage`, `vram`, `temp`, `clock`, `power` and `fan`.
    pub fields: Vec<String>,
}

/// One volume in `capabilities.json`.
#[derive(Debug, Clone, PartialEq, Deserialize)]
pub struct VolumeCapability {
    /// Stable volume identifier (on Windows, the volume GUID path).
    pub id: String,
    /// Mount point, for example `C:\`.
    pub mount: String,
    /// Volume label.
    pub name: String,
    /// True for the system volume.
    pub system: bool,
    /// Capacity in bytes.
    pub total_bytes: u64,
    /// True while the volume is connected. A volume that disconnects stays in the file with `false`. A file written
    /// before this member existed has none, and its volumes count as connected.
    #[serde(default = "connected_when_missing")]
    pub connected: bool,
}

/// The default of [`VolumeCapability::connected`] for a file that does not carry the member.
fn connected_when_missing() -> bool {
    true
}

/// Serialized `capabilities.json`. The fields are declared in the order of contracts.md.
#[derive(Serialize)]
struct WireFile {
    schema: u32,
    written_at_ms: i64,
    modules: WireModules,
    gpus: Vec<WireGpu>,
    volumes: Vec<WireVolume>,
    fps: WireAvailability,
    /// The hardware sensor statuses. Left out when no source has a status.
    #[serde(skip_serializing_if = "Option::is_none")]
    sensors: Option<WireSensors>,
}

/// The six modules, in the order of contracts.md.
#[derive(Serialize)]
struct WireModules {
    cpu: WireAvailability,
    gpu: WireAvailability,
    mem: WireAvailability,
    disk: WireAvailability,
    net: WireAvailability,
    tmp: WireAvailability,
}

/// `{"available": bool}`, with `"reason"` added when the source is unavailable.
#[derive(Serialize)]
struct WireAvailability {
    available: bool,
    #[serde(skip_serializing_if = "Option::is_none")]
    reason: Option<&'static str>,
}

/// One GPU as the file lists it. Rows compare equal when the file would list them the same way.
#[derive(Serialize, PartialEq)]
struct WireGpu {
    slot: u8,
    name: String,
    kind: &'static str,
    fields: Vec<&'static str>,
}

/// One volume as the file lists it. `connected` is the last member, so the members before it keep their order.
#[derive(Serialize, PartialEq)]
struct WireVolume {
    id: String,
    mount: String,
    name: String,
    system: bool,
    total_bytes: u64,
    connected: bool,
}

/// The `sensors` object: one member per hardware sensor source that has a status. A member is absent when the
/// platform has no such source.
#[derive(Serialize)]
struct WireSensors {
    #[serde(skip_serializing_if = "Option::is_none")]
    cpu_temperature: Option<&'static str>,
    #[serde(skip_serializing_if = "Option::is_none")]
    board: Option<&'static str>,
    #[serde(skip_serializing_if = "Option::is_none")]
    memory_temperature: Option<&'static str>,
    #[serde(skip_serializing_if = "Option::is_none")]
    power: Option<&'static str>,
    #[serde(skip_serializing_if = "Option::is_none")]
    gpu_power: Option<&'static str>,
}

/// The reason code as written in `capabilities.json`, for example `"no_sensor"`.
pub fn reason_name(reason: Reason) -> &'static str {
    match reason {
        Reason::NoHardware => "no_hardware",
        Reason::NoSensor => "no_sensor",
        Reason::NeedsPerfLogUsers => "needs_perf_log_users",
        Reason::UnsupportedOs => "unsupported_os",
        Reason::DiskDisconnected => "disk_disconnected",
        Reason::Offline => "offline",
        Reason::NotConfigured => "not_configured",
        Reason::DriverMissingField => "driver_missing_field",
        Reason::NeedsElevation => "needs_elevation",
    }
}

/// Parses a reason code from `capabilities.json`. Returns `None` for unknown names.
pub fn reason_from_name(name: &str) -> Option<Reason> {
    match name {
        "no_hardware" => Some(Reason::NoHardware),
        "no_sensor" => Some(Reason::NoSensor),
        "needs_perf_log_users" => Some(Reason::NeedsPerfLogUsers),
        "unsupported_os" => Some(Reason::UnsupportedOs),
        "disk_disconnected" => Some(Reason::DiskDisconnected),
        "offline" => Some(Reason::Offline),
        "not_configured" => Some(Reason::NotConfigured),
        "driver_missing_field" => Some(Reason::DriverMissingField),
        "needs_elevation" => Some(Reason::NeedsElevation),
        _ => None,
    }
}

/// Renders `probe` as the JSON of `capabilities.json`, stamped with `written_at_ms`.
pub fn probe_to_json(probe: &ProbeResult, written_at_ms: i64) -> String {
    let [cpu, gpu, mem, disk, net, tmp] = module_statuses(probe).map(wire_availability);
    let file = WireFile {
        schema: SCHEMA_VERSION,
        written_at_ms,
        modules: WireModules {
            cpu,
            gpu,
            mem,
            disk,
            net,
            tmp,
        },
        gpus: gpu_rows(probe),
        volumes: volume_rows(probe),
        fps: wire_availability(fps_status(probe)),
        sensors: wire_sensors(probe),
    };
    // The structs hold only strings, integers and booleans, so serialization cannot fail.
    serde_json::to_string(&file).expect("capabilities serialize")
}

/// Parses `capabilities.json`. Fails on invalid JSON, on missing members and on a `schema` other
/// than [`SCHEMA_VERSION`].
pub fn parse(json: &str) -> Result<Capabilities, String> {
    let capabilities: Capabilities =
        serde_json::from_str(json).map_err(|error| error.to_string())?;
    if capabilities.schema != SCHEMA_VERSION {
        return Err(format!(
            "unsupported capabilities schema {}",
            capabilities.schema
        ));
    }
    Ok(capabilities)
}

/// Writes `json` to `dir/capabilities.json` through a temporary file and a rename, so a reader never
/// sees a torn file. `json` must parse with [`parse`]; otherwise nothing is written.
pub fn write_file(dir: &Path, json: &str) -> io::Result<()> {
    parse(json).map_err(|error| io::Error::new(io::ErrorKind::InvalidInput, error))?;
    fs::create_dir_all(dir)?;
    let temp_id = TEMP_COUNTER.fetch_add(1, Ordering::Relaxed);
    let tmp = dir.join(format!(
        "{CAPABILITIES_FILE}.{}.{temp_id}.tmp",
        std::process::id()
    ));
    let result = write_and_rename(&tmp, &dir.join(CAPABILITIES_FILE), json.as_bytes());
    if result.is_err() {
        let _ = fs::remove_file(&tmp);
    }
    result
}

/// Reads `dir/capabilities.json`. Returns `None` when the file is missing, unreadable or invalid.
pub fn read_file(dir: &Path) -> Option<Capabilities> {
    let text = fs::read_to_string(dir.join(CAPABILITIES_FILE)).ok()?;
    parse(&text).ok()
}

/// True when the availability or the reason of a module or of the frame-rate feature differs
/// between `a` and `b`, or when the GPU set, the volume set or a hardware sensor status differs. The resident
/// process uses it to decide whether to rewrite `capabilities.json` and raise `VT_FRAME_CAPABILITIES_CHANGED`.
/// This is the Windows rule: a volume's connection alone changes nothing (see [`changed_on`]).
pub fn changed(a: &ProbeResult, b: &ProbeResult) -> bool {
    changed_on(a, b, true)
}

/// [`changed`] for the platform the core runs on. On macOS (`os_windows` false) a volume that connects or
/// disconnects counts as a change, so the file is rewritten with the new `connected` member. On Windows the
/// connection alone counts for nothing, so the file is not rewritten for it.
pub fn changed_on(a: &ProbeResult, b: &ProbeResult, os_windows: bool) -> bool {
    module_statuses(a) != module_statuses(b)
        || gpu_rows(a) != gpu_rows(b)
        || volume_change_rows(a, os_windows) != volume_change_rows(b, os_windows)
        || fps_status(a) != fps_status(b)
        || a.sensors != b.sensors
}

/// Availability of the six modules, in the order of contracts.md.
fn module_statuses(probe: &ProbeResult) -> [Sampled<()>; 6] {
    [
        probe.cpu,
        probe.gpu,
        probe.memory,
        probe.disk,
        probe.network,
        probe.thermal,
    ]
}

/// Frame-rate availability: the permission first, then the frame-rate source itself.
fn fps_status(probe: &ProbeResult) -> Sampled<()> {
    probe.frame_rate_permission.and(probe.fps)
}

fn wire_availability(status: Sampled<()>) -> WireAvailability {
    match status {
        Ok(()) => WireAvailability {
            available: true,
            reason: None,
        },
        Err(reason) => WireAvailability {
            available: false,
            reason: Some(reason_name(reason)),
        },
    }
}

/// The `sensors` object of `probe`, or `None` when no source has a status, so that the object is left out.
fn wire_sensors(probe: &ProbeResult) -> Option<WireSensors> {
    let statuses = probe.sensors;
    if statuses == SensorStatuses::default() {
        return None;
    }
    Some(WireSensors {
        cpu_temperature: statuses.cpu_temperature.map(sensor_status_name),
        board: statuses.board.map(sensor_status_name),
        memory_temperature: statuses.memory_temperature.map(sensor_status_name),
        power: statuses.power.map(sensor_status_name),
        gpu_power: statuses.gpu_power.map(sensor_status_name),
    })
}

/// The code of a sensor status as written in `capabilities.json`, for example `"driver_missing"`.
fn sensor_status_name(status: SensorStatus) -> &'static str {
    match status {
        SensorStatus::Ok => "ok",
        SensorStatus::NeedsElevation => "needs_elevation",
        SensorStatus::DriverMissing => "driver_missing",
        SensorStatus::DriverBlocked => "driver_blocked",
        SensorStatus::Unsupported => "unsupported",
        SensorStatus::NoSensor => "no_sensor",
    }
}

/// GPU rows in slot order. VRAM is listed only when both the used and the total bytes are present,
/// because the VRAM percentage needs both.
fn gpu_rows(probe: &ProbeResult) -> Vec<WireGpu> {
    let mut gpus: Vec<&GpuInfo> = probe.gpus.iter().collect();
    gpus.sort_by_key(|gpu| gpu.slot);
    gpus.into_iter()
        .map(|gpu| WireGpu {
            slot: gpu.slot,
            name: gpu.name.clone(),
            kind: kind_name(gpu.kind),
            fields: gpu_fields(gpu),
        })
        .collect()
}

fn kind_name(kind: GpuKind) -> &'static str {
    match kind {
        GpuKind::Integrated => "integrated",
        GpuKind::Discrete => "discrete",
    }
}

fn gpu_fields(gpu: &GpuInfo) -> Vec<&'static str> {
    let mut fields = Vec::new();
    if gpu.usage_pct.is_some() {
        fields.push("usage");
    }
    if gpu.vram_used_bytes.is_some() && gpu.vram_total_bytes.is_some() {
        fields.push("vram");
    }
    if gpu.temperature_c.is_some() {
        fields.push("temp");
    }
    if gpu.clock_mhz.is_some() {
        fields.push("clock");
    }
    if gpu.power_w.is_some() {
        fields.push("power");
    }
    if gpu.fan_rpm.is_some() {
        fields.push("fan");
    }
    fields
}

/// Volume rows sorted by id.
fn volume_rows(probe: &ProbeResult) -> Vec<WireVolume> {
    let mut volumes: Vec<&VolumeInfo> = probe.volumes.iter().collect();
    volumes.sort_by(|a, b| a.id.cmp(&b.id));
    volumes
        .into_iter()
        .map(|volume| WireVolume {
            id: volume.id.clone(),
            mount: volume.mount.clone(),
            name: volume.name.clone(),
            system: volume.system,
            total_bytes: volume.total_bytes,
            connected: volume.connected,
        })
        .collect()
}

/// The volume fields that decide whether the file changes. On Windows `connected` is left out: a volume that
/// disconnects keeps its row, so a connection change alone rewrites nothing there. On macOS `connected` counts,
/// so the Settings app never reads a stale connection.
fn volume_change_rows(
    probe: &ProbeResult,
    os_windows: bool,
) -> Vec<(String, String, String, bool, u64, bool)> {
    volume_rows(probe)
        .into_iter()
        .map(|row| {
            let connected = os_windows || row.connected;
            (
                row.id,
                row.mount,
                row.name,
                row.system,
                row.total_bytes,
                connected,
            )
        })
        .collect()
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

/// Deserializes an optional reason name; names this version does not know become `None`.
fn deserialize_reason<'de, D>(deserializer: D) -> Result<Option<Reason>, D::Error>
where
    D: Deserializer<'de>,
{
    let name = Option::<String>::deserialize(deserializer)?;
    Ok(name.as_deref().and_then(reason_from_name))
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;
    use std::time::{SystemTime, UNIX_EPOCH};

    const WINDOWS_VOLUME_ID: &str = r"\\?\Volume{0b1c4d2e-0000-4000-8000-000000000001}\";

    /// A GPU that reports usage only. Its other fields are absent.
    fn bare_gpu(slot: u8, name: &str, kind: GpuKind) -> GpuInfo {
        GpuInfo {
            slot,
            name: name.to_string(),
            kind,
            usage_pct: Some(10.0),
            vram_used_bytes: None,
            vram_total_bytes: None,
            temperature_c: None,
            clock_mhz: None,
            power_w: None,
            fan_rpm: None,
        }
    }

    fn system_volume() -> VolumeInfo {
        VolumeInfo {
            id: WINDOWS_VOLUME_ID.to_string(),
            mount: r"C:\".to_string(),
            name: "Windows".to_string(),
            system: true,
            connected: true,
            total_bytes: 2_000_381_014_016,
            free_bytes: Some(900_000_000_000),
            physical_disk: Some(0),
        }
    }

    /// The two-GPU machine of the contracts.md example: an integrated AMD GPU and a discrete NVIDIA
    /// GPU, no thermal sensor, frame rate not permitted, one system volume.
    fn contract_probe() -> ProbeResult {
        ProbeResult {
            thermal: Err(Reason::NoSensor),
            frame_rate_permission: Err(Reason::NeedsPerfLogUsers),
            gpus: vec![
                GpuInfo {
                    slot: 0,
                    name: "AMD Radeon(TM) Graphics".to_string(),
                    kind: GpuKind::Integrated,
                    usage_pct: Some(3.0),
                    vram_used_bytes: Some(1 << 30),
                    vram_total_bytes: Some(4 << 30),
                    temperature_c: Some(52.0),
                    clock_mhz: None,
                    power_w: None,
                    fan_rpm: None,
                },
                GpuInfo {
                    slot: 1,
                    name: "NVIDIA GeForce RTX 4080 SUPER".to_string(),
                    kind: GpuKind::Discrete,
                    usage_pct: Some(12.0),
                    vram_used_bytes: Some(3 << 30),
                    vram_total_bytes: Some(16 << 30),
                    temperature_c: Some(61.0),
                    clock_mhz: Some(2310.0),
                    power_w: Some(120.5),
                    fan_rpm: Some(1200.0),
                },
            ],
            volumes: vec![system_volume()],
            ..ProbeResult::default()
        }
    }

    /// A directory under the system temp directory, removed when the guard is dropped.
    struct TempDir(std::path::PathBuf);

    impl TempDir {
        fn new(tag: &str) -> TempDir {
            let nanos = SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .unwrap()
                .as_nanos();
            let path = std::env::temp_dir().join(format!(
                "vitalis-capabilities-{tag}-{}-{nanos}",
                std::process::id()
            ));
            fs::create_dir_all(&path).unwrap();
            TempDir(path)
        }
    }

    impl Drop for TempDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    #[test]
    fn json_matches_the_contract_example_for_two_gpus() {
        let json = probe_to_json(&contract_probe(), 1_796_475_900_000);
        let actual: serde_json::Value = serde_json::from_str(&json).expect("valid JSON");
        let expected = json!({
            "schema": 1,
            "written_at_ms": 1_796_475_900_000_i64,
            "modules": {
                "cpu": {"available": true},
                "gpu": {"available": true},
                "mem": {"available": true},
                "disk": {"available": true},
                "net": {"available": true},
                "tmp": {"available": false, "reason": "no_sensor"}
            },
            "gpus": [
                {"slot": 0, "name": "AMD Radeon(TM) Graphics", "kind": "integrated",
                 "fields": ["usage", "vram", "temp"]},
                {"slot": 1, "name": "NVIDIA GeForce RTX 4080 SUPER", "kind": "discrete",
                 "fields": ["usage", "vram", "temp", "clock", "power", "fan"]}
            ],
            "volumes": [
                {"id": WINDOWS_VOLUME_ID, "mount": "C:\\", "name": "Windows", "system": true,
                 "total_bytes": 2_000_381_014_016_u64, "connected": true}
            ],
            "fps": {"available": false, "reason": "needs_perf_log_users"}
        });
        assert_eq!(actual, expected);
    }

    #[test]
    fn unavailable_module_carries_reason_and_available_module_does_not() {
        let probe = ProbeResult {
            disk: Err(Reason::DiskDisconnected),
            ..ProbeResult::default()
        };
        let value: serde_json::Value =
            serde_json::from_str(&probe_to_json(&probe, 0)).expect("valid JSON");
        assert_eq!(
            value["modules"]["disk"],
            json!({"available": false, "reason": "disk_disconnected"})
        );
        assert_eq!(value["modules"]["cpu"], json!({"available": true}));
        assert!(value["modules"]["cpu"].get("reason").is_none());
        assert!(value["modules"].get("weather").is_none());
    }

    #[test]
    fn reason_names_round_trip_for_all_nine_reasons() {
        let names = [
            (Reason::NoHardware, "no_hardware"),
            (Reason::NoSensor, "no_sensor"),
            (Reason::NeedsPerfLogUsers, "needs_perf_log_users"),
            (Reason::UnsupportedOs, "unsupported_os"),
            (Reason::DiskDisconnected, "disk_disconnected"),
            (Reason::Offline, "offline"),
            (Reason::NotConfigured, "not_configured"),
            (Reason::DriverMissingField, "driver_missing_field"),
            (Reason::NeedsElevation, "needs_elevation"),
        ];
        for (reason, name) in names {
            assert_eq!(reason_name(reason), name);
            assert_eq!(reason_from_name(name), Some(reason));
        }
        assert_eq!(reason_from_name("unknown"), None);
        assert_eq!(reason_from_name("No_Sensor"), None);
    }

    #[test]
    fn write_then_read_round_trips_through_the_directory() {
        let dir = TempDir::new("round-trip");
        let json = probe_to_json(&contract_probe(), 1_796_475_900_000);
        write_file(&dir.0, &json).expect("write");

        let read = read_file(&dir.0).expect("readable");
        assert_eq!(read, parse(&json).expect("parses"));
        assert_eq!(read.written_at_ms, 1_796_475_900_000);
        assert_eq!(read.gpus.len(), 2);
        assert_eq!(read.volumes.len(), 1);
        assert_eq!(
            read.module(Module::Tmp).and_then(|status| status.reason),
            Some(Reason::NoSensor)
        );
        assert_eq!(read.fps.reason, Some(Reason::NeedsPerfLogUsers));

        // The temporary file is renamed away, so only the target remains.
        assert_eq!(fs::read_dir(&dir.0).unwrap().count(), 1);
    }

    #[test]
    fn invalid_or_missing_file_reads_as_none() {
        let dir = TempDir::new("invalid");
        assert!(read_file(&dir.0).is_none(), "missing file");

        let target = dir.0.join(CAPABILITIES_FILE);
        fs::write(&target, "{ not json").unwrap();
        assert!(read_file(&dir.0).is_none(), "torn JSON");

        fs::write(&target, [0xff_u8, 0xfe, 0x00]).unwrap();
        assert!(read_file(&dir.0).is_none(), "not UTF-8");

        let mut value: serde_json::Value =
            serde_json::from_str(&probe_to_json(&contract_probe(), 0)).unwrap();
        value["schema"] = json!(2);
        fs::write(&target, value.to_string()).unwrap();
        assert!(read_file(&dir.0).is_none(), "unknown schema");

        assert!(parse("{}").is_err(), "missing members");
    }

    #[test]
    fn write_file_refuses_invalid_json_and_keeps_the_previous_file() {
        let dir = TempDir::new("refuse");
        write_file(&dir.0, &probe_to_json(&ProbeResult::default(), 1)).unwrap();
        let before = read_file(&dir.0);
        assert!(before.is_some());

        assert!(write_file(&dir.0, "{ broken").is_err());
        assert_eq!(read_file(&dir.0), before);
    }

    #[test]
    fn parse_ignores_unknown_members_and_unknown_reasons() {
        let json = r#"{
            "schema": 1,
            "written_at_ms": 5,
            "future": [1, 2],
            "modules": {
                "cpu": {"available": true, "extra": 1},
                "tmp": {"available": false, "reason": "from_the_future"}
            },
            "gpus": [],
            "volumes": [],
            "fps": {"available": true, "more": null}
        }"#;
        let parsed = parse(json).expect("tolerant parse");
        assert!(parsed.module(Module::Cpu).unwrap().available);
        let tmp = parsed.module(Module::Tmp).unwrap();
        assert!(!tmp.available);
        assert_eq!(tmp.reason, None);
        assert!(parsed.fps.available);
    }

    #[test]
    fn older_capabilities_with_removed_battery_and_weather_entries_still_parse() {
        // A capabilities.json written before the battery indicator and the weather feature were removed
        // still lists `bat` and `weather`. The modules are read by name, so those entries are kept as unknown
        // names, and the modules of this version are read as before.
        let json = r#"{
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
        let parsed = parse(json).expect("an older file with bat and weather still parses");
        assert!(parsed.module(Module::Cpu).unwrap().available);
        assert_eq!(
            parsed.module(Module::Tmp).and_then(|status| status.reason),
            Some(Reason::NoSensor)
        );
        assert!(
            parsed.modules.contains_key("bat"),
            "the unknown name is kept"
        );
        assert_eq!(parsed.fps.reason, Some(Reason::NeedsPerfLogUsers));
    }

    #[test]
    fn changed_when_a_gpu_is_hot_added() {
        let one = ProbeResult {
            gpus: vec![bare_gpu(0, "Integrated", GpuKind::Integrated)],
            ..ProbeResult::default()
        };
        let two = ProbeResult {
            gpus: vec![
                bare_gpu(0, "Integrated", GpuKind::Integrated),
                bare_gpu(1, "Discrete", GpuKind::Discrete),
            ],
            ..ProbeResult::default()
        };
        assert!(changed(&one, &two));
        assert!(changed(&two, &one));
        assert!(!changed(&one, &one));
    }

    #[test]
    fn changed_when_a_volume_is_removed() {
        let with_volume = ProbeResult {
            volumes: vec![system_volume()],
            ..ProbeResult::default()
        };
        let without = ProbeResult::default();
        assert!(changed(&with_volume, &without));
        assert!(changed(&without, &with_volume));
    }

    #[test]
    fn a_connection_change_rewrites_the_file_on_macos_only() {
        // The volume keeps its row when its disk disconnects, so only `connected` differs.
        let connected = ProbeResult {
            volumes: vec![system_volume()],
            ..ProbeResult::default()
        };
        let mut disconnected_volume = system_volume();
        disconnected_volume.connected = false;
        let disconnected = ProbeResult {
            volumes: vec![disconnected_volume],
            ..ProbeResult::default()
        };
        assert!(
            changed_on(&connected, &disconnected, false),
            "macOS: the new connected member is written"
        );
        assert!(
            !changed_on(&connected, &disconnected, true),
            "Windows: the connection alone writes nothing new"
        );
        assert!(
            !changed(&connected, &disconnected),
            "changed() is the Windows rule"
        );
    }

    #[test]
    fn a_volume_row_writes_the_connected_flag_and_reads_it_back() {
        let mut volume = system_volume();
        volume.connected = false;
        let probe = ProbeResult {
            volumes: vec![volume],
            ..ProbeResult::default()
        };
        let json = probe_to_json(&probe, 1);
        let value: serde_json::Value = serde_json::from_str(&json).expect("JSON");
        assert_eq!(value["volumes"][0]["connected"], json!(false));
        let read = parse(&json).expect("parses");
        assert!(!read.volumes[0].connected);
    }

    #[test]
    fn a_volume_without_the_connected_member_reads_as_connected() {
        // A file written before the member existed still parses, and its volumes count as connected.
        let probe = ProbeResult {
            volumes: vec![system_volume()],
            ..ProbeResult::default()
        };
        let mut value: serde_json::Value =
            serde_json::from_str(&probe_to_json(&probe, 1)).expect("JSON");
        value["volumes"][0]
            .as_object_mut()
            .expect("a volume object")
            .remove("connected");
        let read = parse(&value.to_string()).expect("an older file still parses");
        assert!(read.volumes[0].connected);
    }

    #[test]
    fn changed_when_module_availability_or_fps_permission_differs() {
        let before = ProbeResult::default();
        let thermal_gone = ProbeResult {
            thermal: Err(Reason::NoSensor),
            ..ProbeResult::default()
        };
        let no_permission = ProbeResult {
            frame_rate_permission: Err(Reason::NeedsPerfLogUsers),
            ..ProbeResult::default()
        };
        assert!(changed(&before, &thermal_gone));
        assert!(changed(&before, &no_permission));
    }

    #[test]
    fn unchanged_for_readings_that_are_not_capabilities_or_for_gpu_order() {
        let first = contract_probe();
        let mut second = contract_probe();
        second.gpus[0].usage_pct = Some(90.0);
        second.volumes[0].free_bytes = Some(1);
        assert!(!changed(&first, &second));

        let mut reversed = contract_probe();
        reversed.gpus.reverse();
        assert!(!changed(&first, &reversed));
    }

    #[test]
    fn changed_when_only_the_reason_of_an_unavailable_module_differs() {
        // The module stays unavailable, but the file names the reason, so the reason is a change.
        let no_sensor = ProbeResult {
            thermal: Err(Reason::NoSensor),
            ..ProbeResult::default()
        };
        let needs_users = ProbeResult {
            thermal: Err(Reason::NeedsPerfLogUsers),
            ..ProbeResult::default()
        };
        assert!(changed(&no_sensor, &needs_users));
        assert!(changed(&needs_users, &no_sensor));
        assert!(!changed(&no_sensor, &no_sensor));
    }

    #[test]
    fn changed_when_only_the_reason_of_the_frame_rate_permission_differs() {
        let needs_users = ProbeResult {
            frame_rate_permission: Err(Reason::NeedsPerfLogUsers),
            ..ProbeResult::default()
        };
        let needs_elevation = ProbeResult {
            frame_rate_permission: Err(Reason::NeedsElevation),
            ..ProbeResult::default()
        };
        assert!(changed(&needs_users, &needs_elevation));
    }

    #[test]
    fn changed_when_only_a_sensor_status_differs() {
        // The sensors object is left out while no source has a status, so the first status is a change too.
        let no_status = ProbeResult::default();
        let ok = ProbeResult {
            sensors: SensorStatuses {
                cpu_temperature: Some(SensorStatus::Ok),
                ..SensorStatuses::default()
            },
            ..ProbeResult::default()
        };
        let driver_missing = ProbeResult {
            sensors: SensorStatuses {
                cpu_temperature: Some(SensorStatus::DriverMissing),
                ..SensorStatuses::default()
            },
            ..ProbeResult::default()
        };
        assert!(changed(&no_status, &ok), "None to Some(Ok)");
        assert!(changed(&ok, &no_status), "Some(Ok) to None");
        assert!(
            changed(&driver_missing, &ok),
            "Some(DriverMissing) to Some(Ok)"
        );
        assert!(
            changed(&ok, &driver_missing),
            "Some(Ok) to Some(DriverMissing)"
        );
        assert!(!changed(&ok, &ok), "the same status is no change");
    }

    #[test]
    fn sensors_object_names_each_source_with_its_contract_code() {
        let probe = ProbeResult {
            sensors: SensorStatuses {
                cpu_temperature: Some(SensorStatus::Ok),
                board: Some(SensorStatus::Unsupported),
                memory_temperature: Some(SensorStatus::NoSensor),
                power: Some(SensorStatus::NeedsElevation),
                gpu_power: Some(SensorStatus::DriverBlocked),
            },
            ..ProbeResult::default()
        };
        let json = probe_to_json(&probe, 1);
        let value: serde_json::Value = serde_json::from_str(&json).expect("JSON");
        assert_eq!(
            value["sensors"],
            json!({
                "cpu_temperature": "ok",
                "board": "unsupported",
                "memory_temperature": "no_sensor",
                "power": "needs_elevation",
                "gpu_power": "driver_blocked"
            })
        );
        assert!(parse(&json).is_ok(), "the reader accepts the new object");
    }

    #[test]
    fn sensors_object_leaves_out_the_sources_without_a_status() {
        let probe = ProbeResult {
            sensors: SensorStatuses {
                cpu_temperature: Some(SensorStatus::DriverMissing),
                ..SensorStatuses::default()
            },
            ..ProbeResult::default()
        };
        let value: serde_json::Value =
            serde_json::from_str(&probe_to_json(&probe, 1)).expect("JSON");
        assert_eq!(
            value["sensors"],
            json!({"cpu_temperature": "driver_missing"})
        );
    }

    #[test]
    fn sensors_object_is_omitted_when_no_source_has_a_status() {
        let value: serde_json::Value =
            serde_json::from_str(&probe_to_json(&ProbeResult::default(), 1)).expect("JSON");
        assert!(value.get("sensors").is_none(), "no status, no object");
    }

    #[test]
    fn every_sensor_status_has_its_contract_code() {
        let codes = [
            (SensorStatus::Ok, "ok"),
            (SensorStatus::NeedsElevation, "needs_elevation"),
            (SensorStatus::DriverMissing, "driver_missing"),
            (SensorStatus::DriverBlocked, "driver_blocked"),
            (SensorStatus::Unsupported, "unsupported"),
            (SensorStatus::NoSensor, "no_sensor"),
        ];
        for (status, code) in codes {
            let probe = ProbeResult {
                sensors: SensorStatuses {
                    power: Some(status),
                    ..SensorStatuses::default()
                },
                ..ProbeResult::default()
            };
            let value: serde_json::Value =
                serde_json::from_str(&probe_to_json(&probe, 1)).expect("JSON");
            assert_eq!(value["sensors"]["power"], json!(code));
        }
    }

    #[test]
    fn thermal_needs_elevation_is_written_as_the_tmp_reason_and_read_back() {
        // The processor temperature without the elevated mode: tmp is unavailable with needs_elevation (reason 9).
        let probe = ProbeResult {
            thermal: Err(Reason::NeedsElevation),
            ..ProbeResult::default()
        };
        let json = probe_to_json(&probe, 1);
        let value: serde_json::Value = serde_json::from_str(&json).expect("JSON");
        assert_eq!(
            value["modules"]["tmp"],
            json!({"available": false, "reason": "needs_elevation"})
        );
        let read = parse(&json).expect("parses");
        assert_eq!(
            read.module(Module::Tmp).and_then(|status| status.reason),
            Some(Reason::NeedsElevation)
        );
    }
}
