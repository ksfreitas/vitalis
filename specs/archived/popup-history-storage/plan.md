# Tasks: Popup row history and the RowHoverGraph

**Branch**: `popup-history-storage` **Specs**: [spec.md](spec.md) **Architecture**: [architecture.md](architecture.md) **Contracts**: [contracts.md](contracts.md) **Status**: In Progress: core, macOS and Windows implemented; hands-on checks pending (T078 partial, T079 not run)

Conventions for every task: tests first, seen failing before the code (AGENTS.md). Code comments and docs in en-US. Every user-visible string in pt-BR and en-US. The quality gates (`cargo fmt --all -- --check`, `cargo clippy --workspace --all-targets --locked -- -D warnings`, `cargo test --workspace --all-targets --locked`) pass at every checkpoint. Phases tagged **[Mac]** run on the Mac; phases tagged **[Win]** need the Windows development machine. Phases without a tag are platform-free and run anywhere (CI covers both).

Story map: US-001 floating chart, US-002 independent range, US-003 history while closed, US-004 CPU clock row, US-005 no process history, US-006 low cost, US-007 design package in English.

## Phase 1: Setup ⏳ (~2h)

- [x] T001 [P] Write `adr/0019-background-history-of-panel-readings.md`: read and keep sets, background interval setting, hold across 10 s windows, new series families and the label rule, per-class clock, min and average in the reply, batched index rewrite and coalesced writes (architecture Decisions 2 to 8).
- [x] T002 [P] Write `adr/0020-floating-row-history-charts.md`: non-activating chart windows on both platforms, the hover state machine, row focus and keys, the shared History card drawing (architecture Decisions 9 to 11). State that the panel-open rules of `native/windows/Platform/PanelController.h:5-14` are unchanged and the 200 ms timer belongs to the chart window.
- [x] T003 Add `## Amendment` sections (2026-12-09) to `adr/0005-round-robin-history-file.md` (more series, batched rewrite, coalesced writes, reply stats), `adr/0004-abi-binary-hot-path.md` (history reply layout and `flags`) and `adr/0002-rust-samplers-crate.md` (history gate per module, contracts section 4). Do not rewrite the original decisions.

**Checkpoint**: ✋ Decisions recorded before any code.

## Phase 2: Foundational ⏳ (~7h)

⚠️ CRITICAL: blocks every phase below except Phase 8 (design package).

Sensors trait and planner

- [x] T004 Test in `crates/vitalis-sensors/src/fake.rs`: the fake records the keep set of each call and exposes it through `requests()`. Then change `Sampler::sample` in `crates/vitalis-sensors/src/lib.rs` to `sample(read, keep)` and update the fake.
- [x] T005 Update the Windows sampler `crates/vitalis-sensors/src/windows/mod.rs` to the new signature: every release branch (`:289-299`, `:366-371`, `:414-427`, `:453-467`, `:470-487`) releases only when the source is in neither set. Add a unit test per branch with a stub where the module allows it; otherwise rely on the CI build. (Windows code not compiled here)
- [x] T006 [P] Same for the macOS sampler `crates/vitalis-sensors/src/macos/mod.rs` (`:208-212`, `:300-306`, `:319-331`, `:349-361`). Run the sensors tests on the Mac.
- [x] T007 Extend `crates/vitalis-core/tests/planner_matrix.rs` with failing tests: `plan()` returns `Plan { read, keep }`; with all panels closed, each monitored module puts its history sources (contracts section 6) in `keep`; an unmonitored module adds nothing; no history set ever contains `PROCESSES`, `NET_PROCESSES`, `DISK_HEALTH`, `NET_LINK`, `UPTIME`, `CPU_MODEL` or `MEMORY_INFO`.
- [x] T008 Add failing planner tests for the background due logic: due on the first tick, after `history_interval_s`, after a backward clock step; not due in between; the open panel's sources stay in `read` every tick; sources an indicator reads every tick stay in `read` (FR-022c).
- [x] T009 Implement `crates/vitalis-core/src/background.rs` (due state: timestamp and latch, following `planner.rs:12`, `91-99`) and the `Plan` type plus the history source table in `crates/vitalis-core/src/planner.rs` until T007 and T008 pass, including the exhaustive matrix test (`planner_matrix.rs:817-863`) updated for `keep`.
- [x] T010 Wire `Plan` through `crates/vitalis-core/src/engine.rs` (`:343-349`) to `sample(read, keep)`. Fix every caller and test helper in `crates/vitalis-core/tests/common/mod.rs`.

