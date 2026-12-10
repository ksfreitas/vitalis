//! Planner that selects which sensor sources to sample on each tick.
//!
//! The planner turns the settings, the open panel and the optional readings into one [`Plan`] per
//! tick (architecture Decision 11, FR-021, FR-022d and FR-029). The plan has two sets. The sampler
//! reads nothing that is not in `read`, so a disabled indicator or optional reading costs no sampling.
//! The sources in `keep` stay open without being read: they are the history sources of the monitored
//! modules between two background reads (popup-history-storage, Decision 2).

use crate::background::BackgroundDue;
use crate::catalog::Module;
use crate::settings::Settings;
use vitalis_sensors::SourceSet;

/// Shortest time between two disk-space requests, in milliseconds (architecture Decision 11).
const DISK_SPACE_INTERVAL_MS: u64 = 60_000;

/// What the sampler does on one tick: the sources it reads and the sources it keeps open.
///
/// A source is never in both sets. A sampler releases the handles of a source only when it is in
/// neither set.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Plan {
    /// The sources to read on this tick.
    pub read: SourceSet,
    /// The sources whose handles stay open although they are not read on this tick.
    pub keep: SourceSet,
}

/// Chooses the sources to sample on each tick. It keeps only the timing state that the disk-space
/// rule and the background history reads need.
#[derive(Debug, Default)]
pub struct Planner {
    /// Monotonic time of the last disk-space request, `None` before the first one.
    last_disk_space_ms: Option<u64>,
    /// Set when disk space is due whatever the interval says: the disk panel opened, or a volume
    /// changed. It stays set until a tick requests disk space.
    disk_space_due: bool,
    /// The panel open on the previous tick, to see when the disk panel opens.
    previous_panel: Option<Module>,
    /// When the history sources of the monitored modules are read (FR-022a).
    background: BackgroundDue,
    /// The history sources of the previous tick, to see when a module becomes monitored.
    previous_history: SourceSet,
}

impl Planner {
    /// A planner with no history. Its first tick requests disk space.
    pub fn new() -> Self {
        Self::default()
    }

    /// Returns the plan for the tick at `now_mono_ms`, the shell's monotonic clock in milliseconds.
    /// Calls must come in clock order; a clock that goes back is treated as a reset.
    ///
    /// `read` holds the value sources of the monitored indicators, the open panel's sources, the
    /// enabled optional readings and, on a tick when the background history interval is due, the
    /// history sources of the monitored modules. `keep` holds those history sources on the other ticks.
    pub fn plan(
        &mut self,
        settings: &Settings,
        open_panel: Option<Module>,
        now_mono_ms: u64,
    ) -> Plan {
        let mut wanted = SourceSet::empty();
        let mut history = SourceSet::empty();

        // A visible indicator needs its value sources. A hidden one needs them only when its history
        // is kept (FR-022d). Its module is then monitored: the module's history sources are kept
        // open and read in the background. Nothing else is added for an unmonitored indicator.
        for item in &settings.indicators {
            if item.visible || item.keep_history_hidden {
                wanted.insert(sources_for_indicator(&item.id, false));
                if let Some(module) = module_of(&item.id) {
                    history.insert(history_sources(module));
                }
            }
        }

        // A disk setting with no `disk:<slot>` indicator entry has nothing hidden to honor, so it keeps its
        // history like a hidden indicator with the default `keep_history_hidden` (owner decision of 2026-12-06).
        // The history gate (`KeptHistory::disk_indicator_kept`) records it the same way, so the planner reads it.
        for disk in &settings.disks {
            let listed = settings.indicators.iter().any(|item| {
                item.id
                    .strip_prefix("disk:")
                    .and_then(|digits| digits.parse::<u8>().ok())
                    == Some(disk.slot)
            });
            if !listed {
                wanted.insert(value_sources("disk", Module::Disk));
                history.insert(history_sources(Module::Disk));
            }
        }

        // The open panel adds its panel-only sources and its process list (FR-021).
        if let Some(module) = open_panel {
            wanted.insert(panel_sources(module));
        }

        // Disk space is rate-limited, so it is taken out here and added back below only when due.
        let disk_space_wanted = wanted.contains(SourceSet::DISK_SPACE);
        wanted.remove(SourceSet::DISK_SPACE);

        let disk_panel_opened =
            open_panel == Some(Module::Disk) && self.previous_panel != Some(Module::Disk);
        self.previous_panel = open_panel;
        if disk_panel_opened {
            self.disk_space_due = true;
        }
        if disk_space_wanted && self.disk_space_is_due(now_mono_ms) {
            wanted.insert(SourceSet::DISK_SPACE);
            self.last_disk_space_ms = Some(now_mono_ms);
            self.disk_space_due = false;
        }

        // Optional readings: each one is requested only while enabled (FR-029). The latency prober
        // and the frame-rate consumer run only while their flag is requested.
        if settings.latency.enabled {
            wanted.insert(SourceSet::LATENCY);
        }
        if settings.fps.enabled {
            wanted.insert(SourceSet::FPS);
        }

        // The history sources are read once per background interval and kept open on the other ticks
        // (FR-022a). Nothing is monitored, nothing is due: the state is not touched. A module that
        // becomes monitored is read on its first tick instead of waiting for the interval.
        let mut keep = SourceSet::empty();
        if !history.is_empty() {
            if !self.previous_history.contains(history) {
                self.background.request();
            }
            if self
                .background
                .check(now_mono_ms, background_interval_ms(settings))
            {
                wanted.insert(history);
            } else {
                keep = history;
                keep.remove(wanted);
            }
        }
        self.previous_history = history;
        Plan { read: wanted, keep }
    }

