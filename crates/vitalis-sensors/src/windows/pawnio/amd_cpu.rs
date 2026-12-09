//! AMD processor temperature and package power through the PawnIO module `AMDFamily17` (architecture Decision 8,
//! contracts.md "Register formulas" and "Allowed module functions").
//!
//! The chip code calls only `ioctl_read_smn`, for the SMN registers that hold the temperatures, and
//! `ioctl_read_msr`, for the RAPL registers. The caller takes the `Global\Access_PCI` mutex (see `hwmutex`) around
//! each [`AmdCpuReader::read`] and passes whether it got the mutex. `ioctl_write_msr` is never called. This module
//! opens nothing: the caller passes a [`ModuleCalls`], and the tests pass a fake.

// hw_sensors.rs (Tier B) uses this module.
#![allow(dead_code)]

use super::executor::{ModuleCalls, PawnError};

/// The SMN address of the Tctl register (contracts.md, sensor id `amd:tctl`; Linux k10temp, the current temperature).
const SMN_TCTL: u32 = 0x0005_9800;
/// The CCD register base at offset 0x154 from `SMN_TCTL` (Linux k10temp model table).
const CCD_BASE_154: u32 = SMN_TCTL + 0x154;
/// The CCD register base at offset 0x1F0 from `SMN_TCTL` (Linux k10temp model table).
const CCD_BASE_1F0: u32 = SMN_TCTL + 0x1F0;
/// The CCD register base at offset 0x308 from `SMN_TCTL` (Linux k10temp model table).
const CCD_BASE_308: u32 = SMN_TCTL + 0x308;
/// The distance between two CCD registers, in bytes (contracts.md, sensor id `amd:ccd<i>`).
const CCD_STRIDE: u32 = 4;
/// The highest Tctl that is accepted, in degrees Celsius.
const TCTL_MAX_C: f32 = 125.0;
/// The ticks for which the last reading is kept when the Access_PCI mutex is not taken (architecture Decision 7).
const MAX_STALE_TICKS: u32 = 3;
/// The RAPL power unit MSR (AMD PPR, MSR 0xC0010299).
const MSR_RAPL_UNIT: u64 = 0xC001_0299;
/// The package energy counter MSR (AMD PPR, MSR 0xC001029B).
const MSR_PKG_ENERGY: u64 = 0xC001_029B;
/// The highest package power, in watts, at which the energy counter is trusted. A gap between two samples that is longer
/// than one wrap of the 32-bit counter at this power could hide a wrap, so no power is given for it.
const MAX_TRUSTED_WATTS: f64 = 1000.0;

/// The CPU vendor, family and model, from CPUID.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct CpuIdent {
    /// True when leaf 0 reads `AuthenticAMD`.
    pub vendor_amd: bool,
    /// The display family: the base family, plus the extended family when the base family is 0xF.
    pub family: u32,
    /// The display model: the extended model above the base model for base families 6 and 0xF, else the base model.
    pub model: u32,
}

/// The identity from the vendor string of leaf 0 and from EAX of leaf 1. Intel SDM vol. 2 (CPUID leaf 1 EAX: stepping
/// 3:0, model 7:4, family 11:8, extended model 19:16, extended family 27:20) and AMD APM vol. 3 give the same layout.
fn decode_ident(vendor: [u8; 12], eax: u32) -> CpuIdent {
    let base_model = (eax >> 4) & 0xF;
    let base_family = (eax >> 8) & 0xF;
    let ext_model = (eax >> 16) & 0xF;
    let ext_family = (eax >> 20) & 0xFF;
    let family = if base_family == 0xF {
        base_family + ext_family
    } else {
        base_family
    };
    let model = if base_family == 0x6 || base_family == 0xF {
        (ext_model << 4) | base_model
    } else {
        base_model
    };
    CpuIdent {
        vendor_amd: vendor == *b"AuthenticAMD",
        family,
        model,
    }
}