Settings

- [x] T011 Failing tests in `crates/vitalis-core/tests/settings_migration.rs`: `history_interval_s` missing reads as 10; 0 and 61 are clamped on load; an update with 0, 61 or 2.5 is refused with the same error codes as `update_interval_s`; `null` resets to 10.
- [x] T012 Add `history_interval_s` to `Settings` in `crates/vitalis-core/src/settings.rs` (default, clamp, validate, `reject_fractions`) until T011 passes. Pass the value to the planner. Document it in `api.md` (settings section).

History store

- [x] T013 Failing test in `crates/vitalis-core/src/history/store.rs`: a flush with 40 new keys rewrites the index once (count rewrites through a `cfg(test)` counter in `file.rs`). Then make `write_batch` collect all new keys and call one batched `ensure_series` (`store.rs:133-145`, `file.rs:477-508`).
- [x] T014 Failing test in `crates/vitalis-core/src/history/file.rs`: 30 consecutive 10 s buckets of one series are written with one write call, and a ring wrap with two; block offsets come from a map. Then implement the coalescing in `write_buckets` (`file.rs:159-182`, `265-270`).
- [x] T015 Extend `crates/vitalis-core/tests/history_crash.rs`: truncation in the middle of a coalesced run loses at most that run's buckets and the file still opens; the existing bounds still hold.
- [x] T016 Failing tests in `crates/vitalis-core/src/history/query.rs`: `period_min` is the lowest finite source-bucket average, `period_avg` the mean of finite source-bucket averages, both NaN for an empty window; the header `flags` has bit 0 set; the reply size is `24 + series × (bars × 8 + 12)`. Then implement them.
- [x] T017 Update the reply layout comment in `include/vitalis_core.h` (`:162-171`), `api.md` (`:334-356`) and `crates/vitalis-core/tests/header_contract.rs` and `tests/ffi_contract.rs` (`:734-790`) for the new arrays and `flags`.

**Checkpoint**: ✋ Foundation ready. The planner keeps sources, the store handles many series cheaply, the reply carries min and average. Existing shells are broken only by the reply size (fixed in Phases 6 and 7).

## Phase 3: History while closed, no process history (US-003, US-005) ⏳ 🎯 MVP core (~8h)

**Goal**: every numeric row of a monitored module has a series that fills while the panel is closed. **Independent Test**: with the fake sampler, a closed-panel run of 10 minutes records every series of contracts section 2 for monitored modules and none for unmonitored ones or for processes.

### Tasks

