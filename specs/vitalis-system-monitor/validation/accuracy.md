# Accuracy validation (SC-007)

Task T064. Spec SC-007: the readings match the system tools (Task Manager on Windows, Activity Monitor on macOS) within 3 percentage points for usage and 5% for rates, when sampled at the same moments.

The Windows sampler is `vitalis_sensors::windows::WindowsSampler`. Its values are compared with the Windows performance counters that Task Manager reads. The automated comparison is `tools/windows/accuracy-check.ps1`; the sampler side is `crates/vitalis-sensors/examples/accuracy.rs`.

## Tolerance rules

- **Usage readings** (CPU, memory in use, system volume occupied, GPU usage, video memory as a share of its capacity): the difference is in percentage points (pp). Each second must be within 3 pp.
- **Rates** (network received and sent, disk read and write): the difference is a percentage of the reference, where the reference is floored at 4 KiB/s (`max(reference, 4096 B/s)`), so that tiny values do not inflate the percentage. Each second must be within 5%.
- **Pass** when the mean difference is within tolerance and at least 90% of the seconds (27 of 30) are within tolerance. Otherwise **Fail**.
- **CPU reference**: `% Processor Utility` decides Pass or Fail, because it is the value Task Manager shows. `% Processor Time` is reported for information.
- **Committed memory** is information only. It is not part of SC-007.
- **Thermal and battery** are not compared. The sampler reports them as unavailable and the reason is recorded (see the results).
- **Same moments**: the checker writes one line per counter sample to a sync file, and the example takes its own sample when that line appears. The pairing latency was 21 ms on average and 24 ms at most.

## Manual procedure (Task Manager, owner)

1. Start Vitalis and keep its panel with the readings open. Leave it running for at least 30 seconds before comparing.
2. Open Task Manager (Ctrl+Shift+Esc). On the Performance tab, use View > Update speed and choose the fastest setting.
3. Make at least 10 comparisons, some at idle and some under load (for example, a short build or a CPU burn). For each reading, note the Task Manager value and the Vitalis value at the same moment, ideally from one screenshot.
   - **CPU**: Task Manager "Utilization" (%) against the Vitalis CPU (%). Tolerance 3 pp.
   - **Memory**: Task Manager Memory "In use" (GB) against the Vitalis memory used (%). Compute the percentage with the total shown by Task Manager. Tolerance 3 pp.
   - **Network**: the Ethernet or Wi-Fi card, "Receive" and "Send". Task Manager shows bits per second (Kbps or Mbps), so multiply the Vitalis bytes per second by 8 before comparing. Tolerance 5%.
   - **Disk**: the physical disks, "Read speed" and "Write speed". Vitalis reports the sum over the physical disks, so add the Task Manager values of the disks. Tolerance 5%.
   - **System volume occupied**: File Explorer, This PC, the system drive (C:): "Used" against "Capacity", against the Vitalis occupied (%). Tolerance 3 pp.
   - **GPU usage**: Task Manager GPU 0 and GPU 1 (matched by name). Use the highest engine percentage that Task Manager shows. Tolerance 3 pp.
   - **Video memory**: Task Manager "Dedicated GPU memory" (used / total) for each GPU, against the Vitalis VRAM used as a percentage of its capacity. Tolerance 3 pp.
4. Record each comparison as Pass or Fail in the table below, with the two values and the difference.
5. Thermal and battery: not applicable on this machine (no thermal zone and no battery).

## Automated procedure

Run from the repository root with Windows PowerShell 5.1 and no elevation:

```
powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\accuracy-check.ps1
```

The optional `-Seconds` parameter sets the run length (12 to 600, default 30). What the script does:

1. Builds the example with `cargo build --release -p vitalis-sensors --example accuracy`, then runs `accuracy.exe 30 <sync file>` (the same program as `cargo run ... -- 30`, with the sync file argument).
2. Reads the counters with `Get-Counter` at one-second intervals. The counter names are resolved from the Perflib tables, as in `measure-idle.ps1`. Several Perflib indices can share one English name, so each candidate is matched against the counters that the localized counter set lists. The GPU counters have no pt-BR name and keep the English one.
3. Creates light load, all local: two background jobs burn two logical processors for 10 seconds in the middle of the run (seconds 10 to 20), and one 200 MiB file is copied between two temporary files at second 3. No network traffic is generated; the network is compared on the idle traffic.
4. Pairs each second, computes the statistics, prints the Markdown tables and exits with code 1 when a reading fails.
5. Removes its jobs, example process and temporary folder. Nothing is left behind.

