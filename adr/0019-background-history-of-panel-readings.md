# ADR-0019: Background history of panel readings

**Status:** Proposed
**Date:** 2026-12-09
**Feature:** popup-history-storage
**Spec:** [Feature spec](../specs/archived/popup-history-storage/spec.md) · [Architecture](../specs/archived/popup-history-storage/architecture.md) · [Contracts](../specs/archived/popup-history-storage/contracts.md)
**Related:**
- [ADR 0002](0002-rust-samplers-crate.md): the planner and the sampler trait. Amended on 2026-12-09 for the keep set and the history gate.
- [ADR 0004](0004-abi-binary-hot-path.md): the reply layout of `vt_history_query`. Amended on 2026-12-09.
- [ADR 0005](0005-round-robin-history-file.md): the history file. Amended on 2026-12-09 for the series count, the batched index rewrite, the coalesced writes and the reply statistics.
- [ADR 0010](0010-optional-elevated-mode.md): the elevated mode that gates the elevated-only readings.
- [ADR 0011](0011-vitalis-system-monitor.md): lightness first.
- [ADR 0018](0018-windows-hardware-sensors.md): the Tier B sources, stored only while the elevated mode is on.
- [ADR 0020](0020-floating-row-history-charts.md): the floating chart that reads these series.

## Context

The planner asks the samplers for the sources of visible indicators, of hidden indicators that keep their history, and of the open panel. A source that only an open panel needs is released on the first tick on which the panel is closed. The history store therefore keeps no record of the readings that exist only in a panel: fan speeds, power, the per-zone temperatures, the GPU clock and power, the disk temperature, swap and latency, among others. Each panel charts only a few core series today (`crates/vitalis-core/src/catalog.rs`).

The spec asks for a history of every value row of the module panels (FR-010, FR-020). The history is recorded while the panel is closed, but only for monitored modules (FR-022). A module that is neither visible nor kept must cause no sampling, no timer and no history write (AGENTS.md, "Disabled means free"). The owner ruled out reading the panel-only sources on every tick while the panel is closed (spec D3). Reading them only while the panel is open would lose the history the owner wants (US-003).

Some readings give a value only from two samples: PDH formatted counters, IOReport deltas and the energy baseline. Opening and closing them at each background read returns nothing and costs an open each time. They are therefore kept open between background reads.

Background reads of readings outside an open panel change the sampling policy. That is why this decision has its own ADR (spec, Notes).

## Decision

The decisions below are architecture Decisions 2 to 8 of the feature. The full key list is in `contracts.md` section 2.

1. **Read set and keep set** (architecture Decision 2).
   - `Planner::plan` returns `Plan { read, keep }` (contracts section 6).
   - For each monitored module (an indicator is visible, or hidden with `keep_history_hidden`), the planner adds that module's history sources to `keep` while the panel is closed. When the background interval is due, it adds them to `read` too.
   - The open panel's sources stay in `read` on every tick, as today. Sources that an indicator already reads on every tick keep that cadence (FR-022c).
   - Process sources (`PROCESSES`, `NET_PROCESSES`) and text-only sources (`DISK_HEALTH`, `NET_LINK`, `UPTIME`, `CPU_MODEL`, `MEMORY_INFO`) are never in `keep` and never in a background read (FR-021).
   - `Sampler::sample(read, keep)`. A sampler releases a source's handles only when the source is in neither set.
   - The due check runs in the planner on the existing tick, with no new thread and no new timer. It follows the disk-space limiter: a timestamp and a latch, and due again after a backward step of the clock.

2. **Background interval** (architecture Decision 4).
   - The setting `history_interval_s` takes whole seconds from 1 to 60. The default is 10 on both platforms. It is validated the way `update_interval_s` is. A settings file without the member reads as 10.
   - Both Settings apps offer 1, 2, 5, 10, 30 and 60 s.
   - The effective read spacing is never shorter than the shell's tick.
   - A change takes effect without a restart (spec SC-009).

3. **Hold of the last background value** (architecture Decision 3).
   - A series fed only by background reads records a real sample on the read tick.
   - On later ticks the engine records the held value once per 10 s window, until the next read or until the hold expires. The hold lasts the interval plus 10 s. After that the bucket stays absent and reads as a gap (FR-017).
   - With an interval above 10 s, a 10 s bucket shows the last reading, not a measured value. The user guide says so.

4. **Series families and labels** (architecture Decision 5).
   - New keys are built in `catalog.rs`. Values are stored in the base unit of `catalog::Unit`: percent, bytes per second, degrees Celsius, the clock in hertz (MHz × 1e6, as `contracts.md` section 2 states), watts, rpm, frames per second and milliseconds.
   - Memory rows store percent of their total, as `mem.used`, `mem.cached` and `mem.commit` already do.
   - Instance rows (zones, fans, power rails) take their key from the sensor label. The label is sanitized: `,`, control characters and leading or trailing spaces become `_`. The result is cut at 48 bytes on a character boundary. A label that is already used in the same reading gets `#2`, `#3` and so on, in reading order.
   - The query splits keys on commas, so a label with a comma would be unqueryable. The rank of a sensor (`zone_<n>`) is not used, because the rank changes with the readings.
   - A renamed sensor starts a new series. The old series ages out after seven days (ADR 0005).

