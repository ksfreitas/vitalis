//! Battery charge, power state and time-remaining readings (architecture Decision 13, FR-008).
//!
//! `GetSystemPowerStatus` reports the battery without opening a handle, so the sampler keeps no state.
//! A machine without a system battery (BatteryFlag 128) reports `NoHardware`, and the Battery module
//! stays hidden there (FR-008).

use windows_sys::Win32::System::Power::{GetSystemPowerStatus, SYSTEM_POWER_STATUS};

use crate::{BatteryReading, Reason, Sampled};

/// BatteryFlag value for "no system battery".
const NO_SYSTEM_BATTERY: u8 = 128;
/// BatteryFlag value for "unknown status". The same value marks an unknown percentage.
const UNKNOWN_BYTE: u8 = 255;
/// BatteryFlag bit for "charging".
const CHARGING_BIT: u8 = 8;
/// ACLineStatus value for mains power online.
const AC_ONLINE: u8 = 1;
/// BatteryLifeTime value for "unknown time remaining".
const UNKNOWN_TIME: u32 = u32::MAX;

/// The fields of SYSTEM_POWER_STATUS that the reading uses, as plain values.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SystemPowerStatusLike {
    pub ac_line_status: u8,
    pub battery_flag: u8,
    pub battery_life_percent: u8,
    pub battery_life_time: u32,
}

/// Maps the power status to a battery reading.
///
/// BatteryFlag 128 means no system battery. BatteryFlag 255 with an unknown percentage means the
/// machine reports no battery information. Both give `NoHardware`. A charge above 100 (255 is the
/// unknown value) gives `DriverMissingField`.
pub fn battery_from_status(status: &SystemPowerStatusLike) -> Sampled<BatteryReading> {
    if status.battery_flag == NO_SYSTEM_BATTERY
        || (status.battery_flag == UNKNOWN_BYTE && status.battery_life_percent == UNKNOWN_BYTE)
    {
        return Err(Reason::NoHardware);
    }
    if status.battery_life_percent > 100 {
        return Err(Reason::DriverMissingField);
    }
    Ok(BatteryReading {
        percent: f32::from(status.battery_life_percent),
        // With an unknown status the flag bits mean nothing, so the battery reads as not charging.
        charging: status.battery_flag != UNKNOWN_BYTE && status.battery_flag & CHARGING_BIT != 0,
        on_ac: status.ac_line_status == AC_ONLINE,
        seconds_remaining: (status.battery_life_time != UNKNOWN_TIME)
            .then_some(status.battery_life_time),
    })
}

/// Reads the battery through GetSystemPowerStatus.
#[derive(Default)]
pub struct BatterySampler;

impl BatterySampler {
    /// Creates a sampler. It holds no handle.
    pub fn new() -> BatterySampler {
        BatterySampler
    }

    /// Reports whether a readable battery is present.
    pub fn probe(&self) -> Sampled<()> {
        read_battery().map(|_| ())
    }

    /// Reads the battery now.
    pub fn sample(&mut self) -> Sampled<BatteryReading> {
        read_battery()
    }
}

/// Reads the system power status and maps it. A failed call counts as no battery, so the module
/// stays hidden rather than showing a guess (FR-008).
fn read_battery() -> Sampled<BatteryReading> {
    let status = read_power_status().ok_or(Reason::NoHardware)?;
    battery_from_status(&status)
}

/// The system power status, or `None` when the call fails.
fn read_power_status() -> Option<SystemPowerStatusLike> {
    // SAFETY: SYSTEM_POWER_STATUS holds only integers, so the all-zero bit pattern is a valid value,
    // and the call overwrites it.
    let mut status: SYSTEM_POWER_STATUS = unsafe { std::mem::zeroed() };
    // SAFETY: the pointer refers to `status`, which is alive and writable for the whole call.
    let ok = unsafe { GetSystemPowerStatus(&mut status) };
    (ok != 0).then_some(SystemPowerStatusLike {
        ac_line_status: status.ACLineStatus,
        battery_flag: status.BatteryFlag,
        battery_life_percent: status.BatteryLifePercent,
        battery_life_time: status.BatteryLifeTime,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn status(ac: u8, flag: u8, percent: u8, life_time: u32) -> SystemPowerStatusLike {
        SystemPowerStatusLike {
            ac_line_status: ac,
            battery_flag: flag,
            battery_life_percent: percent,
            battery_life_time: life_time,
        }
    }

    #[test]
    fn no_system_battery_is_no_hardware() {
        // BatteryFlag 128 on a desktop, with AC online and the charge unknown.
        let reading = battery_from_status(&status(1, 128, 255, UNKNOWN_TIME));
        assert_eq!(reading, Err(Reason::NoHardware));
    }

    #[test]
    fn unknown_battery_status_is_no_hardware() {
        assert_eq!(
            battery_from_status(&status(255, 255, 255, UNKNOWN_TIME)),
            Err(Reason::NoHardware)
        );
    }

    #[test]
    fn battery_with_unknown_charge_is_driver_missing_field() {
        assert_eq!(
            battery_from_status(&status(0, 1, 255, UNKNOWN_TIME)),
            Err(Reason::DriverMissingField)
        );
    }

    #[test]
    fn eighty_percent_on_ac_while_charging() {
        let reading = battery_from_status(&status(1, 8, 80, UNKNOWN_TIME)).unwrap();
        assert!((reading.percent - 80.0).abs() < 1e-6);
        assert!(reading.charging);
        assert!(reading.on_ac);
        assert_eq!(reading.seconds_remaining, None);
    }

    #[test]
    fn thirty_percent_on_battery_with_time_remaining() {
        let reading = battery_from_status(&status(0, 2, 30, 1800)).unwrap();
        assert!((reading.percent - 30.0).abs() < 1e-6);
        assert!(!reading.charging);
        assert!(!reading.on_ac);
        assert_eq!(reading.seconds_remaining, Some(1800));
    }

    #[test]
    fn unknown_time_remaining_is_none() {
        let reading = battery_from_status(&status(0, 1, 55, UNKNOWN_TIME)).unwrap();
        assert_eq!(reading.seconds_remaining, None);
        assert!(!reading.charging);
    }

    #[test]
    fn live_sample_reports_no_hardware_or_a_percent() {
        let mut sampler = BatterySampler::new();
        match sampler.sample() {
            Err(reason) => assert_eq!(reason, Reason::NoHardware),
            Ok(reading) => assert!(
                (0.0..=100.0).contains(&reading.percent),
                "percent out of range {}",
                reading.percent
            ),
        }
    }

    #[test]
    fn live_probe_reports_no_hardware_or_ok() {
        let probe = BatterySampler::new().probe();
        assert!(
            matches!(probe, Ok(()) | Err(Reason::NoHardware)),
            "unexpected probe result {probe:?}"
        );
    }
}
