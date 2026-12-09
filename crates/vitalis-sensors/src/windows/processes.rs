//! Process list and per-process resource counters (architecture Decision 13, task T061).
//!
//! `NtQuerySystemInformation(SystemProcessInformation)` lists every process in one call without
//! elevation. CPU share and disk I/O rate are differences between two calls, kept per pid together
//! with the creation time, so a reused pid starts without history. Per-process GPU use is queried
//! through `D3DKMTQueryStatistics` for a few candidate processes only, with
//! `PROCESS_QUERY_INFORMATION | PROCESS_VM_READ` (the spike found the limited right does not work);
//! a process that refuses that right shows no GPU value. No process memory is read.
//! [`ProcessSampler::release`] frees the buffers and the history when the panel closes, and the
//! sampler releases them on drop too (FR-018, FR-019, FR-021).

use std::collections::HashMap;
use std::mem::{offset_of, size_of};
use std::num::NonZeroUsize;
use std::ops::Range;

use windows_sys::Wdk::Graphics::Direct3D::{
    D3DKMTQueryStatistics, D3DKMT_QUERYSTATISTICS, D3DKMT_QUERYSTATISTICS_PROCESS_NODE,
};
use windows_sys::Wdk::System::SystemInformation::{
    NtQuerySystemInformation, SystemProcessInformation,
};
use windows_sys::Win32::Foundation::{
    CloseHandle, HANDLE, LUID, STATUS_INFO_LENGTH_MISMATCH, UNICODE_STRING,
};
use windows_sys::Win32::System::Threading::{
    OpenProcess, PROCESS_QUERY_INFORMATION, PROCESS_VM_READ,
};
use windows_sys::Win32::System::WindowsProgramming::SYSTEM_PROCESS_INFORMATION;

use super::gpu::SlotAdapter;
use crate::{ProcessReading, ProcessUsage, Sampled, MAX_PROCESS_ROWS};

/// Entries each ranking (CPU, memory, I/O) keeps at least, before the union is taken. The `process_rows` setting
/// raises it above this value, see [`ranking_caps`].
const MIN_PER_RANKING: usize = 8;
/// Most processes one reading returns at [`MIN_PER_RANKING`] rows: the union of the rankings, see [`ranking_caps`].
const TOP_TOTAL: usize = 16;
/// Rankings in the union: CPU, memory and I/O.
const RANKINGS: usize = 3;
/// Most processes one reading returns above [`MIN_PER_RANKING`] rows. The largest `process_rows` gives 150, so this
/// bound is not reached by the setting itself.
const MAX_TOTAL: usize = 200;
/// Fewest processes that get a GPU query per call. The `process_rows` setting raises the count to the rows listed,
/// up to [`MAX_TOTAL`], see [`gpu_candidates`].
const GPU_CANDIDATES: usize = 8;
/// CPU users taken before the known GPU users. The candidates after the known users are CPU users again.
const GPU_CPU_CANDIDATES: usize = 4;
/// GPU slots reported, as in `GpuInfo::slot` (0 to 3). The slot table comes from the GPU sampler.
const GPU_SLOTS: usize = 4;
/// Nodes read per adapter. No real adapter has this many; the bound limits a bad driver reply.
const MAX_NODES: u32 = 64;
/// Initial size of the process list buffer.
const INITIAL_BUFFER_BYTES: usize = 1 << 20;
/// Extra room added to the size the list asks for, for processes started since the query.
const BUFFER_SLACK_BYTES: usize = 64 << 10;
/// Attempts to read the list before the buffer is judged to keep growing.
const MAX_QUERY_ATTEMPTS: usize = 4;
/// 100 ns units per millisecond.
const HUNDRED_NS_PER_MS: u64 = 10_000;
/// NTSTATUS of a process with no GPU context on an adapter. The spike saw it as
/// STATUS_INVALID_PARAMETER for such processes, so it is read as "no usage", not as a failure.
const STATUS_NO_GPU_CONTEXT: i32 = 0xC000_000D_u32 as i32;
/// Name of the idle process, which is left out of the reading.
const IDLE_PROCESS_NAME: &str = "System Idle Process";

// Offsets into SYSTEM_PROCESS_INFORMATION. windows-sys hides several fields inside Reserved1 and
// Reserved7; their order follows ntexapi.h. The asserts below fail the build if the bindings move
// the fields this file relies on.
const OFF_UNIQUE_PROCESS_ID: usize = offset_of!(SYSTEM_PROCESS_INFORMATION, UniqueProcessId);
const OFF_WORKING_SET_SIZE: usize = offset_of!(SYSTEM_PROCESS_INFORMATION, WorkingSetSize);
const OFF_IMAGE_NAME: usize = offset_of!(SYSTEM_PROCESS_INFORMATION, ImageName);
const OFF_RESERVED1: usize = offset_of!(SYSTEM_PROCESS_INFORMATION, Reserved1);
const OFF_RESERVED7: usize = offset_of!(SYSTEM_PROCESS_INFORMATION, Reserved7);
/// WorkingSetPrivateSize, the first 8 bytes of Reserved1. Task Manager's "Memory (active private
/// working set)" column reads this field.
const OFF_PRIVATE_WORKING_SET: usize = OFF_RESERVED1;
/// CreateTime, after WorkingSetPrivateSize, HardFaultCount, NumberOfThreadsHighWatermark and CycleTime.
const OFF_CREATE_TIME: usize = OFF_RESERVED1 + 24;
/// UserTime, directly after CreateTime.
const OFF_USER_TIME: usize = OFF_RESERVED1 + 32;
/// KernelTime, directly after UserTime.
const OFF_KERNEL_TIME: usize = OFF_RESERVED1 + 40;
/// ReadTransferCount, the 4th of the six 8-byte counters in Reserved7.
const OFF_READ_TRANSFER: usize = OFF_RESERVED7 + 24;
/// WriteTransferCount, the 5th of the six 8-byte counters in Reserved7.
const OFF_WRITE_TRANSFER: usize = OFF_RESERVED7 + 32;
/// UNICODE_STRING.Length inside ImageName.
const OFF_NAME_LENGTH: usize = OFF_IMAGE_NAME + offset_of!(UNICODE_STRING, Length);
/// UNICODE_STRING.Buffer inside ImageName.
const OFF_NAME_BUFFER: usize = OFF_IMAGE_NAME + offset_of!(UNICODE_STRING, Buffer);

const _: () = assert!(OFF_IMAGE_NAME == 56);
const _: () = assert!(OFF_RESERVED7 == 208);
const _: () = assert!(OFF_CREATE_TIME == 32);
const _: () = assert!(OFF_USER_TIME == 40);
const _: () = assert!(OFF_KERNEL_TIME == 48);
const _: () = assert!(size_of::<usize>() == 8);

/// Running time per GPU slot, then per node, in 100 ns units. An empty inner list means the slot
/// gave no reading for that process.
type NodeTimes = Vec<Vec<i64>>;

/// GPU share and slot of one process: `(gpu_pct, gpu_slot)`.
type GpuShare = (Option<f32>, Option<u8>);

