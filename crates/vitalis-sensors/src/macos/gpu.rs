//! The Apple Silicon GPU: usage, memory, temperature, clock and power (ADR 0007).
//!
//! This file uses private Apple interfaces under ADR 0007, through `ioreport.rs` (clock and power) and
//! `thermal.rs` (temperature), and follows its fail-closed rule: a reading that a source does not give
//! is `None`, never zero. A machine without an Apple GPU (Intel, a virtual machine) reports
//! `NoHardware`.
//!
//! What each field comes from, as seen on the development machine (Apple M5 Pro, macOS 27):
//!
//! - Name: the `model` property of the `IOAccelerator` service whose class starts with `AGX`
//!   (`Apple M5 Pro`).
//! - Usage: `PerformanceStatistics` of that service, key `Device Utilization %`, a whole percentage. This
//!   is a public registry read and needs no private API.
//! - Memory used: `PerformanceStatistics`, key `In use system memory`, in bytes.
//! - Memory total: `hw.memsize`. The GPU of an Apple Silicon Mac has no memory of its own: it uses the
//!   unified system memory, so the capacity that a GPU could address is the installed memory. The
//!   `In use system memory` figure counts only what the GPU driver holds, which is what "used" means
//!   here.
//! - Temperature: `thermal::gpu_temperature_c`, the HID sensors named `GPU*`, when the machine has any.
//!   The development machine has none, so there the temperature comes from the SMC `Tg*` keys
//!   (`smc::SmcTempSampler::gpu`, the hottest plausible one). The SMC connection exists only while the
//!   temperature is asked for. When neither source gives a value the field is `None`.
//! - Clock and power: `ioreport::gpu_clock_power`, which needs two samples, so the first sample after
//!   the readings are asked for has no value.
//! - Fan speed: always `None`. A MacBook has no GPU fan, and the readings do not name one.
//!
//! The IOReport subscription and the HID client exist only while the readings that need them are asked
//! for, and are freed when they are not or when the sampler is dropped.

use std::ffi::CString;

use super::hid_temps;
use super::ioreport::{self, sys};
use super::smc::SmcTempSampler;
use super::thermal;
use crate::{releases_state, GpuInfo, GpuKind, GpuReading, Reason, Sampled, SourceSet};

/// The registry class that the GPU accelerators register under.
pub(in crate::macos) const ACCELERATOR_CLASS: &std::ffi::CStr = c"IOAccelerator";
/// The property that holds the driver counters.
const STATS_KEY: &str = "PerformanceStatistics";
const UTILIZATION_KEY: &str = "Device Utilization %";
const MEMORY_IN_USE_KEY: &str = "In use system memory";
const MODEL_KEY: &str = "model";
/// Largest integer that an `f64` holds exactly, used to bound byte counts read as `f64`.
const MAX_EXACT_BYTES: f64 = 9_007_199_254_740_992.0;

/// The GPU accelerator service that was found, with its static facts.
struct Accelerator {
    object: sys::IoObject,
    name: String,
}

/// The counters of one `PerformanceStatistics` read.
#[derive(Debug, Clone, Copy, PartialEq)]
struct Stats {
    utilization_pct: Option<f32>,
    memory_in_use_bytes: Option<u64>,
}

/// Samples the Apple Silicon GPU. It keeps the registry service between calls.
#[derive(Default)]
pub struct GpuSampler {
    accelerator: Option<Accelerator>,
    /// The installed memory in bytes, read once.
    memory_total: Option<u64>,
    /// True while the IOReport subscription for the clock and power is open.
    detail_open: bool,
    /// True while the HID client for the temperature may be open.
    temperature_open: bool,
    /// Whether the machine lists a HID GPU sensor, once it is known. `Some(false)` sends the temperature to the
    /// SMC and keeps the HID client closed. Forgotten on release, so a changed machine is looked at again.
    hid_gpu_sensor: Option<bool>,
    /// The SMC reader of the GPU temperature, created by the first tick that needs it and freed on release.
    smc_temperature: Option<SmcTempSampler>,
}

