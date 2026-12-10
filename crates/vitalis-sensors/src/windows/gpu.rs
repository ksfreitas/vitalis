//! GPU usage, video memory, temperature and, for the panel, core clock and fan speed, through D3DKMT.
//!
//! Adapters come from `D3DKMTEnumAdapters2`. The software adapter (the Microsoft Basic Render Driver)
//! and adapters without a render engine are left out. Usage is the busiest engine node's running time
//! over the time since its own previous read (see `should_read_node` for the schedule). The first reading
//! of an adapter has no usage. Video memory used is the resident bytes of the local (dedicated) segments;
//! video memory total
//! is the dedicated segment size. Temperature, clock and fan come from `KMTQAITYPE_ADAPTERPERFDATA`.
//! Power is not read from D3DKMT: its figure is a percentage of an unknown maximum, not watts, and the spec
//! forbids inventing a number (FR-003). NVIDIA board power comes from NVML through `set_power` (see nvml.rs).
//!
//! Each reading is taken only when its flag is wanted (`GPU`, `GPU_VRAM`, `GPU_TEMP`, `GPU_DETAIL`).
//! Usage is the expensive one: every engine node read is one D3DKMT call of about 0.5 ms. The 3D node is
//! read on every tick and the other nodes less often, staggered (`should_read_node`); the GPU panel reads
//! every node on every tick.
//!
//! Adapters are enumerated again every 30 seconds of monotonic time, and at once when a query reports a
//! removed device, so GPUs that appear or disappear are followed without a restart. Slots 0 to 3 are
//! assigned in adapter LUID order and kept for each LUID while the process runs. Adapter handles stay
//! open between samples and close when the sampler is dropped.

use std::mem::offset_of;
use std::ptr::from_mut;

use windows_sys::Wdk::Graphics::Direct3D::{
    D3DKMTCloseAdapter, D3DKMTEnumAdapters2, D3DKMTQueryAdapterInfo, D3DKMTQueryStatistics,
    D3DKMT_ADAPTERADDRESS, D3DKMT_ADAPTERINFO, D3DKMT_ADAPTERREGISTRYINFO, D3DKMT_CLOSEADAPTER,
    D3DKMT_ENUMADAPTERS2, D3DKMT_NODEMETADATA, D3DKMT_QUERYADAPTERINFO, D3DKMT_QUERYSTATISTICS,
    D3DKMT_QUERYSTATISTICS_ADAPTER, D3DKMT_QUERYSTATISTICS_NODE, D3DKMT_QUERYSTATISTICS_SEGMENT,
    D3DKMT_SEGMENTSIZEINFO, DXGK_ENGINE_TYPE_3D, KMTQAITYPE_ADAPTERADDRESS,
    KMTQAITYPE_ADAPTERPERFDATA, KMTQAITYPE_ADAPTERPERFDATA_CAPS, KMTQAITYPE_ADAPTERREGISTRYINFO,
    KMTQAITYPE_ADAPTERTYPE, KMTQAITYPE_GETSEGMENTSIZE, KMTQAITYPE_NODEMETADATA,
    KMTQUERYADAPTERINFOTYPE,
};
use windows_sys::Win32::Foundation::{LUID, STATUS_DEVICE_REMOVED, STATUS_INVALID_HANDLE};

use super::nvml::PciAddress;
use crate::{releases_state, GpuInfo, GpuKind, GpuReading, Reason, Sampled, SourceSet};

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
unsafe impl Pod for D3DKMT_ADAPTERADDRESS {}
unsafe impl Pod for D3DKMT_ADAPTERREGISTRYINFO {}
unsafe impl Pod for D3DKMT_SEGMENTSIZEINFO {}
unsafe impl Pod for D3DKMT_QUERYSTATISTICS {}
unsafe impl Pod for AdapterPerfData {}
unsafe impl Pod for AdapterPerfDataCaps {}
// SAFETY: the node metadata is a node ordinal, a u32 engine type and UTF-16 units, so zero is valid.
unsafe impl Pod for D3DKMT_NODEMETADATA {}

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
    query_adapter_info_into(adapter, kind, &mut data)?;
    Ok(data)
}

/// Runs D3DKMTQueryAdapterInfo into `data`. The structure may hold an input on entry, such as a node ordinal.
fn query_adapter_info_into<T: Pod>(
    adapter: u32,
    kind: KMTQUERYADAPTERINFOTYPE,
    data: &mut T,
) -> Result<(), NtStatus> {
    let mut query = D3DKMT_QUERYADAPTERINFO {
        hAdapter: adapter,
        Type: kind,
        pPrivateDriverData: from_mut(data).cast(),
        PrivateDriverDataSize: size_of::<T>() as u32,
    };
    // SAFETY: the driver writes at most PrivateDriverDataSize bytes, which is the size of `data`.
    let status = unsafe { D3DKMTQueryAdapterInfo(&mut query) };
    status_result(status)
}

