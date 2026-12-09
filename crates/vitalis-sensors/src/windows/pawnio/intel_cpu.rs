//! Intel processor temperature and RAPL power through the PawnIO module `IntelMSR` (architecture Decision 8,
//! contracts.md "Register formulas" and "Allowed module functions").
//!
//! The chip code calls only `ioctl_read_msr`. `ioctl_write_msr` is never called. Model-specific registers need no
//! shared mutex: contracts.md "Shared mutexes" lists the SMN, Super I/O and SMBus groups only. This module opens
//! nothing: the caller passes a [`ModuleCalls`], and the tests pass a fake.

// hw_sensors.rs (Tier B) uses this module.
#![allow(dead_code)]

use super::executor::{ModuleCalls, PawnError};

/// IA32_TEMPERATURE_TARGET: TjMax in bits 23:16 (Intel SDM vol. 4).
const MSR_TEMPERATURE_TARGET: u64 = 0x1A2;
/// IA32_PACKAGE_THERM_STATUS: the digital readout below TjMax in bits 22:16, and the valid bit 31 (Intel SDM vol. 4).
const MSR_PACKAGE_THERM_STATUS: u64 = 0x1B1;
/// MSR_RAPL_POWER_UNIT: the energy status units in bits 12:8 (Intel SDM vol. 3B, RAPL).
const MSR_RAPL_POWER_UNIT: u64 = 0x606;
/// MSR_PKG_ENERGY_STATUS, the package energy counter (Intel SDM vol. 3B, RAPL).
const MSR_PKG_ENERGY_STATUS: u64 = 0x611;
/// MSR_PP0_ENERGY_STATUS, the cores (power plane 0) energy counter (Intel SDM vol. 3B, RAPL).
const MSR_PP0_ENERGY_STATUS: u64 = 0x639;
/// MSR_DRAM_ENERGY_STATUS, the DRAM energy counter (Intel SDM vol. 3B, RAPL).
const MSR_DRAM_ENERGY_STATUS: u64 = 0x619;
/// MSR_PLATFORM_ENERGY_STATUS, the platform (PSYS) energy counter (Intel SDM vol. 3B, RAPL).
const MSR_PLATFORM_ENERGY_STATUS: u64 = 0x64D;
/// The highest power, in watts, at which the energy counters are trusted. A gap between two reads that is longer than
/// one wrap of a 32-bit counter at this power could hide a wrap, so no power is given for it.
const MAX_TRUSTED_WATTS: f64 = 1000.0;

/// The power of one Intel processor for one tick. Each value is None when its counter has no reading.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct IntelPower {
    /// The package power in watts (RAPL package domain).
    pub package_w: Option<f32>,
    /// The cores power in watts (RAPL PP0 domain).
    pub cores_w: Option<f32>,
    /// The DRAM power in watts (RAPL DRAM domain).
    pub dram_w: Option<f32>,
    /// The platform power in watts (RAPL PSYS domain), when the platform reports it.
    pub psys_w: Option<f32>,
}

/// The package temperature in degrees Celsius: TjMax minus the digital readout. Source: Intel SDM vol. 4, the two
/// package thermal registers `IA32_TEMPERATURE_TARGET` (0x1A2) and `IA32_PACKAGE_THERM_STATUS` (0x1B1). Both are read
/// through `ioctl_read_msr`. A failed read is an error. A status without its valid bit is `Ok(None)`.
pub fn package_celsius<M: ModuleCalls>(module: &mut M) -> Result<Option<f32>, PawnError> {
    let target = read_msr(module, MSR_TEMPERATURE_TARGET)?;
    let status = read_msr(module, MSR_PACKAGE_THERM_STATUS)?;
    Ok(package_temperature(target, status))
}

/// The package temperature from the two register values. The status must have its valid bit (31) set, and only
/// readings from 0 to 125 degrees are accepted.
fn package_temperature(target: u64, status: u64) -> Option<f32> {
    if ((status >> 31) & 1) == 0 {
        return None;
    }
    let tj_max = ((target >> 16) & 0xFF) as i32;
    let readout = ((status >> 16) & 0x7F) as i32;
    let celsius = tj_max - readout;
    if (0..=125).contains(&celsius) {
        Some(celsius as f32)
    } else {
        None
    }
}

