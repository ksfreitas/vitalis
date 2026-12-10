//! CPU totals, per-core times, efficiency classes and frequency (architecture Decision 13, task T055).
//!
//! The totals come from `GetSystemTimes` and are read on every tick. The detail (per-core times,
//! efficiency classes and frequency) is read while CPU_DETAIL is read, by a panel or a due background
//! read. The frequency PDH query exists only from the first detail sample until the next sample without
//! detail (Decision 11).
//! It is one query on the `\Processor Information(*)` wildcard: each logical processor has its own
//! `% Processor Performance`, which times that processor's `MaxMhz` is its clock. The clock of each
//! efficiency class is the average of its processors, and the overall clock is the average of all of them.
//! Nothing here needs administrator rights.
//!
//! Windows runs on little-endian processors only, so the raw records are read little-endian.

use std::mem::{align_of, offset_of, size_of};
use std::ptr::{null, null_mut};

use windows_sys::Wdk::System::SystemInformation::{
    NtQuerySystemInformation, SystemProcessorPerformanceInformation,
};
use windows_sys::Win32::Foundation::{
    GetLastError, ERROR_INSUFFICIENT_BUFFER, FILETIME, STATUS_INFO_LENGTH_MISMATCH,
};
use windows_sys::Win32::System::Performance::{
    PdhAddEnglishCounterW, PdhCloseQuery, PdhCollectQueryData, PdhGetFormattedCounterArrayW,
    PdhOpenQueryW, PDH_CSTATUS_NEW_DATA, PDH_CSTATUS_VALID_DATA, PDH_FMT_COUNTERVALUE_ITEM_W,
    PDH_FMT_DOUBLE, PDH_HCOUNTER, PDH_HQUERY,
};
use windows_sys::Win32::System::Power::{
    CallNtPowerInformation, ProcessorInformation, PROCESSOR_POWER_INFORMATION,
};
use windows_sys::Win32::System::SystemInformation::{
    CpuSetInformation, GetSystemCpuSetInformation, SYSTEM_CPU_SET_INFORMATION,
    SYSTEM_CPU_SET_INFORMATION_0_0,
};
use windows_sys::Win32::System::Threading::{
    GetActiveProcessorCount, GetActiveProcessorGroupCount, GetSystemTimes, ALL_PROCESSOR_GROUPS,
};

use super::cpu_cores::{read_core_classes, CoreUsage};
use crate::{releases_state, CoreReadings, CoreTimes, CpuReading, Reason, Sampled};

/// Bytes of one `SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION` record.
const PROCESSOR_RECORD_BYTES: usize = 48;

/// The PDH counter of the frequency ratio, in English; PDH maps it to the local name. The wildcard gives one
/// instance per logical processor (`<group>,<index>`), the per-group totals (`<group>,_Total`) and `_Total`.
const FREQUENCY_COUNTER: &str = r"\Processor Information(*)\% Processor Performance";

/// The status that `PdhGetFormattedCounterArrayW` returns when the buffer is too small (`PDH_MORE_DATA`).
const PDH_MORE_DATA_STATUS: u32 = 0x8000_07D2;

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

/// One CPU set of the system: the processor group, the index of the logical processor inside its group and its
/// efficiency class.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct CpuSetEntry {
    group: u16,
    index: u8,
    class: u8,
}

