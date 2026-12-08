//! Memory pressure for the macOS memory panel (`MEMORY_PRESSURE`).
//!
//! Two public sysctl values give the pressure, the same notion as the Memory Pressure graph of Activity Monitor:
//! - `kern.memorystatus_vm_pressure_level` is the level the kernel reports: 1 normal, 2 warning, 4 critical.
//! - `kern.memorystatus_level` is the percentage of memory that is free, 0 to 100. The pressure in percent is the
//!   rest: `100 - level`.
//!
//! Each request is two sysctl reads, and nothing is kept between requests. No private API, no elevation and no
//! driver are needed. A level that the kernel does not report, or one this decoder does not know, makes the
//! reading unavailable rather than a guess. A failed or out-of-range percentage leaves the percentage out and
//! keeps the level.

use super::memory::sysctl_u64;
use crate::{MemoryPressure, Reason, Sampled};

/// The level code of the core (0 normal, 1 warning, 2 critical) from the kernel's value of
/// `kern.memorystatus_vm_pressure_level` (1, 2 or 4). Any other value is `None`.
fn level_from_kernel(raw: u64) -> Option<u8> {
    match raw {
        1 => Some(0),
        2 => Some(1),
        4 => Some(2),
        _ => None,
    }
}

/// The pressure in percent from the free share that `kern.memorystatus_level` reports. A value above 100 is not
/// a percentage and gives `None`.
fn percent_from_free_level(raw: u64) -> Option<u8> {
    u8::try_from(raw)
        .ok()
        .filter(|free| *free <= 100)
        .map(|free| 100 - free)
}

/// The reading from the two raw sysctl values. The level decides availability; the percentage is optional.
fn reading_from_raw(level: Option<u64>, free_level: Option<u64>) -> Sampled<MemoryPressure> {
    let level = level.and_then(level_from_kernel).ok_or(Reason::NoSensor)?;
    Ok(MemoryPressure {
        level,
        percent: free_level.and_then(percent_from_free_level),
    })
}

/// Reads the memory pressure. It keeps no state between calls.
#[derive(Debug, Default)]
pub struct MemoryPressureSampler;

impl MemoryPressureSampler {
    /// Reads the level and the free share now. `Reason::NoSensor` when the level cannot be read or decoded.
    pub fn sample(&mut self) -> Sampled<MemoryPressure> {
        reading_from_raw(
            sysctl_u64(c"kern.memorystatus_vm_pressure_level"),
            sysctl_u64(c"kern.memorystatus_level"),
        )
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_kernel_levels_map_to_the_core_codes() {
        assert_eq!(level_from_kernel(1), Some(0));
        assert_eq!(level_from_kernel(2), Some(1));
        assert_eq!(level_from_kernel(4), Some(2));
    }

    #[test]
    fn an_unknown_kernel_level_has_no_code() {
        for raw in [0, 3, 5, 8, 255, u64::MAX] {
            assert_eq!(level_from_kernel(raw), None, "raw {raw}");
        }
    }

    #[test]
    fn the_pressure_percent_is_the_rest_of_the_free_share() {
        assert_eq!(percent_from_free_level(100), Some(0));
        assert_eq!(percent_from_free_level(63), Some(37));
        assert_eq!(percent_from_free_level(0), Some(100));
    }

    #[test]
    fn an_out_of_range_free_share_has_no_percent() {
        for raw in [101, 255, 256, 1_000, u64::MAX] {
            assert_eq!(percent_from_free_level(raw), None, "raw {raw}");
        }
    }

    #[test]
    fn the_reading_joins_the_level_and_the_percent() {
        assert_eq!(
            reading_from_raw(Some(1), Some(63)),
            Ok(MemoryPressure {
                level: 0,
                percent: Some(37)
            })
        );
        assert_eq!(
            reading_from_raw(Some(4), Some(4)),
            Ok(MemoryPressure {
                level: 2,
                percent: Some(96)
            })
        );
    }

    #[test]
    fn a_missing_or_out_of_range_percent_keeps_the_level() {
        let expected = Ok(MemoryPressure {
            level: 1,
            percent: None,
        });
        assert_eq!(reading_from_raw(Some(2), None), expected);
        assert_eq!(reading_from_raw(Some(2), Some(500)), expected);
    }

    #[test]
    fn a_missing_or_unknown_level_is_unavailable() {
        assert_eq!(reading_from_raw(None, Some(50)), Err(Reason::NoSensor));
        assert_eq!(reading_from_raw(Some(3), Some(50)), Err(Reason::NoSensor));
    }

    /// One real read of this Mac. It skips where the sysctl is missing, so it runs only where the level is known.
    #[test]
    #[ignore = "needs the kern.memorystatus_vm_pressure_level sysctl of a Mac"]
    fn live_pressure_is_consistent_with_the_sysctl_values() {
        let Some(raw_level) = sysctl_u64(c"kern.memorystatus_vm_pressure_level") else {
            eprintln!("skipped: kern.memorystatus_vm_pressure_level is not available");
            return;
        };
        let mut sampler = MemoryPressureSampler;
        match sampler.sample() {
            Ok(reading) => {
                assert!(reading.level <= 2, "level {}", reading.level);
                assert!(reading.percent.is_none_or(|percent| percent <= 100));
            }
            Err(reason) => {
                assert_eq!(Reason::NoSensor, reason);
                assert_eq!(level_from_kernel(raw_level), None, "raw {raw_level}");
            }
        }
    }
}