    /// Makes the next tick read the history sources of the monitored modules, whatever the interval
    /// says. The core calls it on resume, because a pause releases the kept sources and a delta source
    /// needs a read to set its baseline again (FR-022a).
    pub fn request_background(&mut self) {
        self.background.request();
    }

    /// The monotonic time of the next background read, `None` when it is due on the next tick or
    /// nothing was read yet. The engine uses it to leave the window of that read to the real sample.
    pub fn next_background_ms(&self, settings: &Settings) -> Option<u64> {
        self.background
            .next_due_ms(background_interval_ms(settings))
    }

    /// Requests disk space on the next tick, whatever the interval says. The shell calls it when a
    /// volume arrives or leaves.
    pub fn notify_volume_change(&mut self) {
        self.disk_space_due = true;
    }

    /// True when disk space may be requested now: it is due by a panel or volume change, it was never
    /// requested, or the interval has passed. A clock that went back counts as due.
    fn disk_space_is_due(&self, now_mono_ms: u64) -> bool {
        if self.disk_space_due {
            return true;
        }
        match self.last_disk_space_ms {
            None => true,
            Some(last) => now_mono_ms < last || now_mono_ms - last >= DISK_SPACE_INTERVAL_MS,
        }
    }
}

/// The background history interval of `settings` in milliseconds, at least one second.
fn background_interval_ms(settings: &Settings) -> u64 {
    u64::from(settings.history_interval_s.max(1)) * 1_000
}

/// The sources that indicator `id` needs. With `detail` false these are its value sources. With
/// `detail` true they also include the panel-only sources of its module. An unknown id needs
/// nothing.
///
/// This is a plain mapping. The planner applies the disk-space rate limit on top of it.
pub fn sources_for_indicator(id: &str, detail: bool) -> SourceSet {
    let Some(module) = module_of(id) else {
        return SourceSet::empty();
    };
    let value = value_sources(id, module);
    if detail {
        value.union(panel_sources(module))
    } else {
        value
    }
}

/// The sources that indicator `id` of `module` needs for its value. Each GPU indicator has its own
/// flag: `gpu` the usage walk, `vram` the video memory and `gtp` the temperature.
fn value_sources(id: &str, module: Module) -> SourceSet {
    match module {
        Module::Cpu => SourceSet::CPU,
        Module::Gpu => match id {
            "vram" => SourceSet::GPU_VRAM,
            "gtp" => SourceSet::GPU_TEMP,
            _ => SourceSet::GPU,
        },
        Module::Mem => SourceSet::MEMORY,
        Module::Disk => SourceSet::DISK_SPACE.union(SourceSet::DISK_IO),
        Module::Net => SourceSet::NETWORK,
        Module::Tmp => SourceSet::THERMAL,
    }
}

/// The history sources of a monitored `module`: the readings that feed the stored series of its panel
/// rows (contracts section 6). They are kept open while the panel is closed and read once per
/// background interval. The sources that the indicator already reads every tick are part of the set, so
/// they stay in `read` on every tick. It never holds a process list or a text-only source
/// (`PROCESSES`, `NET_PROCESSES`, `DISK_HEALTH`, `NET_LINK`, `UPTIME`, `CPU_MODEL`, `MEMORY_INFO`), and it
/// leaves out `DISK_SPACE`, which has its own limiter.
pub fn history_sources(module: Module) -> SourceSet {
    match module {
        Module::Cpu => SourceSet::CPU_DETAIL
            .union(SourceSet::CPU_CORES)
            .union(SourceSet::THERMAL)
            .union(SourceSet::ENERGY),
        Module::Mem => SourceSet::MEMORY
            .union(SourceSet::MEM_TEMP)
            .union(SourceSet::MEMORY_PRESSURE),
        Module::Disk => SourceSet::DISK_IO.union(SourceSet::DISK_TEMP),
        Module::Net => SourceSet::NETWORK.union(SourceSet::WIFI_TEMP),
        Module::Gpu => SourceSet::GPU
            .union(SourceSet::GPU_VRAM)
            .union(SourceSet::GPU_TEMP)
            .union(SourceSet::GPU_DETAIL),
        Module::Tmp => SourceSet::THERMAL
            .union(SourceSet::FANS)
            .union(SourceSet::ENERGY)
            .union(SourceSet::WIFI_TEMP)
            .union(SourceSet::MEM_TEMP),
    }
}

