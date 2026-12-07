//! CPU totals, per-core times, efficiency classes and frequency (architecture Decision 13, task T055).
//!
//! The totals come from `GetSystemTimes` and are read on every tick. The detail (per-core times,
//! efficiency classes and frequency) is read only while the CPU panel is open. The frequency PDH
//! query exists only from the first detail sample until the next sample without detail (Decision 11).
//! Nothing here needs administrator rights.
//!
//! Windows runs on little-endian processors only, so the raw records are read little-endian.

use std::mem::{offset_of, size_of};
use std::ptr::{null, null_mut};

use windows_sys::Wdk::System::SystemInformation::{
    NtQuerySystemInformation, SystemProcessorPerformanceInformation,
};
use windows_sys::Win32::Foundation::{
    GetLastError, ERROR_INSUFFICIENT_BUFFER, FILETIME, STATUS_INFO_LENGTH_MISMATCH,
};
use windows_sys::Win32::System::Performance::{
    PdhAddEnglishCounterW, PdhCloseQuery, PdhCollectQueryData, PdhGetFormattedCounterValue,
    PdhOpenQueryW, PDH_CSTATUS_NEW_DATA, PDH_CSTATUS_VALID_DATA, PDH_FMT_COUNTERVALUE,
    PDH_FMT_COUNTERVALUE_0, PDH_FMT_DOUBLE, PDH_HCOUNTER, PDH_HQUERY,
};
use windows_sys::Win32::System::Power::{
    CallNtPowerInformation, ProcessorInformation, PROCESSOR_POWER_INFORMATION,
};
use windows_sys::Win32::System::SystemInformation::{
    CpuSetInformation, GetSystemCpuSetInformation, SYSTEM_CPU_SET_INFORMATION,
    SYSTEM_CPU_SET_INFORMATION_0_0,
};
use windows_sys::Win32::System::Threading::{
    GetActiveProcessorCount, GetSystemTimes, ALL_PROCESSOR_GROUPS,
};

use super::cpu_cores::{read_core_classes, CoreUsage};
use crate::{CoreReadings, CoreTimes, CpuReading, Reason, Sampled};

/// Bytes of one `SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION` record.
const PROCESSOR_RECORD_BYTES: usize = 48;

/// The PDH counter of the frequency ratio, in English; PDH maps it to the local name.
const FREQUENCY_COUNTER: &str = r"\Processor Information(_Total)\% Processor Performance";

/// Attempts at the processor-times buffer when the system reports it too small.
const MAX_BUFFER_ATTEMPTS: usize = 3;

/// Processors active in all groups, as `GetActiveProcessorCount` reports them.
fn active_processors() -> usize {
    // SAFETY: the call takes a group number and no pointers; ALL_PROCESSOR_GROUPS asks for every group.
    unsafe { GetActiveProcessorCount(ALL_PROCESSOR_GROUPS) as usize }
}

/// The Win32 error code of the calling thread's last failed call.
fn last_error() -> u32 {
    // SAFETY: GetLastError reads the calling thread's error value and takes no arguments.
    unsafe { GetLastError() }
}

/// Cumulative times of one logical processor, in 100 ns units. `kernel` includes `idle`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(super) struct ProcessorTimes {
    pub(super) idle: u64,
    pub(super) kernel: u64,
    pub(super) user: u64,
}

/// Reads the eight-byte little-endian integer at `offset` of a record.
fn read_u64(record: &[u8], offset: usize) -> u64 {
    let mut word = [0u8; 8];
    word.copy_from_slice(&record[offset..offset + 8]);
    u64::from_le_bytes(word)
}

/// Parses the `SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION` records of a raw buffer. Idle, kernel and user
/// times are the first three eight-byte fields of each 48-byte record; a partial record is ignored.
fn parse_processor_times(bytes: &[u8]) -> Vec<ProcessorTimes> {
    bytes
        .chunks_exact(PROCESSOR_RECORD_BYTES)
        .map(|record| ProcessorTimes {
            idle: read_u64(record, 0),
            kernel: read_u64(record, 8),
            user: read_u64(record, 16),
        })
        .collect()
}

