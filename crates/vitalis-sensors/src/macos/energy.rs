//! The power of each energy component and of the whole system on macOS (`ENERGY`, ADR 0007 amendment of
//! 2026-12-07).
//!
//! The components come from the IOReport `Energy Model` group (`ioreport::energy_components`): the energy
//! counters are differenced between two ticks and divided by the time between them. The power of the whole
//! system comes from the SMC key `PSTR` (`smc::SmcPowerSampler`), which needs no earlier tick. Either part may be
//! missing, and a missing part is left out, never reported as zero.
//!
//! Seen on the development machine (Apple M5 Pro, macOS 27): `PSTR` is readable, and in the `Energy Model` group
//! only `GPU Energy` ever moves. `CPU Energy`, `ANE0`, `DRAM0`, `DISP0` and the others exist but read zero in
//! every tick, even with every core busy, so they are not reported (see `ioreport::energy_component`). The
//! processor power is therefore unavailable on that machine.
//!
//! Both subscriptions exist only while `ENERGY` is requested: the macOS sampler calls [`EnergySampler::release`]
//! on the first tick without the flag.

use super::ioreport;
use super::smc::SmcPowerSampler;
use crate::{EnergyReading, PowerComponent, Reason, Sampled};

/// Reads the energy components and the system power.
#[derive(Default)]
pub struct EnergySampler {
    system: SmcPowerSampler,
    /// True while the IOReport subscription may be open.
    components_open: bool,
}

impl EnergySampler {
    /// Creates a sampler. Nothing is opened until the first `sample`.
    pub fn new() -> EnergySampler {
        EnergySampler::default()
    }

    /// Reads the system power and the components. The first call after a release has no components (it only
    /// takes the baseline). `Err(NoSensor)` when neither part can be read.
    pub fn sample(&mut self) -> Sampled<EnergyReading> {
        self.components_open = true;
        let components = ioreport::energy_components();
        let system_w = self.system.sample();
        reading_from(components, system_w)
    }

    /// Frees both subscriptions. With nothing open it only checks two flags, so it may be repeated on every tick.
    pub fn release(&mut self) {
        if self.components_open {
            self.components_open = false;
            ioreport::release_energy();
        }
        self.system.release();
    }

    /// True while the SMC connection is open. For tests.
    #[cfg(test)]
    pub(super) fn is_open(&self) -> bool {
        self.system.is_open()
    }
}

impl Drop for EnergySampler {
    fn drop(&mut self) {
        self.release();
    }
}

/// Builds the reading from its two parts. `None` components is a source that is not available or a baseline
/// tick; it is an error only when the system power is missing too.
fn reading_from(
    components: Option<Vec<(String, f32)>>,
    system_w: Option<f32>,
) -> Sampled<EnergyReading> {
    if components.is_none() && system_w.is_none() {
        return Err(Reason::NoSensor);
    }
    Ok(EnergyReading {
        components: components
            .unwrap_or_default()
            .into_iter()
            .filter(|(_, watts)| watts.is_finite() && *watts >= 0.0)
            .map(|(name, watts)| PowerComponent { name, watts })
            .collect(),
        system_w: system_w.filter(|watts| watts.is_finite() && *watts > 0.0),
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_missing_part_is_left_out_and_two_missing_parts_are_an_error() {
        assert_eq!(reading_from(None, None), Err(Reason::NoSensor));
        let only_system = reading_from(None, Some(18.5)).unwrap();
        assert!(only_system.components.is_empty());
        assert_eq!(only_system.system_w, Some(18.5));
        let only_components = reading_from(Some(vec![("GPU Energy".into(), 0.5)]), None).unwrap();
        assert_eq!(only_components.components.len(), 1);
        assert_eq!(only_components.system_w, None);
    }

    #[test]
    fn values_that_are_not_powers_are_dropped() {
        let reading = reading_from(
            Some(vec![
                ("CPU Energy".into(), f32::NAN),
                ("GPU Energy".into(), -1.0),
                ("ANE".into(), 0.0),
                ("DRAM".into(), 1.5),
            ]),
            Some(0.0),
        )
        .unwrap();
        let names: Vec<&str> = reading.components.iter().map(|c| c.name.as_str()).collect();
        assert_eq!(names, ["ANE", "DRAM"], "an idle component keeps its zero");
        assert_eq!(reading.system_w, None, "no system draws zero");
    }

    /// Live test: tolerates a machine without IOReport or SMC (VM, CI). The connection closes on release.
    #[test]
    fn live_energy_is_sane_or_unavailable() {
        let mut sampler = EnergySampler::new();
        let _ = sampler.sample();
        std::thread::sleep(std::time::Duration::from_millis(300));
        match sampler.sample() {
            Ok(reading) => {
                for component in &reading.components {
                    assert!(component.watts.is_finite() && component.watts >= 0.0);
                }
            }
            Err(reason) => assert_eq!(reason, Reason::NoSensor),
        }
        sampler.release();
        assert!(!sampler.is_open(), "release frees the SMC connection");
    }
}
