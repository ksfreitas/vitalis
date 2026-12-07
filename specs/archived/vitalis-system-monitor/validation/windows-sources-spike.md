# Windows sources spike (T054)

**Task**: T054 in `specs/archived/vitalis-system-monitor/plan.md`, Phase W1, against architecture Decision 13 and the Risks table.
**Date**: 2026-12-05. **Machine**: this Windows 11 desktop (Pro 10.0.26300), not elevated.
**Claim level**: Verified by the probe run below on this machine. Nothing is implemented yet; the samplers are T055 to T062.

## Environment

- CPU: AMD Ryzen 7 9800X3D, 8 cores, 16 logical processors, one efficiency class (no E-cores). Boost clock reported as 4700 MHz by the power manager.
- Memory: 61.61 GiB installed and usable.
- GPUs: NVIDIA GeForce RTX 4080 SUPER (discrete, 16 GiB), AMD Radeon(TM) Graphics (integrated).
- Battery: none (`BatteryFlag` 128).
- Toolchain: rustc and cargo 1.99.1; windows-sys 0.61.2; Windows SDK headers 10.0.26100.0 (`d3dkmthk.h`, `netioapi.h`) used to check layouts.
- Token: not elevated. The user is a member of Performance Log Users (S-1-5-32-559).

## What was built

- `crates/vitalis-sensors/examples/probe.rs`: the probe. Reads every Windows source once, waits about one second, reads again, and prints the value or the failure code. It never panics. Run it with `cargo run -p vitalis-sensors --example probe`. It compiles to a short notice on other platforms. A second one-second window measures the per-process GPU.
- `crates/vitalis-sensors/Cargo.toml`: three windows-sys features added: `Wdk_Graphics_Direct3D` (D3DKMT), `Wdk_System_SystemInformation` (`NtQuerySystemInformation`) and `Win32_Security_Authorization` (SID string conversion). No new dependency; no `[[example]]` entry is needed.
- No file under `crates/vitalis-sensors/src/` was changed.

Gates: `cargo clippy -p vitalis-sensors --all-targets --locked -- -D warnings` passes (exit 0). `rustfmt --check` passes on `probe.rs`.

## Results per source

Each row: source, API, works without admin, values seen on this machine, fallback chosen or risk.

