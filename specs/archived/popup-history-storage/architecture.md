# Architecture: Popup row history and the RowHoverGraph

**Feature**: Popup row history and the RowHoverGraph **Date**: 2026-12-09 **Branch**: `popup-history-storage` **Specs**: [spec.md](spec.md), [contracts.md](contracts.md)

## Summary

Every numeric row of the six module panels gets a history series in the existing `history.vtr` store. The core keeps the readings that are panel-only today alive while the panel is closed and reads them once per background history interval (a new setting, 10 s by default). It tells the shells, row by row, which series hold that row's history. Each shell adds a floating, non-activating chart window that opens on row hover or focus and reads the series through the existing `vt_history_query`. The query reply gains the period minimum and average. The CPU clock moves from the CPU panel subtitle into a "Frequency" row, stored per core class. The design package gains `RowHoverGraph` in English.

## Technical Context

**Language/Stack**: Rust 2021 core (`crates/vitalis-core`, `crates/vitalis-sensors`) behind a C ABI; Win32 and Direct2D resident shell plus WinUI 3 settings app (`native/windows`); Swift, SwiftUI and AppKit (`native/macos`).
**Key Dependencies**: none new. Platform facilities already in use: PDH, `CallNtPowerInformation`, `GetSystemCpuSetInformation` (Windows); IOReport, `hw.perflevel*` sysctl, SMC, HID (macOS).
**Storage**: `history.vtr`, the tiered round-robin file of ADR 0005 (10 s × 360, 1 min × 1440, 10 min × 1008; 33,696 bytes per series; flush every 5 min, on pause and on exit). `settings.json` for the new interval.
**Testing**: `cargo test` with the fake sampler (`crates/vitalis-sensors/src/fake.rs`, `crates/vitalis-core/tests/common`); `tests.exe` with the custom harness (`native/windows/Tests`); XCTest target `VitalisTests` (`native/macos/Tests`); `tools/tests/test-strings-parity.sh`; hands-on checklists and validation records per platform.
**Platform**: Windows 10/11 x64 and macOS 14+ on Apple Silicon.

## Technical Decisions

### Decision 1: The core maps rows to series

**What**: Each numeric row in the panel details JSON carries a `history` member that names its series keys, the unit of the stored values and, when there is more than one series, a role code per series. A row without `history` has no floating chart. Process rows never carry it.
**Why**: The core already owns the row list, the readings and the series keys. One table in the core, tested once, keeps both shells in step and keeps display text out of the core (codes only).
**Alternatives Considered**: Each shell maps its row keys to series (two tables that drift; the Windows report already had to infer the mapping). A new ABI call that returns the map (more ABI for data the panel reply already carries).
**Trade-offs**: The panel JSON grows by a few dozen bytes per row. The payload budget tests in `tests/panel_details.rs` must be checked.

### Decision 2: Background sampling with a read set and a keep set

**What**: `Planner::plan` returns two sets: `read` (sources sampled this tick) and `keep` (sources whose handles stay open although not read this tick). For each monitored module (indicator visible or `keep_history_hidden`) the planner adds that module's history sources (table in [contracts.md](contracts.md)) to `keep` while the panel is closed, and to `read` when the background history interval is due. The open panel's sources stay in `read` on every tick, as today. The due logic follows the disk-space limiter (`planner.rs:12`, `91-99`): a timestamp, a latch, and "due" on a backward clock step. The `Sampler::sample` contract gains the keep set. A source is released only when it is in neither set.
**Why**: The readings that matter need two samples to give a value (PDH formatted counters, IOReport deltas, the energy baseline; `windows/cpu.rs:281-283`, `macos/ioreport.rs:742-758`, `windows/mod.rs:385-389`). Opening and closing them every 10 s would return nothing and cost the open each time. Kept open, a read every 10 s returns the average over the interval, which is also the better value for a 10 s bucket. Process sources (`PROCESSES`, `NET_PROCESSES`) are never in either history set (FR-021). Neither are text-only sources (`DISK_HEALTH`, `NET_LINK`, `UPTIME`, `CPU_MODEL`, `MEMORY_INFO`).
**Alternatives Considered**: Read at the normal tick all the time (rejected by the owner, D3). Acquire and release every interval (no data from the delta sources). A worker thread for background reads (adds a thread; the core starts none, AGENTS.md).
**Trade-offs**: Handles stay open while a monitored module exists: a PDH query, IOReport subscriptions, the SMC connection, NVML and, in elevated mode, PawnIO. That costs memory, not CPU between reads. The SC-003 measurement covers it.