/// Busy time of one processor: kernel plus user minus idle, since kernel time includes idle time.
fn busy_ticks(times: ProcessorTimes) -> u64 {
    times
        .kernel
        .saturating_add(times.user)
        .saturating_sub(times.idle)
}

/// Efficiency class of each logical processor, indexed by processor, from (index, class) pairs.
/// Processors without an entry get class 0.
fn classes_by_index(sets: &[(u8, u8)], count: usize) -> Vec<u8> {
    let mut classes = vec![0u8; count];
    for &(index, class) in sets {
        if let Some(slot) = classes.get_mut(usize::from(index)) {
            *slot = class;
        }
    }
    classes
}

/// Frequency in MHz from `% Processor Performance` (which can exceed 100 with boost) and the maximum.
fn frequency_mhz(percent: f64, max_mhz: u32) -> f32 {
    (percent / 100.0 * f64::from(max_mhz)) as f32
}

/// The largest `MaxMhz` of the processor power entries, or 0 when there are none.
fn max_mhz_of(entries: &[PROCESSOR_POWER_INFORMATION]) -> u32 {
    entries.iter().map(|entry| entry.MaxMhz).max().unwrap_or(0)
}

/// Cumulative idle, kernel and user times of the whole system, in 100 ns units.
fn system_times() -> Option<(u64, u64, u64)> {
    let mut idle = FILETIME {
        dwLowDateTime: 0,
        dwHighDateTime: 0,
    };
    let mut kernel = idle;
    let mut user = idle;
    // SAFETY: the three out-parameters are valid FILETIME values that the call overwrites.
    let ok = unsafe { GetSystemTimes(&mut idle, &mut kernel, &mut user) };
    (ok != 0).then(|| {
        (
            filetime_ticks(idle),
            filetime_ticks(kernel),
            filetime_ticks(user),
        )
    })
}

/// A FILETIME as one 64-bit count of 100 ns units.
fn filetime_ticks(time: FILETIME) -> u64 {
    (u64::from(time.dwHighDateTime) << 32) | u64::from(time.dwLowDateTime)
}

/// The raw `SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION` records of every processor. The buffer doubles
/// when the system reports it too small.
fn read_processor_records() -> Option<Vec<u8>> {
    let mut capacity = active_processors().max(1) * PROCESSOR_RECORD_BYTES;
    for _ in 0..MAX_BUFFER_ATTEMPTS {
        let mut buffer = vec![0u8; capacity];
        let mut returned = 0u32;
        // SAFETY: the buffer is `capacity` bytes long and the call writes at most that many; the
        // return length is a valid out-pointer.
        let status = unsafe {
            NtQuerySystemInformation(
                SystemProcessorPerformanceInformation,
                buffer.as_mut_ptr().cast(),
                capacity as u32,
                &mut returned,
            )
        };
        if status == STATUS_INFO_LENGTH_MISMATCH {
            capacity *= 2;
            continue;
        }
        if status < 0 {
            return None;
        }
        buffer.truncate((returned as usize).min(capacity));
        return Some(buffer);
    }
    None
}

/// Cumulative times of every logical processor.
fn read_processor_times() -> Option<Vec<ProcessorTimes>> {
    read_processor_records().map(|bytes| parse_processor_times(&bytes))
}