| Source | API | Works without admin | Values seen on this machine | Fallback chosen / risk |
|---|---|---|---|---|
| CPU total, user, system | `GetSystemTimes` | Yes | Busy 8.9 % and 2.8 % over 1 s in two runs | Use directly; kernel time includes idle. |
| CPU per core | `NtQuerySystemInformation(SystemProcessorPerformanceInformation)` | Yes | 16 logical processors | Panel only. Layout (48 bytes) checked by a compile-time assert. |
| Efficiency class | `GetSystemCpuSetInformation` (`EfficiencyClass`) | Yes | Class 0 on all 16 | Uniform here, so no P/E split on this CPU. |
| CPU frequency | PDH `\Processor Information(_Total)\% Processor Performance` x `CallNtPowerInformation(ProcessorInformation)` `MaxMhz` | Yes | 92.7 % = 4359 MHz; 109.6 % = 5150 MHz (MaxMhz 4700) | Use PDH x MaxMhz. `CurrentMhz` reads 4700 on every core, so it is not usable. Needs two collections. |
| Memory | `GlobalMemoryStatusEx` | Yes | 61.61 GiB total, 34.97 GiB available, load 43 % | Used = total - available. |
| Cache and commit | `GetPerformanceInfo` | Yes | Cache 34.97 GiB; commit 34.47 GiB of limit 65.49 GiB; page 4096 bytes | Commit from `CommitTotal` and `CommitLimit`. Swap is only approximated (see decisions). |
| Volumes and mounts | `FindFirstVolumeW`, `FindNextVolumeW`, `GetVolumePathNamesForVolumeNameW`, `GetVolumeInformationW` | Yes | 7 volumes: C:, E:, 2 Google Drive mount paths under C:\Users, 3 without a mount point | Stable id is the GUID path. System volume matched from `SystemDrive` (C:). |
| Free space | `GetDiskFreeSpaceExW` | Yes | C: 1861.9 GiB total, 1208 GiB free; E: 7451.0 GiB total | Read at most once a minute (architecture Decision 11). A GUID path works when there is no mount point. |
| Volume to disk | `IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS` on `\\?\Volume{GUID}` | Yes, desired access 0 | Disk 0 for C: and its mounts, disk 1 for E:; 6 of 7 volumes | Failure Win32 1 (`ERROR_INVALID_FUNCTION`) on one volume with no mount point. That volume shows no disk I/O; the source does not fail. |
| Disk read and write | `IOCTL_DISK_PERFORMANCE` on `\\.\PhysicalDriveN` | Yes, desired access 0 | PhysicalDrive0: 235870 MiB read, 301497 MiB written since boot; 11.18 MiB/s written in the window. PhysicalDrive1 opened the same way | Access 0 is enough, so `FILE_READ_ATTRIBUTES` and `GENERIC_READ` were not needed. Drives 2 to 15 are absent: Win32 2 at all three access levels. |
| Disk fallback | PDH `\PhysicalDisk(*)\Disk Read Bytes/sec` and `Disk Write Bytes/sec` | Yes | Instances `0 C:`, `1 E:`, `_Total` | Not needed. Kept as a contingency only; the instances are drive letters, not disk numbers. |
| Network counters | `GetIfTable2`, filter `HardwareInterface` (bit 0 of `InterfaceAndOperStatusFlags`) and not IF_TYPE 24 | Yes | 48 rows; 2 kept: Realtek Gaming 2.5GbE (type 6, up, 1000 Mbit/s link, 8.44 GB received since boot), Wi-Fi (type 71, down) | Rates from octet deltas. |
| Connection kind | `GetBestRoute2` to 8.8.8.8 (table lookup, no packet sent), then the IF type | Yes | Interface 18, next hop 192.168.0.254, Ethernet (IF type 6, ConnectionType 1) | Map type 6 to Ethernet, 71 to Wi-Fi, 243 and 244 to Cellular, else Other. |
| Network change | `NotifyIpInterfaceChange` | Not probed | n/a | Not tested in this spike; T058 must check it. |
| GPU adapters and names | `D3DKMTEnumAdapters2`, `D3DKMTQueryAdapterInfo(KMTQAITYPE_ADAPTERREGISTRYINFO)` | Yes | NVIDIA GeForce RTX 4080 SUPER; AMD Radeon(TM) Graphics; a software adapter with no name | Exclude the software adapter (see GPU decisions). |
| GPU kind | `KMTQAITYPE_ADAPTERTYPE` | Yes | NVIDIA 0x0000231B (HybridDiscrete); AMD 0x00002323 (HybridIntegrated); software 0x00000105 (SoftwareDevice) | Integrated = HybridIntegrated bit; discrete = HybridDiscrete bit. |
| GPU usage | `D3DKMTQueryStatistics(NODE)`, `GlobalInformation.RunningTime` delta over wall clock | Yes | In a 1 s window: NVIDIA node 0 0.55 %, AMD node 0 6.96 % (desktop mostly idle) | Usage = highest node. Needs two samples. |
| VRAM total | `KMTQAITYPE_GETSEGMENTSIZE` (`DedicatedVideoMemorySize`) | Yes | NVIDIA 16045 MiB; AMD 2022 MiB | Capacity. |
| VRAM used | `D3DKMTQueryStatistics(SEGMENT)`, segments with aperture 0 | Yes | NVIDIA committed 939 MiB, resident 2269 MiB; AMD committed 501 MiB, resident 1176 MiB | Provisional: committed. The two fields differ by 2.4x on NVIDIA; T064 must settle it against Task Manager. |
| GPU temperature, fan, clocks, power | `D3DKMT_ADAPTER_PERFDATA` via `KMTQAITYPE_ADAPTERPERFDATA` (62) | Yes | See the GPU table below | Power is a percentage of maximum, not watts. Fan is valid only when the cap is above zero. |
| GPU caps | `KMTQAITYPE_ADAPTERPERFDATA_CAPS` (63) | Yes | NVIDIA: temperature max 90 C, warning 84 C, fan max 2800 RPM. AMD: all zero | Use the caps to tell whether a fan exists. |
| Per-process GPU | `D3DKMTQueryStatistics(PROCESS_NODE)` and `(PROCESS_SEGMENT)` with `hProcess` | Partly | Works for some same-user processes with `PROCESS_QUERY_INFORMATION \| PROCESS_VM_READ`: `explorer.exe` (NVIDIA 0.00 %, 64.6 MiB), `AMPLibraryAgent.exe`, `JBLQuantumControl.exe` (AMD 7.08 %) | See the decisions for T061 and the error codes below. |
| Thermal zones | PDH `\Thermal Zone Information(*)\Temperature` | Yes (object present) | 1 zone: `\_TZ.TZ10` = 290.00 K = 16.9 C | The only zone is not a plausible CPU temperature. See the decisions for T060. |
| Battery | `GetSystemPowerStatus` | Yes | `BatteryFlag` 128 (no system battery); AC line online; charge unknown | `no_hardware`. |
| Battery notification | `RegisterPowerSettingNotification` | Not probed | n/a | Not needed on a desktop; not tested. |
| Processes | `NtQuerySystemInformation(SystemProcessInformation)` | Yes | 364 processes. Top CPU in one run: claude.exe 1.17 %, audiodg.exe 0.59 %, idea64.exe 0.59 %, MsMpEng.exe 0.10 % | Offsets of user time, kernel time and transfer counts are read by offset; compile-time asserts pin the layout. "I/O" is transfer counts, so it includes non-disk I/O. |
| Latency | `IcmpCreateFile`, `IcmpSendEcho2` | Yes | 127.0.0.1: 0 ms. Default gateway 192.168.0.254: 1 ms. ICMP status 0 for both | Covered by ADR 0006 (32-byte payload, 1 s timeout, one echo per probe). |
| Frame-rate permission | `CheckTokenMembership(S-1-5-32-559)` | Yes (membership) | Member: true; token elevated: false | The ETW session was not started, by design. Whether one can be created was not tested. |

## GPU field availability

