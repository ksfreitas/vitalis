//! Windows samplers: counters and sensors read through the Win32 APIs.
//!
//! [`WindowsSampler`] is the [`Sampler`] of this platform. It owns one sampler per source, calls only
//! the ones whose flags are in `wanted` (architecture Decisions 3, 4 and 11), and answers the
//! capability probe. The optional readings (latency and frame rate) start only while the tick plan
//! requests them and stop when it stops requesting them (FR-029, contracts.md "Optional reading").

pub mod cpu;
mod cpu_cores;
mod cpu_model;
pub mod disk;
mod disk_health;
pub mod fps_etw;
pub mod gpu;
pub mod latency;
pub mod memory;
mod memory_info;
mod net_link;
pub mod net_processes;
pub mod network;
pub mod processes;
pub mod thermal;
mod uptime;

use self::cpu::CpuSampler;
use self::cpu_model::CpuModelSampler;
use self::disk::DiskSampler;
use self::disk_health::{DiskHealthSampler, LiveDisks};
use self::fps_etw::{is_performance_log_users_member, FpsSampler};
use self::gpu::GpuSampler;
use self::latency::LatencySampler;
use self::memory::MemorySampler;
use self::memory_info::MemoryInfoSampler;
use self::net_link::NetLinkSampler;
use self::net_processes::NetProcessSampler;
use self::network::NetworkSampler;
use self::processes::ProcessSampler;
use self::thermal::ThermalSampler;
use self::uptime::UptimeSampler;
use crate::{FpsReading, ProbeResult, Reason, Sample, Sampled, Sampler, SourceSet};

/// Rows a process sampler keeps until `set_process_rows` says otherwise. It is the Windows default of `process_rows`,
/// the same value as `DEFAULT_PROCESS_ROWS` of the core on Windows.
pub(crate) const DEFAULT_ROWS: usize = 4;

