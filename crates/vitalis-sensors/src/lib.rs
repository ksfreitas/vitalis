//! Platform samplers for Vitalis: the `Sampler` trait, reading structs and the per-OS implementations.
//!
//! This crate is the only place that reads operating system sources. `vitalis-core` depends on it
//! only through the [`Sampler`] trait and the plain types below, so the core builds and tests with
//! [`fake::FakeSampler`] on any platform. The platform modules exist only behind `cfg` attributes.

pub mod cpu_model;
pub mod fake;
#[cfg(target_os = "macos")]
pub mod macos;
#[cfg(windows)]
pub mod windows;

/// Why a source is unavailable. The codes are the `reason` values of the C ABI and of
/// `capabilities.json` (contracts.md); the shells map them to text. Code 0 means "available" in the
/// ABI, so no variant uses it.
#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum Reason {
    /// The hardware is absent, for example a GPU on a machine without one.
    NoHardware = 1,
    /// The hardware is present but exposes no usable sensor, for example no thermal zone.
    NoSensor = 2,
    /// Frame rate needs membership of the "Performance Log Users" group.
    NeedsPerfLogUsers = 3,
    /// The operating system does not provide the source.
    UnsupportedOs = 4,
    /// The volume's physical disk is disconnected.
    DiskDisconnected = 5,
    /// The network is unreachable (latency).
    Offline = 6,
    /// The source is enabled but has no input, for example a required setting that is empty.
    NotConfigured = 7,
    /// The driver does not report a field the reading needs.
    DriverMissingField = 8,
    /// The reading needs an elevated process (ADR 0009 and ADR 0010): the per-process network list. The
    /// shell hides the list for this reason, and the other panel values do not depend on it.
    NeedsElevation = 9,
}

impl Reason {
    /// The numeric code used by the C ABI and `capabilities.json` (1 to 9).
    pub fn code(self) -> u8 {
        self as u8
    }

    /// Maps a code back to its reason. Returns `None` for 0 (available) and for unknown codes.
    pub fn from_code(code: u8) -> Option<Reason> {
        match code {
            1 => Some(Reason::NoHardware),
            2 => Some(Reason::NoSensor),
            3 => Some(Reason::NeedsPerfLogUsers),
            4 => Some(Reason::UnsupportedOs),
            5 => Some(Reason::DiskDisconnected),
            6 => Some(Reason::Offline),
            7 => Some(Reason::NotConfigured),
            8 => Some(Reason::DriverMissingField),
            9 => Some(Reason::NeedsElevation),
            _ => None,
        }
    }
}

/// The outcome of reading one source: the reading, or the reason it is unavailable.
pub type Sampled<T> = Result<T, Reason>;

/// A set of sources, one bit per source. It asks the sampler for readings and is also used by the
/// planner and by tests.
#[derive(Default, Clone, Copy, PartialEq, Eq, Debug)]
pub struct SourceSet(pub u32);