impl GpuSampler {
    /// Creates a sampler. Nothing is looked up until `probe` or the first `sample`.
    pub fn new() -> Self {
        Self::default()
    }

    /// Looks for the GPU and reports its static facts: slot 0, the name, `Integrated`, and the memory
    /// total. Returns `NoHardware` when the machine has no Apple GPU.
    pub fn probe(&mut self) -> (Sampled<()>, Vec<GpuInfo>) {
        if !self.ensure_accelerator() {
            return (Err(Reason::NoHardware), Vec::new());
        }
        let Some(info) = self.base_info() else {
            return (Err(Reason::NoHardware), Vec::new());
        };
        (
            Ok(()),
            vec![GpuInfo {
                vram_total_bytes: self.memory_total,
                ..info
            }],
        )
    }

    /// Reads the GPU, and only what `wanted` asks for: usage (`GPU`), memory (`GPU_VRAM`), temperature
    /// (`GPU_TEMP`), and clock and power (`GPU_DETAIL`). A source that fails leaves its field `None`.
    /// `NoHardware` when the machine has no Apple GPU. `now_mono_ms` is not needed here: the clock and
    /// power use the time between the two IOReport samples. `keep` holds the sources that stay open without being
    /// read: the temperature client and the IOReport subscription are released only when their source is in
    /// neither `wanted` nor `keep`.
    pub fn sample(
        &mut self,
        wanted: SourceSet,
        keep: SourceSet,
        _now_mono_ms: u64,
    ) -> Sampled<GpuReading> {
        if !self.ensure_accelerator() {
            self.release_private();
            return Err(Reason::NoHardware);
        }
        let mut info = self.base_info().ok_or(Reason::NoHardware)?;

        let wants_usage = wanted.contains(SourceSet::GPU);
        let wants_memory = wanted.contains(SourceSet::GPU_VRAM);
        if wants_usage || wants_memory {
            match self
                .accelerator
                .as_ref()
                .and_then(|a| read_stats(&a.object))
            {
                Some(stats) => {
                    if wants_usage {
                        info.usage_pct = stats.utilization_pct;
                    }
                    if wants_memory {
                        info.vram_total_bytes = self.memory_total;
                        info.vram_used_bytes = stats
                            .memory_in_use_bytes
                            .map(|used| clamp_to_total(used, self.memory_total));
                    }
                }
                // The service stopped answering: look it up again on the next call.
                None => self.accelerator = None,
            }
        }

        if wanted.contains(SourceSet::GPU_TEMP) {
            info.temperature_c = self.temperature_c(wanted, keep);
        } else if releases_state(false, keep.contains(SourceSet::GPU_TEMP)) {
            self.release_temperature();
        }

        if wanted.contains(SourceSet::GPU_DETAIL) {
            self.detail_open = true;
            if let Some(reading) = ioreport::gpu_clock_power() {
                info.clock_mhz = reading.clock_mhz;
                info.power_w = reading.power_w;
            }
        } else if self.detail_open && releases_state(false, keep.contains(SourceSet::GPU_DETAIL)) {
            self.detail_open = false;
            ioreport::release_gpu();
        }

        Ok(GpuReading { gpus: vec![info] })
    }

    /// Frees the IOReport subscription and the HID client when they are open. Called when no GPU reading is
    /// wanted. With nothing open it only checks two flags, so it makes no system call and may be repeated.
    pub fn release(&mut self) {
        self.release_private();
    }

    /// Frees what a tick that reads no GPU source does not keep: the temperature client unless `GPU_TEMP` is in
    /// `keep`, and the IOReport subscription unless `GPU_DETAIL` is. Reads nothing.
    pub fn release_unkept(&mut self, keep: SourceSet) {
        if self.detail_open && releases_state(false, keep.contains(SourceSet::GPU_DETAIL)) {
            self.detail_open = false;
            ioreport::release_gpu();
        }
        if releases_state(false, keep.contains(SourceSet::GPU_TEMP)) {
            self.release_temperature();
        }
    }

