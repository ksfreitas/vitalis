//! macOS samplers: counters and sensors read through the Mach host calls, sysctl, the IOKit registry and,
//! for the processor and GPU clocks and the temperatures, the private IOReport and HID interfaces (ADR 0007).
//!
//! [`MacSampler`] is the [`Sampler`] of this platform. It owns one sampler per source, calls only
//! the ones whose flags are in `wanted` (architecture Decisions 3, 4 and 11), and answers the
//! capability probe. The optional reading (latency) starts only while the tick plan requests it and
//! stops when it stops requesting it (FR-029, contracts.md "Optional reading"). The per-process network
//! list comes from the private NetworkStatistics framework (ADR 0007), open only while the Network panel is
//! open; ADR 0009 and ADR 0010 (ETW, elevation) apply to the Windows build only. The frame rate has no macOS
//! source, so it reports `UnsupportedOs`.

pub mod cpu;
mod cpu_model;
pub mod disk;
mod disk_health;
mod energy;
pub mod gpu;
mod gpu_clients;
pub mod hid_temps;
pub mod ioreport;
pub mod latency;
pub mod memory;
mod memory_info;
mod memory_pressure;
mod net_link;
pub mod net_processes;
pub mod network;
pub mod processes;
mod smc;
pub mod thermal;
mod uptime;

use self::cpu::CpuSampler;
use self::cpu_model::CpuModelSampler;
use self::disk::DiskSampler;
use self::disk_health::DiskHealthSampler;
use self::energy::EnergySampler;
use self::gpu::GpuSampler;
use self::latency::LatencySampler;
use self::memory::MemorySampler;
use self::memory_info::MemoryInfoSampler;
use self::memory_pressure::MemoryPressureSampler;
use self::net_link::NetLinkSampler;
use self::net_processes::NetProcessSampler;
use self::network::NetworkSampler;
use self::processes::ProcessSampler;
use self::smc::{SmcSampler, SmcTempSampler};
use self::thermal::ThermalSampler;
use self::uptime::UptimeSampler;
use crate::{ProbeResult, Reason, Sample, Sampled, Sampler, SensorStatuses, SourceSet};

/// The macOS sampler: one sampler per source, the capability probe, and the settings of the
/// optional reading that the shell switches on.
pub struct MacSampler {
    cpu: CpuSampler,
    /// True when the last CPU call asked for the detail, so that the frequency query is open.
    cpu_detail_open: bool,
    /// The processor model, read once by the first request of `CPU_MODEL` (panel only).
    cpu_model: CpuModelSampler,
    memory: MemorySampler,
    /// The installed memory, read once by the first request of `MEMORY_INFO` (panel only).
    memory_info: MemoryInfoSampler,
    /// The memory pressure (Memory panel only): two sysctl reads per request, nothing kept.
    memory_pressure: MemoryPressureSampler,
    disk: DiskSampler,
    /// The health of the solid-state disks (Disk panel only). It keeps only the last result, and nothing open.
    disk_health: DiskHealthSampler,
    network: NetworkSampler,
    /// The link of the active interface (panel only). It keeps no operating-system object between ticks.
    net_link: NetLinkSampler,
    gpu: GpuSampler,
    thermal: ThermalSampler,
    /// The fan speeds from the SMC (Temperature panel only). Its connection is open only while FANS is requested.
    fans: SmcSampler,
    /// The power of each energy component and of the system (CPU and Temperature panels only). Its IOReport
    /// subscription and its SMC connection are open only while ENERGY is requested.
    energy: EnergySampler,
    /// The internal disk temperature (Disk panel only). True while the HID client may be open for it.
    disk_temp_open: bool,
    /// The memory temperature from the SMC (Memory panel only). Its connection is open only while MEM_TEMP is
    /// requested.
    memory_temp: SmcTempSampler,
    /// The Wi-Fi module temperature from the SMC key `TW0P` (Temperature and Network panels only). Its connection is
    /// open only while WIFI_TEMP is requested.
    wifi_temp: SmcTempSampler,
    processes: ProcessSampler,
    /// The per-process network list. Its manager and queue exist only while NET_PROCESSES is requested.
    net_processes: NetProcessSampler,
    /// The system uptime (panel only). Each request is one counter read, and nothing is kept between them.
    uptime: UptimeSampler,
    /// The latency probe. Its worker thread runs only while LATENCY is requested with a valid target.
    latency: LatencySampler,
    /// True while the latency probe is started. A tick without the source then makes no call.
    latency_running: bool,
    /// The latency host set by the shell, kept for [`MacSampler::latency_target`].
    latency_target: Option<String>,
    /// The frame-rate switch set by the shell. macOS has no frame-rate source, so it only records the switch.
    fps_enabled: bool,
}

