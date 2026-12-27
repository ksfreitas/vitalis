//! Helpers shared by the core integration tests: a fake sampler that the test can inspect after the
//! core has taken it, scripted readings, and a temporary data folder.

#![allow(dead_code)]

use std::cell::RefCell;
use std::fs;
use std::path::{Path, PathBuf};
use std::process;
use std::rc::Rc;
use std::time::{SystemTime, UNIX_EPOCH};

use vitalis_core::{CoreOptions, Os, Role};
use vitalis_sensors::fake::FakeSampler;
use vitalis_sensors::{
    CpuReading, GpuInfo, GpuKind, MemoryReading, ProbeResult, Sample, Sampled, Sampler, SourceSet,
    VolumeInfo,
};

/// Wall-clock time of the first test second, in Unix milliseconds (2026-12-05 13:05 UTC).
pub const BASE_WALL_MS: i64 = 1_796_475_900_000;

/// A [`FakeSampler`] shared between the test and the core. The core owns one handle and the test
/// keeps the other, to script the fake and to read the requests it received.
#[derive(Clone, Default)]
pub struct SharedFake(Rc<RefCell<FakeSampler>>);

impl SharedFake {
    pub fn new() -> Self {
        Self::default()
    }

    /// Runs `change` on the fake and returns its result.
    pub fn with<R>(&self, change: impl FnOnce(&mut FakeSampler) -> R) -> R {
        change(&mut self.0.borrow_mut())
    }

    /// Every `wanted` set that the core passed to `sample`, in call order.
    pub fn requests(&self) -> Vec<SourceSet> {
        self.0.borrow().requests().to_vec()
    }

    /// Every `keep` set that the core passed to `sample`, in call order.
    pub fn keeps(&self) -> Vec<SourceSet> {
        self.0.borrow().keeps().to_vec()
    }

    /// A handle for the core that shares the fake with this one.
    pub fn handle(&self) -> Option<Box<dyn Sampler>> {
        Some(Box::new(self.clone()))
    }
}

impl Sampler for SharedFake {
    fn probe(&mut self) -> ProbeResult {
        self.0.borrow_mut().probe()
    }

    fn sample(&mut self, wanted: SourceSet, keep: SourceSet, now_mono_ms: u64) -> Sample {
        self.0.borrow_mut().sample(wanted, keep, now_mono_ms)
    }

    fn set_latency_target(&mut self, target: &str) {
        self.0.borrow_mut().set_latency_target(target);
    }

    fn set_fps_enabled(&mut self, enabled: bool) {
        self.0.borrow_mut().set_fps_enabled(enabled);
    }

    fn set_process_rows(&mut self, rows: usize) {
        self.0.borrow_mut().set_process_rows(rows);
    }

    fn suspend_optional(&mut self) {
        self.0.borrow_mut().suspend_optional();
    }
}

/// A temporary data folder under the system temp directory, removed when the guard is dropped.
pub struct TempDir(PathBuf);

impl TempDir {
    pub fn new(tag: &str) -> Self {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .expect("the clock is after 1970")
            .as_nanos();
        let path =
            std::env::temp_dir().join(format!("vitalis-core-{tag}-{}-{nanos}", process::id()));
        fs::create_dir_all(&path).expect("create the temporary data folder");
        TempDir(path)
    }

    pub fn path(&self) -> &Path {
        &self.0
    }
}

impl Drop for TempDir {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

/// Options of a resident core: pt-BR separators, Windows layout.
pub fn resident_options(dir: &Path) -> CoreOptions {
    CoreOptions {
        data_dir: dir.to_path_buf(),
        role: Role::Resident,
        decimal_sep: ",".to_string(),
        group_sep: ".".to_string(),
        os: Os::Windows,
        taskbar_supported: true,
    }
}

/// Options of a settings core on the same folder.
pub fn settings_options(dir: &Path) -> CoreOptions {
    CoreOptions {
        role: Role::Settings,
        ..resident_options(dir)
    }
}

/// CPU counters of test second `t`: user time grows 50 units a second, kernel 100, idle 50.
pub fn cpu(t: u64) -> Sampled<CpuReading> {
    Ok(CpuReading {
        idle_ticks: 1_000 + 50 * t,
        kernel_ticks: 2_000 + 100 * t,
        user_ticks: 500 + 50 * t,
        cores: Vec::new(),
        frequency_mhz: None,
        max_frequency_mhz: None,
        class_frequency_mhz: Vec::new(),
    })
}

/// Memory with exactly half of 8 GiB in use.
pub fn memory_half_used() -> Sampled<MemoryReading> {
    Ok(MemoryReading {
        total_bytes: 8 << 30,
        used_bytes: 4 << 30,
        available_bytes: 4 << 30,
        cached_bytes: 0,
        commit_used_bytes: 0,
        commit_limit_bytes: 0,
        swap_used_bytes: 0,
        swap_total_bytes: 0,
    })
}

/// A discrete GPU with 10 percent usage.
pub fn gpu(slot: u8, name: &str) -> GpuInfo {
    GpuInfo {
        slot,
        name: name.to_owned(),
        kind: GpuKind::Discrete,
        usage_pct: Some(10.0),
        vram_used_bytes: None,
        vram_total_bytes: None,
        temperature_c: None,
        clock_mhz: None,
        power_w: None,
        fan_rpm: None,
    }
}

/// A connected data volume with 60 percent used.
pub fn volume(id: &str) -> VolumeInfo {
    VolumeInfo {
        id: id.to_owned(),
        mount: "D:\\".to_owned(),
        name: "Data".to_owned(),
        system: false,
        connected: true,
        total_bytes: 1_000,
        free_bytes: Some(400),
        physical_disk: Some(0),
    }
}