    /// Finds the accelerator if it is not known yet. Returns whether one is known.
    fn ensure_accelerator(&mut self) -> bool {
        if self.accelerator.is_none() {
            self.accelerator = find_accelerator();
        }
        if self.memory_total.is_none() {
            self.memory_total = installed_memory_bytes();
        }
        self.accelerator.is_some()
    }

    /// The `GpuInfo` of slot 0 with only the static fields set.
    fn base_info(&self) -> Option<GpuInfo> {
        let accelerator = self.accelerator.as_ref()?;
        Some(GpuInfo {
            slot: 0,
            name: accelerator.name.clone(),
            kind: GpuKind::Integrated,
            usage_pct: None,
            vram_used_bytes: None,
            vram_total_bytes: None,
            temperature_c: None,
            clock_mhz: None,
            power_w: None,
            fan_rpm: None,
        })
    }

    /// The GPU temperature in Celsius: the HID `GPU*` sensors when the machine has any, otherwise the SMC `Tg*`
    /// keys. `None` when the source that applies gives no value. The first call looks for the HID sensors once
    /// and, on a machine without them, frees the HID client unless the die temperature needs it, that is, unless
    /// `THERMAL` is read or kept.
    fn temperature_c(&mut self, wanted: SourceSet, keep: SourceSet) -> Option<f32> {
        if self.hid_gpu_sensor.is_none() {
            self.temperature_open = true;
            self.hid_gpu_sensor = thermal::gpu_sensor_present();
            if closes_shared_hid(
                self.hid_gpu_sensor,
                wanted.contains(SourceSet::THERMAL),
                keep.contains(SourceSet::THERMAL),
            ) {
                self.temperature_open = false;
                hid_temps::close();
            }
        }
        if self.hid_gpu_sensor == Some(true) {
            if let Some(smc) = self.smc_temperature.as_mut() {
                smc.release();
            }
            self.temperature_open = true;
            return thermal::gpu_temperature_c();
        }
        // No HID GPU sensor (or the HID sensors cannot be listed): the SMC keys.
        self.smc_temperature
            .get_or_insert_with(SmcTempSampler::gpu)
            .sample()
            .ok()
    }

    /// Frees what the temperature holds: the HID client and the SMC connection.
    fn release_temperature(&mut self) {
        if self.temperature_open {
            self.temperature_open = false;
            hid_temps::close();
        }
        if let Some(smc) = self.smc_temperature.as_mut() {
            smc.release();
        }
        self.hid_gpu_sensor = None;
    }

    /// Frees the IOReport subscription, the HID client and the SMC connection that this sampler may have opened.
    fn release_private(&mut self) {
        if self.detail_open {
            self.detail_open = false;
            ioreport::release_gpu();
        }
        self.release_temperature();
    }
}

impl Drop for GpuSampler {
    fn drop(&mut self) {
        self.release_private();
    }
}

/// True for the IOKit class names of Apple GPU accelerators (`AGXAcceleratorG17X`, and so on). Intel
/// and AMD accelerators, and the paravirtual GPU of a virtual machine, do not match.
pub(in crate::macos) fn is_apple_gpu_class(class_name: &str) -> bool {
    class_name.starts_with("AGX")
}

/// Finds the Apple GPU accelerator and its name. `None` when there is none.
fn find_accelerator() -> Option<Accelerator> {
    sys::services_of_class(ACCELERATOR_CLASS)
        .into_iter()
        .find_map(|object| {
            let class = sys::class_name(&object)?;
            if !is_apple_gpu_class(&class) {
                return None;
            }
            let name = sys::property(&object, MODEL_KEY)
                // SAFETY: `model` is a valid CF object that lives until the end of this closure, and
                // the text is copied out of it.
                .and_then(|model| unsafe { sys::string_value(model.as_ptr()) })
                .filter(|model| !model.is_empty())
                .unwrap_or(class);
            Some(Accelerator { object, name })
        })
}

