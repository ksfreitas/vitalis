//! Cost of the Windows GPU sampler: what each D3DKMT call costs, and what `GpuSampler::sample` costs.
//!
//! The run prints four tables. The first replays the D3DKMT calls that the sampler makes, one call at
//! a time (QUERY_NODE for every engine node, QUERY_SEGMENT for every memory segment, PERF_DATA), with
//! the same structures, so that each call has its own time. The second replays the re-enumeration
//! (ENUMERATE, the static adapter queries and CLOSE), which the sampler does every 30 seconds. The
//! third times `GpuSampler::sample` as a whole, in wall time (`Instant`) and in the calling thread's
//! CPU time (`QueryThreadCycleTime`, converted to microseconds with a calibration on a busy loop). The
//! last column of the third table is the `GetThreadTimes` total over the run divided by the ticks, a
//! cross-check only: that counter has the resolution of the scheduler.
//!
//! The run is 200 ticks, about 100 ms apart. It needs Windows and the two GPUs of the reference
//! machine to be meaningful. Run it with `cargo run --release -p vitalis-sensors --example gpu_bench`.

#[cfg(not(windows))]
fn main() {
    println!("The GPU benchmark runs only on Windows.");
}

#[cfg(windows)]
fn main() {
    imp::run();
}

#[cfg(windows)]
mod imp {
    use std::ffi::c_void;
    use std::hint::black_box;
    use std::mem::{size_of, zeroed};
    use std::ptr::from_mut;
    use std::thread::sleep;
    use std::time::{Duration, Instant};

    use vitalis_sensors::windows::gpu::GpuSampler;
    use vitalis_sensors::SourceSet;
    use windows_sys::Wdk::Graphics::Direct3D::{
        D3DKMTCloseAdapter, D3DKMTEnumAdapters2, D3DKMTQueryAdapterInfo, D3DKMTQueryStatistics,
        D3DKMT_ADAPTERINFO, D3DKMT_ADAPTERREGISTRYINFO, D3DKMT_CLOSEADAPTER, D3DKMT_ENUMADAPTERS2,
        D3DKMT_NODEMETADATA, D3DKMT_QUERYADAPTERINFO, D3DKMT_QUERYSTATISTICS,
        D3DKMT_QUERYSTATISTICS_ADAPTER, D3DKMT_QUERYSTATISTICS_NODE, D3DKMT_QUERYSTATISTICS_NODE2,
        D3DKMT_QUERYSTATISTICS_QUERY_NODE2, D3DKMT_QUERYSTATISTICS_SEGMENT, D3DKMT_SEGMENTSIZEINFO,
        KMTQAITYPE_ADAPTERPERFDATA, KMTQAITYPE_ADAPTERPERFDATA_CAPS,
        KMTQAITYPE_ADAPTERREGISTRYINFO, KMTQAITYPE_ADAPTERTYPE, KMTQAITYPE_GETSEGMENTSIZE,
        KMTQAITYPE_NODEMETADATA, KMTQUERYADAPTERINFOTYPE,
    };
    use windows_sys::Win32::Foundation::{FILETIME, LUID};
    use windows_sys::Win32::System::Threading::{GetCurrentThread, GetThreadTimes};
    use windows_sys::Win32::System::WindowsProgramming::QueryThreadCycleTime;

    /// Ticks of the run and the pause between them.
    const TICKS: usize = 200;
    const SPACING: Duration = Duration::from_millis(100);
    /// Re-enumerations timed in the second table (the sampler does one every 30 seconds).
    const REPEATS: usize = 20;
    /// Adapters requested from one enumeration, as the sampler asks.
    const MAX_ADAPTERS: usize = 16;
    /// Bytes of the performance-data and caps buffers (AdapterPerfData is 64, AdapterPerfDataCaps 40).
    const PERF_BYTES: usize = 64;
    const CAPS_BYTES: usize = 40;
    /// Bit of the adapter type that marks the software adapter, and the bit that says it renders.
    const ADAPTER_TYPE_RENDER_SUPPORTED: u32 = 1 << 0;
    const ADAPTER_TYPE_SOFTWARE_DEVICE: u32 = 1 << 2;

