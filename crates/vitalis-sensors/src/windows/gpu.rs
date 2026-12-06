//! GPU usage, video memory, temperature and, for the panel, core clock and fan speed, through D3DKMT.
//!
//! Adapters come from `D3DKMTEnumAdapters2`. The software adapter (the Microsoft Basic Render Driver)
//! and adapters without a render engine are left out. Usage is the busiest engine node's running time
//! over the wall-clock time since the previous usage read, so the first reading of an adapter has no
//! usage. Video memory used is the resident bytes of the local (dedicated) segments; video memory total
//! is the dedicated segment size. Temperature, clock and fan come from `KMTQAITYPE_ADAPTERPERFDATA`.
//! Power is never reported: the driver gives a percentage of its maximum, not watts, and the spec
//! forbids inventing a number (FR-003).
//!
//! Each reading is taken only when its flag is wanted (`GPU`, `GPU_VRAM`, `GPU_TEMP`, `GPU_DETAIL`).
//! Usage is the expensive one: every engine node is one D3DKMT call of about 0.5 ms, so a usage read
//! costs about one millisecond per engine node and is not repeated for the other readings.
//!
//! Adapters are enumerated again every 30 seconds of monotonic time, and at once when a query reports a
//! removed device, so GPUs that appear or disappear are followed without a restart. Slots 0 to 3 are
//! assigned in adapter LUID order and kept for each LUID while the process runs. Adapter handles stay
//! open between samples and close when the sampler is dropped.

use std::mem::offset_of;
use std::ptr::from_mut;

use windows_sys::Wdk::Graphics::Direct3D::{
    D3DKMTCloseAdapter, D3DKMTEnumAdapters2, D3DKMTQueryAdapterInfo, D3DKMTQueryStatistics,
    D3DKMT_ADAPTERINFO, D3DKMT_ADAPTERREGISTRYINFO, D3DKMT_CLOSEADAPTER, D3DKMT_ENUMADAPTERS2,
    D3DKMT_QUERYADAPTERINFO, D3DKMT_QUERYSTATISTICS, D3DKMT_QUERYSTATISTICS_ADAPTER,
    D3DKMT_QUERYSTATISTICS_NODE, D3DKMT_QUERYSTATISTICS_SEGMENT, D3DKMT_SEGMENTSIZEINFO,
    KMTQAITYPE_ADAPTERPERFDATA, KMTQAITYPE_ADAPTERPERFDATA_CAPS, KMTQAITYPE_ADAPTERREGISTRYINFO,
    KMTQAITYPE_ADAPTERTYPE, KMTQAITYPE_GETSEGMENTSIZE, KMTQUERYADAPTERINFOTYPE,
};
use windows_sys::Win32::Foundation::{LUID, STATUS_DEVICE_REMOVED, STATUS_INVALID_HANDLE};

use crate::{GpuInfo, GpuKind, GpuReading, Reason, Sampled, SourceSet};

/// Most GPUs reported to the core (FR-016 and US-004: up to four).
const MAX_GPUS: usize = 4;
/// Adapters requested from one enumeration. A system with more reports only these.
const MAX_ADAPTERS: usize = 16;
/// Engine nodes and segments read per adapter. Real adapters report far fewer; the cap bounds one sample.
const MAX_NODES: u32 = 64;
const MAX_SEGMENTS: u32 = 64;
/// Adapters are enumerated again after this much monotonic time, so that added GPUs appear.
const ENUMERATION_INTERVAL_MS: u64 = 30_000;
/// D3DKMT running time counts 100 ns units; one millisecond is this many of them.
const HUNDRED_NS_PER_MS: f64 = 10_000.0;

/// D3DKMT_ADAPTERTYPE bits (d3dkmthk.h): bit 0 RenderSupported, bit 2 SoftwareDevice, bit 4
/// HybridDiscrete and bit 5 HybridIntegrated.
const ADAPTER_TYPE_RENDER_SUPPORTED: u32 = 1 << 0;
const ADAPTER_TYPE_SOFTWARE_DEVICE: u32 = 1 << 2;
const ADAPTER_TYPE_HYBRID_DISCRETE: u32 = 1 << 4;
const ADAPTER_TYPE_HYBRID_INTEGRATED: u32 = 1 << 5;

/// An NTSTATUS value, as the D3DKMT calls return it.
type NtStatus = i32;

/// Plain data that the driver fills in and that is valid when every byte is zero.
///
/// # Safety
///
/// Implementors must consist only of integers, handles, pointers and `repr(C)` structs and unions of
/// those, so that an all-zero value is a valid value of the type.
unsafe trait Pod: Sized {}

// SAFETY: each type below is made of integers, handles and unions of them, so zero is a valid value.
unsafe impl Pod for u32 {}
unsafe impl Pod for D3DKMT_ADAPTERINFO {}
unsafe impl Pod for D3DKMT_ADAPTERREGISTRYINFO {}
unsafe impl Pod for D3DKMT_SEGMENTSIZEINFO {}
unsafe impl Pod for D3DKMT_QUERYSTATISTICS {}
unsafe impl Pod for AdapterPerfData {}
unsafe impl Pod for AdapterPerfDataCaps {}

/// A zero-filled value of a `Pod` type.
fn zeroed<T: Pod>() -> T {
    // SAFETY: `Pod` guarantees that the all-zero bit pattern is a valid `T`.
    unsafe { std::mem::zeroed() }
}