/// The (processor index, efficiency class) pairs of `GetSystemCpuSetInformation`.
fn read_cpu_sets() -> Option<Vec<(u8, u8)>> {
    let mut needed = 0u32;
    // SAFETY: a null buffer with length zero asks only for the size, which the call writes to `needed`.
    let probe = unsafe { GetSystemCpuSetInformation(null_mut(), 0, &mut needed, null_mut(), 0) };
    if probe != 0 || last_error() != ERROR_INSUFFICIENT_BUFFER {
        return None;
    }
    // Eight-byte elements keep the buffer aligned for the records.
    let mut buffer = vec![0u64; (needed as usize).div_ceil(8)];
    let mut written = 0u32;
    // SAFETY: the buffer is `needed` bytes long and 8-byte aligned, and the call writes at most
    // `needed` bytes.
    let ok = unsafe {
        GetSystemCpuSetInformation(
            buffer.as_mut_ptr().cast(),
            needed,
            &mut written,
            null_mut(),
            0,
        )
    };
    if ok == 0 {
        return None;
    }
    let total = (written as usize).min(buffer.len() * 8);
    // SAFETY: every byte of an initialised u64 is a valid u8, and the slice stays inside the buffer.
    let bytes = unsafe { std::slice::from_raw_parts(buffer.as_ptr().cast::<u8>(), total) };
    Some(parse_cpu_sets(bytes))
}

/// Byte offset of the processor index inside a CpuSet record, from the bindings. The CpuSet member is the
/// union at `Anonymous`, and its fields follow the record's `Size` and `Type`.
const CPU_SET_INDEX_AT: usize = offset_of!(SYSTEM_CPU_SET_INFORMATION, Anonymous)
    + offset_of!(SYSTEM_CPU_SET_INFORMATION_0_0, LogicalProcessorIndex);
/// Byte offset of the efficiency class inside a CpuSet record, from the bindings.
const CPU_SET_CLASS_AT: usize = offset_of!(SYSTEM_CPU_SET_INFORMATION, Anonymous)
    + offset_of!(SYSTEM_CPU_SET_INFORMATION_0_0, EfficiencyClass);

/// The little-endian u32 at `at`, or None when it does not fit in `bytes`.
fn u32_at(bytes: &[u8], at: usize) -> Option<u32> {
    let chunk = bytes.get(at..)?.first_chunk::<4>()?;
    Some(u32::from_le_bytes(*chunk))
}

/// Parses the CpuSet records of a `GetSystemCpuSetInformation` reply into (processor index, efficiency
/// class) pairs. Records follow each other by their `Size`. A zero size ends the walk, and a record whose
/// fixed header does not fit in `bytes` is not read.
fn parse_cpu_sets(bytes: &[u8]) -> Vec<(u8, u8)> {
    let header = size_of::<SYSTEM_CPU_SET_INFORMATION>();
    let type_at = offset_of!(SYSTEM_CPU_SET_INFORMATION, Type);
    let mut sets = Vec::new();
    let mut offset = 0usize;
    while offset + header <= bytes.len() {
        let Some(size) = u32_at(bytes, offset) else {
            break;
        };
        if size == 0 {
            break;
        }
        if u32_at(bytes, offset + type_at) == Some(CpuSetInformation as u32) {
            if let (Some(&index), Some(&class)) = (
                bytes.get(offset + CPU_SET_INDEX_AT),
                bytes.get(offset + CPU_SET_CLASS_AT),
            ) {
                sets.push((index, class));
            }
        }
        offset = offset.saturating_add(size as usize);
    }
    sets
}

/// The maximum frequency in MHz from `CallNtPowerInformation(ProcessorInformation)`, or None.
fn read_max_mhz() -> Option<u32> {
    let count = active_processors().max(1);
    let mut entries = vec![PROCESSOR_POWER_INFORMATION::default(); count];
    let length = (count * size_of::<PROCESSOR_POWER_INFORMATION>()) as u32;
    // SAFETY: the output buffer is `length` bytes long; no input buffer is passed.
    let status = unsafe {
        CallNtPowerInformation(
            ProcessorInformation,
            null(),
            0,
            entries.as_mut_ptr().cast(),
            length,
        )
    };
    if status != 0 {
        return None;
    }
    let maximum = max_mhz_of(&entries);
    (maximum > 0).then_some(maximum)
}