### Decision 3: Hold the last background value across a slow interval

**What**: A series fed only by background reads records a real sample on the read tick. On later ticks the engine records the held value once per 10 s window, until the next read or until the hold expires (the interval plus 10 s). After that the bucket stays absent and reads as a gap.
**Why**: FR-022b allows an interval above 10 s, and the 10 s tier would otherwise show gaps between reads on schedule. Network and disk rates already carry their last value forward (`frame.rs:734-742`, `814-820`). One record per 10 s window costs one aggregator update, not a sensor read.
**Alternatives Considered**: Fill at query time (every query and both shells would need the interval). Limit the interval to 10 s (the setting would only allow faster, costlier reads).
**Trade-offs**: With an interval of 30 s or 60 s a 10 s bucket shows the last reading, not a measured value. That is acceptable for a trend chart and is stated in the user guide.

### Decision 4: Interval setting `history_interval_s`

**What**: A new settings member, whole seconds from 1 to 60, default 10 on both platforms, validated like `update_interval_s` (`settings.rs:417`, `432-434`, `591-601`). Missing on old files, it reads as 10 (`#[serde(default)]`). Both Settings apps offer the choices 1, 2, 5, 10, 30 and 60 s. The effective read spacing can never be shorter than the shell's tick.
**Why**: Decision D3 of the spec. The choice list mirrors the existing interval controls (Windows ComboBox, `GeneralPageModel.h:18-20`; macOS stepper choices, `SettingsRules.swift:124-131`).
**Alternatives Considered**: A free number box (more validation, no benefit).
**Trade-offs**: None worth noting.

### Decision 5: Series keys and units

**What**: New keys are built in `catalog.rs`. Values are stored in the base unit of `catalog::Unit`: percent, bytes per second, degrees Celsius, hertz (scaled by the shell), watts, rpm, fps and ms. Memory rows store percent of their total, as `mem.used`, `mem.cached` and `mem.commit` already do. Instance-based rows (zones, fans, power rails) take their key from the sensor label, sanitized: `,`, control characters and edge spaces become `_`, the result is cut at 48 bytes, and a duplicate label gets `#2`, `#3` in reading order. The full key list is in [contracts.md](contracts.md).
**Why**: Zones, fans and power rows are numbered by rank today (`zone_<n>`, `panel.rs:1283-1303`). The rank changes with the readings, so it cannot name a series. The query splits keys on commas (`engine.rs:723-727`), so a label with a comma would be unqueryable.
**Alternatives Considered**: Hash the label (unreadable when debugging the file). Byte rows in bytes (a new meaning for the existing `mem.*` keys).
**Trade-offs**: A renamed sensor starts a new series, and the old one ages out after seven days (ADR 0005).

### Decision 6: Clock per core class

