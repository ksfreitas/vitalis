//! Process list and per-process resource counters for the open panel on macOS (phase M1, task T124).
//!
//! `proc_listpids` lists every process, and `proc_pid_rusage` with `RUSAGE_INFO_V4` gives the
//! cumulative CPU time, the physical footprint and the disk I/O bytes of each one, without elevation.
//! A process that the system does not let this user query is skipped. CPU share and disk I/O rate are
//! differences between two calls, kept per pid together with the process start time, so a reused pid
//! starts without history. CPU time arrives in mach absolute-time units; [`ProcessSampler::new`] reads
//! the timebase once and the conversion uses it. Names are read only for the rows that are returned.
//! The GPU share comes from the IORegistry (`gpu_clients.rs`): the cumulative GPU time of each pid,
//! read once per call and only on a machine with an Apple GPU. It is a difference between two calls,
//! like the CPU share, over the same elapsed time, and the GPU is one device, so a row with a share is
//! on slot 0. A process that used no GPU time in the window, or has no earlier reading, has no share.
//! [`ProcessSampler::release`] drops the history when the panel closes, and the sampler does the same
//! on drop. The first call after `new` or `release` has nothing to compare with, but the memory ranking
//! needs no earlier call: it returns the rows with their real memory, and the CPU share and the disk
//! rate as NaN ("not known yet"). The panel lists those rows after the rows that have a number, with no
//! value, for that one tick, instead of showing a false 0.

use std::collections::HashMap;
use std::mem::size_of;
use std::num::NonZeroUsize;

use libc::{c_int, c_void, pid_t};

use super::gpu_clients::{gpu_share, GpuClients};
use crate::{ProcessReading, ProcessUsage, Sampled, MAX_PROCESS_ROWS};

/// The `type` argument of `proc_listpids` that lists every process (`PROC_ALL_PIDS` in `sys/proc_info.h`).
const PROC_ALL_PIDS: u32 = 1;
/// Spare pid slots added to the size the kernel reports, for processes started in between.
const PID_SLACK: usize = 64;
/// Attempts at the pid list before it is reported as unreadable, when the list keeps growing.
const MAX_LIST_ATTEMPTS: usize = 4;
/// Bytes for a process name from `proc_name`, which gives at most twice `MAXCOMLEN`.
const NAME_BYTES: usize = 256;
/// Bytes for a path from `proc_pidpath` (`PROC_PIDPATHINFO_MAXSIZE` in `sys/proc_info.h`).
const PATH_BYTES: usize = 4096;
/// Nanoseconds in a millisecond.
const NS_PER_MS: u64 = 1_000_000;

/// Mach absolute time units to nanoseconds: `nanoseconds = ticks * numer / denom`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct Timebase {
    numer: u32,
    denom: u32,
}

/// One process as `proc_pid_rusage` reports it, before rates are computed.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct Counters {
    /// Process start time in mach absolute-time units. Together with the pid it identifies one process.
    start_ticks: u64,
    /// User plus system time since the process started, in mach absolute-time units.
    cpu_ticks: u64,
    /// Physical memory footprint in bytes.
    memory_bytes: u64,
    /// Disk bytes read plus disk bytes written since the process started.
    io_bytes: u64,
}

/// What the previous call kept about a process.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct Snapshot {
    start_ticks: u64,
    /// Cumulative CPU time in nanoseconds.
    cpu_ns: u64,
    /// Cumulative disk bytes read plus written.
    io_bytes: u64,
}

/// A process with the values of this call. The rankings and the output are built from these.
#[derive(Debug, Clone, PartialEq)]
struct Row {
    pid: u32,
    memory_bytes: u64,
    cpu_pct: f32,
    io_bytes_per_s: f64,
    /// GPU share in percent of the GPU; 0 when the process has none.
    gpu_pct: f32,
}

/// Reads the process list and keeps what the rates need.
///
/// Create it when a panel that shows processes opens, call [`ProcessSampler::sample`] on each tick,
/// and call [`ProcessSampler::release`] when the panel closes. Dropping the sampler releases the same
/// memory. A call after `release` starts from no history: it returns the memory rows, and the CPU
/// share and the I/O rate of each are NaN until the next call.
pub struct ProcessSampler {
    /// Logical processors. The CPU share is taken over this many processors.
    cpus: usize,
    /// Mach absolute time to nanoseconds, read once in [`ProcessSampler::new`].
    timebase: Timebase,
    /// The pid list, reused between calls. `release` frees it.
    pids: Vec<pid_t>,
    /// The previous call's processes, by pid.
    previous: HashMap<u32, Snapshot>,
    /// Monotonic time of the previous call, in milliseconds.
    previous_ms: Option<u64>,
    /// Reads the cumulative GPU time of each pid. It holds the accelerator handle, freed by `release`.
    gpu: GpuClients,
    /// The previous call's cumulative GPU nanoseconds, by pid.
    gpu_previous: HashMap<u32, u64>,
    /// Rows each ranking keeps: the `process_rows` setting, see [`ProcessSampler::set_rows`].
    rows: usize,
}

