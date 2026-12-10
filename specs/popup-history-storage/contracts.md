# Contracts: Popup row history and the RowHoverGraph

All changes are additive to the contracts in `specs/archived/vitalis-system-monitor/contracts.md` and `api.md`, except the history reply layout (section 3), which changes in step with both shells.

## 1. Panel details JSON: `history` member

Present on every numeric row in `numbers` and on every numeric field of the card instances (`gpus[]`, `disks[]`). Absent on process rows, text rows and rows without data.

```json
{
  "key": "frequency",
  "text": "3.20 GHz",
  "history": {
    "unit": 5,
    "series": [
      { "key": "cpu.freq.p", "role": 1 },
      { "key": "cpu.freq.e", "role": 2 }
    ]
  }
}
```

- `unit`: the `VtUnit` code of the stored values (`catalog.rs:52-64`). The shell formats the axis, readout and stats with it. Percent rows use 1, even where the row text is in bytes (memory).
- `series[].key`: a history series key (section 2). One to four entries.
- `series[].role`: optional code for the legend name. 1 performance cores, 2 efficiency cores, 3 download, 4 upload. Absent: the legend uses the row label.

Card instances carry it per field, as `history_<field>`, for example `gpus[0].history_clock` and `disks[1].history_temp`.

Validation: every key in a `history` member matches section 2. A key appears in a reply only when its module is monitored (section 4), so a shell never offers a chart that cannot have data.

## 2. Series keys

Existing keys keep their meaning. New or newly published keys:

| Panel row | Key | Unit | Monitored by (indicator) | Source set | Notes |
|---|---|---|---|---|---|
| CPU frequency | `cpu.freq` or `cpu.freq.p`, `cpu.freq.e` | Hz (MHz × 1e6) | `cpu` | CPU_DETAIL | per class, Decision 6; the row is always listed, and its chart appears only when the series exist |
| CPU performance cores, efficiency cores | `cpu.class.p`, `cpu.class.e` | % | `cpu` | CPU_CORES | where the platform reports classes |
| CPU temperature | `tmp.max` (existing) | °C | `cpu` or `tmp` | THERMAL | same rule as today (`frame.rs:654`) |
| CPU power | `pwr.<label>` | W | `cpu` or `tmp` | ENERGY | same key as the Temperature panel power row |
| Memory app, cached, free | `mem.used` (the `app` row), `mem.cached`, `mem.free` | % of total | `mem` | MEMORY | the `app` row charts the `mem.used` series: `mem.app` held the same values, so it is no longer published (a file written earlier keeps its `mem.app` series). `mem.cached` starts being published on every platform |
| Memory commit | `mem.commit` (existing) | % of limit | `mem` | MEMORY | Windows |
| Memory swap | `mem.swap` | % of swap total | `mem` | MEMORY | only while swap total > 0 |
| Memory temperature | `mem.temp` | °C | `mem` or `tmp` | MEM_TEMP | elevated on Windows |
| Memory pressure | `mem.pressure` | % | `mem` | MEMORY_PRESSURE | macOS |
| Disk read, write, used | `disk.<id>.read`, `.write`, `.used` (existing) | B/s, % | `disk:<slot>` | DISK_IO, DISK_SPACE | unchanged |
| Disk temperature | `disk.<id>.temp` | °C | `disk:<slot>` | DISK_TEMP | |
| Network down, up | `net.rx`, `net.tx` (existing) | B/s | `net.down`, `net.up` | NETWORK | |
| Network total | `net.rx` + `net.tx` | B/s | `net.down` and `net.up` | NETWORK | no new key; two series, roles 3 and 4; the row has history only when both are kept |
| Network latency | `net.latency` | ms | `net.*` and latency enabled | LATENCY | starts being published |
| Wi-Fi temperature | `net.wifi_temp` | °C | `net.*` or `tmp` | WIFI_TEMP | macOS |
| GPU usage, video memory, temperature | `gpu.<n>.usage`, `.vram`, `.temp` (existing) | %, %, °C | `gpu`, `vram`, `gtp` | GPU* | |
| GPU clock, power, fan | `gpu.<n>.clock`, `.power`, `.fan` | Hz, W, rpm | any GPU indicator | GPU_DETAIL | |
| Frame rate | `gpu.fps` | fps | any GPU indicator and fps enabled | FPS | starts being published |
| Temperature zone | `tmp.zone.<label>` | °C | `tmp` | THERMAL (full read) | label sanitized |
| Fan | `fan.<label>` | rpm | `tmp` | FANS | elevated on Windows |
| Power rail, total, system | `pwr.<label>`, `pwr.total`, `pwr.system` | W | `tmp` (and `cpu` for the CPU rail) | ENERGY | |

