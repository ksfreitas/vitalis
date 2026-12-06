//! Windows samplers: counters and sensors read through the Win32 APIs.
//!
//! [`WindowsSampler`] is the [`Sampler`] of this platform. It owns one sampler per source, calls only
//! the ones whose flags are in `wanted` (architecture Decisions 3, 4 and 11), and answers the
//! capability probe. The optional readings (latency and frame rate) are marked `// W5:` until their
//! sources exist.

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

use std::iter::once;
use std::ptr::null_mut;

use windows_sys::Win32::Foundation::LocalFree;
use windows_sys::Win32::Security::Authorization::ConvertStringSidToSidW;
use windows_sys::Win32::Security::CheckTokenMembership;

use self::battery::BatterySampler;
use self::cpu::CpuSampler;
use self::disk::DiskSampler;
use self::gpu::GpuSampler;
use self::memory::MemorySampler;
use self::network::NetworkSampler;
use self::processes::ProcessSampler;
use self::thermal::ThermalSampler;
use crate::{ProbeResult, Reason, Sample, Sampled, Sampler, SourceSet};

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
    /// The frame-rate permission, checked on first need and kept until the next `probe`.
    permission: Option<Sampled<()>>,
    /// The latency host set by the shell. Only stored until the prober exists (W5, T109).
    latency_target: Option<String>,
    /// The frame-rate switch set by the shell. Only stored until the ETW consumer exists (W5, T110).
    fps_enabled: bool,
}

impl Default for WindowsSampler {
    fn default() -> Self {
        Self::new()
    }
}

impl WindowsSampler {
    /// Creates the samplers. Nothing is read or opened here, except that the network sampler
    /// registers its interface-change notification.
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

    /// The frame-rate source's status, for the probe (`T` is `()`) and for a sample (`T` is the
    /// reading). It needs the permission. The ETW consumer is not written yet, so with the permission
    /// the source reports `NoSensor`.
    fn frame_rate_status<T>(&mut self) -> Sampled<T> {
        self.frame_rate_permission()?;
        // W5: T110 replaces this with the ETW session of fps_etw.rs. That session runs only while
        // `fps_enabled` is set and FPS is wanted.
        Err(Reason::NoSensor)
    }
}

/// True when the calling token belongs to Performance Log Users (S-1-5-32-559). A failed check counts
/// as "not a member", so the frame rate reports that the group is needed rather than claiming to work.
fn is_performance_log_users_member() -> bool {
    let sid_text: Vec<u16> = "S-1-5-32-559".encode_utf16().chain(once(0)).collect();
    let mut sid: *mut core::ffi::c_void = null_mut();
    // SAFETY: `sid_text` is a NUL-terminated wide string that lives across the call. On success the
    // SID is allocated by LocalAlloc and released below.
    if unsafe { ConvertStringSidToSidW(sid_text.as_ptr(), &mut sid) } == 0 {
        return false;
    }
    let mut member: i32 = 0;
    // SAFETY: a null token asks for the calling thread's effective token, and `sid` is valid until
    // LocalFree below.
    let checked = unsafe { CheckTokenMembership(null_mut(), sid, &mut member) };
    // SAFETY: `sid` was allocated by ConvertStringSidToSidW, which is released with LocalFree.
    unsafe { LocalFree(sid) };
    checked != 0 && member != 0
}

impl Sampler for WindowsSampler {
    fn probe(&mut self) -> ProbeResult {
        // The probe runs after a device or permission change, so the membership is checked again.
        self.permission = None;
        let (gpu, gpus) = self.gpu.probe();
        let (disk, volumes) = self.disk.probe();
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
            // W5: T109 replaces this with the latency prober of latency.rs, which needs a target.
            latency: Err(Reason::NotConfigured),
            fps: self.frame_rate_status(),
            gpus,
            volumes,
            frame_rate_permission: self.frame_rate_permission(),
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

        if wanted.contains(SourceSet::LATENCY) {
            // W5: T109 replaces this with the ICMP prober of latency.rs. It runs only while LATENCY
            // is wanted and a target is set.
            sample.latency = Some(Err(Reason::NotConfigured));
        }
        if wanted.contains(SourceSet::FPS) {
            // W5: T110 replaces this with the ETW consumer of fps_etw.rs.
            sample.fps = Some(self.frame_rate_status());
        }
        sample
    }

    fn set_latency_target(&mut self, target: &str) {
        // W5: T109 reads this host when it builds the prober. Until then the value is only stored.
        self.latency_target = Some(target.to_owned());
    }

    fn set_fps_enabled(&mut self, enabled: bool) {
        // W5: T110 starts and stops the ETW consumer on this switch. Until then the value is only stored.
        self.fps_enabled = enabled;
    }
}