/// The Windows sampler: one sampler per source, the capability probe, and the settings of the
/// optional readings that the shell switches on.
pub struct WindowsSampler {
    cpu: CpuSampler,
    /// True when the last CPU call asked for the detail, so that the frequency query is open.
    cpu_detail_open: bool,
    /// The processor model, read once by the first request of `CPU_MODEL` (panel only).
    cpu_model: CpuModelSampler,
    memory: MemorySampler,
    /// The installed memory modules, read once by the first request of `MEMORY_INFO` (panel only).
    memory_info: MemoryInfoSampler,
    disk: DiskSampler,
    /// The disk health and the temperature of the system disk (Disk panel only, ADR 0017). The health is kept for ten
    /// minutes. The temperature is read on every sample, and only the number of the system disk is kept. The first tick
    /// that does not ask for them drops the kept health and the kept system disk.
    disk_health: DiskHealthSampler,
    network: NetworkSampler,
    gpu: GpuSampler,
    thermal: ThermalSampler,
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
        WindowsSampler {
            cpu: CpuSampler::new(),
            cpu_detail_open: false,
            cpu_model: CpuModelSampler::default(),
            memory: MemorySampler::new(),
            memory_info: MemoryInfoSampler::default(),
            disk: DiskSampler::new(),
            disk_health: DiskHealthSampler::new(),
            network: NetworkSampler::new(),
            gpu: GpuSampler::new(),
            thermal: ThermalSampler::new(),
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
            thermal: self.thermal.probe(),
            // The process list has no probe. A failed list query gives an empty list rather than a
            // reason (processes.rs), so the source is always available.
            processes: Ok(()),
            // The latency probe sends nothing here: an invalid target is the only unavailable case.
            latency: self.latency_status(),
            fps: frame_rate_permission,
            gpus,
            volumes,
            frame_rate_permission,
        }
    }

    fn sample(&mut self, wanted: SourceSet, now_mono_ms: u64) -> Sample {
        let mut sample = Sample::default();

        // CPU totals on every tick. The per-core times and the frequency only while the panel asks, and the
        // usage of each logical processor (CPU_CORES) from the same processor-times read.
        let cpu_detail = wanted.contains(SourceSet::CPU_DETAIL);
        let cpu_cores = wanted.contains(SourceSet::CPU_CORES);
        let cpu_totals = cpu_detail || wanted.contains(SourceSet::CPU);
        if cpu_totals || cpu_cores {
            let (totals, usage) = self.cpu.read(cpu_detail, cpu_cores);
            if cpu_totals {
                sample.cpu = Some(totals);
            }
            sample.cpu_cores = usage;
            self.cpu_detail_open = cpu_detail;
        } else {
            if self.cpu_detail_open {
                // cpu.rs keeps the frequency query open until a sample without detail. Take that sample
                // now and drop it, so the query closes when no CPU reading is wanted any more.
                let _ = self.cpu.sample(false);
                self.cpu_detail_open = false;
            }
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

        // The link of the active interface is read only while the Network panel asks for it. Without the request
        // the WLAN handle and the cached reading are released (disabled means free, see net_link.rs).
        if wanted.contains(SourceSet::NET_LINK) {
            sample.net_link = Some(self.net_link.sample());
        } else {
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

        // The disk health is read at most every ten minutes, and the temperature on every sample, only while the Disk
        // panel asks for them (ADR 0017). A tick without the flag drops the kept health and the kept system disk
        // (disabled means free).
        if wanted.contains(SourceSet::DISK_HEALTH) {
            let mut live = LiveDisks::new(&mut self.disk);
            sample.disk_health = Some(Ok(self.disk_health.sample_health(now_mono_ms, &mut live)));
        } else {
            self.disk_health.release_health();
        }
        if wanted.contains(SourceSet::DISK_TEMP) {
            let mut live = LiveDisks::new(&mut self.disk);
            sample.disk_temp_c = Some(self.disk_health.sample_temperature(&mut live));
        } else {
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
        if gpu_wanted {
            sample.gpu = Some(self.gpu.sample(wanted, now_mono_ms));
        }

        // The thermal query stays open only while the source is wanted (architecture Decision 11).
        if wanted.contains(SourceSet::THERMAL) {
            sample.thermal = Some(self.thermal.sample());
        } else {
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
        } else {
            self.processes.release();
        }

        // The per-process network list runs only while the Network panel asks for it, and only in an elevated
        // process (ADR 0009). Without the request its session and thread are released.
        if wanted.contains(SourceSet::NET_PROCESSES) {
            sample.net_processes = Some(self.net_processes.sample(now_mono_ms));
        } else {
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
        } else {
            self.set_latency_running(false);
        }

        // The frame-rate session runs only while the switch is on and FPS is requested.
        let frame_rate_requested = wanted.contains(SourceSet::FPS);
        self.set_frame_rate_running(frame_rate_requested && self.fps_enabled);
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
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The latency probe runs only while LATENCY is requested, and it stops when the request ends.
    #[test]
    fn latency_probe_runs_only_while_latency_is_requested() {
        let mut sampler = WindowsSampler::new();
        sampler.set_latency_target("127.0.0.1");
        sampler.sample(SourceSet::CPU, 0);
        assert!(
            !sampler.latency.is_running(),
            "no probe while LATENCY is not requested"
        );

        sampler.sample(SourceSet::LATENCY, 0);
        assert!(
            sampler.latency.is_running(),
            "the probe runs while LATENCY is requested"
        );

        sampler.sample(SourceSet::empty(), 0);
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
        let sample = sampler.sample(SourceSet::LATENCY, 0);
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
        let sample = sampler.sample(SourceSet::FPS, 0);
        assert_eq!(sample.fps, Some(Err(Reason::NeedsPerfLogUsers)));
        assert!(!sampler.fps.is_running());
    }

    /// With the switch off, a requested frame rate reads its reason and starts no session.
    #[test]
    fn frame_rate_session_is_not_started_while_the_switch_is_off() {
        let mut sampler = WindowsSampler::new();
        sampler.permission = Some(Ok(()));
        let sample = sampler.sample(SourceSet::FPS, 0);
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
        sampler.sample(SourceSet::CPU, 0);
        assert!(
            !sampler.fps.is_running(),
            "no session while FPS is not requested"
        );

        let sample = sampler.sample(SourceSet::FPS, 0);
        assert!(matches!(sample.fps, Some(Ok(_))), "{:?}", sample.fps);
        assert!(
            sampler.fps.is_running(),
            "the session runs while FPS is requested"
        );

        sampler.sample(SourceSet::CPU, 0);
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
        let sample = sampler.sample(SourceSet::NET_PROCESSES, 0);
        assert_eq!(sample.net_processes, Some(Err(Reason::NeedsElevation)));
        assert!(!sampler.net_processes.is_running());

        // Not requested: no list and nothing held.
        let sample = sampler.sample(SourceSet::CPU, 1_000);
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
        let sample = sampler.sample(SourceSet::CPU, 0);
        assert_eq!(sample.disk_health, None);
        assert_eq!(sample.disk_temp_c, None);
        assert!(sampler.disk_health.holds_nothing());
    }

    /// The kept disk health is dropped by the first tick that does not ask for it (ADR 0017). The flagged tick keeps
    /// the health even when no disk answers, so the first assertion does not depend on the hardware.
    #[test]
    fn kept_disk_health_is_dropped_by_a_tick_without_the_flag() {
        let mut sampler = WindowsSampler::new();
        sampler.sample(SourceSet::DISK_HEALTH, 0);
        assert!(
            !sampler.disk_health.holds_nothing(),
            "the health is kept while DISK_HEALTH is requested"
        );

        sampler.sample(SourceSet::CPU, 1_000);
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
        sampler.sample(SourceSet::DISK_TEMP, 0);
        assert!(
            !sampler.disk_health.holds_nothing(),
            "the system disk is kept while DISK_TEMP is requested"
        );

        sampler.sample(SourceSet::CPU, 1_000);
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
}
