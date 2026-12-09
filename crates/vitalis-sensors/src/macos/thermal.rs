//! Processor and GPU temperatures on macOS from the private HID temperature sensors (ADR 0007).
//!
//! This file uses private Apple interfaces under ADR 0007, through `hid_temps.rs`, and follows its
//! fail-closed rule: when the sensors are missing, or none passes the filters below, the reading is
//! unavailable with a reason. It is never zero.
//!
//! Sensor names seen on the development machine (Apple M5 Pro, macOS 27): `PMU tdie1` to `PMU tdie14`
//! (processor die sensors, several services per name), `PMU tdev1` to `PMU tdev8` (about -9201 when
//! unused), `PMU tcal` (a calibration constant), `gas gauge battery`, `NAND CH0 temp` and `als-temp*`
//! (no event). There is no GPU-specific HID sensor on that machine. Older chips name their die sensors
//! `pACC MTR Temp Sensor<n>` and `eACC MTR Temp Sensor<n>` and have `GPU MTR Temp Sensor<n>`, so the
//! name rules below cover those too, but only the development machine has been observed.
//!
//! The GPU temperature therefore has two sources. The HID `GPU*` sensors are used when the machine has
//! any; otherwise `gpu.rs` reads the SMC `Tg*` keys (`smc.rs`, 42 of them on the development machine, ADR 0007
//! amendment of 2026-12-07). The internal disk (`NAND CH<n> temp`, one service per channel) is read for the Disk
//! panel by [`storage_temperature_c`], with the same plausibility rule and the same client.
//!
//! A sensor counts only when its value is plausible for a processor or GPU die (20 to 125 degrees
//! Celsius, inclusive), the same rule as the Windows sampler. Services that share a name are merged into
//! one zone with their highest value.

use super::hid_temps::{self, ReadMode};
use crate::{Reason, Sampled, ThermalReading, ZoneKind};

/// Lowest die temperature accepted, in Celsius, inclusive.
const MIN_PLAUSIBLE_C: f32 = 20.0;
/// Highest die temperature accepted, in Celsius, inclusive.
const MAX_PLAUSIBLE_C: f32 = 125.0;

/// Reads the processor temperature. The HID client stays open between samples while the source is
/// wanted; [`ThermalSampler::close`] or dropping the sampler frees it.
#[derive(Debug, Default)]
pub struct ThermalSampler {
    /// True once a sample opened the shared client, so that `close` and drop only free what was used.
    opened: bool,
}

impl ThermalSampler {
    /// Creates a sampler. Nothing is opened until `probe` or the first `sample`.
    pub fn new() -> ThermalSampler {
        ThermalSampler::default()
    }

    /// Reads the sensors once and reports `Ok` when at least one processor die sensor is plausible,
    /// and `NoSensor` otherwise. The client is closed again unless a sample already kept it open.
    pub fn probe(&mut self) -> Sampled<()> {
        let result = reading_from(hid_temps::read_where(is_cpu_die_sensor)).map(|_| ());
        if !self.opened {
            hid_temps::close();
        }
        result
    }

    /// Reads the processor die sensors once. With `full` every die sensor is read, so the zones are all of them and
    /// `hottest_c` is their maximum. With `full` false only the hottest die sensors are read, so the zones of the
    /// reading are those sensors and `hottest_c` is their maximum (never a stale value). A panel that lists the zones
    /// asks for a full read. The client stays open for the next call.
    pub fn sample(&mut self, full: bool) -> Sampled<ThermalReading> {
        self.opened = true;
        let mode = if full {
            ReadMode::Full
        } else {
            ReadMode::Hottest(hid_temps::HOT_NAMES_PER_TICK)
        };
        reading_from(hid_temps::read_where_mode(is_cpu_die_sensor, mode))
    }

    /// True while a sample has opened the shared client and no close has followed it.
    #[cfg(test)]
    pub(super) fn is_open(&self) -> bool {
        self.opened
    }

    /// Frees the HID client. The next sample creates it again. Dropping the sampler also frees it. With
    /// nothing opened by this sampler it does nothing, so a caller may repeat it on every tick without
    /// closing the client that the GPU temperature shares.
    pub fn close(&mut self) {
        if self.opened {
            self.opened = false;
            hid_temps::close();
        }
    }
}