/// Reads the four RAPL energy counters of an Intel processor and turns their changes into watts.
#[derive(Default)]
pub struct IntelRapl {
    /// Joules per count, once the unit register has been read.
    joules_per_count: Option<f64>,
    /// The time of the last read, in milliseconds.
    last_ms: Option<u64>,
    package: Counter,
    cores: Counter,
    dram: Counter,
    platform: Counter,
}

impl IntelRapl {
    /// Reads the four counters at `now_ms` and returns the watts of each domain since the last read. Nothing is
    /// reported on the first read. A counter with no earlier non-zero value, a failed optional read or a zero reading
    /// gives None, so a counter that the platform does not implement reads as None. A failed read of the unit register
    /// or of the package counter is an error. A gap too long to trust gives no watts for any domain.
    pub fn read<M: ModuleCalls>(
        &mut self,
        module: &mut M,
        now_ms: u64,
    ) -> Result<IntelPower, PawnError> {
        let joules = match self.joules_per_count {
            Some(joules) => joules,
            None => {
                let joules = joules_per_count(read_msr(module, MSR_RAPL_POWER_UNIT)?);
                self.joules_per_count = Some(joules);
                joules
            }
        };
        // The package counter is required, so its failed read is an error. The other three domains are optional, since
        // PSYS and DRAM are missing on many processors, and a failed read of one of them is only None.
        let raw_package = (read_msr(module, MSR_PKG_ENERGY_STATUS)? & 0xFFFF_FFFF) as u32;
        let package = self.package.step(Some(raw_package));
        let raw_cores = read_counter(module, MSR_PP0_ENERGY_STATUS);
        let cores = self.cores.step(raw_cores);
        let raw_dram = read_counter(module, MSR_DRAM_ENERGY_STATUS);
        let dram = self.dram.step(raw_dram);
        let raw_platform = read_counter(module, MSR_PLATFORM_ENERGY_STATUS);
        let platform = self.platform.step(raw_platform);
        let seconds = self
            .last_ms
            .replace(now_ms)
            .and_then(|before| now_ms.checked_sub(before))
            .filter(|&ms| ms > 0)
            .map(|ms| ms as f64 / 1000.0)
            // A gap longer than one wrap at the highest trusted power could hide a wrap, so no watts are given for it.
            .filter(|&seconds| seconds <= max_gap_seconds(joules));
        Ok(IntelPower {
            package_w: watts(package, joules, seconds),
            cores_w: watts(cores, joules, seconds),
            dram_w: watts(dram, joules, seconds),
            psys_w: watts(platform, joules, seconds),
        })
    }
}

/// The state of one energy counter between two reads.
#[derive(Default)]
struct Counter {
    /// The last non-zero count, or None when the last read failed or gave zero.
    last: Option<u32>,
}

impl Counter {
    /// The change of the 32-bit count since the last read. A failed read and a zero reading give None and drop the
    /// baseline, so the first non-zero count after either one is only a baseline. A counter that reads zero twice in a
    /// row therefore gives None on each read.
    fn step(&mut self, raw: Option<u32>) -> Option<u32> {
        let Some(now) = raw.filter(|&count| count != 0) else {
            self.last = None;
            return None;
        };
        self.last
            .replace(now)
            .map(|before| now.wrapping_sub(before))
    }
}

/// One energy counter through `ioctl_read_msr`, as its low 32 bits. None when the read fails.
fn read_counter<M: ModuleCalls>(module: &mut M, msr: u64) -> Option<u32> {
    read_msr(module, msr)
        .ok()
        .map(|value| (value & 0xFFFF_FFFF) as u32)
}

/// One model-specific register through `ioctl_read_msr`. A failed call, or a reply without a value, is an error.
fn read_msr<M: ModuleCalls>(module: &mut M, msr: u64) -> Result<u64, PawnError> {
    let values = module.call("ioctl_read_msr", &[msr], 1)?;
    values.first().copied().ok_or(PawnError::BadOutput)
}

/// Joules per energy count from the RAPL unit register. The energy status units are in bits 12:8, and one count is
/// 0.5 to the power of the units in joules (Intel SDM vol. 3B, RAPL).
fn joules_per_count(unit: u64) -> f64 {
    let esu = ((unit >> 8) & 0x1F) as i32;
    0.5_f64.powi(esu)
}

