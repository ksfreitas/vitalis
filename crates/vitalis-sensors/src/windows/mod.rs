//! Windows samplers: counters and sensors read through the Win32 APIs.
//!
//! [`WindowsSampler`] is the [`Sampler`] of this platform. It owns one sampler per source, calls only
//! the ones whose flags are in `wanted` (architecture Decisions 3, 4 and 11), and answers the
//! capability probe. The optional readings (latency and frame rate) start only while the tick plan
//! requests them and stop when it stops requesting them (FR-029, contracts.md "Optional reading").

mod battery_rate;
pub mod cpu;
mod cpu_cores;
mod cpu_model;
pub mod disk;
mod disk_health;
mod energy;
pub mod fps_etw;
pub mod gpu;
mod hw_sensors;
pub mod latency;
pub mod memory;
mod memory_info;
mod net_link;
pub mod net_processes;
pub mod network;
mod nvml;
#[allow(dead_code)]
mod pawnio;
pub mod processes;
pub mod thermal;
mod uptime;

use self::battery_rate::BatterySampler;
use self::cpu::CpuSampler;
use self::cpu_model::CpuModelSampler;
use self::disk::DiskSampler;
use self::disk_health::{DiskHealthSampler, LiveDisks};
use self::energy::EnergySampler;
use self::fps_etw::{is_performance_log_users_member, FpsSampler};
use self::gpu::GpuSampler;
use self::hw_sensors::{board_fans, CpuHw, HwSensors, WinOpener};
use self::latency::LatencySampler;
use self::memory::MemorySampler;
use self::memory_info::MemoryInfoSampler;
use self::net_link::NetLinkSampler;
use self::net_processes::NetProcessSampler;
use self::network::NetworkSampler;
use self::nvml::{NvmlDll, NvmlPower};
use self::processes::ProcessSampler;
use self::thermal::{merge_zones, tier_b_zones, ThermalSampler};
use self::uptime::UptimeSampler;
use crate::{
    releases_state, EnergyReading, FpsReading, PowerComponent, ProbeResult, Reason, Sample,
    Sampled, Sampler, SensorStatus, SourceSet,
};

/// Rows a process sampler keeps until `set_process_rows` says otherwise. It is the Windows default of `process_rows`,
/// the same value as `DEFAULT_PROCESS_ROWS` of the core on Windows.
pub(crate) const DEFAULT_ROWS: usize = 4;

/// The Windows sampler: one sampler per source, the capability probe, and the settings of the
/// optional readings that the shell switches on.
pub struct WindowsSampler {
    cpu: CpuSampler,
    /// The processor model, read once by the first request of `CPU_MODEL` (panel only).
    cpu_model: CpuModelSampler,
    memory: MemorySampler,
    /// The installed memory modules, read once by the first request of `MEMORY_INFO` (panel only).
    memory_info: MemoryInfoSampler,
    disk: DiskSampler,
    /// The disk health and the disk temperatures (Disk panel only, ADR 0017). The health is kept for ten minutes. The
    /// temperatures of all connected disks are read on every sample, and only the disk numbers are kept. The first tick
    /// that does not ask for them drops the kept health and the kept disk numbers.
    disk_health: DiskHealthSampler,
    network: NetworkSampler,
    gpu: GpuSampler,
    /// NVIDIA board power from NVML. The library is loaded only while GPU_DETAIL or ENERGY is requested, and released
    /// on the first tick that requests neither, and in `suspend_optional` (architecture Decision 3).
    nvml: NvmlPower<NvmlDll>,
    /// The Tier B sources (architecture Decisions 1 and 17): the processor, the board and the memory. Each opens only
    /// while its plan bit asks for it, and only in an elevated process (ADR 0010 and ADR 0018).
    hw: HwSensors<WinOpener>,
    thermal: ThermalSampler,
    /// The power of each energy component and of the system (ENERGY, Decision 2). The PDH query is open only while
    /// ENERGY is requested, and the first tick without it releases the query.
    energy: EnergySampler,
    /// True once the energy meter was sampled on the query that is open. The first sample of a query only takes its
    /// baseline, so the RAPL fallback waits for the next tick. Cleared with the query, in `release` and `suspend_optional`.
    energy_sampled: bool,
    /// True when this process is elevated, read once in `new` (ADR 0010). The RAPL fallback needs it.
    elevated: bool,
    /// The battery discharge rate, the system power when PSYS is absent (ENERGY, Decision 5). The devices are read
    /// only while ENERGY is requested and PSYS is absent.
    battery: BatterySampler,
    processes: ProcessSampler,
    /// The per-process network list (T149, ADR 0009). Its ETW session runs only while NET_PROCESSES is requested
    /// and the process is elevated.
    net_processes: NetProcessSampler,
    /// The system uptime (panel only). Each request is one counter read, and nothing is kept between them.
    uptime: UptimeSampler,
    /// The link of the active network interface (panel only). The WLAN handle is open only while NET_LINK is
    /// requested, and `release` closes it on a tick that does not request it.
    net_link: NetLinkSampler,
    /// The latency probe (T109). Its worker thread runs only while LATENCY is requested with a valid target.
    latency: LatencySampler,
    /// True while the latency probe is started. A tick without the source then makes no call.
    latency_running: bool,
    /// The frame-rate consumer (T110). Its ETW session runs only while FPS is requested and the switch is on.
    fps: FpsSampler,
    /// True while the frame-rate session is requested and started. A tick without the source makes no call.
    fps_running: bool,
    /// True when the last start of the frame-rate session succeeded and its consumer has not ended on its own
    /// since. A consumer that ended is started again; a start that failed is not retried on each tick.
    fps_started: bool,
    /// The frame-rate permission, checked on first need and kept until the next `probe`.
    permission: Option<Sampled<()>>,
    /// The latency host set by the shell, kept for [`WindowsSampler::latency_target`].
    latency_target: Option<String>,
    /// The frame-rate switch set by the shell.
    fps_enabled: bool,
}