| Field | NVIDIA GeForce RTX 4080 SUPER (discrete) | AMD Radeon(TM) Graphics (integrated) |
|---|---|---|
| Usage per node | Yes. Node 0 (3D) 0.55 % | Yes. Node 0 6.96 % |
| VRAM total | Yes. 16045 MiB | Yes. 2022 MiB |
| VRAM used (committed / resident, aperture 0) | 939 / 2269 MiB | 501 / 1176 MiB |
| Temperature | Yes. 35.6 C (max 90 C, warning 84 C) | Yes. 42.0 to 43.0 C (no cap reported) |
| Fan | 0 RPM at 35.6 C. Cap 2800 RPM, so the fan exists; 0 is a zero-RPM reading. Not checked under load | None. Cap 0, so show "—" |
| Core clock | Yes. Node 0 at 210 MHz when idle | Yes. 600 MHz on every node |
| Memory clock | Yes. 405 MHz | Yes. 3000 MHz |
| Power | Percentage of maximum only (0.9 to 2.2 %). No watts | Percentage only (2.7 to 3.9 %). No watts |
| Memory and PCIe bandwidth | 0 (not reported) | 0 for memory; PCIe counter 3 B (not reported) |
| Name | Yes | Yes |

Adapter kind bits: NVIDIA 0x231B includes HybridDiscrete; AMD 0x2323 includes HybridIntegrated. The software adapter (0x105) is `SoftwareDevice`.

## Failure codes

- `IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS`: Win32 1 (`ERROR_INVALID_FUNCTION`) on volume `\\?\Volume{fbfa6d1a-f0b2-11f1-98ef-701ab82ae94a}`, which has no mount point.
- `CreateFileW(\\.\PhysicalDrive2` to `15`): Win32 2 (`ERROR_FILE_NOT_FOUND`) at access 0, `FILE_READ_ATTRIBUTES` and `GENERIC_READ`. These drives are absent. This is not an access problem.
- Software adapter: the registry name query fails with NTSTATUS 0xC0000034 (`STATUS_OBJECT_NAME_NOT_FOUND`). Node queries and perf data fail with NTSTATUS 0xC000000D (`STATUS_INVALID_PARAMETER`).
- Per-process GPU with `PROCESS_QUERY_LIMITED_INFORMATION`: NTSTATUS 0xC000000D for every process tried, including `explorer.exe`, which does use the GPU. The limited right is not enough.
- Per-process GPU with `PROCESS_QUERY_INFORMATION | PROCESS_VM_READ`: NTSTATUS 0xC000000D for some process and adapter pairs (for example `claude.exe` on all three adapters, and `idea64.exe` on all three in the last run). The probe's own process gets the same code from its pseudo-handle, because it creates no D3D device. The reading "no GPU context for this process on this adapter" fits, but it was not proven.
- `OpenProcess`: Win32 5 (`ERROR_ACCESS_DENIED`) for `MsMpEng.exe`, `dwm.exe` and `audiodg.exe` (the last with the query-plus-read rights), and for pid 4 (System) in an earlier run.
- PDH: no counter failed to add or collect. Nothing else failed, and nothing panicked.

## Decisions for T055 to T062

1. **T055 (CPU).** Total from `GetSystemTimes`. Per-core from `NtQuerySystemInformation(SystemProcessorPerformanceInformation)`; efficiency class from `GetSystemCpuSetInformation`. Frequency = PDH `% Processor Performance` x `CallNtPowerInformation` `MaxMhz`, with the PDH query open only while the panel is open. Do not use `CurrentMhz`: it stayed at 4700 on every core.
2. **T056 (memory).** `GlobalMemoryStatusEx` and `GetPerformanceInfo` as specified. Commit and cache from `PERFORMANCE_INFORMATION`. Swap is not exposed directly without elevation, so use CommitLimit - PhysicalTotal as the swap total and label it approximate; T064 checks it.
3. **T057 (disk).** `IOCTL_DISK_PERFORMANCE` on `\\.\PhysicalDriveN` with desired access 0; no PDH fallback needed. Volume to disk through `IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS` with access 0. A volume without extents shows no disk I/O and does not fail the source. Identify volumes by GUID path. Free space at most once a minute.
4. **T058 (network).** `GetIfTable2` filtered on `HardwareInterface` (bit 0) and not loopback. `GetBestRoute2` gives the primary connection. `NotifyIpInterfaceChange` was not probed; T058 implements it and T064 checks it.
5. **T059 (GPU).**
   - Enumerate with `D3DKMTEnumAdapters2`. Exclude adapters whose type has `SoftwareDevice` (bit 2).
   - Kind: `HybridIntegrated` (bit 5) is integrated; `HybridDiscrete` (bit 4) is discrete.
   - Usage = highest node's running-time delta over wall clock.
   - VRAM total from `KMTQAITYPE_GETSEGMENTSIZE`; VRAM used from aperture-0 `BytesCommitted`, provisional until T064.
   - Temperature from `D3DKMT_ADAPTER_PERFDATA.Temperature` (deci-Celsius). Fan from `FanRPM`, shown only when `MaxFanRPM` > 0. Clock from node 0 `NodePerfData.Frequency` (Hz).
   - Power: no watts exist. `power_w` is `None` with `DriverMissingField` on both GPUs.
   - `D3DKMT_ADAPTER_PERFDATA` is not in windows-sys 0.61.2. The sampler declares it from `d3dkmthk.h`; the probe's declaration works and gives plausible temperature and memory-clock values.