- [x] T018 [US-003] Failing tests for `crates/vitalis-core/src/history_rows.rs::series_label`: comma, control characters and edge spaces become `_`; cut at 48 bytes on a char boundary; duplicates get `#2`, `#3`. Then implement.
- [x] T019 [P] [US-003] Add the key builders and constants of contracts section 2 to `crates/vitalis-core/src/catalog.rs` (`cpu.freq`, `cpu.freq.p|e`, `cpu.class.p|e`, `mem.free`, `mem.swap`, `mem.temp`, `mem.pressure`, `disk.<id>.temp`, `net.wifi_temp`, `gpu.<n>.clock|power|fan`, `tmp.zone.<label>`, `fan.<label>`, `pwr.<label>`, `pwr.total`, `pwr.system`) with their unit tests next to the existing ones (`catalog.rs:688-697`).
- [x] T020 [US-003] Failing tests in `crates/vitalis-core/src/frame.rs` (`mod tests`): `KeptHistory::keeps` follows contracts section 4 for every new family, including keys kept by either of two indicators, and returns false for unknown keys.
- [x] T021 [US-003] Implement the `KeptHistory` arms in `frame.rs` (`:429-514`) until T020 passes. Update the doc comment at `frame.rs:393-402`.
- [x] T022 [US-003] Failing tests in `crates/vitalis-core/tests/row_history.rs`: memory rows publish `mem.app`, `mem.cached`, `mem.free` on every platform; `mem.swap` only with swap; `mem.temp` and `mem.pressure` when read. Then publish them in `memory_step` (`frame.rs:690-706`) and the memory detail path.
- [x] T023 [US-003] Failing tests and publication for the CPU family: `cpu.class.p|e` from per-class busy time (`panel.rs:85-112` logic moved to a shared helper), `pwr.<label>` for the CPU power component, `tmp.max` kept by `cpu` too.
- [x] T024 [US-003] Failing tests and publication for the Temperature family: `tmp.zone.<label>` per zone (full thermal read), `fan.<label>` per fan, `pwr.<label>`, `pwr.total`, `pwr.system`. Labels through `series_label`.
- [x] T025 [US-003] Failing tests and publication for disk temperature `disk.<id>.temp`, Wi-Fi temperature `net.wifi_temp`, `net.latency` (latency enabled) and `gpu.fps` (fps enabled), and GPU `gpu.<n>.clock|power|fan` from GPU_DETAIL.
- [x] T026 [US-003] Failing tests in `crates/vitalis-core/src/background.rs`: a held value is recorded once per new 10 s window until `interval + 10 s`, then stops; intervals 10, 30 and 60 s draw no gap between reads on schedule; a real read replaces the held value; a pause clears holds. Then implement the hold.
- [x] T027 [US-003] Apply the hold in `engine.rs` record path (`:376-388`): series published on a background read tick are stored as held; on other ticks the engine records held values that `KeptHistory` keeps.
- [x] T028 [US-003] Integration test in `tests/row_history.rs`: panel closed, `cpu` and `tmp` visible, interval 10 s, 1 s ticks for 10 simulated minutes; every expected series has 60 buckets in the 10 s tier; the sampler saw the history sources in `read` once per 10 s and in `keep` on the other ticks.
- [x] T029 [US-005] Test in `tests/row_history.rs`: run every module with every panel open and closed; no recorded key derives from process data (no key starts with a process family and none equals a process name); no history set contains process sources.
- [x] T030 [US-003] Test: a module that is neither visible nor kept causes no read, no keep and no record for its history sources ("Disabled means free"), and the hold map stays empty.
- [x] T031 [US-006] Test: a store with 150 series opens, flushes and queries; the file size equals 150 × 33,696 bytes plus the index.

**Checkpoint**: ✋ Core history for all rows complete and testable without any shell.

## Phase 4: CPU clock per class (US-004) ⏳ (~6h)

**Goal**: one "Frequency" row with one series per core class. **Independent Test**: panel JSON has `frequency` in `numbers` with the series of contracts section 1, and no `frequency` subtitle.

### Tasks

- [x] T032 [US-004] Add `class_frequency_mhz: Vec<(u8, f32)>` to `CpuReading` in `crates/vitalis-sensors/src/lib.rs` and script it in `fake.rs`.
- [x] T033 [P] [US-004] Failing pure tests in `crates/vitalis-sensors/src/windows/cpu.rs`: per-processor MHz = percent / 100 × that processor's `MaxMhz`; average per efficiency class; one class → one entry. Then switch `FREQUENCY_COUNTER` (`cpu.rs:41-42`) to the `(*)` wildcard, read the per-processor `MaxMhz` array (`:250-269`), map instances to logical processors and classes (`:177-247`, `:369-371`). Build checked by CI `windows.yml`. (Windows code not compiled here)
- [x] T034 [P] [US-004] [Mac] Failing tests in `crates/vitalis-sensors/src/macos/ioreport.rs` with channel fixtures (two perf levels, one perf level, unmappable counts): residency-weighted MHz per level; fallback to the single average when channels cannot be mapped. Then implement the grouping with the topology from `macos/cpu.rs:223-262`.
- [x] T035 [US-004] Failing tests in `crates/vitalis-core/tests/panel_details.rs`: the CPU reply has no `frequency` subtitle entry (update the envelope test at `:240-288`) and has a `frequency` numbers row whose text is the performance or single clock (`format.rs:224-238`).
- [x] T036 [US-004] Implement in `crates/vitalis-core/src/panel.rs` (`:320-329`): drop the subtitle entry, add the row; publish `cpu.freq` or `cpu.freq.p|e` in `frame.rs`.
- [x] T037 [US-004] [Mac] Run the sensors on this Mac in a debug tick and record which channels map to which level. Note the result for the validation record (Risk R2). (probe: two classes; per-channel mapping not inspected)