/// D3DKMT_ADAPTER_PERFDATA from the Windows SDK header d3dkmthk.h (10.0.26100.0). windows-sys 0.61
/// does not generate it, so the layout is declared here and pinned by the assertions below.
/// Only some fields are read; the others keep the layout exact.
#[allow(dead_code)]
#[derive(Clone, Copy)]
#[repr(C)]
struct AdapterPerfData {
    physical_adapter_index: u32,
    memory_frequency_hz: u64,
    max_memory_frequency_hz: u64,
    max_memory_frequency_oc_hz: u64,
    memory_bandwidth_bytes: u64,
    pcie_bandwidth_bytes: u64,
    fan_rpm: u32,
    /// Power draw in tenths of a percent. The header gives no watts, so power is never reported.
    power_tenths_percent: u32,
    /// Temperature in tenths of a degree Celsius; zero when the driver reports none.
    temperature_deci_c: u32,
    power_state_override: u8,
}

/// D3DKMT_ADAPTER_PERFDATACAPS from the same header: the limits of the adapter. A maximum fan speed
/// above zero means that the adapter has a fan.
#[allow(dead_code)]
#[derive(Clone, Copy)]
#[repr(C)]
struct AdapterPerfDataCaps {
    physical_adapter_index: u32,
    max_memory_bandwidth_bytes: u64,
    max_pcie_bandwidth_bytes: u64,
    max_fan_rpm: u32,
    temperature_max_deci_c: u32,
    temperature_warning_deci_c: u32,
}

const _: () = assert!(size_of::<AdapterPerfData>() == 64);
const _: () = assert!(offset_of!(AdapterPerfData, temperature_deci_c) == 56);
const _: () = assert!(size_of::<AdapterPerfDataCaps>() == 40);

/// Turns an NTSTATUS into a `Result`. As NT_SUCCESS defines it, a non-negative status is success.
fn status_result(status: NtStatus) -> Result<(), NtStatus> {
    if status >= 0 {
        Ok(())
    } else {
        Err(status)
    }
}

/// True when a status says that the adapter is gone and the adapter list must be read again.
fn is_device_lost(status: NtStatus) -> bool {
    status == STATUS_DEVICE_REMOVED || status == STATUS_INVALID_HANDLE
}

/// An open D3DKMT adapter handle, closed with `D3DKMTCloseAdapter` when dropped.
struct AdapterHandle(u32);

impl Drop for AdapterHandle {
    fn drop(&mut self) {
        let close = D3DKMT_CLOSEADAPTER { hAdapter: self.0 };
        // SAFETY: the handle came from D3DKMTEnumAdapters2 and is closed only here.
        unsafe { D3DKMTCloseAdapter(&close) };
    }
}

/// Every adapter the system reports, with its LUID. Each handle closes when its entry is dropped.
fn enumerate_adapters() -> Result<Vec<(AdapterHandle, LUID)>, NtStatus> {
    let mut infos: Vec<D3DKMT_ADAPTERINFO> = (0..MAX_ADAPTERS).map(|_| zeroed()).collect();
    let mut request = D3DKMT_ENUMADAPTERS2 {
        NumAdapters: MAX_ADAPTERS as u32,
        pAdapters: infos.as_mut_ptr(),
    };
    // SAFETY: `pAdapters` points to MAX_ADAPTERS entries, and the call writes at most NumAdapters of them.
    let status = unsafe { D3DKMTEnumAdapters2(&mut request) };
    status_result(status)?;
    let count = (request.NumAdapters as usize).min(infos.len());
    Ok(infos
        .iter()
        .take(count)
        .map(|info| (AdapterHandle(info.hAdapter), info.AdapterLuid))
        .collect())
}

/// Runs D3DKMTQueryStatistics. The driver writes the result into `stats`.
fn query_statistics(stats: &mut D3DKMT_QUERYSTATISTICS) -> Result<(), NtStatus> {
    let pointer: *const D3DKMT_QUERYSTATISTICS = from_mut(stats);
    // SAFETY: the pointer refers to `stats`, which is alive for the call.
    let status = unsafe { D3DKMTQueryStatistics(pointer) };
    status_result(status)
}

/// Reads one structure of an adapter with D3DKMTQueryAdapterInfo; `kind` says which one.
fn query_adapter_info<T: Pod>(adapter: u32, kind: KMTQUERYADAPTERINFOTYPE) -> Result<T, NtStatus> {
    let mut data: T = zeroed();
    let mut query = D3DKMT_QUERYADAPTERINFO {
        hAdapter: adapter,
        Type: kind,
        pPrivateDriverData: from_mut(&mut data).cast(),
        PrivateDriverDataSize: size_of::<T>() as u32,
    };
    // SAFETY: the driver writes at most PrivateDriverDataSize bytes, which is the size of `data`.
    let status = unsafe { D3DKMTQueryAdapterInfo(&mut query) };
    status_result(status)?;
    Ok(data)
}

/// Engine node and segment counts of an adapter, from D3DKMT_QUERYSTATISTICS_ADAPTER.
fn adapter_counts(luid: LUID) -> Result<(u32, u32), NtStatus> {
    let mut stats: D3DKMT_QUERYSTATISTICS = zeroed();
    stats.Type = D3DKMT_QUERYSTATISTICS_ADAPTER;
    stats.AdapterLuid = luid;
    query_statistics(&mut stats)?;
    // SAFETY: the ADAPTER query fills the AdapterInformation member.
    let info = unsafe { stats.QueryResult.AdapterInformation };
    Ok((info.NodeCount, info.NbSegments))
}