6. **T060 (thermal and battery).**
   - Thermal: the PDH zone source works, but its single zone (16.9 C) is not a plausible CPU temperature on a running desktop. This needs an owner decision. Option A: report it as a zone and never label it CPU. Option B: report `no_sensor` for the CPU temperature here when the value is implausible. The probe does not decide between them.
   - Battery: `GetSystemPowerStatus` gives `BatteryFlag` 128, so `no_hardware`.
7. **T061 (processes).** `NtQuerySystemInformation(SystemProcessInformation)` works unelevated. Per-process GPU needs `PROCESS_QUERY_INFORMATION | PROCESS_VM_READ` on the top candidates; the limited right does not work here. Protected or other-account processes return access denied and show "—". The sampler must not read process memory; the right is requested only to query GPU statistics. Treat NTSTATUS 0xC000000D as "no GPU context on this adapter" for that process.
8. **T062 (capability probe).** On this machine: CPU, CPU detail, memory, disk space, disk I/O, network, GPU, GPU detail (as in the table), processes and latency are available. Thermal is present but implausible (see T060). Battery is `no_hardware`. Frame rate has the permission (group member) but its session is untested.
9. **T063 (smoke test).** The 50 ms budget for a second sample was not measured in this spike. T063 measures it.
10. **No elevation needed.** Every Windows source probed works without administrator rights and without a driver. None needs a service.

## Trimmed real output

Lines marked `...` were removed. The sample is from the final run of `cargo run -p vitalis-sensors --example probe`.