    /// One GPU of the machine, as the sampler sees it.
    struct Gpu {
        label: String,
        handle: u32,
        luid: LUID,
        nodes: u32,
        segments: u32,
    }

    /// The times of one kind of call. `per_call` holds every call in microseconds, and `per_round`
    /// the sum of the calls of one round (one tick, or one re-enumeration).
    struct Phase {
        name: &'static str,
        label: String,
        per_call: Vec<f64>,
        per_round: Vec<f64>,
    }

    /// The times of a set of phases, found by name and label, created on first use.
    fn phase<'a>(phases: &'a mut Vec<Phase>, name: &'static str, label: &str) -> &'a mut Phase {
        let index = match phases
            .iter()
            .position(|p| p.name == name && p.label == label)
        {
            Some(index) => index,
            None => {
                phases.push(Phase {
                    name,
                    label: label.to_owned(),
                    per_call: Vec::new(),
                    per_round: Vec::new(),
                });
                phases.len() - 1
            }
        };
        &mut phases[index]
    }

    /// The sampler variant measured in the third table: its own sampler, the call and its times.
    struct Variant {
        label: &'static str,
        wanted: SourceSet,
        sampler: GpuSampler,
        wall_us: Vec<f64>,
        cpu_us: Vec<f64>,
        thread_100ns: u64,
    }

    /// NTSTATUS success, as NT_SUCCESS defines it.
    fn succeeded(status: i32) -> bool {
        status >= 0
    }

    /// Runs `call` and returns its value with the time it took in microseconds.
    fn timed<T>(call: impl FnOnce() -> T) -> (T, f64) {
        let started = Instant::now();
        let value = call();
        (value, started.elapsed().as_secs_f64() * 1e6)
    }

    /// Every adapter the system reports, with its handle. The caller closes the handles.
    fn enumerate() -> Vec<(u32, LUID)> {
        // SAFETY: an all-zero D3DKMT_ADAPTERINFO is valid: it holds only integers and handles.
        let mut infos: Vec<D3DKMT_ADAPTERINFO> =
            (0..MAX_ADAPTERS).map(|_| unsafe { zeroed() }).collect();
        let mut request = D3DKMT_ENUMADAPTERS2 {
            NumAdapters: MAX_ADAPTERS as u32,
            pAdapters: infos.as_mut_ptr(),
        };
        // SAFETY: `pAdapters` points to MAX_ADAPTERS entries, and the call writes at most NumAdapters.
        let status = unsafe { D3DKMTEnumAdapters2(&mut request) };
        if !succeeded(status) {
            return Vec::new();
        }
        let count = (request.NumAdapters as usize).min(infos.len());
        infos
            .iter()
            .take(count)
            .map(|info| (info.hAdapter, info.AdapterLuid))
            .collect()
    }

    /// Closes an adapter handle.
    fn close(handle: u32) {
        let close = D3DKMT_CLOSEADAPTER { hAdapter: handle };
        // SAFETY: the handle came from D3DKMTEnumAdapters2 and is closed once, here.
        unsafe { D3DKMTCloseAdapter(&close) };
    }

    /// Reads one adapter structure with D3DKMTQueryAdapterInfo; the driver writes at most the size of `data`.
    fn query_info<T>(handle: u32, kind: KMTQUERYADAPTERINFOTYPE, data: &mut T) -> i32 {
        let mut query = D3DKMT_QUERYADAPTERINFO {
            hAdapter: handle,
            Type: kind,
            pPrivateDriverData: from_mut(data).cast::<c_void>(),
            PrivateDriverDataSize: size_of::<T>() as u32,
        };
        // SAFETY: the driver writes at most PrivateDriverDataSize bytes, the size of `data`.
        unsafe { D3DKMTQueryAdapterInfo(&mut query) }
    }

