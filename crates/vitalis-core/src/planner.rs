//! Planner that selects which sensor sources to sample on each tick.
//!
//! The planner turns the settings, the open panel and the optional readings into one [`SourceSet`]
//! per tick (architecture Decision 11, FR-021, FR-022d and FR-029). The sampler reads nothing that is
//! not in that set, so a disabled indicator or optional reading costs no sampling.

use crate::catalog::Module;
use crate::settings::Settings;
use vitalis_sensors::SourceSet;

/// Shortest time between two disk-space requests, in milliseconds (architecture Decision 11).
const DISK_SPACE_INTERVAL_MS: u64 = 60_000;

/// Chooses the sources to sample on each tick. It keeps only the timing state that the disk-space
/// rule needs.
#[derive(Debug, Default)]
pub struct Planner {
    /// Monotonic time of the last disk-space request, `None` before the first one.
    last_disk_space_ms: Option<u64>,
    /// Set when disk space is due whatever the interval says: the disk panel opened, or a volume
    /// changed. It stays set until a tick requests disk space.
    disk_space_due: bool,
    /// The panel open on the previous tick, to see when the disk panel opens.
    previous_panel: Option<Module>,
}

impl Planner {
    /// A planner with no history. Its first tick requests disk space.
    pub fn new() -> Self {
        Self::default()
    }

    /// Returns the sources to sample on the tick at `now_mono_ms`, the shell's monotonic clock in
    /// milliseconds. Calls must come in clock order; a clock that goes back is treated as a reset.
    pub fn plan(
        &mut self,
        settings: &Settings,
        open_panel: Option<Module>,
        now_mono_ms: u64,
    ) -> SourceSet {
        let mut wanted = SourceSet::empty();

        // A visible indicator needs its value sources. A hidden one needs them only when its history
        // is kept (FR-022d). Nothing else is added for it.
        for item in &settings.indicators {
            if item.visible || item.keep_history_hidden {
                wanted.insert(sources_for_indicator(&item.id, false));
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
        wanted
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