**What**: `CpuReading` gains `class_frequency_mhz: Vec<(u8, f32)>`, the average clock per efficiency class, next to the existing `frequency_mhz`. Windows switches the PDH counter from `_Total` to the `\Processor Information(*)\% Processor Performance` wildcard and computes, per logical processor, percent × that processor's `MaxMhz` (`CallNtPowerInformation`). It averages per efficiency class from the cached `GetSystemCpuSetInformation` classes (`windows/cpu.rs:177-247`, `369-371`). macOS groups the IOReport "CPU Core Performance States" channels by core, maps each channel to a perf level through the `hw.perflevel*` topology (`macos/cpu.rs:223-262`), and computes a residency-weighted average per level. When the channels cannot be mapped, it falls back to the single average. The core stores `cpu.freq.p` and `cpu.freq.e` when two classes are reported, and `cpu.freq` when one is. The "Frequency" row shows the performance-class clock, or the single clock.
**Why**: Decision D5 of the spec. Both platforms already know each core's class. The panel already labels the two classes "performance" and "efficiency" (`panel.rs:352-362`).
**Alternatives Considered**: Per-core series (many series, beyond D5). Max class clock only (loses the efficiency cores).
**Trade-offs**: The wildcard PDH query collects one instance per logical processor instead of one. The IOReport channel-to-core mapping must be confirmed on hardware (Risk R2).

### Decision 7: Period minimum and average in the query reply

**What**: After the `period_peak` array, the reply gains `period_min[series]` and `period_avg[series]` (f32, NaN when the window has no data). Both are computed in the core over the source buckets of the chosen tier, not over the downsampled bars. The minimum is the lowest bucket average. The average is the mean of the finite bucket averages. The header's reserved u32 becomes `flags`, with bit 0 meaning "stats present". The core always sets it, and both shell decoders require it.
**Why**: FR-012 needs both. The file stores avg and max per bucket, not min (`tiers.rs:29-39`), so the lowest bucket average is the best exact figure the data holds. Adding a per-bucket minimum would change the record size and the file version for every series.
**Alternatives Considered**: Shells compute from the bars (inexact after downsampling and duplicated in two languages). A new per-bucket min field (file format change, +33 % size).
**Trade-offs**: "Minimum" is the lowest 10 s, 1 min or 10 min average, not the lowest raw sample. The user guide says so.

### Decision 8: Cheaper history writes for many series

**What**: (a) `write_batch` adds all new keys of a flush with one index rewrite instead of one rewrite and fsync per key (`store.rs:143-145`, `file.rs:477-508`). (b) `write_buckets` coalesces contiguous records of the same tier ring into one write (at most two runs per tier when the ring wraps) and looks block offsets up in a map instead of a linear scan (`file.rs:159-182`, `265-270`). The file format, the version and the 5-minute cadence do not change.
**Why**: The series count grows from about 20 to about 60 to 150 (more on a Mac with dozens of zones). Without (a), the first flush after the upgrade rewrites a multi-megabyte file once per new key. Without (b), each flush issues about 36 writes of 12 bytes per series.
**Alternatives Considered**: A buffered writer over the whole file (rewrites untouched bytes).
**Trade-offs**: A short write of a run leaves the whole run unwritten instead of one record. The existing crash tests define the bound: one corrupt bucket per record, ADR 0005 amendment of 2026-12-06. They must be extended to runs.

### Decision 9: Floating chart windows

**What**: Windows: `RowGraphWindow`, a `WS_POPUP` window with `WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST`, owned by the panel window, shown with `SW_SHOWNOACTIVATE`, answering `WM_MOUSEACTIVATE` with `MA_NOACTIVATE`, and drawing with Direct2D like the panel. It has its own 200 ms close timer. macOS: `RowGraphPanel`, an `NSPanel` with `.nonactivatingPanel` and `.borderless`, `becomesKeyOnlyIfNeeded`, a level above the popover window, attached as a child window of the popover's window, and hosting a SwiftUI card. Both shells share the logic as pure, tested code: the hover state machine (row and chart form one hover region; close 200 ms after leaving both; one chart at a time), placement (left of the panel, centred on the row, on screen, right when the left has no room) and the chart's own range state, which starts at the panel's range and never writes back (FR-013).
**Why**: The Windows panel closes on deactivation (`PanelWindow.cpp:923-933`) and the macOS popover is transient (`PopoverController.swift:343`). An activating chart window would close the panel. The panel rules forbid a timer on the panel (`PanelController.h:12`), so the timer belongs to the chart window.
**Alternatives Considered**: Draw the chart inside the panel (the package says the panel does not change). A tooltip window class (cannot host the range buttons).
**Trade-offs**: On macOS, a click in a child window of a transient popover may count as "outside". Risk R1 and phase spike M0 cover it.