    /// Runs D3DKMTQueryStatistics on `stats`.
    fn query_statistics(stats: &mut D3DKMT_QUERYSTATISTICS) -> i32 {
        let pointer: *const D3DKMT_QUERYSTATISTICS = from_mut(stats);
        // SAFETY: the pointer refers to `stats`, which is alive for the call.
        unsafe { D3DKMTQueryStatistics(pointer) }
    }

    /// Engine node and segment counts of an adapter (QUERY_ADAPTER).
    fn adapter_counts(luid: LUID) -> Option<(u32, u32)> {
        // SAFETY: an all-zero D3DKMT_QUERYSTATISTICS is valid: it holds only integers, handles and unions.
        let mut stats: D3DKMT_QUERYSTATISTICS = unsafe { zeroed() };
        stats.Type = D3DKMT_QUERYSTATISTICS_ADAPTER;
        stats.AdapterLuid = luid;
        if !succeeded(query_statistics(&mut stats)) {
            return None;
        }
        // SAFETY: the ADAPTER query fills the AdapterInformation member.
        let info = unsafe { stats.QueryResult.AdapterInformation };
        Some((info.NodeCount, info.NbSegments))
    }

    /// The status of one node query of the second kind (QUERY_NODE2: physical adapter and node ordinal).
    fn node2_status(luid: LUID, node: u16) -> i32 {
        // SAFETY: an all-zero D3DKMT_QUERYSTATISTICS is valid (see adapter_counts).
        let mut stats: D3DKMT_QUERYSTATISTICS = unsafe { zeroed() };
        stats.Type = D3DKMT_QUERYSTATISTICS_NODE2;
        stats.AdapterLuid = luid;
        stats.Anonymous.QueryNode2 = D3DKMT_QUERYSTATISTICS_QUERY_NODE2 {
            PhysicalAdapterIndex: 0,
            NodeOrdinal: node,
        };
        query_statistics(&mut stats)
    }

    /// Running time in 100 ns units of one engine node (QUERY_NODE), or `None` when the call fails.
    fn node_running(luid: LUID, node: u32) -> Option<i64> {
        // SAFETY: an all-zero D3DKMT_QUERYSTATISTICS is valid (see adapter_counts).
        let mut stats: D3DKMT_QUERYSTATISTICS = unsafe { zeroed() };
        stats.Type = D3DKMT_QUERYSTATISTICS_NODE;
        stats.AdapterLuid = luid;
        stats.Anonymous.QueryNode.NodeId = node;
        if !succeeded(query_statistics(&mut stats)) {
            return None;
        }
        // SAFETY: the NODE query fills the NodeInformation member.
        let info = unsafe { stats.QueryResult.NodeInformation };
        Some(info.GlobalInformation.RunningTime)
    }

    /// The status of one segment query (QUERY_SEGMENT).
    fn segment_status(luid: LUID, segment: u32) -> i32 {
        // SAFETY: an all-zero D3DKMT_QUERYSTATISTICS is valid (see adapter_counts).
        let mut stats: D3DKMT_QUERYSTATISTICS = unsafe { zeroed() };
        stats.Type = D3DKMT_QUERYSTATISTICS_SEGMENT;
        stats.AdapterLuid = luid;
        stats.Anonymous.QuerySegment.SegmentId = segment;
        query_statistics(&mut stats)
    }

    /// The status of the performance-data query (PERF_DATA), into a buffer of the real struct's size.
    fn perf_status(handle: u32) -> i32 {
        let mut buffer = [0u64; PERF_BYTES / 8];
        // The driver writes at most the buffer size, which is the size of AdapterPerfData.
        query_info::<[u64; PERF_BYTES / 8]>(handle, KMTQAITYPE_ADAPTERPERFDATA, &mut buffer)
    }

    /// Adapter type bits (KMTQAITYPE_ADAPTERTYPE), or `None` when the query fails.
    fn adapter_type(handle: u32) -> Option<u32> {
        let mut bits: u32 = 0;
        succeeded(query_info(handle, KMTQAITYPE_ADAPTERTYPE, &mut bits)).then_some(bits)
    }