impl Default for WindowsSampler {
    fn default() -> Self {
        Self::new()
    }
}

impl WindowsSampler {
    /// Creates the samplers. Nothing is read or opened here, except that the network sampler
    /// registers its interface-change notification. The latency probe and the frame-rate session are
    /// created idle: no thread, handle or session exists until a tick requests them.
    pub fn new() -> Self {
        let elevated = process_elevated();
        WindowsSampler {
            cpu: CpuSampler::new(),
            cpu_model: CpuModelSampler::default(),
            memory: MemorySampler::new(),
            memory_info: MemoryInfoSampler::default(),
            disk: DiskSampler::new(),
            disk_health: DiskHealthSampler::new(),
            network: NetworkSampler::new(),
            gpu: GpuSampler::new(),
            nvml: NvmlPower::system(),
            hw: HwSensors::new(WinOpener, elevated, pawnio::amd_cpu::cpu_ident()),
            thermal: ThermalSampler::new(),
            energy: EnergySampler::new(),
            energy_sampled: false,
            elevated,
            battery: BatterySampler::new(),
            processes: ProcessSampler::new(),
            net_processes: NetProcessSampler::new(),
            uptime: UptimeSampler,
            net_link: NetLinkSampler::default(),
            latency: LatencySampler::new(),
            latency_running: false,
            fps: FpsSampler::new(),
            fps_running: false,
            fps_started: false,
            permission: None,
            latency_target: None,
            fps_enabled: false,
        }
    }

    /// The latency host most recently set by the shell, if any.
    pub fn latency_target(&self) -> Option<&str> {
        self.latency_target.as_deref()
    }

    /// The frame-rate switch most recently set by the shell. `false` until it is set.
    pub fn fps_enabled(&self) -> bool {
        self.fps_enabled
    }

    /// The frame-rate permission: `Ok` when the user is in Performance Log Users, else
    /// `NeedsPerfLogUsers`. The check runs once and is kept until the next `probe`.
    fn frame_rate_permission(&mut self) -> Sampled<()> {
        if let Some(known) = self.permission {
            return known;
        }
        let status = if is_performance_log_users_member() {
            Ok(())
        } else {
            Err(Reason::NeedsPerfLogUsers)
        };
        self.permission = Some(status);
        status
    }

    /// The latency source's status: `Ok` for a valid target, else `NotConfigured`. It sends nothing.
    fn latency_status(&self) -> Sampled<()> {
        if self.latency.target_is_valid() {
            Ok(())
        } else {
            Err(Reason::NotConfigured)
        }
    }

    /// Starts or stops the latency probe so that it runs while `requested` is true. The probe is not
    /// started again while it runs, so a tick that keeps requesting it costs one bool check.
    fn set_latency_running(&mut self, requested: bool) {
        if requested != self.latency_running {
            self.latency_running = requested;
            self.latency.set_enabled(requested);
        }
    }

    /// Starts or stops the frame-rate session so that it runs while `requested` is true, and only with the
    /// permission. Without the permission no session is started and the reason is kept for the reading.
    /// A failed start is not retried on each tick: the session is retried only after a stop and a new start.
    /// A session whose consumer thread ended on its own is started again, because `is_running` is then false.
    fn set_frame_rate_running(&mut self, requested: bool) {
        let on = requested && self.frame_rate_permission().is_ok();
        let stopped_on_its_own = self.fps_started && !self.fps.is_running();
        if on != self.fps_running || (on && stopped_on_its_own) {
            self.fps_running = on;
            self.fps.set_enabled(on);
            self.fps_started = on && self.fps.is_running();
        }
    }

    /// The frame-rate reading for a tick that requests it. Without the permission the reason is
    /// `NeedsPerfLogUsers`. Otherwise the reading comes from the session, which reports `NotConfigured` while
    /// the switch is off, or the reason of a failed start.
    fn frame_rate_reading(&mut self) -> Sampled<FpsReading> {
        self.frame_rate_permission()?;
        self.fps.latest()
    }
}

impl Sampler for WindowsSampler {
    fn probe(&mut self) -> ProbeResult {
        // The probe runs after a device or permission change, so the membership is checked again.
        self.permission = None;
        // The Tier B sources are reported, never opened, by the probe (architecture Decision 17). A source that has
        // not been tried reads NeedsElevation without an elevated process and nothing with one.
        let sensors = self.hw.statuses();
        // The thermal source: ACPI zones first, then the Tier B processor temperature (FR-016). The Tier B answer comes from
        // the module files, the elevation and the processor status (`tier_b_thermal`), so the probe opens no device (see
        // `HwSensors::thermal_probe`).
        let acpi_thermal = self.thermal.probe();
        let thermal = thermal_available(
            acpi_thermal,
            tier_b_thermal(
                sensors.cpu_temperature,
                self.hw.thermal_probe(pawnio::modules::module_present),
            ),
        );
        let (gpu, gpus) = self.gpu.probe();
        let (disk, volumes) = self.disk.probe();
        // The frame rate is available when the permission is. The session is not started by the probe.
        let frame_rate_permission = self.frame_rate_permission();
        ProbeResult {
            cpu: self.cpu.probe(),
            memory: self.memory.probe(),
            disk,
            network: self.network.probe(),
            gpu,
            thermal,
            // The process list has no probe. A failed list query gives an empty list rather than a
            // reason (processes.rs), so the source is always available.
            processes: Ok(()),
            // The latency probe sends nothing here: an invalid target is the only unavailable case.
            latency: self.latency_status(),
            fps: frame_rate_permission,
            gpus,
            volumes,
            frame_rate_permission,
            sensors,
        }
    }