impl SourceSet {
    /// Total CPU usage: idle, kernel and user times.
    pub const CPU: SourceSet = SourceSet(1);
    /// Per-core times and efficiency classes, frequency and maximum frequency (panel only).
    pub const CPU_DETAIL: SourceSet = SourceSet(1 << 1);
    /// Memory, cache, commit and swap.
    pub const MEMORY: SourceSet = SourceSet(1 << 2);
    /// Volume space and connection state (at most once a minute, see architecture Decision 11).
    pub const DISK_SPACE: SourceSet = SourceSet(1 << 3);
    /// Read and write counters of the physical disks.
    pub const DISK_IO: SourceSet = SourceSet(1 << 4);
    /// Interface counters and the connection kind.
    pub const NETWORK: SourceSet = SourceSet(1 << 5);
    /// GPU usage (the `gpu` indicator). It walks every engine node, the costly part of the GPU source.
    pub const GPU: SourceSet = SourceSet(1 << 6);
    /// GPU core clock and fan speed (panel only). Fills `clock_mhz` and `fan_rpm` of `gpu`.
    pub const GPU_DETAIL: SourceSet = SourceSet(1 << 7);
    /// Video memory used and total (the `vram` indicator and the GPU panel).
    pub const GPU_VRAM: SourceSet = SourceSet(1 << 13);
    /// GPU temperature (the `gtp` indicator and the GPU panel).
    pub const GPU_TEMP: SourceSet = SourceSet(1 << 14);
    /// Temperature sensors (hottest and every zone).
    pub const THERMAL: SourceSet = SourceSet(1 << 8);
    // Bit 9 is reserved: it was the battery source, removed by owner decision 2026-12-06. No source reuses it.
    /// Top processes by CPU, memory, I/O and GPU (panel only).
    pub const PROCESSES: SourceSet = SourceSet(1 << 10);
    /// Network latency. Its prober runs only while this flag is requested.
    pub const LATENCY: SourceSet = SourceSet(1 << 11);
    /// Frame rate. Its consumer runs only while this flag is requested.
    pub const FPS: SourceSet = SourceSet(1 << 12);
    /// Usage and efficiency class of every logical processor (panel only). The previous counters are
    /// kept only while this flag is requested, so the first reading after a pause is a gap.
    pub const CPU_CORES: SourceSet = SourceSet(1 << 15);
    /// The processor model name (panel only). It is read once, the first time it is requested, and kept
    /// for the life of the sampler.
    pub const CPU_MODEL: SourceSet = SourceSet(1 << 16);
    /// The installed memory modules: size, memory type and speeds (panel only). It is read once, the first
    /// time it is requested, and kept for the life of the sampler.
    pub const MEMORY_INFO: SourceSet = SourceSet(1 << 17);
    /// The processes that use the network, with their download and upload rates (panel only, ADR 0009).
    /// It exists only while the Network panel is open, and only in an elevated process: otherwise the
    /// reading reports `NeedsElevation` and starts nothing.
    pub const NET_PROCESSES: SourceSet = SourceSet(1 << 18);
    /// Seconds since the system started (panel only). One cheap read per request, nothing is kept.
    pub const UPTIME: SourceSet = SourceSet(1 << 19);
    /// Link of the active network interface (panel only): the link speed of an Ethernet interface, or the Wi-Fi
    /// standard, band and channel of a Wi-Fi one. The WLAN handle is open only while this flag is requested.
    pub const NET_LINK: SourceSet = SourceSet(1 << 20);
    /// The speed of every fan (Temperature panel only). On macOS it is the System Management Controller, whose
    /// connection is open only while this flag is requested (ADR 0007, amendment of 2026-12-07). On Windows it is
    /// the board fans of the Super I/O chip, read through the PawnIO module (Tier B) in elevated mode only (ADR 0018).
    /// Without elevation the reading is `Err`.
    pub const FANS: SourceSet = SourceSet(1 << 21);
    /// The memory pressure (Memory panel only): the pressure level and the free share of the memory. macOS
    /// reads two sysctl values per request and keeps nothing. Windows has no source for it and never fills
    /// `memory_pressure`.
    pub const MEMORY_PRESSURE: SourceSet = SourceSet(1 << 22);
    /// The power of each energy component and of the whole system (CPU and Temperature panels only). On macOS the
    /// components come from the IOReport `Energy Model` group and the system total from the SMC key `PSTR`; both
    /// are open only while this flag is requested (ADR 0007, amendment of 2026-12-07). On Windows the components
    /// come from the PDH Energy Meter counter, with the NVIDIA board power as `gpu:<slot>`. The system total is the
    /// meter's platform channel, else the RAPL PSYS, else the battery discharge rate. The RAPL counters fill the parts
    /// that the meter does not list, in elevated mode only (ADR 0018).
    pub const ENERGY: SourceSet = SourceSet(1 << 23);
    /// The health of the solid-state disks (Disk panel only): the NVMe SMART status and the percentage of the
    /// rated endurance used. On macOS it is the public NVMe SMART plug-in of IOKit (ADR 0013), read once when the
    /// panel opens and then at most every ten minutes, with nothing kept open between reads. On Windows it is the
    /// NVMe health log through the storage IOCTL of the physical disk, opened with access 0 (ADR 0017); a disk that
    /// does not answer has no entry.
    pub const DISK_HEALTH: SourceSet = SourceSet(1 << 24);
    /// The temperature of the memory (Memory panel only). On macOS it is read from the SMC, whose connection is
    /// open only while this flag is requested. On Windows it is the hottest DDR5 module, read from the SPD5118 hubs
    /// through the PawnIO module (Tier B) in elevated mode only (ADR 0018). Without elevation, or when no module
    /// reads, the reading is `Err`.
    pub const MEM_TEMP: SourceSet = SourceSet(1 << 25);
    /// The temperature of the internal disk (Disk panel only). On macOS it is the HID sensor `NAND CH<n> temp`. On
    /// Windows it is the temperature property of every connected physical disk, read on every sample while the Disk
    /// panel is open. The readings fill `disk_temps`, and `disk_temp_c` keeps the system disk (ADR 0017, amendment).
    pub const DISK_TEMP: SourceSet = SourceSet(1 << 26);
    /// The temperature of the Wi-Fi module (Temperature and Network panels only). On macOS it is the SMC key `TW0P`,
    /// whose connection is open only while this flag is requested. The key's meaning comes from the community SMC key
    /// table and is not confirmed by Apple (ADR 0007). Windows has no source for it and never fills `wifi_temp_c`.
    pub const WIFI_TEMP: SourceSet = SourceSet(1 << 27);

    /// The set with no sources.
    pub const fn empty() -> SourceSet {
        SourceSet(0)
    }

    /// True when no source is in the set.
    pub const fn is_empty(self) -> bool {
        self.0 == 0
    }

    /// True when every source in `other` is also in `self`. An empty `other` is always contained.
    pub const fn contains(self, other: SourceSet) -> bool {
        (self.0 & other.0) == other.0
    }

    /// Adds every source in `other` to the set.
    pub fn insert(&mut self, other: SourceSet) {
        self.0 |= other.0;
    }

    /// Removes every source in `other` from the set.
    pub fn remove(&mut self, other: SourceSet) {
        self.0 &= !other.0;
    }

    /// The sources in either set.
    pub const fn union(self, other: SourceSet) -> SourceSet {
        SourceSet(self.0 | other.0)
    }
}

/// CPU counters. The counters are cumulative since boot; the core computes the rates.
#[derive(Debug, Clone, PartialEq, Default)]
pub struct CpuReading {
    /// Idle time summed over all cores.
    pub idle_ticks: u64,
    /// Kernel time, including idle time, as `GetSystemTimes` reports it.
    pub kernel_ticks: u64,
    /// User time.
    pub user_ticks: u64,
    /// Per-core counters. Empty unless `CPU_DETAIL` was requested.
    pub cores: Vec<CoreTimes>,
    /// Current frequency. `None` unless `CPU_DETAIL` was requested or the platform has no source.
    pub frequency_mhz: Option<f32>,
    /// Maximum frequency. Same availability as `frequency_mhz`.
    pub max_frequency_mhz: Option<f32>,
    /// The current frequency of each core class, as `(class id, MHz)` pairs in ascending class id order. The class
    /// id is the `efficiency_class` of [`CoreTimes`]: a higher id is a more powerful core, so the last entry is the
    /// performance class. A machine with one class has one entry. Empty when the platform gives no per-class
    /// reading, which is the case whenever `frequency_mhz` is `None`. A class that has no reading in this interval
    /// is left out, except the top class: when that has no reading the list is the one entry of the overall average,
    /// so that the list never holds a lower class as the top one. `frequency_mhz` stays the overall average.
    pub class_frequency_mhz: Vec<(u8, f32)>,
}