5. **Clock per core class** (architecture Decision 6).
   - `CpuReading` gains `class_frequency_mhz`, the average clock per efficiency class, next to `frequency_mhz`.
   - Windows: the PDH counter changes from `_Total` to the `\Processor Information(*)\% Processor Performance` wildcard. For each logical processor, the percentage is multiplied by that processor's `MaxMhz` (`CallNtPowerInformation`). The results are averaged per efficiency class, using the classes cached from `GetSystemCpuSetInformation`.
   - macOS: the IOReport "CPU Core Performance States" channels are grouped by core and mapped to a perf level through the `hw.perflevel*` topology. A residency-weighted average is computed per level. When the channels cannot be mapped, the single average is used.
   - The core stores `cpu.freq.p` and `cpu.freq.e` when two classes are reported, and `cpu.freq` when one is. The "Frequency" row shows the performance-class clock, or the single clock.

6. **Minimum and average in the history reply** (architecture Decision 7).
   - After the `period_peak` array, the reply gains `period_min` and `period_avg` for each series, as f32 values. They are NaN when the window has no data. Both are computed in the core over the source buckets of the chosen tier, not over the downsampled bars.
   - The minimum is the lowest bucket average. The average is the mean of the finite bucket averages.
   - The reserved `u32` of the reply header becomes `flags`. Bit 0 means "stats present". The core always sets it, and both shells require it (ADR 0004, amendment of 2026-12-09).
   - "Minimum" means the lowest 10 s, 1 min or 10 min average, not the lowest raw sample. The user guide says so.

7. **Cheaper history writes** (architecture Decision 8).
   - `write_batch` adds all new keys of a flush with one rewrite of the index. Before, each new key cost one rewrite and one fsync.
   - `write_buckets` coalesces contiguous records of the same tier ring into one write. A ring that wraps gives at most two runs per tier. Block offsets are looked up in a map, not by a linear scan.
   - The file format, the version and the 5-minute flush do not change (ADR 0005, amendment of 2026-12-09).

## Alternatives Considered

- **Read every panel-only source on every normal tick, while the panel is closed.** Rejected by the owner (spec D3). It costs CPU for readings nobody is looking at.
- **Open and close the sources at each background read.** Rejected. The two-sample readings return nothing on a single read, and each open costs more than the read itself.
- **A worker thread for the background reads.** Rejected. The core starts no thread of its own (AGENTS.md).
- **Fill the holds at query time.** Rejected. Every query and both shells would need the interval.
- **Limit the interval to 10 s.** Rejected. The setting would then allow only faster reads, which cost more.
- **A series per core.** Rejected. It means many series and goes beyond spec D5, which asks for one series per core class.
- **The maximum class clock only.** Rejected. It loses the efficiency cores.
- **A hash of the sensor label as the key.** Rejected. It cannot be read when the file is inspected.
- **Byte units for the memory rows.** Rejected. It would give the existing `mem.*` keys a new meaning.
- **Minimum and average computed in each shell from the bars.** Rejected. The result is inexact after downsampling and would be duplicated in two languages.
- **A per-bucket minimum field in the file.** Rejected. It changes the record size and the file version for every series.
- **A buffered writer over the whole file.** Rejected. It rewrites bytes that did not change.

## Consequences

- Handles stay open while a monitored module exists: the PDH query, the IOReport subscriptions, the SMC connection, NVML and, in elevated mode, PawnIO. The cost is memory, not CPU between reads. The CPU budget of spec SC-003 (decision D6) covers the effect. It is measured on each platform and recorded in the validation records after a run.
- Readings that need the elevated mode on Windows (ADR 0018) are stored only while that mode is active (FR-024). Otherwise their rows show the unavailable state and their charts show gaps.
- If the background reads exceed the CPU budget, the interval and the keep set allow tuning. The GPU detail node walk is the first candidate to read on every other interval (architecture R4).
- Storage: each new series adds one fixed block of 33,696 bytes (ADR 0005). The file grows with the series count and never with time. At 150 series, the file is about 5 MB. That figure is the fixed size times the count, not a measurement.
- The first flush after the upgrade adds the new keys in one index rewrite (Decision 7).
- The per-class clock depends on two checks that have not run yet: the IOReport channel-to-level mapping on each Apple chip (architecture R2), and the Windows wildcard counter on a hybrid processor (architecture R3). Without a hybrid machine, the hybrid check is recorded as not run (done as reported by the owner on 2026-12-11, except SC-010 on a hybrid processor, which is Not run when no such processor is available).
- Claims. Intended: the decisions above. Implemented: the core, the macOS shell and the Windows shell. The unit tests with fake samplers prove the logic, not the hardware behavior. Verified: only as `specs/archived/popup-history-storage/validation/macos-2026-12-09.md` and `specs/archived/popup-history-storage/validation/windows-2026-12-10.md` show (automated checks Pass on macOS; on Windows, Pass except the native tests, which are Partial). The hands-on checks of both platforms are done, as reported by the owner on 2026-12-11. The records in `specs/archived/popup-history-storage/validation/` still list their rows as recorded, some of them Partial or Not run, and no measured value is recorded for the rest. The measured results of SC-003, SC-004 and SC-005 go into the validation records of each platform after a run. This record holds no measured value.

## Amendment

**Date:** 2026-12-10.

The Windows shell is implemented in this branch, so the Windows part that the Claims line of Consequences lists as pending is done. That line describes the state on 2026-12-09 and stays as written. Updated on 2026-12-11, see the Claims line above. The decisions above are not changed. The automated checks of the Windows shell ran on the development machine on 2026-12-10. The shell built clean at warning level 4. `tests.exe` ran with 19 known failures that also fail on the tree before this work (tray golden pixel differences of the tray font on that machine). The offscreen panel renders were compared. `render-panels.ps1` and `run-panel-check.ps1` were not run. Its hands-on checks have not run, and no Windows validation record is written yet.