**Checkpoint**: ✋ Clock row and its series complete in the core.

## Phase 5: Row history contract in the panel JSON (US-001) ⏳ (~4h)

**Goal**: every numeric row tells the shells its series. **Independent Test**: core JSON tests only.

### Tasks

- [x] T038 [US-001] Failing tests in `crates/vitalis-core/tests/panel_details.rs`: every numeric row of every module carries `history` with the keys, unit and roles of contracts sections 1 and 2; card instances carry `history_<field>`; process rows, `uptime`, `today_*`, link and health rows carry none; a row whose module is not monitored carries none.
- [x] T039 [US-001] Implement the row-to-series table in `crates/vitalis-core/src/history_rows.rs` and emit it from `panel.rs` builders (CPU `:299-406`, memory `:594-676`, disk `:735-950`, network `:987-1133`, GPU `:469-590`, temperature `:1323-1556`).
- [x] T040 [US-001] Run the payload budget tests (`panel_details.rs:3076`, `:3121`). If they fail, record the new budget with a one-line reason in the test.
- [x] T041 [US-001] Update `api.md` (`:322-332`) with the `history` member.

**Checkpoint**: ✋ Shared phases done: the core is complete. Phases 6 and 7 can run in parallel on two machines.

## Phase 6: macOS shell (US-001, US-002, US-004, US-003 setting) [Mac] ⏳ (~14h)

**Goal**: floating chart, Frequency row, interval setting on macOS. **Independent Test**: `scripts/build-macos.sh --test` passes; hands-on checklist M-RHG on the Mac.

### Tasks

- [ ] T042 [Mac] Spike M0 (Risk R1): a throwaway non-activating `NSPanel` attached as a child window of the popover's window. Check that hovering and clicking it keeps the transient popover open. Record the result in the phase notes and pick the mitigation of architecture R1 if it closes. Remove the spike code. (spike not run: mitigation popoverShouldClose implemented instead (R1), AppKit behaviour not measured)
- [x] T043 [Mac] Failing tests in `native/macos/Tests/CoreBridgeTests.swift`: the history decoder reads `flags`, `period_min` and `period_avg` and rejects a reply without the stats; panel details decode `history` and `history_<field>`. Then update `native/macos/Vitalis/CoreBridge.swift` (`:411-466`, `:343-406`).
- [x] T044 [Mac] Failing tests in `native/macos/Tests/RowGraphTests.swift` for `RowGraphRules.swift`: hover state machine of contracts "State Transitions"; placement left, centred, clamped, right when no room; range starts at the panel's and never writes `PanelRangeMemory`. Then implement `native/macos/Vitalis/PopoverPanels/RowGraphRules.swift`.
- [x] T045 [Mac] Generalize `HistoryCard.swift` over a `HistorySource` protocol with size parameters (`HistoryCard.swift:5-152`, `ChartCanvas.swift:23`, `HoverReadout.swift:92`, `RangeSelectorView.swift:16`). `PanelModel` conforms. `PanelRenderTests` must stay unchanged.
- [x] T046 [Mac] Add the stats line (peak, minimum, average per series, with the role name for multi-series rows) to the card, used only by the row chart. Tests in `PanelsTests.swift` for the texts.
- [x] T047 [Mac] Implement `RowGraphModel.swift` (own range, query on open, on range change and every 10 s, series and unit from `history`) with tests mirroring `PanelModelTests` (`PanelsTests.swift:1437-1601`).
- [x] T048 [Mac] Implement `RowGraphPanel.swift` (`NSPanel`, `.nonactivatingPanel`, `.borderless`, `becomesKeyOnlyIfNeeded`, child of the popover window, 200 ms close timer) and `RowGraphCard.swift`.
- [x] T049 [Mac] Make `NumbersCard` rows (`PanelComponents.swift:381-438`), `GpuNumbersCard` (`GpuPanelView.swift:36-60`) and the disk list rows (`DiskPanelView.swift:79-170`) with `history` hoverable and focusable, report their screen frame (anchor preference), and show the highlight and chart icon (FR-015). Process rows untouched.
- [x] T050 [Mac] Wire the controller in `PopoverController.swift`: one chart per popover; close on popover close, Esc and refresh of a row that lost its `history`. Left and Right on a focused row change the chart's range; Esc closes the chart, a second Esc the popover. Tests in `PopoverControllerTests.swift`.
- [x] T051 [Mac] [US-004] CPU header without the clock: `PanelTexts.swift:253-256` returns no tail from `frequency`; add the `frequency` row to `numberRows` (`:409-420`). Update `SubtitleLayoutTests` and `PanelTextsTests`.
- [x] T052 [Mac] Strings in `native/macos/Vitalis/{en-US,pt-BR}.lproj/Panels.strings`: `panel.number.frequency` (Frequency / Frequência), `panel.rowgraph.min` (Minimum / Mínimo), `panel.rowgraph.avg` (Average / Média), role names (performance cores, efficiency cores, download, upload) if not present, accessibility summary text. Run `tools/tests/test-strings-parity.sh`.
- [x] T053 [Mac] [US-003] Settings: `SettingsRules.swift` patch and choices [1, 2, 5, 10, 30, 60] for `history_interval_s`, `SettingsModel.swift` setter, `GeneralPage.swift` row after the update interval, strings `settings.general.history_interval.name|help|unit` in `Settings.strings`. Tests in `SettingsRulesTests.swift` and `SettingsModelTests.swift`.
- [x] T054 [Mac] Accessibility: row descriptions include the chart summary; `LocalizationTests` and `PanelRenderTests` pass in both themes. Regenerate `Vitalis.xcodeproj` with XcodeGen and commit the project file. (row hint is static, panel.rowgraph.a11y.hint; the chart summary lives in the chart card)
- [x] T055 [Mac] Run `scripts/build-macos.sh --test`, the strings parity test and the menu bar golden test.