/// The CPU identity of this machine. Only this function runs CPUID, and only on x86_64. Elsewhere it returns a zero
/// identity, which no layout table matches.
#[cfg(target_arch = "x86_64")]
#[allow(unused_unsafe)] // The intrinsic is `unsafe` on older toolchains and safe on newer ones.
pub fn cpu_ident() -> CpuIdent {
    // SAFETY: CPUID exists on every x86_64 processor and reads no memory.
    let leaf0 = unsafe { core::arch::x86_64::__cpuid(0) };
    // SAFETY: as above.
    let leaf1 = unsafe { core::arch::x86_64::__cpuid(1) };
    // Leaf 0 returns the vendor string in EBX, EDX and ECX, in that order.
    let mut vendor = [0u8; 12];
    vendor[..4].copy_from_slice(&leaf0.ebx.to_le_bytes());
    vendor[4..8].copy_from_slice(&leaf0.edx.to_le_bytes());
    vendor[8..].copy_from_slice(&leaf0.ecx.to_le_bytes());
    decode_ident(vendor, leaf1.eax)
}

/// The zero identity on targets other than x86_64.
#[cfg(not(target_arch = "x86_64"))]
pub fn cpu_ident() -> CpuIdent {
    CpuIdent {
        vendor_amd: false,
        family: 0,
        model: 0,
    }
}

/// Converts the raw Tctl register to degrees Celsius. Source: Linux k10temp, the current temperature register. The
/// reading is in 0.125 degree steps from bit 21 up. When bit 19 (range select) is set, or bits 17:16 are both set
/// (Tj select), the reading is 49 degrees below the scale. `family_offset_c` is then subtracted.
pub fn tctl_from_raw(raw: u32, family_offset_c: f32) -> f32 {
    let mut celsius = (raw >> 21) as f32 * 0.125;
    if (raw & 0x8_0000) != 0 || (raw & 0x3_0000) == 0x3_0000 {
        celsius -= 49.0;
    }
    celsius - family_offset_c
}

/// The Tctl offset of the family, in degrees Celsius, that is subtracted from the Tctl reading, or None when it is
/// unknown.
///
/// For family 17h, k10temp subtracts 20 (1600X, 1700X, 1800X), 10 (2700X) or 27 (Threadripper 19xx and 29xx) degrees.
/// Those offsets depend on the marketing name, which CPUID does not report, so the offset of family 17h is unknown
/// here and Tctl is not reported for it, rather than a number that can be 10 to 27 degrees high. Families 19h and 1Ah
/// have no offset in k10temp, so their offset is 0.
fn family_tctl_offset(family: u32, _model: u32) -> Option<f32> {
    match family {
        0x19 | 0x1A => Some(0.0),
        _ => None,
    }
}

/// The first CCD register and the number of CCD registers for a family and model. Source: the Linux k10temp model
/// table. Family 1Ah models 40h to 4Fh use 8 CCDs from the 0x308 base, and models up to 2Fh use 16 CCDs from the 0x1F0
/// base. Other models return None, which gives Tctl only.
fn ccd_layout(family: u32, model: u32) -> Option<(u32, usize)> {
    match (family, model) {
        (0x1A, 0x40..=0x4F) => Some((CCD_BASE_308, 8)),
        (0x1A, 0x00..=0x2F) => Some((CCD_BASE_1F0, 16)),
        (0x19, 0x00..=0x0F | 0x30..=0x3F) => Some((CCD_BASE_154, 8)),
        (0x19, 0x10..=0x1F | 0x60..=0x7F) => Some((CCD_BASE_308, 8)),
        (0x17, 0x30..=0x3F | 0x70..=0x7F) => Some((CCD_BASE_154, 8)),
        (0x17, 0x60..=0x6F | 0x44) => Some((CCD_BASE_308, 8)),
        _ => None,
    }
}

/// Converts one CCD register to degrees Celsius, or returns None when its valid bit (bit 11) is clear. Source: Linux
/// k10temp, the CCD temperature registers: bits 10:0 are in 0.125 degree steps from -49 degrees.
pub fn ccd_celsius(raw: u32) -> Option<f32> {
    if (raw & 0x800) == 0 {
        return None;
    }
    Some((raw & 0x7FF) as f32 * 0.125 - 49.0)
}

/// One AMD reading: Tctl and the CCD temperatures.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct AmdCpuReading {
    /// Tctl in degrees Celsius, when the register read, the family offset is known and the value is within 0 to 125.
    pub tctl_c: Option<f32>,
    /// The valid CCD temperatures as (1-based CCD index, degrees Celsius). Invalid and unreadable CCDs are left out.
    pub ccds: Vec<(u32, f32)>,
}