/// Cumulative counters of one logical core.
#[derive(Debug, Clone, PartialEq)]
pub struct CoreTimes {
    /// Idle time of this core.
    pub idle_ticks: u64,
    /// Busy time of this core.
    pub busy_ticks: u64,
    /// Efficiency class of this core. A higher value is a more powerful core. On Windows it is the efficiency
    /// class from the CPU set information. On macOS it is the rank of the core's performance level, counted from
    /// the lowest level (0), and a symmetric machine has 1.
    pub efficiency_class: u8,
}

/// The class of a logical processor's core. A machine with one class has only `Performance`. The macOS classes
/// follow the names that the kernel gives the performance levels.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum CoreClass {
    /// A core of a lower class than the highest one of the machine. On macOS, a core of the level the kernel
    /// names `Efficiency`.
    Efficiency,
    /// The highest class of the machine on Windows, and on macOS the level the kernel names `Performance`. Every
    /// core of a symmetric machine is `Performance`.
    Performance,
    /// A core of the top level on chips that have a super level, which the kernel names `Super`. Only macOS
    /// reports it.
    Super,
}

/// The usage of one logical processor since the previous reading.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct CoreReading {
    /// Busy share since the previous reading, in percent from 0 to 100. The value is not rounded.
    pub usage_percent: f32,
    /// Class of the core that holds this logical processor.
    pub class: CoreClass,
}

/// One reading per logical processor, in processor-number order (`CPU_CORES`). An empty list is a gap:
/// there is no earlier reading to take the change from, as on the first reading after a pause.
pub type CoreReadings = Vec<CoreReading>;

/// Memory and swap, in bytes.
#[derive(Debug, Clone, PartialEq)]
pub struct MemoryReading {
    /// Physical memory installed and usable.
    pub total_bytes: u64,
    /// Memory in use by the system and applications.
    pub used_bytes: u64,
    /// Memory available without swapping.
    pub available_bytes: u64,
    /// Cached memory (file cache and standby list).
    pub cached_bytes: u64,
    /// Commit charge. Windows only; zero where the platform has no commit counter.
    pub commit_used_bytes: u64,
    /// Commit limit. Windows only; zero where the platform has no commit counter.
    pub commit_limit_bytes: u64,
    /// Swap in use.
    pub swap_used_bytes: u64,
    /// Swap configured.
    pub swap_total_bytes: u64,
}

/// The memory pressure the operating system reports (`MEMORY_PRESSURE`), as numbers: the core returns codes,
/// and the shell owns the words.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct MemoryPressure {
    /// The pressure level: 0 normal, 1 warning, 2 critical.
    pub level: u8,
    /// The pressure in percent, 0 to 100 (the share of memory that is not free). `None` when the platform
    /// gives the level only.
    pub percent: Option<u8>,
}

/// The kind of an installed memory module, from the SMBIOS memory type. Other SMBIOS types have no kind.
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
pub enum MemoryKind {
    Ddr2,
    Ddr3,
    Ddr4,
    Ddr5,
    Lpddr2,
    Lpddr3,
    Lpddr4,
    Lpddr5,
}

/// The installed memory of the machine, from the SMBIOS Memory Device structures (`MEMORY_INFO`). Speeds
/// are in mega-transfers per second.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct MemoryInfo {
    /// The sum of the sizes of the modules that report one, in bytes. Zero when no module reports a size.
    pub installed_bytes: u64,
    /// The number of installed modules.
    pub module_count: u32,
    /// The most common kind among the modules that report one.
    pub kind: Option<MemoryKind>,
    /// The configured speed when a module reports one (the most common, ties to the lowest), else the nominal speed.
    pub speed_mts: Option<u32>,
}

/// Volumes and physical disk counters.
#[derive(Debug, Clone, PartialEq)]
pub struct DiskReading {
    /// Monitored volumes with their space. Empty unless `DISK_SPACE` was requested.
    pub volumes: Vec<VolumeInfo>,
    /// Cumulative read and write bytes per physical disk. Empty unless `DISK_IO` was requested.
    pub io: Vec<DiskIoCounters>,
}

/// One volume.
#[derive(Debug, Clone, PartialEq)]
pub struct VolumeInfo {
    /// Stable identifier of the volume (on Windows, the volume GUID path).
    pub id: String,
    /// Mount point or drive path, for example `C:\`.
    pub mount: String,
    /// Volume label.
    pub name: String,
    /// True for the system volume.
    pub system: bool,
    /// False while the volume's disk is disconnected.
    pub connected: bool,
    /// Capacity in bytes.
    pub total_bytes: u64,
    /// Free bytes. `None` when the volume is disconnected or the value cannot be read.
    pub free_bytes: Option<u64>,
    /// Number of the physical disk the volume lives on, when known.
    pub physical_disk: Option<u32>,
}

/// Cumulative read and write byte counters of one physical disk.
#[derive(Debug, Clone, PartialEq)]
pub struct DiskIoCounters {
    /// Number of the physical disk.
    pub physical_disk: u32,
    /// Bytes read since boot.
    pub read_bytes: u64,
    /// Bytes written since boot.
    pub write_bytes: u64,
}

