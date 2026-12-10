//! CPU totals, per-core usage and core classes on macOS (task T118).
//!
//! The counters come from `host_processor_info(PROCESSOR_CPU_LOAD_INFO)`. One array holds the user, system,
//! idle and nice ticks of every logical processor, cumulative since boot. Every read makes this one call: it
//! feeds the totals and, when asked, the per-core detail and the per-core usage. The kernel allocates the
//! array for this task, and it is freed with `vm_deallocate` on every path.
//!
//! The API reports 32-bit counters. Each one is widened to a 64-bit total that adds the wrapping difference
//! between two reads, so the totals keep growing across a wrap. The first read starts each total at the raw
//! value, which is the count since boot.
//!
//! Core classes come from `sysctl`. `hw.nperflevels` counts the performance levels, and for each level `i`,
//! `hw.perflevel{i}.name` names it and `hw.perflevel{i}.logicalcpu` counts its logical processors. Level 0 is
//! the highest level and the last level is the lowest. The kernel names map to the classes `Super`,
//! `Performance` and `Efficiency`. A name that is unknown or unreadable takes the class of its position: with
//! two levels [Performance, Efficiency], with three levels [Super, Performance, Efficiency], and with any other
//! count, level 0 is Performance and the rest are Efficiency.
//!
//! The logical processor indexes run from the lowest level to the highest, so the processors of the last level
//! come first. On the M5 Pro, checked with ioreg, indexes 0 to 11 are the Performance cluster and 12 to 17 the
//! Super cluster. The M1 to M4 order is the same: the efficiency cores come first. With three levels the order
//! is assumed, not verified on hardware.
//!
//! A machine with fewer than two performance levels (Intel, or a virtual machine), a failed count or
//! logical-processor read, or a split that does not add up to the processor count, is symmetric: every core is
//! class `Performance` with rank 1. The levels are read once and kept.
//!
//! Frequencies are not read here, so `frequency_mhz`, `max_frequency_mhz` and `class_frequency_mhz` are
//! always unset here; `macos/mod.rs` fills them from IOReport, grouped by the levels that `clock_layout`
//! gives. No privilege is needed. The sampler keeps the counters, the split and the previous usage reading, and nothing else.

use std::ffi::{c_int, CString};
use std::mem::size_of;
use std::ptr::null_mut;

use crate::{
    releases_state, CoreClass, CoreReading, CoreReadings, CoreTimes, CpuReading, Reason, Sampled,
};

/// CPU states in the counter record of a processor, in the order of the API (`CPU_STATE_*`).
const STATES: usize = libc::CPU_STATE_MAX as usize;
const USER: usize = libc::CPU_STATE_USER as usize;
const SYSTEM: usize = libc::CPU_STATE_SYSTEM as usize;
const IDLE: usize = libc::CPU_STATE_IDLE as usize;
const NICE: usize = libc::CPU_STATE_NICE as usize;

extern "C" {
    /// The host port of this machine. `libc` marks its binding deprecated in favor of `mach2`, which does not
    /// provide it, so it is declared here. Each call returns a send right that the caller releases.
    fn mach_host_self() -> libc::mach_port_t;
}

/// The host port of this machine, released when the guard drops.
struct HostPort(libc::mach_port_t);

impl HostPort {
    fn new() -> Option<Self> {
        // SAFETY: mach_host_self takes no arguments and returns a port name, where 0 (MACH_PORT_NULL) is failure.
        let port = unsafe { mach_host_self() };
        (port != 0).then_some(HostPort(port))
    }
}

impl Drop for HostPort {
    fn drop(&mut self) {
        // SAFETY: the name is the send right that `new` obtained, and it is released exactly once, here.
        unsafe { mach2::mach_port::mach_port_deallocate(mach2::traps::mach_task_self(), self.0) };
    }
}

/// One cumulative counter, widened from the 32-bit value that the API reports.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
struct Counter {
    /// The raw 32-bit value of the previous read, or `None` before the first read.
    previous: Option<u32>,
    /// The cumulative value. It only grows: each read adds the wrapping difference from the previous raw value.
    total: u64,
}

impl Counter {
    /// Takes the raw value of this read. The first read starts the total at the raw value. A later read adds
    /// the difference from the previous raw value, modulo 2^32, so a wrap of the 32-bit counter is not lost.
    fn advance(self, raw: u32) -> Counter {
        let total = match self.previous {
            None => u64::from(raw),
            Some(previous) => self
                .total
                .saturating_add(u64::from(raw.wrapping_sub(previous))),
        };
        Counter {
            previous: Some(raw),
            total,
        }
    }
}

/// The counters of one logical processor, indexed by CPU state.
type ProcessorCounters = [Counter; STATES];