/// The open PDH query of the frequency. Dropping it closes the query.
#[derive(Debug)]
struct FrequencyQuery {
    query: PDH_HQUERY,
    counter: PDH_HCOUNTER,
    /// Maximum frequency in MHz, read when the query was opened.
    max_mhz: u32,
}

impl FrequencyQuery {
    /// Opens the query and collects once. PDH needs a second collection before it has a value, so the
    /// first `read` returns nothing only if it comes right after this.
    fn open() -> Option<FrequencyQuery> {
        let max_mhz = read_max_mhz()?;
        let mut query: PDH_HQUERY = null_mut();
        // SAFETY: a null data source selects live data; on success the handle is closed by Drop.
        if unsafe { PdhOpenQueryW(null(), 0, &mut query) } != 0 {
            return None;
        }
        // The value owns the query from here on, so every early return below closes it.
        let mut frequency = FrequencyQuery {
            query,
            counter: null_mut(),
            max_mhz,
        };
        let path: Vec<u16> = FREQUENCY_COUNTER
            .encode_utf16()
            .chain(std::iter::once(0))
            .collect();
        // SAFETY: the query is open and the path is a zero-terminated wide string.
        let status = unsafe {
            PdhAddEnglishCounterW(frequency.query, path.as_ptr(), 0, &mut frequency.counter)
        };
        if status != 0 || !frequency.collect() {
            return None;
        }
        Some(frequency)
    }

    /// Collects the query data again. Returns false when PDH refuses the collection.
    fn collect(&self) -> bool {
        // SAFETY: the query handle stays open until Drop.
        unsafe { PdhCollectQueryData(self.query) == 0 }
    }

    /// Collects and returns the frequency in MHz with the maximum, or None while PDH has no valid value.
    fn read(&self) -> Option<(f32, f32)> {
        if !self.collect() {
            return None;
        }
        let percent = self.percent()?;
        Some((frequency_mhz(percent, self.max_mhz), self.max_mhz as f32))
    }

    /// The formatted `% Processor Performance` value of `_Total`, when PDH reports valid data.
    fn percent(&self) -> Option<f64> {
        let mut kind = 0u32;
        let mut value = PDH_FMT_COUNTERVALUE {
            CStatus: 0,
            Anonymous: PDH_FMT_COUNTERVALUE_0 { doubleValue: 0.0 },
        };
        // SAFETY: the counter belongs to the open query, and the output pointers are valid for the call.
        let status = unsafe {
            PdhGetFormattedCounterValue(self.counter, PDH_FMT_DOUBLE, &mut kind, &mut value)
        };
        if status != 0 || !matches!(value.CStatus, PDH_CSTATUS_VALID_DATA | PDH_CSTATUS_NEW_DATA) {
            return None;
        }
        // SAFETY: the format is PDH_FMT_DOUBLE, so PDH wrote the doubleValue member.
        Some(unsafe { value.Anonymous.doubleValue })
    }
}

impl Drop for FrequencyQuery {
    fn drop(&mut self) {
        if !self.query.is_null() {
            // SAFETY: the handle came from PdhOpenQueryW and is closed only here.
            unsafe { PdhCloseQuery(self.query) };
        }
    }
}

/// State of the frequency query. The query is open only while the CPU panel is open.
#[derive(Debug, Default)]
enum Frequency {
    /// No query is open: no detail sample has run since the last sample without detail.
    #[default]
    Closed,
    /// The query could not be opened. It is tried again when the panel next opens.
    Unavailable,
    /// The query is open.
    Open(FrequencyQuery),
}

/// Reads CPU counters. Keeps the frequency query, the efficiency classes and the per-processor usage
/// between calls.
#[derive(Debug, Default)]
pub struct CpuSampler {
    /// Efficiency class per logical processor. Read by the first detail sample and again when the
    /// processor count changes. `None` after a failed read, which is then retried on the next sample.
    efficiency: Option<Vec<u8>>,
    frequency: Frequency,
    /// Usage of each logical processor for `CPU_CORES`. Its previous reading is kept only while that
    /// source is requested.
    cores: CoreUsage,
}