```
Windows source probe (task T054). Read-only; no elevation, driver or setting is changed.
logical processors reported by the runtime: 16
  system volume (SystemDrive C:): \\?\Volume{ea05d5d5-928f-4060-a36d-38e33b3a9dca}\
(a) CPU
  GetSystemTimes: OK, total busy 2.8 % over 1.00 s (idle 155937500 and kernel 158125000 and user 2343750 in 100 ns units)
  NtQuerySystemInformation(SystemProcessorPerformanceInformation): OK, 16 logical processors
    core  0: busy   4.62 %  efficiency class 0
    core  1: busy   1.56 %  efficiency class 0
    core  2: busy   4.62 %  efficiency class 0
    ...
  GetSystemCpuSetInformation: OK, 16 logical processors, EfficiencyClass values [0]
(b) Memory
  GlobalMemoryStatusEx: OK, load 43%, physical 61.61 GiB total, 34.97 GiB available
  GlobalMemoryStatusEx: commit limit 65.49 GiB, available commit 31.02 GiB (ullTotalPageFile is the commit limit)
  GetPerformanceInfo: OK, cached (SystemCache) 34.97 GiB, commit 34.47 GiB of limit 65.49 GiB, page size 4096 bytes
  GetPerformanceInfo: physical total 61.61 GiB, available 34.97 GiB, processes 364, threads 6805
(c) Volumes and disks
  volume \\?\Volume{ea05d5d5-928f-4060-a36d-38e33b3a9dca}\
    mounts C:\; label Sistema; space total 1861.9 GiB, free 1208.2 GiB
    device opened with access 0; extents disk [0]
  volume \\?\Volume{d1675f76-e851-4ee1-bcdd-771a0ee558e4}\
    mounts E:\; label Armazenamento; space total 7451.0 GiB, free 5381.5 GiB
    device opened with access 0; extents disk [1]
  ...
  volume \\?\Volume{fbfa6d1a-f0b2-11f1-98ef-701ab82ae94a}\
    mounts no mount point; label (no label); space total 1832.5 GiB, free 1441.8 GiB
    device opened with access 0; extents FAILED, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS failed, Win32 error 1 (0x00000001)
  physical drive opens, unelevated (access tried in order: access 0, FILE_READ_ATTRIBUTES, GENERIC_READ):
    numbers absent (ERROR_FILE_NOT_FOUND, 2, at every access level): [2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15]
  PhysicalDrive0 opened with access 0: IOCTL_DISK_PERFORMANCE OK, storage device number 0
    cumulative read 235870.1 MiB, written 301496.7 MiB; rate over 1.00 s: read 0.00 MiB/s, write 11.18 MiB/s
  PhysicalDrive1 opened with access 0: IOCTL_DISK_PERFORMANCE OK, storage device number 1
  PDH \PhysicalDisk(*)\Disk Write Bytes/sec: 3 instances
    0 C:               11680312.8
    1 E:                      0.0
    _Total             11680312.8
(d) Network
  GetIfTable2: OK, 48 rows, 2 shown (hardware, not loopback), 46 excluded
    index  18 type   6 up true  link   1000 Mbit/s  in     8439194765 B  out      437878429 B  rx      6809 B/s  tx       646 B/s  "Ethernet"
    index  17 type  71 up false link      0 Mbit/s  in              0 B  out              0 B  rx         0 B/s  tx         0 B/s  "Wi-Fi"
  GetBestRoute2 to 8.8.8.8: OK, interface 18, next hop 192.168.0.254
  primary connection: Ethernet (IF type 6, ConnectionType 1) via "Realtek Gaming 2.5GbE Family Controller"
(e) GPU adapters (D3DKMT, unelevated)
  slot 0: "NVIDIA GeForce RTX 4080 SUPER" LUID 00000000:0420B5EC
    KMTQAITYPE_ADAPTERTYPE: 0x0000231B [RenderSupported, DisplaySupported, PostDevice, HybridDiscrete, ACGSupported, SupportSetTimingsFromVidPn, RuntimePowerManagement]
    dedicated video memory (GETSEGMENTSIZE): 16045 MiB
    nodes 15, memory segments 3
    perf caps (ADAPTERPERFDATA_CAPS): TemperatureMax 90.0 C, TemperatureWarning 84.0 C, MaxFanRPM 2800, ...
  slot 1: "AMD Radeon(TM) Graphics" LUID 00000000:0001AC93
    KMTQAITYPE_ADAPTERTYPE: 0x00002323 [RenderSupported, DisplaySupported, HybridIntegrated, ACGSupported, SupportSetTimingsFromVidPn, RuntimePowerManagement]
    dedicated video memory (GETSEGMENTSIZE): 2022 MiB
    nodes 11, memory segments 5
  slot 2: "(no name: D3DKMTQueryAdapterInfo(KMTQAITYPE_ADAPTERREGISTRYINFO) failed, NTSTATUS 0xC0000034)" LUID 00000000:0001AC2B
    KMTQAITYPE_ADAPTERTYPE: 0x00000105 [RenderSupported, SoftwareDevice, ACGSupported]
  GPU slot 0 "NVIDIA GeForce RTX 4080 SUPER": usage over 1.00 s
    node  0: usage   0.55 %, clock    210.0 MHz (NodePerfData.Frequency)
    ...
    GPU usage (highest node): 0.55 %
    VRAM (local segments, aperture 0): committed 939 MiB, resident 2269 MiB of 16045 MiB dedicated; failed segments 0
    segment 1: aperture 0, committed 939 MiB, resident 2269 MiB
    perf data: temperature 35.6 C [reported], fan 0 RPM [0 (not reported)], power 0.9 % of max [reported], memory clock 405 MHz [reported]
  GPU slot 1 "AMD Radeon(TM) Graphics": usage over 1.00 s
    node  0: usage   6.96 %, clock    600.0 MHz (NodePerfData.Frequency)
    ...
    VRAM (local segments, aperture 0): committed 501 MiB, resident 1176 MiB of 2022 MiB dedicated; failed segments 0
    perf data: temperature 42.0 C [reported], fan 0 RPM [0 (not reported)], power 3.9 % of max [reported], memory clock 3000 MHz [reported]
  GPU slot 2 "(no name: ...)": usage over 1.00 s
    node  0: FAILED, D3DKMT_QUERYSTATISTICS_NODE failed, NTSTATUS 0xC000000D
    ...
    perf data (ADAPTERPERFDATA): FAILED, D3DKMTQueryAdapterInfo(KMTQAITYPE_ADAPTERPERFDATA) failed, NTSTATUS 0xC000000D
(f) Thermal zones and processor frequency (PDH)
  PDH \Thermal Zone Information(*)\Temperature: 1 instances
    \_TZ.TZ10                    290.00 K = 16.9 C
    hottest zone: 16.9 C
  PDH \Processor Information(_Total)\% Processor Performance [_Total]: 92.7 % of max = 4359 MHz (max 4700 MHz from CallNtPowerInformation)
  CallNtPowerInformation(ProcessorInformation): OK, 16 processors, max 4700 MHz, current MHz per processor [4700, 4700, ...]
(g) Battery
  GetSystemPowerStatus: OK, BatteryFlag 128 (no system battery (no_hardware)), AC line online, charge unknown
(h) Processes (NtQuerySystemInformation SystemProcessInformation)
  364 processes in the second reading; CPU share over 1.00 s, 16 logical processors
    pid  27500 claude.exe                   CPU   1.17 %  working set    465.8 MiB  I/O       760 B/s  threads 36
    pid   6156 audiodg.exe                  CPU   0.59 %  working set     99.1 MiB  I/O         0 B/s  threads 23
    pid  18680 idea64.exe                   CPU   0.59 %  working set   4623.3 MiB  I/O       426 B/s  threads 181
    pid   5112 MsMpEng.exe                  CPU   0.10 %  working set    835.1 MiB  I/O         0 B/s  threads 75
  per-process GPU (D3DKMT_QUERYSTATISTICS_PROCESS_NODE and _PROCESS_SEGMENT), two samples about 1 s apart:
    control, this process (pseudo-handle), node 0 of GPU slot 0: FAILED, D3DKMT_QUERYSTATISTICS_PROCESS_NODE failed, NTSTATUS 0xC000000D
    pid 10500 explorer.exe [PROCESS_QUERY_INFORMATION|PROCESS_VM_READ]
      GPU slot 0: engine usage 0.00 % (sum of engines); committed 64.6 MiB (all segments)
    ...
(i) Latency (IcmpSendEcho2, one echo each, 32-byte payload, 1000 ms timeout)
  127.0.0.1: OK, ICMP status 0, round trip 0 ms
  default gateway 192.168.0.254: OK, ICMP status 0, round trip 1 ms
(j) Group membership and elevation
  token elevated: false
  Performance Log Users (S-1-5-32-559) member: true; no ETW session was started
```