/// Moves the counters of every processor to the values of this read. A change in the processor count keeps
/// the counters of the processors that remain, and a new processor starts from its raw value.
fn advance_counters(counters: &mut Vec<ProcessorCounters>, raw: &[[u32; STATES]]) {
    counters.resize(raw.len(), ProcessorCounters::default());
    for (processor, values) in counters.iter_mut().zip(raw) {
        for (counter, &value) in processor.iter_mut().zip(values) {
            *counter = counter.advance(value);
        }
    }
}

/// Cumulative ticks of one logical processor, in the units of the readings.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct Ticks {
    idle: u64,
    /// Kernel time, which includes idle time as on Windows: system time plus idle time.
    kernel: u64,
    /// User time, nice time included.
    user: u64,
}

/// The ticks of one processor, from its counters. Nice time counts as user time, and kernel time includes idle.
fn ticks_of(counters: &ProcessorCounters) -> Ticks {
    let idle = counters[IDLE].total;
    let system = counters[SYSTEM].total;
    Ticks {
        idle,
        kernel: system.saturating_add(idle),
        user: counters[USER].total.saturating_add(counters[NICE].total),
    }
}

/// Busy time of one processor: user plus system. System time is kernel time minus idle time.
fn busy_ticks(ticks: Ticks) -> u64 {
    ticks
        .user
        .saturating_add(ticks.kernel.saturating_sub(ticks.idle))
}

/// One performance level of the machine.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct Level {
    /// The class of the level: from its name, or from its position when the name is unknown.
    class: CoreClass,
    /// Logical processors of the level (`hw.perflevel{i}.logicalcpu`).
    logical: usize,
}

/// The performance levels in `sysctl` order: index 0 is the highest level and the last one is the lowest. Empty
/// on a symmetric machine.
#[derive(Debug, Default, Clone, PartialEq, Eq)]
struct Topology {
    levels: Vec<Level>,
}

/// The values that `sysctl` gives for one level: the name, `None` when it cannot be read, and the logical
/// processor count, `None` when that read failed.
type RawLevel = (Option<String>, Option<usize>);

/// The rank and the class of one logical processor. The rank counts the levels from the lowest one (0).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct CoreLevel {
    rank: u8,
    class: CoreClass,
}

/// The level of a symmetric machine, which every processor has when there is no split.
const SYMMETRIC: CoreLevel = CoreLevel {
    rank: 1,
    class: CoreClass::Performance,
};

/// The class that the kernel's name of a level stands for. `None` for a name the code does not know.
fn class_named(name: &str) -> Option<CoreClass> {
    match name {
        "Super" => Some(CoreClass::Super),
        "Performance" => Some(CoreClass::Performance),
        "Efficiency" => Some(CoreClass::Efficiency),
        _ => None,
    }
}

/// The class of the level at `index` (0 is the highest) of a machine with `count` levels, when its name gives
/// none: [Performance, Efficiency] with two levels, [Super, Performance, Efficiency] with three. With any other
/// count, level 0 is Performance and the rest are Efficiency.
fn positional_class(index: usize, count: usize) -> CoreClass {
    let order: &[CoreClass] = match count {
        2 => &[CoreClass::Performance, CoreClass::Efficiency],
        3 => &[
            CoreClass::Super,
            CoreClass::Performance,
            CoreClass::Efficiency,
        ],
        _ => &[CoreClass::Performance],
    };
    order.get(index).copied().unwrap_or(CoreClass::Efficiency)
}

/// Builds the topology from the raw values of each level, in `sysctl` order. Fewer than two levels, or a
/// failed count, is symmetric. A name that is unknown or unreadable takes the positional class.
fn topology_from_raw(raw: &[RawLevel]) -> Topology {
    if raw.len() < 2 {
        return Topology::default();
    }
    let count = raw.len();
    let levels: Option<Vec<Level>> = raw
        .iter()
        .enumerate()
        .map(|(index, (name, logical))| {
            Some(Level {
                class: name
                    .as_deref()
                    .and_then(class_named)
                    .unwrap_or_else(|| positional_class(index, count)),
                logical: (*logical)?,
            })
        })
        .collect();
    match levels {
        Some(levels) => Topology { levels },
        None => Topology::default(),
    }
}

/// Reads the performance levels. A failed count, or fewer than two levels, is symmetric, which is the answer for
/// Intel Macs that have no such keys. A failed logical-processor read makes the whole topology symmetric.
fn read_topology() -> Topology {
    let Some(count) = sysctl_i32("hw.nperflevels").and_then(|levels| usize::try_from(levels).ok())
    else {
        return Topology::default();
    };
    if count < 2 {
        return Topology::default();
    }
    let raw: Vec<RawLevel> = (0..count)
        .map(|index| {
            (
                sysctl_string(&format!("hw.perflevel{index}.name")),
                sysctl_i32(&format!("hw.perflevel{index}.logicalcpu"))
                    .and_then(|logical| usize::try_from(logical).ok()),
            )
        })
        .collect();
    topology_from_raw(&raw)
}

