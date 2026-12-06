//! Accuracy sampler for the SC-007 check (task T064).
//!
//! Prints one JSON line per second for N seconds (default 30). Each line holds the values that
//! `WindowsSampler` reports, derived the way the core derives them: the CPU busy share from the
//! GetSystemTimes totals, the memory used share from total and available bytes, and rates from the
//! cumulative counters over an interval measured with `Instant`. Each line also carries a wall-clock
//! time (`wall_ms`), so that the checker can pair it with the performance-counter samples.
//!
//! The probe reasons and the adapter list go to stderr. The tool is read-only: it needs no
//! elevation, installs nothing and changes no system setting.
//!
//! Run with `cargo run --release -p vitalis-sensors --example accuracy -- 30`.
//!
//! Optional second argument: a sync file (used by `tools/windows/accuracy-check.ps1`). The example
//! then waits for one line per counter sample in that file instead of sleeping, so that each of its
//! seconds ends at the moment of the matching counter sample. Each line then carries that sample's
//! time (`pdh_ms`).

#[cfg(not(windows))]
fn main() {
    println!("The Windows accuracy sampler runs only on Windows.");
}

#[cfg(windows)]
fn main() {
    imp::run();
}

#[cfg(windows)]
mod imp {
    use std::mem::size_of;
    use std::ptr::addr_of_mut;
    use std::thread::sleep;
    use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

    use vitalis_sensors::windows::WindowsSampler;
    use vitalis_sensors::{GpuInfo, Sample, Sampled, Sampler, SourceSet};
    use windows_sys::Wdk::Graphics::Direct3D::{
        D3DKMTCloseAdapter, D3DKMTEnumAdapters2, D3DKMTQueryAdapterInfo, D3DKMT_ADAPTERINFO,
        D3DKMT_ADAPTERREGISTRYINFO, D3DKMT_CLOSEADAPTER, D3DKMT_ENUMADAPTERS2,
        D3DKMT_QUERYADAPTERINFO, KMTQAITYPE_ADAPTERREGISTRYINFO,
    };

    /// Adapter slots asked from D3DKMT. The sampler reads a handful of GPUs at most.
    const MAX_ADAPTERS: usize = 16;

    /// The cumulative CPU counters of one reading, as the core keeps them.
    #[derive(Clone, Copy)]
    struct CpuTicks {
        idle: u64,
        kernel: u64,
        user: u64,
    }

    /// The values kept between ticks, so that the next tick can take deltas.
    #[derive(Default)]
    struct State {
        cpu: Option<CpuTicks>,
        /// Network counters per interface: (LUID, bytes received, bytes sent).
        net: Option<Vec<(u64, u64, u64)>>,
        /// Disk counters per physical disk: (disk number, bytes read, bytes written).
        disk: Option<Vec<(u64, u64, u64)>>,
    }

    // ---------------------------------------------------------------------------------------------
    // Derivations, mirroring vitalis-core (frame.rs: cpu_percentages, entry_rates, ratio_percent)
    // ---------------------------------------------------------------------------------------------