    fn sample(&mut self, wanted: SourceSet, keep: SourceSet, now_mono_ms: u64) -> Sample {
        let mut sample = Sample::default();

        // CPU totals on every tick. The per-core times and the frequency while CPU_DETAIL is read, by a panel or a due
        // background read, and the usage of each logical processor (CPU_CORES) from the same processor-times read.
        let cpu_detail = wanted.contains(SourceSet::CPU_DETAIL);
        let cpu_cores = wanted.contains(SourceSet::CPU_CORES);
        let cpu_totals = cpu_detail || wanted.contains(SourceSet::CPU);
        // The frequency query and the per-processor usage are released only when their source is in neither set.
        // A kept source that is not read keeps its state, so that the next read right after has a value.
        let keep_detail = keep.contains(SourceSet::CPU_DETAIL);
        let keep_cores = keep.contains(SourceSet::CPU_CORES);
        if cpu_totals || cpu_cores {
            let (totals, usage) = self
                .cpu
                .read(cpu_detail, cpu_cores, keep_detail, keep_cores);
            if cpu_totals {
                sample.cpu = Some(totals);
            }
            sample.cpu_cores = usage;
        } else {
            self.cpu.release_unkept(keep_detail, keep_cores);
        }

        // The processor model is read by the first request only and kept (panel only, see cpu_model.rs).
        if wanted.contains(SourceSet::CPU_MODEL) {
            sample.cpu_model = Some(self.cpu_model.sample());
        }

        // The uptime is one counter read per request and nothing is kept (panel only, see uptime.rs).
        if wanted.contains(SourceSet::UPTIME) {
            sample.uptime_seconds = Some(self.uptime.sample());
        }

        // The link of the active interface is read only while the Network panel asks for it. Without the request
        // the WLAN handle and the cached reading are released (disabled means free, see net_link.rs).
        if wanted.contains(SourceSet::NET_LINK) {
            sample.net_link = Some(self.net_link.sample());
        } else if !keep.contains(SourceSet::NET_LINK) {
            self.net_link.release();
        }

        if wanted.contains(SourceSet::MEMORY) {
            sample.memory = Some(self.memory.sample());
        }

        // The installed modules are read by the first request only and kept (panel only, see memory_info.rs).
        if wanted.contains(SourceSet::MEMORY_INFO) {
            sample.memory_info = Some(self.memory_info.sample());
        }

        let want_space = wanted.contains(SourceSet::DISK_SPACE);
        let want_io = wanted.contains(SourceSet::DISK_IO);
        if want_space || want_io {
            sample.disk = Some(self.disk.sample(want_space, want_io, now_mono_ms));
        }

        // The disk health is read at most every ten minutes, and the temperatures on every sample, only while the Disk
        // panel asks for them (ADR 0017). A tick without the flag drops the kept health and the kept disk numbers
        // (disabled means free).
        if wanted.contains(SourceSet::DISK_HEALTH) {
            let mut live = LiveDisks::new(&mut self.disk);
            sample.disk_health = Some(Ok(self.disk_health.sample_health(now_mono_ms, &mut live)));
        } else if !keep.contains(SourceSet::DISK_HEALTH) {
            self.disk_health.release_health();
        }
        if wanted.contains(SourceSet::DISK_TEMP) {
            let mut live = LiveDisks::new(&mut self.disk);
            let (system, temperatures) = self.disk_health.sample_temperature(&mut live);
            sample.disk_temp_c = Some(system);
            sample.disk_temps = temperatures;
        } else if !keep.contains(SourceSet::DISK_TEMP) {
            self.disk_health.release_temperature();
        }

        if wanted.contains(SourceSet::NETWORK) {
            sample.network = Some(self.network.sample());
        }

        // Usage, video memory, temperature and the panel's clock and fan each have a flag. The GPU
        // sampler reads only what `wanted` asks for, so the flags are passed on as they are.
        let gpu_detail = wanted.contains(SourceSet::GPU_DETAIL);
        let gpu_wanted = wanted.contains(SourceSet::GPU)
            || wanted.contains(SourceSet::GPU_VRAM)
            || wanted.contains(SourceSet::GPU_TEMP)
            || gpu_detail;
        // NVIDIA board power comes from NVML, which is loaded only while the GPU panel or the Temperature rails ask
        // for it. The board power joins ENERGY only as a `gpu:<slot>` rail, which the CPU module (processor power
        // only) never shows, so ENERGY alone does not load NVML: it needs FANS next to it, which only the
        // Temperature module's sets hold. The first tick that asks for neither releases it (architecture Decision 3).
        let nvml_wanted = gpu_detail
            || (wanted.contains(SourceSet::ENERGY) && wanted.union(keep).contains(SourceSet::FANS));
        let nvml_kept = keep.contains(SourceSet::GPU_DETAIL)
            || (keep.contains(SourceSet::ENERGY) && keep.contains(SourceSet::FANS));
        let nvml_power = if nvml_wanted {
            self.nvml.read()
        } else {
            if !nvml_kept {
                self.nvml.release();
            }
            Vec::new()
        };
        if gpu_wanted {
            let mut gpu = self.gpu.sample(wanted, keep, now_mono_ms);
            if let Ok(reading) = &mut gpu {
                self.gpu.set_power(reading, &nvml_power);
            }
            sample.gpu = Some(gpu);
        } else if releases_state(false, keep.contains(SourceSet::GPU)) {
            // No GPU source is read and the usage is not kept: forget the usage readings, so that the first usage
            // read after a long GPU-off period is a baseline and not an average over the gap.
            self.gpu.forget_usage();
        }

        // The processor of Tier B is read once per tick (architecture Decision 17): for the temperature when THERMAL is
        // wanted, and for the RAPL power when the fallback is due (Decision 1, see `rapl_wanted`). The Energy Meter is
        // read first, so that the fallback is known before the processor is read.
        let want_energy = wanted.contains(SourceSet::ENERGY);
        let want_thermal = wanted.contains(SourceSet::THERMAL);
        // Whether the meter was sampled on this query before this tick. The first sample after the open is the baseline.
        let meter_sampled_before = self.energy_sampled;
        let energy_meter = if want_energy {
            self.energy_sampled = true;
            self.energy.sample(now_mono_ms)
        } else {
            None
        };
        let meter_has_package = energy_meter.as_ref().is_some_and(|reading| {
            reading
                .components
                .iter()
                .any(|part| part.name == "cpu:package")
        });
        let want_rapl = rapl_wanted(
            want_energy,
            meter_has_package,
            meter_sampled_before,
            self.elevated,
        );
        let cpu_hw = if want_thermal || want_rapl {
            self.hw.read_cpu(want_thermal, want_rapl, now_mono_ms)
        } else {
            // The handle stays open while THERMAL or ENERGY is read or kept (`releases_state`), also on a tick where
            // ENERGY is read and the RAPL fallback is not due.
            let hw_read = want_thermal || want_energy;
            let hw_kept = keep.contains(SourceSet::THERMAL) || keep.contains(SourceSet::ENERGY);
            if releases_state(hw_read, hw_kept) {
                self.hw.release_cpu();
            }
            CpuHw::default()
        };

        // The Super I/O chip (FANS) and the SPD5118 hubs (MEM_TEMP) are read only while their plan bits ask for them.
        // The first tick without the bit releases them (architecture Decision 17).
        let want_fans = wanted.contains(SourceSet::FANS);
        let board = if want_fans {
            self.hw.read_board()
        } else {
            if !keep.contains(SourceSet::FANS) {
                self.hw.release_board();
            }
            None
        };
        let want_memory = wanted.contains(SourceSet::MEM_TEMP);
        let memory = if want_memory {
            self.hw.read_memory()
        } else {
            if !keep.contains(SourceSet::MEM_TEMP) {
                self.hw.release_memory();
            }
            Vec::new()
        };
        if want_fans {
            sample.fans = Some(match &board {
                Some(reading) => Ok(board_fans(reading)),
                None => Err(Reason::NoSensor),
            });
        }
        if want_memory {
            sample.memory_temp_c = Some(hottest(&memory).ok_or(Reason::NoSensor));
        }

        // The power of each energy component and of the system (ENERGY, Decisions 2 and 5). The PDH query and the battery
        // are read only while ENERGY is requested. Without the flag both are released (disabled means free).
        if want_energy {
            let (mut components, mut psys_w) = match energy_meter {
                Some(reading) => (reading.components, reading.system_w),
                None => (Vec::new(), None),
            };
            if want_rapl {
                fill_from_rapl(&mut components, &mut psys_w, &cpu_hw);
            }
            // NVIDIA board power joins the components as `gpu:<slot>`, with the slot number the GPU panel shows.
            components.extend(gpu_components(
                self.gpu.power_by_slot(now_mono_ms, &nvml_power),
            ));
            sample.energy = Some(energy_reading(components, psys_w, || self.battery.sample()));
        } else if !keep.contains(SourceSet::ENERGY) {
            self.energy.release();
            self.battery.release();
            self.energy_sampled = false;
        }

        // The thermal query stays open only while the source is wanted (architecture Decision 11). Its Tier B zones come
        // first: the processor, the CCDs, the board zones (with FANS, since `board` is `None` otherwise) and the memory
        // modules (with MEM_TEMP, since `memory` is empty otherwise).
        if want_thermal {
            let zones = tier_b_zones(&cpu_hw, board.as_ref(), &memory);
            sample.thermal = Some(merge_zones(self.thermal.sample(), zones));
        } else if !keep.contains(SourceSet::THERMAL) {
            self.thermal.close();
        }

        // The process list and its history are released as soon as no panel shows them (FR-021).
        if wanted.contains(SourceSet::PROCESSES) {
            // The GPU share of the candidates is queried only while a GPU reading is wanted.
            // The slots are the ones the GPU sampler read on this tick, so that a process shows under
            // the slot number of the GPU panel (`GpuSampler::slot_adapters`).
            let with_gpu = wanted.contains(SourceSet::GPU) || gpu_detail;
            let gpu_slots = self.gpu.slot_adapters();
            sample.processes = Some(self.processes.sample(with_gpu, &gpu_slots, now_mono_ms));
        } else if !keep.contains(SourceSet::PROCESSES) {
            self.processes.release();
        }

        // The per-process network list runs only while the Network panel asks for it, and only in an elevated
        // process (ADR 0009). Without the request its session and thread are released.
        if wanted.contains(SourceSet::NET_PROCESSES) {
            sample.net_processes = Some(self.net_processes.sample(now_mono_ms));
        } else if !keep.contains(SourceSet::NET_PROCESSES) {
            self.net_processes.release();
        }

        // The optional readings run only while the plan requests them (FR-029). A latency target that is
        // not valid starts no probe and reads `NotConfigured`.
        if wanted.contains(SourceSet::LATENCY) {
            let valid = self.latency_status().is_ok();
            self.set_latency_running(valid);
            sample.latency = Some(if valid {
                self.latency.latest()
            } else {
                Err(Reason::NotConfigured)
            });
        } else if !keep.contains(SourceSet::LATENCY) {
            self.set_latency_running(false);
        }

        // The frame-rate session runs only while the switch is on and FPS is requested.
        let frame_rate_requested = wanted.contains(SourceSet::FPS);
        if frame_rate_requested || !keep.contains(SourceSet::FPS) {
            self.set_frame_rate_running(frame_rate_requested && self.fps_enabled);
        }
        if frame_rate_requested {
            sample.fps = Some(self.frame_rate_reading());
        }
        sample
    }