/// The rank and class of each logical processor, in processor-number order. The processors of the lowest level
/// come first, then each higher level, up to the highest level, which comes last (see the module comment). A
/// machine with fewer than two levels, or a split that does not add up to `total`, is symmetric: every
/// processor is `SYMMETRIC`.
fn core_levels(topology: &Topology, total: usize) -> Vec<CoreLevel> {
    let split: usize = topology.levels.iter().map(|level| level.logical).sum();
    if topology.levels.len() < 2 || split != total {
        return vec![SYMMETRIC; total];
    }
    topology
        .levels
        .iter()
        .rev()
        .enumerate()
        .flat_map(|(rank, level)| {
            let core = CoreLevel {
                rank: u8::try_from(rank).unwrap_or(u8::MAX),
                class: level.class,
            };
            (0..level.logical).map(move |_| core)
        })
        .collect()
}

/// The performance levels as the CPU clock grouping needs them.
#[derive(Debug, Clone, PartialEq, Eq)]
struct ClockLayout {
    /// `(rank, logical processors)` of each level, from the lowest rank up. Empty on a symmetric machine.
    levels: Vec<(u8, usize)>,
    /// The rank of the performance class: the highest rank, which is 1 on a symmetric machine. The clock
    /// reading uses it as the class of the single average when the clusters cannot be told apart.
    top_rank: u8,
}

/// The levels of `topology` as ranks and processor counts, by the same rule as `core_levels`: fewer than two
/// levels, or a split that does not add up to `total`, is symmetric.
fn clock_layout_of(topology: &Topology, total: usize) -> ClockLayout {
    let split: usize = topology.levels.iter().map(|level| level.logical).sum();
    if topology.levels.len() < 2 || split != total {
        return ClockLayout {
            levels: Vec::new(),
            top_rank: SYMMETRIC.rank,
        };
    }
    let levels: Vec<(u8, usize)> = topology
        .levels
        .iter()
        .rev()
        .enumerate()
        .map(|(rank, level)| (u8::try_from(rank).unwrap_or(u8::MAX), level.logical))
        .collect();
    let top_rank = levels.last().map_or(SYMMETRIC.rank, |&(rank, _)| rank);
    ClockLayout { levels, top_rank }
}

/// Groups the flat array of the API into one record per logical processor. The values are 32-bit counters
/// that arrive as signed integers, so they are read as unsigned. `None` when the array is too short.
fn records_from_words(words: &[libc::integer_t], processors: usize) -> Option<Vec<[u32; STATES]>> {
    let needed = processors.checked_mul(STATES)?;
    let words = words.get(..needed)?;
    Some(
        words
            .chunks_exact(STATES)
            .map(|chunk| {
                let mut record = [0u32; STATES];
                for (slot, &word) in record.iter_mut().zip(chunk) {
                    *slot = word as u32;
                }
                record
            })
            .collect(),
    )
}

/// The raw counters of every logical processor, one record of `STATES` values each. `None` when the call
/// fails. After a successful call the array belongs to this task, and it is freed on every path.
fn read_processor_load() -> Option<Vec<[u32; STATES]>> {
    let host = HostPort::new()?;
    let mut count: libc::natural_t = 0;
    let mut info: libc::processor_info_array_t = null_mut();
    let mut info_count: libc::mach_msg_type_number_t = 0;
    // SAFETY: the host port stays alive until `host` drops. The three out-pointers are valid for the call, and
    // on success the kernel allocates `info` and writes its element count to `info_count`.
    let status = unsafe {
        libc::host_processor_info(
            host.0,
            libc::PROCESSOR_CPU_LOAD_INFO,
            &mut count,
            &mut info,
            &mut info_count,
        )
    };
    if status != libc::KERN_SUCCESS || info.is_null() {
        return None;
    }
    // SAFETY: after success, `info` points to `info_count` integers that this task owns until the deallocation below.
    let words = unsafe { std::slice::from_raw_parts(info.cast_const(), info_count as usize) };
    let records = records_from_words(words, count as usize);
    let bytes = info_count as usize * size_of::<libc::integer_t>();
    // SAFETY: `info` came from host_processor_info and is freed once, here. `words` is not used after this.
    unsafe {
        libc::vm_deallocate(
            mach2::traps::mach_task_self(),
            info as libc::vm_address_t,
            bytes as libc::vm_size_t,
        )
    };
    records
}

/// The 32-bit integer value of the `sysctl` key `name`, when the key exists and holds one.
fn sysctl_i32(name: &str) -> Option<i32> {
    let name = CString::new(name).ok()?;
    let mut value: c_int = 0;
    let mut size = size_of::<c_int>();
    // SAFETY: `name` is zero-terminated and lives through the call. The output buffer is `value`, and `size`
    // gives its length. No new value is passed, because newp is null.
    let status = unsafe {
        libc::sysctlbyname(
            name.as_ptr(),
            (&mut value as *mut c_int).cast(),
            &mut size,
            null_mut(),
            0,
        )
    };
    (status == 0 && size == size_of::<c_int>()).then_some(value)
}