/// Reads the driver counters. `None` when the property is missing, which means the service is gone.
fn read_stats(object: &sys::IoObject) -> Option<Stats> {
    let stats = sys::property(object, STATS_KEY)?;
    // SAFETY: `stats` is a valid CF object that outlives the borrowed values read from it, and each
    // value is converted to a plain number before `stats` is dropped.
    unsafe {
        Some(Stats {
            utilization_pct: utilization_pct(sys::f64_value(sys::dict_value(
                stats.as_ptr(),
                UTILIZATION_KEY,
            ))),
            memory_in_use_bytes: bytes_value(sys::f64_value(sys::dict_value(
                stats.as_ptr(),
                MEMORY_IN_USE_KEY,
            ))),
        })
    }
}

/// True when the GPU temperature path frees the shared HID client after it looked for the HID GPU sensors: the
/// machine has none (`sensor` is `Some(false)`) and the die temperature (`THERMAL`) neither reads nor keeps the
/// client.
fn closes_shared_hid(sensor: Option<bool>, thermal_wanted: bool, thermal_kept: bool) -> bool {
    sensor == Some(false) && releases_state(thermal_wanted, thermal_kept)
}

/// A busy percentage, or `None` when it is missing or outside 0 to 100.
fn utilization_pct(value: Option<f64>) -> Option<f32> {
    value
        .filter(|percent| (0.0..=100.0).contains(percent))
        .map(|percent| percent as f32)
}

/// A byte count, or `None` when it is missing, negative or too large to be exact.
fn bytes_value(value: Option<f64>) -> Option<u64> {
    value
        .filter(|bytes| (0.0..=MAX_EXACT_BYTES).contains(bytes))
        .map(|bytes| bytes as u64)
}

/// The used memory, never above the capacity when the capacity is known.
fn clamp_to_total(used: u64, total: Option<u64>) -> u64 {
    total.map_or(used, |total| used.min(total))
}