/// Running time and core clock of one engine node.
struct NodeSample {
    running_100ns: i64,
    frequency_hz: u64,
}

/// Reads one engine node with D3DKMT_QUERYSTATISTICS_NODE.
fn query_node(luid: LUID, node: u32) -> Result<NodeSample, NtStatus> {
    let mut stats: D3DKMT_QUERYSTATISTICS = zeroed();
    stats.Type = D3DKMT_QUERYSTATISTICS_NODE;
    stats.AdapterLuid = luid;
    stats.Anonymous.QueryNode.NodeId = node;
    query_statistics(&mut stats)?;
    // SAFETY: the NODE query fills the NodeInformation member.
    let info = unsafe { stats.QueryResult.NodeInformation };
    Ok(NodeSample {
        running_100ns: info.GlobalInformation.RunningTime,
        frequency_hz: info.NodePerfData.Frequency,
    })
}

/// Aperture flag and resident bytes of one memory segment. Aperture 0 is local (dedicated) memory.
struct SegmentSample {
    aperture: u32,
    resident: u64,
}

/// Reads one memory segment with D3DKMT_QUERYSTATISTICS_SEGMENT.
fn query_segment(luid: LUID, segment: u32) -> Result<SegmentSample, NtStatus> {
    let mut stats: D3DKMT_QUERYSTATISTICS = zeroed();
    stats.Type = D3DKMT_QUERYSTATISTICS_SEGMENT;
    stats.AdapterLuid = luid;
    stats.Anonymous.QuerySegment.SegmentId = segment;
    query_statistics(&mut stats)?;
    // SAFETY: the SEGMENT query fills the SegmentInformation member.
    let info = unsafe { stats.QueryResult.SegmentInformation };
    Ok(SegmentSample {
        aperture: info.Aperture,
        resident: info.BytesResident,
    })
}

/// Reads the performance data of an adapter (temperature, memory clock, fan speed).
fn query_perf_data(adapter: u32) -> Result<AdapterPerfData, NtStatus> {
    query_adapter_info(adapter, KMTQAITYPE_ADAPTERPERFDATA)
}

/// Text of a fixed-size UTF-16 buffer, up to its first zero unit.
fn from_wide(buffer: &[u16]) -> String {
    let end = buffer
        .iter()
        .position(|&unit| unit == 0)
        .unwrap_or(buffer.len());
    String::from_utf16_lossy(&buffer[..end])
}

/// The LUID as one number, the key of the slot table and of the per-adapter state.
fn luid_key(luid: LUID) -> u64 {
    (u64::from(luid.HighPart as u32) << 32) | u64::from(luid.LowPart)
}

/// One GPU. Its handle closes when the entry is dropped.
struct Adapter {
    handle: AdapterHandle,
    luid: LUID,
    key: u64,
    slot: u8,
    name: String,
    kind: GpuKind,
    /// Dedicated (local) video memory in bytes, from the segment size query.
    dedicated_bytes: Option<u64>,
    nodes: u32,
    segments: u32,
    caps: Option<AdapterPerfDataCaps>,
    /// Monotonic time of the previous usage read and the running time of each node at that time.
    previous: Option<(u64, Vec<Option<i64>>)>,
    /// A buffer that the next usage read fills, recycled from the previous one so that a tick does not
    /// allocate.
    spare: Vec<Option<i64>>,
}

/// Reads the static facts of an enumerated adapter. Returns `None` for an adapter that is not a GPU
/// (the software adapter, or one without a render engine); the handle closes then.
fn open_adapter(handle: AdapterHandle, luid: LUID) -> Option<Adapter> {
    let type_bits = query_adapter_info::<u32>(handle.0, KMTQAITYPE_ADAPTERTYPE).ok();
    if type_bits.is_some_and(is_excluded_type) {
        return None;
    }
    let name =
        query_adapter_info::<D3DKMT_ADAPTERREGISTRYINFO>(handle.0, KMTQAITYPE_ADAPTERREGISTRYINFO)
            .map(|info| from_wide(&info.AdapterString))
            .unwrap_or_default();
    let dedicated_bytes =
        query_adapter_info::<D3DKMT_SEGMENTSIZEINFO>(handle.0, KMTQAITYPE_GETSEGMENTSIZE)
            .map(|info| info.DedicatedVideoMemorySize)
            .ok();
    let caps =
        query_adapter_info::<AdapterPerfDataCaps>(handle.0, KMTQAITYPE_ADAPTERPERFDATA_CAPS).ok();
    let (nodes, segments) = adapter_counts(luid).unwrap_or((0, 0));
    Some(Adapter {
        handle,
        luid,
        key: luid_key(luid),
        slot: 0,
        name,
        kind: classify_kind(type_bits),
        dedicated_bytes,
        nodes: nodes.min(MAX_NODES),
        segments: segments.min(MAX_SEGMENTS),
        caps,
        previous: None,
        spare: Vec::new(),
    })
}