Limits of the automated check:

- The network load is idle traffic only.
- The disk copy is partly absorbed by the write cache, so the disk load is modest (the copy did not show as one spike).
- Only the Windows 11 pt-BR machine below was tested.
- Thermal and battery are not compared.

## Results on this machine

| Item | Value |
|---|---|
| Date and time | 2026-12-06, 00:29 local time. The two GPU video memory rows come from a second run at 00:38 (see the explanation below); no run file records that run. |
| Machine | KSDESK, Windows 11 Pro (build 26300), AMD Ryzen 7 9800X3D, 16 logical processors, 61.6 GiB RAM |
| GPUs | AMD Radeon(TM) Graphics (integrated, LUID 00000000_0001AC93); NVIDIA GeForce RTX 4080 SUPER (LUID 00000000_0420B5EC) |
| Physical interfaces counted by the sampler | Realtek Gaming 2.5GbE Family Controller (Ethernet, LUID 00060080_01000000, counter instance `realtek gaming 2.5gbe family controller`); Intel(R) Wi-Fi 6E AX210 160MHz (LUID 00470080_00000000, disconnected, counter instance `intel[r] wi-fi 6e ax210 160mhz`) |
| Thermal | Not applicable: no_sensor (sampler reason `NoSensor`) |
| Battery | Not applicable: no_hardware (sampler reason `NoHardware`) |
| Run | 30 seconds, 30 pairs; counters through `Get-Counter`; example sample 21 ms (mean) and 24 ms (max) after its counter sample |
| Tools | cargo 1.99.1; Windows PowerShell 5.1; the sampler and example from this repository |

| Reading | Reference (performance counter) | Mean sampler | Mean reference | Mean difference | Max difference | Seconds within tolerance | Status (Windows, this machine) | macOS |
|---|---|---|---|---|---|---|---|---|
| CPU usage (Task Manager) | `% Processor Utility`, _Total | 8.4 % | 9.9 % | 2.09 pp | 4.81 pp | 23/30 | **Fail** | Not run (needs a Mac) |
| CPU usage, information | `% Processor Time`, _Total | 8.4 % | 8.4 % | 0.36 pp | 1.08 pp | 30/30 | Pass (information, not the reference) | Not run (needs a Mac) |
| Memory in use | Available MBytes; total from Win32_ComputerSystem | 45.3 % | 45.3 % | 0.00 pp | 0.01 pp | 30/30 | Pass | Not run (needs a Mac) |
| Memory committed (information) | Committed Bytes | 37,368 MiB | 37,366 MiB | 1.9 MiB | 15.6 MiB | 30/30 | Info (not in SC-007) | Not run (needs a Mac) |
| Network received, physical interfaces | Network Interface, Bytes Received/sec, matched instances | 854 B/s | 849 B/s | 0.27 % | 2.07 % | 30/30 | Pass | Not run (needs a Mac) |
| Network sent, physical interfaces | Network Interface, Bytes Sent/sec, matched instances | 355 B/s | 354 B/s | 0.01 % | 0.30 % | 30/30 | Pass | Not run (needs a Mac) |
| Disk read, all physical disks | PhysicalDisk(_Total), Disk Read Bytes/sec | 4,560 B/s | 6,409 B/s | 1.05 % | 31.38 % | 29/30 | Pass | Not run (needs a Mac) |
| Disk write, all physical disks | PhysicalDisk(_Total), Disk Write Bytes/sec | 4,705,985 B/s | 4,711,765 B/s | 1.54 % | 45.19 % | 29/30 | Pass | Not run (needs a Mac) |
| System volume occupied | LogicalDisk(C:), % Free Space, 100 minus | 34.1 % | 34.1 % | 0.01 pp | 0.01 pp | 30/30 | Pass | Not run (needs a Mac) |
| GPU usage, AMD Radeon(TM) Graphics | GPU Engine, Utilization Percentage, busiest engine type | 6.1 % | 6.1 % | 0.08 pp | 0.21 pp | 30/30 | Pass | Not run (needs a Mac) |
| GPU video memory, AMD Radeon(TM) Graphics | GPU Adapter Memory, Dedicated Usage, share of capacity | 64.6 % | 64.6 % | 0.00 pp | 0.01 pp | 30/30 | **Pass** (run at 00:38, no run file) | Not run (needs a Mac) |
| GPU usage, NVIDIA GeForce RTX 4080 SUPER | GPU Engine, Utilization Percentage, busiest engine type | 5.1 % | 5.0 % | 0.15 pp | 0.60 pp | 30/30 | Pass | Not run (needs a Mac) |
| GPU video memory, NVIDIA GeForce RTX 4080 SUPER | GPU Adapter Memory, Dedicated Usage, share of capacity | 15.5 % | 15.5 % | 0.00 pp | 0.00 pp | 30/30 | **Pass** (run at 00:38, no run file) | Not run (needs a Mac) |
| Thermal (hottest zone) | not compared | - | - | - | - | - | Not applicable: no_sensor | Not run (needs a Mac) |
| Battery | not compared | - | - | - | - | - | Not applicable: no_hardware | Not run (needs a Mac) |