impl ProcessSampler {
    /// Creates a sampler with no buffers and no history. It keeps the largest number of rows until the
    /// setting says otherwise.
    pub fn new() -> ProcessSampler {
        ProcessSampler {
            cpus: std::thread::available_parallelism().map_or(1, NonZeroUsize::get),
            timebase: Timebase::read(),
            pids: Vec::new(),
            previous: HashMap::new(),
            previous_ms: None,
            gpu: GpuClients::default(),
            gpu_previous: HashMap::new(),
            rows: MAX_PROCESS_ROWS,
        }
    }

    /// Sets how many rows each ranking keeps, between 1 and [`MAX_PROCESS_ROWS`]. The next call uses it.
    pub fn set_rows(&mut self, rows: usize) {
        self.rows = rows.clamp(1, MAX_PROCESS_ROWS);
    }

    /// How many rows each ranking keeps. For the tests of the parent module.
    #[cfg(test)]
    pub(super) fn rows(&self) -> usize {
        self.rows
    }

    /// Reads the processes and returns the top `rows` by CPU, memory, I/O or GPU (see [`rank_union`]).
    ///
    /// `now_mono_ms` is the shell's monotonic clock. The first call after `new` or `release` stores the
    /// counters and returns the memory ranking, with `cpu_pct` and `io_bytes_per_s` as NaN because
    /// nothing is yet to compare with (a new process in a later call reads 0). A failed pid list
    /// gives an empty reading and keeps the history: no `Reason` describes it, and the call does not fail.
    pub fn sample(&mut self, now_mono_ms: u64) -> Sampled<ProcessReading> {
        if !list_pids(&mut self.pids) {
            return Ok(ProcessReading { top: Vec::new() });
        }
        let elapsed_ms = self
            .previous_ms
            .map(|previous| now_mono_ms.saturating_sub(previous));
        let elapsed_ns = elapsed_ms.unwrap_or(0).saturating_mul(NS_PER_MS);
        // One registry read per call; empty without an Apple accelerator.
        let gpu_totals = self.gpu.read().unwrap_or_default();
        let mut rows = Vec::with_capacity(self.pids.len());
        let mut snapshot = HashMap::with_capacity(self.pids.len());
        for &raw_pid in &self.pids {
            // Pid 0 is the kernel; a negative value is not a process.
            let pid = match u32::try_from(raw_pid) {
                Ok(pid) if pid > 0 => pid,
                _ => continue,
            };
            let Some(counters) = query_counters(raw_pid) else {
                continue;
            };
            let cpu_ns = mach_ticks_to_ns(counters.cpu_ticks, self.timebase);
            let (cpu_pct, io_bytes_per_s, gpu_pct) =
                match same_process_previous(&self.previous, pid, counters.start_ticks) {
                    Some(old) => (
                        cpu_percent(old.cpu_ns, cpu_ns, elapsed_ns, self.cpus),
                        io_rate(old.io_bytes, counters.io_bytes, elapsed_ms.unwrap_or(0)),
                        gpu_totals
                            .get(&pid)
                            .and_then(|&total| {
                                gpu_share(self.gpu_previous.get(&pid).copied(), total, elapsed_ns)
                            })
                            .unwrap_or(0.0),
                    ),
                    None => {
                        let (cpu_pct, io_bytes_per_s) = fresh_rates(self.previous_ms.is_some());
                        (cpu_pct, io_bytes_per_s, 0.0)
                    }
                };
            snapshot.insert(
                pid,
                Snapshot {
                    start_ticks: counters.start_ticks,
                    cpu_ns,
                    io_bytes: counters.io_bytes,
                },
            );
            rows.push(Row {
                pid,
                memory_bytes: counters.memory_bytes,
                cpu_pct,
                io_bytes_per_s,
                gpu_pct,
            });
        }

        // Names are read for the rows that are returned only.
        let top: Vec<ProcessUsage> = rank_union(&rows, self.rows)
            .into_iter()
            .filter_map(|index| rows.get(index))
            .map(|row| ProcessUsage {
                pid: row.pid,
                name: process_name(row.pid),
                cpu_pct: row.cpu_pct,
                memory_bytes: row.memory_bytes,
                io_bytes_per_s: row.io_bytes_per_s,
                // The Apple GPU is one device, so a share is always on slot 0.
                gpu_pct: (row.gpu_pct > 0.0).then_some(row.gpu_pct),
                gpu_slot: (row.gpu_pct > 0.0).then_some(0),
            })
            .collect();
        // The snapshot holds only the processes seen in this call, so the history is pruned here.
        self.previous = snapshot;
        self.previous_ms = Some(now_mono_ms);
        self.gpu_previous = gpu_totals;
        Ok(ProcessReading { top })
    }