/// Reads the processor temperatures of one AMD family and model, and keeps the last reading for mutex timeouts.
pub struct AmdCpuReader {
    family: u32,
    model: u32,
    /// The reading of the last tick that held the Access_PCI mutex.
    last: AmdCpuReading,
    /// The consecutive ticks without the mutex (saturating).
    stale_ticks: u32,
    /// The CCD slots (0-based, in the layout of the family and model) that had a valid reading on the first locked read.
    /// None until that read. Later reads visit only these slots. A new reader scans the layout again.
    valid_slots: Option<Vec<u32>>,
}

impl AmdCpuReader {
    /// A reader for the processor with this family and model (display values, see [`CpuIdent`]).
    pub fn new(family: u32, model: u32) -> Self {
        Self {
            family,
            model,
            last: AmdCpuReading::default(),
            stale_ticks: 0,
            valid_slots: None,
        }
    }

    /// Reads Tctl and the CCDs for one tick. `pci_guard_ok` says whether the caller took `Global\Access_PCI` within
    /// 10 ms. Without the mutex nothing is read: the last reading is returned for up to three ticks in a row, then an
    /// empty reading (architecture Decision 7). A tick that holds the mutex starts the count again. A failed Tctl read
    /// is returned as an error, and the caller fails the source (contracts.md "State Transitions").
    pub fn read<M: ModuleCalls>(
        &mut self,
        module: &mut M,
        pci_guard_ok: bool,
    ) -> Result<AmdCpuReading, PawnError> {
        if !pci_guard_ok {
            self.stale_ticks = self.stale_ticks.saturating_add(1);
            return Ok(if self.stale_ticks <= MAX_STALE_TICKS {
                self.last.clone()
            } else {
                AmdCpuReading::default()
            });
        }
        self.stale_ticks = 0;
        match self.read_locked(module) {
            Ok(reading) => {
                self.last = reading.clone();
                Ok(reading)
            }
            Err(error) => {
                // A failed read gives no value, and the next reading starts from nothing.
                self.last = AmdCpuReading::default();
                Err(error)
            }
        }
    }

    /// One reading with the mutex held: Tctl, then the CCDs, one register at a time. The first locked read visits each
    /// CCD slot of the layout and keeps the valid ones. Later reads visit only those slots.
    fn read_locked<M: ModuleCalls>(&mut self, module: &mut M) -> Result<AmdCpuReading, PawnError> {
        let raw = read_smn(module, SMN_TCTL)?;
        let tctl_c = family_tctl_offset(self.family, self.model)
            .map(|offset| tctl_from_raw(raw, offset))
            .filter(|celsius| (0.0..=TCTL_MAX_C).contains(celsius));
        let mut ccds = Vec::new();
        if let Some((first, count)) = ccd_layout(self.family, self.model) {
            let scanned: Vec<u32> = match &self.valid_slots {
                Some(known) => known.clone(),
                None => (0..count as u32).collect(),
            };
            let mut valid = Vec::new();
            for slot in scanned {
                let address = first + CCD_STRIDE * slot;
                // A failed call or an invalid register leaves this CCD out of the reading.
                if let Some(celsius) = read_smn(module, address).ok().and_then(ccd_celsius) {
                    valid.push(slot);
                    ccds.push((slot + 1, celsius));
                }
            }
            if self.valid_slots.is_none() {
                self.valid_slots = Some(valid);
            }
        }
        Ok(AmdCpuReading { tctl_c, ccds })
    }
}

/// One SMN register through `ioctl_read_smn`. A failed call, or a reply without a 32-bit value, is an error.
fn read_smn<M: ModuleCalls>(module: &mut M, address: u32) -> Result<u32, PawnError> {
    let values = module.call("ioctl_read_smn", &[u64::from(address)], 1)?;
    values
        .first()
        .and_then(|&value| u32::try_from(value).ok())
        .ok_or(PawnError::BadOutput)
}