Summary on Windows (recounted 2026-12-07 from the table above): of the 11 SC-007 readings, 10 pass and 1 fails, the CPU reading against `% Processor Utility`. Two rows are information only: CPU against `% Processor Time` (pass, information) and committed memory (no tolerance). Thermal and battery are not applicable (no sensor, no battery). The two video memory rows pass in the 00:38 run, which has no run file (see the explanation below). SC-007 is recorded as Partial, not Pass, because the CPU reference is an open owner decision.

Per-second values (sampler against reference; disk and network in bytes per second):

| t (s) | CPU sampler % | CPU utility % | Memory used sampler % | Memory used reference % | Disk write sampler | Disk write reference | Net rx sampler | Net rx reference |
|---|---|---|---|---|---|---|---|---|
| 1 | 19.5 | 19.5 | 45.18 | 45.18 | 187,049 | 341,298 | 2,189 | 2,107 |
| 2 | 6.3 | 4.8 | 45.19 | 45.19 | 117,227 | 117,250 | 73 | 73 |
| 3 | 3.1 | 5.4 | 45.46 | 45.46 | 128,350 | 128,366 | 57 | 57 |
| 4 | 2.1 | 4.3 | 45.46 | 45.46 | 11,208,894 | 11,213,486 | 957 | 957 |
| 5 | 6.9 | 4.8 | 45.46 | 45.46 | 7,710 | 7,710 | 713 | 713 |
| 6 | 4.5 | 4.5 | 45.40 | 45.40 | 9,972,184 | 9,976,703 | 167 | 167 |
| 7 | 2.1 | 4.2 | 45.38 | 45.38 | 9,037,971 | 9,035,143 | 57 | 57 |
| 8 | 2.9 | 5.3 | 45.35 | 45.35 | 8,780,704 | 8,786,606 | 300 | 300 |
| 9 | 5.7 | 4.4 | 45.35 | 45.35 | 70,710 | 70,648 | 480 | 479 |
| 10 | 12.2 | 12.4 | 45.45 | 45.45 | 9,018,236 | 9,017,915 | 790 | 790 |
| 11 | 14.1 | 18.8 | 45.44 | 45.44 | 7,903,991 | 7,901,541 | 646 | 646 |
| 12 | 15.8 | 18.9 | 45.42 | 45.42 | 7,976,766 | 7,975,484 | 209 | 209 |
| 13 | 18.0 | 19.5 | 45.38 | 45.37 | 7,117,727 | 7,126,151 | 634 | 635 |
| 14 | 17.0 | 19.1 | 45.39 | 45.38 | 23,170 | 23,165 | 288 | 288 |
| 15 | 17.1 | 19.0 | 45.37 | 45.37 | 6,984,705 | 6,981,764 | 735 | 735 |
| 16 | 14.2 | 19.0 | 45.37 | 45.37 | 6,977,706 | 6,976,327 | 569 | 569 |
| 17 | 15.0 | 19.2 | 45.36 | 45.36 | 5,948,686 | 5,948,265 | 184 | 184 |
| 18 | 15.0 | 18.9 | 45.36 | 45.36 | 7,814 | 7,817 | 882 | 883 |
| 19 | 13.9 | 18.2 | 45.12 | 45.13 | 6,122,474 | 6,124,810 | 1,110 | 1,111 |
| 20 | 1.2 | 4.8 | 45.12 | 45.12 | 6,094,153 | 6,094,248 | 157 | 157 |
| 21 | 3.4 | 4.6 | 45.11 | 45.11 | 5,016,548 | 5,018,337 | 981 | 982 |
| 22 | 2.1 | 4.1 | 45.11 | 45.11 | 7,841 | 7,834 | 562 | 561 |
| 23 | 4.7 | 4.3 | 45.10 | 45.10 | 5,073,170 | 5,076,930 | 465 | 465 |
| 24 | 5.7 | 4.5 | 45.09 | 45.09 | 4,875,721 | 4,872,942 | 7,947 | 7,942 |
| 25 | 5.6 | 4.5 | 45.09 | 45.09 | 5,954,574 | 5,955,942 | 448 | 448 |
| 26 | 2.6 | 4.2 | 45.08 | 45.08 | 4,048,791 | 4,047,536 | 141 | 141 |
| 27 | 2.5 | 5.0 | 45.08 | 45.08 | 332,890 | 332,793 | 2,627 | 2,542 |
| 28 | 2.0 | 4.6 | 45.08 | 45.08 | 4,076,189 | 4,079,881 | 592 | 677 |
| 29 | 10.5 | 9.5 | 45.07 | 45.07 | 4,018,378 | 4,018,280 | 134 | 134 |
| 30 | 6.9 | 7.2 | 45.07 | 45.07 | 4,089,207 | 4,087,788 | 537 | 464 |