    /// Frees the pid list, the history and the GPU reader. The next call starts afresh: it has the memory
    /// rows, and the CPU share and the I/O rate are not known until the call after it.
    pub fn release(&mut self) {
        self.pids = Vec::new();
        self.previous = HashMap::new();
        self.previous_ms = None;
        self.gpu.release();
        self.gpu_previous = HashMap::new();
    }
}

impl Default for ProcessSampler {
    fn default() -> Self {
        ProcessSampler::new()
    }
}

impl Drop for ProcessSampler {
    fn drop(&mut self) {
        self.release();
    }
}

impl Timebase {
    /// Reads the mach timebase. A failed call falls back to 1 to 1.
    fn read() -> Timebase {
        let mut info = mach2::mach_time::mach_timebase_info { numer: 1, denom: 1 };
        // SAFETY: `info` is a live, writable struct with the layout that `mach_timebase_info` expects.
        let status = unsafe { mach2::mach_time::mach_timebase_info(&mut info) };
        if status == mach2::kern_return::KERN_SUCCESS {
            Timebase {
                numer: info.numer,
                denom: info.denom,
            }
        } else {
            Timebase { numer: 1, denom: 1 }
        }
    }
}

/// Fills `buffer` with the pids of every process. Returns false when the list cannot be read.
fn list_pids(buffer: &mut Vec<pid_t>) -> bool {
    let entry = size_of::<pid_t>();
    // SAFETY: a null buffer with a size of 0 asks only for the size; nothing is written.
    let needed = unsafe { libc::proc_listpids(PROC_ALL_PIDS, 0, std::ptr::null_mut(), 0) };
    let Ok(needed) = usize::try_from(needed) else {
        return false;
    };
    let mut slots = needed / entry + PID_SLACK;
    for _ in 0..MAX_LIST_ATTEMPTS {
        buffer.resize(slots, 0);
        let Ok(bytes) = c_int::try_from(slots * entry) else {
            return false;
        };
        // SAFETY: `buffer` holds `slots` pids, which is `bytes` writable bytes, and the call writes at
        // most `bytes` bytes into it.
        let filled = unsafe {
            libc::proc_listpids(
                PROC_ALL_PIDS,
                0,
                buffer.as_mut_ptr().cast::<c_void>(),
                bytes,
            )
        };
        let Ok(filled) = usize::try_from(filled) else {
            return false;
        };
        if filled < slots * entry {
            buffer.truncate(filled / entry);
            return true;
        }
        // The buffer was full, so processes may be missing: try a larger one.
        slots = slots.saturating_mul(2);
    }
    false
}

/// The counters of one process, or `None` when the system does not let this user query it.
fn query_counters(pid: pid_t) -> Option<Counters> {
    // SAFETY: an all-zero `rusage_info_v4` is valid, since it holds only integers and a byte array.
    let mut info: libc::rusage_info_v4 = unsafe { std::mem::zeroed() };
    // SAFETY: `info` is a live, writable struct of the flavor's size, and the kernel writes at most that
    // size. The cast gives the C prototype's `rusage_info_t *`, the same way Apple's own callers pass it.
    let status = unsafe {
        libc::proc_pid_rusage(
            pid,
            libc::RUSAGE_INFO_V4,
            (&mut info as *mut libc::rusage_info_v4).cast(),
        )
    };
    if status != 0 {
        return None;
    }
    Some(Counters {
        start_ticks: info.ri_proc_start_abstime,
        cpu_ticks: info.ri_user_time.saturating_add(info.ri_system_time),
        memory_bytes: info.ri_phys_footprint,
        io_bytes: info
            .ri_diskio_bytesread
            .saturating_add(info.ri_diskio_byteswritten),
    })
}

/// The name of a process: `proc_name`, else the file name from `proc_pidpath`, else the pid as text.
fn process_name(pid: u32) -> String {
    let mut name = [0u8; NAME_BYTES];
    // SAFETY: `name` is a writable array of `NAME_BYTES` bytes, and the call writes at most that many.
    let length =
        unsafe { libc::proc_name(pid as pid_t, name.as_mut_ptr().cast(), NAME_BYTES as u32) };
    if let Some(text) = name_text(&name, length) {
        return text;
    }
    let mut path = [0u8; PATH_BYTES];
    // SAFETY: `path` is a writable array of `PATH_BYTES` bytes, the size `proc_pidpath` documents.
    let length =
        unsafe { libc::proc_pidpath(pid as pid_t, path.as_mut_ptr().cast(), PATH_BYTES as u32) };
    if let Some(text) = name_text(&path, length) {
        let file = file_name(&text);
        if !file.is_empty() {
            return file.to_owned();
        }
    }
    pid.to_string()
}