/// One process as the list returns it, before rates are computed.
#[derive(Debug, Clone, PartialEq, Eq)]
struct ProcessRecord {
    pid: u32,
    /// Creation time in 100 ns units. Together with the pid it identifies one process.
    create_time: i64,
    /// Where the image path's UTF-16 text lies in the list buffer. The file name is decoded only for a
    /// row that is shown (see [`record_name`]).
    name: Range<usize>,
    working_set: u64,
    private_working_set: u64,
    /// User plus kernel time since the process started, in 100 ns units.
    cpu_ticks: u64,
    /// Read plus write transfer counts since the process started, in bytes.
    io_bytes: u64,
}

/// What the previous call kept about a process.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct Snapshot {
    create_time: i64,
    cpu_ticks: u64,
    io_bytes: u64,
}

/// A process with the values of this call. The rankings and the output are built from these.
#[derive(Debug, Clone, PartialEq)]
struct Row {
    pid: u32,
    create_time: i64,
    /// Span of the image path in the list buffer, as in [`ProcessRecord::name`].
    name: Range<usize>,
    memory_bytes: u64,
    cpu_pct: f32,
    io_bytes_per_s: f64,
}

/// Reads the process list and keeps what the rates need.
///
/// Create it when a panel that shows processes opens, call [`ProcessSampler::sample`] on each tick,
/// and call [`ProcessSampler::release`] when the panel closes. Dropping the sampler releases the same
/// memory. A call after `release` starts from no history, so CPU and I/O read 0 on that call.
pub struct ProcessSampler {
    /// The list buffer, reused between calls. `release` frees it.
    buffer: Vec<u64>,
    /// Logical processors. The CPU share is taken over this many processors.
    cpus: usize,
    /// The previous call's processes, by pid.
    previous: HashMap<u32, Snapshot>,
    /// Monotonic time of the previous call, in milliseconds.
    previous_ms: Option<u64>,
    /// Node running times of the GPU candidates at the previous GPU call, by pid and creation time.
    gpu_previous: HashMap<(u32, i64), NodeTimes>,
    /// Monotonic time of the previous GPU call, in milliseconds.
    gpu_previous_ms: Option<u64>,
    /// Processes that used a GPU at the previous GPU call, with their share, highest share first.
    known_gpu: Vec<(u32, i64, f32)>,
    /// Rows each ranking keeps: the `process_rows` setting, between 1 and [`MAX_PROCESS_ROWS`]. It starts at the
    /// Windows default and is changed by [`ProcessSampler::set_rows`].
    rows: usize,
}

impl ProcessSampler {
    /// Creates a sampler with no buffers and no history, and the Windows default of rows.
    pub fn new() -> ProcessSampler {
        ProcessSampler {
            buffer: Vec::new(),
            cpus: std::thread::available_parallelism().map_or(1, NonZeroUsize::get),
            previous: HashMap::new(),
            previous_ms: None,
            gpu_previous: HashMap::new(),
            gpu_previous_ms: None,
            known_gpu: Vec::new(),
            rows: super::DEFAULT_ROWS,
        }
    }

    /// Reads the processes and returns the top `process_rows` by CPU, memory or I/O, see `rank_union`.
    ///
    /// `with_gpu` adds the per-process GPU share for a few candidates; it costs a few queries per
    /// call, so the shell asks for it only while a panel that shows it is open. `gpu_slots` is the
    /// adapter of each GPU slot from the GPU sampler (`GpuSampler::slot_adapters`), read on the same
    /// tick, so that a process shows under the slot number of the GPU panel; it is used only with
    /// `with_gpu`. `now_mono_ms` is the shell's monotonic clock. The first call reports CPU and I/O 0,
    /// because nothing is yet to compare with. A failed list query gives an empty reading: no `Reason`
    /// describes it, and the call does not fail on supported Windows versions.
    pub fn sample(
        &mut self,
        with_gpu: bool,
        gpu_slots: &[Option<SlotAdapter>],
        now_mono_ms: u64,
    ) -> Sampled<ProcessReading> {
        let returned = match query_process_list(&mut self.buffer) {
            Ok(returned) => returned,
            Err(_) => return Ok(ProcessReading { top: Vec::new() }),
        };
        let bytes = words_as_bytes(&self.buffer, returned);
        let records = parse_records(bytes);
        let elapsed_ms = self
            .previous_ms
            .map_or(0, |previous| now_mono_ms.saturating_sub(previous));
        let mut rows = Vec::with_capacity(records.len());
        let mut snapshot = HashMap::with_capacity(records.len());
        for record in records {
            if record.pid == 0 || names_idle_process(bytes, &record.name) {
                continue;
            }
            let (cpu_pct, io_bytes_per_s) =
                match same_process_previous(&self.previous, record.pid, record.create_time) {
                    Some(old) => (
                        cpu_percent(
                            old.cpu_ticks,
                            record.cpu_ticks,
                            elapsed_ms.saturating_mul(HUNDRED_NS_PER_MS),
                            self.cpus,
                        ),
                        io_rate(old.io_bytes, record.io_bytes, elapsed_ms),
                    ),
                    None => (0.0, 0.0),
                };
            snapshot.insert(
                record.pid,
                Snapshot {
                    create_time: record.create_time,
                    cpu_ticks: record.cpu_ticks,
                    io_bytes: record.io_bytes,
                },
            );
            rows.push(Row {
                pid: record.pid,
                create_time: record.create_time,
                name: record.name,
                // Private memory is a part of the working set; never report more than the set.
                memory_bytes: record.private_working_set.min(record.working_set),
                cpu_pct,
                io_bytes_per_s,
            });
        }

        // The names are decoded for the rows that are shown only. `bytes` views the list buffer, so it
        // ends its use here, before the GPU query takes `self` mutably.
        let picked = rank_union(&rows, self.rows());
        let mut top: Vec<ProcessUsage> = picked
            .iter()
            .filter_map(|&index| rows.get(index))
            .map(|row| ProcessUsage {
                pid: row.pid,
                name: record_name(bytes, &row.name),
                cpu_pct: row.cpu_pct,
                memory_bytes: row.memory_bytes,
                io_bytes_per_s: row.io_bytes_per_s,
                gpu_pct: None,
                gpu_slot: None,
            })
            .collect();
        let gpu = if with_gpu {
            self.gpu_outcomes(&rows, gpu_slots, now_mono_ms)
        } else {
            self.gpu_previous.clear();
            self.known_gpu.clear();
            self.gpu_previous_ms = None;
            HashMap::new()
        };
        for usage in &mut top {
            if let Some(&(gpu_pct, gpu_slot)) = gpu.get(&usage.pid) {
                usage.gpu_pct = gpu_pct;
                usage.gpu_slot = gpu_slot;
            }
        }
        self.previous = snapshot;
        self.previous_ms = Some(now_mono_ms);
        Ok(ProcessReading { top })
    }