**Checkpoint**: ✋ macOS complete and testable on the Mac.

## Phase 7: Windows shell (US-001, US-002, US-004, US-003 setting) [Win] ⏰ (~16h)

**Goal**: the same on Windows. **Independent Test**: `scripts/build-windows.ps1` and `tests.exe` pass; `tools/windows/validate/run-panel-check.ps1` and `render-panels.ps1` pass; hands-on checklist W-RHG.

### Tasks

- [x] T056 [Win] Failing tests in `native/windows/Tests/history_stats_tests.cpp`: `DecodeHistoryResult` (`Platform/HistoryResult.cpp:47-92`) reads `flags`, `period_min`, `period_avg` and rejects replies without stats. Then update `Platform/HistoryResult.{h,cpp}`.
- [x] T057 [Win] Failing tests in `Tests/core_json_tests.cpp` (or the existing JSON test file): `PanelText` parses `history` and `history_<field>`. Then update `Platform/CoreJson.{h,cpp}` (`:107-115`, `:429-447`).
- [x] T058 [Win] Failing tests in `Tests/row_graph_rules_tests.cpp` for `Platform/RowGraphRules.{h,cpp}` (no `windows.h`): hover state machine, 200 ms deadline driven by clock values, placement with DPI, one chart at a time, range state independent of the module map (`RangeSelection.cpp:185-198`). Then implement.
- [x] T059 [Win] Extract the History card drawing from `Vitalis/Panels/ModulePanelContent.cpp:147-165` into `Vitalis/Panels/HistoryCardView.{h,cpp}` (rectangle, series, range state, texts). `render-panels.ps1` output must be byte-identical before and after.
- [x] T060 [Win] Add the stats line to `HistoryCardView` for the row chart (peak, minimum, average per series, role names). Tests for the text composition in a Platform helper.
- [x] T061 [Win] Implement `Vitalis/Panels/RowGraphWindow.{h,cpp}`: `WS_POPUP` with `WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST`, owned by the panel window, `SW_SHOWNOACTIVATE`, `WM_MOUSEACTIVATE` → `MA_NOACTIVATE`, own `SetTimer` for the 200 ms close, Direct2D target, DPI from the panel, mouse tracking for the chart region.
- [x] T062 [Win] Row hit-testing: expose numbers-row rectangles from `ModulePanelContent` (`:455-468`, `:620-634`), GPU table fields and `disk_rows::RowAt` rows with `history`; add `IPanelContent::HoverRow()`; convert to screen in `PanelWindow` with the scroll offset (add an accessor next to `PanelWindow.h:76-77`). Treat row and chart as one hover region across `WM_MOUSELEAVE` (`PanelWindow.cpp:875-879`).
- [x] T063 [Win] Focus stops for rows with `history` after the chart in `Platform/RangeSelection.{h,cpp}` (`MoveFocus :81-108`); Left and Right on a focused row change the chart range; Esc closes the chart first. Update `range_selection_tests.cpp`.
- [x] T064 [Win] Wire `App.cpp`: create, update every tick, query on open, on range change and every 10 s, destroy on panel close (`App.cpp:788-805`, `:825-838`). The panel controller rules stay unchanged; add a test in `panel_controller_tests.cpp` that a chart close never closes the panel.
- [x] T065 [Win] [US-004] CPU header without the clock: `CpuPanelContent.cpp:141-146` stops passing `frequency`; add `{frequency, IDS_PANEL_NUMBER_FREQUENCY}` to the numbers spec (`:31-37`). Update `cpu_subtitle_tests.cpp`.
- [x] T066 [Win] Strings in `native/windows/Strings/{en-US,pt-BR}/Panels*.resw`: `panel.number.frequency`, `panel.rowgraph.min`, `panel.rowgraph.avg`, role names, accessibility summary. Run `strings_parity_tests`.
- [x] T067 [Win] [US-003] Settings app: a ComboBox with [1, 2, 5, 10, 30, 60] for `history_interval_s` in `VitalisSettings/GeneralPage.xaml.{h,cpp}` after the update interval, rules in `Platform/GeneralPageModel.{h,cpp}`, strings in `Settings.General.resw`. Tests in `general_page_model_tests.cpp`.
- [x] T068 [Win] UIA: rows with `history` are focusable and expose a static hint as UIA help text (the chart summary lives in the chart, as on macOS); `walk-uia.ps1` prints the help text of each element (`run-panel-check.ps1` only calls it and needed no change).
- [x] T069 [Win] Run `scripts/build-windows.ps1`, `tests.exe`, `render-panels.ps1` and `run-panel-check.ps1`. MSVC level 4, warnings as errors in `Platform`. (Run on 2026-12-10 and 2026-12-11 with the resident Vitalis stopped: build clean, `tests.exe` 1431 tests with the 19 known golden failures, `render-panels.ps1` 60 of 60 files, `run-panel-check.ps1 -Module cpu`, `render-settings-pages.ps1 -Pages general`.)