// -------------------------------------------------------------------------------------------------
// Pure helpers. Each one is covered by a test in `tests`.
// -------------------------------------------------------------------------------------------------

/// Nanoseconds of a mach absolute-time count. Computed in 128 bits and saturated, so a large count
/// cannot overflow, and a zero denominator counts as 1.
fn mach_ticks_to_ns(ticks: u64, timebase: Timebase) -> u64 {
    let denom = u128::from(timebase.denom.max(1));
    let ns = u128::from(ticks) * u128::from(timebase.numer) / denom;
    u64::try_from(ns).unwrap_or(u64::MAX)
}

/// CPU share in percent of all logical processors, from two cumulative counters in nanoseconds.
/// Zero when no time passed, when the counter went backward, or without processors.
fn cpu_percent(previous_ns: u64, current_ns: u64, elapsed_ns: u64, cpus: usize) -> f32 {
    let used = current_ns.saturating_sub(previous_ns);
    share_percent(used, elapsed_ns as f64 * cpus as f64)
}

/// The CPU share and the I/O rate of a process that has no earlier reading. On the first call after
/// `new` or `release` (`has_history` false) nothing is known, so both are NaN and the panel lists the
/// row after the rows with a number, with no value, for that tick. A process that appears in a later call (a new
/// process, or a reused pid) reads 0, as before.
fn fresh_rates(has_history: bool) -> (f32, f64) {
    if has_history {
        (0.0, 0.0)
    } else {
        (f32::NAN, f64::NAN)
    }
}

/// The part of a window that `used_ns` takes, in percent, clamped to 0..=100. A window of zero or
/// less gives 0.
fn share_percent(used_ns: u64, window_ns: f64) -> f32 {
    if window_ns <= 0.0 {
        return 0.0;
    }
    (used_ns as f64 / window_ns * 100.0).clamp(0.0, 100.0) as f32
}

/// Bytes per second between two cumulative counters. Zero when no time passed or the counter went
/// backward.
fn io_rate(previous_bytes: u64, current_bytes: u64, elapsed_ms: u64) -> f64 {
    if elapsed_ms == 0 {
        return 0.0;
    }
    current_bytes.saturating_sub(previous_bytes) as f64 * 1000.0 / elapsed_ms as f64
}

/// The previous snapshot of a process, when it is the same process. A pid reused by another process
/// has another start time and starts without history.
fn same_process_previous(
    previous: &HashMap<u32, Snapshot>,
    pid: u32,
    start_ticks: u64,
) -> Option<&Snapshot> {
    previous
        .get(&pid)
        .filter(|old| old.start_ticks == start_ticks)
}

/// Indices of the rows that make the reading. Each of the four rankings (CPU, memory, I/O, GPU) takes its
/// top `per_ranking` rows among the rows with a positive value. The top rows of a ranking are picked with a
/// partial selection, so the rows below them are never sorted. The union is deduplicated and ordered by the
/// best position any ranking gives a row, then by pid. It holds at most four times `per_ranking` rows.
fn rank_union(rows: &[Row], per_ranking: usize) -> Vec<usize> {
    let per_ranking = per_ranking.max(1);
    let metrics: [fn(&Row) -> f64; 4] = [
        |row| f64::from(row.cpu_pct),
        |row| row.memory_bytes as f64,
        |row| row.io_bytes_per_s,
        |row| f64::from(row.gpu_pct),
    ];
    // Best (lowest) position of each row over the four rankings.
    let mut best: Vec<Option<usize>> = vec![None; rows.len()];
    for metric in metrics {
        let by_rank = |&a: &usize, &b: &usize| {
            metric(&rows[b])
                .total_cmp(&metric(&rows[a]))
                .then(rows[a].pid.cmp(&rows[b].pid))
        };
        let mut order: Vec<usize> = (0..rows.len())
            .filter(|&index| metric(&rows[index]) > 0.0)
            .collect();
        if order.len() > per_ranking {
            // The best `per_ranking` move to the front, in no order yet; the rest is left unsorted.
            order.select_nth_unstable_by(per_ranking - 1, &by_rank);
            order.truncate(per_ranking);
        }
        order.sort_by(&by_rank);
        for (position, &index) in order.iter().enumerate() {
            let slot = &mut best[index];
            *slot = Some(slot.map_or(position, |old| old.min(position)));
        }
    }
    let mut picked: Vec<(usize, usize)> = best
        .iter()
        .enumerate()
        .filter_map(|(index, position)| position.map(|position| (position, index)))
        .collect();
    picked.sort_by(|a, b| a.0.cmp(&b.0).then(rows[a.1].pid.cmp(&rows[b.1].pid)));
    picked.into_iter().map(|(_, index)| index).collect()
}