impl Drop for ThermalSampler {
    fn drop(&mut self) {
        if self.opened {
            hid_temps::close();
        }
    }
}

/// The GPU temperature in Celsius: the hottest plausible sensor whose name marks it as a GPU sensor.
/// `None` when the machine has no such sensor (the development machine has none) or the sensors are
/// unavailable. It reads the shared client and leaves it open for the next call; whoever stops asking
/// calls [`ThermalSampler::close`] or `hid_temps::close`.
pub fn gpu_temperature_c() -> Option<f32> {
    gpu_temperature_from(&hid_temps::read_where(is_gpu_sensor)?)
}

/// The temperature of the internal storage in Celsius: the hottest plausible `NAND CH<n> temp` sensor. `None`
/// when the machine has no such sensor or the sensors are unavailable. It reads the shared client and leaves
/// it open for the next call; whoever stops asking calls `hid_temps::close`.
pub fn storage_temperature_c() -> Option<f32> {
    storage_temperature_from(&hid_temps::read_where(is_storage_sensor)?)
}

/// True when the machine lists a HID sensor whose name marks it as a GPU sensor. `None` when the sensors
/// cannot be listed. It reads no temperature.
pub(super) fn gpu_sensor_present() -> Option<bool> {
    hid_temps::has_name_where(is_gpu_sensor)
}

/// Builds the reading from the raw sensor list. A missing list is `NoSensor`.
fn reading_from(sensors: Option<Vec<(String, f32)>>) -> Sampled<ThermalReading> {
    let sensors = sensors.ok_or(Reason::NoSensor)?;
    let zones = cpu_zones(&sensors);
    let hottest_c = zones
        .iter()
        .map(|(_, celsius)| *celsius)
        .reduce(f32::max)
        .ok_or(Reason::NoSensor)?;
    let (zone_names, zones): (Vec<String>, Vec<f32>) = zones.into_iter().unzip();
    let zone_kinds: Vec<ZoneKind> = zone_names.iter().map(|name| zone_kind_for(name)).collect();
    Ok(ThermalReading {
        hottest_c,
        zones,
        zone_names,
        zone_kinds,
        cpu_c: None,
    })
}

/// The kind of a zone from its platform name. The names that the die filter accepts are `PMU tdie<n>`, `pACC`
/// and `eACC`; the match ignores case, as the filter does. Any other name is `Other`.
fn zone_kind_for(name: &str) -> ZoneKind {
    let lower = name.to_ascii_lowercase();
    if lower.starts_with("pmu tdie") {
        ZoneKind::Cpu
    } else if lower.starts_with("pacc") || lower.starts_with("eacc") {
        ZoneKind::CpuDie
    } else {
        ZoneKind::Other
    }
}

/// True for the names of processor die sensors: `PMU tdie<n>` and the `pACC`/`eACC` sensors of earlier
/// chips. The match ignores case.
pub(super) fn is_cpu_die_sensor(name: &str) -> bool {
    let lower = name.to_ascii_lowercase();
    lower.starts_with("pmu tdie") || lower.starts_with("pacc") || lower.starts_with("eacc")
}

/// True for the names of GPU sensors, such as `GPU MTR Temp Sensor1`. The match ignores case.
pub(super) fn is_gpu_sensor(name: &str) -> bool {
    name.to_ascii_lowercase().starts_with("gpu")
}

/// True for the names of storage sensors, such as `NAND CH0 temp`. The match ignores case.
pub(super) fn is_storage_sensor(name: &str) -> bool {
    let lower = name.to_ascii_lowercase();
    lower.starts_with("nand ch") && lower.ends_with(" temp")
}

/// True when the value is a plausible die temperature (20 to 125 Celsius, inclusive). NaN is not.
pub(super) fn is_plausible(celsius: f32) -> bool {
    (MIN_PLAUSIBLE_C..=MAX_PLAUSIBLE_C).contains(&celsius)
}