### Decision 10: History card drawing is extracted and shared

**What**: Windows extracts the inline History card of `ModulePanelContent::Draw` (`ModulePanelContent.cpp:147-165`) into `Panels/HistoryCardView.{h,cpp}`, parameterized by rectangle, series, range state and texts, and used by both the panel and the chart window. macOS generalizes `HistoryCard` over a `HistorySource` protocol (series list, range state, query) with size parameters. `PanelModel` implements it for the panel, and `RowGraphModel` implements it for the row chart with its own `PanelRange` state.
**Why**: The package asks for the same look in a smaller size (FR-012). One drawing path avoids visual drift.
**Alternatives Considered**: Copying the card code (two copies per platform).
**Trade-offs**: The panel render tests (`PanelRenderTests`, `render-panels.ps1`) must stay pixel-identical after the extraction, which is checked before the new window is added.

### Decision 11: Keyboard and accessibility

**What**: Numeric rows with `history` become focus stops after the range buttons and the chart (Windows `RangeSelection` focus order; macOS `focusable` plus `FocusState`). A focused row opens its chart. While a row has focus, Left and Right change the chart's range and Esc closes the chart; a second Esc closes the panel. The row's accessible description adds the chart summary (range, peak, minimum, average). The chart window itself takes no focus.
**Why**: FR-010 and FR-014. A non-activating window cannot take keys, so the keys stay with the panel.
**Alternatives Considered**: Focus inside the chart window (it would activate it and close the panel).
**Trade-offs**: Windows uses the arrow keys to scroll the body (`PanelWindow.cpp:910-912`), so a focused row takes Left and Right from that.

### Decision 12: Design package update in English

**What**: Add `components/RowHoverGraph/README.md`, `preview.html` and `api/components/RowHoverGraph.md`, translated to en-US with en-US formats, plus the `manifest.json` entries, the root README paragraph on row sub-graphs, and the "Clock" to "Frequency" label change in the previews. The CPU subtitle in the ModuleDetails, HoverDetail and RowHoverGraph previews loses the clock (FR-002a). Every change listed in spec decision D1 stays as the repository has it. Tokens and assets are unchanged in the zip, so `gen-tokens` and `gen-assets --check` must still pass with no regeneration.
**Why**: Spec FR-001 to FR-003 and D1.
**Alternatives Considered**: Copying the zip (undoes ADRs 0014 to 0016 and the battery removal).
**Trade-offs**: The zip's menu bar "3 px bars" bullet and the latency "router" wording are not taken: they describe behavior that this feature does not build.

## Architecture Overview

**Before.** The planner asks for the sources of visible or kept indicators on every tick, and for the open panel's sources while it is open. The sensors release a panel-only source on the first tick that does not ask for it. The core records about 20 series per tick for kept indicators. A panel shows one History card that queries a fixed series list every 10 s. Other numbers exist only while the panel is open. The CPU clock is in the CPU subtitle.

**After.** The planner also keeps the history sources of monitored modules open while their panels are closed and reads them once per background interval. The core publishes a series for every numeric row, holds background values across 10 s windows, and records through the same store. The store adds new keys in one rewrite and writes runs instead of single records. The panel details JSON tells the shells which series each row has. Hovering or focusing such a row opens a floating chart in a non-activating window that queries those series, with the new min and average in the reply. The CPU clock is a "Frequency" row with one series per core class.

### Component Structure