    fn set_latency_target(&mut self, target: &str) {
        self.latency_target = Some(target.to_owned());
        self.latency.set_target(target);
    }

    fn set_fps_enabled(&mut self, enabled: bool) {
        self.fps_enabled = enabled;
        if !enabled {
            // Switching off releases the session at once, so that no residue waits for the next tick.
            self.set_frame_rate_running(false);
        }
    }

    /// The row setting reaches the process list and the per-process network list. Both keep it, so a larger value
    /// costs more names per tick, and only while their panel is open.
    fn set_process_rows(&mut self, rows: usize) {
        self.processes.set_rows(rows);
        self.net_processes.set_rows(rows);
    }

    /// A pause releases the energy query, the battery and the Tier B sources, as the first tick without their flags
    /// does (disabled means free).
    fn suspend_optional(&mut self) {
        self.energy.release();
        self.battery.release();
        self.energy_sampled = false;
        self.nvml.release();
        self.hw.release_all();
    }
}

/// The energy components of the NVIDIA boards: one `gpu:<slot>` component for each `(slot, watts)` entry.
fn gpu_components(gpu_power: Vec<(u8, f32)>) -> Vec<PowerComponent> {
    gpu_power
        .into_iter()
        .map(|(slot, watts)| PowerComponent {
            name: format!("gpu:{slot}"),
            watts,
        })
        .collect()
}