    /// Name of an adapter (KMTQAITYPE_ADAPTERREGISTRYINFO).
    fn adapter_name(handle: u32) -> String {
        // SAFETY: an all-zero D3DKMT_ADAPTERREGISTRYINFO is valid: it holds only UTF-16 units.
        let mut info: D3DKMT_ADAPTERREGISTRYINFO = unsafe { zeroed() };
        if !succeeded(query_info(
            handle,
            KMTQAITYPE_ADAPTERREGISTRYINFO,
            &mut info,
        )) {
            return String::from("(no name)");
        }
        let units = info.AdapterString;
        let end = units
            .iter()
            .position(|&unit| unit == 0)
            .unwrap_or(units.len());
        String::from_utf16_lossy(&units[..end])
    }

    /// The static queries that the sampler makes for every adapter it opens: type, name, segment
    /// size and caps. Each one is timed; the times go to `phases` under the query's name and `label`.
    /// Returns the sum of the four times.
    fn static_queries(handle: u32, label: &str, phases: &mut Vec<Phase>) -> f64 {
        let (_, type_us) = timed(|| adapter_type(handle));
        phase(phases, "STATIC_TYPE", label).per_call.push(type_us);
        let (_, name_us) = timed(|| adapter_name(handle));
        phase(phases, "STATIC_NAME", label).per_call.push(name_us);
        let (_, segment_us) = timed(|| {
            // SAFETY: an all-zero D3DKMT_SEGMENTSIZEINFO is valid: it holds only integers.
            let mut info: D3DKMT_SEGMENTSIZEINFO = unsafe { zeroed() };
            query_info(handle, KMTQAITYPE_GETSEGMENTSIZE, &mut info)
        });
        phase(phases, "STATIC_SEGSIZE", label)
            .per_call
            .push(segment_us);
        let (_, caps_us) = timed(|| {
            let mut caps = [0u64; CAPS_BYTES / 8];
            query_info(handle, KMTQAITYPE_ADAPTERPERFDATA_CAPS, &mut caps)
        });
        phase(phases, "STATIC_CAPS", label).per_call.push(caps_us);
        type_us + name_us + segment_us + caps_us
    }

    /// Engine type and friendly name of one node (KMTQAITYPE_NODEMETADATA).
    fn node_metadata(handle: u32, node: u32) -> Option<(i32, String)> {
        // SAFETY: an all-zero D3DKMT_NODEMETADATA is valid: it holds only integers and UTF-16 units.
        let mut meta: D3DKMT_NODEMETADATA = unsafe { zeroed() };
        meta.NodeOrdinalAndAdapterIndex = node;
        if !succeeded(query_info(handle, KMTQAITYPE_NODEMETADATA, &mut meta)) {
            return None;
        }
        // The struct is packed; copying its fields out by value is allowed.
        let engine = meta.NodeData.EngineType;
        let units = meta.NodeData.FriendlyName;
        let end = units
            .iter()
            .position(|&unit| unit == 0)
            .unwrap_or(units.len());
        Some((engine, String::from_utf16_lossy(&units[..end])))
    }