/// The string value of the `sysctl` key `name`, without its terminating zero. `None` when the key does not
/// exist or a call fails.
fn sysctl_string(name: &str) -> Option<String> {
    let name = CString::new(name).ok()?;
    let mut size: usize = 0;
    // SAFETY: `name` is zero-terminated and lives through both calls. The first call passes a null buffer, so it
    // only writes the size of the value to `size`. No new value is passed, because newp is null.
    let status = unsafe { libc::sysctlbyname(name.as_ptr(), null_mut(), &mut size, null_mut(), 0) };
    if status != 0 || size == 0 {
        return None;
    }
    let mut buffer = vec![0u8; size];
    // SAFETY: `buffer` is `size` bytes long and the call writes at most that many bytes, setting `size` to the
    // count written. No new value is passed, because newp is null.
    let status = unsafe {
        libc::sysctlbyname(
            name.as_ptr(),
            buffer.as_mut_ptr().cast(),
            &mut size,
            null_mut(),
            0,
        )
    };
    if status != 0 {
        return None;
    }
    buffer.truncate(size);
    let end = buffer
        .iter()
        .position(|&byte| byte == 0)
        .unwrap_or(buffer.len());
    Some(String::from_utf8_lossy(&buffer[..end]).into_owned())
}

/// Usage of every logical processor since the previous reading (`CPU_CORES`). The previous reading is kept only
/// while the source is requested: `release` drops it, so the next reading is a gap.
#[derive(Debug, Default)]
struct CoreUsage {
    /// The ticks of the last reading, or `None` after a pause.
    previous: Option<Vec<Ticks>>,
}

impl CoreUsage {
    /// Drops the previous reading, so that the next one is a gap.
    fn release(&mut self) {
        self.previous = None;
    }

    /// Turns the ticks of this read into one reading per logical processor. The first reading after a pause,
    /// or after a failed read, has no base, so it is a gap.
    fn observe(&mut self, now: Vec<Ticks>, classes: &[CoreClass]) -> CoreReadings {
        let result = match self.previous.take() {
            None => Vec::new(),
            Some(before) => usage_readings(&before, &now, classes),
        };
        self.previous = Some(now);
        result
    }
}

/// Busy share in percent of one logical processor between two readings. Busy time is kernel plus user minus
/// idle, since kernel time includes idle time. `None` when a counter went backwards or no time passed.
fn usage_percent(before: Ticks, now: Ticks) -> Option<f32> {
    let idle = now.idle.checked_sub(before.idle)?;
    let kernel = now.kernel.checked_sub(before.kernel)?;
    let user = now.user.checked_sub(before.user)?;
    let total = kernel.checked_add(user)?;
    if total == 0 {
        return None;
    }
    let busy = total.saturating_sub(idle);
    Some((100.0 * busy as f64 / total as f64).clamp(0.0, 100.0) as f32)
}

/// One reading per logical processor from two lists of ticks and the classes. A change in the processor count,
/// or a processor with no elapsed time, makes the whole reading a gap.
fn usage_readings(before: &[Ticks], now: &[Ticks], classes: &[CoreClass]) -> CoreReadings {
    if before.len() != now.len() {
        return Vec::new();
    }
    let usage: Option<Vec<f32>> = before
        .iter()
        .zip(now)
        .map(|(old, new)| usage_percent(*old, *new))
        .collect();
    let Some(usage) = usage else {
        return Vec::new();
    };
    usage
        .into_iter()
        .zip(classes)
        .map(|(percent, &class)| CoreReading {
            usage_percent: percent,
            class,
        })
        .collect()
}

/// Reads the CPU counters. Keeps the cumulative counters, the performance split and the previous usage between
/// calls.
#[derive(Debug, Default)]
pub struct CpuSampler {
    /// The cumulative counters of every logical processor.
    counters: Vec<ProcessorCounters>,
    /// The performance levels, read by the first detail or usage read and kept.
    topology: Option<Topology>,
    /// The usage of every logical processor, kept while `CPU_CORES` is requested.
    cores: CoreUsage,
}

impl CpuSampler {
    /// Creates a sampler. Nothing is read until the first call.
    pub fn new() -> Self {
        Self::default()
    }

    /// Reports whether the processor counters can be read. `Err(NoSensor)` when the call fails.
    pub fn probe(&mut self) -> Sampled<()> {
        read_processor_load().map(|_| ()).ok_or(Reason::NoSensor)
    }

    /// Reads the CPU totals and, when `detail` is true, the per-core times and core classes.
    pub fn sample(&mut self, detail: bool) -> Sampled<CpuReading> {
        self.read(detail, false, false).0
    }