/// The `ENERGY` reading from its parts: the components, the PSYS power when the meters give one, and otherwise the
/// battery discharge rate. The battery is read only when PSYS is absent. With neither a component nor a system value
/// the reading is `NoSensor`, as on macOS.
fn energy_reading(
    components: Vec<PowerComponent>,
    psys_w: Option<f32>,
    battery: impl FnOnce() -> Option<f32>,
) -> Sampled<EnergyReading> {
    let system_w = psys_w.or_else(battery);
    if components.is_empty() && system_w.is_none() {
        return Err(Reason::NoSensor);
    }
    Ok(EnergyReading {
        components,
        system_w,
    })
}

/// Whether the RAPL counters of the processor are read on this tick for the power of ENERGY (architecture Decision 1).
/// They fill the Energy Meter when the meter lists no package channel. They are read only by an elevated process, and not
/// on the baseline tick of the meter query: the meter gives no value on the first sample after the query opens, so the
/// counters wait for the next tick. `meter_sampled_before` is false on that baseline tick.
fn rapl_wanted(
    wants_energy: bool,
    meter_has_package: bool,
    meter_sampled_before: bool,
    elevated: bool,
) -> bool {
    wants_energy && !meter_has_package && meter_sampled_before && elevated
}

/// Whether this process is elevated, read once when the sampler is created (ADR 0010). Test builds run as unelevated,
/// so that no test opens the PawnIO device whatever account runs the tests. The hardware tests use fake openers.
fn process_elevated() -> bool {
    if cfg!(test) {
        false
    } else {
        pawnio::is_process_elevated()
    }
}

/// The highest temperature of the memory modules, or `None` when no module reads (architecture Decision 10).
fn hottest(modules: &[(u8, f32)]) -> Option<f32> {
    modules.iter().map(|&(_, celsius)| celsius).reduce(f32::max)
}

/// The availability of the thermal source for the probe (FR-016): the ACPI thermal zones first, then the Tier B processor
/// temperature. The reason of an unavailable source is the Tier B one, since ACPI gives only `NoSensor`.
fn thermal_available(acpi: Sampled<()>, tier_b: Sampled<()>) -> Sampled<()> {
    acpi.or(tier_b)
}

/// The Tier B half of the thermal probe, given the status of the processor source (`ProbeResult::sensors`). A source that
/// failed (any status but Ok and NeedsElevation, for example DriverMissing or Unsupported) is NoSensor, whatever the module
/// files say. A source never tried (None) or open (Ok) keeps the answer of `HwSensors::thermal_probe`, and NeedsElevation
/// keeps it too, so an unelevated process reads the elevated-mode reason.
fn tier_b_thermal(status: Option<SensorStatus>, probe: Sampled<()>) -> Sampled<()> {
    match status {
        None | Some(SensorStatus::Ok | SensorStatus::NeedsElevation) => probe,
        Some(_) => Err(Reason::NoSensor),
    }
}

/// Fills the Energy Meter parts that the meter does not list from the RAPL counters of the processor (architecture
/// Decision 1). The counters are read only when the meter lists no package channel. A part that the meter lists keeps
/// its value, and PSYS becomes the system power only when the meter gives none.
fn fill_from_rapl(components: &mut Vec<PowerComponent>, psys_w: &mut Option<f32>, cpu: &CpuHw) {
    push_missing(components, "cpu:package", cpu.package_w);
    push_missing(components, "cpu:cores", cpu.cores_w);
    push_missing(components, "cpu:dram", cpu.dram_w);
    if psys_w.is_none() {
        *psys_w = cpu.psys_w;
    }
}