impl CpuSampler {
    /// Creates a sampler. Nothing is opened until the first call.
    pub fn new() -> Self {
        Self::default()
    }

    /// Reports whether the CPU totals can be read.
    pub fn probe(&mut self) -> Sampled<()> {
        system_times().map(|_| ()).ok_or(Reason::NoSensor)
    }

    /// Reads the CPU totals and, when `detail` is true, the per-core times, efficiency classes and
    /// frequency. A sample with `detail` false closes the frequency query. If the per-core read fails,
    /// `cores` is empty and the totals are still returned. If the frequency is not available, both
    /// frequency fields are `None`, as the first detail sample always has them.
    pub fn sample(&mut self, detail: bool) -> Sampled<CpuReading> {
        self.read(detail, false).0
    }

    /// Reads the CPU totals, then the per-core detail when `detail` is true and the usage of every logical
    /// processor when `usage` is true. Both use one read of the processor times, so a tick makes one
    /// `NtQuerySystemInformation` call however many of them are asked for. The second value is `Some`
    /// exactly when `usage` is true.
    pub fn read(
        &mut self,
        detail: bool,
        usage: bool,
    ) -> (Sampled<CpuReading>, Option<Sampled<CoreReadings>>) {
        let records = if detail || usage {
            read_processor_times()
        } else {
            None
        };
        let (cores, current, maximum) = if detail {
            self.read_detail(records.as_deref())
        } else {
            self.frequency = Frequency::Closed;
            (Vec::new(), None, None)
        };
        let usage_reading = if usage {
            Some(self.cores.observe(records, read_core_classes))
        } else {
            self.cores.release();
            None
        };
        let totals =
            system_times()
                .ok_or(Reason::NoSensor)
                .map(|(idle_ticks, kernel_ticks, user_ticks)| CpuReading {
                    idle_ticks,
                    kernel_ticks,
                    user_ticks,
                    cores,
                    frequency_mhz: current,
                    max_frequency_mhz: maximum,
                });
        (totals, usage_reading)
    }

    /// Drops the previous per-processor usage, so that the next `CPU_CORES` reading is a gap.
    pub fn release_cores(&mut self) {
        self.cores.release();
    }

    /// Per-core times, efficiency classes and frequency for the open panel.
    fn read_detail(
        &mut self,
        records: Option<&[ProcessorTimes]>,
    ) -> (Vec<CoreTimes>, Option<f32>, Option<f32>) {
        let cores = self.read_cores(records);
        let (current, maximum) = self.read_frequency();
        (cores, current, maximum)
    }

    /// Per-core times with their efficiency classes. A failed read gives an empty list.
    fn read_cores(&mut self, records: Option<&[ProcessorTimes]>) -> Vec<CoreTimes> {
        let Some(records) = records else {
            return Vec::new();
        };
        let count = records.len();
        let cached = self
            .efficiency
            .as_ref()
            .is_some_and(|classes| classes.len() == count);
        if !cached {
            self.efficiency = read_cpu_sets().map(|sets| classes_by_index(&sets, count));
        }
        let class_of = |index: usize| {
            self.efficiency
                .as_ref()
                .and_then(|classes| classes.get(index).copied())
                .unwrap_or(0)
        };
        records
            .iter()
            .enumerate()
            .map(|(index, times)| CoreTimes {
                idle_ticks: times.idle,
                busy_ticks: busy_ticks(*times),
                efficiency_class: class_of(index),
            })
            .collect()
    }