    /// Reads the CPU totals, then the per-core detail when `detail` is true and the usage of every logical
    /// processor when `usage` is true. Both use the one call of this tick. The second value is `Some` exactly
    /// when `usage` is true. A failed call is `Err(NoSensor)` in both values. `keep_cores` says that `CPU_CORES` is in
    /// the keep set: a call that does not read the usage then keeps the previous per-processor reading, so that the
    /// next usage read has a base. Nothing is computed for a kept source.
    pub fn read(
        &mut self,
        detail: bool,
        usage: bool,
        keep_cores: bool,
    ) -> (Sampled<CpuReading>, Option<Sampled<CoreReadings>>) {
        self.read_from(read_processor_load(), detail, usage, keep_cores)
    }

    /// `read` on the result of the processor-load call, `None` when the call failed. A failed call drops the
    /// usage base unless `CPU_CORES` is in the keep set (`keep_cores`), as a tick that reads nothing does.
    fn read_from(
        &mut self,
        raw: Option<Vec<[u32; STATES]>>,
        detail: bool,
        usage: bool,
        keep_cores: bool,
    ) -> (Sampled<CpuReading>, Option<Sampled<CoreReadings>>) {
        let Some(raw) = raw else {
            if releases_state(false, keep_cores) {
                self.cores.release();
            }
            return (
                Err(Reason::NoSensor),
                usage.then_some(Err(Reason::NoSensor)),
            );
        };
        advance_counters(&mut self.counters, &raw);
        let processors: Vec<Ticks> = self.counters.iter().map(ticks_of).collect();

        let levels: Vec<CoreLevel> = if detail || usage {
            core_levels(self.topology(), processors.len())
        } else {
            Vec::new()
        };
        let cores: Vec<CoreTimes> = if detail {
            processors
                .iter()
                .zip(&levels)
                .map(|(ticks, level)| CoreTimes {
                    idle_ticks: ticks.idle,
                    busy_ticks: busy_ticks(*ticks),
                    efficiency_class: level.rank,
                })
                .collect()
        } else {
            Vec::new()
        };
        let totals = CpuReading {
            idle_ticks: processors
                .iter()
                .fold(0, |sum, ticks| sum.saturating_add(ticks.idle)),
            kernel_ticks: processors
                .iter()
                .fold(0, |sum, ticks| sum.saturating_add(ticks.kernel)),
            user_ticks: processors
                .iter()
                .fold(0, |sum, ticks| sum.saturating_add(ticks.user)),
            cores,
            frequency_mhz: None,
            max_frequency_mhz: None,
            class_frequency_mhz: Vec::new(),
        };
        let usage_reading = if usage {
            let classes: Vec<CoreClass> = levels.iter().map(|level| level.class).collect();
            Some(Ok(self.cores.observe(processors, &classes)))
        } else {
            if releases_state(usage, keep_cores) {
                self.cores.release();
            }
            None
        };
        (Ok(totals), usage_reading)
    }

    /// Drops the previous per-processor usage, so that the next `CPU_CORES` reading is a gap. Called by a tick that
    /// reads no CPU source and does not keep `CPU_CORES`, and by a pause.
    pub fn release_cores(&mut self) {
        self.cores.release();
    }

    /// The performance levels for the CPU clock grouping: `(rank, logical processors)` of each level from the
    /// lowest rank up, and the rank of the performance class. Call it after a read, which sets the processor
    /// count.
    pub(super) fn clock_layout(&mut self) -> (Vec<(u8, usize)>, u8) {
        let total = self.counters.len();
        let layout = clock_layout_of(self.topology(), total);
        (layout.levels, layout.top_rank)
    }

    /// The performance levels, read by the first call that needs them.
    fn topology(&mut self) -> &Topology {
        self.topology.get_or_insert_with(read_topology)
    }
}

#[cfg(test)]
mod tests {
    use std::time::Duration;

    use super::*;

    const P: CoreClass = CoreClass::Performance;
    const E: CoreClass = CoreClass::Efficiency;
    const S: CoreClass = CoreClass::Super;

    fn times(idle: u64, kernel: u64, user: u64) -> Ticks {
        Ticks { idle, kernel, user }
    }

    /// Counters of one processor after one raw read, in the order user, system, idle, nice.
    fn counters_from(raw: [u32; STATES]) -> ProcessorCounters {
        let mut counters = ProcessorCounters::default();
        for (counter, value) in counters.iter_mut().zip(raw) {
            *counter = counter.advance(value);
        }
        counters
    }

    #[test]
    fn a_counter_starts_at_its_raw_value() {
        let counter = Counter::default().advance(7);
        assert_eq!(counter.total, 7);
    }