/// Network interfaces and the active connection.
#[derive(Debug, Clone, PartialEq)]
pub struct NetworkReading {
    /// Counters of the hardware interfaces.
    pub interfaces: Vec<InterfaceCounters>,
    /// Kind of the active connection.
    pub connection: ConnectionKind,
    /// True when the machine has a network connection.
    pub connected: bool,
    /// True on the first reading after an interface arrived or was removed.
    pub interface_changed: bool,
}

/// Cumulative octet counters of one interface.
#[derive(Debug, Clone, PartialEq)]
pub struct InterfaceCounters {
    /// Stable interface identifier (the LUID on Windows).
    pub id: u64,
    /// Bytes received since boot.
    pub rx_bytes: u64,
    /// Bytes sent since boot.
    pub tx_bytes: u64,
}

/// Kind of the active network connection.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ConnectionKind {
    Unknown,
    Ethernet,
    Wifi,
    Cellular,
    Other,
}

/// The Wi-Fi standard of a connection, from the PHY type of the association. `Wifi6E` is Wi-Fi 6 on the 6 GHz band.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum WifiStandard {
    /// 802.11a, b or g, or a PHY type that has no standard name here.
    Legacy,
    /// 802.11n (HT).
    Wifi4,
    /// 802.11ac (VHT).
    Wifi5,
    /// 802.11ax (HE).
    Wifi6,
    /// 802.11ax on the 6 GHz band.
    Wifi6E,
    /// 802.11be (EHT).
    Wifi7,
}

/// The band of a Wi-Fi connection, from the centre frequency of its access point.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum WifiBand {
    Ghz2_4,
    Ghz5,
    Ghz6,
}

/// The link of the active network interface (`NET_LINK`). `None` means that the active interface is neither
/// Ethernet nor Wi-Fi, or that there is no active interface.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum NetLink {
    /// An Ethernet interface. `speed_bps` is the link speed in bits per second, `None` when it is unknown.
    Ethernet { speed_bps: Option<u64> },
    /// A Wi-Fi interface. A field is `None` when it cannot be read; all three are `None` when it is not connected.
    Wifi {
        standard: Option<WifiStandard>,
        band: Option<WifiBand>,
        channel: Option<u32>,
    },
    /// Neither Ethernet nor Wi-Fi, or no active interface.
    None,
}

/// GPUs present now. The sampler keeps state and computes the usage itself.
#[derive(Debug, Clone, PartialEq)]
pub struct GpuReading {
    /// One entry per GPU.
    pub gpus: Vec<GpuInfo>,
}

/// One GPU. A field is `None` when the driver does not report it.
#[derive(Debug, Clone, PartialEq)]
pub struct GpuInfo {
    /// Slot 0 to 3, which the shells show as `GPU<n>` and the history keys use as `gpu.<n>`.
    pub slot: u8,
    /// Adapter name.
    pub name: String,
    /// Integrated or discrete.
    pub kind: GpuKind,
    /// Busy percentage, computed by the sampler from the difference between two calls. Only with `GPU`.
    pub usage_pct: Option<f32>,
    /// Video memory in use. Only with `GPU_VRAM`.
    pub vram_used_bytes: Option<u64>,
    /// Video memory capacity. In a sample, only with `GPU_VRAM`; the probe always reports it.
    pub vram_total_bytes: Option<u64>,
    /// Temperature in degrees Celsius. Only with `GPU_TEMP`.
    pub temperature_c: Option<f32>,
    /// Core clock in MHz. Only with `GPU_DETAIL`.
    pub clock_mhz: Option<f32>,
    /// Power draw in watts. Only with `GPU_DETAIL`.
    pub power_w: Option<f32>,
    /// Fan speed in RPM. Only with `GPU_DETAIL`.
    pub fan_rpm: Option<f32>,
}

/// Whether a GPU is built into the CPU package or is a separate card.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum GpuKind {
    Integrated,
    Discrete,
}

/// What a thermal zone measures. The core uses it to pick the processor temperature and the shells to name rows.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Default)]
pub enum ZoneKind {
    /// The processor temperature: on Apple silicon a die sensor named `PMU tdie<n>`; on Windows the AMD Tctl
    /// (`amd:tctl`) or the Intel package (`intel:package`), read by the PawnIO modules in elevated mode (ADR 0018).
    Cpu,
    /// A processor die sensor of an earlier Apple chip, named `pACC` or `eACC`.
    CpuDie,
    /// A sensor on the board.
    Board,
    /// A memory sensor.
    Memory,
    /// An ACPI thermal zone, as the Windows thermal counter lists it.
    Acpi,
    /// Any other zone. The default.
    #[default]
    Other,
}

/// Temperature sensors.
#[derive(Debug, Clone, PartialEq)]
pub struct ThermalReading {
    /// The highest of `zones`, in degrees Celsius. Windows leaves board and memory zones out of it (they join a
    /// reading only on some ticks), unless no other zone exists.
    pub hottest_c: f32,
    /// Every reported zone, in degrees Celsius.
    pub zones: Vec<f32>,
    /// The platform's own name of each zone, parallel to `zones` (same length and order). Empty when the
    /// platform gives no names. The core passes a name through as a code; it never translates it.
    pub zone_names: Vec<String>,
    /// The kind of each zone, parallel to `zones` (same length and order).
    pub zone_kinds: Vec<ZoneKind>,
    /// The processor temperature in degrees Celsius, AMD Tctl or Intel package, when a driver source reads it.
    /// `None` otherwise.
    pub cpu_c: Option<f32>,
}

/// One fan of the machine (`FANS`). The speeds are in revolutions per minute. A value that the platform does
/// not report is `None`, never zero.
#[derive(Debug, Clone, PartialEq)]
pub struct FanReading {
    /// The platform's own name of the fan, when it gives one. The core passes it through as a code.
    pub name: Option<String>,
    /// The current speed.
    pub rpm: f32,
    /// The lowest speed the fan runs at, when known.
    pub min_rpm: Option<f32>,
    /// The highest speed the fan runs at, when known.
    pub max_rpm: Option<f32>,
}