**New Files/Modules:**
- `crates/vitalis-core/src/history_rows.rs`: row-to-series table and label sanitizing (pure, unit-tested).
- `crates/vitalis-core/src/background.rs`: background due state and the hold of background values (pure, unit-tested; used by the planner and the engine).
- `crates/vitalis-core/tests/row_history.rs`: integration tests for background reads, holds, gating and the absence of process series.
- `native/windows/Platform/RowGraphRules.{h,cpp}`: hover state machine, placement, range state (no `windows.h`).
- `native/windows/Vitalis/Panels/HistoryCardView.{h,cpp}`: the extracted History card drawing.
- `native/windows/Vitalis/Panels/RowGraphWindow.{h,cpp}`: the floating chart window.
- `native/windows/Tests/row_graph_rules_tests.cpp`, `history_stats_tests.cpp`.
- `native/macos/Vitalis/PopoverPanels/RowGraphRules.swift`: the same pure rules in Swift.
- `native/macos/Vitalis/PopoverPanels/RowGraphPanel.swift`, `RowGraphModel.swift`, `RowGraphCard.swift`.
- `native/macos/Tests/RowGraphTests.swift`.
- `adr/0019-background-history-of-panel-readings.md`, `adr/0020-floating-row-history-charts.md`.
- `design/vitalis-design-system/components/RowHoverGraph/{README.md,preview.html}`, `api/components/RowHoverGraph.md`.

**Modified Files:**
- `crates/vitalis-sensors/src/lib.rs`: `Sampler::sample` gains the keep set; `CpuReading` gains `class_frequency_mhz`.
- `crates/vitalis-sensors/src/windows/{mod.rs,cpu.rs}` and `macos/{mod.rs,ioreport.rs}`: release only outside read ∪ keep; clock per class.
- `crates/vitalis-sensors/src/fake.rs`: records the keep set and scripts class clocks.
- `crates/vitalis-core/src/planner.rs`: `Plan { read, keep }`, background due logic, the history source table.
- `crates/vitalis-core/src/engine.rs`: passes the plan, applies holds, adds the history interval to the tick path.
- `crates/vitalis-core/src/frame.rs`: publishes the new series and extends `KeptHistory` (module gate per key family).
- `crates/vitalis-core/src/catalog.rs`: new key builders and constants.
- `crates/vitalis-core/src/panel.rs`: `history` member on rows and card instances; CPU `frequency` row; no `frequency` subtitle.
- `crates/vitalis-core/src/settings.rs`: `history_interval_s`.
- `crates/vitalis-core/src/history/{store.rs,file.rs,query.rs}`: batched index rewrite, coalesced writes, min and average.
- `include/vitalis_core.h`, `api.md`: reply layout comment and the settings member. Struct sizes are unchanged.
- Windows: `Platform/HistoryResult.{h,cpp}`, `Platform/CoreJson.{h,cpp}`, `Platform/RangeSelection.{h,cpp}`, `Platform/CpuSubtitleText.cpp`, `Platform/GeneralPageModel.{h,cpp}`, `Vitalis/Panels/{PanelWindow,ModulePanelContent,CpuPanelContent,...}`, `Vitalis/Host/App.cpp`, `VitalisSettings/GeneralPage.xaml.{h,cpp}`, `Strings/{en-US,pt-BR}/*.resw`.
- macOS: `CoreBridge.swift`, `PopoverPanels/{HistoryCard,PanelModel,PanelComponents,PanelTexts,PanelDetailsReading,ChartMath}.swift`, `PopoverController.swift`, `Settings/{GeneralPage,SettingsModel,SettingsRules}.swift`, `{en-US,pt-BR}.lproj/{Panels,Settings}.strings`, `Vitalis.xcodeproj` (regenerated by XcodeGen).
- Docs: `adr/0005` (amendment: series count, batched rewrite, coalesced writes, stats), `adr/0004` (amendment: reply layout), `adr/0002` (amendment: history gate per module), `docs/user-guide.md`, `CHANGELOG.md`, `specs/archived/vitalis-system-monitor/contracts.md` (series list now generated by this feature; see contracts).