## Explanation of the Fails

**CPU against `% Processor Utility`: Fail.** The sampler follows `% Processor Time` closely (mean difference 0.36 pp, 30 of 30 seconds within tolerance). `% Processor Utility` reads higher: by about 1.5 pp on average over the run (mean reference 9.9% against mean sampler 8.4%), and by up to 4.8 pp under the burn. Under the two-core burn the sampler rose from about 3 to about 15% (the 2 of 16 logical processors), while Utility rose from about 4.5 to about 19%. This points to how the Utility counter is defined (it is scaled by processor performance), not to a timing error. The cause is likely, not measured in detail. SC-007 does not say which counter is the reference; the owner has to decide. The sampler was not changed.

**Video memory on both GPUs: Pass with resident bytes.** The first run (00:29) summed the committed bytes of the local segments, and `\GPU Adapter Memory(*)\Dedicated Usage` was higher by a fixed amount (31.39 pp on the AMD GPU, about 635 MiB; 9.35 pp on the RTX 4080 SUPER, about 1.5 GiB). The sampler now sums the resident bytes of the local segments (D3DKMT segment query, `gpu.rs`), which is the figure Dedicated Usage follows. The two VRAM rows come from a run at 00:38 on 2026-12-06 with that definition; both differ by 0.01 pp or less in every second. No run file records the 00:38 run, so these two rows are not yet backed by a record. The other rows of the table are from the 00:29 run, which the 00:38 run did not repeat in full. A new run with `tools\windows\accuracy-check.ps1` and a run record is needed to back the whole table.

**Disk**: both rates pass, but one second of each is outside 5% (29 of 30). The disk copy was absorbed by the write cache, so most of the disk traffic is background writes. Both sides read the same physical disk counters.

**Network**: passes on idle traffic only (mostly under 1 KB/s). The Wi-Fi interface is disconnected and contributes no traffic.

## Manual checks to do in Task Manager

- **Process memory**: Task Manager's Memory column (details view) and the sampler's `WorkingSetPrivateSize` choice may use different definitions. Compare one process (Vitalis itself) to confirm which one matches.
- **Cached memory**: Task Manager "Cached" (standby and modified pages) and the sampler's `cached_bytes` (system cache) are different definitions. Check that the label in Vitalis says which one it shows.
- **GPU dedicated memory**: compare Task Manager "Dedicated GPU memory" with the Vitalis VRAM for each GPU. The two rows pass in the table (run at 00:38, no run file), so a visual check and a recorded run are still needed.
- **CPU under load**: expect Task Manager to read a few points above Vitalis under load. Decide with the owner which value SC-007 uses.
- **Network units**: Task Manager shows bits per second. Compare with Vitalis bytes per second times 8.

## Open decisions for the owner

1. Which CPU counter is the SC-007 reference: `% Processor Utility` (what Task Manager shows; the table row fails) or `% Processor Time` (the row passes)?
2. Whether the VRAM reading should follow `Dedicated Usage` (the resident-bytes definition now used by the sampler, rows pass in the 00:38 run) or keep the committed-bytes definition with a label that says so.

Re-run after any change with `tools\windows\accuracy-check.ps1`; the run takes about 45 seconds.