/// The plausible readings of the sensors that `wanted` accepts, one zone per name with the highest
/// value, in the order the names first appear.
fn zones_where(sensors: &[(String, f32)], wanted: fn(&str) -> bool) -> Vec<(String, f32)> {
    let mut zones: Vec<(String, f32)> = Vec::new();
    for (name, celsius) in sensors {
        if !wanted(name) || !is_plausible(*celsius) {
            continue;
        }
        match zones.iter_mut().find(|(known, _)| known == name) {
            Some((_, highest)) => *highest = highest.max(*celsius),
            None => zones.push((name.clone(), *celsius)),
        }
    }
    zones
}

/// The processor die zones.
fn cpu_zones(sensors: &[(String, f32)]) -> Vec<(String, f32)> {
    zones_where(sensors, is_cpu_die_sensor)
}

/// The hottest plausible GPU sensor, or `None`.
fn gpu_temperature_from(sensors: &[(String, f32)]) -> Option<f32> {
    zones_where(sensors, is_gpu_sensor)
        .into_iter()
        .map(|(_, celsius)| celsius)
        .reduce(f32::max)
}

/// The hottest plausible storage sensor, or `None`.
fn storage_temperature_from(sensors: &[(String, f32)]) -> Option<f32> {
    zones_where(sensors, is_storage_sensor)
        .into_iter()
        .map(|(_, celsius)| celsius)
        .reduce(f32::max)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn sensors(list: &[(&str, f32)]) -> Vec<(String, f32)> {
        list.iter().map(|(n, v)| ((*n).to_string(), *v)).collect()
    }

    #[test]
    fn die_sensor_names_are_recognized() {
        for name in [
            "PMU tdie1",
            "PMU tdie14",
            "pACC MTR Temp Sensor3",
            "eACC MTR Temp Sensor0",
        ] {
            assert!(is_cpu_die_sensor(name), "{name}");
        }
        for name in [
            "PMU tdev1",
            "PMU tcal",
            "gas gauge battery",
            "NAND CH0 temp",
            "GPU MTR Temp Sensor1",
        ] {
            assert!(!is_cpu_die_sensor(name), "{name}");
        }
        assert!(is_gpu_sensor("GPU MTR Temp Sensor1"));
        assert!(!is_gpu_sensor("PMU tdie1"));
    }

    #[test]
    fn plausible_range_is_inclusive() {
        assert!(is_plausible(20.0));
        assert!(is_plausible(125.0));
        assert!(!is_plausible(19.9));
        assert!(!is_plausible(125.1));
        assert!(!is_plausible(-9201.14));
        assert!(!is_plausible(f32::NAN));
    }

    #[test]
    fn reading_keeps_plausible_die_zones_and_merges_duplicate_names() {
        let list = sensors(&[
            ("PMU tdie1", 52.6),
            ("PMU tdie1", 53.7),
            ("PMU tdie2", 50.8),
            ("PMU tdev1", -9201.14),
            ("PMU tdie9", 140.0),
            ("PMU tcal", 51.8),
            ("gas gauge battery", 29.0),
        ]);
        let reading = reading_from(Some(list)).unwrap();
        assert_eq!(reading.zones, vec![53.7, 50.8]);
        assert_eq!(reading.zone_names, vec!["PMU tdie1", "PMU tdie2"]);
        assert_eq!(reading.hottest_c, 53.7);
    }

    #[test]
    fn no_usable_die_sensor_is_no_sensor() {
        assert_eq!(reading_from(None), Err(Reason::NoSensor));
        assert_eq!(reading_from(Some(Vec::new())), Err(Reason::NoSensor));
        let only_other = sensors(&[("PMU tdev1", -9201.0), ("NAND CH0 temp", 34.0)]);
        assert_eq!(reading_from(Some(only_other)), Err(Reason::NoSensor));
        let out_of_range = sensors(&[("PMU tdie1", 19.0), ("PMU tdie2", 126.0)]);
        assert_eq!(reading_from(Some(out_of_range)), Err(Reason::NoSensor));
    }

    #[test]
    fn gpu_temperature_is_the_hottest_plausible_gpu_sensor() {
        let list = sensors(&[
            ("GPU MTR Temp Sensor1", 48.0),
            ("GPU MTR Temp Sensor2", 51.5),
            ("GPU MTR Temp Sensor3", -9201.0),
            ("PMU tdie1", 90.0),
        ]);
        assert_eq!(gpu_temperature_from(&list), Some(51.5));
        assert_eq!(gpu_temperature_from(&sensors(&[("PMU tdie1", 50.0)])), None);
        assert_eq!(gpu_temperature_from(&[]), None);
    }

    #[test]
    fn storage_sensor_names_are_recognized() {
        for name in ["NAND CH0 temp", "NAND CH1 temp", "nand ch0 temp"] {
            assert!(is_storage_sensor(name), "{name}");
        }
        for name in [
            "PMU tdie1",
            "NAND CH0",
            "gas gauge battery",
            "GPU MTR Temp Sensor1",
            "",
        ] {
            assert!(!is_storage_sensor(name), "{name}");
        }
        assert!(!is_cpu_die_sensor("NAND CH0 temp"));
        assert!(!is_gpu_sensor("NAND CH0 temp"));
    }

    #[test]
    fn storage_temperature_is_the_hottest_plausible_channel() {
        let list = sensors(&[
            ("NAND CH0 temp", 34.0),
            ("NAND CH1 temp", 38.5),
            ("NAND CH2 temp", -9201.0),
            ("PMU tdie1", 90.0),
        ]);
        assert_eq!(storage_temperature_from(&list), Some(38.5));
        assert_eq!(
            storage_temperature_from(&sensors(&[("PMU tdie1", 50.0)])),
            None
        );
        assert_eq!(
            storage_temperature_from(&sensors(&[("NAND CH0 temp", 19.0)])),
            None,
            "below the plausible range"
        );
        assert_eq!(storage_temperature_from(&[]), None);
    }

    #[test]
    fn zone_kinds_follow_the_sensor_names() {
        assert_eq!(zone_kind_for("PMU tdie1"), ZoneKind::Cpu);
        assert_eq!(zone_kind_for("pmu tdie14"), ZoneKind::Cpu);
        assert_eq!(zone_kind_for("pACC MTR Temp Sensor3"), ZoneKind::CpuDie);
        assert_eq!(zone_kind_for("eACC MTR Temp Sensor0"), ZoneKind::CpuDie);
        assert_eq!(zone_kind_for("NAND CH0 temp"), ZoneKind::Other);
        assert_eq!(zone_kind_for(""), ZoneKind::Other);
    }

    #[test]
    fn reading_has_one_kind_per_zone_and_no_processor_temperature() {
        let list = sensors(&[
            ("PMU tdie1", 52.6),
            ("PMU tdie2", 50.8),
            ("eACC MTR Temp Sensor0", 47.0),
        ]);
        let reading = reading_from(Some(list)).unwrap();
        assert_eq!(
            reading.zone_kinds,
            vec![ZoneKind::Cpu, ZoneKind::Cpu, ZoneKind::CpuDie]
        );
        assert_eq!(reading.zone_kinds.len(), reading.zones.len());
        assert_eq!(reading.cpu_c, None);
    }

    /// Smoke test: tolerates a machine without sensors (VM, CI): it only accepts `Ok` or `NoSensor`.
    #[test]
    fn live_sampler_is_ok_or_no_sensor() {
        let mut sampler = ThermalSampler::new();
        let probe = sampler.probe();
        assert!(matches!(probe, Ok(()) | Err(Reason::NoSensor)), "{probe:?}");
        match sampler.sample(true) {
            Ok(reading) => {
                assert!(is_plausible(reading.hottest_c));
                assert!(!reading.zones.is_empty());
                assert_eq!(reading.zone_names.len(), reading.zones.len());
                assert!(reading.zones.iter().all(|c| is_plausible(*c)));
                assert!(reading.zones.iter().all(|c| *c <= reading.hottest_c));
            }
            Err(reason) => assert_eq!(reason, Reason::NoSensor),
        }
        if let Some(gpu) = gpu_temperature_c() {
            assert!(is_plausible(gpu));
        }
        if let Some(storage) = storage_temperature_c() {
            assert!(is_plausible(storage));
        } else {
            eprintln!("skipped: no storage sensor on this machine");
        }
        sampler.close();
        hid_temps::close();
    }
}
