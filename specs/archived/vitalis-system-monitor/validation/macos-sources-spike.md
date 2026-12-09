# macOS sources spike (M1)

**Task**: M1 in `specs/archived/vitalis-system-monitor/plan.md`, tasks T118 to T126, against architecture Decision 13.
**Date**: 2026-12-07. **Machine**: one Mac, Apple M5 Pro (Apple Silicon, arm64, 18 logical processors), macOS 27.2.1, Xcode 27.2, Rust 1.100.1. The cost figures come from a release build.
**Claim level**: Verified on this Mac by the runs below. Implemented in `crates/vitalis-sensors/src/macos/`, with the probe and the smoke test. The Activity Monitor comparison (SC-007) was done by the owner on 2026-12-09 (see macos-checklist.md). Other Macs and other macOS versions are not recorded.

## Purpose

This record shows which macOS sources the shared core reads through the `Sampler` trait, what each one returns on one Mac, what each one costs, and what is still open. It is the record that M1 names. It covers the sources only. The menu bar app does not exist yet, so this record gives no idle figure for the resident app.

Claims, kept apart:

- **Intended**: the macOS sources of architecture Decision 13, built in plan tasks T118 to T126.
- **Implemented**: the samplers in `crates/vitalis-sensors/src/macos/`, the probe in `crates/vitalis-sensors/examples/probe.rs` and the smoke test in `crates/vitalis-sensors/tests/macos_smoke.rs`. Unit tests with fake samplers prove the logic, not the hardware behavior.
- **Verified**: the gates, the probe run, the smoke test and the measured costs below, all run on the Mac above on 2026-12-07.

## Gates

Run on this Mac:

- `cargo fmt --all -- --check`: clean.
- `cargo clippy --workspace --all-targets --locked -- -D warnings`: clean.
- `cargo test --workspace --all-targets --locked`: 840 passed, 0 failed, 3 ignored. The ignored tests need a working ICMP path or an ETW session; two of them are the macOS ICMP echo tests. On this Mac `ping 127.0.0.1` gets no reply, so the loopback test cannot pass here. The gateway echo test passes when run with `--ignored`.
- `cargo test -p vitalis-sensors --locked --test macos_smoke`: 7 passed.

The clippy gate also needed a fix in `crates/vitalis-core/src/history/tiers.rs`, a lint of Rust 1.100 that failed at the previous commit too.

## Machine

- CPU frequency (IOReport): the `MCPU` cores form two clusters of 6, and the `PCPU` cores number 6. The DVFS tables have 15 and 20 entries.
- Temperature sensors: 74 HID services. No `pACC`, `eACC` or `GPU*` sensor exists on this chip.
- GPU: one, Apple M5 Pro, integrated.
- Memory: unified memory. `hw.memsize` gives the total.
- Volumes: 3 listed, the system volume (UUID id, physical disk 0), a mounted disk image and the Recovery volume.

## Results per source

`cargo run -p vitalis-sensors --example probe` reports every source as Ok, except frame rate, which reports `UnsupportedOs`. Per-process network was `UnsupportedOs` when the spike ran; it is read later from NetworkStatistics (row below).

Each row: source, API, result on this Mac, fallback or reason.