    #[test]
    fn a_counter_adds_the_difference_across_the_32_bit_wrap() {
        // From 2^32 - 6 to 10 is 16 ticks, not a negative change.
        let first = Counter::default().advance(u32::MAX - 5);
        let second = first.advance(10);
        assert_eq!(second.total, u64::from(u32::MAX - 5) + 16);
    }

    #[test]
    fn the_total_of_a_counter_never_goes_down() {
        let raw = [10u32, 4_000_000_000, u32::MAX - 1, 3, 100];
        let mut counter = Counter::default();
        let mut last_total = 0;
        for value in raw {
            counter = counter.advance(value);
            assert!(
                counter.total > last_total,
                "{} after {last_total}",
                counter.total
            );
            last_total = counter.total;
        }
        // The wrap from u32::MAX - 1 to 3 adds 5 and the step to 100 adds 97.
        assert_eq!(last_total, 4_294_967_396);
    }

    #[test]
    fn raw_values_are_grouped_per_processor_and_read_as_unsigned() {
        let words: [libc::integer_t; 8] = [1, 2, 3, 4, -1, 0, 0, 7];
        assert_eq!(
            records_from_words(&words, 2),
            Some(vec![[1, 2, 3, 4], [u32::MAX, 0, 0, 7]])
        );
    }

    #[test]
    fn a_short_array_is_rejected() {
        let words: [libc::integer_t; 8] = [0; 8];
        assert_eq!(records_from_words(&words, 3), None);
    }

    #[test]
    fn the_ticks_count_nice_as_user_and_idle_inside_kernel() {
        // user 10, system 20, idle 30, nice 5.
        let ticks = ticks_of(&counters_from([10, 20, 30, 5]));
        assert_eq!(ticks, times(30, 50, 15));
    }

    #[test]
    fn busy_ticks_are_user_plus_system() {
        // System time is kernel minus idle: 300 - 100 = 200, plus user 50.
        assert_eq!(busy_ticks(times(100, 300, 50)), 250);
        assert_eq!(
            busy_ticks(times(500, 300, 50)),
            50,
            "no negative system time"
        );
    }

    /// A raw level with a known name and a logical processor count.
    fn named(name: &str, logical: usize) -> RawLevel {
        (Some(name.to_owned()), Some(logical))
    }

    /// The expected levels of consecutive processors, from `(rank, class, count)` runs in processor-number order.
    fn expected(runs: &[(u8, CoreClass, usize)]) -> Vec<CoreLevel> {
        runs.iter()
            .flat_map(|&(rank, class, count)| (0..count).map(move |_| CoreLevel { rank, class }))
            .collect()
    }

    /// The rank and class of every logical processor of the machine that `raw` describes.
    fn levels_of(raw: &[RawLevel], total: usize) -> Vec<CoreLevel> {
        core_levels(&topology_from_raw(raw), total)
    }

    #[test]
    fn the_clock_layout_lists_the_levels_from_the_lowest_rank() {
        let raw = [named("Super", 6), named("Performance", 12)];
        assert_eq!(
            clock_layout_of(&topology_from_raw(&raw), 18),
            ClockLayout {
                levels: vec![(0, 12), (1, 6)],
                top_rank: 1,
            }
        );
        let three = [
            named("Super", 2),
            named("Performance", 4),
            named("Efficiency", 6),
        ];
        assert_eq!(
            clock_layout_of(&topology_from_raw(&three), 12),
            ClockLayout {
                levels: vec![(0, 6), (1, 4), (2, 2)],
                top_rank: 2,
            }
        );
    }

    #[test]
    fn a_symmetric_machine_has_no_levels_and_the_symmetric_rank_as_the_top() {
        let symmetric = ClockLayout {
            levels: Vec::new(),
            top_rank: SYMMETRIC.rank,
        };
        assert_eq!(clock_layout_of(&Topology::default(), 8), symmetric);
        // A split that does not add up to the processor count is symmetric too, as `core_levels` has it.
        let raw = [named("Performance", 4), named("Efficiency", 2)];
        assert_eq!(clock_layout_of(&topology_from_raw(&raw), 8), symmetric);
    }

    #[test]
    fn m1_efficiency_processors_come_first() {
        let raw = [named("Performance", 4), named("Efficiency", 4)];
        assert_eq!(
            levels_of(&raw, 8),
            expected(&[(0, E, 4), (1, P, 4)]),
            "indexes 0 to 3 are efficiency"
        );
    }

    #[test]
    fn m5_pro_performance_processors_come_before_the_super_ones() {
        let raw = [named("Super", 6), named("Performance", 12)];
        assert_eq!(
            levels_of(&raw, 18),
            expected(&[(0, P, 12), (1, S, 6)]),
            "12 performance processors, then 6 super"
        );
    }

    #[test]
    fn m5_base_has_super_and_efficiency() {
        let raw = [named("Super", 4), named("Efficiency", 6)];
        assert_eq!(levels_of(&raw, 10), expected(&[(0, E, 6), (1, S, 4)]),);
    }