/// The health verdict of a disk (`DISK_HEALTH`). A disk whose health cannot be read has no entry at all, so
/// there is no "unknown" value.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum DiskHealthStatus {
    /// The disk reports no critical warning: its spare capacity, reliability and write state are fine.
    Verified,
    /// The disk reports a critical warning or its spare capacity is below its threshold.
    Failing,
}

/// The health of one physical disk (`DISK_HEALTH`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct DiskHealth {
    /// Number of the physical disk, the same numbering as [`VolumeInfo::physical_disk`].
    pub physical_disk: u32,
    /// The verdict.
    pub status: DiskHealthStatus,
    /// The percentage of the rated endurance that the disk reports as used, 0 to 100. `None` when the disk
    /// reports none.
    pub pct_used: Option<u8>,
}

/// One energy component of the machine (`ENERGY`) and its power over the interval since the previous reading. The
/// name is the platform's own, passed through as a code: the shell maps it to a word and never shows it as is
/// unless it does not know it.
#[derive(Debug, Clone, PartialEq)]
pub struct PowerComponent {
    /// The component, such as `CPU Energy`, `GPU Energy`, `ANE` or `DRAM`.
    pub name: String,
    /// Power in watts. Never negative and never an estimate of a missing counter.
    pub watts: f32,
}

/// What the energy source reads (`ENERGY`). Either part may be missing.
#[derive(Debug, Clone, PartialEq, Default)]
pub struct EnergyReading {
    /// The components that report a counter, in a fixed order. Empty when none does, or on the first reading
    /// after the source starts, which only takes the baseline.
    pub components: Vec<PowerComponent>,
    /// The power of the whole system in watts (the SMC key `PSTR`), when it can be read.
    pub system_w: Option<f32>,
}

/// The most process rows one panel list shows, and the largest value of the `process_rows` setting. A
/// process sampler keeps that many rows per ranking, and only while a process panel is open.
pub const MAX_PROCESS_ROWS: usize = 50;

/// Top processes for the open panel. The core lists the top `process_rows` per resource (CPU, memory, I/O
/// and GPU). The macOS sampler returns the top `process_rows` of each ranking, so the reading holds up to
/// four times that many entries in total, and each resource has its candidates.
#[derive(Debug, Clone, PartialEq)]
pub struct ProcessReading {
    /// The processes. The Windows sampler keeps `process_rows` rows from each of three rankings (eight at least), and at
    /// most 200 in total, or 16 when `process_rows` is eight or fewer (`ranking_caps` in `windows/processes.rs`). The
    /// macOS sampler keeps up to four times `process_rows`, and at most four times [`MAX_PROCESS_ROWS`].
    pub top: Vec<ProcessUsage>,
}

/// One process. Rates are computed by the sampler from the previous call.
#[derive(Debug, Clone, PartialEq)]
pub struct ProcessUsage {
    /// Process identifier.
    pub pid: u32,
    /// Executable name.
    pub name: String,
    /// CPU share since the previous call, in percent of all cores.
    pub cpu_pct: f32,
    /// Memory in use by the process.
    pub memory_bytes: u64,
    /// Disk I/O rate since the previous call.
    pub io_bytes_per_s: f64,
    /// GPU share, when the platform reports it per process.
    pub gpu_pct: Option<f32>,
    /// GPU slot the process uses, when known.
    pub gpu_slot: Option<u8>,
}

/// One process of the per-process network list (`NET_PROCESSES`). The rates are bytes per second over the
/// interval between the two last readings, and the name is the file name of the image (`System` for the
/// system process, or the process ID as text when the image cannot be read).
#[derive(Debug, Clone, PartialEq)]
pub struct NetProcessRow {
    /// Process identifier, from the `PID` property of the event.
    pub pid: u32,
    /// Executable file name.
    pub name: String,
    /// Bytes received per second.
    pub down_bytes_per_s: f64,
    /// Bytes sent per second.
    pub up_bytes_per_s: f64,
}

impl NetProcessRow {
    /// Download plus upload, in bytes per second. It is the value that ranks the row.
    pub fn total_bytes_per_s(&self) -> f64 {
        self.down_bytes_per_s + self.up_bytes_per_s
    }
}

/// The order of the per-process network list, which the sampler and the panel both use: the highest total
/// first, then the name without case, then the process ID. Ties are therefore fixed and the list does not
/// change order between two equal readings.
pub fn net_process_order(a: &NetProcessRow, b: &NetProcessRow) -> std::cmp::Ordering {
    b.total_bytes_per_s()
        .total_cmp(&a.total_bytes_per_s())
        .then_with(|| {
            a.name
                .bytes()
                .map(|byte| byte.to_ascii_lowercase())
                .cmp(b.name.bytes().map(|byte| byte.to_ascii_lowercase()))
        })
        .then(a.pid.cmp(&b.pid))
}

/// Network latency to the probed host.
#[derive(Debug, Clone, PartialEq)]
pub struct LatencyReading {
    /// Round-trip time in milliseconds.
    pub ms: f32,
}

/// Frame rate of the foreground process.
#[derive(Debug, Clone, PartialEq)]
pub struct FpsReading {
    /// Frames per second.
    pub fps: f32,
}

/// The temperature of one physical disk in degrees Celsius (`DISK_TEMP`).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct DiskTemp {
    /// Number of the physical disk, the same numbering as [`VolumeInfo::physical_disk`].
    pub physical_disk: u32,
    /// Temperature in degrees Celsius.
    pub celsius: f32,
}