/// True for an adapter that is not a GPU: the software adapter, or one with no render engine.
fn is_excluded_type(type_bits: u32) -> bool {
    type_bits & ADAPTER_TYPE_SOFTWARE_DEVICE != 0 || type_bits & ADAPTER_TYPE_RENDER_SUPPORTED == 0
}

/// Integrated when the adapter has the HybridIntegrated flag and not HybridDiscrete. Every other
/// adapter, including one whose type query failed, is treated as discrete.
fn classify_kind(type_bits: Option<u32>) -> GpuKind {
    match type_bits {
        Some(bits)
            if bits & ADAPTER_TYPE_HYBRID_INTEGRATED != 0
                && bits & ADAPTER_TYPE_HYBRID_DISCRETE == 0 =>
        {
            GpuKind::Integrated
        }
        _ => GpuKind::Discrete,
    }
}

/// Keeps every remembered slot of an adapter that is still present and gives a slot to each new one.
/// `present` holds the keys of the adapters now found, sorted; only the first `MAX_GPUS` can get a
/// slot. A new adapter takes the lowest slot that no remembered adapter holds. When all four slots
/// are held, it takes the slot of a remembered adapter that is absent now.
fn assign_slots(remembered: &[(u64, u8)], present: &[u64]) -> Vec<(u64, u8)> {
    let mut table = remembered.to_vec();
    for &key in present.iter().take(MAX_GPUS) {
        if table.iter().any(|&(known, _)| known == key) {
            continue;
        }
        let free = (0..MAX_GPUS as u8).find(|slot| table.iter().all(|&(_, held)| held != *slot));
        match free {
            Some(slot) => table.push((key, slot)),
            None => {
                if let Some(entry) = table.iter_mut().find(|entry| !present.contains(&entry.0)) {
                    entry.0 = key;
                }
            }
        }
    }
    table
}

/// Temperature in degrees Celsius from tenths of a degree. Zero means that the driver reports none.
fn temperature_from_deci(deci_celsius: u32) -> Option<f32> {
    (deci_celsius > 0).then_some(deci_celsius as f32 / 10.0)
}

/// Core clock in MHz: node 0 (the 3D engine) when it reports one, else the memory clock.
fn clock_mhz(core_hz: Option<u64>, memory_hz: Option<u64>) -> Option<f32> {
    core_hz
        .filter(|hz| *hz > 0)
        .or(memory_hz.filter(|hz| *hz > 0))
        .map(|hz| (hz as f64 / 1_000_000.0) as f32)
}

/// Usage in percent of the busiest engine node over `elapsed_ms`, clamped to 0 to 100.
///
/// `before` and `after` hold each node's running time in 100 ns units, `None` where its query failed.
/// A node whose counter went backwards was reset, and a node without two readings is left out. The
/// result is `None` when no time has elapsed, when the node counts differ, or when no node has a valid
/// pair of readings.
fn usage_from_running_times(
    before: &[Option<i64>],
    after: &[Option<i64>],
    elapsed_ms: u64,
) -> Option<f32> {
    if elapsed_ms == 0 || before.len() != after.len() {
        return None;
    }
    let window_100ns = elapsed_ms as f64 * HUNDRED_NS_PER_MS;
    let mut busiest: Option<f64> = None;
    for (old, new) in before.iter().zip(after) {
        let (Some(old), Some(new)) = (*old, *new) else {
            continue;
        };
        let Some(delta) = new.checked_sub(old) else {
            continue;
        };
        if delta < 0 {
            // The counter went backwards: it was reset, so this node has no delta.
            continue;
        }
        let percent = delta as f64 / window_100ns * 100.0;
        busiest = Some(busiest.map_or(percent, |best| best.max(percent)));
    }
    busiest.map(|percent| percent.clamp(0.0, 100.0) as f32)
}

/// Resident bytes of the local segments, summed: the memory the driver keeps in video memory, which
/// is the figure Task Manager's "Dedicated GPU memory" follows (spec FR-003). `None` when a segment
/// query failed (the sum would undercount) or when the adapter reports no local segment. Every item is
/// consumed, so a failing query does not stop the others from being read.
fn local_resident(
    segments: impl IntoIterator<Item = Result<SegmentSample, NtStatus>>,
) -> Option<u64> {
    let mut total = 0u64;
    let mut has_local = false;
    let mut complete = true;
    for segment in segments {
        match segment {
            Ok(sample) if sample.aperture == 0 => {
                total = total.saturating_add(sample.resident);
                has_local = true;
            }
            Ok(_) => {}
            Err(_) => complete = false,
        }
    }
    (complete && has_local).then_some(total)
}

/// The GPU readings that one sample asks for, from the GPU flags of `SourceSet`.
#[derive(Clone, Copy)]
struct Reads {
    /// Usage: every engine node is read.
    usage: bool,
    /// Video memory: the segments are read.
    vram: bool,
    /// Temperature: the performance data is read.
    temperature: bool,
    /// Core clock and fan (the panel): the performance data, and node 0 when usage is not read.
    detail: bool,
}

impl Reads {
    fn of(wanted: SourceSet) -> Reads {
        Reads {
            usage: wanted.contains(SourceSet::GPU),
            vram: wanted.contains(SourceSet::GPU_VRAM),
            temperature: wanted.contains(SourceSet::GPU_TEMP),
            detail: wanted.contains(SourceSet::GPU_DETAIL),
        }
    }