    /// Name of an engine type as the DXGK header numbers it.
    fn engine_name(engine: i32) -> &'static str {
        match engine {
            0 => "other",
            1 => "3D",
            2 => "video decode",
            3 => "video encode",
            4 => "video processing",
            5 => "scene assembly",
            6 => "copy",
            7 => "overlay",
            8 => "crypto",
            _ => "unknown",
        }
    }

    /// Thread cycles of the calling thread (QueryThreadCycleTime).
    fn thread_cycles() -> u64 {
        let mut cycles: u64 = 0;
        // SAFETY: the pseudo-handle of the current thread is valid; `cycles` is a live u64.
        unsafe { QueryThreadCycleTime(GetCurrentThread(), &mut cycles) };
        cycles
    }

    /// Kernel plus user time of the calling thread in 100 ns units (GetThreadTimes).
    fn thread_time_100ns() -> u64 {
        let zero = FILETIME {
            dwLowDateTime: 0,
            dwHighDateTime: 0,
        };
        let (mut creation, mut exit, mut kernel, mut user) = (zero, zero, zero, zero);
        // SAFETY: the pseudo-handle of the current thread is valid; the four FILETIME are live.
        unsafe {
            GetThreadTimes(
                GetCurrentThread(),
                &mut creation,
                &mut exit,
                &mut kernel,
                &mut user,
            )
        };
        let ticks =
            |time: FILETIME| (u64::from(time.dwHighDateTime) << 32) | u64::from(time.dwLowDateTime);
        ticks(kernel) + ticks(user)
    }

    /// Thread cycles per microsecond, measured on a busy loop of the calling thread.
    fn cycles_per_us() -> f64 {
        let started = Instant::now();
        let cycles_before = thread_cycles();
        while started.elapsed() < Duration::from_millis(100) {
            black_box(0u64);
        }
        let cycles = thread_cycles() - cycles_before;
        cycles as f64 / (started.elapsed().as_secs_f64() * 1e6)
    }

    /// The mean of `values`, zero when there are none.
    fn mean(values: &[f64]) -> f64 {
        if values.is_empty() {
            return 0.0;
        }
        values.iter().sum::<f64>() / values.len() as f64
    }

    /// The 95th percentile of `values` (nearest rank), zero when there are none.
    fn p95(values: &[f64]) -> f64 {
        if values.is_empty() {
            return 0.0;
        }
        let mut sorted = values.to_vec();
        sorted.sort_by(f64::total_cmp);
        let rank = (sorted.len() as f64 * 0.95).ceil() as usize;
        sorted[rank.saturating_sub(1).min(sorted.len() - 1)]
    }

    /// Prints one row of the phase table: calls per round, then mean and p95 per call and per round.
    fn print_phase(phase: &Phase, rounds: usize) {
        let calls_per_round = phase.per_call.len() as f64 / rounds.max(1) as f64;
        println!(
            "{:<16} {:<34} {:>9.1} {:>12.1} {:>12.1} {:>13.1} {:>13.1}",
            phase.name,
            phase.label,
            calls_per_round,
            mean(&phase.per_call),
            p95(&phase.per_call),
            mean(&phase.per_round),
            p95(&phase.per_round),
        );
    }

    /// The table header of the phase tables.
    fn print_phase_header(round: &str) {
        println!(
            "{:<16} {:<34} {:>9} {:>12} {:>12} {:>13} {:>13}",
            "phase",
            "gpu",
            "calls",
            "mean us/call",
            "p95 us/call",
            format!("mean us {round}"),
            format!("p95 us {round}"),
        );
    }

    /// The LUID as the sampler keys it: high and low halves in hexadecimal.
    fn luid_text(luid: LUID) -> String {
        format!("{:08X}:{:08X}", luid.HighPart as u32, luid.LowPart)
    }

    pub fn run() {
        let cycles_per_us = cycles_per_us();

        // The GPUs: every adapter that is not the software adapter, in enumeration order.
        let mut gpus: Vec<Gpu> = Vec::new();
        for (handle, luid) in enumerate() {
            let is_gpu = adapter_type(handle).is_some_and(|bits| {
                bits & ADAPTER_TYPE_RENDER_SUPPORTED != 0
                    && bits & ADAPTER_TYPE_SOFTWARE_DEVICE == 0
            });
            if !is_gpu {
                close(handle);
                continue;
            }
            let (nodes, segments) = adapter_counts(luid).unwrap_or((0, 0));
            let label = format!("{} ({})", adapter_name(handle), luid_text(luid));
            gpus.push(Gpu {
                label,
                handle,
                luid,
                nodes,
                segments,
            });
        }
        println!(
            "GPU sampler benchmark: {TICKS} ticks about {} ms apart, {REPEATS} re-enumerations.",
            SPACING.as_millis()
        );
        println!("Thread cycles per microsecond (calibrated): {cycles_per_us:.1}");
        for gpu in &gpus {
            println!(
                "  {}: {} engine nodes, {} memory segments",
                gpu.label, gpu.nodes, gpu.segments
            );
        }
        println!();

        // Node metadata: which engine each node is. Not timed.
        println!(
            "Engine nodes (busy = running time over the tick loop, percent of its wall time):"
        );
        let mut node_labels: Vec<(usize, u32, i32, String)> = Vec::new();
        for (index, gpu) in gpus.iter().enumerate() {
            for node in 0..gpu.nodes {
                let (engine, name) =
                    node_metadata(gpu.handle, node).unwrap_or((-1, String::from("(no metadata)")));
                node_labels.push((index, node, engine, name));
            }
        }
        println!();

        // Table 1: the per-tick calls, replayed one by one.
        let mut phases: Vec<Phase> = Vec::new();
        let mut first_running: Vec<Option<i64>> = vec![None; node_labels.len()];
        let mut last_running: Vec<Option<i64>> = vec![None; node_labels.len()];
        let mut node_us: Vec<Vec<f64>> = vec![Vec::new(); node_labels.len()];
        let mut first_at = Instant::now();
        let mut last_at = first_at;
        for tick in 0..TICKS {
            let tick_start = Instant::now();
            if tick == 0 {
                first_at = tick_start;
            }
            last_at = tick_start;
            for (index, gpu) in gpus.iter().enumerate() {
                let label = gpu.label.as_str();
                let mut nodes_us = 0.0;
                for node in 0..gpu.nodes {
                    let (running, us) = timed(|| node_running(gpu.luid, node));
                    let slot = node_labels
                        .iter()
                        .position(|(i, n, _, _)| *i == index && *n == node);
                    if let Some(slot) = slot {
                        if tick == 0 {
                            first_running[slot] = running;
                        }
                        last_running[slot] = running;
                        node_us[slot].push(us);
                    }
                    phase(&mut phases, "QUERY_NODE", label).per_call.push(us);
                    nodes_us += us;
                }
                phase(&mut phases, "QUERY_NODE", label)
                    .per_round
                    .push(nodes_us);

                let (_, us) = timed(|| perf_status(gpu.handle));
                phase(&mut phases, "PERF_DATA", label).per_call.push(us);
                phase(&mut phases, "PERF_DATA", label).per_round.push(us);

                let mut segments_us = 0.0;
                for segment in 0..gpu.segments {
                    let (_, us) = timed(|| segment_status(gpu.luid, segment));
                    phase(&mut phases, "QUERY_SEGMENT", label).per_call.push(us);
                    segments_us += us;
                }
                phase(&mut phases, "QUERY_SEGMENT", label)
                    .per_round
                    .push(segments_us);
            }
            sleep(SPACING);
        }
        let wall_100ns = last_at.duration_since(first_at).as_secs_f64() * 1e7;

        println!(
            "{:<6} {:<4} {:<15} {:<26} {:>8} {:>13} {:>13}",
            "gpu", "node", "engine", "friendly name", "busy %", "mean us/query", "p95 us/query"
        );
        for (slot, (index, node, engine, name)) in node_labels.iter().enumerate() {
            let busy = match (first_running[slot], last_running[slot]) {
                (Some(first), Some(last)) if wall_100ns > 0.0 => {
                    format!("{:.2}", (last - first) as f64 / wall_100ns * 100.0)
                }
                _ => String::from("-"),
            };
            println!(
                "{:<6} {:<4} {:<15} {:<26} {:>8} {:>13.1} {:>13.1}",
                format!("gpu{index}"),
                node,
                engine_name(*engine),
                name,
                busy,
                mean(&node_us[slot]),
                p95(&node_us[slot]),
            );
        }
        println!();

        println!("Table 1. Per-tick D3DKMT calls (replayed one by one, with the structures of the sampler):");
        print_phase_header("per tick");
        for phase in &phases {
            print_phase(phase, TICKS);
        }
        println!();

        // Table 2: the re-enumeration, which the sampler runs every 30 seconds.
        let mut reenum: Vec<Phase> = Vec::new();
        for _ in 0..REPEATS {
            let (opened, enum_us) = timed(enumerate);
            phase(&mut reenum, "ENUMERATE", "all adapters")
                .per_call
                .push(enum_us);
            let mut round_us = enum_us;
            for (handle, luid) in opened {
                let label = format!("adapter {}", luid_text(luid));
                let (_, counts_us) = timed(|| adapter_counts(luid));
                phase(&mut reenum, "QUERY_ADAPTER", &label)
                    .per_call
                    .push(counts_us);
                round_us += counts_us;
                round_us += static_queries(handle, &label, &mut reenum);
                let (_, close_us) = timed(|| close(handle));
                phase(&mut reenum, "CLOSE", &label).per_call.push(close_us);
                round_us += close_us;
            }
            phase(&mut reenum, "REENUM ROUND", "all adapters")
                .per_round
                .push(round_us);
        }
        println!("Table 2. Re-enumeration (the sampler runs it every 30 s; amortised cost is the round / 30 s):");
        print_phase_header("per round");
        for phase in &reenum {
            print_phase(phase, REPEATS);
        }
        println!();

        // Table 3: the sampler itself, one variant after another on every tick.
        let panel = SourceSet::GPU
            .union(SourceSet::GPU_VRAM)
            .union(SourceSet::GPU_TEMP)
            .union(SourceSet::GPU_DETAIL);
        let mut variants = vec![
            Variant::new("sample(GPU)", SourceSet::GPU),
            Variant::new("sample(GPU_VRAM)", SourceSet::GPU_VRAM),
            Variant::new("sample(GPU_TEMP)", SourceSet::GPU_TEMP),
            Variant::new("sample(panel)", panel),
        ];
        let clock = Instant::now();
        for variant in &mut variants {
            let _ = variant.sampler.probe();
            let warm_up = variant
                .sampler
                .sample(variant.wanted, SourceSet::empty(), 0);
            black_box(&warm_up);
        }
        let mut thread_total_100ns: u64 = 0;
        for _ in 0..TICKS {
            for variant in &mut variants {
                let now_ms = clock.elapsed().as_millis() as u64;
                let cycles_before = thread_cycles();
                let time_before = thread_time_100ns();
                let started = Instant::now();
                let reading = variant
                    .sampler
                    .sample(variant.wanted, SourceSet::empty(), now_ms);
                let wall = started.elapsed().as_secs_f64() * 1e6;
                let time_after = thread_time_100ns();
                let cycles_after = thread_cycles();
                black_box(&reading);
                variant.wall_us.push(wall);
                variant
                    .cpu_us
                    .push((cycles_after - cycles_before) as f64 / cycles_per_us);
                variant.thread_100ns += time_after - time_before;
                thread_total_100ns += time_after - time_before;
            }
            sleep(SPACING);
        }
        println!("Table 3. GpuSampler::sample per tick:");
        println!(
            "{:<26} {:>12} {:>12} {:>13} {:>13} {:>22}",
            "call",
            "mean us wall",
            "p95 us wall",
            "mean us cpu",
            "p95 us cpu",
            "GetThreadTimes us/tick"
        );
        for variant in &variants {
            let get_thread_us = variant.thread_100ns as f64 / 10.0 / TICKS as f64;
            println!(
                "{:<26} {:>12.1} {:>12.1} {:>13.1} {:>13.1} {:>22.1}",
                variant.label,
                mean(&variant.wall_us),
                p95(&variant.wall_us),
                mean(&variant.cpu_us),
                p95(&variant.cpu_us),
                get_thread_us,
            );
        }
        println!(
            "GetThreadTimes total over all variants: {:.1} ms (resolution: the scheduler tick).",
            thread_total_100ns as f64 / 1e4
        );

        // Table 4: query variants on the first GPU, to tell a per-call cost from a per-node cost.
        if let Some(gpu) = gpus.first() {
            let mut node_back_to_back = Vec::new();
            for _ in 0..30 {
                let (_, us) = timed(|| node_running(gpu.luid, 0));
                node_back_to_back.push(us);
            }
            let mut node2_back_to_back = Vec::new();
            for _ in 0..30 {
                let (_, us) = timed(|| node2_status(gpu.luid, 0));
                node2_back_to_back.push(us);
            }
            let mut node_spaced = Vec::new();
            for _ in 0..10 {
                sleep(SPACING);
                let (_, us) = timed(|| node_running(gpu.luid, 0));
                node_spaced.push(us);
            }
            let mut adapter_back_to_back = Vec::new();
            for _ in 0..30 {
                let (_, us) = timed(|| adapter_counts(gpu.luid));
                adapter_back_to_back.push(us);
            }
            println!(
                "Table 4. Query variants on {} (node 0 unless stated):",
                gpu.label
            );
            println!(
                "{:<34} {:>8} {:>13} {:>13}",
                "variant", "calls", "mean us", "p95 us"
            );
            for (name, values) in [
                ("QUERY_NODE back to back", &node_back_to_back),
                ("QUERY_NODE2 back to back", &node2_back_to_back),
                ("QUERY_NODE 100 ms apart", &node_spaced),
                ("QUERY_ADAPTER back to back", &adapter_back_to_back),
            ] {
                println!(
                    "{:<34} {:>8} {:>13.1} {:>13.1}",
                    name,
                    values.len(),
                    mean(values),
                    p95(values)
                );
            }
            println!();
        }

        // Table 5: does an adapter-level counter move with the 3D node? Reads the DMA buffer call count
        // of the adapter (cheap) and the running time of node 0 (expensive) on each of 20 ticks.
        if let Some(gpu) = gpus.first() {
            println!("Table 5. Activity check on {} (20 ticks):", gpu.label);
            println!(
                "{:>4} {:>18} {:>22}",
                "tick", "dma calls delta", "node 0 running delta"
            );
            let mut last_calls: Option<u32> = None;
            let mut last_running: Option<i64> = None;
            for tick in 0..20 {
                let calls = adapter_dma_calls(gpu.luid);
                let running = node_running(gpu.luid, 0);
                let calls_delta = match (calls, last_calls) {
                    (Some(now), Some(before)) => now.wrapping_sub(before).to_string(),
                    _ => String::from("-"),
                };
                let running_delta = match (running, last_running) {
                    (Some(now), Some(before)) => (now - before).to_string(),
                    _ => String::from("-"),
                };
                println!("{:>4} {:>18} {:>22}", tick, calls_delta, running_delta);
                last_calls = calls;
                last_running = running;
                sleep(SPACING);
            }
            println!();
        }

        for gpu in &gpus {
            close(gpu.handle);
        }
    }

    /// The DMA buffer call count of the adapter, from the adapter statistics.
    fn adapter_dma_calls(luid: LUID) -> Option<u32> {
        // SAFETY: an all-zero D3DKMT_QUERYSTATISTICS is valid (see adapter_counts).
        let mut stats: D3DKMT_QUERYSTATISTICS = unsafe { zeroed() };
        stats.Type = D3DKMT_QUERYSTATISTICS_ADAPTER;
        stats.AdapterLuid = luid;
        if !succeeded(query_statistics(&mut stats)) {
            return None;
        }
        // SAFETY: the ADAPTER query fills the AdapterInformation member.
        let info = unsafe { stats.QueryResult.AdapterInformation };
        Some(info.ReferenceDmaBuffer.NbCall)
    }

    impl Variant {
        fn new(label: &'static str, wanted: SourceSet) -> Self {
            Variant {
                label,
                wanted,
                sampler: GpuSampler::new(),
                wall_us: Vec::new(),
                cpu_us: Vec::new(),
                thread_100ns: 0,
            }
        }
    }
}