    /// Frees the list buffer, the history and the GPU node times. The next call starts afresh. The row
    /// setting is kept.
    pub fn release(&mut self) {
        self.buffer = Vec::new();
        self.previous = HashMap::new();
        self.previous_ms = None;
        self.gpu_previous = HashMap::new();
        self.gpu_previous_ms = None;
        self.known_gpu = Vec::new();
    }

    /// Sets how many rows each ranking keeps, between 1 and [`MAX_PROCESS_ROWS`]. The next call uses it.
    pub fn set_rows(&mut self, rows: usize) {
        self.rows = rows.clamp(1, MAX_PROCESS_ROWS);
    }

    /// How many rows each ranking keeps. The tests of the parent module read it too.
    pub(crate) fn rows(&self) -> usize {
        self.rows
    }

    /// GPU share of the candidates of this call, over the slots of `gpu_slots`. Keeps the node running
    /// times for the next call and the list of known GPU users.
    fn gpu_outcomes(
        &mut self,
        rows: &[Row],
        gpu_slots: &[Option<SlotAdapter>],
        now_mono_ms: u64,
    ) -> HashMap<u32, GpuShare> {
        let window_100ns = self.gpu_previous_ms.map(|previous| {
            now_mono_ms
                .saturating_sub(previous)
                .saturating_mul(HUNDRED_NS_PER_MS)
        });

        let by_pid: HashMap<u32, &Row> = rows.iter().map(|row| (row.pid, row)).collect();
        let mut by_cpu: Vec<&Row> = rows.iter().filter(|row| row.cpu_pct > 0.0).collect();
        by_cpu.sort_by(|a, b| b.cpu_pct.total_cmp(&a.cpu_pct).then(a.pid.cmp(&b.pid)));
        let cpu_order: Vec<u32> = by_cpu.iter().map(|row| row.pid).collect();
        let known: Vec<u32> = self
            .known_gpu
            .iter()
            .filter(|(pid, create_time, _)| {
                by_pid
                    .get(pid)
                    .is_some_and(|row| row.create_time == *create_time)
            })
            .map(|(pid, _, _)| *pid)
            .collect();
        let candidates = gpu_candidates(&cpu_order, &known, self.rows());

        let mut outcomes = HashMap::new();
        let mut kept: HashMap<(u32, i64), NodeTimes> = HashMap::new();
        let mut known_next = Vec::new();
        for pid in candidates {
            let Some(row) = by_pid.get(&pid) else {
                continue;
            };
            let key = (pid, row.create_time);
            let (share, now) =
                gpu_for_process(gpu_slots, pid, self.gpu_previous.get(&key), window_100ns);
            if let Some(times) = now {
                kept.insert(key, times);
            }
            if let (Some(pct), Some(_)) = share {
                known_next.push((pid, row.create_time, pct));
            }
            outcomes.insert(pid, share);
        }
        known_next.sort_by(|a, b| b.2.total_cmp(&a.2));
        self.known_gpu = known_next;
        self.gpu_previous = kept;
        self.gpu_previous_ms = Some(now_mono_ms);
        outcomes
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

// -------------------------------------------------------------------------------------------------
// Pure helpers. Each one is covered by a test in `tests`.
// -------------------------------------------------------------------------------------------------

/// The file name of an image path, without its directories. Accepts `\` and `/` as separators.
fn image_name(units: &[u16]) -> String {
    let text = String::from_utf16_lossy(units);
    text.rsplit(['\\', '/'])
        .next()
        .unwrap_or_default()
        .to_owned()
}

/// CPU share in percent of all logical processors, from two cumulative counters in 100 ns units.
/// Zero when no time passed, when the counter went backward, or without processors.
fn cpu_percent(previous_ticks: u64, current_ticks: u64, elapsed_100ns: u64, cpus: usize) -> f32 {
    let used = current_ticks.saturating_sub(previous_ticks);
    share_percent(used, elapsed_100ns as f64 * cpus as f64)
}

/// The part of a window that `used_100ns` takes, in percent, clamped to 0..=100. A window of zero or
/// less gives 0.
fn share_percent(used_100ns: u64, window_100ns: f64) -> f32 {
    if window_100ns <= 0.0 {
        return 0.0;
    }
    (used_100ns as f64 / window_100ns * 100.0).clamp(0.0, 100.0) as f32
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
/// has another creation time and starts without history.
fn same_process_previous(
    previous: &HashMap<u32, Snapshot>,
    pid: u32,
    create_time: i64,
) -> Option<&Snapshot> {
    previous
        .get(&pid)
        .filter(|old| old.create_time == create_time)
}

/// The rows each ranking keeps and the most rows the union holds, for the `process_rows` setting.
///
/// At or below [`MIN_PER_RANKING`] rows the reading is the one of before the setting: 8 rows per ranking and
/// [`TOP_TOTAL`] in the union. Above it each ranking keeps `process_rows` rows, and the union holds up to
/// [`RANKINGS`] times that, capped at [`MAX_TOTAL`].
fn ranking_caps(process_rows: usize) -> (usize, usize) {
    let per_ranking = process_rows.max(MIN_PER_RANKING);
    let total = if per_ranking == MIN_PER_RANKING {
        TOP_TOTAL
    } else {
        (per_ranking * RANKINGS).min(MAX_TOTAL)
    };
    (per_ranking, total)
}

/// Indices of the rows that make the reading. Each of the three rankings (CPU, memory, I/O) takes its top rows among
/// the rows with a positive value, as many as [`ranking_caps`] gives for `process_rows`. The union is deduplicated
/// and ordered by the best position any ranking gives a row, then by pid, and cut to the total of [`ranking_caps`].
fn rank_union(rows: &[Row], process_rows: usize) -> Vec<usize> {
    let (per_ranking, total) = ranking_caps(process_rows);
    let metrics: [fn(&Row) -> f64; RANKINGS] = [
        |row| f64::from(row.cpu_pct),
        |row| row.memory_bytes as f64,
        |row| row.io_bytes_per_s,
    ];
    // Best (lowest) position of each row over the three rankings.
    let mut best: Vec<Option<usize>> = vec![None; rows.len()];
    for metric in metrics {
        let mut order: Vec<usize> = (0..rows.len())
            .filter(|&index| metric(&rows[index]) > 0.0)
            .collect();
        order.sort_by(|&a, &b| {
            metric(&rows[b])
                .total_cmp(&metric(&rows[a]))
                .then(rows[a].pid.cmp(&rows[b].pid))
        });
        for (position, &index) in order.iter().take(per_ranking).enumerate() {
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
    picked
        .into_iter()
        .take(total)
        .map(|(_, index)| index)
        .collect()
}

/// The processes that get a GPU query in one call: the first [`GPU_CPU_CANDIDATES`] of `cpu_order`
/// (highest CPU first), then `known` (highest GPU share first), then the rest of `cpu_order`. The count is `rows`,
/// kept between [`GPU_CANDIDATES`] and [`MAX_TOTAL`], with no duplicates.
fn gpu_candidates(cpu_order: &[u32], known: &[u32], rows: usize) -> Vec<u32> {
    let limit = rows.clamp(GPU_CANDIDATES, MAX_TOTAL);
    let mut picked: Vec<u32> = Vec::with_capacity(limit);
    let order = cpu_order
        .iter()
        .take(GPU_CPU_CANDIDATES)
        .chain(known.iter())
        .chain(cpu_order.iter().skip(GPU_CPU_CANDIDATES));
    for &pid in order {
        if picked.len() == limit {
            break;
        }
        if !picked.contains(&pid) {
            picked.push(pid);
        }
    }
    picked
}

/// The GPU share and slot of a process from its per-slot shares. `None` shares are slots without a
/// reading. The highest share wins, the lowest slot on a tie. The slot is `None` when that share is 0.
fn gpu_result(shares: &[Option<f32>]) -> GpuShare {
    let mut best: Option<(f32, usize)> = None;
    for (slot, share) in shares.iter().enumerate() {
        let Some(value) = *share else {
            continue;
        };
        match best {
            Some((top, _)) if value <= top => {}
            _ => best = Some((value, slot)),
        }
    }
    match best {
        None => (None, None),
        Some((value, _)) if value <= 0.0 => (Some(0.0), None),
        Some((value, slot)) => (Some(value), u8::try_from(slot).ok()),
    }
}

/// The share of the busiest node of one adapter, from the node running times at two calls. `None`
/// when either side is missing or the node counts differ.
fn busiest_node_share(previous: &[i64], current: &[i64], window_100ns: u64) -> Option<f32> {
    if current.is_empty() || previous.len() != current.len() {
        return None;
    }
    let window = window_100ns as f64;
    let busiest = previous
        .iter()
        .zip(current)
        .map(|(old, new)| share_percent(new.saturating_sub(*old).max(0) as u64, window))
        .fold(0.0f32, f32::max);
    Some(busiest)
}

/// Node running times of one process on each GPU slot, in slot order. A slot with no adapter keeps its
/// place as an empty list, so the index stays the slot number. `read` gives the node times of one adapter.
fn slot_node_times(
    slots: &[Option<SlotAdapter>],
    mut read: impl FnMut(SlotAdapter) -> Vec<i64>,
) -> NodeTimes {
    slots
        .iter()
        .take(GPU_SLOTS)
        .map(|slot| match slot {
            Some(adapter) => read(*adapter),
            None => Vec::new(),
        })
        .collect()
}

/// The records of a process list. The chain follows `NextEntryOffset` inside `bytes`; a truncated
/// record ends the list, and records read before it are kept.
fn parse_records(bytes: &[u8]) -> Vec<ProcessRecord> {
    let mut records = Vec::new();
    let mut at = 0usize;
    while let Some(next) = u32_at(bytes, at) {
        let Some(record) = parse_record(bytes, at) else {
            break;
        };
        records.push(record);
        if next == 0 {
            break;
        }
        let Some(following) = at.checked_add(next as usize) else {
            break;
        };
        at = following;
    }
    records
}

/// The record that starts at `at`, or `None` when one of its fields lies outside `bytes`.
fn parse_record(bytes: &[u8], at: usize) -> Option<ProcessRecord> {
    let field = |offset: usize| at.saturating_add(offset);
    let user = i64_at(bytes, field(OFF_USER_TIME))?.max(0) as u64;
    let kernel = i64_at(bytes, field(OFF_KERNEL_TIME))?.max(0) as u64;
    let read = i64_at(bytes, field(OFF_READ_TRANSFER))?.max(0) as u64;
    let write = i64_at(bytes, field(OFF_WRITE_TRANSFER))?.max(0) as u64;
    Some(ProcessRecord {
        pid: u64_at(bytes, field(OFF_UNIQUE_PROCESS_ID))? as u32,
        create_time: i64_at(bytes, field(OFF_CREATE_TIME))?,
        name: name_span(bytes, at),
        working_set: u64_at(bytes, field(OFF_WORKING_SET_SIZE))?,
        private_working_set: i64_at(bytes, field(OFF_PRIVATE_WORKING_SET))?.max(0) as u64,
        cpu_ticks: user.saturating_add(kernel),
        io_bytes: read.saturating_add(write),
    })
}

/// Where the image name of the record at `at` lies in `bytes`: the byte range of its UTF-16 text, which
/// the list keeps inside the buffer. A pointer outside the buffer, or a missing field, gives an empty range.
fn name_span(bytes: &[u8], at: usize) -> Range<usize> {
    let (Some(length), Some(address)) = (
        u16_at(bytes, at.saturating_add(OFF_NAME_LENGTH)),
        u64_at(bytes, at.saturating_add(OFF_NAME_BUFFER)),
    ) else {
        return 0..0;
    };
    let Some(start) = (address as usize).checked_sub(bytes.as_ptr() as usize) else {
        return 0..0;
    };
    let Some(end) = start.checked_add(usize::from(length)) else {
        return 0..0;
    };
    if bytes.get(start..end).is_some() {
        start..end
    } else {
        0..0
    }
}

/// The UTF-16 units of the text at `span` in `bytes`, read in place. A span outside `bytes` gives no units.
fn utf16_units(bytes: &[u8], span: Range<usize>) -> impl DoubleEndedIterator<Item = u16> + '_ {
    bytes
        .get(span)
        .unwrap_or_default()
        .chunks_exact(2)
        .map(|pair| <[u8; 2]>::try_from(pair).map_or(0, u16::from_ne_bytes))
}

/// True when the image file name of the text at `span` is the idle process name. The units are compared
/// from the end, so no name is decoded for a record that is not shown.
fn names_idle_process(bytes: &[u8], span: &Range<usize>) -> bool {
    let is_separator = |unit: &u16| *unit == u16::from(b'\\') || *unit == u16::from(b'/');
    utf16_units(bytes, span.clone())
        .rev()
        .take_while(|unit| !is_separator(unit))
        .eq(IDLE_PROCESS_NAME.bytes().rev().map(u16::from))
}

/// The image file name of the text at `span`, decoded. Called only for the rows that are shown.
fn record_name(bytes: &[u8], span: &Range<usize>) -> String {
    let units: Vec<u16> = utf16_units(bytes, span.clone()).collect();
    image_name(&units)
}

/// The `N` bytes at `at`, or `None` when they are not all inside `bytes`.
fn bytes_at<const N: usize>(bytes: &[u8], at: usize) -> Option<[u8; N]> {
    let end = at.checked_add(N)?;
    bytes.get(at..end)?.try_into().ok()
}

fn u32_at(bytes: &[u8], at: usize) -> Option<u32> {
    bytes_at::<4>(bytes, at).map(u32::from_ne_bytes)
}

fn u64_at(bytes: &[u8], at: usize) -> Option<u64> {
    bytes_at::<8>(bytes, at).map(u64::from_ne_bytes)
}

fn i64_at(bytes: &[u8], at: usize) -> Option<i64> {
    bytes_at::<8>(bytes, at).map(i64::from_ne_bytes)
}

fn u16_at(bytes: &[u8], at: usize) -> Option<u16> {
    bytes_at::<2>(bytes, at).map(u16::from_ne_bytes)
}

// -------------------------------------------------------------------------------------------------
// Win32 and D3DKMT wrappers. Each unsafe call is in a small function with a SAFETY comment.
// -------------------------------------------------------------------------------------------------

/// An all-zero value of a plain-old-data type from the Windows bindings.
fn zeroed<T>() -> T {
    // SAFETY: every type passed here is a `repr(C)` struct of integers, pointers and arrays, for
    // which the all-zero bit pattern is a valid value.
    unsafe { std::mem::zeroed() }
}

/// Formats an NTSTATUS with the name of the call that returned it.
fn nt_error(what: &str, status: i32) -> String {
    format!("{what} failed, NTSTATUS 0x{:08X}", status as u32)
}

/// The first `len` bytes of a word buffer, viewed as bytes.
fn words_as_bytes(words: &[u64], len: usize) -> &[u8] {
    let len = len.min(words.len() * 8);
    // SAFETY: the slice covers `len` bytes of the memory `words` owns; every u64 is a valid sequence
    // of bytes, and u8 has no alignment requirement.
    unsafe { std::slice::from_raw_parts(words.as_ptr().cast::<u8>(), len) }
}

/// Fills `buffer` with the process list and returns the number of bytes written. The buffer is grown
/// until the list fits, and it keeps its size for the next call.
fn query_process_list(buffer: &mut Vec<u64>) -> Result<usize, String> {
    if buffer.is_empty() {
        buffer.resize(INITIAL_BUFFER_BYTES / 8, 0);
    }
    for _ in 0..MAX_QUERY_ATTEMPTS {
        let length = u32::try_from(buffer.len() * 8)
            .map_err(|_| "process list buffer exceeds 4 GiB".to_string())?;
        let mut returned = 0u32;
        // SAFETY: the buffer is `length` bytes long and 8-byte aligned; the call writes at most
        // `length` bytes and stores in `returned` the size it wrote, or needs when it fails.
        let status = unsafe {
            NtQuerySystemInformation(
                SystemProcessInformation,
                buffer.as_mut_ptr().cast(),
                length,
                &mut returned,
            )
        };
        if status == STATUS_INFO_LENGTH_MISMATCH {
            let needed = (returned as usize).saturating_add(BUFFER_SLACK_BYTES);
            let wanted = needed.max(buffer.len() * 16);
            buffer.resize(wanted.div_ceil(8), 0);
            continue;
        }
        if status < 0 {
            return Err(nt_error(
                "NtQuerySystemInformation(SystemProcessInformation)",
                status,
            ));
        }
        return Ok((returned as usize).min(buffer.len() * 8));
    }
    Err("NtQuerySystemInformation(SystemProcessInformation): buffer kept growing".to_string())
}

/// A process handle that is closed on drop. Only non-null handles are wrapped.
struct OwnedHandle(HANDLE);

impl Drop for OwnedHandle {
    fn drop(&mut self) {
        // SAFETY: a wrapped handle came from a successful OpenProcess and is closed only here.
        unsafe { CloseHandle(self.0) };
    }
}

/// Opens a process with the query and VM read rights that the GPU statistics need. `None` when the
/// process refuses (protected, another account, or gone).
fn open_for_gpu(pid: u32) -> Option<OwnedHandle> {
    // SAFETY: OpenProcess only returns a handle or null; the handle is closed by OwnedHandle.
    let handle = unsafe { OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, 0, pid) };
    if handle.is_null() {
        None
    } else {
        Some(OwnedHandle(handle))
    }
}

/// Runs D3DKMTQueryStatistics and returns its NTSTATUS. The driver writes the result into `stats`.
fn run_statistics(stats: &mut D3DKMT_QUERYSTATISTICS) -> i32 {
    let pointer: *const D3DKMT_QUERYSTATISTICS = std::ptr::from_mut(stats);
    // SAFETY: the pointer refers to `stats`, which is alive and not aliased for the call.
    unsafe { D3DKMTQueryStatistics(pointer) }
}

/// Running time of one node of an adapter for one process, in 100 ns units. A process with no GPU
/// context on the adapter reads 0.
fn process_node_running_time(luid: LUID, process: HANDLE, node: u32) -> Result<i64, String> {
    let mut stats: D3DKMT_QUERYSTATISTICS = zeroed();
    stats.Type = D3DKMT_QUERYSTATISTICS_PROCESS_NODE;
    stats.AdapterLuid = luid;
    stats.hProcess = process;
    stats.Anonymous.QueryProcessNode.NodeId = node;
    let status = run_statistics(&mut stats);
    if status == STATUS_NO_GPU_CONTEXT {
        return Ok(0);
    }
    if status != 0 {
        return Err(nt_error("D3DKMT_QUERYSTATISTICS_PROCESS_NODE", status));
    }
    // SAFETY: a successful PROCESS_NODE query fills the ProcessNodeInformation member.
    Ok(unsafe { stats.QueryResult.ProcessNodeInformation.RunningTime })
}

/// Running times of every node of one adapter for one process. Empty when a node query fails, so the
/// adapter gives no reading this call.
fn node_running_times(adapter: SlotAdapter, process: HANDLE) -> Vec<i64> {
    let mut times = Vec::new();
    for node in 0..adapter.nodes.min(MAX_NODES) {
        match process_node_running_time(adapter.luid, process, node) {
            Ok(time) => times.push(time),
            Err(_) => return Vec::new(),
        }
    }
    times
}

/// The GPU share of one process over the GPU slots, and its node running times for the next call. The
/// share is `None` when the process cannot be opened.
fn gpu_for_process(
    slots: &[Option<SlotAdapter>],
    pid: u32,
    previous: Option<&NodeTimes>,
    window_100ns: Option<u64>,
) -> (GpuShare, Option<NodeTimes>) {
    let Some(process) = open_for_gpu(pid) else {
        return ((None, None), None);
    };
    let now = slot_node_times(slots, |adapter| node_running_times(adapter, process.0));
    let shares: Vec<Option<f32>> = now
        .iter()
        .enumerate()
        .map(|(slot, times)| {
            let before = previous?.get(slot)?;
            busiest_node_share(before, times, window_100ns?)
        })
        .collect();
    let has_reading = now.iter().any(|times| !times.is_empty());
    (gpu_result(&shares), has_reading.then_some(now))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::windows::gpu::GpuSampler;
    use std::time::Duration;

    fn units(text: &str) -> Vec<u16> {
        text.encode_utf16().collect()
    }

    fn assert_close(actual: f32, expected: f32) {
        assert!(
            (actual - expected).abs() < 1e-3,
            "{actual} is not {expected}"
        );
    }

    fn row(pid: u32, cpu_pct: f32, memory_bytes: u64, io_bytes_per_s: f64) -> Row {
        Row {
            pid,
            create_time: 1,
            name: 0..0,
            memory_bytes,
            cpu_pct,
            io_bytes_per_s,
        }
    }

    fn pids_of(rows: &[Row], indices: &[usize]) -> Vec<u32> {
        indices.iter().map(|&index| rows[index].pid).collect()
    }

    /// One process of a synthetic list. `pointer` overrides where the name points; by default the
    /// name is stored inside the buffer, after its record.
    struct FakeProcess {
        pid: u64,
        create_time: i64,
        user: i64,
        kernel: i64,
        read: i64,
        write: i64,
        private: i64,
        working_set: u64,
        name: &'static str,
        pointer: Option<u64>,
    }

    fn put(bytes: &mut [u8], at: usize, value: &[u8]) {
        bytes[at..at + value.len()].copy_from_slice(value);
    }

    /// Writes a SYSTEM_PROCESS_INFORMATION chain at the offsets of the same layout. Each name is
    /// stored in UTF-16 right after its record, and the record points at it.
    fn build_process_list(processes: &[FakeProcess]) -> Vec<u8> {
        let header = size_of::<SYSTEM_PROCESS_INFORMATION>();
        let name_bytes = |text: &str| text.encode_utf16().count() * 2;
        let sizes: Vec<usize> = processes
            .iter()
            .map(|process| header + name_bytes(process.name).div_ceil(8) * 8)
            .collect();
        let mut bytes = vec![0u8; sizes.iter().sum()];
        let base = bytes.as_ptr() as usize;
        let mut at = 0usize;
        for (index, process) in processes.iter().enumerate() {
            let name_at = at + header;
            for (unit_index, unit) in process.name.encode_utf16().enumerate() {
                put(&mut bytes, name_at + 2 * unit_index, &unit.to_ne_bytes());
            }
            let next = if index + 1 < processes.len() {
                sizes[index] as u32
            } else {
                0
            };
            put(
                &mut bytes,
                at + offset_of!(SYSTEM_PROCESS_INFORMATION, NextEntryOffset),
                &next.to_ne_bytes(),
            );
            put(
                &mut bytes,
                at + offset_of!(SYSTEM_PROCESS_INFORMATION, NumberOfThreads),
                &1u32.to_ne_bytes(),
            );
            put(
                &mut bytes,
                at + OFF_PRIVATE_WORKING_SET,
                &process.private.to_ne_bytes(),
            );
            put(
                &mut bytes,
                at + OFF_CREATE_TIME,
                &process.create_time.to_ne_bytes(),
            );
            put(&mut bytes, at + OFF_USER_TIME, &process.user.to_ne_bytes());
            put(
                &mut bytes,
                at + OFF_KERNEL_TIME,
                &process.kernel.to_ne_bytes(),
            );
            put(
                &mut bytes,
                at + OFF_NAME_LENGTH,
                &(name_bytes(process.name) as u16).to_ne_bytes(),
            );
            let pointer = process.pointer.unwrap_or((base + name_at) as u64);
            put(&mut bytes, at + OFF_NAME_BUFFER, &pointer.to_ne_bytes());
            put(
                &mut bytes,
                at + OFF_UNIQUE_PROCESS_ID,
                &process.pid.to_ne_bytes(),
            );
            put(
                &mut bytes,
                at + OFF_WORKING_SET_SIZE,
                &process.working_set.to_ne_bytes(),
            );
            put(
                &mut bytes,
                at + OFF_READ_TRANSFER,
                &process.read.to_ne_bytes(),
            );
            put(
                &mut bytes,
                at + OFF_WRITE_TRANSFER,
                &process.write.to_ne_bytes(),
            );
            at += sizes[index];
        }
        bytes
    }

    // ---- image names ------------------------------------------------------------------------

    #[test]
    fn image_name_keeps_the_file_name_without_its_path() {
        assert_eq!(
            image_name(&units(r"C:\Windows\System32\svchost.exe")),
            "svchost.exe"
        );
        assert_eq!(image_name(&units("claude.exe")), "claude.exe");
        assert_eq!(image_name(&units("System")), "System");
        assert_eq!(image_name(&units("C:/tools/forward.exe")), "forward.exe");
    }

    #[test]
    fn image_name_of_an_empty_or_separator_ending_string_is_empty() {
        assert_eq!(image_name(&[]), "");
        assert_eq!(image_name(&units(r"C:\folder\")), "");
    }

    // ---- CPU and I/O rates ------------------------------------------------------------------

    #[test]
    fn cpu_percent_is_the_share_of_all_logical_processors() {
        // One second is 10_000_000 units of 100 ns; four processors give 40_000_000 units.
        assert_close(cpu_percent(0, 20_000_000, 10_000_000, 4), 50.0);
        assert_close(cpu_percent(5_000_000, 45_000_000, 10_000_000, 4), 100.0);
        // More than the capacity is clamped to 100.
        assert_close(cpu_percent(0, 80_000_000, 10_000_000, 4), 100.0);
    }

    #[test]
    fn cpu_percent_is_zero_when_counters_go_backward_or_no_time_passed() {
        assert_close(cpu_percent(500, 100, 10_000_000, 4), 0.0);
        assert_close(cpu_percent(0, 20_000_000, 0, 4), 0.0);
        assert_close(cpu_percent(0, 20_000_000, 10_000_000, 0), 0.0);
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
                create_time: 100,
                cpu_ticks: 5,
                io_bytes: 9,
            },
        );
        assert_eq!(
            same_process_previous(&previous, 7, 100).map(|old| old.cpu_ticks),
            Some(5)
        );
        // The pid 7 now belongs to a process created later.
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
        let picked = rank_union(&rows, 4);
        let mut pids = pids_of(&rows, &picked);
        pids.sort_unstable();
        assert_eq!(pids, (0..8).chain(12..20).collect::<Vec<u32>>());
    }

    #[test]
    fn rank_union_lists_a_process_that_leads_several_rankings_once() {
        let rows = vec![row(1, 9.0, 9, 9.0), row(2, 1.0, 1, 1.0)];
        let picked = rank_union(&rows, 4);
        assert_eq!(pids_of(&rows, &picked), vec![1, 2]);
    }

    #[test]
    fn rank_union_orders_by_best_position_and_caps_at_sixteen() {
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
        // Three disjoint groups of eight. Each group's leader has best position 0, so the first
        // three entries are the leaders; then the list goes position by position, by pid.
        let picked = rank_union(&rows, 4);
        assert_eq!(
            pids_of(&rows, &picked),
            vec![0, 8, 16, 1, 9, 17, 2, 10, 18, 3, 11, 19, 4, 12, 20, 5]
        );
    }

    #[test]
    fn rank_union_ignores_zero_values() {
        let rows = vec![
            row(5, 0.0, 10, 0.0),
            row(6, 0.0, 0, 0.0),
            row(7, 0.0, 0, 0.0),
        ];
        let picked = rank_union(&rows, 4);
        assert_eq!(pids_of(&rows, &picked), vec![5]);
    }

    #[test]
    fn ranking_caps_keep_eight_and_sixteen_up_to_eight_rows() {
        for process_rows in 0..=8 {
            assert_eq!(ranking_caps(process_rows), (8, 16), "{process_rows} rows");
        }
    }

    #[test]
    fn ranking_caps_follow_the_rows_above_eight_and_stay_under_the_bound() {
        assert_eq!(ranking_caps(9), (9, 27));
        assert_eq!(ranking_caps(10), (10, 30));
        assert_eq!(ranking_caps(50), (50, 150));
        assert_eq!(ranking_caps(MAX_PROCESS_ROWS), (MAX_PROCESS_ROWS, 150));
        assert!(ranking_caps(MAX_PROCESS_ROWS).1 < MAX_TOTAL);
    }

    #[test]
    fn rank_union_at_rows_four_is_the_reading_of_before_the_setting() {
        // Three disjoint groups of eight rows, one per ranking: 24 candidates, and the union keeps 16. The same
        // order as the sixteen-cap test above, and the same reading at eight rows.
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
        let picked = rank_union(&rows, 4);
        assert_eq!(
            pids_of(&rows, &picked),
            vec![0, 8, 16, 1, 9, 17, 2, 10, 18, 3, 11, 19, 4, 12, 20, 5]
        );
        assert_eq!(rank_union(&rows, 8), picked);
    }

    #[test]
    fn rank_union_at_rows_ten_keeps_ten_per_ranking() {
        // Three disjoint groups of twelve rows, one per ranking. Each ranking keeps its ten largest, so the two
        // smallest of each group are left out: 30 rows in all.
        let mut rows = Vec::new();
        for pid in 0..12u32 {
            rows.push(row(pid, (20 - pid) as f32, 0, 0.0));
        }
        for pid in 12..24u32 {
            rows.push(row(pid, 0.0, u64::from(30 - pid) * 1_000, 0.0));
        }
        for pid in 24..36u32 {
            rows.push(row(pid, 0.0, 0, f64::from(40 - pid)));
        }
        let picked = rank_union(&rows, 10);
        let mut pids = pids_of(&rows, &picked);
        pids.sort_unstable();
        assert_eq!(
            pids,
            (0..10).chain(12..22).chain(24..34).collect::<Vec<u32>>()
        );
    }

    #[test]
    fn rank_union_at_rows_fifty_keeps_fifty_per_ranking_within_150() {
        // Three disjoint groups of sixty rows, one per ranking: each ranking keeps its fifty largest, so the union
        // holds 150 rows, the most that 50 rows give.
        let mut rows = Vec::new();
        for pid in 0..60u32 {
            rows.push(row(pid, (100 - pid) as f32, 0, 0.0));
        }
        for pid in 60..120u32 {
            rows.push(row(pid, 0.0, u64::from(200 - pid) * 1_000, 0.0));
        }
        for pid in 120..180u32 {
            rows.push(row(pid, 0.0, 0, f64::from(300 - pid)));
        }
        let picked = rank_union(&rows, 50);
        assert_eq!(picked.len(), 150, "fifty per ranking, three rankings");
        // The CPU group has values 100 down to 41 by pid, so its fifty largest are pids 0 to 49 and pid 50 is the
        // fifty-first. Memory and I/O are zero for that group, so no other ranking keeps pid 50.
        let pids = pids_of(&rows, &picked);
        assert!(
            (0..50).all(|pid| pids.contains(&pid)),
            "the fifty largest CPU users are kept"
        );
        assert!(!pids.contains(&50), "the fifty-first CPU user is left out");
    }

    #[test]
    fn set_rows_starts_at_the_windows_default_and_keeps_one_to_the_maximum() {
        let mut sampler = ProcessSampler::new();
        assert_eq!(sampler.rows(), crate::windows::DEFAULT_ROWS);
        sampler.set_rows(10);
        assert_eq!(sampler.rows(), 10);
        sampler.set_rows(0);
        assert_eq!(sampler.rows(), 1);
        sampler.set_rows(500);
        assert_eq!(sampler.rows(), MAX_PROCESS_ROWS);
    }

    /// The row setting is kept by `release`, which frees only the buffer and the history.
    #[test]
    fn set_rows_survives_release() {
        let mut sampler = ProcessSampler::new();
        sampler.set_rows(20);
        sampler.release();
        assert_eq!(sampler.rows(), 20);
    }

    // ---- GPU candidates and slots -----------------------------------------------------------

    #[test]
    fn gpu_candidates_prefers_top_cpu_then_known_gpu_users_and_caps_at_eight() {
        let cpu_order: Vec<u32> = (1..=10).collect();
        let known: Vec<u32> = (20..=28).collect();
        assert_eq!(
            gpu_candidates(&cpu_order, &known, 4),
            vec![1, 2, 3, 4, 20, 21, 22, 23]
        );
        // A known user that is also a top CPU user is not listed twice; the free places go to the
        // next CPU users.
        assert_eq!(
            gpu_candidates(&cpu_order, &[2, 20], 4),
            vec![1, 2, 3, 4, 20, 5, 6, 7]
        );
    }

    /// The count of GPU candidates follows the listed rows: at least eight, and at most the overall bound.
    #[test]
    fn gpu_candidates_follow_the_listed_rows() {
        let cpu_order: Vec<u32> = (1..=60).collect();
        let known: Vec<u32> = (100..=130).collect();
        assert_eq!(gpu_candidates(&cpu_order, &known, 4).len(), 8);
        assert_eq!(gpu_candidates(&cpu_order, &known, 20).len(), 20);
        assert_eq!(gpu_candidates(&cpu_order, &known, 50).len(), 50);
        let many: Vec<u32> = (1..=300).collect();
        assert_eq!(gpu_candidates(&many, &[], 500).len(), MAX_TOTAL);
    }

    #[test]
    fn gpu_result_picks_highest_share_and_lowest_slot_on_tie() {
        assert_eq!(gpu_result(&[None, None]), (None, None));
        assert_eq!(gpu_result(&[Some(0.0), Some(0.0)]), (Some(0.0), None));
        assert_eq!(gpu_result(&[Some(5.0), Some(7.0)]), (Some(7.0), Some(1)));
        assert_eq!(gpu_result(&[Some(3.0), Some(3.0)]), (Some(3.0), Some(0)));
        assert_eq!(gpu_result(&[None, Some(2.0)]), (Some(2.0), Some(1)));
    }

    #[test]
    fn busiest_node_share_is_the_busiest_node_of_the_window() {
        // Node deltas 50, 0 and 100 over a 1000 window: 5, 0 and 10 percent.
        let share = busiest_node_share(&[100, 200, 300], &[150, 200, 400], 1000);
        assert_close(share.unwrap_or(-1.0), 10.0);
        assert!(busiest_node_share(&[1], &[1, 2], 1000).is_none());
        assert!(busiest_node_share(&[], &[], 1000).is_none());
        assert_close(busiest_node_share(&[1], &[2], 0).unwrap_or(-1.0), 0.0);
    }

    #[test]
    fn a_slot_without_an_adapter_keeps_its_place_in_the_node_times() {
        // Slot 1 has no adapter (a display-only adapter, or a GPU that left), so slot 2 keeps index 2.
        let slots = [
            Some(SlotAdapter {
                luid: LUID {
                    LowPart: 7,
                    HighPart: 0,
                },
                nodes: 1,
            }),
            None,
            Some(SlotAdapter {
                luid: LUID {
                    LowPart: 9,
                    HighPart: 0,
                },
                nodes: 2,
            }),
        ];
        let times = slot_node_times(&slots, |adapter| {
            vec![i64::from(adapter.luid.LowPart), i64::from(adapter.nodes)]
        });
        assert_eq!(times, vec![vec![7, 1], vec![], vec![9, 2]]);
    }

    // ---- process list parsing ---------------------------------------------------------------

    #[test]
    fn parse_records_walks_the_chain_and_reads_fields_at_the_layout_offsets() {
        let bytes = build_process_list(&[
            FakeProcess {
                pid: 4,
                create_time: 1_000,
                user: 10,
                kernel: 20,
                read: 300,
                write: 400,
                private: 5_000,
                working_set: 9_000,
                name: "System",
                pointer: None,
            },
            FakeProcess {
                pid: 27_500,
                create_time: 2_000,
                user: 1,
                kernel: 2,
                read: 3,
                write: 4,
                private: 6,
                working_set: 7,
                name: r"C:\Program Files\app\claude.exe",
                pointer: None,
            },
        ]);
        let records = parse_records(&bytes);
        assert_eq!(records.len(), 2);
        assert_eq!(records[0].pid, 4);
        assert_eq!(record_name(&bytes, &records[0].name), "System");
        assert_eq!(records[0].create_time, 1_000);
        assert_eq!(records[0].cpu_ticks, 30);
        assert_eq!(records[0].io_bytes, 700);
        assert_eq!(records[0].working_set, 9_000);
        assert_eq!(records[0].private_working_set, 5_000);
        assert_eq!(records[1].pid, 27_500);
        assert_eq!(record_name(&bytes, &records[1].name), "claude.exe");
        assert_eq!(records[1].cpu_ticks, 3);
        assert_eq!(records[1].io_bytes, 7);
    }

    #[test]
    fn parse_records_ignores_a_name_pointer_outside_the_buffer() {
        let bytes = build_process_list(&[FakeProcess {
            pid: 9,
            create_time: 1,
            user: 0,
            kernel: 0,
            read: 0,
            write: 0,
            private: 0,
            working_set: 0,
            name: "hidden.exe",
            pointer: Some(0x10),
        }]);
        let records = parse_records(&bytes);
        assert_eq!(records.len(), 1);
        assert_eq!(record_name(&bytes, &records[0].name), "");
    }

    #[test]
    fn parse_records_keeps_complete_records_when_the_chain_is_truncated() {
        let full = build_process_list(&[
            FakeProcess {
                pid: 1,
                create_time: 1,
                user: 0,
                kernel: 0,
                read: 0,
                write: 0,
                private: 0,
                working_set: 0,
                name: "a.exe",
                pointer: None,
            },
            FakeProcess {
                pid: 2,
                create_time: 1,
                user: 0,
                kernel: 0,
                read: 0,
                write: 0,
                private: 0,
                working_set: 0,
                name: "b.exe",
                pointer: None,
            },
        ]);
        let first_len = u32::from_ne_bytes(full[..4].try_into().unwrap()) as usize;
        let records = parse_records(&full[..first_len + 16]);
        assert_eq!(records.len(), 1);
        assert_eq!(records[0].pid, 1);
    }

    /// The UTF-16 bytes of `text`, as the list keeps a name in its buffer.
    fn utf16_bytes(text: &str) -> Vec<u8> {
        text.encode_utf16().flat_map(u16::to_ne_bytes).collect()
    }

    #[test]
    fn the_idle_name_is_matched_on_its_file_name_only() {
        let is_idle = |text: &str| {
            let bytes = utf16_bytes(text);
            names_idle_process(&bytes, &(0..bytes.len()))
        };
        assert!(is_idle("System Idle Process"));
        assert!(is_idle(r"C:\Windows\System Idle Process"));
        assert!(!is_idle("System Idle Process 2"));
        assert!(!is_idle("MySystem Idle Process"));
        assert!(!is_idle(""));
    }

    #[test]
    fn a_name_span_outside_the_buffer_gives_no_units() {
        let bytes = utf16_bytes("abc");
        assert_eq!(utf16_units(&bytes, 0..bytes.len() + 2).count(), 0);
        assert_eq!(record_name(&bytes, &(0..bytes.len() + 2)), "");
        assert_eq!(record_name(&bytes, &(0..6)), "abc");
    }

    // ---- sampler lifecycle and live reads ---------------------------------------------------

    #[test]
    fn release_frees_buffer_and_history() {
        let mut sampler = ProcessSampler::new();
        sampler.sample(false, &[], 0).expect("sample");
        sampler.release();
        assert_eq!(sampler.buffer.capacity(), 0);
        assert!(sampler.previous.is_empty());
        assert_eq!(sampler.previous_ms, None);
    }

    #[test]
    fn live_two_samples_300_ms_apart_return_processes() {
        let mut sampler = ProcessSampler::new();
        let first = sampler.sample(false, &[], 1_000).expect("first sample");
        assert!(first.top.iter().all(|process| process.cpu_pct == 0.0));
        std::thread::sleep(Duration::from_millis(300));
        let second = sampler.sample(false, &[], 1_300).expect("second sample");
        assert!(!second.top.is_empty(), "no process in the second sample");
        assert!(second.top.len() <= TOP_TOTAL);
    }

    #[test]
    fn live_this_process_is_in_the_list_with_plausible_memory() {
        let mut sampler = ProcessSampler::new();
        let returned =
            query_process_list(&mut sampler.buffer).expect("the process list is readable");
        let bytes = words_as_bytes(&sampler.buffer, returned);
        let records = parse_records(bytes);
        let me = std::process::id();
        let mine = records
            .iter()
            .find(|record| record.pid == me)
            .expect("this test process is in the list");
        assert!(!record_name(bytes, &mine.name).is_empty());
        assert!(mine.create_time > 0);
        assert!(mine.working_set > 0);
        assert!(
            mine.private_working_set > 0 && mine.private_working_set <= mine.working_set,
            "private {} is not within working set {}",
            mine.private_working_set,
            mine.working_set
        );
    }

    #[test]
    fn live_sample_with_gpu_returns_slots_in_range() {
        let mut gpus = GpuSampler::new();
        let _ = gpus.probe();
        let slots = gpus.slot_adapters();
        let mut sampler = ProcessSampler::new();
        sampler.sample(true, &slots, 0).expect("first GPU sample");
        std::thread::sleep(Duration::from_millis(300));
        let reading = sampler
            .sample(true, &slots, 300)
            .expect("second GPU sample");
        assert!(reading.top.len() <= TOP_TOTAL);
        for process in &reading.top {
            if let Some(slot) = process.gpu_slot {
                assert!(usize::from(slot) < GPU_SLOTS);
            }
            if let Some(pct) = process.gpu_pct {
                assert!((0.0..=100.0).contains(&pct));
            }
        }
    }
}