    /// True when the performance data is needed: for the temperature, and for the clock and fan.
    fn needs_performance_data(self) -> bool {
        self.temperature || self.detail
    }
}

/// True when the adapter list is due again: never read, `ENUMERATION_INTERVAL_MS` after the last read,
/// or when the monotonic clock went backwards.
fn enumeration_due(last_ms: Option<u64>, now_ms: u64) -> bool {
    match last_ms {
        None => true,
        Some(last) => now_ms < last || now_ms - last >= ENUMERATION_INTERVAL_MS,
    }
}

/// The reading of one GPU for one sample, and whether one of its queries reported a removed device.
struct Reading {
    key: u64,
    info: GpuInfo,
    lost: bool,
}

/// Reads one GPU, as far as `reads` asks. Updates the usage state of the adapter for the next usage
/// read. A reading that was not asked for stays `None`, and its query is not made.
fn read_adapter(adapter: &mut Adapter, reads: Reads, now_ms: u64) -> Reading {
    let mut lost = false;

    // Usage: one call per engine node. Node 0 also gives the core clock of the detail.
    let mut usage = None;
    let mut core_hz = None;
    if reads.usage {
        let mut running = std::mem::take(&mut adapter.spare);
        running.clear();
        for node in 0..adapter.nodes {
            match query_node(adapter.luid, node) {
                Ok(sample) => {
                    if node == 0 {
                        core_hz = Some(sample.frequency_hz);
                    }
                    running.push(Some(sample.running_100ns));
                }
                Err(status) => {
                    lost |= is_device_lost(status);
                    running.push(None);
                }
            }
        }
        if let Some((before_ms, before)) = adapter.previous.take() {
            usage = usage_from_running_times(&before, &running, now_ms.saturating_sub(before_ms));
            adapter.spare = before;
        }
        adapter.previous = Some((now_ms, running));
    } else if reads.detail && adapter.nodes > 0 {
        match query_node(adapter.luid, 0) {
            Ok(sample) => core_hz = Some(sample.frequency_hz),
            Err(status) => lost |= is_device_lost(status),
        }
    }

    let perf = if reads.needs_performance_data() {
        match query_perf_data(adapter.handle.0) {
            Ok(perf) => Some(perf),
            Err(status) => {
                lost |= is_device_lost(status);
                None
            }
        }
    } else {
        None
    };

    // Video memory: every segment is read, so that a failed query is seen and the value is unknown.
    let vram_used_bytes = if reads.vram {
        local_resident((0..adapter.segments).map(|segment| {
            let result = query_segment(adapter.luid, segment);
            if let Err(status) = result {
                lost |= is_device_lost(status);
            }
            result
        }))
    } else {
        None
    };

    let has_fan = adapter.caps.is_some_and(|caps| caps.max_fan_rpm > 0);
    let info = GpuInfo {
        slot: adapter.slot,
        name: adapter.name.clone(),
        kind: adapter.kind,
        usage_pct: usage,
        vram_used_bytes,
        vram_total_bytes: if reads.vram {
            adapter.dedicated_bytes.filter(|bytes| *bytes > 0)
        } else {
            None
        },
        temperature_c: if reads.temperature {
            perf.and_then(|perf| temperature_from_deci(perf.temperature_deci_c))
        } else {
            None
        },
        clock_mhz: if reads.detail {
            clock_mhz(core_hz, perf.map(|perf| perf.memory_frequency_hz))
        } else {
            None
        },
        // The driver reports a percentage of the maximum, not watts (see the module comment).
        power_w: None,
        fan_rpm: if reads.detail && has_fan {
            perf.map(|perf| perf.fan_rpm as f32)
        } else {
            None
        },
    };
    Reading {
        key: adapter.key,
        info,
        lost,
    }
}

/// The facts of a GPU that do not change between samples, for `probe`.
fn static_info(adapter: &Adapter) -> GpuInfo {
    GpuInfo {
        slot: adapter.slot,
        name: adapter.name.clone(),
        kind: adapter.kind,
        usage_pct: None,
        vram_used_bytes: None,
        vram_total_bytes: adapter.dedicated_bytes.filter(|bytes| *bytes > 0),
        temperature_c: None,
        clock_mhz: None,
        power_w: None,
        fan_rpm: None,
    }
}

/// Samples the GPUs. It keeps the adapter handles open between calls, and the node running times of
/// the last sample for the usage delta. Handles close when the sampler is dropped.
#[derive(Default)]
pub struct GpuSampler {
    adapters: Vec<Adapter>,
    /// Slot of every adapter seen so far, by LUID key, at most one entry per slot.
    remembered: Vec<(u64, u8)>,
    /// Monotonic time of the last enumeration, `None` before the first one.
    last_enumeration_ms: Option<u64>,
}

impl GpuSampler {
    /// Creates a sampler. No adapter is opened until `probe` or the first `sample`.
    pub fn new() -> Self {
        Self::default()
    }

    /// Enumerates the GPUs and reports them with their static facts. Returns `NoHardware` when none
    /// is present, including when the enumeration itself fails.
    pub fn probe(&mut self) -> (Sampled<()>, Vec<GpuInfo>) {
        self.refresh();
        if self.adapters.is_empty() {
            return (Err(Reason::NoHardware), Vec::new());
        }
        (Ok(()), self.adapters.iter().map(static_info).collect())
    }