Excluded, no key: processes of every module, per-core rings, up time, disk health, link name and speed, memory type and size, network "Today" totals.

Label sanitizing (`history_rows::series_label`): replace `,`, control characters and leading or trailing spaces with `_`; cut at 48 bytes on a character boundary; a label already used in the same reading gets `#2`, `#3` in reading order.

## 3. History reply layout (`vt_history_query`)

```
u32 bars, u32 series, i64 start_wall_ms, u32 step_ms, u32 flags      (24 bytes)
series × bars × (f32 avg, f32 max)
series × f32 period_peak
series × f32 period_min      (new, present when flags & 1)
series × f32 period_avg      (new, present when flags & 1)
```

- `flags` replaces the reserved field (always 0 before). Bit 0 = stats present. The core always sets it. The shells reject a reply without it (exact-size check).
- `period_min`: the lowest finite source-bucket average in the window; NaN if none.
- `period_avg`: the mean of the finite source-bucket averages in the window; NaN if none.
- Size: `24 + series × (bars × 8 + 12)`.

## 4. History gate (`KeptHistory`)

A key is recorded when the indicator in the "Monitored by" column of section 2 is visible or has `keep_history_hidden`. "Any GPU indicator" means `gpu`, `vram` or `gtp`. Keys with two indicators are kept when either one is. Unknown keys are not kept (as today).

## 5. Settings member

```json
{ "history_interval_s": 10 }
```

- Whole seconds, 1 to 60. Default 10 on both platforms.
- Missing: 10. Out of range or fractional in an update: `out_of_range` / `invalid_value` errors as `update_interval_s` (`settings.rs:432-434`, `591-601`). On load: clamped to 1 to 60.
- Reset with `null` (RFC 7386 patch, `settings.rs:527-529`).

## 6. Planner and sampler

```
Plan { read: SourceSet, keep: SourceSet }
Sampler::sample(read: SourceSet, keep: SourceSet, now_mono_ms: u64) -> Sample
```

- The history sources never include `PROCESSES`, `NET_PROCESSES`, `DISK_HEALTH`, `NET_LINK`, `UPTIME`, `CPU_MODEL` or `MEMORY_INFO`. Those reach `read` only through the open panel, as today, and never reach `keep`.
- A sampler releases a source's handles only when the source is in neither set.
- History sources per monitored module: cpu → CPU_DETAIL, CPU_CORES, THERMAL, ENERGY; mem → MEMORY, MEM_TEMP, MEMORY_PRESSURE; disk → DISK_IO, DISK_TEMP; net → NETWORK, WIFI_TEMP; gpu → GPU, GPU_VRAM, GPU_TEMP, GPU_DETAIL; tmp → THERMAL, FANS, ENERGY, WIFI_TEMP, MEM_TEMP. Sources an indicator already reads every tick stay in `read` every tick (FR-022c).

## State Transitions

Background source of a monitored module, panel closed:

```
Released --module monitored--> Kept --interval due--> Read (this tick) --next tick--> Kept
Kept --module unmonitored or app paused--> Released
Kept --panel opens--> Read every tick --panel closes--> Kept
```

Floating chart (per panel, one at a time):

```
Closed --pointer enters row with history / row focused--> Open(row)
Open(row) --pointer enters another row--> Open(other row)
Open(row) --pointer leaves row and chart--> Closing(deadline = now + 200 ms)
Closing --pointer enters row or chart--> Open(row)
Closing --deadline--> Closed
Open or Closing --Esc / panel closes / row loses focus and pointer outside--> Closed
```