    /// Current and maximum frequency in MHz. The call that finds the query closed opens it and returns
    /// nothing, because PDH needs a second collection before it has a value.
    fn read_frequency(&mut self) -> (Option<f32>, Option<f32>) {
        if let Frequency::Open(query) = &self.frequency {
            return query.read().map_or((None, None), |(current, maximum)| {
                (Some(current), Some(maximum))
            });
        }
        if matches!(self.frequency, Frequency::Closed) {
            self.frequency = FrequencyQuery::open().map_or(Frequency::Unavailable, Frequency::Open);
        }
        (None, None)
    }
}

#[cfg(test)]
mod tests {
    use std::time::Duration;

    use super::*;

    /// Appends one `SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION` record: idle, kernel and user times, then
    /// the DPC and interrupt times (zero here), the interrupt count and padding to 48 bytes.
    fn push_record(bytes: &mut Vec<u8>, idle: u64, kernel: u64, user: u64) {
        for value in [idle, kernel, user, 0, 0] {
            bytes.extend_from_slice(&value.to_le_bytes());
        }
        bytes.extend_from_slice(&0u32.to_le_bytes());
        bytes.extend_from_slice(&[0u8; 4]);
    }

    fn power_entry(max_mhz: u32) -> PROCESSOR_POWER_INFORMATION {
        PROCESSOR_POWER_INFORMATION {
            Number: 0,
            MaxMhz: max_mhz,
            CurrentMhz: 0,
            MhzLimit: 0,
            MaxIdleState: 0,
            CurrentIdleState: 0,
        }
    }

    #[test]
    fn processor_records_are_parsed_from_the_raw_buffer() {
        let mut bytes = Vec::new();
        push_record(&mut bytes, 100, 300, 50);
        push_record(&mut bytes, 7, 9, 11);
        assert_eq!(
            parse_processor_times(&bytes),
            vec![
                ProcessorTimes {
                    idle: 100,
                    kernel: 300,
                    user: 50
                },
                ProcessorTimes {
                    idle: 7,
                    kernel: 9,
                    user: 11
                },
            ]
        );
    }

    #[test]
    fn a_partial_trailing_record_is_ignored() {
        let mut bytes = Vec::new();
        push_record(&mut bytes, 1, 2, 3);
        bytes.extend_from_slice(&[0xFF; 10]);
        assert_eq!(parse_processor_times(&bytes).len(), 1);
    }

    #[test]
    fn busy_ticks_are_kernel_plus_user_minus_idle() {
        let times = ProcessorTimes {
            idle: 100,
            kernel: 300,
            user: 50,
        };
        assert_eq!(busy_ticks(times), 250);
    }

    #[test]
    fn busy_ticks_do_not_underflow() {
        let times = ProcessorTimes {
            idle: 500,
            kernel: 300,
            user: 50,
        };
        assert_eq!(busy_ticks(times), 0);
    }

    #[test]
    fn efficiency_classes_are_placed_by_processor_index() {
        // Processors 0 and 1 are efficiency cores (class 0); 2 and 3 are performance cores (class 1).
        assert_eq!(
            classes_by_index(&[(0, 0), (1, 0), (2, 1), (3, 1)], 4),
            vec![0, 0, 1, 1]
        );
    }

    #[test]
    fn processors_without_a_cpu_set_entry_get_class_zero() {
        assert_eq!(classes_by_index(&[(1, 1)], 3), vec![0, 1, 0]);
    }

    #[test]
    fn cpu_set_entries_past_the_processor_count_are_ignored() {
        assert_eq!(classes_by_index(&[(9, 1)], 2), vec![0, 0]);
    }

    #[test]
    fn frequency_is_the_percentage_of_the_maximum() {
        assert_eq!(frequency_mhz(50.0, 4700), 2350.0);
        assert_eq!(frequency_mhz(100.0, 4700), 4700.0);
        // Boost can exceed 100 %: 109.6 % of 4700 MHz is about 5151 MHz.
        assert!((frequency_mhz(109.6, 4700) - 5151.2).abs() < 0.5);
    }

    #[test]
    fn maximum_frequency_is_the_largest_entry() {
        assert_eq!(
            max_mhz_of(&[power_entry(3600), power_entry(4700), power_entry(4100)]),
            4700
        );
        assert_eq!(max_mhz_of(&[]), 0);
    }