    /// Reads every GPU, and only the readings that `wanted` asks for: usage (`GPU`), video memory
    /// (`GPU_VRAM`), temperature (`GPU_TEMP`) and the core clock and fan speed (`GPU_DETAIL`). Usage is
    /// the change since the previous usage read. `now_mono_ms` is the shell's monotonic clock. A removed
    /// GPU leaves the list in the same call; `NoHardware` is returned when no GPU is present.
    pub fn sample(&mut self, wanted: SourceSet, now_mono_ms: u64) -> Sampled<GpuReading> {
        let reads = Reads::of(wanted);
        if enumeration_due(self.last_enumeration_ms, now_mono_ms) {
            self.last_enumeration_ms = Some(now_mono_ms);
            self.refresh();
        }
        let mut readings: Vec<Reading> = self
            .adapters
            .iter_mut()
            .map(|adapter| read_adapter(adapter, reads, now_mono_ms))
            .collect();
        if readings.iter().any(|reading| reading.lost) {
            self.last_enumeration_ms = Some(now_mono_ms);
            self.refresh();
            readings.retain(|reading| {
                self.adapters
                    .iter()
                    .any(|adapter| adapter.key == reading.key)
            });
            for reading in &mut readings {
                if let Some(adapter) = self
                    .adapters
                    .iter()
                    .find(|adapter| adapter.key == reading.key)
                {
                    reading.info.slot = adapter.slot;
                }
            }
        }
        if readings.is_empty() {
            return Err(Reason::NoHardware);
        }
        Ok(GpuReading {
            gpus: readings.into_iter().map(|reading| reading.info).collect(),
        })
    }

    /// Replaces the adapter list with a fresh enumeration. Slots of adapters that are still present
    /// are kept, and the node running times of each adapter carry over, so the next usage is a delta.
    fn refresh(&mut self) {
        let opened: Vec<Adapter> = enumerate_adapters()
            .unwrap_or_default()
            .into_iter()
            .filter_map(|(handle, luid)| open_adapter(handle, luid))
            .collect();
        let mut present: Vec<u64> = opened.iter().map(|adapter| adapter.key).collect();
        present.sort_unstable();
        let table = assign_slots(&self.remembered, &present);

        let mut old = std::mem::take(&mut self.adapters);
        let mut next: Vec<Adapter> = Vec::new();
        for mut adapter in opened {
            let Some(&(_, slot)) = table.iter().find(|(key, _)| *key == adapter.key) else {
                continue;
            };
            adapter.slot = slot;
            if let Some(previous) = old
                .iter_mut()
                .find(|candidate| candidate.key == adapter.key)
                .and_then(|candidate| candidate.previous.take())
            {
                adapter.previous = Some(previous);
            }
            next.push(adapter);
        }
        next.sort_unstable_by_key(|adapter| adapter.slot);
        self.adapters = next;
        self.remembered = table;
    }
}

#[cfg(test)]
mod tests {
    use std::time::{Duration, Instant};

    use super::*;

    /// Asserts that a usage is present and equal to `expected` within a small tolerance.
    fn assert_usage(actual: Option<f32>, expected: f32) {
        match actual {
            Some(value) => assert!(
                (value - expected).abs() < 1e-3,
                "usage {value} is not {expected}"
            ),
            None => panic!("usage is None, expected {expected}"),
        }
    }

    /// The slot of the adapter with `key` in a slot table.
    fn slot_of(table: &[(u64, u8)], key: u64) -> Option<u8> {
        table
            .iter()
            .find(|(known, _)| *known == key)
            .map(|(_, slot)| *slot)
    }

    fn elapsed_ms(started: Instant) -> u64 {
        started.elapsed().as_millis() as u64
    }

    // Usage from running-time deltas. One millisecond is 10,000 units of 100 ns, so 100 ms of
    // wall-clock time is 1,000,000 units.

    #[test]
    fn usage_is_the_busiest_node() {
        let before = [Some(0), Some(0), Some(0)];
        let after = [Some(100_000), Some(500_000), Some(200_000)];
        // The nodes are at 10, 50 and 20 percent; the GPU usage is the maximum.
        assert_usage(usage_from_running_times(&before, &after, 100), 50.0);
    }

    #[test]
    fn usage_is_the_running_time_delta_over_wall_clock() {
        assert_usage(
            usage_from_running_times(&[Some(1_000)], &[Some(251_000)], 100),
            25.0,
        );
    }

    #[test]
    fn idle_node_has_zero_usage() {
        assert_usage(
            usage_from_running_times(&[Some(7_000)], &[Some(7_000)], 100),
            0.0,
        );
    }

    #[test]
    fn usage_is_clamped_to_one_hundred_percent() {
        // Several queues of one node can run at once, so the running time can exceed wall-clock time.
        assert_usage(
            usage_from_running_times(&[Some(0)], &[Some(5_000_000)], 100),
            100.0,
        );
    }

    #[test]
    fn zero_elapsed_time_gives_no_usage() {
        assert_eq!(
            usage_from_running_times(&[Some(0)], &[Some(100_000)], 0),
            None
        );
    }

    #[test]
    fn counter_reset_gives_no_usage() {
        // A counter that went backwards was reset or the adapter was replaced: there is no delta.
        assert_eq!(
            usage_from_running_times(&[Some(5_000)], &[Some(1_000)], 100),
            None
        );
    }