**Checkpoint**: ✋ Windows complete and testable on the Windows machine.

## Phase 8: Design package in English (US-007) ⏳ (~3h)

**Goal**: `RowHoverGraph` in the repository package, in en-US, with the project's decisions intact. **Independent Test**: `cargo test` (gen-tokens and gen-assets checks) passes, and a grep finds no pt-BR text in the changed files. Independent of Phases 2 to 7.

### Tasks

- [x] T070 [P] [US-007] Unzip `~/Downloads/Vitalis.zip` into a new empty temp folder (untrusted data; no script from it runs). Translate `components/RowHoverGraph/README.md` to en-US into `design/vitalis-design-system/components/RowHoverGraph/README.md`, in the package's tone. Take ranges, behavior and colours as written.
- [x] T071 [P] [US-007] Translate `components/RowHoverGraph/preview.html` into the repository: `lang="en-US"`, en-US number and date formats, English labels ("Frequency", "Performance cores", "Efficiency cores", "Minimum", "Average", "Period peak"), CPU subtitle without the clock, network samples in bit/s as the rest of the package (ADR 0015). Translate `api/components/RowHoverGraph.md`.
- [x] T072 [US-007] Add the `RowHoverGraph` entries to `design/vitalis-design-system/manifest.json` (files and components, group "Details"). Add the root README paragraph on row sub-graphs after the detail-panel section, keeping "Detail on click or by keyboard".
- [x] T073 [US-007] In the ModuleDetails, HoverDetail and GpuPanel previews, rename the "Clock" stat to "Frequency" and remove the clock from the CPU subtitle (FR-002a). Change nothing listed in spec decision D1.
- [x] T074 [US-007] Run `cargo test -p gen-tokens -p gen-assets` (and `--check` of both generators). Grep the changed files for pt-BR words and decimal commas. Delete the temp folder.

**Checkpoint**: ✋ Package updated.

## Final Phase: Polish ⏳ (~6h)