/// One tick's readings. Each field is `Some` exactly when its source was requested in that tick, and
/// then holds the reading or the reason it is unavailable. `CPU` and `CPU_DETAIL` both fill `cpu`,
/// `DISK_SPACE` and `DISK_IO` both fill `disk`, and `GPU`, `GPU_VRAM`, `GPU_TEMP` and `GPU_DETAIL`
/// all fill `gpu`, each with its own fields of [`GpuInfo`]. `CPU_CORES` fills `cpu_cores` only.
#[derive(Debug, Default, Clone, PartialEq)]
pub struct Sample {
    pub cpu: Option<Sampled<CpuReading>>,
    pub cpu_cores: Option<Sampled<CoreReadings>>,
    /// The normalized processor model (`CPU_MODEL`). An unreadable name is `Err`, and an empty name is `Ok("")`.
    pub cpu_model: Option<Sampled<String>>,
    /// The installed memory modules (`MEMORY_INFO`). `Err(NoSensor)` when the table cannot be read or lists no installed module.
    pub memory_info: Option<Sampled<MemoryInfo>>,
    pub memory: Option<Sampled<MemoryReading>>,
    /// The memory pressure (`MEMORY_PRESSURE`). `Some` exactly when `MEMORY_PRESSURE` was requested, and `Err`
    /// when the platform has no reading of it.
    pub memory_pressure: Option<Sampled<MemoryPressure>>,
    pub disk: Option<Sampled<DiskReading>>,
    pub network: Option<Sampled<NetworkReading>>,
    pub gpu: Option<Sampled<GpuReading>>,
    pub thermal: Option<Sampled<ThermalReading>>,
    pub processes: Option<Sampled<ProcessReading>>,
    /// The processes that use the network, most first (`NET_PROCESSES`). An empty list is a gap, as on the
    /// first reading after the source starts. `Err(NeedsElevation)` when the process is not elevated.
    pub net_processes: Option<Sampled<Vec<NetProcessRow>>>,
    /// Seconds since the system started (`UPTIME`). `Some` exactly when `UPTIME` was requested, and `Err` when
    /// the reading is unavailable.
    pub uptime_seconds: Option<Sampled<u64>>,
    /// The link of the active network interface (`NET_LINK`). `Some` exactly when `NET_LINK` was requested, and
    /// `Err` when the reading is unavailable.
    pub net_link: Option<Sampled<NetLink>>,
    /// Every fan (`FANS`). `Some` exactly when `FANS` was requested. An empty list is a machine without fans, and
    /// `Err` is a machine whose fans cannot be read. Both mean "show no fan".
    pub fans: Option<Sampled<Vec<FanReading>>>,
    /// The health of the solid-state disks that report it (`DISK_HEALTH`). `Some` exactly when `DISK_HEALTH` was
    /// requested. An empty list, and `Err`, both mean "show no health".
    pub disk_health: Option<Sampled<Vec<DiskHealth>>>,
    /// The power of each energy component and of the system (`ENERGY`). `Some` exactly when `ENERGY` was
    /// requested. `Err` is a machine that gives neither.
    pub energy: Option<Sampled<EnergyReading>>,
    /// The temperature of the internal disk in Celsius (`DISK_TEMP`). `Some` exactly when `DISK_TEMP` was requested.
    pub disk_temp_c: Option<Sampled<f32>>,
    /// One entry per physical disk that reported a temperature this tick (`DISK_TEMP`). `disk_temp_c` keeps the
    /// system-disk value.
    pub disk_temps: Vec<DiskTemp>,
    /// The temperature of the memory in Celsius (`MEM_TEMP`). `Some` exactly when `MEM_TEMP` was requested.
    pub memory_temp_c: Option<Sampled<f32>>,
    /// The temperature of the Wi-Fi module in Celsius (`WIFI_TEMP`). `Some` exactly when `WIFI_TEMP` was requested.
    /// The core shows it only when it is above zero and below 150 degrees Celsius.
    pub wifi_temp_c: Option<Sampled<f32>>,
    pub latency: Option<Sampled<LatencyReading>>,
    pub fps: Option<Sampled<FpsReading>>,
}

/// The state of one hardware sensor source. The core returns codes, and the shells own the words.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum SensorStatus {
    /// The source can be read.
    Ok,
    /// The source needs an elevated process.
    NeedsElevation,
    /// The source needs a driver that is not installed.
    DriverMissing,
    /// The source needs a driver that the system blocks.
    DriverBlocked,
    /// The operating system does not provide the source.
    Unsupported,
    /// The source is present but reports no sensor.
    NoSensor,
}

/// The status of each hardware sensor source (`ProbeResult::sensors`). `None` means the platform has no such
/// source, and the key is omitted.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct SensorStatuses {
    /// The processor temperature.
    pub cpu_temperature: Option<SensorStatus>,
    /// The temperature of the board.
    pub board: Option<SensorStatus>,
    /// The temperature of the memory.
    pub memory_temperature: Option<SensorStatus>,
    /// The power of the whole system.
    pub power: Option<SensorStatus>,
    /// The power of the GPU.
    pub gpu_power: Option<SensorStatus>,
}

/// What the hardware offers, mirroring `capabilities.json`. Each status is `Ok(())` when the source
/// can be sampled, or the reason it cannot.
#[derive(Debug, Clone, PartialEq)]
pub struct ProbeResult {
    pub cpu: Sampled<()>,
    pub memory: Sampled<()>,
    pub disk: Sampled<()>,
    pub network: Sampled<()>,
    pub gpu: Sampled<()>,
    pub thermal: Sampled<()>,
    pub processes: Sampled<()>,
    pub latency: Sampled<()>,
    pub fps: Sampled<()>,
    /// GPUs present now.
    pub gpus: Vec<GpuInfo>,
    /// Volumes present now.
    pub volumes: Vec<VolumeInfo>,
    /// Whether the frame-rate source is permitted (the "Performance Log Users" group).
    pub frame_rate_permission: Sampled<()>,
    /// The hardware sensor sources present now (`SensorStatuses`).
    pub sensors: SensorStatuses,
}