/// The longest gap, in seconds, between two reads that still gives watts: one wrap of a 32-bit counter at
/// `MAX_TRUSTED_WATTS`.
fn max_gap_seconds(joules_per_count: f64) -> f64 {
    4_294_967_296.0 * joules_per_count / MAX_TRUSTED_WATTS
}

/// Watts of one domain: the count change times the joules per count, over the seconds since the last read.
fn watts(delta: Option<u32>, joules_per_count: f64, seconds: Option<f64>) -> Option<f32> {
    let (delta, seconds) = (delta?, seconds?);
    Some((f64::from(delta) * joules_per_count / seconds) as f32)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::HashMap;

    /// A module with scripted answers, keyed by the function name and the exact arguments. A call without an answer
    /// fails. Every call is logged, so that the tests can check which functions the chip code used.
    #[derive(Default)]
    struct ScriptedModule {
        answers: HashMap<(String, Vec<u64>), Result<u64, PawnError>>,
        calls: Vec<(String, Vec<u64>)>,
    }

    impl ScriptedModule {
        /// Scripts the value of one model-specific register.
        fn msr(&mut self, msr: u64, value: u64) {
            self.answers
                .insert(("ioctl_read_msr".to_string(), vec![msr]), Ok(value));
        }

        /// Scripts a failure for one call.
        fn fail(&mut self, name: &str, args: &[u64]) {
            self.answers
                .insert((name.to_string(), args.to_vec()), Err(PawnError::Failed(5)));
        }
    }

    impl ModuleCalls for ScriptedModule {
        fn call(
            &mut self,
            name: &str,
            args: &[u64],
            out_len: usize,
        ) -> Result<Vec<u64>, PawnError> {
            self.calls.push((name.to_string(), args.to_vec()));
            match self.answers.get(&(name.to_string(), args.to_vec())) {
                // Each scripted call returns one value, at most `out_len` of them.
                Some(Ok(value)) => Ok(vec![*value; out_len.min(1)]),
                Some(Err(error)) => Err(*error),
                None => Err(PawnError::NotFound),
            }
        }
    }

    /// Asserts that `actual` is within 0.001 of `expected`.
    fn assert_close(actual: f32, expected: f32) {
        assert!(
            (actual - expected).abs() < 1e-3,
            "{actual} is not {expected}"
        );
    }

    /// True when every logged call is `ioctl_read_msr`. `ioctl_write_msr` is never allowed.
    fn only_reads(module: &ScriptedModule) -> bool {
        module
            .calls
            .iter()
            .all(|(name, _)| name.as_str() == "ioctl_read_msr")
    }

    /// Scripts the four energy counters: package (0x611), cores (0x639), DRAM (0x619) and platform (0x64D).
    fn set_domains(
        module: &mut ScriptedModule,
        package: u64,
        cores: u64,
        dram: u64,
        platform: u64,
    ) {
        module.msr(MSR_PKG_ENERGY_STATUS, package);
        module.msr(MSR_PP0_ENERGY_STATUS, cores);
        module.msr(MSR_DRAM_ENERGY_STATUS, dram);
        module.msr(MSR_PLATFORM_ENERGY_STATUS, platform);
    }

    /// The RAPL unit register with 16 energy units, so one count is 2^-16 joules.
    const UNIT_ESU_16: u64 = 0x1000;

    #[test]
    fn package_temperature_is_tjmax_minus_the_digital_readout() {
        // TjMax 100 in bits 23:16; a readout of 30 in bits 22:16, and the valid bit 31 set.
        assert_eq!(
            package_temperature(100 << 16, (1 << 31) | (30 << 16)),
            Some(70.0)
        );
    }

    #[test]
    fn package_temperature_needs_the_valid_bit() {
        assert_eq!(package_temperature(100 << 16, 30 << 16), None);
    }

    #[test]
    fn package_temperature_accepts_only_0_to_125_degrees() {
        // A readout of 127 from TjMax 100 is below zero.
        assert_eq!(
            package_temperature(100 << 16, (1 << 31) | (0x7F << 16)),
            None
        );
        // TjMax 255 with no readout is 255 degrees.
        assert_eq!(package_temperature(0xFF << 16, 1 << 31), None);
        assert_eq!(package_temperature(125 << 16, 1 << 31), Some(125.0));
        assert_eq!(package_temperature(126 << 16, 1 << 31), None);
    }

    #[test]
    fn the_readout_is_seven_bits_in_bits_22_to_16() {
        // Bit 23 is outside the readout field, so the readout is 0 and the package is at TjMax.
        assert_eq!(
            package_temperature(100 << 16, (1 << 31) | (1 << 23)),
            Some(100.0)
        );
    }

    #[test]
    fn package_celsius_reads_the_two_registers_with_read_calls_only() {
        let mut module = ScriptedModule::default();
        module.msr(MSR_TEMPERATURE_TARGET, 100 << 16);
        module.msr(MSR_PACKAGE_THERM_STATUS, (1 << 31) | (30 << 16));
        let celsius = package_celsius(&mut module).expect("the reads run");
        assert_close(celsius.expect("a package reading"), 70.0);
        assert_eq!(module.calls.len(), 2);
        assert!(only_reads(&module));
    }

    #[test]
    fn a_failed_msr_read_is_an_error_of_the_package_temperature() {
        let mut module = ScriptedModule::default();
        module.msr(MSR_TEMPERATURE_TARGET, 100 << 16);
        module.fail("ioctl_read_msr", &[MSR_PACKAGE_THERM_STATUS]);
        assert_eq!(package_celsius(&mut module), Err(PawnError::Failed(5)));
    }

    #[test]
    fn rapl_unit_is_the_energy_status_units_in_bits_12_to_8() {
        assert!((joules_per_count(0x1000) - 1.0 / 65536.0).abs() < 1e-15);
        assert!((joules_per_count(0x0A00) - 1.0 / 1024.0).abs() < 1e-15);
    }

    #[test]
    fn rapl_gives_watts_per_domain_from_the_energy_change() {
        let mut module = ScriptedModule::default();
        module.msr(MSR_RAPL_POWER_UNIT, UNIT_ESU_16);
        set_domains(&mut module, 1_000, 1_000, 1_000, 1_000);
        let mut rapl = IntelRapl::default();
        rapl.read(&mut module, 0).expect("the first read runs");
        // One second later the counters have moved by 50, 1, 10 and 2 joules, at 2^-16 joules per count.
        set_domains(&mut module, 3_277_800, 66_536, 656_360, 132_072);
        let power = rapl.read(&mut module, 1_000).expect("the second read runs");
        assert_close(power.package_w.expect("package"), 50.0);
        assert_close(power.cores_w.expect("cores"), 1.0);
        assert_close(power.dram_w.expect("DRAM"), 10.0);
        assert_close(power.psys_w.expect("platform"), 2.0);
        assert!(only_reads(&module));
    }

    #[test]
    fn rapl_first_read_gives_no_power() {
        let mut module = ScriptedModule::default();
        module.msr(MSR_RAPL_POWER_UNIT, UNIT_ESU_16);
        set_domains(&mut module, 1_000, 1_000, 1_000, 1_000);
        let mut rapl = IntelRapl::default();
        assert_eq!(rapl.read(&mut module, 0), Ok(IntelPower::default()));
    }

    #[test]
    fn rapl_counters_wrap_at_32_bits() {
        let mut module = ScriptedModule::default();
        module.msr(MSR_RAPL_POWER_UNIT, UNIT_ESU_16);
        set_domains(&mut module, 0xFFFF_FF00, 1_000, 1_000, 1_000);
        let mut rapl = IntelRapl::default();
        rapl.read(&mut module, 0).expect("the first read runs");
        // The package counter wraps from 0xFFFFFF00 to 0x100: 512 counts, which is 512 / 65536 joules in one second.
        set_domains(&mut module, 0x100, 1_000, 1_000, 1_000);
        let power = rapl.read(&mut module, 1_000).expect("the second read runs");
        assert_close(power.package_w.expect("package"), 512.0 / 65536.0);
        assert_close(power.cores_w.expect("cores"), 0.0);
    }

    #[test]
    fn a_counter_that_reads_zero_gives_none_until_it_counts_again() {
        let mut module = ScriptedModule::default();
        module.msr(MSR_RAPL_POWER_UNIT, UNIT_ESU_16);
        let mut rapl = IntelRapl::default();
        set_domains(&mut module, 1_000, 1_000, 1_000, 0);
        rapl.read(&mut module, 0).expect("the first read runs");
        // The platform counter reads zero twice in a row: None on both reads.
        set_domains(&mut module, 2_000, 2_000, 2_000, 0);
        let first = rapl.read(&mut module, 1_000).expect("the read runs");
        assert_eq!(first.psys_w, None);
        set_domains(&mut module, 3_000, 3_000, 3_000, 0);
        let second = rapl.read(&mut module, 2_000).expect("the read runs");
        assert_eq!(second.psys_w, None);
        // It counts again: the first non-zero count is only a baseline, and the next read gives 1 W.
        set_domains(&mut module, 4_000, 4_000, 4_000, 5_000);
        let baseline = rapl.read(&mut module, 3_000).expect("the read runs");
        assert_eq!(baseline.psys_w, None);
        set_domains(&mut module, 5_000, 5_000, 5_000, 5_000 + 65_536);
        let counted = rapl.read(&mut module, 4_000).expect("the read runs");
        assert_close(counted.psys_w.expect("platform"), 1.0);
    }

    #[test]
    fn a_failed_counter_gives_none_and_the_others_still_report() {
        let mut module = ScriptedModule::default();
        module.msr(MSR_RAPL_POWER_UNIT, UNIT_ESU_16);
        set_domains(&mut module, 1_000, 1_000, 1_000, 1_000);
        let mut rapl = IntelRapl::default();
        rapl.read(&mut module, 0).expect("the first read runs");
        set_domains(&mut module, 66_536, 2_000, 2_000, 1_000);
        module.fail("ioctl_read_msr", &[MSR_PLATFORM_ENERGY_STATUS]);
        let power = rapl.read(&mut module, 1_000).expect("the read runs");
        assert_eq!(power.psys_w, None);
        assert_close(power.package_w.expect("package"), 1.0);
    }

    #[test]
    fn a_failed_package_counter_is_an_error_of_the_rapl_reader() {
        let mut module = ScriptedModule::default();
        module.msr(MSR_RAPL_POWER_UNIT, UNIT_ESU_16);
        set_domains(&mut module, 1_000, 1_000, 1_000, 1_000);
        let mut rapl = IntelRapl::default();
        rapl.read(&mut module, 0).expect("the first read runs");
        module.fail("ioctl_read_msr", &[MSR_PKG_ENERGY_STATUS]);
        assert_eq!(rapl.read(&mut module, 1_000), Err(PawnError::Failed(5)));
    }

    #[test]
    fn a_failed_unit_read_is_an_error_of_the_rapl_reader() {
        let mut module = ScriptedModule::default();
        module.fail("ioctl_read_msr", &[MSR_RAPL_POWER_UNIT]);
        set_domains(&mut module, 1_000, 1_000, 1_000, 1_000);
        let mut rapl = IntelRapl::default();
        assert_eq!(rapl.read(&mut module, 0), Err(PawnError::Failed(5)));
        assert_eq!(rapl.read(&mut module, 1_000), Err(PawnError::Failed(5)));
    }

    #[test]
    fn rapl_without_elapsed_time_gives_no_power() {
        let mut module = ScriptedModule::default();
        module.msr(MSR_RAPL_POWER_UNIT, UNIT_ESU_16);
        set_domains(&mut module, 1_000, 1_000, 1_000, 1_000);
        let mut rapl = IntelRapl::default();
        rapl.read(&mut module, 500).expect("the first read runs");
        set_domains(&mut module, 2_000, 2_000, 2_000, 2_000);
        assert_eq!(rapl.read(&mut module, 500), Ok(IntelPower::default()));
    }

    #[test]
    fn a_gap_longer_than_one_wrap_at_the_highest_trusted_power_gives_no_power() {
        let mut module = ScriptedModule::default();
        module.msr(MSR_RAPL_POWER_UNIT, UNIT_ESU_16);
        set_domains(&mut module, 1_000_000, 1_000, 1_000, 1_000);
        let mut rapl = IntelRapl::default();
        rapl.read(&mut module, 0).expect("the first read runs");
        // One hour later the package counter has moved by 50 joules, but the gap is too long to tell its wraps apart.
        set_domains(&mut module, 1_000_000 + 3_276_800, 1_000, 1_000, 1_000);
        assert_eq!(rapl.read(&mut module, 3_600_000), Ok(IntelPower::default()));
        // The next second is measured again, from the read that followed the gap.
        set_domains(&mut module, 1_000_000 + 6_553_600, 1_000, 1_000, 1_000);
        let power = rapl
            .read(&mut module, 3_601_000)
            .expect("the next read runs");
        assert_close(power.package_w.expect("package"), 50.0);
    }
}