impl Default for MacSampler {
    fn default() -> Self {
        Self::new()
    }
}

impl MacSampler {
    /// Creates the samplers. Nothing is read or opened here. The latency probe is created idle: no thread
    /// and no socket exist until a tick requests it.
    pub fn new() -> Self {
        MacSampler {
            cpu: CpuSampler::new(),
            cpu_detail_open: false,
            cpu_model: CpuModelSampler::default(),
            memory: MemorySampler::new(),
            memory_info: MemoryInfoSampler::default(),
            memory_pressure: MemoryPressureSampler,
            disk: DiskSampler::new(),
            disk_health: DiskHealthSampler::new(),
            network: NetworkSampler::new(),
            net_link: NetLinkSampler::new(),
            gpu: GpuSampler::new(),
            thermal: ThermalSampler::new(),
            fans: SmcSampler::new(),
            energy: EnergySampler::new(),
            disk_temp_open: false,
            memory_temp: SmcTempSampler::memory(),
            wifi_temp: SmcTempSampler::wifi(),
            processes: ProcessSampler::new(),
            net_processes: NetProcessSampler::new(),
            uptime: UptimeSampler,
            latency: LatencySampler::new(),
            latency_running: false,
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
}

/// True when the thermal read covers every die sensor: the Temperature panel (FANS) lists every zone and the CPU panel
/// (CPU_DETAIL) shows the processor detail. Otherwise only the hottest sensors are read (ADR 0014).
fn thermal_read_full(wanted: SourceSet) -> bool {
    wanted.contains(SourceSet::FANS) || wanted.contains(SourceSet::CPU_DETAIL)
}

impl Sampler for MacSampler {
    fn probe(&mut self) -> ProbeResult {
        let (gpu, gpus) = self.gpu.probe();
        let (disk, volumes) = self.disk.probe();
        ProbeResult {
            cpu: self.cpu.probe(),
            memory: self.memory.probe(),
            disk,
            network: self.network.probe(),
            gpu,
            thermal: self.thermal.probe(),
            // The process list has no probe. A failed list query gives an empty list rather than a
            // reason (processes.rs), so the source is always available.
            processes: Ok(()),
            // The latency probe sends nothing here: an invalid target is the only unavailable case.
            latency: self.latency_status(),
            // macOS has no frame-rate source, so the feature is unavailable on every tick.
            fps: Err(Reason::UnsupportedOs),
            gpus,
            volumes,
            frame_rate_permission: Err(Reason::UnsupportedOs),
            // No hardware sensor source is read yet, so every source is absent.
            sensors: SensorStatuses::default(),
        }
    }

    fn sample(&mut self, wanted: SourceSet, keep: SourceSet, now_mono_ms: u64) -> Sample {
        let mut sample = Sample::default();

        // CPU totals on every tick. The per-core times and the frequency while CPU_DETAIL is read, by a panel or a due
        // background read, and the usage of each logical processor (CPU_CORES) from the same processor-times read.
        let cpu_detail = wanted.contains(SourceSet::CPU_DETAIL);
        let cpu_cores = wanted.contains(SourceSet::CPU_CORES);
        let cpu_totals = cpu_detail || wanted.contains(SourceSet::CPU);
        // The frequency subscriptions stay open while CPU_DETAIL is read or kept. They are released only when
        // it is in neither set, so the query closes once no CPU reading needs the detail (disabled means free).
        let detail_kept = keep.contains(SourceSet::CPU_DETAIL);
        if self.cpu_detail_open && !cpu_detail && !detail_kept {
            // Only the CPU session: GPU_DETAIL may be read or kept and owns the GPU session.
            ioreport::release_cpu();
        }
        self.cpu_detail_open = cpu_detail || (detail_kept && self.cpu_detail_open);
        if cpu_totals || cpu_cores {
            let (mut totals, usage) =
                self.cpu
                    .read(cpu_detail, cpu_cores, keep.contains(SourceSet::CPU_CORES));
            if cpu_detail {
                if let Ok(reading) = totals.as_mut() {
                    // `None` leaves both values unset: the first reading after a release, and a machine
                    // where IOReport or the frequency table is not available.
                    let (levels, top_rank) = self.cpu.clock_layout();
                    let clock = ioreport::cpu_frequency_mhz(&levels, top_rank);
                    reading.frequency_mhz = clock.as_ref().map(|clock| clock.average_mhz);
                    reading.max_frequency_mhz = clock.as_ref().map(|clock| clock.max_mhz);
                    reading.class_frequency_mhz =
                        clock.map(|clock| clock.classes).unwrap_or_default();
                }
            }
            if cpu_totals {
                sample.cpu = Some(totals);
            }
            sample.cpu_cores = usage;
        } else if !keep.contains(SourceSet::CPU_CORES) {
            // No CPU source is wanted, so the previous per-processor usage is dropped (disabled means free).
            self.cpu.release_cores();
        }

        // The processor model is read by the first request only and kept (panel only, see cpu_model.rs).
        if wanted.contains(SourceSet::CPU_MODEL) {
            sample.cpu_model = Some(self.cpu_model.sample());
        }

        // The uptime is one counter read per request and nothing is kept (panel only, see uptime.rs).
        if wanted.contains(SourceSet::UPTIME) {
            sample.uptime_seconds = Some(self.uptime.sample());
        }

        if wanted.contains(SourceSet::MEMORY) {
            sample.memory = Some(self.memory.sample());
        }

        // The installed memory is read by the first request only and kept (panel only, see memory_info.rs).
        if wanted.contains(SourceSet::MEMORY_INFO) {
            sample.memory_info = Some(self.memory_info.sample());
        }

        // The memory pressure is read on each request only, and nothing is kept (panel only, see memory_pressure.rs).
        if wanted.contains(SourceSet::MEMORY_PRESSURE) {
            sample.memory_pressure = Some(self.memory_pressure.sample());
        }

        let want_space = wanted.contains(SourceSet::DISK_SPACE);
        let want_io = wanted.contains(SourceSet::DISK_IO);
        if want_space || want_io {
            sample.disk = Some(self.disk.sample(want_space, want_io, now_mono_ms));
        }

        // The disk health is read when the Disk panel opens and at most every ten minutes after (ADR 0013). The
        // cached value is dropped by the first tick without the flag (disabled means free).
        if wanted.contains(SourceSet::DISK_HEALTH) {
            sample.disk_health = Some(self.disk_health.sample(now_mono_ms));
        } else if !keep.contains(SourceSet::DISK_HEALTH) {
            self.disk_health.release();
        }

        if wanted.contains(SourceSet::NETWORK) {
            sample.network = Some(self.network.sample());
        }

        // The link of the active interface is read only while the Network panel asks (see net_link.rs).
        if wanted.contains(SourceSet::NET_LINK) {
            sample.net_link = Some(self.net_link.sample());
        } else if !keep.contains(SourceSet::NET_LINK) {
            self.net_link.release();
        }

        // Usage, video memory, temperature and the panel's clock and fan each have a flag. The GPU
        // sampler reads only what `wanted` asks for, so the flags are passed on as they are.
        let gpu_detail = wanted.contains(SourceSet::GPU_DETAIL);
        let gpu_wanted = wanted.contains(SourceSet::GPU)
            || wanted.contains(SourceSet::GPU_VRAM)
            || wanted.contains(SourceSet::GPU_TEMP)
            || gpu_detail;
        if gpu_wanted {
            sample.gpu = Some(self.gpu.sample(wanted, keep, now_mono_ms));
        } else {
            // No GPU flag is read: free the IOReport subscription and the HID client of every source that is not
            // in the keep set either (disabled means free). A kept source keeps them open and is not read.
            self.gpu.release_unkept(keep);
        }

        // The internal disk temperature is the HID sensor `NAND CH<n> temp`. It shares the HID client with the
        // die sensors, which are read after it, so a tick that closes the client for the disk lets the die
        // sensors open it again at once. The client is freed on the first tick without the flag.
        if wanted.contains(SourceSet::DISK_TEMP) {
            self.disk_temp_open = true;
            sample.disk_temp_c = Some(thermal::storage_temperature_c().ok_or(Reason::NoSensor));
        } else if self.disk_temp_open && !keep.contains(SourceSet::DISK_TEMP) {
            self.disk_temp_open = false;
            hid_temps::close();
        }

        // The thermal query stays open only while the source is wanted (architecture Decision 11).
        if wanted.contains(SourceSet::THERMAL) {
            // The Temperature panel (FANS) lists every zone and the CPU panel (CPU_DETAIL) shows the processor detail,
            // so both read every die sensor. Otherwise only the hottest are read (ADR 0014).
            sample.thermal = Some(self.thermal.sample(thermal_read_full(wanted)));
        } else if !keep.contains(SourceSet::THERMAL) {
            self.thermal.close();
        }

        // The fans come from the private SMC interface (ADR 0007). The connection is open only while the
        // Temperature panel asks, and the first tick without the flag closes it (disabled means free).
        if wanted.contains(SourceSet::FANS) {
            sample.fans = Some(self.fans.sample());
        } else if !keep.contains(SourceSet::FANS) {
            self.fans.release();
        }

        // The energy components and the system power (ADR 0007). The IOReport subscription and the SMC connection
        // are freed on the first tick without the flag (disabled means free).
        if wanted.contains(SourceSet::ENERGY) {
            sample.energy = Some(self.energy.sample());
        } else if !keep.contains(SourceSet::ENERGY) {
            self.energy.release();
        }

        // The memory temperature comes from the SMC. The connection is open only while the Memory panel asks.
        if wanted.contains(SourceSet::MEM_TEMP) {
            sample.memory_temp_c = Some(self.memory_temp.sample());
        } else if !keep.contains(SourceSet::MEM_TEMP) {
            self.memory_temp.release();
        }

        // The Wi-Fi module temperature comes from the SMC too. Its connection is open only while the Temperature
        // panel asks, and the first tick without the flag closes it (disabled means free).
        if wanted.contains(SourceSet::WIFI_TEMP) {
            sample.wifi_temp_c = Some(self.wifi_temp.sample());
        } else if !keep.contains(SourceSet::WIFI_TEMP) {
            self.wifi_temp.release();
        }

        // The process list and its history are released as soon as no panel shows them (FR-021).
        if wanted.contains(SourceSet::PROCESSES) {
            sample.processes = Some(self.processes.sample(now_mono_ms));
        } else if !keep.contains(SourceSet::PROCESSES) {
            self.processes.release();
        }

        // The per-process network list uses a private framework (ADR 0007). Its manager and queue are freed
        // as soon as the Network panel no longer asks (disabled means free).
        if wanted.contains(SourceSet::NET_PROCESSES) {
            sample.net_processes = Some(self.net_processes.sample(now_mono_ms));
        } else if !keep.contains(SourceSet::NET_PROCESSES) {
            self.net_processes.release();
        }

        // The optional reading runs only while the plan requests it (FR-029). A latency target that is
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

        // The frame rate has no macOS source, so a request gets its reason and nothing runs.
        if wanted.contains(SourceSet::FPS) {
            sample.fps = Some(Err(Reason::UnsupportedOs));
        }
        sample
    }

    fn set_latency_target(&mut self, target: &str) {
        self.latency_target = Some(target.to_owned());
        self.latency.set_target(target);
    }

    fn set_fps_enabled(&mut self, enabled: bool) {
        self.fps_enabled = enabled;
    }

    fn set_process_rows(&mut self, rows: usize) {
        self.processes.set_rows(rows);
        self.net_processes.set_rows(rows);
    }

    /// A pause releases what the tick releases for each source it no longer asks for: the latency probe, the
    /// panel-only readers and the process samplers. Nothing is sampled while paused, so no later tick would
    /// release them. Each release is idempotent, and the next tick that asks for a source opens it again.
    fn suspend_optional(&mut self) {
        self.set_latency_running(false);
        if self.cpu_detail_open {
            self.cpu_detail_open = false;
            ioreport::release();
        }
        self.cpu.release_cores();
        self.disk_health.release();
        self.net_link.release();
        self.gpu.release();
        if self.disk_temp_open {
            self.disk_temp_open = false;
            hid_temps::close();
        }
        self.thermal.close();
        self.fans.release();
        self.energy.release();
        self.memory_temp.release();
        self.wifi_temp.release();
        self.processes.release();
        self.net_processes.release();
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::Arc;

    /// A sampler whose latency probe is the counting probe of latency.rs: no echo leaves the machine, and the
    /// counts show when the worker sends and when it ends.
    fn sampler_with_counting_probe() -> (MacSampler, Arc<latency::ProbeCounts>) {
        let counts = Arc::new(latency::ProbeCounts::default());
        let mut sampler = MacSampler::new();
        sampler.latency = latency::counting_probe(Arc::clone(&counts));
        sampler.set_latency_target("127.0.0.1");
        (sampler, counts)
    }

    /// Polls `condition` every millisecond for up to 5 s, as the latency tests do.
    fn wait_for(mut condition: impl FnMut() -> bool) -> bool {
        let deadline = std::time::Instant::now() + std::time::Duration::from_secs(5);
        while !condition() {
            if std::time::Instant::now() >= deadline {
                return false;
            }
            std::thread::sleep(std::time::Duration::from_millis(1));
        }
        true
    }

    /// The latency probe runs only while LATENCY is requested, and it stops when the request ends.
    #[test]
    fn latency_probe_runs_only_while_latency_is_requested() {
        let (mut sampler, counts) = sampler_with_counting_probe();
        sampler.sample(SourceSet::CPU, SourceSet::empty(), 0);
        assert!(
            !sampler.latency.is_running(),
            "no probe while LATENCY is not requested"
        );
        assert_eq!(
            counts.pingers(),
            0,
            "no worker while LATENCY is not requested"
        );

        sampler.sample(SourceSet::LATENCY, SourceSet::empty(), 0);
        assert!(
            sampler.latency.is_running(),
            "the probe runs while LATENCY is requested"
        );
        assert!(
            wait_for(|| counts.echoes() >= 1),
            "the worker sends its first echo at once"
        );

        sampler.sample(SourceSet::empty(), SourceSet::empty(), 0);
        assert!(
            !sampler.latency.is_running(),
            "the probe stops when LATENCY is no longer requested"
        );
        assert!(
            wait_for(|| counts.pingers() == 0),
            "the worker ends when LATENCY is no longer requested"
        );
    }

    /// A pause stops the latency worker: no echo can follow, because the worker and its pinger are gone. The
    /// first request after the pause starts the worker again.
    #[test]
    fn suspend_stops_the_latency_probe_until_it_is_requested_again() {
        let (mut sampler, counts) = sampler_with_counting_probe();
        sampler.sample(SourceSet::LATENCY, SourceSet::empty(), 0);
        assert!(
            sampler.latency.is_running(),
            "the probe runs while LATENCY is requested"
        );
        assert!(wait_for(|| counts.echoes() >= 1));

        sampler.suspend_optional();
        assert!(!sampler.latency.is_running(), "the pause stops the probe");
        assert!(!sampler.latency_running, "the probe is marked as stopped");
        assert!(
            wait_for(|| counts.pingers() == 0),
            "the worker ends at the pause"
        );

        let echoes = counts.echoes();
        sampler.sample(SourceSet::LATENCY, SourceSet::empty(), 0);
        assert!(
            sampler.latency.is_running(),
            "the first request after the pause starts the probe again"
        );
        assert!(
            wait_for(|| counts.echoes() > echoes),
            "the restarted worker sends an echo"
        );
        sampler.sample(SourceSet::empty(), SourceSet::empty(), 0);
    }

    /// A pause releases the panel-only and process readers as the tick does for a source it no longer asks
    /// for, so the pause holds nothing, and the next request opens them again.
    #[test]
    fn a_pause_releases_the_panel_and_process_readers() {
        let mut sampler = MacSampler::new();
        let requested = SourceSet::CPU_DETAIL
            .union(SourceSet::FANS)
            .union(SourceSet::ENERGY)
            .union(SourceSet::MEM_TEMP)
            .union(SourceSet::WIFI_TEMP)
            .union(SourceSet::DISK_TEMP)
            .union(SourceSet::NET_LINK)
            .union(SourceSet::NET_PROCESSES);
        sampler.sample(requested, SourceSet::empty(), 1_000);
        assert!(sampler.cpu_detail_open, "the frequency query is open");
        assert!(
            sampler.disk_temp_open,
            "the HID client is open for the disk"
        );

        sampler.suspend_optional();
        assert!(!sampler.cpu_detail_open, "the frequency query is released");
        assert!(
            !sampler.disk_temp_open,
            "the disk temperature client is released"
        );
        assert!(!sampler.fans.is_open(), "the fan connection is released");
        assert!(
            !sampler.energy.is_open(),
            "the energy connection is released"
        );
        assert!(
            !sampler.memory_temp.is_open(),
            "the memory sensor is released"
        );
        assert!(!sampler.wifi_temp.is_open(), "the Wi-Fi sensor is released");
        assert!(
            !sampler.net_processes.is_open(),
            "the network list is released"
        );
        assert!(
            sampler.net_link.kind_cache_is_empty(),
            "the link kind is dropped"
        );

        // A second pause is harmless, and the next request opens the disk temperature again.
        sampler.suspend_optional();
        let sample = sampler.sample(SourceSet::DISK_TEMP, SourceSet::empty(), 2_000);
        assert!(sample.disk_temp_c.is_some(), "the request is answered");
        assert!(
            sampler.disk_temp_open,
            "the next request opens the client again"
        );
    }

    /// The row setting reaches the process list and the per-process network list.
    #[test]
    fn set_process_rows_reaches_both_process_samplers() {
        let mut sampler = MacSampler::new();
        sampler.set_process_rows(7);
        assert_eq!(sampler.processes.rows(), 7);
        assert_eq!(sampler.net_processes.row_limit(), 7);
    }

    /// An invalid host is a reason code, and no probe is started for it.
    #[test]
    fn latency_with_an_invalid_target_starts_no_probe() {
        let mut sampler = MacSampler::new();
        sampler.set_latency_target("bad host");
        let sample = sampler.sample(SourceSet::LATENCY, SourceSet::empty(), 0);
        assert_eq!(sample.latency, Some(Err(Reason::NotConfigured)));
        assert!(!sampler.latency.is_running());
        assert_eq!(sampler.latency_status(), Err(Reason::NotConfigured));
    }

    /// macOS has no frame-rate source, so a request gets its reason.
    #[test]
    fn frame_rate_reports_unsupported_os() {
        let mut sampler = MacSampler::new();
        sampler.set_fps_enabled(true);
        assert!(sampler.fps_enabled());

        let sample = sampler.sample(SourceSet::FPS, SourceSet::empty(), 0);
        assert_eq!(sample.fps, Some(Err(Reason::UnsupportedOs)));
        assert_eq!(sample.net_processes, None);
    }

    /// The per-process network list opens its manager only while NET_PROCESSES is requested, and the first
    /// tick without it frees the manager (disabled means free).
    #[test]
    fn network_processes_are_open_only_while_requested() {
        let mut sampler = MacSampler::new();
        let sample = sampler.sample(SourceSet::CPU, SourceSet::empty(), 0);
        assert_eq!(sample.net_processes, None);
        assert!(
            !sampler.net_processes.is_open(),
            "no manager while not requested"
        );

        let sample = sampler.sample(SourceSet::NET_PROCESSES, SourceSet::empty(), 1_000);
        match sample.net_processes {
            Some(Ok(rows)) => {
                assert!(rows.is_empty(), "the first reading is a gap");
                assert!(sampler.net_processes.is_open());
            }
            Some(Err(Reason::UnsupportedOs)) => {
                eprintln!("skipped: the NetworkStatistics framework is not available");
                return;
            }
            other => panic!("unexpected net processes reading: {other:?}"),
        }

        let sample = sampler.sample(SourceSet::CPU, SourceSet::empty(), 2_000);
        assert_eq!(sample.net_processes, None);
        assert!(
            !sampler.net_processes.is_open(),
            "the manager is freed by the first tick without the source"
        );
    }

    /// The link is read only while NET_LINK is requested, and a tick without it drops what was kept.
    #[test]
    fn net_link_is_read_only_while_it_is_requested() {
        let mut sampler = MacSampler::new();
        let sample = sampler.sample(SourceSet::NET_LINK, SourceSet::empty(), 0);
        assert!(sample.net_link.is_some(), "requested gives a reading");
        assert_eq!(sample.network, None);

        let sample = sampler.sample(SourceSet::CPU, SourceSet::empty(), 0);
        assert_eq!(sample.net_link, None, "not requested gives none");
        assert!(
            sampler.net_link.kind_cache_is_empty(),
            "a tick without the source drops the kept kind"
        );
    }

    /// The SMC connection is open only while FANS is requested, and the first tick without it frees it.
    #[test]
    fn fans_are_read_only_while_they_are_requested() {
        let mut sampler = MacSampler::new();
        let sample = sampler.sample(SourceSet::CPU, SourceSet::empty(), 0);
        assert_eq!(sample.fans, None);
        assert!(!sampler.fans.is_open(), "no connection while not requested");

        let sample = sampler.sample(SourceSet::FANS, SourceSet::empty(), 1_000);
        let reading = sample.fans.expect("requested gives a reading");
        assert_eq!(sample.thermal, None, "FANS reads no temperature");
        match reading {
            Ok(fans) if fans.is_empty() => eprintln!("skipped: this machine has no fan"),
            Ok(_) => assert!(sampler.fans.is_open()),
            Err(reason) => assert_eq!(reason, Reason::NoSensor),
        }

        let sample = sampler.sample(SourceSet::CPU, SourceSet::empty(), 2_000);
        assert_eq!(sample.fans, None);
        assert!(
            !sampler.fans.is_open(),
            "the first tick without the source frees the connection"
        );
    }

    /// The energy readings are open only while ENERGY is requested, and the first tick without it frees them.
    #[test]
    fn energy_is_read_only_while_it_is_requested() {
        let mut sampler = MacSampler::new();
        let sample = sampler.sample(SourceSet::CPU, SourceSet::empty(), 0);
        assert_eq!(sample.energy, None);
        assert!(
            !sampler.energy.is_open(),
            "no connection while not requested"
        );

        let sample = sampler.sample(SourceSet::ENERGY, SourceSet::empty(), 1_000);
        let reading = sample.energy.expect("requested gives a reading");
        assert_eq!(sample.fans, None, "ENERGY reads no fan");
        assert_eq!(sample.thermal, None, "ENERGY reads no temperature");
        match reading {
            Ok(_) => assert!(sampler.energy.is_open() || cfg!(not(target_os = "macos"))),
            Err(reason) => assert_eq!(reason, Reason::NoSensor),
        }

        let sample = sampler.sample(SourceSet::CPU, SourceSet::empty(), 2_000);
        assert_eq!(sample.energy, None);
        assert!(
            !sampler.energy.is_open(),
            "the first tick without the source frees the connection"
        );
    }

    /// The memory temperature opens the SMC only while MEM_TEMP is requested.
    #[test]
    fn the_memory_temperature_is_read_only_while_it_is_requested() {
        let mut sampler = MacSampler::new();
        let sample = sampler.sample(SourceSet::CPU, SourceSet::empty(), 0);
        assert_eq!(sample.memory_temp_c, None);
        assert!(!sampler.memory_temp.is_open());

        let sample = sampler.sample(SourceSet::MEM_TEMP, SourceSet::empty(), 1_000);
        match sample.memory_temp_c.expect("requested gives a reading") {
            Ok(celsius) => {
                assert!((10.0..=125.0).contains(&celsius), "{celsius}");
                assert!(sampler.memory_temp.is_open());
            }
            Err(reason) => assert_eq!(reason, Reason::NoSensor),
        }

        let sample = sampler.sample(SourceSet::CPU, SourceSet::empty(), 2_000);
        assert_eq!(sample.memory_temp_c, None);
        assert!(!sampler.memory_temp.is_open());
    }

    /// The Wi-Fi module temperature is read only while WIFI_TEMP is requested, and its SMC connection is freed after it.
    #[test]
    fn the_wifi_temperature_is_read_only_while_it_is_requested() {
        let mut sampler = MacSampler::new();
        let sample = sampler.sample(SourceSet::CPU, SourceSet::empty(), 0);
        assert_eq!(sample.wifi_temp_c, None);
        assert!(!sampler.wifi_temp.is_open());

        let sample = sampler.sample(SourceSet::WIFI_TEMP, SourceSet::empty(), 1_000);
        match sample.wifi_temp_c.expect("requested gives a reading") {
            Ok(celsius) => {
                assert!((0.0..=150.0).contains(&celsius), "{celsius}");
                assert!(sampler.wifi_temp.is_open());
            }
            Err(reason) => assert_eq!(reason, Reason::NoSensor),
        }

        let sample = sampler.sample(SourceSet::CPU, SourceSet::empty(), 2_000);
        assert_eq!(sample.wifi_temp_c, None);
        assert!(!sampler.wifi_temp.is_open());
    }

    /// The disk temperature is read only while DISK_TEMP is requested, and the HID client is freed after it.
    #[test]
    fn the_disk_temperature_is_read_only_while_it_is_requested() {
        let mut sampler = MacSampler::new();
        let sample = sampler.sample(SourceSet::CPU, SourceSet::empty(), 0);
        assert_eq!(sample.disk_temp_c, None);
        assert!(!sampler.disk_temp_open);

        let sample = sampler.sample(SourceSet::DISK_TEMP, SourceSet::empty(), 1_000);
        match sample.disk_temp_c.expect("requested gives a reading") {
            Ok(celsius) => assert!((20.0..=125.0).contains(&celsius), "{celsius}"),
            Err(reason) => assert_eq!(reason, Reason::NoSensor),
        }
        assert!(sampler.disk_temp_open);
        assert_eq!(sample.thermal, None, "DISK_TEMP reads no die sensor");

        let sample = sampler.sample(SourceSet::CPU, SourceSet::empty(), 2_000);
        assert_eq!(sample.disk_temp_c, None);
        assert!(
            !sampler.disk_temp_open,
            "the first tick without it closes the client"
        );
    }

    /// The thermal read covers every die sensor only for the two panels that list them (FANS and CPU_DETAIL).
    #[test]
    fn the_thermal_read_is_full_only_for_the_zone_panels() {
        assert!(thermal_read_full(SourceSet::THERMAL.union(SourceSet::FANS)));
        assert!(thermal_read_full(
            SourceSet::THERMAL.union(SourceSet::CPU_DETAIL)
        ));
        assert!(!thermal_read_full(SourceSet::THERMAL));
    }

    /// Without THERMAL no thermal read runs and the thermal sampler stays closed. The first tick without THERMAL after
    /// a request closes the client the request opened.
    #[test]
    fn the_thermal_client_is_closed_on_the_first_tick_without_thermal() {
        let mut sampler = MacSampler::new();
        let sample = sampler.sample(SourceSet::CPU, SourceSet::empty(), 0);
        assert_eq!(sample.thermal, None);
        assert!(
            !sampler.thermal.is_open(),
            "no thermal read while THERMAL is not requested"
        );

        let sample = sampler.sample(SourceSet::THERMAL, SourceSet::empty(), 1_000);
        assert!(sample.thermal.is_some(), "requested gives a reading");
        assert!(
            sampler.thermal.is_open(),
            "the request opens the thermal client"
        );

        sampler.sample(SourceSet::CPU, SourceSet::empty(), 2_000);
        assert!(
            !sampler.thermal.is_open(),
            "the first tick without THERMAL closes the client"
        );
    }

    /// A tick that wants no source makes no reading and returns the empty sample.
    #[test]
    fn a_sample_with_an_empty_wanted_set_is_the_default_sample() {
        let mut sampler = MacSampler::new();
        assert_eq!(
            sampler.sample(SourceSet::empty(), SourceSet::empty(), 0),
            Sample::default()
        );
    }
}