impl Default for ProbeResult {
    /// Every source available, with no GPUs, no volumes and no sensor source.
    fn default() -> Self {
        ProbeResult {
            cpu: Ok(()),
            memory: Ok(()),
            disk: Ok(()),
            network: Ok(()),
            gpu: Ok(()),
            thermal: Ok(()),
            processes: Ok(()),
            latency: Ok(()),
            fps: Ok(()),
            gpus: Vec::new(),
            volumes: Vec::new(),
            frame_rate_permission: Ok(()),
            sensors: SensorStatuses::default(),
        }
    }
}

/// Reads the platform sources. Each platform implements it, and [`fake::FakeSampler`] implements it
/// for tests. The shell calls it from its single tick thread (architecture Decision 4), so the
/// methods take `&mut self` and need no locking.
pub trait Sampler {
    /// Reports what the hardware offers. Called at start and after a device or permission change.
    fn probe(&mut self) -> ProbeResult;

    /// Reads the sources in `read` and nothing else (FR-029). The result is `Some` for each source
    /// in `read` and `None` for the others. A source that is not read is not read at all, so
    /// the call must be cheap.
    ///
    /// `keep` lists the sources whose handles, counters and cached state must stay open, although
    /// they are not read on this call (the background history reads, architecture Decision 2). A
    /// source only in `keep` gets `None`, as an unrequested source does. A sampler releases the
    /// handles of a source only when that source is in neither `read` nor `keep`.
    ///
    /// `now_mono_ms` is the shell's monotonic clock in milliseconds; samplers that compute rates
    /// themselves (GPU usage, process I/O) use the difference between calls.
    fn sample(&mut self, read: SourceSet, keep: SourceSet, now_mono_ms: u64) -> Sample;

    /// Sets the host that the latency probe pings: `gateway` or a user host. The probe runs only
    /// while `LATENCY` is requested. The default does nothing.
    fn set_latency_target(&mut self, _target: &str) {}

    /// Enables or disables the frame-rate feature. The frame-rate consumer exists only while the
    /// feature is enabled and `FPS` is requested. The default does nothing.
    fn set_fps_enabled(&mut self, _enabled: bool) {}

    /// Sets how many process rows a panel lists (the `process_rows` setting, 1 to [`MAX_PROCESS_ROWS`]).
    /// The process samplers keep that many rows per ranking, so a larger value costs more names per tick.
    /// The default does nothing.
    fn set_process_rows(&mut self, _rows: usize) {}

    /// Stops the optional readings while sampling is paused (display off, session lock or suspend): the
    /// latency probe, and the panel-only and process readers, which are released as a tick releases a source
    /// that is no longer wanted. The core calls it once when a pause begins, not on every paused tick. The next
    /// `sample` that requests a reading opens it again, so there is no resume call. The default does nothing.
    fn suspend_optional(&mut self) {}
}