| Source | API | Result on this Mac | Fallback or reason |
|---|---|---|---|
| CPU ticks, totals and per core | `host_processor_info` (ticks) | Ok. | The efficiency cores are assumed to be the first `hw.perflevel1.logicalcpu` indexes. The Activity Monitor comparison (SC-007) was done by the owner on 2026-12-09. |
| CPU frequency | IOReport `CPU Stats / CPU Core Performance States`; DVFS tables from the IORegistry `pmgr` `voltage-states*-sram` properties (kHz) | Ok. Read in the CPU panel only. | Tables matched to the cores by entry count. |
| Memory | `host_statistics64`, `hw.memsize`, `vm.swapusage` | Ok. Used = app + wired + compressed; cached = file-backed + purgeable; used capped at total. | No commit counter on macOS. |
| Installed memory | `hw.memsize` | Ok. One module, no kind, no speed. | Unified memory: no module kind or speed is reported. |
| Disk space | `getmntinfo` / `statfs` | Ok. Three volumes listed (see Machine). | Space is read at most once per 60 s. |
| Disk I/O | `IOBlockStorageDriver` Statistics (`Bytes (Read)`, `Bytes (Write)`) | Ok. | Disk images are excluded as virtual. |
| Network counters | `sysctl NET_RT_IFLIST2` (`if_msghdr2`), 64-bit counters | Ok. The kernel structure is 180 bytes here; the libc structure is 160 bytes. | Only the leading fields are read. |
| Connection kind | SystemConfiguration | Ok. | A VPN default route on `utun` gives kind Unknown. |
| GPU usage | IOAccelerator `PerformanceStatistics`, `Device Utilization %` | Ok. | None. |
| GPU memory in use | IOAccelerator `PerformanceStatistics`, `In use system memory`; total from `hw.memsize` | Ok. | None. |
| GPU clock | IOReport `GPU Stats / GPU Performance States`, channel `GPUPH`; state `P<k>` maps to entry `k-1` of `voltage-states9` | Ok. | None. |
| GPU power | IOReport `Energy Model`, channel `GPU Energy` | Ok. Watts from the counter delta. | None. |
| Temperatures (CPU die) | Private `IOHIDEventSystemClient`, usage page 0xff00, usage 5 | Ok. Die sensors `PMU tdie1` to `PMU tdie14`, three services per name, one kept per name (the highest reading). | Private API loaded with `dlopen` and `dlsym` (ADR 0007). `PMU tdev*` read about -9201 and are rejected by the 20 to 125 C filter. |
| GPU temperature | Same HID services | Unavailable. | Reason NoSensor: no `pACC`, `eACC` or `GPU*` sensor on this chip. |
| GPU temperature (SMC fallback) | SMC keys `Tg*` (`flt `, 20 to 125 C, maximum of the valid ones; the hottest three after the first read) | Ok, 42 keys, first run 58.5 C. Attribution by prefix is not documented by Apple. | NoSensor when the Mac has no `Tg*` key. |
| CPU power and component power | IOReport `Energy Model` deltas; SMC `PSTR` for the system | Partly. Only `GPU Energy` moves on this Mac; CPU, ANE and DRAM counters read zero, so they are not reported. `PSTR` reads (33.3 W once). | No row, never zero. |
| Disk temperature | HID `NAND CH<n> temp` (20 to 125 C), internal volume | Ok, 41 C once. | No row. |
| Memory temperature | SMC keys `Tm*`, `TM<digit>`, `TMLP` (10 to 125 C) | Ok, 40 keys, 64 to 73 C. Attribution by prefix is not documented by Apple. | No row. |
| Processes | `proc_listpids`, `proc_pid_rusage` | Ok. CPU time in mach units, converted with `mach_timebase_info`; memory from `ri_phys_footprint`; I/O bytes. | Per-process GPU was unavailable when the spike ran; later read from the IORegistry (ADR 0007, amendment of 2026-12-07 on the per-process GPU share). |
| Per-process network | Private `NetworkStatistics` framework (`NStatManagerCreate`, `NStatManagerQueryAllSourcesUpdate` and the source description block: `processID`, `processName`, `rxBytes`, `txBytes`), loaded with `dlopen` and `dlsym` (ADR 0007, amendment of 2026-12-07). | Observed on this Mac, without root: about 160 TCP and UDP sources, a query completes in 1 to 5 ms, and a process that moves data over a loopback socket pair in the live test appears with a positive rate. About 1.4 ms of wall time and 1.7 ms of CPU per tick in a release build. Compared with `nettop -P` and Activity Monitor by the owner, 2026-12-09 (see `macos-checklist.md`, M1). | `UnsupportedOs` when the framework, a symbol or the manager is missing or stops answering; the card is hidden. |
| Frame rate | None on macOS | `unsupported_os` (`UnsupportedOs`, reason 4). | Unavailable by design (spec FR-003b). |
| Latency | Unprivileged `SOCK_DGRAM` `IPPROTO_ICMP` socket; gateway from the routing table (`NET_RT_FLAGS`) | Ok. Replies carry the 20-byte IPv4 header (60-byte replies observed). Loopback gets no reply on this Mac. | Same rules as Windows (ADR 0006, plan T125). |
| Uptime | `kern.boottime` against `CLOCK_REALTIME` | Ok. | A wall-clock change during the session shifts the value. |

## Measured cost

Release build. Each value is the second `sample()` call of the probe, in milliseconds, on this Mac. These are one-machine observations, not budgets.

| Call | Cost (ms) | Note |
|---|---|---|
| CPU totals | 0.08 | |
| CPU, CPU_DETAIL, CPU_CORES, CPU_MODEL and UPTIME together | 8.6 | Panel only. |
| Memory and installed memory | 0.06 | |
| Disk space and disk I/O | 0.29 | |
| Network | 0.47 | |
| GPU with all four flags | 1.4 | Opening the IOReport subscription costs about 90 ms once, when the panel opens. Usage and memory without detail do not touch IOReport and cost about 0.02 ms. |
| Temperature | 11.9 | 0.48 ms of CPU. The rest is about 0.8 ms of hardware wait for each of the 14 sensor reads. |
| SMC GPU temperature, steady tick | 0.60 | First open and key walk 42.8 ms. Panel only (Temperature `GPU_TEMP` wanted). |
| SMC memory temperature, steady tick | 0.41 | First open and key walk 16.2 ms. Memory panel only. |
| SMC system power, steady tick | 0.10 | `PSTR`. |
| Processes | 8.9 | Panel only. |
| Latency | 0.01 | The probe runs on its own thread only while latency is enabled. |

Before the optimization of 2026-12-07 the temperature read cost 88 ms per call, and the GPU with detail cost 107 ms per call. In the loop test of that optimization, resident memory stayed flat over 2,000 to 8,000 samples.