### Component Relationships

`Settings.history_interval_s` → `Planner` (background due) → `Sampler::sample(read, keep)` → readings → `frame.rs` publishes series → `background.rs` hold → `KeptHistory` gate → `HistoryStore::record` → flush (batched, coalesced) → `history.vtr`.
`panel.rs` + `history_rows.rs` → panel details JSON with `history` per row → shell row views (hover and focus) → `RowGraphRules` → `RowGraphWindow`/`RowGraphPanel` → `vt_history_query` (+ min and average) → `HistoryCardView`/`RowGraphCard`.

### Data Flow

**US-003 (history while closed):** At each tick the planner adds the history sources of monitored modules to `keep`. When `now − last_background ≥ history_interval_s`, it moves them to `read` too. The sampler reads them. `frame.rs` publishes, for example, `fan.<label>`, and `background.rs` stores the value with its wall second. On ticks without a read, the engine records the held value once per new 10 s window until the hold expires. `KeptHistory` lets the key through because the Temperature indicator is visible or kept. The store aggregates into the three tiers and writes completed buckets on the 5-minute flush.

**US-001 and US-002 (floating chart):** The panel refresh decodes `numbers[i].history`. The pointer enters row *i*. The shell's `RowGraphRules` starts the open with the row rectangle in screen coordinates and the panel's current range. The chart window is created without activation, placed, and calls `vt_history_query(keys, range_s, bars)`. It decodes avg and max per bar, peak, minimum and average, and draws the card. It queries again every 10 s while open and at once on a range change. Leaving the row and the chart starts the 200 ms deadline; entering either cancels it.

**US-004 (CPU clock):** The sensors return `class_frequency_mhz`. `panel.rs` emits a `frequency` numbers row (text of the performance or single clock) with `history.series = [{key: cpu.freq.p, role: performance}, {key: cpu.freq.e, role: efficiency}]`, or `[{key: cpu.freq}]`. No `frequency` subtitle entry is sent. The shells drop the clock from the header composition.

## Implementation Approach

### User Story Mapping

**US-001 Floating chart on hover or focus.** Files: `panel.rs`, `history_rows.rs`, shell row views, `RowGraphRules`, `RowGraphWindow`/`RowGraphPanel`, `HistoryCardView`/`RowGraphCard`. Depends on Decisions 1, 9 and 10. Tests: core JSON tests for `history` on every row kind and none on processes; shell rule tests for hover timing, placement and one-at-a-time; render tests of the card at the small size; hands-on checklist.

**US-002 Independent range.** Files: `RowGraphRules` range state; Windows `RangeSelection` (per-instance state that does not write the module memory); macOS `RowGraphModel` (own `PanelRange`, never `PanelRangeMemory.shared`) with `RowGraphRangeMemory` (the range last picked in a floating chart, shared by all floating charts and kept until the app restarts; spec Decision D10). Tests: a range change in the chart leaves the panel's remembered range unchanged, and the next chart opens on the range last picked.

**US-003 History while closed.** Files: `planner.rs`, `background.rs`, `engine.rs`, `frame.rs`, sensors keep-set handling, `settings.rs`. Tests: planner matrix extended with background due and keep sets for every module and gate combination; fake-sampler tests showing a read every interval and none for unmonitored modules; hold tests at intervals 10, 30 and 60 s; sensors tests that a kept source is not released.

**US-004 CPU clock row.** Files: sensors (`windows/cpu.rs`, `macos/ioreport.rs`, `macos/cpu.rs`), `panel.rs`, shell CPU header and number rows, strings. Tests: pure functions for per-class averaging on both platforms with fixtures; panel JSON test that `frequency` is a row and not a subtitle; shell subtitle tests updated.

