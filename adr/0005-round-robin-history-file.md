# ADR 0005: Persistent history in a fixed-size tiered round-robin file

- Status: Accepted
- Date: 2026-12-05
- Feature: [Vitalis system monitor](../specs/archived/vitalis-system-monitor/spec.md)

## Context

The owner wants history to persist across restarts and to be fast and light (Q4). An embedded database is allowed, preferably Rust-native and extremely light, and the choice was left to design. The requirements are:

- up to 7 days of history per enabled metric, surviving app and system restarts (FR-022);
- full resolution for recent data and coarser aggregates for older data, so storage and memory stay bounded regardless of uptime, with data older than 7 days removed automatically (FR-022a);
- batched writes, so the disk is not woken on every sample (FR-022b);
- an unreadable store kept aside without blocking startup (FR-022c);
- hidden indicators not stored unless "keep history while hidden" is on (FR-022d, F5);
- memory and storage after 7 days within 2 MiB of their values after 1 day (SC-003).

Source: [architecture.md](../specs/archived/vitalis-system-monitor/architecture.md), Technical Decision 5; [contracts.md](../specs/archived/vitalis-system-monitor/contracts.md), history.vtr.

## Decision

`crates/vitalis-core/src/history/` stores, for each series, three tiers of buckets. Each bucket holds `avg` and `max` as `f32` plus a `u32` slot stamp.

| Tier | Step | Slots | Span |
|---|---|---|---|
| 1 | 10 s | 360 | 1 h |
| 2 | 1 min | 1440 | 24 h |
| 3 | 10 min | 1008 | 7 days |