- [x] T075 [P] Update `docs/user-guide.md`: the floating chart, the Frequency row, the background history interval setting, the meaning of Minimum (lowest bucket average) and the hold at intervals above 10 s.
- [x] T076 [P] Add the feature to `## Unreleased` in `CHANGELOG.md`.
- [x] T077 [P] Correct the drift found during discovery in `specs/archived/vitalis-system-monitor/contracts.md` (`:37` series list now complete, `:53` process rows default per platform, `:35`/`:75` net `bit` unit) with a dated note, and fix the stale line references in `adr/0005` (amendment of 2026-12-07) and `adr/0002`.
- [ ] T078 [Mac] Hands-on checklist M-RHG and measurements on the Mac: SC-001, SC-002 (100 ms to first data), SC-003 (10-minute idle, panels closed, against v0.1.0, budget 0.1 point), SC-004 (flushes per hour), SC-005 (file size), SC-006, SC-010 (two clock series). Write `specs/popup-history-storage/validation/macos-YYYY-MM-DD.md` with Pass or Fail per item and the machine name. (partial: see `validation/macos-2026-12-09.md`)
- [ ] T079 [Win] The same on the Windows machine (`validation/windows-YYYY-MM-DD.md`), including elevated and non-elevated runs for FR-024. SC-010 on a hybrid processor is Not run when none is available.
- [x] T080 Run the full quality gates and both platform test suites once more at the end. (macOS gates and suite run 2026-12-09; Windows suite run 2026-12-10 with the 19 `tray_renderer_golden_*` failures that also fail on the unchanged tree, see Phase 7 notes)

## Dependencies & Execution Order

```
Phase 1 (ADRs)
   └─> Phase 2 (Foundational)
          ├─> Phase 3 (US-003, US-005) ─┐
          ├─> Phase 4 (US-004) ─────────┼─> Phase 5 (US-001 contract)
          │                             │        ├─> Phase 6 [Mac]
          │                             │        └─> Phase 7 [Win]
Phase 8 (US-007) — independent, any time
Polish — after Phases 6, 7 and 8
```

- Phases 3 and 4 touch different files except `frame.rs` and `catalog.rs`. Run them in sequence, or split the `frame.rs` work with care.
- Phases 6 and 7 are independent of each other and can run on the two machines at the same time.
- Phase 8 touches only `design/` and can start right away.
- Within Phase 2: T004 → T005/T006 [P] → T007–T010 in order; T011–T012 and T013–T017 are independent of the planner tasks.

## Implementation Strategy

- **MVP**: Phases 1 to 5 plus Phase 6 on the Mac: history for every row, the clock row and the floating chart on macOS (~41h). Windows follows on its machine (Phase 7, ~16h).
- Merge order: the core reply change (T016, T017) breaks the shells' exact-size decoder until T043 and T056 land. Keep Phases 2 to 7 on this branch and merge once both shells decode the new reply. Alternatively, land T043 and T056 right after T016.
- Measure SC-003 early: after Phase 3, run the resident app with panels closed on the Mac against v0.1.0. If the budget is at risk, apply architecture R4 before the shell work.
- Total estimate: ~66h.

## Progress Tracking

⏳ Not Started · ⏰ In Progress · ✅ Completed — update as you go, including the Notes sections per phase.

### Notes

- Phase 1: ADRs 0019 and 0020 are Proposed (2026-12-09). Amendments of 2026-12-09 were added to ADR 0002, 0004 and 0005; the original decisions are unchanged.
- Phase 2: A fraction for `history_interval_s` is refused with error code `invalid_value` (not `not_whole`). The Windows sampler changes of T005 are not compiled here.
- Phase 3: `keep_history_hidden` defaults to true, so every module is monitored on a fresh install. The hold applies only when the interval is above 10 s.
- Phase 4: Class id convention: a higher id is a more powerful core (`crates/vitalis-sensors/src/lib.rs`). The probe on this Mac returned two classes; the per-channel mapping was not inspected (see `validation/macos-2026-12-09.md`).
- Phase 5: Panel rows use `history_<field>` names: GPU `usage|vram|temperature|clock|power|fan`, disk `used|read|write|temp`.
- Phase 6: Deviations: no `panel.rowgraph.role.*` keys (the existing core-class and network keys are reused); settings are read from the raw JSON in `SettingsModel` (`CoreSettings` is not extended); `RowGraphRules.swift` lives in `PopoverPanels`.
  Tests were not seen failing first: tests and code were written together by the workers.
