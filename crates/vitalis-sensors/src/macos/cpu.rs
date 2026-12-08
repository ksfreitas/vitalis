//! CPU totals, per-core usage and efficiency classes on macOS (task T118).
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
//! Efficiency classes come from `sysctl`: `hw.nperflevels`, `hw.perflevel0.logicalcpu` (performance) and
//! `hw.perflevel1.logicalcpu` (efficiency). Assumption, which this code does not check on hardware: on Apple
//! Silicon the efficiency cores occupy the first `perflevel1` logical processor indexes and the performance
//! cores the rest. A machine with fewer than two performance levels (Intel, or a virtual machine), or a split
//! that does not add up to the processor count, is symmetric: every core is class 1. The split is read once
//! and kept.
//!
//! Frequencies are not read here, so `frequency_mhz` and `max_frequency_mhz` are always `None`. No privilege
//! is needed. The sampler keeps the counters, the split and the previous usage reading, and nothing else.

use std::ffi::{c_int, CString};
use std::mem::size_of;
use std::ptr::null_mut;

use crate::{CoreClass, CoreReading, CoreReadings, CoreTimes, CpuReading, Reason, Sampled};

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

/// The logical processors of the two performance levels. Both are zero on a symmetric machine.
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
struct Topology {
    /// Logical processors of the performance level (`hw.perflevel0.logicalcpu`).
    performance: usize,
    /// Logical processors of the efficiency level (`hw.perflevel1.logicalcpu`).
    efficiency: usize,
}

/// Reads the performance split. A machine with fewer than two performance levels, or a failed read, is
/// symmetric, which is the answer for Intel Macs that have no such keys.
fn read_topology() -> Topology {
    if !sysctl_i32("hw.nperflevels").is_some_and(|levels| levels >= 2) {
        return Topology::default();
    }
    match (
        sysctl_i32("hw.perflevel0.logicalcpu"),
        sysctl_i32("hw.perflevel1.logicalcpu"),
    ) {
        (Some(performance), Some(efficiency)) => Topology {
            performance: usize::try_from(performance).unwrap_or(0),
            efficiency: usize::try_from(efficiency).unwrap_or(0),
        },
        _ => Topology::default(),
    }
}

/// The efficiency class of each logical processor, in processor-number order: 0 for an efficiency core and 1
/// for a performance core. The first `efficiency` indexes are efficiency cores (see the module comment). When
/// the split does not add up to `total`, or there is no efficiency level, every processor is class 1.
fn efficiency_classes(topology: Topology, total: usize) -> Vec<u8> {
    let split = topology.efficiency > 0 && topology.performance + topology.efficiency == total;
    (0..total)
        .map(|index| {
            if split && index < topology.efficiency {
                0
            } else {
                1
            }
        })
        .collect()
}

/// Maps efficiency classes to the classes of the readings: the highest class value is `Performance`, every
/// lower one is `Efficiency`. A machine with one class has only `Performance`.
fn core_classes(classes: &[u8]) -> Vec<CoreClass> {
    let highest = classes.iter().copied().max();
    classes
        .iter()
        .map(|&class| {
            if Some(class) == highest {
                CoreClass::Performance
            } else {
                CoreClass::Efficiency
            }
        })
        .collect()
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
    /// The performance split, read by the first detail or usage read and kept.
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

    /// Reads the CPU totals and, when `detail` is true, the per-core times and efficiency classes.
    pub fn sample(&mut self, detail: bool) -> Sampled<CpuReading> {
        self.read(detail, false).0
    }

    /// Reads the CPU totals, then the per-core detail when `detail` is true and the usage of every logical
    /// processor when `usage` is true. Both use the one call of this tick. The second value is `Some` exactly
    /// when `usage` is true. A failed call is `Err(NoSensor)` in both values.
    pub fn read(
        &mut self,
        detail: bool,
        usage: bool,
    ) -> (Sampled<CpuReading>, Option<Sampled<CoreReadings>>) {
        let Some(raw) = read_processor_load() else {
            self.cores.release();
            return (
                Err(Reason::NoSensor),
                usage.then_some(Err(Reason::NoSensor)),
            );
        };
        advance_counters(&mut self.counters, &raw);
        let processors: Vec<Ticks> = self.counters.iter().map(ticks_of).collect();

        let efficiency: Vec<u8> = if detail || usage {
            efficiency_classes(self.topology(), processors.len())
        } else {
            Vec::new()
        };
        let cores: Vec<CoreTimes> = if detail {
            processors
                .iter()
                .zip(&efficiency)
                .map(|(ticks, &class)| CoreTimes {
                    idle_ticks: ticks.idle,
                    busy_ticks: busy_ticks(*ticks),
                    efficiency_class: class,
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
        };
        let usage_reading = if usage {
            Some(Ok(self
                .cores
                .observe(processors, &core_classes(&efficiency))))
        } else {
            self.cores.release();
            None
        };
        (Ok(totals), usage_reading)
    }

    /// Drops the previous per-processor usage, so that the next `CPU_CORES` reading is a gap.
    pub fn release_cores(&mut self) {
        self.cores.release();
    }

    /// The performance split, read by the first call that needs it.
    fn topology(&mut self) -> Topology {
        *self.topology.get_or_insert_with(read_topology)
    }
}

#[cfg(test)]
mod tests {
    use std::time::Duration;

    use super::*;

    const P: CoreClass = CoreClass::Performance;
    const E: CoreClass = CoreClass::Efficiency;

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

    #[test]
    fn the_first_efficiency_processors_are_class_zero_on_a_split_machine() {
        // Four efficiency processors, then six performance processors.
        let topology = Topology {
            performance: 6,
            efficiency: 4,
        };
        assert_eq!(
            efficiency_classes(topology, 10),
            vec![0, 0, 0, 0, 1, 1, 1, 1, 1, 1]
        );
    }

    #[test]
    fn a_symmetric_or_unmatched_machine_has_only_class_one() {
        assert_eq!(efficiency_classes(Topology::default(), 8), vec![1; 8]);
        let no_efficiency = Topology {
            performance: 8,
            efficiency: 0,
        };
        assert_eq!(efficiency_classes(no_efficiency, 8), vec![1; 8]);
        let unmatched = Topology {
            performance: 6,
            efficiency: 4,
        };
        assert_eq!(efficiency_classes(unmatched, 12), vec![1; 12]);
    }

    #[test]
    fn the_highest_class_is_performance_and_the_others_are_efficiency() {
        assert_eq!(
            core_classes(&[0, 0, 0, 0, 1, 1, 1, 1, 1, 1]),
            vec![E, E, E, E, P, P, P, P, P, P]
        );
        assert_eq!(core_classes(&[1, 1, 1]), vec![P, P, P]);
        assert!(core_classes(&[]).is_empty());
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

        let (first, first_usage) = sampler.read(true, true);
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
        let (second, second_usage) = sampler.read(false, true);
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

        let (plain, plain_usage) = sampler.read(false, false);
        assert!(plain.expect("processor counters").cores.is_empty());
        assert_eq!(plain_usage, None);
    }
}