    /// Returns the reading of one source, or records why the source has none.
    fn take<'a, T>(
        slot: Option<&'a Sampled<T>>,
        source: &str,
        errors: &mut Vec<String>,
    ) -> Option<&'a T> {
        match slot {
            Some(Ok(reading)) => Some(reading),
            Some(Err(reason)) => {
                errors.push(format!("{source}: {reason:?}"));
                None
            }
            None => {
                errors.push(format!("{source}: not sampled"));
                None
            }
        }
    }

    /// `part` as a percentage of `whole`, clamped to 0 to 100. `None` when `whole` is zero.
    fn ratio_percent(part: u64, whole: u64) -> Option<f64> {
        if whole == 0 {
            return None;
        }
        Some((100.0 * part as f64 / whole as f64).clamp(0.0, 100.0))
    }

    /// The CPU busy share between two readings. Kernel time includes idle time, so the total is
    /// kernel plus user. `None` when a counter went backwards or no time passed.
    fn cpu_busy_pct(before: CpuTicks, now: CpuTicks) -> Option<f64> {
        let idle = now.idle.checked_sub(before.idle)?;
        let kernel = now.kernel.checked_sub(before.kernel)?;
        let user = now.user.checked_sub(before.user)?;
        let total = kernel.checked_add(user)?;
        if total == 0 {
            return None;
        }
        let total = total as f64;
        let busy = (total - idle as f64).clamp(0.0, total);
        Some((100.0 * busy / total).clamp(0.0, 100.0))
    }

    /// The rate of every entry present in both snapshots whose counters did not decrease:
    /// (id, bytes per second in, bytes per second out). A counter that went backwards adds nothing.
    fn entry_rates(
        before: &[(u64, u64, u64)],
        now: &[(u64, u64, u64)],
        seconds: f64,
    ) -> Vec<(u64, f64, f64)> {
        now.iter()
            .filter_map(|&(id, rx, tx)| {
                let &(_, before_rx, before_tx) =
                    before.iter().find(|(known, _, _)| *known == id)?;
                let drx = rx.checked_sub(before_rx)?;
                let dtx = tx.checked_sub(before_tx)?;
                Some((id, drx as f64 / seconds, dtx as f64 / seconds))
            })
            .collect()
    }

    /// The sum of the in and out rates of a list. Both are `None` when the list is missing or empty,
    /// as the core then keeps its previous values.
    fn sum_rates(rates: Option<&[(u64, f64, f64)]>) -> (Option<f64>, Option<f64>) {
        match rates {
            Some(list) if !list.is_empty() => {
                let (sum_in, sum_out) =
                    list.iter()
                        .fold((0.0, 0.0), |(acc_in, acc_out), &(_, rate_in, rate_out)| {
                            (acc_in + rate_in, acc_out + rate_out)
                        });
                (Some(sum_in), Some(sum_out))
            }
            _ => (None, None),
        }
    }

    // ---------------------------------------------------------------------------------------------
    // JSON helpers (no serde dependency: the crate does not have one)
    // ---------------------------------------------------------------------------------------------

    /// A JSON number with three decimals, or null.
    fn num(value: Option<f64>) -> String {
        match value {
            Some(v) if v.is_finite() => format!("{v:.3}"),
            _ => "null".to_string(),
        }
    }

    /// A JSON integer, or null.
    fn int<T: ToString>(value: Option<T>) -> String {
        value.map_or_else(|| "null".to_string(), |v| v.to_string())
    }

    /// A JSON string.
    fn text(value: &str) -> String {
        format!("\"{}\"", value.replace('\\', "\\\\").replace('"', "\\\""))
    }

    /// A LUID as high and low 32-bit halves in hexadecimal, the way the GPU counter instance names
    /// spell them (`luid_0x<high>_0x<low>`).
    fn luid_text(high: u32, low: u32) -> String {
        format!("{high:08X}_{low:08X}")
    }

    /// One physical interface of the sampler's reading.
    fn interface_json(luid: u64, rate_in: f64, rate_out: f64) -> String {
        let high = (luid >> 32) as u32;
        let low = (luid & 0xFFFF_FFFF) as u32;
        format!(
            "{{\"luid\":{},\"rx_bps\":{},\"tx_bps\":{}}}",
            text(&luid_text(high, low)),
            num(Some(rate_in)),
            num(Some(rate_out))
        )
    }

    /// One GPU of the sampler's reading. The LUID comes from the D3DKMT adapter with the same name.
    fn gpu_json(gpu: &GpuInfo, adapters: &[(String, String)]) -> String {
        let luid = adapters
            .iter()
            .find(|(name, _)| *name == gpu.name)
            .map_or_else(|| "null".to_string(), |(_, luid)| text(luid));
        let vram_pct = match (gpu.vram_used_bytes, gpu.vram_total_bytes) {
            (Some(used), Some(total)) => ratio_percent(used, total),
            _ => None,
        };
        format!(
            "{{\"slot\":{},\"name\":{},\"luid\":{},\"usage_pct\":{},\"vram_used_bytes\":{},\"vram_total_bytes\":{},\"vram_pct\":{}}}",
            gpu.slot,
            text(&gpu.name),
            luid,
            num(gpu.usage_pct.map(f64::from)),
            int(gpu.vram_used_bytes),
            int(gpu.vram_total_bytes),
            num(vram_pct),
        )
    }

    // ---------------------------------------------------------------------------------------------
    // One tick
    // ---------------------------------------------------------------------------------------------

    /// Derives the values of one tick and updates the state. `seconds` is the Instant-based interval
    /// since the previous tick, or zero for the first one. Returns the JSON fields of the line.
    fn tick(
        state: &mut State,
        sample: &Sample,
        adapters: &[(String, String)],
        seconds: f64,
    ) -> Vec<String> {
        let mut errors = Vec::new();
        let mut fields = Vec::new();

        // CPU: the busy share between this tick's totals and the previous ones.
        let cpu_now = take(sample.cpu.as_ref(), "cpu", &mut errors).map(|c| CpuTicks {
            idle: c.idle_ticks,
            kernel: c.kernel_ticks,
            user: c.user_ticks,
        });
        let cpu_pct = match (state.cpu, cpu_now) {
            (Some(before), Some(now)) => cpu_busy_pct(before, now),
            _ => None,
        };
        if cpu_now.is_some() {
            state.cpu = cpu_now;
        }
        fields.push(format!("\"cpu_usage_pct\":{}", num(cpu_pct)));

        // Memory: used = total - available, as the sampler reports it.
        let memory = take(sample.memory.as_ref(), "memory", &mut errors);
        fields.push(format!(
            "\"mem_total_bytes\":{}",
            int(memory.map(|m| m.total_bytes))
        ));
        fields.push(format!(
            "\"mem_used_bytes\":{}",
            int(memory.map(|m| m.used_bytes))
        ));
        let used_pct = memory.and_then(|m| ratio_percent(m.used_bytes, m.total_bytes));
        fields.push(format!("\"mem_used_pct\":{}", num(used_pct)));
        fields.push(format!(
            "\"mem_commit_used_bytes\":{}",
            int(memory.map(|m| m.commit_used_bytes))
        ));

        // Network: the rates of the physical interfaces the sampler counts.
        let mut net_rates = None;
        if let Some(net) = take(sample.network.as_ref(), "network", &mut errors) {
            let now_entries: Vec<(u64, u64, u64)> = net
                .interfaces
                .iter()
                .map(|item| (item.id, item.rx_bytes, item.tx_bytes))
                .collect();
            if let Some(before) = state.net.as_ref() {
                if seconds > 0.0 {
                    net_rates = Some(entry_rates(before, &now_entries, seconds));
                }
            }
            state.net = Some(now_entries);
        }
        let (net_in, net_out) = sum_rates(net_rates.as_deref());
        fields.push(format!("\"net_rx_bps\":{}", num(net_in)));
        fields.push(format!("\"net_tx_bps\":{}", num(net_out)));
        let ifaces: Vec<String> = match &net_rates {
            Some(list) => list
                .iter()
                .map(|&(luid, rate_in, rate_out)| interface_json(luid, rate_in, rate_out))
                .collect(),
            None => Vec::new(),
        };
        fields.push(format!("\"net_ifaces\":[{}]", ifaces.join(",")));

        // Disk: the occupied share of the system volume, and the read and write rates summed over
        // the physical disks (the core's rule for the system volume).
        let disk = take(sample.disk.as_ref(), "disk", &mut errors);
        let system = disk.and_then(|d| d.volumes.iter().find(|v| v.system));
        let occupied = system.and_then(|v| {
            v.free_bytes
                .and_then(|free| ratio_percent(v.total_bytes.saturating_sub(free), v.total_bytes))
        });
        fields.push(format!(
            "\"system_volume\":{}",
            system.map_or_else(|| "null".to_string(), |v| text(&v.id))
        ));
        fields.push(format!("\"disk_occupied_pct\":{}", num(occupied)));
        let mut disk_rates = None;
        if let Some(d) = disk {
            let now_entries: Vec<(u64, u64, u64)> =
                d.io.iter()
                    .map(|io| (u64::from(io.physical_disk), io.read_bytes, io.write_bytes))
                    .collect();
            if let Some(before) = state.disk.as_ref() {
                if seconds > 0.0 {
                    disk_rates = Some(entry_rates(before, &now_entries, seconds));
                }
            }
            state.disk = Some(now_entries);
            fields.push(format!("\"disk_entries\":{}", d.io.len()));
        }
        let (disk_read, disk_write) = sum_rates(disk_rates.as_deref());
        fields.push(format!("\"disk_read_bps\":{}", num(disk_read)));
        fields.push(format!("\"disk_write_bps\":{}", num(disk_write)));

        // GPU: usage and video memory of every GPU, as the sampler reports them.
        match take(sample.gpu.as_ref(), "gpu", &mut errors) {
            Some(gpu) => {
                let items: Vec<String> = gpu.gpus.iter().map(|g| gpu_json(g, adapters)).collect();
                fields.push(format!("\"gpus\":[{}]", items.join(",")));
            }
            None => fields.push("\"gpus\":[]".to_string()),
        }

        let reasons: Vec<String> = errors.iter().map(|e| text(e)).collect();
        fields.push(format!("\"errors\":[{}]", reasons.join(",")));
        fields
    }

    // ---------------------------------------------------------------------------------------------
    // Adapters, arguments and the main loop
    // ---------------------------------------------------------------------------------------------

    /// All-zero value of a plain-old-data struct from the Windows bindings.
    fn zeroed<T>() -> T {
        // SAFETY: every type passed here is a plain-old-data struct of integers and pointers, for
        // which the all-zero bit pattern is a valid value.
        unsafe { std::mem::zeroed() }
    }

    /// Text up to the first zero in a fixed-size UTF-16 buffer.
    fn from_wide(buffer: &[u16]) -> String {
        let end = buffer
            .iter()
            .position(|&unit| unit == 0)
            .unwrap_or(buffer.len());
        String::from_utf16_lossy(&buffer[..end])
    }

    /// Adapter names and LUIDs, from the same D3DKMT registry query that the sampler uses for the
    /// name. The checker matches a sampler GPU to its performance-counter instances through this name.
    fn enumerate_adapters() -> Vec<(String, String)> {
        let mut infos: Vec<D3DKMT_ADAPTERINFO> = (0..MAX_ADAPTERS).map(|_| zeroed()).collect();
        let mut request = D3DKMT_ENUMADAPTERS2 {
            NumAdapters: MAX_ADAPTERS as u32,
            pAdapters: infos.as_mut_ptr(),
        };
        // SAFETY: pAdapters points to MAX_ADAPTERS entries that stay alive for the call, and the
        // driver writes at most NumAdapters of them.
        let status = unsafe { D3DKMTEnumAdapters2(&mut request) };
        if status != 0 {
            eprintln!(
                "D3DKMTEnumAdapters2 failed, NTSTATUS 0x{:08X}",
                status as u32
            );
            return Vec::new();
        }
        let count = (request.NumAdapters as usize).min(MAX_ADAPTERS);
        let mut adapters = Vec::new();
        for info in &infos[..count] {
            let mut registry: D3DKMT_ADAPTERREGISTRYINFO = zeroed();
            let mut query = D3DKMT_QUERYADAPTERINFO {
                hAdapter: info.hAdapter,
                Type: KMTQAITYPE_ADAPTERREGISTRYINFO,
                pPrivateDriverData: addr_of_mut!(registry).cast(),
                PrivateDriverDataSize: size_of::<D3DKMT_ADAPTERREGISTRYINFO>() as u32,
            };
            // SAFETY: the driver writes at most PrivateDriverDataSize bytes, the size of `registry`.
            let queried = unsafe { D3DKMTQueryAdapterInfo(&mut query) };
            let name = if queried == 0 {
                from_wide(&registry.AdapterString)
            } else {
                String::new()
            };
            let luid = luid_text(info.AdapterLuid.HighPart as u32, info.AdapterLuid.LowPart);
            let close = D3DKMT_CLOSEADAPTER {
                hAdapter: info.hAdapter,
            };
            // SAFETY: the handle came from D3DKMTEnumAdapters2 and is closed here, once.
            unsafe { D3DKMTCloseAdapter(&close) };
            adapters.push((name, luid));
        }
        adapters
    }

    /// The seconds argument: a whole number from 1 to 3600, default 30.
    fn seconds_from_args() -> Result<u64, String> {
        match std::env::args().nth(1) {
            None => Ok(30),
            Some(text) => match text.parse::<u64>() {
                Ok(value) if (1..=3600).contains(&value) => Ok(value),
                _ => Err(format!(
                    "expected a number of seconds from 1 to 3600, got '{text}'"
                )),
            },
        }
    }

    /// Milliseconds since the Unix epoch, for pairing the lines with the counter samples.
    fn wall_ms() -> u128 {
        SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map_or(0, |elapsed| elapsed.as_millis())
    }

    /// Unwraps a result, or prints its message and ends the example with exit code 3.
    fn or_exit<T>(result: Result<T, String>) -> T {
        match result {
            Ok(value) => value,
            Err(message) => {
                eprintln!("{message}");
                std::process::exit(3);
            }
        }
    }

    /// Waits until the sync file holds `count` complete lines, then returns line `count` as Unix
    /// milliseconds: the time of one counter sample written by the checker. Gives up after `timeout`.
    fn wait_for_sync(path: &str, count: usize, timeout: Duration) -> Result<u128, String> {
        let deadline = Instant::now() + timeout;
        loop {
            if let Ok(text) = std::fs::read_to_string(path) {
                if text.matches('\n').count() >= count {
                    if let Some(line) = text.lines().nth(count - 1) {
                        return line.trim().parse::<u128>().map_err(|error| {
                            format!("sync line {count} is not a number: {error}")
                        });
                    }
                }
            }
            if Instant::now() >= deadline {
                return Err(format!("sync line {count} did not appear in {path}"));
            }
            sleep(Duration::from_millis(2));
        }
    }

    pub fn run() {
        let seconds = match seconds_from_args() {
            Ok(value) => value,
            Err(message) => {
                eprintln!("{message}");
                std::process::exit(2);
            }
        };

        let mut sampler = WindowsSampler::new();
        let probe = sampler.probe();
        eprintln!(
            "probe: cpu {:?}; memory {:?}; disk {:?}; network {:?}; gpu {:?}; thermal {:?}; battery {:?}; volumes {}; gpus {}",
            probe.cpu,
            probe.memory,
            probe.disk,
            probe.network,
            probe.gpu,
            probe.thermal,
            probe.battery,
            probe.volumes.len(),
            probe.gpus.len()
        );
        let adapters = enumerate_adapters();
        for (name, luid) in &adapters {
            eprintln!("adapter: luid {luid} name {name}");
        }

        let wanted = SourceSet::CPU
            .union(SourceSet::MEMORY)
            .union(SourceSet::DISK_SPACE)
            .union(SourceSet::DISK_IO)
            .union(SourceSet::NETWORK)
            .union(SourceSet::GPU)
            .union(SourceSet::GPU_VRAM);

        // Optional second argument: the sync file of the checker. When it is given, the example
        // writes `<sync>.ready` once it is set up, and then takes each sample when the checker has
        // written the matching counter-sample line, so that both sides sample the same moments.
        let sync_file = std::env::args().nth(2);
        if let Some(path) = &sync_file {
            let ready = format!("{path}.ready");
            if let Err(error) = std::fs::write(&ready, b"ready") {
                eprintln!("cannot write {ready}: {error}");
                std::process::exit(4);
            }
        }
        // A sync wait gives up after the run length plus a minute.
        let timeout = Duration::from_secs(seconds + 60);

        let mut state = State::default();
        if let Some(path) = &sync_file {
            // The first counter sample starts the run.
            or_exit(wait_for_sync(path, 1, timeout));
        }
        let start = Instant::now();
        // The first call only stores the cumulative counters, so its line is not printed.
        let baseline = sampler.sample(wanted, 0);
        let _ = tick(&mut state, &baseline, &adapters, 0.0);

        let mut previous = start;
        for second in 1..=seconds {
            let pdh_ms = match &sync_file {
                // Line second + 1 is the counter sample that closes this second.
                Some(path) => Some(or_exit(wait_for_sync(path, second as usize + 1, timeout))),
                None => {
                    // Sample at start + N seconds, so the samples do not drift.
                    let due = start + Duration::from_secs(second);
                    sleep(due.saturating_duration_since(Instant::now()));
                    None
                }
            };
            let now = Instant::now();
            let elapsed = now.duration_since(start);
            let interval = now.duration_since(previous).as_secs_f64();
            let wall = wall_ms();
            let sample = sampler.sample(wanted, elapsed.as_millis() as u64);

            let mut fields = vec![
                format!("\"t_s\":{second}"),
                format!("\"t_ms\":{}", elapsed.as_millis()),
                format!("\"interval_s\":{}", num(Some(interval))),
                format!("\"wall_ms\":{wall}"),
                format!("\"pdh_ms\":{}", int(pdh_ms)),
            ];
            fields.extend(tick(&mut state, &sample, &adapters, interval));
            println!("{{{}}}", fields.join(","));
            previous = now;
        }
    }
}