/// Adds the component `name` with `watts`, when the reading has a value and no component of that name yet.
fn push_missing(components: &mut Vec<PowerComponent>, name: &str, watts: Option<f32>) {
    let Some(watts) = watts else {
        return;
    };
    if components.iter().all(|part| part.name != name) {
        components.push(PowerComponent {
            name: name.to_owned(),
            watts,
        });
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::SensorStatus;

    /// The latency probe runs only while LATENCY is requested, and it stops when the request ends.
    #[test]
    fn latency_probe_runs_only_while_latency_is_requested() {
        let mut sampler = WindowsSampler::new();
        sampler.set_latency_target("127.0.0.1");
        sampler.sample(SourceSet::CPU, SourceSet::empty(), 0);
        assert!(
            !sampler.latency.is_running(),
            "no probe while LATENCY is not requested"
        );

        sampler.sample(SourceSet::LATENCY, SourceSet::empty(), 0);
        assert!(
            sampler.latency.is_running(),
            "the probe runs while LATENCY is requested"
        );

        sampler.sample(SourceSet::empty(), SourceSet::empty(), 0);
        assert!(
            !sampler.latency.is_running(),
            "the probe stops when LATENCY is no longer requested"
        );
    }

    /// An invalid host is a reason code, and no probe is started for it.
    #[test]
    fn latency_with_an_invalid_target_starts_no_probe() {
        let mut sampler = WindowsSampler::new();
        sampler.set_latency_target("bad host");
        let sample = sampler.sample(SourceSet::LATENCY, SourceSet::empty(), 0);
        assert_eq!(sample.latency, Some(Err(Reason::NotConfigured)));
        assert!(!sampler.latency.is_running());
        assert_eq!(sampler.latency_status(), Err(Reason::NotConfigured));
    }

    /// Without the permission the frame-rate session is never started, so this test needs no ETW.
    #[test]
    fn frame_rate_session_is_not_started_without_the_permission() {
        let mut sampler = WindowsSampler::new();
        sampler.permission = Some(Err(Reason::NeedsPerfLogUsers));
        sampler.set_fps_enabled(true);
        let sample = sampler.sample(SourceSet::FPS, SourceSet::empty(), 0);
        assert_eq!(sample.fps, Some(Err(Reason::NeedsPerfLogUsers)));
        assert!(!sampler.fps.is_running());
    }

    /// With the switch off, a requested frame rate reads its reason and starts no session.
    #[test]
    fn frame_rate_session_is_not_started_while_the_switch_is_off() {
        let mut sampler = WindowsSampler::new();
        sampler.permission = Some(Ok(()));
        let sample = sampler.sample(SourceSet::FPS, SourceSet::empty(), 0);
        assert_eq!(sample.fps, Some(Err(Reason::NotConfigured)));
        assert!(!sampler.fps.is_running());
    }

    /// A sampler whose frame-rate session has the name `name`. The production constructor keeps the default
    /// name `Vitalis-FPS`; a test uses its own name, so that it never stops the owner's running session.
    fn sampler_with_fps_session(name: &str) -> WindowsSampler {
        let mut sampler = WindowsSampler::new();
        sampler.fps = FpsSampler::with_session_name(name);
        sampler
    }

    /// Starts the real frame-rate session through the sampler. It needs Performance Log Users, so it
    /// is not part of a normal run. The session has a name of its own for this run, and the guard prints a
    /// note when the owner's `Vitalis-FPS` session is listed.
    #[test]
    #[ignore = "starts a real ETW session; needs Performance Log Users; run with --test-threads=1"]
    fn live_frame_rate_session_follows_the_tick_plan() {
        fps_etw::note_if_default_session_is_listed();
        let name = fps_etw::live_test_session_name();
        let mut sampler = sampler_with_fps_session(&name);
        sampler.set_fps_enabled(true);
        sampler.sample(SourceSet::CPU, SourceSet::empty(), 0);
        assert!(
            !sampler.fps.is_running(),
            "no session while FPS is not requested"
        );

        let sample = sampler.sample(SourceSet::FPS, SourceSet::empty(), 0);
        assert!(matches!(sample.fps, Some(Ok(_))), "{:?}", sample.fps);
        assert!(
            sampler.fps.is_running(),
            "the session runs while FPS is requested"
        );

        sampler.sample(SourceSet::CPU, SourceSet::empty(), 0);
        assert!(
            !sampler.fps.is_running(),
            "the session stops when FPS is not requested"
        );
    }

    /// Without elevation the per-process list starts no session and no thread, and reports the reason (ADR 0009).
    /// The check is replaced by one that answers "not elevated", so the test makes no ETW call on any machine.
    #[test]
    fn net_processes_start_nothing_without_elevation() {
        let mut sampler = WindowsSampler::new();
        sampler.net_processes =
            net_processes::NetProcessSampler::with_elevation_check("Vitalis-NET-unit", || false);
        let sample = sampler.sample(SourceSet::NET_PROCESSES, SourceSet::empty(), 0);
        assert_eq!(sample.net_processes, Some(Err(Reason::NeedsElevation)));
        assert!(!sampler.net_processes.is_running());

        // Not requested: no list and nothing held.
        let sample = sampler.sample(SourceSet::CPU, SourceSet::empty(), 1_000);
        assert_eq!(sample.net_processes, None);
    }

    /// The row setting reaches the process list and the per-process network list. The network list keeps the
    /// larger of the setting and its floor of eight.
    #[test]
    fn set_process_rows_reaches_both_process_samplers() {
        let mut sampler = WindowsSampler::new();
        assert_eq!(
            sampler.processes.rows(),
            DEFAULT_ROWS,
            "the Windows default at creation"
        );
        sampler.set_process_rows(10);
        assert_eq!(sampler.processes.rows(), 10);
        assert_eq!(sampler.net_processes.candidate_limit(), 10);
        sampler.set_process_rows(4);
        assert_eq!(sampler.processes.rows(), 4);
        assert_eq!(sampler.net_processes.candidate_limit(), 8);
    }

    /// The disk health and the system disk temperature are read only while the Disk panel asks for them (ADR 0017).
    /// A tick without the flags keeps no reading, and the reads themselves run only in those ticks.
    #[test]
    fn disk_health_and_temperature_keep_nothing_without_the_disk_flags() {
        let mut sampler = WindowsSampler::new();
        let sample = sampler.sample(SourceSet::CPU, SourceSet::empty(), 0);
        assert_eq!(sample.disk_health, None);
        assert_eq!(sample.disk_temp_c, None);
        assert!(sampler.disk_health.holds_nothing());
    }

    /// The kept disk health is dropped by the first tick that does not ask for it (ADR 0017). The flagged tick keeps
    /// the health even when no disk answers, so the first assertion does not depend on the hardware.
    #[test]
    fn kept_disk_health_is_dropped_by_a_tick_without_the_flag() {
        let mut sampler = WindowsSampler::new();
        sampler.sample(SourceSet::DISK_HEALTH, SourceSet::empty(), 0);
        assert!(
            !sampler.disk_health.holds_nothing(),
            "the health is kept while DISK_HEALTH is requested"
        );

        sampler.sample(SourceSet::CPU, SourceSet::empty(), 1_000);
        assert!(
            sampler.disk_health.holds_nothing(),
            "the kept health is dropped without DISK_HEALTH"
        );
    }

    /// The kept system disk of the temperature is dropped by the first tick that does not ask for it (ADR 0017).
    /// The flagged tick keeps the system disk even when no disk answers, so the first assertion does not depend on
    /// the hardware.
    #[test]
    fn kept_disk_temperature_is_dropped_by_a_tick_without_the_flag() {
        let mut sampler = WindowsSampler::new();
        sampler.sample(SourceSet::DISK_TEMP, SourceSet::empty(), 0);
        assert!(
            !sampler.disk_health.holds_nothing(),
            "the system disk is kept while DISK_TEMP is requested"
        );

        sampler.sample(SourceSet::CPU, SourceSet::empty(), 1_000);
        assert!(
            sampler.disk_health.holds_nothing(),
            "the kept system disk is dropped without DISK_TEMP"
        );
    }

    /// The process list starts with the Windows default of four rows.
    #[test]
    fn default_process_rows_is_four() {
        assert_eq!(DEFAULT_ROWS, 4);
    }

    /// PSYS wins over the battery, and the battery is read only when PSYS is absent (architecture Decision 5).
    #[test]
    fn psys_wins_over_the_battery_and_the_battery_is_read_only_without_it() {
        let package = PowerComponent {
            name: "cpu:package".to_owned(),
            watts: 12.0,
        };
        let with_psys = energy_reading(vec![package], Some(30.0), || {
            unreachable!("the battery is not read while PSYS is present")
        });
        assert_eq!(with_psys.unwrap().system_w, Some(30.0));

        let with_battery = energy_reading(Vec::new(), None, || Some(18.5));
        assert_eq!(with_battery.unwrap().system_w, Some(18.5));
    }

    /// With neither a component nor a system value the reading is `NoSensor`. A component alone is a reading.
    #[test]
    fn energy_without_any_part_is_no_sensor() {
        assert_eq!(
            energy_reading(Vec::new(), None, || None),
            Err(Reason::NoSensor)
        );
        let cores = PowerComponent {
            name: "cpu:cores".to_owned(),
            watts: 4.0,
        };
        let only_components = energy_reading(vec![cores], None, || None).unwrap();
        assert_eq!(only_components.components.len(), 1);
        assert_eq!(only_components.system_w, None);
    }

    /// The energy query and the battery are read only while ENERGY is requested. The first tick without it frees them.
    #[test]
    #[ignore = "live: real PDH, battery and NVML"]
    fn energy_is_read_only_while_it_is_requested() {
        let mut sampler = WindowsSampler::new();
        let sample = sampler.sample(SourceSet::CPU, SourceSet::empty(), 0);
        assert_eq!(sample.energy, None);
        assert!(
            !sampler.energy.is_open(),
            "no query while ENERGY is not requested"
        );

        let _ = sampler.sample(SourceSet::ENERGY, SourceSet::empty(), 1_000);
        let sample = sampler.sample(SourceSet::CPU, SourceSet::empty(), 2_000);
        assert_eq!(sample.energy, None);
        assert!(
            !sampler.energy.is_open(),
            "the first tick without ENERGY frees the query"
        );
    }

    /// A pause releases the energy query, as the first tick without ENERGY does.
    #[test]
    #[ignore = "live: real PDH, battery and NVML"]
    fn suspend_optional_releases_the_energy_query() {
        let mut sampler = WindowsSampler::new();
        let _ = sampler.sample(SourceSet::ENERGY, SourceSet::empty(), 0);
        sampler.suspend_optional();
        assert!(!sampler.energy.is_open());
    }

    /// NVML is not loaded by a tick that wants neither GPU_DETAIL nor ENERGY (disabled means free).
    #[test]
    fn a_tick_without_gpu_power_does_not_load_nvml() {
        let mut sampler = WindowsSampler::new();
        sampler.sample(SourceSet::CPU, SourceSet::empty(), 0);
        assert!(sampler.nvml.is_closed());
    }

    /// Each NVIDIA board is one `gpu:<slot>` energy component, with its watts.
    #[test]
    fn gpu_components_are_named_by_their_slot() {
        let components = gpu_components(vec![(1, 212.0), (0, 60.0)]);
        let names: Vec<&str> = components
            .iter()
            .map(|component| component.name.as_str())
            .collect();
        assert_eq!(names, ["gpu:1", "gpu:0"]);
        assert_eq!(components[1].watts, 60.0);
    }

    /// Board power alone is a reading. Without it, the energy source would give `NoSensor`.
    #[test]
    fn board_power_alone_is_an_energy_reading() {
        let reading = energy_reading(gpu_components(vec![(0, 60.0)]), None, || None);
        assert_eq!(
            reading,
            Ok(EnergyReading {
                components: gpu_components(vec![(0, 60.0)]),
                system_w: None,
            })
        );
    }

    /// Without elevation the processor, board and memory sources report NeedsElevation (or Unsupported on a processor
    /// that the Tier B sources do not read), and no power source is reported by the probe.
    #[test]
    fn tier_b_sources_report_their_status_without_opening_anything() {
        let sampler = WindowsSampler::new();
        let sensors = sampler.hw.statuses();
        assert!(matches!(
            sensors.cpu_temperature,
            Some(SensorStatus::NeedsElevation | SensorStatus::Unsupported)
        ));
        assert_eq!(sensors.board, Some(SensorStatus::NeedsElevation));
        assert_eq!(sensors.power, None);
        assert_eq!(sensors.gpu_power, None);
    }

    /// The fan and the memory temperature requests reach the Tier B sources in the same tick. Without elevation each
    /// reports NoSensor, and nothing is opened.
    #[test]
    fn fans_and_memory_temperature_report_no_sensor_when_unelevated() {
        let mut sampler = WindowsSampler::new();
        let sample = sampler.sample(
            SourceSet::FANS.union(SourceSet::MEM_TEMP),
            SourceSet::empty(),
            0,
        );
        assert_eq!(sample.fans, Some(Err(Reason::NoSensor)));
        assert_eq!(sample.memory_temp_c, Some(Err(Reason::NoSensor)));
    }

    /// The RAPL counters fill only the parts that the Energy Meter does not list, and PSYS only when the meter has none.
    #[test]
    fn rapl_fills_the_parts_the_energy_meter_lacks() {
        let mut components = vec![PowerComponent {
            name: "cpu:cores".to_owned(),
            watts: 4.0,
        }];
        let mut psys_w = None;
        let cpu = CpuHw {
            package_w: Some(20.0),
            cores_w: Some(9.0),
            dram_w: Some(3.0),
            psys_w: Some(50.0),
            ..CpuHw::default()
        };
        fill_from_rapl(&mut components, &mut psys_w, &cpu);
        let parts: Vec<(&str, f32)> = components
            .iter()
            .map(|part| (part.name.as_str(), part.watts))
            .collect();
        assert_eq!(
            parts,
            [("cpu:cores", 4.0), ("cpu:package", 20.0), ("cpu:dram", 3.0)]
        );
        assert_eq!(psys_w, Some(50.0));
    }

    /// The Energy Meter package and its PSYS win over the RAPL counters.
    #[test]
    fn the_energy_meter_package_and_psys_are_kept_over_rapl() {
        let mut components = vec![PowerComponent {
            name: "cpu:package".to_owned(),
            watts: 12.0,
        }];
        let mut psys_w = Some(30.0);
        let cpu = CpuHw {
            package_w: Some(20.0),
            psys_w: Some(50.0),
            ..CpuHw::default()
        };
        fill_from_rapl(&mut components, &mut psys_w, &cpu);
        assert_eq!(components.len(), 1);
        assert_eq!(components[0].watts, 12.0);
        assert_eq!(psys_w, Some(30.0));
    }

    /// The RAPL fallback is read only for ENERGY, when the meter lists no package, after the baseline tick of its query,
    /// and in an elevated process. The table rows are (wants ENERGY, meter lists the package, meter sampled before,
    /// elevated) with the expected answer.
    #[test]
    fn the_rapl_fallback_gate_has_its_truth_table() {
        let table: [((bool, bool, bool, bool), bool); 16] = [
            ((false, false, false, false), false),
            ((false, false, false, true), false),
            ((false, false, true, false), false),
            ((false, false, true, true), false),
            ((false, true, false, false), false),
            ((false, true, false, true), false),
            ((false, true, true, false), false),
            ((false, true, true, true), false),
            ((true, false, false, false), false),
            ((true, false, false, true), false),
            ((true, false, true, false), false),
            ((true, false, true, true), true),
            ((true, true, false, false), false),
            ((true, true, false, true), false),
            ((true, true, true, false), false),
            ((true, true, true, true), false),
        ];
        for ((wants, package, sampled, elevated), expected) in table {
            assert_eq!(
                rapl_wanted(wants, package, sampled, elevated),
                expected,
                "wants {wants}, package {package}, sampled {sampled}, elevated {elevated}"
            );
        }
    }

    /// The hottest memory module is the reading, and no module gives none.
    #[test]
    fn the_hottest_memory_module_is_the_reading() {
        assert_eq!(hottest(&[(0x50, 40.0), (0x51, 42.5)]), Some(42.5));
        assert_eq!(hottest(&[]), None);
    }

    /// ACPI first: a thermal zone that reads makes the source available, whatever the processor source says.
    #[test]
    fn acpi_zones_make_the_thermal_source_available_whatever_tier_b_says() {
        assert_eq!(
            thermal_available(Ok(()), Err(Reason::NeedsElevation)),
            Ok(())
        );
        assert_eq!(thermal_available(Ok(()), Err(Reason::NoSensor)), Ok(()));
    }

    /// Without an ACPI zone the processor temperature decides: available, or the reason that the processor source gives.
    #[test]
    fn without_acpi_zones_the_tier_b_answer_is_the_thermal_answer() {
        assert_eq!(thermal_available(Err(Reason::NoSensor), Ok(())), Ok(()));
        assert_eq!(
            thermal_available(Err(Reason::NoSensor), Err(Reason::NeedsElevation)),
            Err(Reason::NeedsElevation)
        );
        assert_eq!(
            thermal_available(Err(Reason::NoSensor), Err(Reason::NoSensor)),
            Err(Reason::NoSensor)
        );
    }

    /// A processor source that failed makes the Tier B answer NoSensor, whatever the module file says. An open source,
    /// a source never tried and one that needs elevation keep the answer of `thermal_probe`.
    #[test]
    fn a_failed_processor_source_is_no_sensor_for_the_thermal_probe() {
        for status in [
            SensorStatus::DriverMissing,
            SensorStatus::DriverBlocked,
            SensorStatus::Unsupported,
            SensorStatus::NoSensor,
        ] {
            assert_eq!(
                tier_b_thermal(Some(status), Ok(())),
                Err(Reason::NoSensor),
                "{status:?} is a failure"
            );
        }
        assert_eq!(tier_b_thermal(Some(SensorStatus::Ok), Ok(())), Ok(()));
        assert_eq!(tier_b_thermal(None, Ok(())), Ok(()));
        assert_eq!(
            tier_b_thermal(
                Some(SensorStatus::NeedsElevation),
                Err(Reason::NeedsElevation)
            ),
            Err(Reason::NeedsElevation)
        );
    }
}