/// The installed memory in bytes (`hw.memsize`), or `None` when the call fails or returns 0.
fn installed_memory_bytes() -> Option<u64> {
    let name = CString::new("hw.memsize").ok()?;
    let mut value = 0u64;
    let mut size = std::mem::size_of::<u64>();
    // SAFETY: `name` is NUL-terminated, and `value` and `size` describe a valid `u64` buffer.
    let status = unsafe {
        libc::sysctlbyname(
            name.as_ptr(),
            std::ptr::addr_of_mut!(value).cast(),
            &mut size,
            std::ptr::null_mut(),
            0,
        )
    };
    (status == 0 && size == std::mem::size_of::<u64>() && value > 0).then_some(value)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_shared_hid_client_closes_only_when_thermal_neither_reads_nor_keeps_it() {
        assert!(closes_shared_hid(Some(false), false, false));
        assert!(!closes_shared_hid(Some(false), true, false));
        assert!(!closes_shared_hid(Some(false), false, true));
        assert!(!closes_shared_hid(Some(true), false, false));
        assert!(!closes_shared_hid(None, false, false));
    }

    #[test]
    fn only_agx_classes_are_apple_gpus() {
        assert!(is_apple_gpu_class("AGXAcceleratorG17X"));
        assert!(is_apple_gpu_class("AGXAcceleratorG13X"));
        assert!(!is_apple_gpu_class("IntelAccelerator"));
        assert!(!is_apple_gpu_class("AMDRadeonX6000_AmdRadeonAccelerator"));
        assert!(!is_apple_gpu_class("AppleParavirtAccelerator"));
        assert!(!is_apple_gpu_class(""));
    }

    #[test]
    fn utilization_is_kept_only_within_zero_to_one_hundred() {
        assert_eq!(utilization_pct(Some(13.0)), Some(13.0));
        assert_eq!(utilization_pct(Some(0.0)), Some(0.0));
        assert_eq!(utilization_pct(Some(100.0)), Some(100.0));
        assert_eq!(utilization_pct(Some(101.0)), None);
        assert_eq!(utilization_pct(Some(-1.0)), None);
        assert_eq!(utilization_pct(Some(f64::NAN)), None);
        assert_eq!(utilization_pct(None), None);
    }

    #[test]
    fn byte_counts_reject_negative_missing_and_huge_values() {
        assert_eq!(bytes_value(Some(2_095_038_464.0)), Some(2_095_038_464));
        assert_eq!(bytes_value(Some(-1.0)), None);
        assert_eq!(bytes_value(Some(1e300)), None);
        assert_eq!(bytes_value(None), None);
    }

    #[test]
    fn used_memory_never_exceeds_the_total() {
        assert_eq!(clamp_to_total(5, Some(10)), 5);
        assert_eq!(clamp_to_total(15, Some(10)), 10);
        assert_eq!(clamp_to_total(15, None), 15);
    }

    /// A sampler that opened nothing is unchanged by `release`, and a second `release` is harmless.
    #[test]
    fn release_on_a_fresh_sampler_is_a_no_op_and_can_repeat() {
        let mut sampler = GpuSampler::new();
        sampler.release();
        sampler.release();
        assert!(!sampler.detail_open);
        assert!(!sampler.temperature_open);
        assert!(sampler.accelerator.is_none());
    }

    /// Smoke test: tolerates a machine without an Apple GPU (Intel, VM, CI).
    #[test]
    fn live_probe_and_sample_are_consistent_or_no_hardware() {
        let mut sampler = GpuSampler::new();
        let (status, infos) = sampler.probe();
        if let Err(reason) = status {
            assert_eq!(reason, Reason::NoHardware);
            assert!(infos.is_empty());
            assert_eq!(
                sampler
                    .sample(SourceSet::GPU, SourceSet::empty(), 0)
                    .unwrap_err(),
                Reason::NoHardware
            );
            return;
        }
        assert_eq!(infos.len(), 1);
        assert_eq!(infos[0].slot, 0);
        assert_eq!(infos[0].kind, GpuKind::Integrated);
        assert!(!infos[0].name.is_empty());
        assert!(infos[0].vram_total_bytes.map_or(true, |total| total > 0));

        let mut all = SourceSet::empty();
        for flag in [
            SourceSet::GPU,
            SourceSet::GPU_VRAM,
            SourceSet::GPU_TEMP,
            SourceSet::GPU_DETAIL,
        ] {
            all.insert(flag);
        }
        let first = sampler
            .sample(all, SourceSet::empty(), 0)
            .expect("the GPU was probed");
        std::thread::sleep(std::time::Duration::from_millis(200));
        let second = sampler
            .sample(all, SourceSet::empty(), 1_000)
            .expect("the GPU was probed");
        for reading in [first, second] {
            assert_eq!(reading.gpus.len(), 1);
            let gpu = &reading.gpus[0];
            assert!(gpu.usage_pct.map_or(true, |u| (0.0..=100.0).contains(&u)));
            if let (Some(used), Some(total)) = (gpu.vram_used_bytes, gpu.vram_total_bytes) {
                assert!(used <= total);
            }
            assert!(gpu
                .temperature_c
                .map_or(true, |t| (20.0..=125.0).contains(&t)));
            assert!(gpu
                .clock_mhz
                .map_or(true, |c| (0.0..=10_000.0).contains(&c)));
            assert!(gpu.power_w.map_or(true, |w| (0.0..=500.0).contains(&w)));
            assert!(gpu.fan_rpm.is_none());
        }

        // Only the asked-for fields are filled.
        let only_usage = sampler
            .sample(SourceSet::GPU, SourceSet::empty(), 2_000)
            .unwrap();
        let gpu = &only_usage.gpus[0];
        assert!(gpu.vram_used_bytes.is_none() && gpu.vram_total_bytes.is_none());
        assert!(gpu.temperature_c.is_none() && gpu.clock_mhz.is_none() && gpu.power_w.is_none());
    }
}