/// Efficiency class of each logical processor, indexed by its system-wide processor number (the group's first
/// number from `starts`, see `group_starts`, plus the index inside the group), the same numbering as the PDH path.
/// Processors without an entry get class 0, and so does an entry of a group that `starts` does not know.
fn classes_by_index(sets: &[CpuSetEntry], starts: &[usize], count: usize) -> Vec<u8> {
    let mut classes = vec![0u8; count];
    for set in sets {
        let Some(start) = starts.get(usize::from(set.group)) else {
            continue;
        };
        let system_index = start.saturating_add(usize::from(set.index));
        if let Some(slot) = classes.get_mut(system_index) {
            *slot = set.class;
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

/// The clocks of one reading: the overall average and the average of each efficiency class.
#[derive(Debug, Clone, PartialEq)]
struct ClockSummary {
    /// The average clock of all logical processors with a reading, in MHz.
    average_mhz: f32,
    /// `(efficiency class, MHz)` in ascending class order. The highest class is the performance class.
    classes: Vec<(u8, f32)>,
}

/// The first system-wide processor index of each processor group, from the processor count of each group.
fn group_starts(sizes: &[usize]) -> Vec<usize> {
    let mut next = 0usize;
    sizes
        .iter()
        .map(|size| {
            let start = next;
            next = next.saturating_add(*size);
            start
        })
        .collect()
}

/// The system-wide index of the logical processor that a `Processor Information` instance names. An instance
/// is `<group>,<index>`, and a bare `<index>` is in group 0. The total instances (`_Total`, `<group>,_Total`)
/// and anything else that does not parse give `None`, and so does a group that is not in `starts`.
fn processor_of_instance(name: &str, starts: &[usize]) -> Option<usize> {
    let (group, index) = match name.split_once(',') {
        Some((group, index)) => (group.parse::<usize>().ok()?, index.parse::<usize>().ok()?),
        None => (0, name.parse::<usize>().ok()?),
    };
    starts.get(group)?.checked_add(index)
}

/// The overall and per-class clocks from the `% Processor Performance` instances of one collection.
///
/// Each processor's clock is its percentage of its own `MaxMhz` (`max_mhz` is indexed by system-wide processor
/// index). An instance that is a total, is outside `max_mhz` or has a zero maximum is skipped. The class of a
/// processor comes from `classes`, indexed the same way, and is 0 for a processor that `classes` does not
/// reach. A machine with one class has one entry. `None` when no instance gave a clock.
fn clock_from_instances(
    instances: &[(String, f64)],
    max_mhz: &[u32],
    starts: &[usize],
    classes: &[u8],
) -> Option<ClockSummary> {
    let mut total = 0.0f64;
    let mut count = 0usize;
    // (class, sum, count); a machine has a handful of classes at most.
    let mut by_class: Vec<(u8, f64, usize)> = Vec::new();
    for (name, percent) in instances {
        let Some(index) = processor_of_instance(name, starts) else {
            continue;
        };
        let Some(&maximum) = max_mhz.get(index).filter(|maximum| **maximum > 0) else {
            continue;
        };
        let mhz = f64::from(frequency_mhz(*percent, maximum));
        total += mhz;
        count += 1;
        let class = classes.get(index).copied().unwrap_or(0);
        match by_class.iter_mut().find(|entry| entry.0 == class) {
            Some(entry) => {
                entry.1 += mhz;
                entry.2 += 1;
            }
            None => by_class.push((class, mhz, 1)),
        }
    }
    if count == 0 {
        return None;
    }
    by_class.sort_by_key(|entry| entry.0);
    Some(ClockSummary {
        average_mhz: (total / count as f64) as f32,
        classes: by_class
            .into_iter()
            .map(|(class, sum, n)| (class, (sum / n as f64) as f32))
            .collect(),
    })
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
fn read_cpu_sets() -> Option<Vec<CpuSetEntry>> {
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
/// Byte offset of the processor group inside a CpuSet record, from the bindings.
const CPU_SET_GROUP_AT: usize = offset_of!(SYSTEM_CPU_SET_INFORMATION, Anonymous)
    + offset_of!(SYSTEM_CPU_SET_INFORMATION_0_0, Group);
/// Byte offset of the efficiency class inside a CpuSet record, from the bindings.
const CPU_SET_CLASS_AT: usize = offset_of!(SYSTEM_CPU_SET_INFORMATION, Anonymous)
    + offset_of!(SYSTEM_CPU_SET_INFORMATION_0_0, EfficiencyClass);

/// The little-endian u32 at `at`, or None when it does not fit in `bytes`.
fn u32_at(bytes: &[u8], at: usize) -> Option<u32> {
    let chunk = bytes.get(at..)?.first_chunk::<4>()?;
    Some(u32::from_le_bytes(*chunk))
}

/// The little-endian u16 at `at`, or None when it does not fit in `bytes`.
fn u16_at(bytes: &[u8], at: usize) -> Option<u16> {
    let chunk = bytes.get(at..)?.first_chunk::<2>()?;
    Some(u16::from_le_bytes(*chunk))
}

/// Parses the CpuSet records of a `GetSystemCpuSetInformation` reply into entries of (processor group, index
/// inside the group, efficiency class). Records follow each other by their `Size`. A zero size ends the walk, and
/// a record whose fixed header does not fit in `bytes` is not read.
fn parse_cpu_sets(bytes: &[u8]) -> Vec<CpuSetEntry> {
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
            if let (Some(group), Some(&index), Some(&class)) = (
                u16_at(bytes, offset + CPU_SET_GROUP_AT),
                bytes.get(offset + CPU_SET_INDEX_AT),
                bytes.get(offset + CPU_SET_CLASS_AT),
            ) {
                sets.push(CpuSetEntry {
                    group,
                    index,
                    class,
                });
            }
        }
        offset = offset.saturating_add(size as usize);
    }
    sets
}

/// The power entry of every logical processor from `CallNtPowerInformation(ProcessorInformation)`, in
/// system-wide processor order, or None when the call fails.
fn read_power_entries() -> Option<Vec<PROCESSOR_POWER_INFORMATION>> {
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
    (status == 0).then_some(entries)
}

/// The processor count of each processor group, in group order.
fn group_sizes() -> Vec<usize> {
    // SAFETY: the call takes no arguments.
    let groups = unsafe { GetActiveProcessorGroupCount() };
    (0..groups)
        // SAFETY: the call takes a group number and no pointers.
        .map(|group| unsafe { GetActiveProcessorCount(group) } as usize)
        .collect()
}

/// The instance name of a PDH array item, read from the buffer that holds the items. `base` and `end`
/// are the addresses of the buffer's first byte and its end; a name pointer outside them gives None, and the
/// scan stops at the end of the buffer.
fn item_name(name: *const u16, base: usize, end: usize) -> Option<String> {
    let at = name as usize;
    if name.is_null() || at < base || at >= end || (at - base) % align_of::<u16>() != 0 {
        return None;
    }
    let units = (end - at) / size_of::<u16>();
    // SAFETY: `name` lies inside the buffer, which is initialised and stays borrowed for this call, and
    // `units` counts the whole u16 units from `name` to its end.
    let text = unsafe { std::slice::from_raw_parts(name, units) };
    let length = text.iter().position(|unit| *unit == 0)?;
    Some(String::from_utf16_lossy(&text[..length]))
}

/// The open PDH query of the frequency. Dropping it closes the query.
#[derive(Debug)]
struct FrequencyQuery {
    query: PDH_HQUERY,
    counter: PDH_HCOUNTER,
    /// `MaxMhz` of each logical processor in system-wide order, read when the query was opened.
    max_mhz: Vec<u32>,
    /// The highest of `max_mhz`, in MHz.
    maximum_mhz: f32,
    /// The first system-wide processor index of each processor group, read when the query was opened.
    group_starts: Vec<usize>,
    /// The buffer of the counter array, 8-byte aligned for the items. It keeps its size between reads.
    items: Vec<u64>,
}

/// What one frequency reading holds.
#[derive(Debug, Clone, PartialEq)]
struct FrequencyReading {
    clocks: ClockSummary,
    /// The highest `MaxMhz` of any logical processor.
    maximum_mhz: f32,
}

impl FrequencyQuery {
    /// Opens the query and collects once. PDH needs a second collection before it has a value, so the
    /// first `read` returns nothing only if it comes right after this.
    fn open() -> Option<FrequencyQuery> {
        let entries = read_power_entries()?;
        let maximum = max_mhz_of(&entries);
        if maximum == 0 {
            return None;
        }
        let max_mhz: Vec<u32> = entries.iter().map(|entry| entry.MaxMhz).collect();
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
            maximum_mhz: maximum as f32,
            group_starts: group_starts(&group_sizes()),
            items: Vec::new(),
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

    /// Collects and returns the clocks with the maximum, or None while PDH has no valid value. `classes` is the
    /// efficiency class of each logical processor.
    fn read(&mut self, classes: &[u8]) -> Option<FrequencyReading> {
        if !self.collect() {
            return None;
        }
        let instances = self.instances()?;
        let clocks = clock_from_instances(&instances, &self.max_mhz, &self.group_starts, classes)?;
        Some(FrequencyReading {
            clocks,
            maximum_mhz: self.maximum_mhz,
        })
    }

    /// The formatted `% Processor Performance` value of every instance of the wildcard, as `(instance name,
    /// percent)` pairs. An instance that PDH does not report as valid data is left out. The buffer grows when PDH
    /// asks for more and is kept for the next read.
    fn instances(&mut self) -> Option<Vec<(String, f64)>> {
        let mut size = u32::try_from(self.items.len() * size_of::<u64>()).ok()?;
        let mut count = 0u32;
        for _ in 0..2 {
            let items = if size == 0 {
                null_mut()
            } else {
                self.items
                    .as_mut_ptr()
                    .cast::<PDH_FMT_COUNTERVALUE_ITEM_W>()
            };
            // SAFETY: the counter belongs to the open query. `items` is null with size 0, which only asks for the
            // size, or points to a buffer of `size` bytes, 8-byte aligned, that the call fills. The two
            // out-pointers are valid for the call.
            let status = unsafe {
                PdhGetFormattedCounterArrayW(
                    self.counter,
                    PDH_FMT_DOUBLE,
                    &mut size,
                    &mut count,
                    items,
                )
            };
            // The status is a plain number whether the bindings type it signed or unsigned.
            let status = u32::from_ne_bytes(status.to_ne_bytes());
            if status == PDH_MORE_DATA_STATUS {
                self.items
                    .resize((size as usize).div_ceil(size_of::<u64>()), 0);
                continue;
            }
            if status != 0 {
                return None;
            }
            let item_bytes =
                (count as usize).checked_mul(size_of::<PDH_FMT_COUNTERVALUE_ITEM_W>())?;
            if item_bytes > self.items.len() * size_of::<u64>() {
                return None;
            }
            let base = self.items.as_ptr() as usize;
            let end = base + self.items.len() * size_of::<u64>();
            // SAFETY: the buffer is 8-byte aligned, which fits the items, and PDH wrote `count` items at its
            // start; `item_bytes` was checked to lie inside it. The slice is dropped before the buffer changes.
            let records = unsafe {
                std::slice::from_raw_parts(
                    self.items.as_ptr().cast::<PDH_FMT_COUNTERVALUE_ITEM_W>(),
                    count as usize,
                )
            };
            return Some(
                records
                    .iter()
                    .filter(|record| {
                        matches!(
                            record.FmtValue.CStatus,
                            PDH_CSTATUS_VALID_DATA | PDH_CSTATUS_NEW_DATA
                        )
                    })
                    .filter_map(|record| {
                        let name = item_name(record.szName, base, end)?;
                        // SAFETY: the format is PDH_FMT_DOUBLE, so PDH wrote the doubleValue member.
                        let percent = unsafe { record.FmtValue.Anonymous.doubleValue };
                        Some((name, percent))
                    })
                    .collect(),
            );
        }
        None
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
        self.read(detail, false, false, false).0
    }

    /// Reads the CPU totals, then the per-core detail when `detail` is true and the usage of every logical
    /// processor when `usage` is true. Both use one read of the processor times, so a tick makes one
    /// `NtQuerySystemInformation` call however many of them are asked for. The second value is `Some`
    /// exactly when `usage` is true. `keep_detail` and `keep_cores` say that the detail or the usage is in the keep
    /// set: a call that does not read it then leaves its state open (the frequency query, the previous
    /// per-processor reading), and reads nothing for it.
    pub fn read(
        &mut self,
        detail: bool,
        usage: bool,
        keep_detail: bool,
        keep_cores: bool,
    ) -> (Sampled<CpuReading>, Option<Sampled<CoreReadings>>) {
        let records = if detail || usage {
            read_processor_times()
        } else {
            None
        };
        let (cores, clock) = if detail {
            self.read_detail(records.as_deref())
        } else {
            if releases_state(detail, keep_detail) {
                self.frequency = Frequency::Closed;
            }
            (Vec::new(), None)
        };
        let usage_reading = if usage {
            Some(self.cores.observe(records, read_core_classes))
        } else {
            if releases_state(usage, keep_cores) {
                self.cores.release();
            }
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
                    frequency_mhz: clock.as_ref().map(|clock| clock.clocks.average_mhz),
                    max_frequency_mhz: clock.as_ref().map(|clock| clock.maximum_mhz),
                    class_frequency_mhz: clock
                        .map(|clock| clock.clocks.classes)
                        .unwrap_or_default(),
                });
        (totals, usage_reading)
    }

    /// Frees the state of the sources that a call does not read. The frequency query closes unless `keep_detail`,
    /// and the previous per-processor usage is dropped unless `keep_cores`. Reads nothing.
    pub fn release_unkept(&mut self, keep_detail: bool, keep_cores: bool) {
        if releases_state(false, keep_detail) {
            self.frequency = Frequency::Closed;
        }
        if releases_state(false, keep_cores) {
            self.cores.release();
        }
    }

    /// Per-core times, efficiency classes and frequency for the open panel.
    fn read_detail(
        &mut self,
        records: Option<&[ProcessorTimes]>,
    ) -> (Vec<CoreTimes>, Option<FrequencyReading>) {
        let cores = self.read_cores(records);
        let clock = self.read_frequency();
        (cores, clock)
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
            let starts = group_starts(&group_sizes());
            self.efficiency = read_cpu_sets().map(|sets| classes_by_index(&sets, &starts, count));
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

    /// The clocks and the maximum frequency in MHz. The call that finds the query closed opens it and returns
    /// nothing, because PDH needs a second collection before it has a value. The efficiency classes that
    /// `read_cores` cached give each processor's class; without them every processor is class 0.
    fn read_frequency(&mut self) -> Option<FrequencyReading> {
        if let Frequency::Open(query) = &mut self.frequency {
            return query.read(self.efficiency.as_deref().unwrap_or(&[]));
        }
        if matches!(self.frequency, Frequency::Closed) {
            self.frequency = FrequencyQuery::open().map_or(Frequency::Unavailable, Frequency::Open);
        }
        None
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

    fn set(group: u16, index: u8, class: u8) -> CpuSetEntry {
        CpuSetEntry {
            group,
            index,
            class,
        }
    }

    #[test]
    fn efficiency_classes_are_placed_by_processor_index() {
        // Processors 0 and 1 are efficiency cores (class 0); 2 and 3 are performance cores (class 1).
        assert_eq!(
            classes_by_index(
                &[set(0, 0, 0), set(0, 1, 0), set(0, 2, 1), set(0, 3, 1)],
                &[0],
                4
            ),
            vec![0, 0, 1, 1]
        );
    }

    #[test]
    fn processors_without_a_cpu_set_entry_get_class_zero() {
        assert_eq!(classes_by_index(&[set(0, 1, 1)], &[0], 3), vec![0, 1, 0]);
    }

    #[test]
    fn cpu_set_entries_past_the_processor_count_are_ignored() {
        assert_eq!(classes_by_index(&[set(0, 9, 1)], &[0], 2), vec![0, 0]);
    }

    /// With two processor groups the index restarts in each group, so a second-group entry lands after the first
    /// group's processors and does not overwrite the class of the same index in group 0.
    #[test]
    fn classes_of_a_second_group_do_not_overwrite_the_first_group() {
        let starts = group_starts(&[4, 4]);
        let sets = [set(0, 0, 0), set(0, 1, 1), set(1, 0, 1), set(1, 1, 0)];
        assert_eq!(
            classes_by_index(&sets, &starts, 8),
            vec![0, 1, 0, 0, 1, 0, 0, 0]
        );
        // An entry of a group that the system does not report is ignored.
        assert_eq!(classes_by_index(&[set(3, 0, 1)], &starts, 8), vec![0; 8]);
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

    /// The `(instance name, percent)` pairs of a wildcard collection for a one-group machine.
    fn instances(percents: &[f64]) -> Vec<(String, f64)> {
        let mut list: Vec<(String, f64)> = percents
            .iter()
            .enumerate()
            .map(|(index, percent)| (format!("0,{index}"), *percent))
            .collect();
        // PDH adds the group total and the overall total to the wildcard; neither is a processor.
        list.push(("0,_Total".to_string(), 99.0));
        list.push(("_Total".to_string(), 99.0));
        list
    }

    #[test]
    fn group_starts_are_the_running_sum_of_the_group_sizes() {
        assert_eq!(group_starts(&[]), Vec::<usize>::new());
        assert_eq!(group_starts(&[12]), vec![0]);
        assert_eq!(group_starts(&[64, 64, 8]), vec![0, 64, 128]);
    }

    #[test]
    fn instance_names_map_to_system_wide_processor_indexes() {
        let starts = [0, 64];
        assert_eq!(processor_of_instance("0,3", &starts), Some(3));
        assert_eq!(processor_of_instance("1,2", &starts), Some(66));
        assert_eq!(processor_of_instance("7", &starts), Some(7));
        assert_eq!(processor_of_instance("0,_Total", &starts), None);
        assert_eq!(processor_of_instance("_Total", &starts), None);
        assert_eq!(processor_of_instance("2,0", &starts), None);
        assert_eq!(processor_of_instance("a,b", &starts), None);
        assert_eq!(processor_of_instance("", &starts), None);
    }

    #[test]
    fn each_processor_clock_is_its_percentage_of_its_own_maximum() {
        // Two classes with different maxima: the efficiency cores peak at 2000 MHz, the performance cores at 4000.
        let summary =
            clock_from_instances(&instances(&[50.0, 100.0]), &[2000, 4000], &[0], &[0, 1])
                .expect("clocks");
        assert_eq!(summary.classes, vec![(0, 1000.0), (1, 4000.0)]);
        assert_eq!(summary.average_mhz, 2500.0);
    }

    #[test]
    fn the_clock_of_a_class_is_the_average_of_its_processors() {
        let summary = clock_from_instances(
            &instances(&[40.0, 60.0, 100.0, 50.0]),
            &[2000, 2000, 4000, 4000],
            &[0],
            &[0, 0, 1, 1],
        )
        .expect("clocks");
        // Efficiency: (800 + 1200) / 2. Performance: (4000 + 2000) / 2. Overall: 8000 / 4.
        assert_eq!(summary.classes, vec![(0, 1000.0), (1, 3000.0)]);
        assert_eq!(summary.average_mhz, 2000.0);
    }

    #[test]
    fn a_machine_with_one_class_has_one_entry() {
        let summary = clock_from_instances(
            &instances(&[50.0, 100.0, 75.0]),
            &[4000, 4000, 4000],
            &[0],
            &[0, 0, 0],
        )
        .expect("clocks");
        assert_eq!(summary.classes, vec![(0, 3000.0)]);
        assert_eq!(summary.average_mhz, 3000.0);
        // Without class information every processor is class 0.
        let unknown = clock_from_instances(&instances(&[50.0, 100.0]), &[4000, 4000], &[0], &[])
            .expect("clocks");
        assert_eq!(unknown.classes, vec![(0, 3000.0)]);
    }

    #[test]
    fn classes_are_listed_in_ascending_order_whatever_the_instance_order() {
        let mut list = instances(&[100.0, 100.0, 100.0]);
        list.reverse();
        let summary =
            clock_from_instances(&list, &[1000, 2000, 3000], &[0], &[2, 0, 1]).expect("clocks");
        assert_eq!(summary.classes, vec![(0, 2000.0), (1, 3000.0), (2, 1000.0)]);
    }

    #[test]
    fn instances_without_a_maximum_or_a_valid_name_are_skipped() {
        // Processor 1 has no maximum, processor 5 is beyond the power entries, and the totals are not processors.
        let mut list = instances(&[100.0, 100.0]);
        list.push(("0,5".to_string(), 100.0));
        let summary = clock_from_instances(&list, &[3000, 0], &[0], &[0, 0]).expect("clocks");
        assert_eq!(summary.classes, vec![(0, 3000.0)]);
        assert_eq!(summary.average_mhz, 3000.0);
        assert_eq!(
            clock_from_instances(&list, &[0, 0], &[0], &[0, 0]),
            None,
            "no processor has a maximum"
        );
        assert_eq!(clock_from_instances(&[], &[3000], &[0], &[0]), None);
    }

    #[test]
    fn boost_above_one_hundred_percent_counts_in_the_class_clock() {
        let summary =
            clock_from_instances(&instances(&[110.0]), &[4000], &[0], &[1]).expect("clocks");
        assert_eq!(summary.classes.len(), 1);
        assert!((summary.classes[0].1 - 4400.0).abs() < 0.5);
    }

    #[test]
    fn processors_of_a_second_group_use_their_own_maximum_and_class() {
        let list = vec![("0,0".to_string(), 100.0), ("1,0".to_string(), 50.0)];
        let summary = clock_from_instances(&list, &[2000, 4000], &[0, 1], &[0, 1]).expect("clocks");
        assert_eq!(summary.classes, vec![(0, 2000.0), (1, 2000.0)]);
    }

    /// One CpuSet record as the API lays it out, with the size of the bindings' struct. `size` is what the
    /// record's Size field says, which is what the walk follows.
    fn cpu_set_record(size: u32, kind: i32, index: u8, class: u8) -> Vec<u8> {
        cpu_set_record_in_group(size, kind, 0, index, class)
    }

    /// `cpu_set_record` for a processor of the given group.
    fn cpu_set_record_in_group(size: u32, kind: i32, group: u16, index: u8, class: u8) -> Vec<u8> {
        let mut bytes = vec![0u8; size_of::<SYSTEM_CPU_SET_INFORMATION>()];
        let size_at = offset_of!(SYSTEM_CPU_SET_INFORMATION, Size);
        let type_at = offset_of!(SYSTEM_CPU_SET_INFORMATION, Type);
        bytes[size_at..size_at + 4].copy_from_slice(&size.to_le_bytes());
        bytes[type_at..type_at + 4].copy_from_slice(&kind.to_le_bytes());
        bytes[CPU_SET_GROUP_AT..CPU_SET_GROUP_AT + 2].copy_from_slice(&group.to_le_bytes());
        bytes[CPU_SET_INDEX_AT] = index;
        bytes[CPU_SET_CLASS_AT] = class;
        bytes
    }

    #[test]
    fn cpu_set_records_give_the_processor_index_and_the_class() {
        let mut bytes = cpu_set_record(32, CpuSetInformation, 2, 1);
        bytes.extend(cpu_set_record(32, CpuSetInformation, 5, 0));
        assert_eq!(parse_cpu_sets(&bytes), vec![set(0, 2, 1), set(0, 5, 0)]);
    }

    #[test]
    fn cpu_set_records_give_the_processor_group() {
        let mut bytes = cpu_set_record_in_group(32, CpuSetInformation, 0, 1, 0);
        bytes.extend(cpu_set_record_in_group(32, CpuSetInformation, 1, 1, 1));
        assert_eq!(parse_cpu_sets(&bytes), vec![set(0, 1, 0), set(1, 1, 1)]);
    }

    #[test]
    fn records_of_another_type_are_skipped() {
        let mut bytes = cpu_set_record(32, CpuSetInformation + 1, 3, 1);
        bytes.extend(cpu_set_record(32, CpuSetInformation, 4, 0));
        assert_eq!(parse_cpu_sets(&bytes), vec![set(0, 4, 0)]);
    }

    #[test]
    fn a_zero_size_record_ends_the_walk() {
        let mut bytes = cpu_set_record(32, CpuSetInformation, 1, 1);
        bytes.extend(cpu_set_record(0, CpuSetInformation, 2, 1));
        bytes.extend(cpu_set_record(32, CpuSetInformation, 3, 1));
        assert_eq!(parse_cpu_sets(&bytes), vec![set(0, 1, 1)]);
    }

    #[test]
    fn a_kept_source_keeps_its_state_and_reads_nothing() {
        let mut sampler = CpuSampler::new();
        sampler.frequency = Frequency::Unavailable;
        let (_totals, usage) = sampler.read(false, false, true, true);
        assert_eq!(usage, None, "a kept source is not read");
        assert!(
            matches!(sampler.frequency, Frequency::Unavailable),
            "the kept frequency state stays"
        );
        sampler.release_unkept(false, false);
        assert!(
            matches!(sampler.frequency, Frequency::Closed),
            "a source in neither set is released"
        );
        sampler.frequency = Frequency::Unavailable;
        sampler.release_unkept(true, false);
        assert!(matches!(sampler.frequency, Frequency::Unavailable));
    }

    #[test]
    fn a_record_cut_off_by_the_end_is_not_read() {
        let mut bytes = cpu_set_record(32, CpuSetInformation, 1, 1);
        bytes.extend(cpu_set_record(32, CpuSetInformation, 2, 0));
        bytes.truncate(bytes.len() - 1);
        assert_eq!(parse_cpu_sets(&bytes), vec![set(0, 1, 1)]);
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
        assert!(first.class_frequency_mhz.is_empty());

        std::thread::sleep(Duration::from_millis(200));
        let second = sampler.sample(true).expect("CPU totals");
        let mhz = second
            .frequency_mhz
            .expect("frequency on the second collection");
        assert!((100.0..=7000.0).contains(&mhz), "frequency {mhz} MHz");
        let max = second.max_frequency_mhz.expect("maximum frequency");
        assert!((1000.0..=7000.0).contains(&max), "maximum {max} MHz");
        assert!(
            !second.class_frequency_mhz.is_empty(),
            "one entry per class"
        );
        let ids: Vec<u8> = second.class_frequency_mhz.iter().map(|c| c.0).collect();
        assert!(
            ids.windows(2).all(|pair| pair[0] < pair[1]),
            "ascending classes"
        );
        for (_, class_mhz) in &second.class_frequency_mhz {
            assert!(
                (100.0..=7000.0).contains(class_mhz),
                "class clock {class_mhz} MHz"
            );
        }

        let plain = sampler.sample(false).expect("CPU totals");
        assert!(plain.cores.is_empty());
        assert_eq!(plain.frequency_mhz, None);
        assert!(plain.class_frequency_mhz.is_empty());
        assert_eq!(
            sampler.sample(true).expect("CPU totals").frequency_mhz,
            None
        );
    }
}