## Limits of this spike

- The machine was mostly idle. GPU usage is near zero, and fan and power under load were not sampled.
- One probe run is one sample. The process list changes between runs, and the PDH thermal value is one reading.
- The VRAM field choice is not yet checked against Task Manager (T064).
- `NotifyIpInterfaceChange`, `RegisterPowerSettingNotification` and an ETW session were not tested.
- The per-read cost was not measured (T063).
- The `D3DKMT_ADAPTER_PERFDATA` layout comes from the SDK header 10.0.26100.0. The plausible temperature and memory-clock values support it, but it was checked on these two drivers only.
- The ICMP gateway echo follows ADR 0006 (one echo, 32-byte payload, 1 s timeout). The loopback echo never leaves the machine.

## GPU source cost: measurement and flag split (performance task)

**Date**: 2026-12-06, same machine (KSDESK, two GPUs: AMD Radeon(TM) Graphics, NVIDIA GeForce RTX 4080 SUPER). **Why**: the resource baseline puts the `gpu` indicator at 1.39 % of one core, about 14 ms per 1 s tick. Lightness is the first criterion, so the GPU source was measured call by call before anything was changed.

**Bench**: `crates/vitalis-sensors/examples/gpu_bench.rs`, run with `cargo run --release -p vitalis-sensors --example gpu_bench`. 200 ticks about 100 ms apart. Table 1 replays each D3DKMT call on its own with the sampler's structures (engine node, memory segment, performance data). Table 2 replays the re-enumeration (every 30 s). Table 3 times `GpuSampler::sample` in wall time (`Instant`) and in thread CPU time (`QueryThreadCycleTime`, calibrated on a busy loop at about 4,680 cycles per microsecond). Table 4 compares query variants and Table 5 checks an adapter-level counter. The numbers vary by about 10 % from one run to the next, so the before and after runs are each a range.

**Before** (the sampler as it was: `sample(detail, now)` read every engine node, the performance data and every segment on each call; three runs):

| Call (Table 3) | Wall mean | Wall p95 | CPU mean | CPU p95 |
|---|---|---|---|---|
| `sample(detail = false)`, the `gpu` indicator (runs: 11.7, 12.5, 11.9 ms CPU mean) | 12.1 to 14.0 ms | 18.2 to 23.3 ms | 12.0 ms (average) | 17.1 to 17.3 ms |
| `sample(detail = true)`, the GPU panel (runs: 11.8 to 12.8 ms CPU mean) | 12.4 to 14.0 ms | 18.1 to 19.2 ms | 12.4 ms (average) | 16.9 to 17.8 ms |

Table 1, run 2 (the per-node run), per tick: NVIDIA, 15 node calls at 472 µs mean and 976 µs p95, 7.09 ms per tick; AMD, 11 node calls at 419 µs and 824 µs, 4.61 ms per tick. Performance data: 19 µs (NVIDIA) and 107 µs (AMD). Segments: 0.5 to 0.7 µs per call. Table 4 (run 3): a node query costs 505 µs back to back and 516 µs 100 ms apart; `D3DKMT_QUERYSTATISTICS_NODE2` costs 568 µs (no cheaper); an adapter query costs 0.3 µs. Table 2: re-enumeration costs about 0.1 ms per round, every 30 s. The per-node table of the same run puts every node between 390 and 500 µs per call (the 3D node of the NVIDIA GPU, which is the first call of its tick, reads 772 µs), so the cost is per call, not per engine type.

**After** (flag split; one clean run):

| Call | Wall mean | Wall p95 | CPU mean | CPU p95 |
|---|---|---|---|---|
| `sample(GPU)`, the `gpu` indicator (usage only) | 10.6 ms | 13.8 ms | 9.6 ms | 13.2 ms |
| `sample(GPU_VRAM)`, the `vram` indicator | 5.1 µs | 6.8 µs | 5.8 µs | 7.5 µs |
| `sample(GPU_TEMP)`, the `gtp` indicator | 125 µs | 655 µs | 121 µs | 638 µs |
| `sample(panel)`: GPU, VRAM, TEMP and DETAIL | 10.6 ms | 15.2 ms | 10.1 ms | 14.6 ms |

Table 1 in the same run: NVIDIA 374 µs per node call (p95 709 µs), 5.62 ms per tick; AMD 447 µs (p95 881 µs), 4.92 ms per tick. The replayed calls are the same before and after, so this run shows the machine's own variation.

**Summary, the cost of one tick for each GPU indicator** (CPU mean): `gpu` 12.0 ms to 9.6 ms; `vram` 12.0 ms to 0.006 ms; `gtp` 12.0 ms to 0.12 ms; GPU panel 12.4 ms to 10.1 ms. The `vram` and `gtp` indicators are hidden by default, and before this change each of them cost as much as `gpu`.