- The file `history.vtr` lives in the per-user data folder (`%LOCALAPPDATA%\Vitalis\` on Windows). It has a small index of series keys and offsets, followed by fixed-size rings. Its size depends only on the number of series.
- Completed buckets are kept in memory and written in place every 5 minutes, on suspend, on lock and on exit.
- A bucket is valid only if its stamp matches its slot. A torn or stale write reads as a gap, subject to the record-validation limit in the amendment below.
- The index is replaced atomically (temp file and replace) only when a series is added.
- Queries read only the requested tier from the file, through the OS cache, and downsample to the number of bars the shell asks for.

### File layout (`history.vtr`)

Little-endian.

| Part | Layout |
|---|---|
| Header (64 B) | magic `VTRH`, `u16 version = 1`, `u16 tier_count = 3`, `u32 series_count`, `u64 created_unix_s`, tier table (per tier: `u32 step_s` of 10, 60 or 600, and `u32 slots` of 360, 1440 or 1008), padding, `u32 crc32` of the header |
| Index | per series: `u16 key_len`, UTF-8 key, `u64 offset` of its block; followed by `u32 crc32`. Rewritten atomically only when a series is added |
| Series block | per tier, `slots` records of 12 B: `u32 stamp` (bucket start in Unix seconds divided by the step, low 32 bits), `f32 avg`, `f32 max` |

Rules:

- Slot index is `(bucket_start_s / step_s) % slots`. A record is valid only if its stamp equals the expected value for that slot, so stale, torn or never-written records read as gaps.
- A NaN `avg` marks an explicit gap, such as a pause.
- A header with an unknown version or a bad CRC moves the file to `history.vtr.corrupt` and starts a new one.
- A series not seen for 7 days is dropped when the index is next rewritten.

The three rings hold 33,696 bytes of records per series (360 + 1440 + 1008 slots of 12 B each). Architecture.md rounds the per-series size to about 34 KiB.

## Alternatives Considered

The table compares the chosen design with the three alternatives named in architecture.md, on the five criteria of this decision.

| Option | Write amplification | Resident memory | Dependencies | Bounded size | Crash behavior |
|---|---|---|---|---|---|
| Fixed-size round-robin file (chosen) | Low: O(1) writes, each record rewritten in place, no deletes or compaction | A few KiB | None | By construction: depends only on the series count, about 34 KiB per series | A torn or stale record reads as a gap; a bad header or CRC moves the file to `history.vtr.corrupt`; at most the unwritten batch is lost |
| SQLite via `rusqlite` | Higher: the WAL and retention deletes add writes | Higher: the page cache adds memory | Bundled C library | Only with retention deletes | Transactional commits, managed by the engine |
| `redb` | Higher: copy-on-write B-tree pages, so each commit writes at least several 4 KiB pages | Not assessed in architecture.md | Pure Rust crate | Only with retention deletes | Copy-on-write commits, managed by the engine |
| In-memory only | None to disk | Holds all retained history in RAM for the whole run | None | Only if its buffers are capped | Everything is lost on restart or crash; fails Q4 |

## Consequences

- The format is custom, so it needs its own tests: crash and torn-write tests, clock change and DST tests, schema growth, a 7-day simulated run for SC-003, and the restart check for SC-010 (architecture, US-009).
- The format is versioned in its header. A newer or unreadable file is kept aside as `history.vtr.corrupt` and replaced (FR-022c), and the event is recorded in the local diagnostic log.
- After a crash or power loss, at most the unwritten batch is lost, and the store stays readable (spec, edge cases). A torn write shows as a gap in the panels.
- The file grows only when a series is added, by one series block of about 34 KiB. Series that stop reporting are dropped after 7 days, so past indicators do not accumulate.
- Batched writes mean the disk is not woken on every sample (FR-022b).
- Size and memory are design properties of the format. The measured values are recorded in validation only after a run, not in this record.

## Amendment 2026-12-07: history queries while a panel is open

While a panel is open, the shell sends `vt_history_query` on open, on a range change and every 10 seconds (`native/windows/Vitalis/Host/App.cpp:762-775`; the 10 s period is `native/windows/Vitalis/Panels/ModulePanelContent.h:110`). Each query reads the requested tier from `history.vtr`, as the Decision says. So the file is read periodically while a panel is open, not only on a user action. The write rules are not changed by this amendment. The original text above is kept unchanged.

## Amendment 2026-12-06: record validation limit

Records carry no per-record checksum. A record is valid when its stamp matches its slot lap, and nothing else is checked, so a single corrupted stamp byte can make a record look valid for a different lap of the same slot. A query could observe such a record in only two cases: for a time after the newest data written, a future bucket that real queries never request because no range ends after `now`; or for a bucket that the current lap of the slot has already overwritten.

The header and the index are CRC-protected. Any damage there moves the file to `history.vtr.corrupt` and starts a new one. The residual risk is accepted as bounded: one bucket of one series per corrupted record. The crash tests in `crates/vitalis-core/tests/history_crash.rs` assert this bound.

## Amendment 2026-12-09: more series, batched index rewrite, coalesced writes, reply statistics

Feature: [popup-history-storage](../specs/archived/popup-history-storage/architecture.md), with ADR 0019 (background history) and ADR 0020 (floating charts). The file format does not change. The header, the index layout, the 12-byte record, the three tiers, version 1, the stamp rule and the 5-minute flush stay as the Decision describes. The original text above is kept unchanged.

- **More series.** Every numeric row of the module panels gets a series (FR-020; `contracts.md` section 2 of the feature). The series count grows well beyond the about 20 that the panels chart today. Each series keeps its fixed 33,696 bytes. The file grows only when a series is added, one block per series, as before, and never with time.
- **One index rewrite per flush.** `write_batch` adds all new keys of a flush with one rewrite of the index and its atomic replace. Before this amendment, each new key cost one rewrite and one fsync.
- **Coalesced writes.** `write_buckets` writes contiguous records of the same tier ring as one run. A ring that wraps gives at most two runs per tier. Block offsets are looked up in a map, not by a linear scan. The number of writes per flush falls, and the cadence stays at 5 minutes.
- **Crash bound for runs.** The bound of the amendment of 2026-12-06 is per record: one corrupt bucket of one series per corrupted record. A short write of a run leaves the whole run unwritten, not one record. The crash tests in `crates/vitalis-core/tests/history_crash.rs` must be extended to runs.
- **Reply statistics.** The query reply gains the period minimum and average (ADR 0004, amendment of 2026-12-09). The file still stores avg and max per bucket only. No minimum is stored. The period minimum is the lowest bucket average of the window, computed in the core at query time.
- **Current locations.** The citations of the amendment of 2026-12-07 (history queries while a panel is open) are now at `native/windows/Vitalis/Host/App.cpp:825-838` and `native/windows/Vitalis/Panels/ModulePanelContent.h:150`.