    #[test]
    fn a_reset_node_is_left_out_of_the_maximum() {
        let before = [Some(5_000), Some(0)];
        let after = [Some(1_000), Some(100_000)];
        assert_usage(usage_from_running_times(&before, &after, 100), 10.0);
    }

    #[test]
    fn a_node_without_two_readings_gives_no_usage() {
        assert_eq!(
            usage_from_running_times(&[None], &[Some(100_000)], 100),
            None
        );
        assert_eq!(usage_from_running_times(&[Some(0)], &[None], 100), None);
    }

    #[test]
    fn a_change_in_node_count_gives_no_usage() {
        assert_eq!(
            usage_from_running_times(&[Some(0)], &[Some(0), Some(0)], 100),
            None
        );
    }

    // Slot assignment: stable across an adapter leaving and returning.

    #[test]
    fn first_adapters_take_slots_in_key_order() {
        let table = assign_slots(&[], &[10, 20]);
        assert_eq!(slot_of(&table, 10), Some(0));
        assert_eq!(slot_of(&table, 20), Some(1));
    }

    #[test]
    fn a_slot_survives_its_adapter_leaving_and_returning() {
        let first = assign_slots(&[], &[10, 20]);
        let while_20_absent = assign_slots(&first, &[10]);
        assert_eq!(slot_of(&while_20_absent, 10), Some(0));
        let back = assign_slots(&while_20_absent, &[10, 20]);
        assert_eq!(slot_of(&back, 10), Some(0));
        assert_eq!(slot_of(&back, 20), Some(1));
    }

    #[test]
    fn a_new_adapter_takes_the_lowest_slot_no_remembered_adapter_holds() {
        // 20 is absent but remembered in slot 1, so the new adapter 30 gets slot 2.
        let table = assign_slots(&[(10, 0), (20, 1)], &[10, 30]);
        assert_eq!(slot_of(&table, 10), Some(0));
        assert_eq!(slot_of(&table, 30), Some(2));
    }

    #[test]
    fn a_new_adapter_reuses_an_absent_slot_when_all_four_are_held() {
        let remembered = [(10, 0), (20, 1), (30, 2), (40, 3)];
        let table = assign_slots(&remembered, &[10, 20, 30, 50]);
        assert_eq!(slot_of(&table, 50), Some(3));
        assert_eq!(slot_of(&table, 40), None);
        assert_eq!(slot_of(&table, 10), Some(0));
        assert_eq!(slot_of(&table, 20), Some(1));
        assert_eq!(slot_of(&table, 30), Some(2));
    }

    #[test]
    fn at_most_four_adapters_get_a_slot() {
        let table = assign_slots(&[], &[1, 2, 3, 4, 5]);
        assert_eq!(table.len(), 4);
        assert_eq!(slot_of(&table, 5), None);
    }

    // Kind, exclusion and the scale of the driver's values.

    #[test]
    fn hybrid_flags_classify_the_adapter() {
        // NVIDIA GeForce RTX 4080 SUPER on the development machine: HybridDiscrete.
        assert_eq!(classify_kind(Some(0x0000_231B)), GpuKind::Discrete);
        // AMD Radeon(TM) Graphics on the development machine: HybridIntegrated.
        assert_eq!(classify_kind(Some(0x0000_2323)), GpuKind::Integrated);
        // No hybrid flag: a standalone adapter.
        assert_eq!(classify_kind(Some(0x0000_2000)), GpuKind::Discrete);
        // The type query failed.
        assert_eq!(classify_kind(None), GpuKind::Discrete);
    }

    #[test]
    fn software_and_display_only_adapters_are_excluded() {
        // Microsoft Basic Render Driver: RenderSupported, SoftwareDevice, ACGSupported.
        assert!(is_excluded_type(0x0000_0105));
        // Display only, with no render engine.
        assert!(is_excluded_type(0x0000_0002));
        assert!(!is_excluded_type(0x0000_231B));
        assert!(!is_excluded_type(0x0000_2323));
    }

    #[test]
    fn temperature_converts_tenths_of_a_degree() {
        let celsius = temperature_from_deci(356).expect("35.6 C is reported");
        assert!((celsius - 35.6).abs() < 1e-4, "got {celsius}");
        // The driver reports zero when it has no reading.
        assert_eq!(temperature_from_deci(0), None);
    }

    #[test]
    fn clock_is_the_core_clock_else_the_memory_clock() {
        assert_eq!(clock_mhz(Some(210_000_000), Some(405_000_000)), Some(210.0));
        assert_eq!(clock_mhz(Some(0), Some(405_000_000)), Some(405.0));
        assert_eq!(clock_mhz(None, Some(405_000_000)), Some(405.0));
        assert_eq!(clock_mhz(None, None), None);
    }

    // VRAM used is the resident bytes of the local segments. Committed and resident bytes differ on
    // both GPUs (spike: NVIDIA 939 MiB committed, 2269 MiB resident), so the tests use resident values
    // that differ from any committed figure.

    #[test]
    fn vram_used_sums_the_resident_bytes_of_the_local_segments_only() {
        let segments = [
            Ok(SegmentSample {
                aperture: 0,
                resident: 300,
            }),
            Ok(SegmentSample {
                aperture: 1,
                resident: 9_000,
            }),
            Ok(SegmentSample {
                aperture: 0,
                resident: 70,
            }),
        ];
        assert_eq!(local_resident(segments), Some(370));
    }