/// The sources that the open panel of `module` adds. Each panel lists the value source it shows,
/// except memory, which the commit charge needs even when the memory indicator is hidden, and which also
/// lists the installed modules (`MEMORY_INFO`) and the memory pressure (`MEMORY_PRESSURE`). The CPU panel also lists the thermal source for its
/// temperature subtitle (FR-002), even when Tmp is hidden, the usage of each logical processor for its
/// ring card (`CPU_CORES`), the processor model (`CPU_MODEL`) and the system uptime for its uptime
/// number (`UPTIME`). The network panel also lists the processes that use the network (`NET_PROCESSES`,
/// ADR 0009), the link of the active interface (`NET_LINK`) and the Wi-Fi module temperature (`WIFI_TEMP`). The
/// temperature panel also lists the fan speeds (`FANS`) and the power of the components and of the system
/// (`ENERGY`), which the CPU panel lists too (it reads its processor power from it). The memory and temperature panels list the memory temperature (`MEM_TEMP`), and the disk panel the
/// temperature of the internal disk (`DISK_TEMP`). Each of those readings is open only while its panel is.
/// The disk panel also lists the health of the solid-state disks (`DISK_HEALTH`).
fn panel_sources(module: Module) -> SourceSet {
    match module {
        Module::Cpu => SourceSet::CPU_DETAIL
            .union(SourceSet::CPU_CORES)
            .union(SourceSet::CPU_MODEL)
            .union(SourceSet::UPTIME)
            .union(SourceSet::PROCESSES)
            .union(SourceSet::THERMAL)
            .union(SourceSet::ENERGY),
        // The GPU panel reads its power from `GpuInfo.power_w`, which GPU_DETAIL fills, so it does not ask for ENERGY.
        Module::Gpu => SourceSet::GPU
            .union(SourceSet::GPU_VRAM)
            .union(SourceSet::GPU_TEMP)
            .union(SourceSet::GPU_DETAIL)
            .union(SourceSet::PROCESSES),
        Module::Mem => SourceSet::MEMORY
            .union(SourceSet::PROCESSES)
            .union(SourceSet::MEMORY_INFO)
            .union(SourceSet::MEM_TEMP)
            .union(SourceSet::MEMORY_PRESSURE),
        Module::Disk => SourceSet::DISK_SPACE
            .union(SourceSet::DISK_IO)
            .union(SourceSet::PROCESSES)
            .union(SourceSet::DISK_HEALTH)
            .union(SourceSet::DISK_TEMP),
        // The network panel also lists the processes that use the network, while it is open (ADR 0009), the link of
        // the active interface, and the Wi-Fi module temperature, which its popup shows in the Wi-Fi line.
        Module::Net => SourceSet::NETWORK
            .union(SourceSet::NET_PROCESSES)
            .union(SourceSet::NET_LINK)
            .union(SourceSet::WIFI_TEMP),
        // The temperature panel also lists the fans (`FANS`), whose connection is open only while it is open.
        // The power of the components and of the system (`ENERGY`) is shared with the CPU panel. The Wi-Fi
        // module temperature (`WIFI_TEMP`) is its own source, read only while this panel or the Network panel is open.
        // The memory temperature (`MEM_TEMP`) is listed by the Memory panel and by this one.
        Module::Tmp => SourceSet::THERMAL
            .union(SourceSet::FANS)
            .union(SourceSet::ENERGY)
            .union(SourceSet::WIFI_TEMP)
            .union(SourceSet::MEM_TEMP),
    }
}

/// The module of an indicator id, or `None` for an unknown id. It mirrors the ids of
/// `catalog::indicator` without allocating, because the planner runs on every tick.
fn module_of(id: &str) -> Option<Module> {
    match id {
        "cpu" => Some(Module::Cpu),
        "gpu" | "gtp" | "vram" => Some(Module::Gpu),
        "mem" => Some(Module::Mem),
        "net.down" | "net.up" => Some(Module::Net),
        "tmp" => Some(Module::Tmp),
        _ if is_disk_id(id) => Some(Module::Disk),
        _ => None,
    }
}

/// True for `disk:0` to `disk:7`, the disk ids that the catalog accepts.
fn is_disk_id(id: &str) -> bool {
    match id.strip_prefix("disk:") {
        Some(slot) => matches!(slot.as_bytes(), [b'0'..=b'7']),
        None => false,
    }
}