/// True when the state of a source is released: it is neither read on this call nor in the keep set
/// (contracts.md section 6). Every sampler decides the release of a source through this one rule.
#[cfg_attr(not(any(target_os = "macos", windows)), allow(dead_code))]
pub(crate) fn releases_state(read: bool, keep: bool) -> bool {
    !read && !keep
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn state_is_released_only_outside_read_and_keep() {
        assert!(releases_state(false, false));
        assert!(!releases_state(true, false), "a read call updates it");
        assert!(!releases_state(false, true), "a kept source keeps it");
        assert!(!releases_state(true, true));
    }

    const ALL_SOURCES: [SourceSet; 27] = [
        SourceSet::CPU,
        SourceSet::CPU_DETAIL,
        SourceSet::MEMORY,
        SourceSet::DISK_SPACE,
        SourceSet::DISK_IO,
        SourceSet::NETWORK,
        SourceSet::GPU,
        SourceSet::GPU_DETAIL,
        SourceSet::GPU_VRAM,
        SourceSet::GPU_TEMP,
        SourceSet::THERMAL,
        SourceSet::PROCESSES,
        SourceSet::LATENCY,
        SourceSet::FPS,
        SourceSet::CPU_CORES,
        SourceSet::CPU_MODEL,
        SourceSet::MEMORY_INFO,
        SourceSet::NET_PROCESSES,
        SourceSet::UPTIME,
        SourceSet::NET_LINK,
        SourceSet::FANS,
        SourceSet::MEMORY_PRESSURE,
        SourceSet::ENERGY,
        SourceSet::DISK_HEALTH,
        SourceSet::MEM_TEMP,
        SourceSet::DISK_TEMP,
        SourceSet::WIFI_TEMP,
    ];

    const REASONS: [Reason; 9] = [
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

    #[test]
    fn source_flags_are_distinct_single_bits() {
        let mut all = SourceSet::empty();
        for source in ALL_SOURCES {
            assert_eq!(source.0.count_ones(), 1);
            assert!(
                !all.contains(source),
                "flag {:#x} overlaps another",
                source.0
            );
            all.insert(source);
        }
        assert_eq!(all.0.count_ones(), 27);
        // Bit 9 (the removed battery source) is not used by any source, so the other flags keep their values.
        assert_eq!(all.0 & (1 << 9), 0, "bit 9 is reserved");
        assert_eq!(SourceSet::CPU_CORES.0, 1 << 15);
        assert_eq!(SourceSet::NET_PROCESSES.0, 1 << 18);
        assert_eq!(SourceSet::UPTIME.0, 1 << 19);
        assert_eq!(SourceSet::NET_LINK.0, 1 << 20);
        assert_eq!(SourceSet::FANS.0, 1 << 21);
        assert_eq!(SourceSet::MEMORY_PRESSURE.0, 1 << 22);
        assert_eq!(SourceSet::ENERGY.0, 1 << 23);
        assert_eq!(SourceSet::DISK_HEALTH.0, 1 << 24);
        assert_eq!(SourceSet::MEM_TEMP.0, 1 << 25);
        assert_eq!(SourceSet::DISK_TEMP.0, 1 << 26);
        assert_eq!(SourceSet::WIFI_TEMP.0, 1 << 27);
        assert_eq!(SourceSet::CPU_MODEL.0, 1 << 16);
        assert_eq!(SourceSet::MEMORY_INFO.0, 1 << 17);
    }

    #[test]
    fn gpu_flags_are_separate_sources() {
        // Usage, video memory and temperature each have a flag, so that a tick reads only the
        // GPU values that a visible indicator or the open GPU panel needs.
        assert!(!SourceSet::GPU.contains(SourceSet::GPU_VRAM));
        assert!(!SourceSet::GPU.contains(SourceSet::GPU_TEMP));
        assert!(!SourceSet::GPU_VRAM.contains(SourceSet::GPU_TEMP));
        assert_eq!(SourceSet::GPU_VRAM.0, 1 << 13);
        assert_eq!(SourceSet::GPU_TEMP.0, 1 << 14);
    }

    #[test]
    fn source_set_default_is_empty() {
        let set = SourceSet::default();
        assert!(set.is_empty());
        assert_eq!(set, SourceSet::empty());
        assert!(!set.contains(SourceSet::CPU));
    }

    #[test]
    fn source_set_insert_and_remove() {
        let mut set = SourceSet::empty();
        set.insert(SourceSet::CPU);
        assert!(set.contains(SourceSet::CPU));
        assert!(!set.contains(SourceSet::MEMORY));

        set.insert(SourceSet::MEMORY);
        set.remove(SourceSet::CPU);
        assert!(!set.contains(SourceSet::CPU));
        assert!(set.contains(SourceSet::MEMORY));

        set.remove(SourceSet::MEMORY);
        assert!(set.is_empty());
    }

    #[test]
    fn source_set_union_and_contains_all_of_other() {
        let both = SourceSet::CPU.union(SourceSet::GPU);
        assert!(both.contains(SourceSet::CPU));
        assert!(both.contains(SourceSet::GPU));
        assert!(both.contains(SourceSet::CPU.union(SourceSet::GPU)));
        assert!(!both.contains(SourceSet::CPU.union(SourceSet::MEMORY)));
        assert!(both.contains(SourceSet::empty()));
        assert_eq!(SourceSet::empty().union(SourceSet::FPS), SourceSet::FPS);
    }

    #[test]
    fn reason_codes_match_the_contract_and_round_trip() {
        for (index, reason) in REASONS.iter().enumerate() {
            let code = index as u8 + 1;
            assert_eq!(reason.code(), code);
            assert_eq!(Reason::from_code(code), Some(*reason));
        }
    }

    #[test]
    fn reason_from_code_rejects_zero_and_unknown_codes() {
        assert_eq!(Reason::from_code(0), None);
        assert_eq!(Reason::from_code(10), None);
        assert_eq!(Reason::NeedsElevation.code(), 9);
        assert_eq!(Reason::from_code(u8::MAX), None);
    }

    #[test]
    fn default_probe_reports_every_source_available() {
        let probe = ProbeResult::default();
        assert_eq!(probe.cpu, Ok(()));
        assert_eq!(probe.fps, Ok(()));
        assert_eq!(probe.frame_rate_permission, Ok(()));
        assert!(probe.gpus.is_empty());
        assert!(probe.volumes.is_empty());
    }

    #[test]
    fn default_sample_requests_nothing() {
        let sample = Sample::default();
        assert_eq!(sample.cpu, None);
        assert_eq!(sample.cpu_cores, None);
        assert_eq!(sample.cpu_model, None);
        assert_eq!(sample.memory_info, None);
        assert_eq!(sample.network, None);
        assert_eq!(sample.fps, None);
        assert_eq!(sample.net_processes, None);
        assert_eq!(sample.uptime_seconds, None);
        assert_eq!(sample.net_link, None);
        assert_eq!(sample.fans, None);
        assert_eq!(sample.memory_pressure, None);
        assert_eq!(sample.disk_health, None);
        assert_eq!(sample.energy, None);
        assert_eq!(sample.disk_temp_c, None);
        assert_eq!(sample.memory_temp_c, None);
        assert_eq!(sample.wifi_temp_c, None);
    }

    #[test]
    fn zone_kind_defaults_to_other() {
        assert_eq!(ZoneKind::default(), ZoneKind::Other);
    }

    #[test]
    fn default_sample_has_no_disk_temps() {
        let sample = Sample::default();
        assert!(sample.disk_temps.is_empty());
    }

    #[test]
    fn default_probe_reports_no_sensor_source() {
        let probe = ProbeResult::default();
        assert_eq!(probe.sensors, SensorStatuses::default());
        assert_eq!(probe.sensors.cpu_temperature, None);
        assert_eq!(probe.sensors.board, None);
        assert_eq!(probe.sensors.memory_temperature, None);
        assert_eq!(probe.sensors.power, None);
        assert_eq!(probe.sensors.gpu_power, None);
    }
}
