//! Windows samplers: counters and sensors read through the Win32 APIs.
//!
//! [`WindowsSampler`] is the [`Sampler`] of this platform. It owns one sampler per source, calls only
//! the ones whose flags are in `wanted` (architecture Decisions 3, 4 and 11), and answers the
//! capability probe. The optional readings (latency and frame rate) start only while the tick plan
//! requests them and stop when it stops requesting them (FR-029, contracts.md "Optional reading").

pub mod battery;
pub mod cpu;
pub mod disk;
pub mod fps_etw;
pub mod gpu;
pub mod latency;
pub mod memory;
pub mod network;
pub mod processes;
pub mod thermal;

use self::battery::BatterySampler;
use self::cpu::CpuSampler;
use self::disk::DiskSampler;
use self::fps_etw::{is_performance_log_users_member, FpsSampler};
use self::gpu::GpuSampler;
use self::latency::LatencySampler;
use self::memory::MemorySampler;
use self::network::NetworkSampler;
use self::processes::ProcessSampler;
use self::thermal::ThermalSampler;
use crate::{FpsReading, ProbeResult, Reason, Sample, Sampled, Sampler, SourceSet};

/// The Windows sampler: one sampler per source, the capability probe, and the settings of the
/// optional readings that the shell switches on.
pub struct WindowsSampler {
    cpu: CpuSampler,
    /// True when the last CPU call asked for the detail, so that the frequency query is open.
    cpu_detail_open: bool,
    memory: MemorySampler,
    disk: DiskSampler,
    network: NetworkSampler,
    gpu: GpuSampler,
    thermal: ThermalSampler,
    battery: BatterySampler,
    processes: ProcessSampler,
    /// The latency probe (T109). Its worker thread runs only while LATENCY is requested with a valid target.
    latency: LatencySampler,
    /// True while the latency probe is started. A tick without the source then makes no call.
    latency_running: bool,
    /// The frame-rate consumer (T110). Its ETW session runs only while FPS is requested and the switch is on.
    fps: FpsSampler,
    /// True while the frame-rate session is requested and started. A tick without the source makes no call.
    fps_running: bool,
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
            memory: MemorySampler::new(),
            disk: DiskSampler::new(),
            network: NetworkSampler::new(),
            gpu: GpuSampler::new(),
            thermal: ThermalSampler::new(),
            battery: BatterySampler::new(),
            processes: ProcessSampler::new(),
            latency: LatencySampler::new(),
            latency_running: false,
            fps: FpsSampler::new(),
            fps_running: false,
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
    fn set_frame_rate_running(&mut self, requested: bool) {
        let on = requested && self.frame_rate_permission().is_ok();
        if on != self.fps_running {
            self.fps_running = on;
            self.fps.set_enabled(on);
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
            battery: self.battery.probe(),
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

        // CPU totals on every tick. The per-core times and the frequency only while the panel asks.
        let cpu_detail = wanted.contains(SourceSet::CPU_DETAIL);
        if cpu_detail || wanted.contains(SourceSet::CPU) {
            sample.cpu = Some(self.cpu.sample(cpu_detail));
            self.cpu_detail_open = cpu_detail;
        } else if self.cpu_detail_open {
            // cpu.rs keeps the frequency query open until a sample without detail. Take that sample
            // now and drop it, so the query closes when no CPU reading is wanted any more.
            let _ = self.cpu.sample(false);
            self.cpu_detail_open = false;
        }

        if wanted.contains(SourceSet::MEMORY) {
            sample.memory = Some(self.memory.sample());
        }

        let want_space = wanted.contains(SourceSet::DISK_SPACE);
        let want_io = wanted.contains(SourceSet::DISK_IO);
        if want_space || want_io {
            sample.disk = Some(self.disk.sample(want_space, want_io, now_mono_ms));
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

        if wanted.contains(SourceSet::BATTERY) {
            sample.battery = Some(self.battery.sample());
        }

        // The process list and its history are released as soon as no panel shows them (FR-021).
        if wanted.contains(SourceSet::PROCESSES) {
            // The GPU share of the candidates is queried only while a GPU reading is wanted.
            let with_gpu = wanted.contains(SourceSet::GPU) || gpu_detail;
            sample.processes = Some(self.processes.sample(with_gpu, now_mono_ms));
        } else {
            self.processes.release();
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

    /// Starts the real frame-rate session through the sampler. It needs Performance Log Users, so it
    /// is not part of a normal run.
    #[test]
    #[ignore = "starts a real ETW session; needs Performance Log Users; run with --test-threads=1"]
    fn live_frame_rate_session_follows_the_tick_plan() {
        let mut sampler = WindowsSampler::new();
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
}