**US-005 No process history.** Files: `planner.rs` (history sets exclude process sources), `history_rows.rs` (no process keys). Tests: a test that walks every published key and asserts none comes from process data; a planner test that no history set contains `PROCESSES` or `NET_PROCESSES`.

**US-006 No noticeable cost.** Files: `history/store.rs`, `history/file.rs`. Tests: one index rewrite for many new keys; coalesced write count (a write counter in the file layer under `cfg(test)`); crash tests extended to runs. Hardware: SC-002 to SC-005 measured and recorded in the validation records of both platforms.

**US-007 Design package.** Files: `design/vitalis-design-system/**`. Tests: `cargo test` (gen-tokens and gen-assets checks), a grep check for pt-BR text in the package.

## Integration Points

- C ABI: no new function and no struct size change. Two contract changes in cold or binary-buffer paths: the `history` member in the panel JSON and the min and average arrays in the history reply. The header comment, `api.md` and `tests/header_contract.rs` change in the same commit as the Rust code (AGENTS.md).
- Settings JSON: one new member, `history_interval_s`.
- Sensors trait: `Sampler::sample(read, keep)`; all three samplers (Windows, macOS, fake) change together.
- The history file format and version are unchanged; old files open as they are (FR-026).

## Technical Constraints

- Disabled means free: no background read, held handle, hold or history write for a module whose indicator is neither visible nor kept (AGENTS.md; FR-022).
- One thread per core handle, no new threads (AGENTS.md).
- Core returns codes only: roles and units are codes; the shells own every word.
- Strings in pt-BR and en-US, parity tests on both platforms.
- Windows elevated-only sources (FANS, MEM_TEMP, Tier B, RAPL) stay elevated-only; without elevation their rows have no series and show the unavailable state (FR-024).
- Tests first, failing before the code (AGENTS.md quality gates).
- macOS work is built and checked on this Mac. Windows shell work needs the Windows development machine; core and sensors changes for Windows compile under the CI `windows.yml` job.

## Risks & Mitigations

| Risk | Impact | Mitigation |
|---|---|---|
| R1. A click in the child `NSPanel` closes the transient `NSPopover` | Range buttons in the macOS chart unusable | Spike M0 before the macOS chart work: try child window plus non-activating panel; if it closes, handle range changes from the panel's keys and make the chart click-through, or move the popover to `.applicationDefined` with the existing outside-click handling (`PopoverController.swift:430-438`) |
| R2. IOReport channels cannot be mapped to perf levels on every Apple chip | Wrong per-class clocks | Map by channel name prefix and core count from `hw.perflevel*`; fall back to the single `cpu.freq` series when counts disagree; verify on the Mac and record in validation |
| R3. Windows wildcard PDH or hybrid classes differ on the test machine | Per-class clock unverified on Windows | Pure averaging tested with fixtures; non-hybrid machines produce one class; hybrid check recorded as Not run until a hybrid machine is available |
| R4. Background reads exceed the 0.1 point CPU budget (SC-003) | Fails the owner's limit | Measure per source on both platforms in the validation run; the interval setting and the keep set allow tuning; the GPU detail node walk (0.5 ms per node, `windows/gpu.rs:13-16`) is the first candidate to read every other interval |
| R5. Many macOS zones make the first upgrade flush heavy | Disk spike once | Decision 8a: one rewrite; file of about 150 series is about 5 MB |
| R6. Panel JSON payload budget tests fail | Test failure | `history` is omitted on rows without series and `role` on single-series rows; adjust the budget with a recorded reason if needed |
| R7. The extracted History card drifts from the panel look | Visual regression | Render tests before and after extraction must match |

## Open Questions

None. Spec decisions D1 to D6 cover scope. The decisions above cover the technical choices.

## Next Steps

1. Review this architecture.
2. Run `/codeadvisor-dev:plan`.