    #[test]
    fn m6_has_three_classes_in_level_order() {
        let raw = [
            named("Super", 2),
            named("Performance", 4),
            named("Efficiency", 6),
        ];
        assert_eq!(
            levels_of(&raw, 12),
            expected(&[(0, E, 6), (1, P, 4), (2, S, 2)]),
            "efficiency 0 to 5, performance 6 to 9, super 10 and 11"
        );
    }

    #[test]
    fn a_binned_m6_keeps_the_level_order() {
        let raw = [
            named("Super", 2),
            named("Performance", 3),
            named("Efficiency", 5),
        ];
        assert_eq!(
            levels_of(&raw, 10),
            expected(&[(0, E, 5), (1, P, 3), (2, S, 2)])
        );
    }

    #[test]
    fn a_symmetric_machine_is_performance_at_rank_one() {
        assert_eq!(topology_from_raw(&[]), Topology::default());
        assert_eq!(levels_of(&[], 8), expected(&[(1, P, 8)]));
        assert_eq!(
            levels_of(&[named("Performance", 8)], 8),
            expected(&[(1, P, 8)]),
            "one level is symmetric"
        );
    }

    #[test]
    fn a_split_that_does_not_add_up_is_symmetric() {
        let raw = [named("Performance", 6), named("Efficiency", 4)];
        assert_eq!(levels_of(&raw, 12), expected(&[(1, P, 12)]));
    }

    #[test]
    fn a_failed_count_read_is_symmetric() {
        let raw = [
            named("Performance", 4),
            (Some("Efficiency".to_owned()), None),
        ];
        assert_eq!(topology_from_raw(&raw), Topology::default());
        assert_eq!(levels_of(&raw, 8), expected(&[(1, P, 8)]));
    }

    #[test]
    fn unknown_names_take_the_position_on_two_levels() {
        let raw = [named("Mystery", 4), named("Other", 4)];
        assert_eq!(
            levels_of(&raw, 8),
            expected(&[(0, E, 4), (1, P, 4)]),
            "level 0 is performance, the last level is efficiency"
        );
    }

    #[test]
    fn unknown_names_take_the_position_on_three_levels() {
        let raw = [(None, Some(2)), named("Odd", 3), named("Strange", 5)];
        assert_eq!(
            levels_of(&raw, 10),
            expected(&[(0, E, 5), (1, P, 3), (2, S, 2)])
        );
    }

    #[test]
    fn other_counts_put_only_the_top_level_at_performance() {
        let raw = [
            named("Unknown", 2),
            named("Unknown", 2),
            named("Unknown", 2),
            named("Unknown", 2),
        ];
        assert_eq!(
            levels_of(&raw, 8),
            expected(&[(0, E, 2), (1, E, 2), (2, E, 2), (3, P, 2)])
        );
    }

    #[test]
    fn a_known_name_wins_over_the_position() {
        // Level 0 is named Super. Level 1 has no readable name, so it takes Efficiency by position.
        let raw = [named("Super", 4), (None, Some(4))];
        assert_eq!(levels_of(&raw, 8), expected(&[(0, E, 4), (1, S, 4)]));
    }

    #[test]
    fn a_missing_sysctl_key_reads_as_none() {
        assert_eq!(sysctl_string("vitalis.no.such.key"), None);
    }

    #[test]
    fn usage_is_the_busy_share_of_the_change() {
        // Kernel time includes idle: the change is idle 50, kernel 100 and user 50, so busy is 100 of 150.
        let usage = usage_percent(times(100, 300, 50), times(150, 400, 100)).expect("time passed");
        assert!((usage - 66.666_67).abs() < 0.001, "{usage}");
    }

    #[test]
    fn an_idle_processor_is_zero_and_a_busy_one_is_full() {
        let before = times(0, 0, 0);
        assert_eq!(usage_percent(before, times(100, 100, 0)), Some(0.0));
        assert_eq!(usage_percent(before, times(0, 100, 0)), Some(100.0));
    }

    #[test]
    fn usage_is_none_without_elapsed_time_or_when_a_counter_went_backwards() {
        let before = times(100, 300, 50);
        assert_eq!(usage_percent(before, before), None, "no time passed");
        assert_eq!(
            usage_percent(before, times(90, 400, 100)),
            None,
            "idle went backwards"
        );
    }

    #[test]
    fn usage_clamps_at_zero_when_idle_grew_more_than_the_total() {
        assert_eq!(usage_percent(times(0, 0, 0), times(200, 100, 0)), Some(0.0));
    }