/// Engine type of one node (D3DKMT_NODEMETADATA), or `None` when the query fails. It is read when an
/// adapter is opened, and the usage state keeps the answer for as long as the node count is the same.
fn node_engine_type(adapter: u32, node: u32) -> Option<i32> {
    let mut meta: D3DKMT_NODEMETADATA = zeroed();
    meta.NodeOrdinalAndAdapterIndex = node;
    query_adapter_info_into(adapter, KMTQAITYPE_NODEMETADATA, &mut meta).ok()?;
    Some(meta.NodeData.EngineType)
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
    segments: u32,
    caps: Option<AdapterPerfDataCaps>,
    /// PCI bus, device and function (`KMTQAITYPE_ADAPTERADDRESS`), read once when the adapter is listed. `None`
    /// when the driver gives none. `set_power` matches NVML devices by it.
    pci: Option<PciAddress>,
    /// The usage state: the read count and, for each engine node, its kind, last reading and held percent.
    usage: UsageState,
    /// Engine node count, capped at `MAX_NODES`. Process GPU queries use the same count (see `SlotAdapter`).
    nodes: u32,
}

/// Reads the static facts of an enumerated adapter. Returns `None` for an adapter that is not a GPU
/// (the software adapter, or one without a render engine); the handle closes then.
fn open_adapter(handle: AdapterHandle, luid: LUID, carried: UsageState) -> Option<Adapter> {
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
    // The PCI address matches this adapter to an NVML device (`set_power`). It is read once, with the adapter.
    let pci = query_adapter_info::<D3DKMT_ADAPTERADDRESS>(handle.0, KMTQAITYPE_ADAPTERADDRESS)
        .ok()
        .map(|address| {
            (
                address.BusNumber,
                address.DeviceNumber,
                address.FunctionNumber,
            )
        });
    let (nodes, segments) = adapter_counts(luid).unwrap_or((0, 0));
    let nodes = nodes.min(MAX_NODES);
    // The engine types are queried only when there is no carried state for this node count.
    let usage = usage_for_nodes(carried, nodes, |node| {
        is_3d_engine(node_engine_type(handle.0, node), node)
    });
    Some(Adapter {
        handle,
        luid,
        key: luid_key(luid),
        slot: 0,
        name,
        kind: classify_kind(type_bits),
        dedicated_bytes,
        segments: segments.min(MAX_SEGMENTS),
        caps,
        pci,
        usage,
        nodes,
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

/// The NVML watts of each adapter, matched by PCI address. `addresses[i]` is the address of adapter `i`, or `None`
/// when the driver gave none. An adapter takes the watts of the first device with its address, and `None` without one.
fn power_of_adapters(
    addresses: &[Option<PciAddress>],
    devices: &[(PciAddress, f32)],
) -> Vec<Option<f32>> {
    addresses
        .iter()
        .map(|address| {
            let address = (*address)?;
            devices
                .iter()
                .find(|(device, _)| *device == address)
                .map(|(_, watts)| *watts)
        })
        .collect()
}

/// Usage reads of an engine node that is not the 3D engine happen on every this many ticks.
const OTHER_NODE_PERIOD: u64 = 4;

/// One engine node as the usage schedule sees it: its index in the adapter and whether it is the 3D engine.
#[derive(Clone, Copy)]
struct NodeSlot {
    index: u32,
    render_3d: bool,
}

/// The usage state of one engine node: its engine kind, its last good reading and its held percentage.
#[derive(Clone, Copy, Default)]
struct EngineNode {
    render_3d: bool,
    last: Option<(u64, i64)>,
    percent: Option<f32>,
}

/// The usage state of one adapter: the usage read count and one entry per engine node.
#[derive(Default)]
struct UsageState {
    tick: u64,
    nodes: Vec<EngineNode>,
}

impl UsageState {
    /// A fresh state with one node per item; each item says whether the node is the 3D engine.
    fn new(render_3d: impl IntoIterator<Item = bool>) -> Self {
        UsageState {
            tick: 0,
            nodes: render_3d
                .into_iter()
                .map(|render_3d| EngineNode {
                    render_3d,
                    last: None,
                    percent: None,
                })
                .collect(),
        }
    }

    /// Forgets every reading: the next usage read reads every node and gives no usage.
    fn reset(&mut self) {
        self.tick = 0;
        for node in &mut self.nodes {
            node.last = None;
            node.percent = None;
        }
    }
}

/// Decides whether a usage read on `tick` reads one engine node. The 3D node is read on every tick. Any
/// other node is read on every `OTHER_NODE_PERIOD`-th tick, offset by its index so that the reads spread
/// over the ticks. The first tick reads every node, and so does the detail (`detail` true).
fn should_read_node(node: NodeSlot, tick: u64, detail: bool) -> bool {
    if detail || tick == 0 || node.render_3d {
        return true;
    }
    tick.wrapping_add(u64::from(node.index)) % OTHER_NODE_PERIOD == 0
}

/// The longest time between two readings of a node that still gives a usage, in milliseconds. The slowest
/// background interval is 60 s; a longer gap (a source that was off for a long time) is not an average of
/// anything the user asked for, so the read is a new baseline instead.
const MAX_NODE_WINDOW_MS: u64 = 300_000;

/// Usage in percent of one engine node over the time since its previous reading, clamped to 0 to 100.
///
/// `before` is the node's previous reading: its monotonic time in milliseconds and its running time in
/// 100 ns units. The result is `None` when no time has passed, when more than `MAX_NODE_WINDOW_MS` has
/// passed, or when the running time went backwards (the counter was reset).
fn node_percent(before: (u64, i64), now_ms: u64, running_100ns: i64) -> Option<f32> {
    let (before_ms, before_running) = before;
    let elapsed_ms = now_ms.saturating_sub(before_ms);
    if elapsed_ms == 0 || elapsed_ms > MAX_NODE_WINDOW_MS {
        return None;
    }
    let delta = running_100ns.checked_sub(before_running)?;
    if delta < 0 {
        return None;
    }
    let window_100ns = elapsed_ms as f64 * HUNDRED_NS_PER_MS;
    Some((delta as f64 / window_100ns * 100.0).clamp(0.0, 100.0) as f32)
}

/// Records one usage read of a node. A good reading gives the node a percentage from its last good reading
/// and becomes the new last one. A failed read leaves no percentage on this tick and keeps the last good
/// reading, so that the next delta spans the whole time since it.
fn record_node_read(node: &mut EngineNode, now_ms: u64, running_100ns: Option<i64>) {
    match running_100ns {
        Some(running) => {
            node.percent = node
                .last
                .and_then(|before| node_percent(before, now_ms, running));
            node.last = Some((now_ms, running));
        }
        None => node.percent = None,
    }
}

/// The busiest engine node: the maximum of the percentages that the nodes hold, fresh or held. `None` when
/// no node has a percentage.
fn busiest_percent(nodes: &[EngineNode]) -> Option<f32> {
    nodes
        .iter()
        .filter_map(|node| node.percent)
        .reduce(f32::max)
}

/// One usage read of an adapter. The nodes that `should_read_node` selects are read with `running_of`, which
/// gives the running time of a node in 100 ns units or the status of its failed query; the other nodes keep
/// their held percentage. Returns the busiest node, or `None` when no node has a percentage.
fn update_usage(
    usage: &mut UsageState,
    now_ms: u64,
    detail: bool,
    mut running_of: impl FnMut(u32) -> Result<i64, NtStatus>,
) -> Option<f32> {
    let tick = usage.tick;
    usage.tick = usage.tick.wrapping_add(1);
    for (index, node) in usage.nodes.iter_mut().enumerate() {
        let slot = NodeSlot {
            index: index as u32,
            render_3d: node.render_3d,
        };
        if should_read_node(slot, tick, detail) {
            record_node_read(node, now_ms, running_of(slot.index).ok());
        }
    }
    busiest_percent(&usage.nodes)
}

/// True when an engine type is the 3D engine. When the type is unknown, the first two nodes count as 3D.
fn is_3d_engine(engine: Option<i32>, index: u32) -> bool {
    match engine {
        Some(engine) => engine == DXGK_ENGINE_TYPE_3D,
        None => index < 2,
    }
}

/// The usage state of an adapter with `count` nodes. The carried state is kept when it has the same node
/// count, so that a re-enumeration keeps the readings. Otherwise a fresh state is made, and `render_3d` says
/// for each node whether it is the 3D engine.
fn usage_for_nodes(
    carried: UsageState,
    count: u32,
    mut render_3d: impl FnMut(u32) -> bool,
) -> UsageState {
    if carried.nodes.len() == count as usize {
        return carried;
    }
    UsageState::new((0..count).map(&mut render_3d))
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
/// read. A reading that was not asked for stays `None`, and its query is not made. `keep_usage` is true when
/// `GPU` is in the keep set: the usage state then survives a call that does not read it.
fn read_adapter(adapter: &mut Adapter, reads: Reads, keep_usage: bool, now_ms: u64) -> Reading {
    let mut lost = false;
    let luid = adapter.luid;

    // Usage: the nodes that `should_read_node` selects. Node 0 also gives the core clock of the detail
    // when it is read on its own.
    let mut usage = None;
    let mut core_hz = None;
    if reads.usage {
        usage = update_usage(
            &mut adapter.usage,
            now_ms,
            reads.detail,
            |node| match query_node(luid, node) {
                Ok(sample) => {
                    if node == 0 {
                        core_hz = Some(sample.frequency_hz);
                    }
                    Ok(sample.running_100ns)
                }
                Err(status) => {
                    lost |= is_device_lost(status);
                    Err(status)
                }
            },
        );
    } else {
        // Neither read nor kept: the readings are forgotten, so that the next usage read starts over (it reads
        // every node and gives no usage) instead of averaging over the time in between.
        if releases_state(reads.usage, keep_usage) {
            adapter.usage.reset();
        }
        if reads.detail && !adapter.usage.nodes.is_empty() {
            match query_node(luid, 0) {
                Ok(sample) => core_hz = Some(sample.frequency_hz),
                Err(status) => lost |= is_device_lost(status),
            }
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
        // The driver gives no watts. `set_power` fills this from NVML, matched by the PCI address.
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

/// The adapter that holds one GPU slot: its LUID and its engine node count. Process GPU queries read this
/// table, so that a process shows under the slot number that the GPU panel uses (`GpuInfo::slot`).
#[derive(Clone, Copy)]
pub struct SlotAdapter {
    pub luid: LUID,
    pub nodes: u32,
}

/// Samples the GPUs. It keeps the adapter handles open between calls, and the usage state of each engine
/// node (its last running time and its held percentage). Handles close when the sampler is dropped.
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
    /// (`GPU_VRAM`), temperature (`GPU_TEMP`) and the core clock and fan speed (`GPU_DETAIL`). `keep` holds the
    /// sources that stay open without being read: a kept `GPU` keeps the usage state of every adapter, so the
    /// next usage read has a value. Nothing in `keep` is read. Usage is
    /// the busiest engine node; each node is read on the schedule of `should_read_node`, and the others
    /// keep their held value. `now_mono_ms` is the shell's monotonic clock. A removed
    /// GPU leaves the list in the same call; `NoHardware` is returned when no GPU is present.
    pub fn sample(
        &mut self,
        wanted: SourceSet,
        keep: SourceSet,
        now_mono_ms: u64,
    ) -> Sampled<GpuReading> {
        let reads = Reads::of(wanted);
        let keep_usage = keep.contains(SourceSet::GPU);
        if enumeration_due(self.last_enumeration_ms, now_mono_ms) {
            self.last_enumeration_ms = Some(now_mono_ms);
            self.refresh();
        }
        let mut readings: Vec<Reading> = self
            .adapters
            .iter_mut()
            .map(|adapter| read_adapter(adapter, reads, keep_usage, now_mono_ms))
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

    /// Forgets the usage readings of every adapter: the next usage read reads every node and gives no usage. The
    /// shell calls it on a tick where no GPU source is read and `GPU` is not kept (`releases_state`), so that
    /// a later usage read does not average over the whole time in between.
    pub fn forget_usage(&mut self) {
        for adapter in &mut self.adapters {
            adapter.usage.reset();
        }
    }

    /// The adapter of each GPU slot after the last enumeration. Index `n` is slot `n`, as in
    /// `GpuInfo::slot`; a slot with no adapter is `None`.
    pub(super) fn slot_adapters(&self) -> [Option<SlotAdapter>; MAX_GPUS] {
        let mut table = [None; MAX_GPUS];
        for adapter in &self.adapters {
            if let Some(entry) = table.get_mut(usize::from(adapter.slot)) {
                *entry = Some(SlotAdapter {
                    luid: adapter.luid,
                    nodes: adapter.nodes,
                });
            }
        }
        table
    }

    /// The watts of each slot that has an NVML device at its adapter's PCI address, as `(slot, watts)`.
    fn slot_power(&self, devices: &[(PciAddress, f32)]) -> Vec<(u8, f32)> {
        let addresses: Vec<Option<PciAddress>> =
            self.adapters.iter().map(|adapter| adapter.pci).collect();
        power_of_adapters(&addresses, devices)
            .into_iter()
            .zip(&self.adapters)
            .filter_map(|(watts, adapter)| watts.map(|watts| (adapter.slot, watts)))
            .collect()
    }

    /// Sets `power_w` of each GPU of `reading` from the NVML devices. A GPU takes the watts of the device at its
    /// adapter's PCI address; a GPU without a match keeps `None`.
    pub(super) fn set_power(&self, reading: &mut GpuReading, devices: &[(PciAddress, f32)]) {
        let slot_power = self.slot_power(devices);
        for gpu in &mut reading.gpus {
            gpu.power_w = slot_power
                .iter()
                .find(|(slot, _)| *slot == gpu.slot)
                .map(|(_, watts)| *watts);
        }
    }

    /// The `(slot, watts)` of each NVML device that matches an adapter, for the energy source. The adapter list is
    /// refreshed first when it is due, so that the slots are current on a tick that reads no GPU counter. Without
    /// a device nothing is listed and nothing is enumerated.
    pub(super) fn power_by_slot(
        &mut self,
        now_mono_ms: u64,
        devices: &[(PciAddress, f32)],
    ) -> Vec<(u8, f32)> {
        if devices.is_empty() {
            return Vec::new();
        }
        if enumeration_due(self.last_enumeration_ms, now_mono_ms) {
            self.last_enumeration_ms = Some(now_mono_ms);
            self.refresh();
        }
        self.slot_power(devices)
    }

    /// Replaces the adapter list with a fresh enumeration. Slots of adapters that are still present
    /// are kept, and the node running times of each adapter carry over, so the next usage is a delta.
    fn refresh(&mut self) {
        self.apply_enumeration(enumerate_adapters());
    }

    /// Applies the result of one enumeration. A failed enumeration changes nothing: the adapters and
    /// their slots stay as they are, and the next enumeration tries again.
    fn apply_enumeration(&mut self, found: Result<Vec<(AdapterHandle, LUID)>, NtStatus>) {
        let Ok(found) = found else {
            return;
        };
        let mut old = std::mem::take(&mut self.adapters);
        let opened: Vec<Adapter> = found
            .into_iter()
            .filter_map(|(handle, luid)| {
                // The usage state moves to the new entry, so that the readings carry over.
                let key = luid_key(luid);
                let carried = old
                    .iter_mut()
                    .find(|candidate| candidate.key == key)
                    .map(|candidate| std::mem::take(&mut candidate.usage))
                    .unwrap_or_default();
                open_adapter(handle, luid, carried)
            })
            .collect();
        let mut present: Vec<u64> = opened.iter().map(|adapter| adapter.key).collect();
        present.sort_unstable();
        let table = assign_slots(&self.remembered, &present);

        let mut next: Vec<Adapter> = Vec::new();
        for mut adapter in opened {
            let Some(&(_, slot)) = table.iter().find(|(key, _)| *key == adapter.key) else {
                continue;
            };
            adapter.slot = slot;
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

    // Cadence of the usage reads. The 3D node is read on every tick; any other node on every
    // fourth tick, staggered by its index; the first read reads every node; the detail reads all.

    /// Running time, in 100 ns units, of a node busy `percent` per cent of the time from zero to `now_ms`.
    /// One millisecond is 10,000 units, so a steady rate is `percent * ms * 100`.
    fn steady_running(percent: i64, now_ms: u64) -> i64 {
        percent * now_ms as i64 * 100
    }

    fn node(index: u32, render_3d: bool) -> NodeSlot {
        NodeSlot { index, render_3d }
    }

    #[test]
    fn three_d_nodes_are_read_on_every_tick() {
        for tick in 1..=12 {
            assert!(should_read_node(node(0, true), tick, false), "tick {tick}");
            assert!(should_read_node(node(7, true), tick, false), "tick {tick}");
        }
    }

    #[test]
    fn other_nodes_are_read_every_fourth_tick() {
        // Node 1 is read when (tick + 1) % 4 == 0: on ticks 3 and 7 within 1 to 8.
        let reads: Vec<u64> = (1..=8)
            .filter(|&tick| should_read_node(node(1, false), tick, false))
            .collect();
        assert_eq!(reads, vec![3, 7]);
    }

    #[test]
    fn other_nodes_are_staggered_so_each_tick_reads_only_a_share() {
        // Eight other nodes, each read once in four ticks: two of them on each tick, never all eight.
        for tick in 1..=4 {
            let reads = (1..=8)
                .filter(|&index| should_read_node(node(index, false), tick, false))
                .count();
            assert_eq!(reads, 2, "tick {tick}");
        }
    }

    #[test]
    fn every_other_node_is_read_once_in_four_ticks() {
        for index in 1..=8 {
            let reads = (1..=4)
                .filter(|&tick| should_read_node(node(index, false), tick, false))
                .count();
            assert_eq!(reads, 1, "node {index}");
        }
    }

    #[test]
    fn the_first_tick_reads_every_node() {
        assert!(should_read_node(node(0, false), 0, false));
        assert!(should_read_node(node(1, false), 0, false));
        assert!(should_read_node(node(5, false), 0, false));
    }

    #[test]
    fn the_detail_reads_every_node_on_every_tick() {
        for tick in 0..=8 {
            assert!(should_read_node(node(1, false), tick, true), "tick {tick}");
            assert!(should_read_node(node(3, false), tick, true), "tick {tick}");
        }
    }

    #[test]
    fn the_first_usage_read_reads_every_node_and_gives_no_usage() {
        let mut state = UsageState::new([true, false, false]);
        let mut calls = 0;
        let usage = update_usage(&mut state, 0, false, |_| {
            calls += 1;
            Ok(0)
        });
        assert_eq!(calls, 3);
        assert_eq!(usage, None);
    }

    #[test]
    fn usage_reads_per_tick_follow_the_schedule() {
        // One 3D node and eight other nodes. Tick 0 reads all nine; ticks 1 to 4 read the 3D node
        // and two others each, so each other node is read once in those four ticks.
        let mut state =
            UsageState::new([true, false, false, false, false, false, false, false, false]);
        update_usage(&mut state, 0, false, |_| Ok(0));
        let mut total = 0;
        for tick in 1..=4 {
            let mut calls = 0;
            update_usage(&mut state, tick * 1_000, false, |_| {
                calls += 1;
                Ok(0)
            });
            assert_eq!(calls, 3, "tick {tick}");
            total += calls;
        }
        assert_eq!(total, 12);
    }

    #[test]
    fn the_detail_reads_every_node_on_every_usage_read() {
        let mut state = UsageState::new([true, false, false, false, false]);
        update_usage(&mut state, 0, true, |_| Ok(0));
        for tick in 1..=4 {
            let mut calls = 0;
            update_usage(&mut state, tick * 1_000, true, |_| {
                calls += 1;
                Ok(0)
            });
            assert_eq!(calls, 5, "tick {tick}");
        }
    }

    #[test]
    fn a_reset_makes_the_next_usage_read_a_first_read() {
        let mut state = UsageState::new([true, false]);
        update_usage(&mut state, 0, false, |_| Ok(0));
        update_usage(&mut state, 1_000, false, |_| Ok(1_000_000));
        state.reset();
        let mut calls = 0;
        let usage = update_usage(&mut state, 2_000, false, |_| {
            calls += 1;
            Ok(2_000_000)
        });
        assert_eq!(calls, 2);
        assert_eq!(usage, None);
    }

    #[test]
    fn a_carried_state_is_kept_only_for_the_same_node_count() {
        let mut carried = UsageState::new([true, false, false]);
        carried.tick = 5;
        let kept = usage_for_nodes(carried, 3, |_| false);
        assert_eq!(kept.tick, 5);

        let mut carried = UsageState::new([true, false, false]);
        carried.tick = 5;
        let fresh = usage_for_nodes(carried, 4, |index| index == 0);
        assert_eq!(fresh.tick, 0);
        assert_eq!(fresh.nodes.len(), 4);
        assert!(fresh.nodes[0].render_3d && !fresh.nodes[1].render_3d);
    }

    #[test]
    fn the_3d_engine_is_the_render_engine_and_unknown_nodes_fall_back_to_the_first_two() {
        // DXGK_ENGINE_TYPE_3D is 1; DXGK_ENGINE_TYPE_COPY is 6.
        assert!(is_3d_engine(Some(1), 5));
        assert!(!is_3d_engine(Some(6), 0));
        assert!(is_3d_engine(None, 0));
        assert!(is_3d_engine(None, 1));
        assert!(!is_3d_engine(None, 2));
    }

    // The delta of one node is taken over its own elapsed time, and its value is held between reads.

    #[test]
    fn node_percent_is_the_delta_over_the_nodes_own_elapsed_time() {
        // Four seconds between readings and one second of running time: 25 %.
        assert_usage(node_percent((1_000, 5_000_000), 5_000, 15_000_000), 25.0);
    }

    #[test]
    fn the_same_running_time_is_a_different_percentage_over_a_different_interval() {
        assert_usage(node_percent((0, 0), 1_000, 10_000_000), 100.0);
        assert_usage(node_percent((0, 0), 4_000, 10_000_000), 25.0);
    }

    #[test]
    fn node_percent_is_clamped_to_one_hundred_percent() {
        assert_usage(node_percent((0, 0), 100, 5_000_000), 100.0);
    }

    #[test]
    fn an_idle_node_has_zero_percent() {
        assert_usage(node_percent((0, 7_000), 100, 7_000), 0.0);
    }

    #[test]
    fn a_gap_beyond_the_window_cap_gives_no_percent() {
        // The cap itself still gives a value; one millisecond more is a new baseline.
        assert_usage(
            node_percent((0, 0), MAX_NODE_WINDOW_MS, 10_000_000),
            100.0 / (MAX_NODE_WINDOW_MS as f32 / 1_000.0),
        );
        assert_eq!(
            node_percent((0, 0), MAX_NODE_WINDOW_MS + 1, 10_000_000),
            None
        );
        // The node read after hours without a read does not average the whole gap.
        let mut node = EngineNode {
            render_3d: true,
            last: Some((1_000, 5_000_000)),
            percent: None,
        };
        record_node_read(&mut node, 3 * 3_600_000, Some(50_000_000));
        assert_eq!(node.percent, None);
        assert_eq!(node.last, Some((3 * 3_600_000, 50_000_000)));
    }

    #[test]
    fn no_elapsed_time_gives_no_percent() {
        assert_eq!(node_percent((7, 0), 7, 100), None);
    }

    #[test]
    fn a_reset_counter_gives_no_percent() {
        // A running time that went backwards was reset: there is no delta.
        assert_eq!(node_percent((0, 5_000), 1_000, 1_000), None);
    }

    #[test]
    fn the_first_reading_of_a_node_gives_no_percent_and_becomes_the_last_reading() {
        let mut node = EngineNode {
            render_3d: false,
            last: None,
            percent: None,
        };
        record_node_read(&mut node, 0, Some(1_000));
        assert_eq!(node.percent, None);
        assert_eq!(node.last, Some((0, 1_000)));
    }

    #[test]
    fn the_busiest_percentage_skips_nodes_without_a_value() {
        let nodes = [
            EngineNode {
                render_3d: true,
                last: None,
                percent: Some(20.0),
            },
            EngineNode {
                render_3d: false,
                last: None,
                percent: None,
            },
            EngineNode {
                render_3d: false,
                last: None,
                percent: Some(55.0),
            },
        ];
        assert_usage(busiest_percent(&nodes), 55.0);
        assert_eq!(busiest_percent(&nodes[1..2]), None);
    }

    #[test]
    fn a_burst_on_a_staggered_node_is_averaged_over_its_read_interval() {
        // Node 1 is busy at 100 % from 2 s to 3 s only. Its readings are at 0 s and at 3 s (ticks 0 and 3).
        let busy = |node: u32, now_ms: u64| -> i64 {
            if node == 1 {
                now_ms.min(3_000).saturating_sub(2_000) as i64 * 10_000
            } else {
                0
            }
        };
        let mut state = UsageState::new([true, false]);
        let mut read_at =
            |now_ms: u64| update_usage(&mut state, now_ms, false, |node| Ok(busy(node, now_ms)));
        assert_eq!(read_at(0), None);
        read_at(1_000);
        read_at(2_000);
        // The 1 s burst is one third of the 3 s since the last reading, and it is kept, not lost.
        assert_usage(read_at(3_000), 100.0 / 3.0);
        // Node 1 is not due on ticks 4 to 6: its value is held.
        assert_usage(read_at(4_000), 100.0 / 3.0);
        read_at(5_000);
        read_at(6_000);
        // On tick 7 its 4 s window (3 s to 7 s) holds no burst.
        assert_usage(read_at(7_000), 0.0);
    }

    #[test]
    fn reported_usage_is_the_maximum_of_the_fresh_and_the_held_percentages() {
        // Node 0 (3D) is busy 10 %, node 1 is busy 40 %. Node 1 is read on tick 3 only, then held.
        let steady = |node: u32, now_ms: u64| {
            if node == 0 {
                steady_running(10, now_ms)
            } else {
                steady_running(40, now_ms)
            }
        };
        let mut state = UsageState::new([true, false]);
        let mut read_at =
            |now_ms: u64| update_usage(&mut state, now_ms, false, |node| Ok(steady(node, now_ms)));
        read_at(0);
        assert_usage(read_at(1_000), 10.0);
        read_at(2_000);
        assert_usage(read_at(3_000), 40.0);
        assert_usage(read_at(4_000), 40.0);
    }

    #[test]
    fn a_failed_read_leaves_no_value_and_keeps_the_last_good_reading() {
        let steady = |node: u32, now_ms: u64| {
            if node == 0 {
                steady_running(10, now_ms)
            } else {
                steady_running(40, now_ms)
            }
        };
        let mut state = UsageState::new([true, false]);
        let mut read_at = |now_ms: u64, fail_node_one: bool| {
            update_usage(&mut state, now_ms, false, |node| {
                if fail_node_one && node == 1 {
                    Err(-1)
                } else {
                    Ok(steady(node, now_ms))
                }
            })
        };
        read_at(0, false);
        read_at(1_000, false);
        read_at(2_000, false);
        // Node 1 is due on tick 3 and its read fails: it has no value on that tick.
        assert_usage(read_at(3_000, true), 10.0);
        read_at(4_000, false);
        read_at(5_000, false);
        read_at(6_000, false);
        // Its next read, on tick 7, is over 7 s from its last good reading at 0 s.
        assert_usage(read_at(7_000, false), 40.0);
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

    /// An adapter entry with no driver behind it. Its handle is zero, which no driver hands out, so
    /// dropping it only asks the driver to close an invalid handle.
    fn adapter_entry(key: u64, slot: u8, nodes: u32) -> Adapter {
        Adapter {
            handle: AdapterHandle(0),
            luid: LUID {
                LowPart: key as u32,
                HighPart: (key >> 32) as i32,
            },
            key,
            slot,
            name: String::new(),
            kind: GpuKind::Discrete,
            dedicated_bytes: None,
            segments: 0,
            caps: None,
            pci: None,
            usage: UsageState::default(),
            nodes,
        }
    }

    #[test]
    fn a_failed_enumeration_keeps_the_adapters_and_their_slots() {
        let mut sampler = GpuSampler::new();
        sampler.adapters = vec![adapter_entry(10, 0, 3), adapter_entry(20, 1, 3)];
        sampler.remembered = vec![(10, 0), (20, 1)];
        sampler.apply_enumeration(Err(STATUS_DEVICE_REMOVED));
        assert_eq!(sampler.adapters.len(), 2);
        assert_eq!(sampler.remembered, vec![(10, 0), (20, 1)]);
    }

    #[test]
    fn the_slot_table_is_indexed_by_slot_number() {
        let mut sampler = GpuSampler::new();
        // Slot 1 is empty, so the adapter in slot 2 keeps its number.
        sampler.adapters = vec![adapter_entry(10, 0, 4), adapter_entry(30, 2, 6)];
        let table = sampler.slot_adapters();
        assert!(table[1].is_none());
        let third = table[2].expect("slot 2 holds the adapter with LUID key 30");
        assert_eq!(luid_key(third.luid), 30);
        assert_eq!(third.nodes, 6);
    }

    // NVIDIA board power: the devices of NVML are matched to the adapters by PCI address.

    /// A GPU reading with every field empty, in the slot `slot`.
    fn blank_gpu(slot: u8) -> GpuInfo {
        GpuInfo {
            slot,
            name: String::new(),
            kind: GpuKind::Discrete,
            usage_pct: None,
            vram_used_bytes: None,
            vram_total_bytes: None,
            temperature_c: None,
            clock_mhz: None,
            power_w: None,
            fan_rpm: None,
        }
    }

    #[test]
    fn power_is_matched_to_each_adapter_by_pci_address() {
        let addresses = [Some((1, 0, 0)), None, Some((2, 0, 0)), Some((3, 0, 0))];
        let devices = [((2, 0, 0), 150.0), ((1, 0, 0), 60.0)];
        assert_eq!(
            power_of_adapters(&addresses, &devices),
            [Some(60.0_f32), None, Some(150.0), None]
        );
    }

    #[test]
    fn set_power_fills_only_the_gpu_whose_adapter_has_the_device_address() {
        let mut sampler = GpuSampler::new();
        let mut first = adapter_entry(10, 0, 3);
        first.pci = Some((1, 0, 0));
        let mut second = adapter_entry(20, 1, 3);
        second.pci = Some((2, 0, 0));
        sampler.adapters = vec![first, second];
        let mut reading = GpuReading {
            gpus: vec![blank_gpu(0), blank_gpu(1)],
        };
        sampler.set_power(&mut reading, &[((2, 0, 0), 150.0)]);
        assert_eq!(reading.gpus[0].power_w, None);
        assert_eq!(reading.gpus[1].power_w, Some(150.0));
    }

    #[test]
    fn power_by_slot_lists_only_the_adapters_with_a_matching_device() {
        let mut sampler = GpuSampler::new();
        let mut second = adapter_entry(20, 1, 3);
        second.pci = Some((2, 0, 0));
        sampler.adapters = vec![adapter_entry(10, 0, 3), second];
        // Enumerated a second ago, so the adapter list is not read again here.
        sampler.last_enumeration_ms = Some(0);
        let power = sampler.power_by_slot(1_000, &[((2, 0, 0), 150.0)]);
        assert_eq!(power, [(1_u8, 150.0_f32)]);
    }

    #[test]
    fn power_by_slot_enumerates_nothing_without_a_device() {
        let mut sampler = GpuSampler::new();
        assert!(sampler.power_by_slot(0, &[]).is_empty());
        assert!(
            sampler.last_enumeration_ms.is_none(),
            "no device, no adapter enumeration"
        );
    }

    /// Live check: each GPU flag fills its own fields and leaves the others `None`.
    #[test]
    #[ignore = "needs a hardware GPU; run with --ignored"]
    fn live_gpu_flags_fill_only_their_fields() {
        let started = Instant::now();
        let mut sampler = GpuSampler::new();
        let (probe, infos) = sampler.probe();
        assert_eq!(probe, Ok(()));
        assert!(!infos.is_empty(), "no GPU was found");

        // Usage needs a baseline, so the first call only sets it.
        let _ = sampler.sample(SourceSet::GPU, SourceSet::empty(), elapsed_ms(started));
        std::thread::sleep(Duration::from_millis(200));

        let usage = sampler
            .sample(SourceSet::GPU, SourceSet::empty(), elapsed_ms(started))
            .expect("a usage reading");
        for gpu in &usage.gpus {
            assert!(gpu.usage_pct.is_some(), "usage of {}", gpu.name);
            assert!(gpu.vram_used_bytes.is_none() && gpu.vram_total_bytes.is_none());
            assert!(gpu.temperature_c.is_none() && gpu.clock_mhz.is_none());
            assert!(gpu.fan_rpm.is_none() && gpu.power_w.is_none());
        }

        let vram = sampler
            .sample(SourceSet::GPU_VRAM, SourceSet::empty(), elapsed_ms(started))
            .expect("a video memory reading");
        for gpu in &vram.gpus {
            assert!(gpu.usage_pct.is_none(), "usage read without GPU");
            assert!(gpu.vram_total_bytes.is_some_and(|bytes| bytes > 0));
            assert!(gpu.vram_used_bytes.is_some(), "vram of {}", gpu.name);
            assert!(gpu.temperature_c.is_none() && gpu.clock_mhz.is_none());
        }

        let temperature = sampler
            .sample(SourceSet::GPU_TEMP, SourceSet::empty(), elapsed_ms(started))
            .expect("a temperature reading");
        for gpu in &temperature.gpus {
            assert!(gpu.usage_pct.is_none() && gpu.vram_used_bytes.is_none());
            assert!(gpu.vram_total_bytes.is_none() && gpu.clock_mhz.is_none());
        }
    }

    /// Live check on this machine: an NVIDIA RTX 4080 SUPER and an AMD Radeon integrated GPU.
    #[test]
    #[ignore = "needs a hardware GPU; run with --ignored"]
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
        let _ = sampler.sample(SourceSet::GPU, SourceSet::empty(), elapsed_ms(started));
        std::thread::sleep(Duration::from_millis(200));
        let reading = sampler
            .sample(SourceSet::GPU, SourceSet::empty(), elapsed_ms(started))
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