/// Text of a C string written into a buffer, when the call reported `length` bytes. A failed or empty
/// call gives `None`.
fn name_text(buffer: &[u8], length: c_int) -> Option<String> {
    let length = usize::try_from(length).ok()?.min(buffer.len());
    let bytes = &buffer[..length];
    let end = bytes
        .iter()
        .position(|&byte| byte == 0)
        .unwrap_or(bytes.len());
    if end == 0 {
        return None;
    }
    Some(String::from_utf8_lossy(&bytes[..end]).into_owned())
}

/// The last component of a path, with `/` as the separator. Empty for a path that ends with `/`.
fn file_name(path: &str) -> &str {
    path.rsplit('/').next().unwrap_or_default()
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::Duration;

    fn assert_close(actual: f32, expected: f32) {
        assert!(
            (actual - expected).abs() < 1e-3,
            "{actual} is not {expected}"
        );
    }

    fn row(pid: u32, cpu_pct: f32, memory_bytes: u64, io_bytes_per_s: f64) -> Row {
        Row {
            pid,
            memory_bytes,
            cpu_pct,
            io_bytes_per_s,
            gpu_pct: 0.0,
        }
    }

    fn gpu_row(pid: u32, gpu_pct: f32) -> Row {
        Row {
            gpu_pct,
            ..row(pid, 0.0, 0, 0.0)
        }
    }

    fn pids_of(rows: &[Row], indices: &[usize]) -> Vec<u32> {
        indices.iter().map(|&index| rows[index].pid).collect()
    }

    // ---- mach time and rates ----------------------------------------------------------------

    #[test]
    fn mach_ticks_convert_with_the_timebase() {
        let apple_silicon = Timebase {
            numer: 125,
            denom: 3,
        };
        assert_eq!(mach_ticks_to_ns(3, apple_silicon), 125);
        assert_eq!(mach_ticks_to_ns(0, apple_silicon), 0);
        let one_to_one = Timebase { numer: 1, denom: 1 };
        assert_eq!(mach_ticks_to_ns(42, one_to_one), 42);
    }

    #[test]
    fn mach_ticks_convert_without_dividing_by_zero_or_overflowing() {
        assert_eq!(mach_ticks_to_ns(10, Timebase { numer: 1, denom: 0 }), 10);
        assert_eq!(
            mach_ticks_to_ns(
                u64::MAX,
                Timebase {
                    numer: 125,
                    denom: 3
                }
            ),
            u64::MAX
        );
    }

    #[test]
    fn cpu_percent_is_the_share_of_all_logical_processors() {
        // One second is 1_000_000_000 ns; four processors give 4_000_000_000 ns of capacity.
        assert_close(cpu_percent(0, 2_000_000_000, 1_000_000_000, 4), 50.0);
        assert_close(
            cpu_percent(1_000_000_000, 5_000_000_000, 1_000_000_000, 4),
            100.0,
        );
        // More than the capacity is clamped to 100.
        assert_close(cpu_percent(0, 8_000_000_000, 1_000_000_000, 4), 100.0);
    }

    #[test]
    fn cpu_percent_is_zero_when_counters_go_backward_or_no_time_passed() {
        assert_close(cpu_percent(500, 100, 1_000_000_000, 4), 0.0);
        assert_close(cpu_percent(0, 2_000_000_000, 0, 4), 0.0);
        assert_close(cpu_percent(0, 2_000_000_000, 1_000_000_000, 0), 0.0);
    }

    #[test]
    fn io_rate_is_bytes_per_second_and_zero_when_counters_go_backward_or_no_time_passed() {
        assert_close(io_rate(1_000, 3_000, 500) as f32, 4_000.0);
        assert_close(io_rate(3_000, 1_000, 500) as f32, 0.0);
        assert_close(io_rate(1_000, 3_000, 0) as f32, 0.0);
    }

    #[test]
    fn same_process_previous_ignores_a_reused_pid() {
        let mut previous = HashMap::new();
        previous.insert(
            7,
            Snapshot {
                start_ticks: 100,
                cpu_ns: 5,
                io_bytes: 9,
            },
        );
        assert_eq!(
            same_process_previous(&previous, 7, 100).map(|old| old.cpu_ns),
            Some(5)
        );
        // The pid 7 now belongs to a process started later: a new process, with no history.
        assert!(same_process_previous(&previous, 7, 200).is_none());
        assert!(same_process_previous(&previous, 8, 100).is_none());
    }

    // ---- ranking and dedup ------------------------------------------------------------------

    #[test]
    fn rank_union_takes_top_eight_per_ranking_and_dedups() {
        // CPU ranks pids 19 down to 12. Memory ranks pids 0 to 7 first. I/O is zero everywhere, so
        // it contributes nothing.
        let rows: Vec<Row> = (0..20u32)
            .map(|pid| row(pid, pid as f32, u64::from(19 - pid) * 1000, 0.0))
            .collect();
        let picked = rank_union(&rows, 8);
        let mut pids = pids_of(&rows, &picked);
        pids.sort_unstable();
        assert_eq!(pids, (0..8).chain(12..20).collect::<Vec<u32>>());
    }

    #[test]
    fn rank_union_lists_a_process_that_leads_several_rankings_once() {
        let rows = vec![row(1, 9.0, 9, 9.0), row(2, 1.0, 1, 1.0)];
        let picked = rank_union(&rows, 8);
        assert_eq!(pids_of(&rows, &picked), vec![1, 2]);
    }

    #[test]
    fn rank_union_orders_by_best_position_and_keeps_every_ranking_top() {
        let mut rows = Vec::new();
        for pid in 0..8u32 {
            rows.push(row(pid, (10 + (8 - pid)) as f32, 0, 0.0));
        }
        for pid in 8..16u32 {
            rows.push(row(pid, 0.0, u64::from(10 + (16 - pid)), 0.0));
        }
        for pid in 16..24u32 {
            rows.push(row(pid, 0.0, 0, f64::from(10 + (24 - pid))));
        }
        // Three disjoint groups of eight, and eight per ranking keeps each whole group. The group
        // leaders have best position 0, so the first three entries are the leaders; then the list
        // goes position by position, by pid. Nothing is cut: the union holds 24 rows.
        let picked = rank_union(&rows, 8);
        assert_eq!(
            pids_of(&rows, &picked),
            vec![
                0, 8, 16, 1, 9, 17, 2, 10, 18, 3, 11, 19, 4, 12, 20, 5, 13, 21, 6, 14, 22, 7, 15,
                23
            ]
        );
    }

    #[test]
    fn rank_union_keeps_only_the_limit_of_each_ranking() {
        // The same three groups with a limit of three: each ranking keeps the first three of its group.
        let mut rows = Vec::new();
        for pid in 0..8u32 {
            rows.push(row(pid, (10 + (8 - pid)) as f32, 0, 0.0));
        }
        for pid in 8..16u32 {
            rows.push(row(pid, 0.0, u64::from(10 + (16 - pid)), 0.0));
        }
        for pid in 16..24u32 {
            rows.push(row(pid, 0.0, 0, f64::from(10 + (24 - pid))));
        }
        let picked = rank_union(&rows, 3);
        assert_eq!(pids_of(&rows, &picked), vec![0, 8, 16, 1, 9, 17, 2, 10, 18]);
    }

    #[test]
    fn rank_union_selects_the_top_of_a_long_list_without_sorting_the_rest() {
        // Two hundred processes with a CPU share of their pid: the top five are 199 to 195, in order.
        let rows: Vec<Row> = (0..200u32)
            .map(|pid| row(pid, pid as f32, 0, 0.0))
            .collect();
        let picked = rank_union(&rows, 5);
        assert_eq!(pids_of(&rows, &picked), vec![199, 198, 197, 196, 195]);
    }

    #[test]
    fn set_rows_keeps_between_one_and_the_maximum() {
        let mut sampler = ProcessSampler::new();
        assert_eq!(
            sampler.rows, MAX_PROCESS_ROWS,
            "the largest bound until the setting says otherwise"
        );
        sampler.set_rows(10);
        assert_eq!(sampler.rows, 10);
        sampler.set_rows(0);
        assert_eq!(sampler.rows, 1);
        sampler.set_rows(500);
        assert_eq!(sampler.rows, MAX_PROCESS_ROWS);
    }

    #[test]
    fn rank_union_keeps_the_top_four_of_each_resource_with_overlap() {
        // CPU leaders are pids 0 to 3, memory leaders 2 to 5 and I/O leaders 4 to 7. The other pids
        // are small positive values, so they fill the places below the leaders in each ranking.
        let rows: Vec<Row> = (0..20u32)
            .map(|pid| {
                let cpu = if pid < 4 { 100.0 - pid as f32 } else { 0.5 };
                let memory = if (2..6).contains(&pid) {
                    1_000 - u64::from(pid)
                } else {
                    1
                };
                let io = if (4..8).contains(&pid) {
                    500.0 - f64::from(pid)
                } else {
                    0.5
                };
                row(pid, cpu, memory, io)
            })
            .collect();
        let picked = pids_of(&rows, &rank_union(&rows, 4));
        assert!(
            picked.len() <= 4 * 4,
            "four rankings of four rows: {picked:?}"
        );
        for leaders in [0u32..4, 2..6, 4..8] {
            for pid in leaders {
                assert!(picked.contains(&pid), "pid {pid} is a top-four leader");
            }
        }
    }

    #[test]
    fn rank_union_ignores_zero_values() {
        let rows = vec![
            row(5, 0.0, 10, 0.0),
            row(6, 0.0, 0, 0.0),
            row(7, 0.0, 0, 0.0),
        ];
        let picked = rank_union(&rows, 8);
        assert_eq!(pids_of(&rows, &picked), vec![5]);
    }

    #[test]
    fn rank_union_lists_a_gpu_heavy_process_with_no_cpu_memory_or_io() {
        // Twenty busy processes fill the CPU, memory and I/O rankings; pid 100 only uses the GPU.
        let mut rows: Vec<Row> = (1..=20u32)
            .map(|pid| {
                row(
                    pid,
                    pid as f32,
                    u64::from(pid) * 1000,
                    f64::from(pid) * 10.0,
                )
            })
            .collect();
        rows.push(gpu_row(100, 80.0));
        let picked = pids_of(&rows, &rank_union(&rows, 8));
        assert!(picked.contains(&100), "{picked:?}");
        assert!(
            picked.len() <= 4 * 8,
            "four rankings of eight rows: {picked:?}"
        );
    }

    #[test]
    fn rank_union_ignores_rows_without_a_gpu_share() {
        let rows = vec![gpu_row(1, 0.0), gpu_row(2, 0.5)];
        assert_eq!(pids_of(&rows, &rank_union(&rows, 8)), vec![2]);
    }

    #[test]
    fn rank_union_keeps_the_top_four_of_all_four_rankings() {
        // Each ranking has four leaders in its own group of pids; the rest have small values.
        let rows: Vec<Row> = (0..40u32)
            .map(|pid| {
                let group = pid / 4;
                let leader = |g: u32| if group == g { 100.0 - pid as f32 } else { 0.5 };
                Row {
                    pid,
                    cpu_pct: leader(0),
                    memory_bytes: leader(1) as u64 * 10,
                    io_bytes_per_s: f64::from(leader(2)),
                    gpu_pct: leader(3),
                }
            })
            .collect();
        let picked = pids_of(&rows, &rank_union(&rows, 4));
        assert_eq!(picked.len(), 4 * 4);
        for pid in 0..16u32 {
            assert!(picked.contains(&pid), "pid {pid} leads one ranking");
        }
    }

    // ---- names ------------------------------------------------------------------------------

    #[test]
    fn file_name_keeps_the_last_path_component() {
        assert_eq!(
            file_name("/Applications/Safari.app/Contents/MacOS/Safari"),
            "Safari"
        );
        assert_eq!(file_name("launchd"), "launchd");
        assert_eq!(file_name("/usr/"), "");
    }

    #[test]
    fn name_text_stops_at_the_nul_and_gives_nothing_for_a_failed_call() {
        let buffer = b"Safari\0\0";
        assert_eq!(name_text(buffer, 6), Some("Safari".to_owned()));
        assert_eq!(name_text(buffer, -1), None);
        assert_eq!(name_text(buffer, 0), None);
        assert_eq!(name_text(b"\0\0", 2), None);
    }

    // ---- sampler lifecycle and live reads ---------------------------------------------------

    #[test]
    fn live_timebase_is_positive() {
        let timebase = Timebase::read();
        assert!(timebase.numer > 0 && timebase.denom > 0);
    }

    #[test]
    fn live_pid_list_contains_this_process() {
        let mut pids = Vec::new();
        assert!(list_pids(&mut pids), "the pid list is readable");
        let me = std::process::id() as pid_t;
        assert!(pids.contains(&me));
    }

    #[test]
    fn live_this_process_has_plausible_counters() {
        let me = std::process::id() as pid_t;
        let counters = query_counters(me).expect("this process can be queried");
        assert!(counters.memory_bytes > 0);
        assert!(counters.start_ticks > 0);
        assert!(!process_name(std::process::id()).is_empty());
    }

    /// The rows each ranking keeps in the live tests. The sampler is set to it, so the union of the four rankings
    /// is at most four times this value.
    const TEST_ROWS: usize = 8;

    /// The rows of a call that has nothing to compare with: the memory is real, the two rates are
    /// NaN (not known yet), and no row has a GPU share.
    fn assert_rows_without_rates(top: &[ProcessUsage]) {
        assert!(!top.is_empty(), "the memory ranking needs no earlier call");
        assert!(top.len() <= 4 * TEST_ROWS);
        for process in top {
            assert!(process.memory_bytes > 0, "pid {}", process.pid);
            assert!(process.cpu_pct.is_nan(), "pid {} cpu", process.pid);
            assert!(process.io_bytes_per_s.is_nan(), "pid {} io", process.pid);
            assert_eq!((process.gpu_pct, process.gpu_slot), (None, None));
            assert!(!process.name.is_empty());
        }
        // Largest memory first: the rows come in memory order.
        assert!(
            top.windows(2)
                .all(|pair| pair[0].memory_bytes >= pair[1].memory_bytes),
            "not sorted by memory"
        );
    }

    #[test]
    fn release_makes_the_next_sample_without_rates_but_with_memory_rows() {
        let mut sampler = ProcessSampler::new();
        sampler.set_rows(TEST_ROWS);
        sampler.sample(0).expect("first sample");
        sampler.sample(300).expect("second sample");
        sampler.release();
        assert!(sampler.previous.is_empty());
        assert_eq!(sampler.previous_ms, None);
        let after = sampler.sample(600).expect("sample after release");
        assert_rows_without_rates(&after.top);
        // The call after that one has a history again, so the rates are numbers.
        let next = sampler.sample(900).expect("sample after the gap");
        assert!(next.top.iter().all(|process| process.cpu_pct.is_finite()));
        assert!(next
            .top
            .iter()
            .all(|process| process.io_bytes_per_s.is_finite()));
    }

    #[test]
    fn fresh_rates_are_unknown_on_the_first_call_and_zero_for_a_new_process_later() {
        let (cpu, io) = fresh_rates(false);
        assert!(cpu.is_nan() && io.is_nan());
        assert_eq!(fresh_rates(true), (0.0, 0.0));
    }

    #[test]
    fn rank_union_by_memory_alone_when_the_rates_are_unknown() {
        let unknown = |pid: u32, memory_bytes: u64| Row {
            pid,
            memory_bytes,
            cpu_pct: f32::NAN,
            io_bytes_per_s: f64::NAN,
            gpu_pct: 0.0,
        };
        let rows = vec![unknown(1, 10), unknown(2, 30), unknown(3, 20)];
        assert_eq!(pids_of(&rows, &rank_union(&rows, 8)), vec![2, 3, 1]);
    }

    #[test]
    fn live_two_samples_300_ms_apart_return_processes() {
        let mut sampler = ProcessSampler::new();
        sampler.set_rows(TEST_ROWS);
        let first = sampler.sample(1_000).expect("first sample");
        assert_rows_without_rates(&first.top);
        std::thread::sleep(Duration::from_millis(300));
        let second = sampler.sample(1_300).expect("second sample");
        assert!(!second.top.is_empty(), "no process in the second sample");
        assert!(second.top.len() <= 4 * TEST_ROWS);
        assert!(second.top.iter().any(|process| process.memory_bytes > 0));
    }

    /// A process has a GPU share exactly when it has the GPU slot, the share is a percentage, and
    /// the only slot is 0 (the Apple GPU is one device). Without an Apple GPU no row has a share.
    #[test]
    fn live_gpu_shares_are_percentages_on_slot_zero() {
        let mut sampler = ProcessSampler::new();
        sampler.set_rows(TEST_ROWS);
        sampler.sample(1_000).expect("first sample");
        std::thread::sleep(Duration::from_millis(300));
        let second = sampler.sample(1_300).expect("second sample");
        assert!(second.top.len() <= 4 * TEST_ROWS);
        for process in &second.top {
            match (process.gpu_pct, process.gpu_slot) {
                (Some(pct), Some(slot)) => {
                    assert!((0.0..=100.0).contains(&pct), "{pct} for {}", process.pid);
                    assert!(pct > 0.0, "a zero share is left out");
                    assert_eq!(slot, 0);
                }
                (None, None) => {}
                other => panic!("pid {} has a half GPU share: {other:?}", process.pid),
            }
        }
        if sampler.gpu.accelerator_found() {
            assert!(!sampler.gpu_previous.is_empty() || second.top.is_empty());
        } else {
            assert!(second.top.iter().all(|process| process.gpu_pct.is_none()));
        }
    }

    #[test]
    fn release_drops_the_gpu_history_and_the_accelerator() {
        let mut sampler = ProcessSampler::new();
        sampler.sample(0).expect("first sample");
        sampler.sample(300).expect("second sample");
        sampler.release();
        assert!(sampler.gpu_previous.is_empty());
        assert!(!sampler.gpu.accelerator_found());
    }

    /// Cost of the GPU read per tick, printed for the report. Run with
    /// `cargo test -p vitalis-sensors --release --lib gpu_read_cost -- --ignored --nocapture`.
    #[test]
    #[ignore = "timing run, prints a number"]
    fn gpu_read_cost_per_tick() {
        let mut clients = super::super::gpu_clients::GpuClients::default();
        if clients.read().is_none() {
            println!("no Apple accelerator: nothing to time");
            return;
        }
        let runs = 200u32;
        let began = std::time::Instant::now();
        let mut pids = 0;
        for _ in 0..runs {
            pids = clients.read().map_or(0, |totals| totals.len());
        }
        let per_tick = began.elapsed() / runs;
        println!("GPU read: {per_tick:?} per tick over {runs} ticks, {pids} pids with a client");
        let mut sampler = ProcessSampler::new();
        sampler.sample(0).expect("first sample");
        let began = std::time::Instant::now();
        for tick in 1..=runs {
            sampler.sample(u64::from(tick) * 300).expect("sample");
        }
        println!(
            "whole process sample: {:?} per tick",
            began.elapsed() / runs
        );
    }
}