- Phase 7: Built on the Windows PC on 2026-12-10 (T056 to T069). `scripts/build-windows.ps1` builds with MSVC level 4 and no warnings, and `tests.exe` runs 1370 tests. The 19 failures are `tray_renderer_golden_*` and are the same 19 that fail on the unchanged tree before this phase (pixel differences of the tray text font on this machine); nothing else fails. The History card extraction (T059) left every non-CPU panel PNG byte-identical (24 of 32 offscreen renders, compared before and after); the 8 CPU renders changed on purpose (Frequency row, header without the clock).
  Deviations: (1) T056 to T058 tests were written together with the code by workers, not seen failing first. (2) New pure units beyond the plan: `Platform/RowGraphStats.{h,cpp}` (value formats, chart plan, footer and summary texts), `Vitalis/Panels/RowGraphContent.{h,cpp}` (chart drawing apart from the window) and the offscreen diagnostic `Vitalis.exe --render-row-graph`, so the chart can be checked as a PNG. (3) The range memory of spec decision D10 (last range picked in any floating chart, memory only) is implemented in `Platform/RowGraphRules` and used by `RowGraphWindow`; the panel's own range memory is never written. (4) T064: the test that a chart close never closes the panel is the key rule test (`Escape` with an open chart is `CloseChart`), because `PanelController` has no knowledge of the chart and the Win32 path is not unit testable. (5) T068: the row description is the static hint `panel.rowgraph.a11y.hint`, as on macOS (the chart summary lives in the chart); UIA SetFocus on a history row does nothing. (6) The axis floor of byte-rate charts (macOS 10 KiB/s) is not applied because `ChartSpec` has no floor. (7) T069: `render-panels.ps1` and `run-panel-check.ps1` refuse to run while a Vitalis process is open. The offscreen renders were first compared with a private copy of the render loop; later, with the owner's agreement, the resident Vitalis was stopped, both real scripts were run and pass (60 of 60 renders; CPU panel check), and the resident Vitalis was started again. `render-settings-pages.ps1` (general page) passes. A partial live pointer and keyboard check was run on the CPU panel only (see `validation/windows-2026-12-10.md`). It also showed two behaviours that are not explained (a chart for the wrong row once, and a chart that closed with the pointer still in one first-hover run). They are open items: the PC locked its screen before the cause could be traced. No other hands-on check was run on Windows.
- Phase 7, code review of 2026-12-10 (`/ks-codereview`, 0 Critical, 0 High, 8 Medium, 18 Low; the report is local and git-ignored): every finding was fixed in the same run. Medium: the row chart legend uses the row title when a series has no role; a chart closes when the series behind its row id change; hit-testing no longer rebuilds the rows with texts on each pointer move (a row slot cache and `RowIdAt`); Left, Right and Esc go through the tested key rules and act only for the focused row; the docs limit the "hands-on checks done" claims to 0.1.0; the JSON, decoder, range-memory and row-id logic got tests that can fail (new pure units `RememberPick` and `HistoryRowIds`). Low: scroll and focus sync of the chart, blank chart after a lost device, footer fonts of the chart follow the panel (peak in mono, minimum and average in mono muted), the frequency unit follows the rounded value, test naming and reset hooks, and the doc corrections. Removed as dead code: `RowGraphRange::Reset`, `BuildAccessibilitySummary` and the string `panel.rowgraph.a11y.summary`. Not fixed by design: the synchronous history query on the first hover (a measurement is needed first, listed in the validation record).
- Phase 8: Project decisions kept over the translated package: network rates in bit/s (ADR 0015), the battery decision of ADR 0002 (2026-12-07 amendment), and detail on click or by keyboard. ABI version stays 1 (`VT_CORE_ABI_VERSION`), since core and shells ship together.
- Polish: T079 is deferred by the owner to a Windows PC (`validation/windows-YYYY-MM-DD.md`). T078 is partial on macOS: see `validation/macos-2026-12-09.md`. T080 is checked: the Windows suite ran on 2026-12-10 with the 19 known `tray_renderer_golden_*` failures. The automated Windows record is `validation/windows-2026-12-10.md`; its hands-on items are Not run, so T079 stays open.