    #[test]
    fn vram_used_is_unknown_when_a_segment_query_failed() {
        let segments = [
            Ok(SegmentSample {
                aperture: 0,
                resident: 300,
            }),
            Err(0xC000_000D_u32 as i32),
        ];
        assert_eq!(local_resident(segments), None);
    }

    #[test]
    fn vram_used_is_unknown_without_a_local_segment() {
        let segments = [Ok(SegmentSample {
            aperture: 1,
            resident: 9_000,
        })];
        assert_eq!(local_resident(segments), None);
    }

    #[test]
    fn each_gpu_flag_reads_only_its_own_queries() {
        let usage = Reads::of(SourceSet::GPU);
        assert!(usage.usage && !usage.vram && !usage.temperature && !usage.detail);
        let vram = Reads::of(SourceSet::GPU_VRAM);
        assert!(!vram.usage && vram.vram && !vram.temperature && !vram.detail);
        let temperature = Reads::of(SourceSet::GPU_TEMP);
        assert!(!temperature.usage && !temperature.vram && temperature.temperature);
        assert!(!temperature.detail);
        let detail = Reads::of(SourceSet::GPU_DETAIL);
        assert!(!detail.usage && !detail.vram && !detail.temperature && detail.detail);
        // Temperature, clock and fan come from the performance data; usage needs the engine walk.
        assert!(!usage.needs_performance_data());
        assert!(!vram.needs_performance_data());
        assert!(temperature.needs_performance_data());
        assert!(detail.needs_performance_data());
    }

    #[test]
    fn enumeration_repeats_every_thirty_seconds() {
        assert!(enumeration_due(None, 0));
        assert!(!enumeration_due(Some(0), 29_999));
        assert!(enumeration_due(Some(0), 30_000));
        // The monotonic clock went backwards: read again.
        assert!(enumeration_due(Some(60_000), 10));
    }

    /// Live check: each GPU flag fills its own fields and leaves the others `None`.
    #[test]
    fn live_gpu_flags_fill_only_their_fields() {
        let started = Instant::now();
        let mut sampler = GpuSampler::new();
        let (probe, infos) = sampler.probe();
        assert_eq!(probe, Ok(()));
        assert!(!infos.is_empty(), "no GPU was found");

        // Usage needs a baseline, so the first call only sets it.
        let _ = sampler.sample(SourceSet::GPU, elapsed_ms(started));
        std::thread::sleep(Duration::from_millis(200));

        let usage = sampler
            .sample(SourceSet::GPU, elapsed_ms(started))
            .expect("a usage reading");
        for gpu in &usage.gpus {
            assert!(gpu.usage_pct.is_some(), "usage of {}", gpu.name);
            assert!(gpu.vram_used_bytes.is_none() && gpu.vram_total_bytes.is_none());
            assert!(gpu.temperature_c.is_none() && gpu.clock_mhz.is_none());
            assert!(gpu.fan_rpm.is_none() && gpu.power_w.is_none());
        }

        let vram = sampler
            .sample(SourceSet::GPU_VRAM, elapsed_ms(started))
            .expect("a video memory reading");
        for gpu in &vram.gpus {
            assert!(gpu.usage_pct.is_none(), "usage read without GPU");
            assert!(gpu.vram_total_bytes.is_some_and(|bytes| bytes > 0));
            assert!(gpu.vram_used_bytes.is_some(), "vram of {}", gpu.name);
            assert!(gpu.temperature_c.is_none() && gpu.clock_mhz.is_none());
        }

        let temperature = sampler
            .sample(SourceSet::GPU_TEMP, elapsed_ms(started))
            .expect("a temperature reading");
        for gpu in &temperature.gpus {
            assert!(gpu.usage_pct.is_none() && gpu.vram_used_bytes.is_none());
            assert!(gpu.vram_total_bytes.is_none() && gpu.clock_mhz.is_none());
        }
    }

    /// Live check on this machine: an NVIDIA RTX 4080 SUPER and an AMD Radeon integrated GPU.
    #[test]
    fn live_gpus_report_name_vram_and_usage() {
        let started = Instant::now();
        let mut sampler = GpuSampler::new();

        let (probe, infos) = sampler.probe();
        assert_eq!(probe, Ok(()));
        assert!(!infos.is_empty(), "no GPU was found");
        for info in &infos {
            assert!(
                !info.name.is_empty(),
                "GPU in slot {} has no name",
                info.slot
            );
            assert!(
                info.vram_total_bytes.is_some_and(|bytes| bytes > 0),
                "GPU {} reports no video memory",
                info.name
            );
        }

        // The first reading only sets the baseline for the usage delta.
        let _ = sampler.sample(SourceSet::GPU, elapsed_ms(started));
        std::thread::sleep(Duration::from_millis(200));
        let reading = sampler
            .sample(SourceSet::GPU, elapsed_ms(started))
            .expect("a GPU reading after the probe");
        assert_eq!(reading.gpus.len(), infos.len());
        for gpu in &reading.gpus {
            let usage = gpu.usage_pct.expect("usage after a 200 ms interval");
            assert!(
                (0.0..=100.0).contains(&usage),
                "usage {usage} of {} is out of range",
                gpu.name
            );
        }
    }
}