    /// One CpuSet record as the API lays it out, with the size of the bindings' struct. `size` is what the
    /// record's Size field says, which is what the walk follows.
    fn cpu_set_record(size: u32, kind: i32, index: u8, class: u8) -> Vec<u8> {
        let mut bytes = vec![0u8; size_of::<SYSTEM_CPU_SET_INFORMATION>()];
        let size_at = offset_of!(SYSTEM_CPU_SET_INFORMATION, Size);
        let type_at = offset_of!(SYSTEM_CPU_SET_INFORMATION, Type);
        bytes[size_at..size_at + 4].copy_from_slice(&size.to_le_bytes());
        bytes[type_at..type_at + 4].copy_from_slice(&kind.to_le_bytes());
        bytes[CPU_SET_INDEX_AT] = index;
        bytes[CPU_SET_CLASS_AT] = class;
        bytes
    }

    #[test]
    fn cpu_set_records_give_the_processor_index_and_the_class() {
        let mut bytes = cpu_set_record(32, CpuSetInformation, 2, 1);
        bytes.extend(cpu_set_record(32, CpuSetInformation, 5, 0));
        assert_eq!(parse_cpu_sets(&bytes), vec![(2, 1), (5, 0)]);
    }

    #[test]
    fn records_of_another_type_are_skipped() {
        let mut bytes = cpu_set_record(32, CpuSetInformation + 1, 3, 1);
        bytes.extend(cpu_set_record(32, CpuSetInformation, 4, 0));
        assert_eq!(parse_cpu_sets(&bytes), vec![(4, 0)]);
    }

    #[test]
    fn a_zero_size_record_ends_the_walk() {
        let mut bytes = cpu_set_record(32, CpuSetInformation, 1, 1);
        bytes.extend(cpu_set_record(0, CpuSetInformation, 2, 1));
        bytes.extend(cpu_set_record(32, CpuSetInformation, 3, 1));
        assert_eq!(parse_cpu_sets(&bytes), vec![(1, 1)]);
    }

    #[test]
    fn a_record_cut_off_by_the_end_is_not_read() {
        let mut bytes = cpu_set_record(32, CpuSetInformation, 1, 1);
        bytes.extend(cpu_set_record(32, CpuSetInformation, 2, 0));
        bytes.truncate(bytes.len() - 1);
        assert_eq!(parse_cpu_sets(&bytes), vec![(1, 1)]);
    }

    /// One real pass over the CPU sources. The first detail sample has no frequency (PDH needs two
    /// collections), the second has one, and a sample without detail closes the query again.
    #[test]
    fn live_cpu_sampler_reports_plausible_values() {
        let mut sampler = CpuSampler::new();
        assert_eq!(sampler.probe(), Ok(()));

        let first = sampler.sample(true).expect("CPU totals");
        assert!(first.user_ticks + first.kernel_ticks > 0);
        let active = active_processors();
        assert!(active >= 1);
        assert_eq!(first.cores.len(), active);
        assert_eq!(first.frequency_mhz, None);
        assert_eq!(first.max_frequency_mhz, None);

        std::thread::sleep(Duration::from_millis(200));
        let second = sampler.sample(true).expect("CPU totals");
        let mhz = second
            .frequency_mhz
            .expect("frequency on the second collection");
        assert!((100.0..=7000.0).contains(&mhz), "frequency {mhz} MHz");
        let max = second.max_frequency_mhz.expect("maximum frequency");
        assert!((1000.0..=7000.0).contains(&max), "maximum {max} MHz");

        let plain = sampler.sample(false).expect("CPU totals");
        assert!(plain.cores.is_empty());
        assert_eq!(plain.frequency_mhz, None);
        assert_eq!(
            sampler.sample(true).expect("CPU totals").frequency_mhz,
            None
        );
    }
}