**Floor**: a usage read needs every engine node, because the usage is the busiest node and PDH's `GPU Engine` counters reach every node. Each node is one call of 0.37 to 0.5 ms, so the exact floor on these two GPUs is 26 calls, about 10 ms per tick. The node walk is 99 % of the `gpu` tick. The adapter-level counters do not identify the busy nodes: the DMA buffer call count (`ReferenceDmaBuffer.NbCall`, 0.3 µs) moved on every tick while the 3D node was busy (Table 5), so it cannot be used to skip nodes. The 2 ms target is not reachable with exact per-second reads.

**Cadence option, analysed and not applied**: read the two 3D nodes every tick and the other 24 nodes every K ticks. Calls per tick are 2 + 24/K: K = 2 gives 14 calls (about 5.9 ms), K = 4 gives 8 (about 3.4 ms), K = 8 gives 5 (about 2.1 ms), and 2 ms needs K of about 10 s. A node that becomes busy is then seen up to K − 1 s late, so a short burst on a copy, video or compute engine is reported with the wrong value for those seconds. A burst of one second every few seconds would fail the SC-007 rule of at least 90 % of seconds within 3 pp. The accuracy cannot be shown on this machine, because the accuracy check loads only the 3D nodes (the other engines read 0.00 to 0.37 %). The rule for this task was to skip the idea when the accuracy is not shown, so it is not applied. An exact route to a much lower cost would be an event trace of the GPU packet events (the DirectX kernel ETW provider). That was not evaluated; it is a new consumer and an owner decision.

**What changed**
- `crates/vitalis-sensors/src/lib.rs`: `SourceSet::GPU_VRAM` (bit 13) and `GPU_TEMP` (bit 14), documented; `GPU` is usage only; `GpuInfo` fields say which flag fills them; test for the flag set.
- `crates/vitalis-core/src/planner.rs`: `gpu` requests `GPU`, `vram` requests `GPU_VRAM`, `gtp` requests `GPU_TEMP`; the GPU panel requests all three plus `GPU_DETAIL` and `PROCESSES`.
- `crates/vitalis-sensors/src/windows/mod.rs`: the GPU sampler is called when any GPU flag is wanted and receives the flags.
- `crates/vitalis-sensors/src/windows/gpu.rs`: `sample(wanted: SourceSet, now)`; a `Reads` value says what each call reads. Usage walks the nodes; video memory reads the segments; the temperature and the fan and clock of the detail read the performance data; node 0 is read alone for the clock when usage is not wanted. The usage buffer is recycled between ticks, so a tick does not allocate a node list. The node count and the segment count are read once when an adapter is opened and kept, as before (they are read again only on enumeration), so no discovery happens per tick.
- Tests: `lib.rs` (flag set), `planner_matrix.rs` (each GPU indicator requests its own flag; the panel requests all four), `gpu.rs` (`Reads` mapping; a live check that each flag fills only its own fields; `local_resident` takes an iterator and still reports unknown after a failed segment query).
- `crates/vitalis-sensors/examples/accuracy.rs`: requests `GPU_VRAM` as well, otherwise the VRAM rows of the accuracy check would have no data.
- Not changed: `crates/vitalis-sensors/src/fake.rs` still answers GPU readings only for `GPU` and `GPU_DETAIL`. No existing test depends on `vram` or `gtp` through the fake, but it should also answer `GPU_VRAM` and `GPU_TEMP`; that file was outside the change list.

**Accuracy after the change** (`tools\windows\accuracy-check.ps1`, one run, 30 s, CPU and copy load as usual):
- GPU usage, AMD: mean difference 0.06 pp, 30 of 30 seconds within 3 pp. NVIDIA: 0.18 pp, 30 of 30.
- GPU video memory, AMD and NVIDIA: 0.00 pp, 30 of 30 (matches `\GPU Adapter Memory Dedicated Usage`).
- Summary 10 pass, 2 fail, 1 information. The two failing rows are not GPU rows: CPU usage against `% Processor Utility` (mean difference 3.48 pp, 14 of 30 seconds within tolerance) and disk read rate (103 % mean difference, 26 of 30). `cpu.rs` and `disk.rs` were not changed. The baseline run on the old code was not done, so this run does not show whether those two rows also failed before the change.

**Observation**: one bench run (the first after a rebuild) had the node calls blocked for tens of milliseconds of wall time per tick (CPU mean unchanged at 10 ms; wall p95 384 ms). The next run was normal. This is not explained; it is a wall-time stall, not CPU cost.

**Limits**: the before and after runs were made on different occasions. The replayed node calls, which this change does not touch, also dropped by about 1.0 ms between them (11.6 ms per tick on average before, 10.5 ms after), so about 40 % of the 2.4 ms difference in the `gpu` tick is run-to-run variation. Within one run, the usage-only tick is about 0.5 ms cheaper than the full panel tick, which covers the performance query and the segment queries. The real gain of the change is on the `vram` and `gtp` indicators; the `gpu` indicator keeps the floor of the exact read.