/// One model-specific register through `ioctl_read_msr`. A failed call, or a reply without a value, is an error.
fn read_msr<M: ModuleCalls>(module: &mut M, msr: u64) -> Result<u64, PawnError> {
    let values = module.call("ioctl_read_msr", &[msr], 1)?;
    values.first().copied().ok_or(PawnError::BadOutput)
}

/// Joules per energy count from the RAPL power unit register. The energy status units (ESU) are in bits 12:8, and one
/// count is 0.5 to the power of ESU joules (AMD PPR, RAPL power unit MSR 0xC0010299).
fn joules_per_count(unit: u64) -> f64 {
    let esu = ((unit >> 8) & 0x1F) as i32;
    0.5_f64.powi(esu)
}

/// The longest gap, in seconds, between two package samples that still gives a power: one wrap of the 32-bit counter
/// at `MAX_TRUSTED_WATTS`.
fn max_gap_seconds(joules_per_count: f64) -> f64 {
    4_294_967_296.0 * joules_per_count / MAX_TRUSTED_WATTS
}

/// The package power of one AMD processor, in watts. `cores_w` is always None: MSR 0xC001029A is per core, and
/// summing the cores needs thread affinity, which the single core thread does not use (architecture Decision 8).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct RaplWatts {
    pub package_w: Option<f32>,
    pub cores_w: Option<f32>,
}

/// Reads the package energy counter of an AMD processor and turns its change into watts.
#[derive(Default)]
pub struct RaplReader {
    /// Joules per count, once the unit register has been read.
    joules_per_count: Option<f64>,
    /// The last package count and the time it was read, in milliseconds.
    last: Option<(u32, u64)>,
}

impl RaplReader {
    /// Reads the package counter at `now_ms`. The first sample, a sample with no time since the last one, and a gap too
    /// long to trust give `Ok(None)`. A failed unit or counter read is an error. The counter is 32 bits wide and wraps
    /// at 2^32 (AMD PPR, MSR 0xC001029B).
    pub fn read<M: ModuleCalls>(
        &mut self,
        module: &mut M,
        now_ms: u64,
    ) -> Result<Option<RaplWatts>, PawnError> {
        let joules = match self.joules_per_count {
            Some(joules) => joules,
            None => {
                let joules = joules_per_count(read_msr(module, MSR_RAPL_UNIT)?);
                self.joules_per_count = Some(joules);
                joules
            }
        };
        let count = (read_msr(module, MSR_PKG_ENERGY)? & 0xFFFF_FFFF) as u32;
        let Some((last_count, last_ms)) = self.last.replace((count, now_ms)) else {
            return Ok(None);
        };
        let Some(elapsed_ms) = now_ms.checked_sub(last_ms).filter(|&ms| ms > 0) else {
            return Ok(None);
        };
        let seconds = elapsed_ms as f64 / 1000.0;
        if seconds > max_gap_seconds(joules) {
            return Ok(None);
        }
        let delta = count.wrapping_sub(last_count);
        let watts = f64::from(delta) * joules / seconds;
        Ok(Some(RaplWatts {
            package_w: Some(watts as f32),
            cores_w: None,
        }))
    }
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
        /// Scripts one answer, a single value.
        fn set(&mut self, name: &str, args: &[u64], value: u64) {
            self.answers
                .insert((name.to_string(), args.to_vec()), Ok(value));
        }

        /// Scripts a failure for one call.
        fn fail(&mut self, name: &str, args: &[u64]) {
            self.answers
                .insert((name.to_string(), args.to_vec()), Err(PawnError::Failed(5)));
        }

        /// Scripts the value of one SMN register.
        fn smn(&mut self, address: u32, value: u32) {
            self.set("ioctl_read_smn", &[u64::from(address)], u64::from(value));
        }

        /// Scripts the value of one model-specific register.
        fn msr(&mut self, msr: u64, value: u64) {
            self.set("ioctl_read_msr", &[msr], value);
        }