The costs of the later sources were measured on the same Mac (Apple M5 Pro, macOS 27.2.1) in a release build, with the amendments of ADR 0007 (2026-12-07) and ADR 0013 (2026-12-08) that name them. They are one-machine observations, implemented on this Mac; other Macs and other macOS versions are not recorded. They are not budgets.

- **Per-process network list** (NetworkStatistics, ADR 0007, ignored test `cost_of_one_tick` in `crates/vitalis-sensors/tests/macos_net_processes.rs`): about 160 sockets, over 60 ticks one second apart. A tick takes 1.37 ms of wall time on average (median 1.25 ms, largest 3.14 ms) and 1.67 ms of CPU time of the process in total, with the callbacks of libdispatch included. In the five seconds after the release, the process used 0.01 ms of CPU. The cost grows with the number of open sockets.
- **Fan speed** (SMC, two fans, ADR 0007, ignored test `measure_the_cost_of_a_tick` in `crates/vitalis-sensors/src/macos/smc.rs`): the first request (open, find the two fans and read them) took 3.35 ms. A steady tick took about 248 microseconds of wall time, over 1,000 ticks, which is two SMC calls.
- **Fans, the same measurement as the temperatures** (ignored test `smc::tests::measure`, release): 2.7 ms for the first read and 0.44 ms for a steady tick.
- **GPU temperature from the SMC** (keys `Tg*`): 42.8 ms to open and walk the key table once, 11.8 ms on a later open, and 0.60 ms for a steady tick.
- **Memory temperature from the SMC** (keys `Tm*`): 16.2 ms, 5.3 ms and 0.41 ms, in the same order.
- **System power** (SMC key `PSTR`): 0.10 ms for a steady tick.
- **Energy subscription and disk temperature**: not measured separately.
- **Disk health, in process** (NVMe SMART plug-in, ADR 0013): 1.3 to 1.5 ms for one read in process. About 1.5 ms per read in a release build (median of 30 reads, including the registry scan that numbers the disks); the cached call takes under a microsecond.
- **For comparison, `diskutil`** (ADR 0013, the rejected alternative): one `diskutil info -plist disk0` takes 50 to 80 ms of wall time, and `diskutil info -plist /` about 120 ms, each with a process spawn.

## Decisions

1. **Private APIs stay optional (ADR 0007).** IOReport and IOKit HID are loaded with `dlopen` and `dlsym`. A missing symbol makes that reading unavailable, and the crate still builds. ADR 0007 is Proposed: the owner has not yet accepted the exception to FR-007 (amendment of 2026-12-07).
2. **Frame rate reports `UnsupportedOs`.** Per-process GPU and per-process network were unavailable here; they are read later, the GPU share from the IORegistry and the network list from NetworkStatistics (ADR 0007, amendments of 2026-12-07).
3. **GPU temperature is unavailable on this chip** (reason NoSensor), because no GPU sensor exists here. The CPU die sensors are read through the HID client.
4. **HID temperatures** are kept only inside the 20 to 125 C range. One service is kept per sensor name, the one with the highest reading.
5. **CPU frequency** is read in the panel only. The DVFS tables are matched to the IOReport cores by entry count.
6. **Disks:** free space is read at most once per 60 s. Disk images are excluded from I/O as virtual.
7. **Latency** uses an unprivileged `SOCK_DGRAM` `IPPROTO_ICMP` socket, so no elevation is needed. Its thread exists only while latency is enabled.
8. **Uptime** comes from `kern.boottime` against `CLOCK_REALTIME`.
9. **`mach2` stays a dependency**, used by `cpu.rs` and `memory.rs`. It is recorded in `licenses/`.

## Known limits

- The efficiency-core order is an assumption: the first `hw.perflevel1.logicalcpu` indexes are taken as the efficiency cores. Not checked against Activity Monitor.
- Note 2026-12-08: this assumption is superseded. The class of each core now comes from the kernel's name of its performance level (`hw.perflevelN.name`: `Super`, `Performance` or `Efficiency`), not from its position. The index order was checked with `ioreg` on an M5 Pro only, which has two levels. The rows above are kept as written on 2026-12-07.
- VPN connection kind: a VPN default route on `utun` gives kind Unknown.
- A network interface renamed without its index leaving the table is not noticed until that index leaves.
- The GPU sampler and the thermal sampler share one global HID client.
- The ICMP loopback echo gets no reply on this Mac, so its test cannot pass here.
- The run does not show the unavailable path for a missing private symbol.
- Each cost comes from one probe run on one Mac.

## Done by the owner, 2026-12-09

- Comparison against Activity Monitor (SC-007, macOS column of `validation/accuracy.md`). M1 check 3 is done.
- Sleep and wake behavior.
- The Swift shell and the Xcode project (plan T127 onward): built on 2026-12-07, hands-on checks done by the owner.
- Idle CPU and memory of the resident app (SC-001 to SC-003).

## Scope not recorded

- Other Macs and Intel Macs.
- macOS 14 to 26. The platform minimum is macOS 14 (spec Q7).
- Notarization: the app is ad-hoc signed and not notarized.