    #[test]
    fn the_first_reading_is_a_gap_and_the_next_one_has_usage() {
        let mut usage = CoreUsage::default();
        let first = usage.observe(vec![times(0, 0, 0), times(0, 0, 0)], &[P, E]);
        assert_eq!(first, Vec::new(), "no earlier reading: a gap");

        let second = usage.observe(vec![times(0, 100, 0), times(50, 100, 0)], &[P, E]);
        assert_eq!(
            second,
            vec![
                CoreReading {
                    usage_percent: 100.0,
                    class: P
                },
                CoreReading {
                    usage_percent: 50.0,
                    class: E
                },
            ]
        );
    }

    #[test]
    fn releasing_the_usage_makes_the_next_reading_a_gap() {
        let mut usage = CoreUsage::default();
        let _ = usage.observe(vec![times(0, 0, 0)], &[P]);
        let _ = usage.observe(vec![times(0, 100, 0)], &[P]);
        usage.release();
        assert_eq!(usage.observe(vec![times(0, 200, 0)], &[P]), Vec::new());
    }

    #[test]
    fn a_change_in_the_processor_count_is_a_gap() {
        let mut usage = CoreUsage::default();
        let _ = usage.observe(vec![times(0, 0, 0), times(0, 0, 0)], &[P, E]);
        let changed = usage.observe(
            vec![times(0, 1, 0), times(0, 1, 0), times(0, 1, 0)],
            &[P, E],
        );
        assert_eq!(changed, Vec::new());
    }

    /// One real pass over the processor counters: the totals, the per-core detail and the usage.
    #[test]
    fn live_counters_report_plausible_values() {
        let mut sampler = CpuSampler::new();
        assert_eq!(sampler.probe(), Ok(()));

        let (first, first_usage) = sampler.read(true, true, false);
        let first = first.expect("processor counters");
        assert!(first.idle_ticks + first.kernel_ticks > 0);
        assert!(!first.cores.is_empty(), "one entry per logical processor");
        assert_eq!(first.frequency_mhz, None);
        assert_eq!(first.max_frequency_mhz, None);
        assert_eq!(
            first_usage,
            Some(Ok(Vec::new())),
            "the first usage is a gap"
        );

        std::thread::sleep(Duration::from_millis(200));
        let (second, second_usage) = sampler.read(false, true, false);
        let second = second.expect("processor counters");
        assert!(second.cores.is_empty(), "no detail was asked");
        assert!(
            second.kernel_ticks >= first.kernel_ticks,
            "totals never go down"
        );
        let usage = second_usage
            .expect("usage was asked")
            .expect("usage after a gap");
        assert_eq!(usage.len(), first.cores.len());
        assert!(usage
            .iter()
            .all(|core| (0.0..=100.0).contains(&core.usage_percent)));

        let (plain, plain_usage) = sampler.read(false, false, false);
        assert!(plain.expect("processor counters").cores.is_empty());
        assert_eq!(plain_usage, None);
    }

    /// A failed processor-load call keeps the usage base while `CPU_CORES` is kept, and drops it otherwise.
    #[test]
    fn a_failed_load_read_respects_the_cores_keep() {
        let raw = |busy: u32| vec![[busy, 0, 100, 0]; 2];
        let mut sampler = CpuSampler::new();
        let _ = sampler.read_from(Some(raw(10)), false, true, false);
        assert!(sampler.cores.previous.is_some(), "the base is taken");

        let (totals, usage) = sampler.read_from(None, false, false, true);
        assert_eq!(totals, Err(Reason::NoSensor));
        assert_eq!(usage, None);
        assert!(
            sampler.cores.previous.is_some(),
            "a kept source keeps its base"
        );

        let (_, usage) = sampler.read_from(None, false, true, false);
        assert_eq!(usage, Some(Err(Reason::NoSensor)));
        assert!(
            sampler.cores.previous.is_none(),
            "an unkept source drops it"
        );
    }

    /// A call that keeps `CPU_CORES` without reading it leaves the base, so the next read has usage. A call that
    /// neither reads nor keeps it drops the base, so the next read is a gap.
    #[test]
    fn a_kept_usage_has_a_value_at_the_next_read() {
        let mut sampler = CpuSampler::new();
        let (_, first) = sampler.read(false, true, false);
        assert_eq!(first, Some(Ok(Vec::new())), "the first usage is a gap");

        let (_, kept) = sampler.read(false, false, true);
        assert_eq!(kept, None, "a kept source is not read");
        std::thread::sleep(Duration::from_millis(100));
        let (_, after_keep) = sampler.read(false, true, false);
        let after_keep = after_keep
            .expect("usage was asked")
            .expect("usage after a keep");
        assert!(!after_keep.is_empty(), "the kept base gives a value");

        let (_, dropped) = sampler.read(false, false, false);
        assert_eq!(dropped, None);
        let (_, after_drop) = sampler.read(false, true, false);
        assert_eq!(
            after_drop,
            Some(Ok(Vec::new())),
            "a released base makes the next reading a gap"
        );
    }
}