        /// The number of SMN reads made so far.
        fn smn_reads(&self) -> usize {
            self.calls
                .iter()
                .filter(|(name, _)| name.as_str() == "ioctl_read_smn")
                .count()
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

    /// True when every logged call is one of the two read functions. `ioctl_write_msr` is never allowed.
    fn only_reads(module: &ScriptedModule) -> bool {
        module.calls.iter().all(|(name, _)| {
            let name = name.as_str();
            name == "ioctl_read_smn" || name == "ioctl_read_msr"
        })
    }

    #[test]
    fn tctl_plain_register_is_the_value_in_eighths_of_a_degree() {
        assert_close(tctl_from_raw(400 << 21, 0.0), 50.0);
    }

    #[test]
    fn tctl_bit_19_subtracts_49_degrees() {
        // 600 steps is 75 degrees; with range select (bit 19) set it reads 75 - 49 = 26.
        assert_close(tctl_from_raw((600 << 21) | 0x8_0000, 0.0), 26.0);
    }

    #[test]
    fn tctl_tj_select_with_both_bits_subtracts_49_degrees() {
        // 700 steps is 87.5 degrees; bits 17:16 both set read 87.5 - 49 = 38.5.
        assert_close(tctl_from_raw((700 << 21) | 0x3_0000, 0.0), 38.5);
    }

    #[test]
    fn tctl_tj_select_with_one_bit_subtracts_nothing() {
        assert_close(tctl_from_raw((700 << 21) | 0x1_0000, 0.0), 87.5);
    }

    #[test]
    fn tctl_family_offset_is_subtracted_after_the_range_rule() {
        // 26 degrees after the range rule, minus a 20 degree offset, is 6.
        assert_close(tctl_from_raw((600 << 21) | 0x8_0000, 20.0), 6.0);
    }

    #[test]
    fn family_offset_is_unknown_for_17h_and_zero_for_19h_and_1ah() {
        // Family 17h offsets depend on the marketing name, which CPUID does not report.
        assert_eq!(family_tctl_offset(0x17, 0x31), None);
        assert_eq!(family_tctl_offset(0x17, 0x44), None);
        // Families 19h and 1Ah have no offset in k10temp, so the offset is known and is 0.
        assert_eq!(family_tctl_offset(0x19, 0x61), Some(0.0));
        assert_eq!(family_tctl_offset(0x1A, 0x44), Some(0.0));
        // Any other family has no known offset.
        assert_eq!(family_tctl_offset(0x18, 0x00), None);
    }

    #[test]
    fn family_17h_reports_no_tctl_but_still_reads_the_ccds() {
        // The family 17h CCD base of the table is CCD_BASE_154.
        const FIRST_CCD: u32 = 0x0005_9954;
        let mut module = ScriptedModule::default();
        module.smn(SMN_TCTL, 400 << 21);
        // CCD 1 is valid at 11 degrees.
        module.smn(FIRST_CCD, 0x800 | 0x1E0);
        let mut reader = AmdCpuReader::new(0x17, 0x31);
        let reading = reader.read(&mut module, true).expect("a reading");
        assert_eq!(reading.tctl_c, None, "the family 17h offset is unknown");
        assert_eq!(reading.ccds.len(), 1);
        assert_close(reading.ccds[0].1, 11.0);
    }

    #[test]
    fn ccd_needs_the_valid_bit_11() {
        assert_eq!(
            ccd_celsius(0x1E0),
            None,
            "the value bits alone are not valid"
        );
        // 480 steps is 60 degrees, and 60 - 49 is 11.
        assert_close(ccd_celsius(0x800 | 0x1E0).expect("a valid CCD"), 11.0);
        assert_close(ccd_celsius(0x800).expect("a valid zero CCD"), -49.0);
    }

    #[test]
    fn ccd_layout_follows_the_family_and_model_table() {
        assert_eq!(ccd_layout(0x1A, 0x44), Some((0x0005_9B08, 8)));
        assert_eq!(ccd_layout(0x1A, 0x20), Some((0x0005_99F0, 16)));
        assert_eq!(ccd_layout(0x19, 0x08), Some((0x0005_9954, 8)));
        assert_eq!(ccd_layout(0x19, 0x61), Some((0x0005_9B08, 8)));
        assert_eq!(ccd_layout(0x17, 0x31), Some((0x0005_9954, 8)));
        assert_eq!(ccd_layout(0x17, 0x44), Some((0x0005_9B08, 8)));
        assert_eq!(ccd_layout(0x19, 0x21), None);
        assert_eq!(ccd_layout(0x17, 0x20), None);
        assert_eq!(ccd_layout(0x18, 0x00), None);
    }

    #[test]
    fn decode_ident_reads_zen_5_as_family_1a_model_44() {
        // EAX 0x00B40F40: base family F and extended family 0x0B give family 1Ah; extended model 4 above base model 4
        // gives model 44h.
        let ident = decode_ident(*b"AuthenticAMD", 0x00B4_0F40);
        assert_eq!(
            ident,
            CpuIdent {
                vendor_amd: true,
                family: 0x1A,
                model: 0x44,
            }
        );
    }

    #[test]
    fn decode_ident_joins_the_extended_model_for_family_6_and_reads_intel() {
        // EAX 0x000906EA: family 6 with extended model 9 above base model E (model 9Eh).
        let ident = decode_ident(*b"GenuineIntel", 0x0009_06EA);
        assert_eq!(
            ident,
            CpuIdent {
                vendor_amd: false,
                family: 0x6,
                model: 0x9E,
            }
        );
    }

    #[test]
    fn decode_ident_ignores_the_extended_model_for_other_base_families() {
        // EAX 0x00040530: base family 5 with an extended model bit set. The model is the base model, 3.
        let ident = decode_ident(*b"AuthenticAMD", 0x0004_0530);
        assert_eq!(ident.family, 5);
        assert_eq!(ident.model, 3);
    }

    #[test]
    fn tctl_is_read_from_the_smn_register_with_read_calls_only() {
        let mut module = ScriptedModule::default();
        module.smn(SMN_TCTL, 400 << 21);
        let mut reader = AmdCpuReader::new(0x1A, 0x44);
        let reading = reader.read(&mut module, true).expect("a reading");
        assert_close(reading.tctl_c.expect("Tctl"), 50.0);
        assert_eq!(
            module.calls[0],
            ("ioctl_read_smn".to_string(), vec![0x0005_9800])
        );
        assert!(only_reads(&module));
    }

    #[test]
    fn a_failed_smn_call_is_an_error_of_the_tctl_read() {
        let mut module = ScriptedModule::default();
        module.fail("ioctl_read_smn", &[u64::from(SMN_TCTL)]);
        let mut reader = AmdCpuReader::new(0x1A, 0x44);
        assert_eq!(reader.read(&mut module, true), Err(PawnError::Failed(5)));
    }

    #[test]
    fn tctl_outside_0_to_125_gives_none() {
        let mut module = ScriptedModule::default();
        let mut reader = AmdCpuReader::new(0x1A, 0x60);
        // 130 degrees.
        module.smn(SMN_TCTL, 1040 << 21);
        assert_eq!(
            reader.read(&mut module, true).expect("a reading").tctl_c,
            None
        );
        // 12.5 degrees with the range bit set is 12.5 - 49, below zero.
        module.smn(SMN_TCTL, (100 << 21) | 0x8_0000);
        assert_eq!(
            reader.read(&mut module, true).expect("a reading").tctl_c,
            None
        );
    }

    #[test]
    fn an_unknown_model_gives_tctl_only() {
        let mut module = ScriptedModule::default();
        module.smn(SMN_TCTL, 400 << 21);
        let mut reader = AmdCpuReader::new(0x1A, 0x60);
        let reading = reader.read(&mut module, true).expect("a reading");
        assert_close(reading.tctl_c.expect("Tctl"), 50.0);
        assert!(reading.ccds.is_empty());
        assert_eq!(module.calls.len(), 1, "only the Tctl register is read");
    }

    #[test]
    fn ccd_registers_are_read_one_by_one_and_invalid_ones_are_skipped() {
        const FIRST_CCD: u32 = 0x0005_9B08;
        let mut module = ScriptedModule::default();
        module.smn(SMN_TCTL, 400 << 21);
        // CCD 1 is valid at 11 degrees.
        module.smn(FIRST_CCD, 0x800 | 0x1E0);
        // CCD 2 has no scripted answer, so its call fails and it is skipped.
        // CCD 3 has its valid bit clear.
        module.smn(FIRST_CCD + 2 * 4, 0x1E0);
        // CCD 8 is valid at 45 degrees (752 steps is 94 degrees, minus 49).
        module.smn(FIRST_CCD + 7 * 4, 0x800 | 0x2F0);
        let mut reader = AmdCpuReader::new(0x1A, 0x44);
        let reading = reader.read(&mut module, true).expect("a reading");

        assert_eq!(reading.ccds.len(), 2);
        assert_eq!(reading.ccds[0].0, 1);
        assert_close(reading.ccds[0].1, 11.0);
        assert_eq!(reading.ccds[1].0, 8);
        assert_close(reading.ccds[1].1, 45.0);

        // The Tctl register and then the eight CCD registers, one call each, at the layout addresses.
        let addresses: Vec<u64> = module
            .calls
            .iter()
            .filter(|(name, _)| name.as_str() == "ioctl_read_smn")
            .map(|(_, args)| args[0])
            .collect();
        let mut expected = vec![u64::from(SMN_TCTL)];
        expected.extend((0..8u32).map(|slot| u64::from(FIRST_CCD + 4 * slot)));
        assert_eq!(addresses, expected);
        assert!(only_reads(&module), "ioctl_write_msr is never called");
    }

    #[test]
    fn the_second_read_visits_only_the_ccd_slots_that_were_valid() {
        const FIRST_CCD: u32 = 0x0005_9B08;
        let mut module = ScriptedModule::default();
        module.smn(SMN_TCTL, 400 << 21);
        // Slot 0 is valid, slot 1 has no answer, slot 2 has its valid bit clear and slot 7 is valid.
        module.smn(FIRST_CCD, 0x800 | 0x1E0);
        module.smn(FIRST_CCD + 2 * 4, 0x1E0);
        module.smn(FIRST_CCD + 7 * 4, 0x800 | 0x2F0);
        let mut reader = AmdCpuReader::new(0x1A, 0x44);

        reader.read(&mut module, true).expect("the first reading");
        let first_reads = module.smn_reads();
        assert_eq!(first_reads, 9, "Tctl and the eight slots of the layout");

        module.calls.clear();
        let second = reader.read(&mut module, true).expect("the second reading");
        assert_eq!(module.smn_reads(), 3, "Tctl and the two valid slots");
        assert!(module.smn_reads() < first_reads);
        assert_eq!(second.ccds.len(), 2);

        // A new reader has no remembered slots, so it scans the layout again.
        module.calls.clear();
        let mut fresh = AmdCpuReader::new(0x1A, 0x44);
        fresh.read(&mut module, true).expect("a fresh reading");
        assert_eq!(module.smn_reads(), first_reads);
    }

    #[test]
    fn a_mutex_timeout_keeps_the_last_reading_for_three_ticks_then_gives_nothing() {
        let mut module = ScriptedModule::default();
        module.smn(SMN_TCTL, 400 << 21);
        let mut reader = AmdCpuReader::new(0x1A, 0x60);
        let first = reader.read(&mut module, true).expect("a reading");
        assert_close(first.tctl_c.expect("Tctl"), 50.0);

        // The hardware changes to 62.5 degrees, but the ticks without the mutex do not read it.
        module.smn(SMN_TCTL, 500 << 21);
        let calls_before = module.calls.len();
        for _ in 0..3 {
            assert_eq!(
                reader.read(&mut module, false).expect("a stale reading"),
                first
            );
        }
        assert_eq!(
            module.calls.len(),
            calls_before,
            "no call is made without the mutex"
        );

        // The fourth tick without the mutex gives an empty reading.
        assert_eq!(
            reader.read(&mut module, false).expect("an empty reading"),
            AmdCpuReading::default()
        );

        // A tick that gets the mutex reads the new value again.
        let again = reader.read(&mut module, true).expect("a reading");
        assert_close(again.tctl_c.expect("Tctl"), 62.5);
    }

    /// The RAPL unit register with 16 energy units, so one count is 2^-16 joules.
    const UNIT_ESU_16: u64 = 0x1000;

    #[test]
    fn rapl_unit_is_the_energy_status_units_in_bits_12_to_8() {
        assert!((joules_per_count(0x1000) - 1.0 / 65536.0).abs() < 1e-15);
        assert!((joules_per_count(0x0A00) - 1.0 / 1024.0).abs() < 1e-15);
        // Bits 7:0 are not part of the units.
        assert!((joules_per_count(0x0F) - 1.0).abs() < 1e-15);
    }

    #[test]
    fn rapl_first_sample_gives_no_power() {
        let mut module = ScriptedModule::default();
        module.msr(MSR_RAPL_UNIT, UNIT_ESU_16);
        module.msr(MSR_PKG_ENERGY, 1_000_000);
        let mut reader = RaplReader::default();
        assert_eq!(reader.read(&mut module, 0), Ok(None));
    }

    #[test]
    fn rapl_power_is_the_energy_change_over_the_time_change() {
        let mut module = ScriptedModule::default();
        module.msr(MSR_RAPL_UNIT, UNIT_ESU_16);
        module.msr(MSR_PKG_ENERGY, 1_000_000);
        let mut reader = RaplReader::default();
        reader.read(&mut module, 0).expect("the first sample runs");
        // 3_276_800 counts of 2^-16 joules is 50 joules, over one second.
        module.msr(MSR_PKG_ENERGY, 1_000_000 + 3_276_800);
        let power = reader
            .read(&mut module, 1_000)
            .expect("the second sample runs")
            .expect("a second sample");
        assert_close(power.package_w.expect("package power"), 50.0);
        assert_eq!(power.cores_w, None, "cores are not summed on AMD");
        assert!(only_reads(&module));
    }

    #[test]
    fn rapl_counter_wraps_at_32_bits() {
        let mut module = ScriptedModule::default();
        module.msr(MSR_RAPL_UNIT, UNIT_ESU_16);
        module.msr(MSR_PKG_ENERGY, 0xFFFF_FF00);
        let mut reader = RaplReader::default();
        reader.read(&mut module, 0).expect("the first sample runs");
        // The counter wraps from 0xFFFFFF00 to 0x100: 0x200 counts, which is 512 / 65536 joules over one second.
        module.msr(MSR_PKG_ENERGY, 0x100);
        let power = reader
            .read(&mut module, 1_000)
            .expect("the wrapped sample runs")
            .expect("a wrapped sample");
        assert_close(power.package_w.expect("package power"), 512.0 / 65536.0);
    }

    #[test]
    fn rapl_without_elapsed_time_gives_no_power() {
        let mut module = ScriptedModule::default();
        module.msr(MSR_RAPL_UNIT, UNIT_ESU_16);
        module.msr(MSR_PKG_ENERGY, 1_000);
        let mut reader = RaplReader::default();
        reader
            .read(&mut module, 500)
            .expect("the first sample runs");
        module.msr(MSR_PKG_ENERGY, 2_000);
        assert_eq!(reader.read(&mut module, 500), Ok(None));
    }

    #[test]
    fn rapl_gap_longer_than_one_wrap_at_the_highest_trusted_power_gives_no_power() {
        let mut module = ScriptedModule::default();
        module.msr(MSR_RAPL_UNIT, UNIT_ESU_16);
        module.msr(MSR_PKG_ENERGY, 1_000_000);
        let mut reader = RaplReader::default();
        reader.read(&mut module, 0).expect("the first sample runs");
        // One hour later the counter has moved by 50 joules, but the gap is too long to tell its wraps apart.
        module.msr(MSR_PKG_ENERGY, 1_000_000 + 3_276_800);
        assert_eq!(reader.read(&mut module, 3_600_000), Ok(None));
        // The next second is measured again, from the sample that followed the gap.
        module.msr(MSR_PKG_ENERGY, 1_000_000 + 6_553_600);
        let power = reader
            .read(&mut module, 3_601_000)
            .expect("the next sample runs")
            .expect("a sample after the gap");
        assert_close(power.package_w.expect("package power"), 50.0);
    }

    #[test]
    fn a_failed_unit_read_is_an_error_of_the_rapl_reader() {
        let mut module = ScriptedModule::default();
        module.fail("ioctl_read_msr", &[MSR_RAPL_UNIT]);
        module.msr(MSR_PKG_ENERGY, 5);
        let mut reader = RaplReader::default();
        assert_eq!(reader.read(&mut module, 0), Err(PawnError::Failed(5)));
        assert_eq!(reader.read(&mut module, 1_000), Err(PawnError::Failed(5)));
    }
}