**Cadence applied (decision of the project owner, 2026-12-06).** The option that the paragraph "Cadence option, analysed and not applied" describes is now applied in `gpu.rs`. That paragraph is kept as the record of the analysis; this block is the decision and its measurements.

- **Schedule.** The 3D engine node of each GPU is read on every tick. Every other node is read on every fourth tick, staggered by its index: node `i` is read when `(tick + i) % 4 == 0`, so the reads spread over the ticks. The first usage read after usage was enabled reads every node. The GPU panel (`GPU_DETAIL`) reads every node on every tick.
- **Held values.** A node that is not read keeps its last percentage. Each node's percentage is its running time over the time since its own last good reading, so a read after 4 s is a 4-second average. A counter reset or a zero interval gives no percentage for that read. A failed read on a due node gives it no percentage on that tick and keeps its last good reading. The reported usage is the maximum of the current percentages, fresh or held.
- **Engine type.** From `D3DKMT_NODEMETADATA` (`KMTQAITYPE_NODEMETADATA`), queried once per node count and carried over the 30-second re-enumeration. If the query fails, nodes 0 and 1 count as 3D.
- **Usage not wanted.** The readings are forgotten, so the next usage read starts over and gives no usage, instead of averaging over the time in between. Before this change, a stale reading could give an average over the gap after the flag returned.

**Trade-off (accepted by the owner).** A burst on a non-3D engine (copy, video, compute, other) is averaged over that node's read interval, up to 4 s. Its running time is kept, so the average over the interval is exact, but the peak is smoothed and can be reported up to 3 s late: a 1 s burst inside a 3 s interval reads one third. This cannot be measured on this machine, because the accuracy check loads only the 3D engines (the other engines read 0.00 to 0.37 %). The SC-007 rule (within 3 pp for at least 90 % of seconds) may not hold for short bursts on non-3D engines.

**Measured after the change**, same session as the before run above (`cargo run --release -p vitalis-sensors --example gpu_bench`; before = the unchanged code, run first; each run is one sample of the bench's 200 ticks, about 100 ms apart):

| Call (Table 3) | Before: wall mean / CPU mean | After: wall mean / CPU mean | After: CPU p95 |
|---|---|---|---|
| `sample(GPU)`, the `gpu` indicator | 10.6 ms / 10.5 ms | 3.8 ms / 3.7 ms | 5.65 ms |
| `sample(panel)`, the GPU panel | 11.2 ms / 11.1 ms | 11.7 ms / 11.4 ms | 17.0 ms |
| `sample(GPU_VRAM)`, the `vram` indicator | 5.1 µs / 6.0 µs | 5.7 µs / 6.3 µs | 8.4 µs |

The panel is unchanged within run noise, as designed (it reads every node). The schedule makes about 8 node calls per tick (2 three-D nodes and 6 of the 24 others), which matches the 3.7 ms at the 0.47 ms per call that Table 1 shows in this run. The bench spaces its ticks 100 ms apart, so held values last 400 ms there, not 4 s: the bench does not show the 4-second smoothing. Table 1 still replays every node on every tick (about 12.8 ms per tick), because it replays the calls, not the sampler.

**Accuracy after the change** (`powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\accuracy-check.ps1`, 30 s, two runs on 2026-12-06; the second run was made only to list the failing rows that the first run's filter did not show):
- GPU usage, AMD: mean difference 0.06 pp (run 1) and 0.13 pp (run 2); 30 of 30 seconds within 3 pp in both runs. NVIDIA: 0.47 pp (run 1) and 0.13 pp (run 2); 30 of 30 in both runs.
- GPU video memory, AMD and NVIDIA: 0.00 to 0.01 pp, 30 of 30 in both runs.
- Summary: run 1, 8 pass, 4 fail, 1 information (its four failing rows were not listed); run 2, 9 pass, 3 fail, 1 information. The failing rows of run 2 are CPU usage against `% Processor Utility` (5.94 pp, 5 of 30 seconds within tolerance), CPU time (information, counted as a fail: 0.99 pp, 26 of 30 seconds) and disk read (10.13 %, 23 of 30 seconds). These are not GPU rows; `cpu.rs` and `disk.rs` were not changed. The change lowers the sampler's own CPU by about 7 ms per second, under 0.05 pp of the system CPU on 16 logical processors, too little to explain the CPU row.

**What changed**
- `crates/vitalis-sensors/src/windows/gpu.rs`: the schedule (`should_read_node`), the per-node state and deltas (`node_percent`, `record_node_read`, `busiest_percent`), the usage read (`update_usage`), the engine kinds (`is_3d_engine`, `node_engine_type`) and the carry-over over re-enumeration (`usage_for_nodes`). The whole-GPU delta and its unit tests were replaced by tests of the schedule, the per-node delta over unequal intervals, held values, failed reads, reset and the carry-over.
- Nothing else changed: `planner.rs`, `lib.rs`, `windows/mod.rs`, the bench and the accuracy script are untouched.

**Limits of this change.** The unit tests use synthetic counters: they prove the arithmetic, not the hardware behavior. The 4-second smoothing and the SC-007 rule for bursts on non-3D engines are not measured by the bench or by the accuracy check.
