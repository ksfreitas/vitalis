# Tasks: Windows popup and Settings visual parity with macOS

**Branch**: `windows-popup-visual-parity` **Specs**: [spec.md](spec.md) **Architecture**: [architecture.md](architecture.md) **Status**: Implemented and archived 2026-12-08; hands-on Windows checks are Not run (see validation/windows-checklist.md if present)

Conventions for every task (AGENTS.md): write the test first and see it fail; comments and docs in en-US; every user-visible string in pt-BR and en-US from the `.resw` files; no emoji and no exclamation marks; generated files are not edited by hand. Quality gates before each commit: `cargo fmt --all -- --check`, `cargo clippy --workspace --all-targets --locked -- -D warnings`, `cargo test --workspace --all-targets --locked`; native: `scripts/build-windows.ps1` (MSBuild level 4 with warnings as errors in `native/windows/Platform`, then `tests.exe`). Task commits use `type(scope): Subject`.

Story map: US-001 process rows, US-002 panel scroll and CPU rings, US-003 Disk list, US-004 zones, CPU temperature row, sensor names, unrated rows, US-005 hero colour and Network hero, US-006 Settings to the front, US-007 disk preview, US-008 disk health.

## Phase 1: Setup and design package ⏳ (~2h)

- [x] T001 Edit `design/vitalis-design-system/README.md` (pt-BR): line 88 says a click or the keyboard opens the panel (no hover), line 23 allows the state colour on the hero value as well as the meter fill and the dot, line 5 says a panel taller than its area uses the system scroll bar, line 35 drops `BAT`. Not the `api/` folder, `tokens.*` or `bundle.js`.
- [x] T002 [P] Edit the component READMEs: `components/HoverDetail/README.md` (click, not hover), `components/PopoverPanel/README.md` (hero colour, scroll, three disk rows), `components/ModuleDetails/README.md` (listed processes, CPU temperature row, hottest-first zones, Network hero is the total, rows without a rate last as `—`), `components/WindowsSettings/README.md` ("Processos listados" row in General, the Disks list scrolls so "nada é cortado" holds).
- [x] T003 [P] Write `adr/0016-panel-scrolling.md` in the format of `adr/0015` (native `WS_VSCROLL`, window grows by the bar width, pure `ScrollModel`, inner Disk scroll, header scrolls with the body, compact CPU rings, hands-on items Not run).
- [x] T004 [P] Create `specs/archived/windows-popup-visual-parity/validation/README.md` listing the hands-on items of SC-009, each "Not run".
**Checkpoint**: ✋ Design files agree with the spec before code.

## Phase 2: Foundational ⏳ (~3h)
⚠️ CRITICAL: blocks US-002 and US-003

- [x] T005 Test first: `native/windows/Tests/scroll_model_tests.cpp` for `Platform/ScrollModel.h`: clamp to 0 and `content - viewport`, content shorter than viewport gives offset 0, `ScrollBy`, `Page`, `Home`, `End`, `WheelLines(delta, linesPerNotch)` with a 120 delta, `ScrollToRevealed` (item above, below, taller than the viewport), `Fraction`.
- [x] T006 Implement `native/windows/Platform/ScrollModel.h/.cpp` (pure, no Windows headers, MSVC level 4).
- [x] T007 Test first in `native/windows/Tests/panel_sizing_tests.cpp`: `PanelViewportHeight(contentHeight, workAreaHeight, margin)` caps at `work - 2 * margin`; `PanelSizeForDpi` adds the bar width only when scrolling; `PlacePanel` keeps a scrolling panel inside the work area at 100 % and 200 % scale. Then implement in `Platform/PanelSizing.h/.cpp`.
**Checkpoint**: ✋ Pure scroll and sizing rules green.

## Phase 2b: Owner additions of 2026-12-08 (P0) ⏳ (~5h)
**Goal**: fix the Settings crash, add the 3 s interval, and bring bit/s to the Network panel.

- [x] T042 [FIX] Settings crash after changing the update interval (two `APPCRASH` of `VitalisSettings.exe` at 14:35, `Microsoft.UI.Xaml.dll`, `0xc000027b`, HRESULT `0x80070490`). Probable cause, not yet verified: `GeneralPage::OnIntervalSelected` calls `PopulateIntervalChoices`, which clears and refills the `ComboBox` items inside its own `SelectionChanged` handler (`native/windows/VitalisSettings/GeneralPage.xaml.cpp:493-497`). Fix: test first a pure `general::NeedsRepopulate(currentChoices, storedSeconds)` in `GeneralPageModel` (`general_page_model_tests.cpp`) that is false when the list would not change; in the handler repopulate only when it is true, and then through `DispatcherQueue().TryEnqueue` after the handler returns, never inside it. Check the other pages for the same pattern (search `Items().Clear()` in `native/windows/VitalisSettings`) and fix any that runs inside a selection event. State in the validation record that the root cause is unverified until the interval is changed by hand on the rebuilt app.
- [x] T043 [P] [FIX] Update interval list: `kIntervalChoicesS = {1, 2, 3, 5, 10}` in `Platform/GeneralPageModel.h`, so the list reads 1, 2, 3, 5 and 10 s, the list the macOS Settings shows by default. Update `general_page_model_tests.cpp` (lines 32-57: the expected lists, `IntervalChoices(3)` is now the fixed list, 4 and 7 still add the stored value). The default stays 1 s on Windows (D2) and the range stays 1 to 10.
- [x] T044 [NET] Network panel in bit/s. Test first in `crates/vitalis-core/tests/panel_details.rs`: with `net.down` unit `bit` the hero, `down`, `up`, `total` and the per-process rates use the bit/s long text (`850 kbit/s`, `12,4 Mbit/s`); with `auto`, `kib` and `mib` the texts do not change; `today_down` and `today_up` stay in bytes. Then `crates/vitalis-core/src/panel.rs` (network panel and `net_process_entries`) takes the unit from the visible `net.down` indicator (else `net.up`) through the existing `net_unit_of` and `format_rate_bits` of `format.rs`; no ABI change. Confirm with `tray` code that a fresh install (bit/s default) now reads bit/s in the panel.
- [x] T045 [NET] Network chart axis and tooltip labels of the Windows panel: find where `ChartView`/`NetworkPanelContent` format the rate axis (search `KiB/s`, `MiB/s` in `native/windows/Vitalis/Panels` and `native/windows/Platform`) and make them follow the same unit (decimal steps, `kbit/s`, `Mbit/s`, `Gbit/s`, `Tbit/s`); native tests in `chart_readout_tests.cpp` or the nearest chart test file; strings only if a unit word is missing (both languages).
- [x] T046 [NET] Record the change: amendment `## Amendment` in `adr/0015-network-rates-in-bits.md` (the panels follow the unit), `docs/user-guide.md`, `api.md` (`vt_panel_details` network text), design package README line 61 and `components/ModuleDetails/README.md` (bit/s decimal in the panel), `CHANGELOG.md`.
- [x] T047 [ABOUT] Third-party licenses on Windows (owner request of 2026-12-08): the About page shows the license text in a window, as the macOS Settings does, instead of opening the licenses folder. Scope is set after the reader's map of the macOS About page and the Windows `AboutPage` (text source, window type, strings, packaging of `licenses/`); tests for the pure part (reading and shaping the text) in `native/windows/Tests`; strings in both languages; `docs/user-guide.md` and `CHANGELOG.md`.
- [x] T048 [US5] Remove the state line from the popup header on Windows (owner decision 2026-12-08); DrawHero keeps only the coloured value, the accessible name keeps the state line.
**Checkpoint**: ✋ `cargo test` and the native tests green; the interval list shows five choices.

## Phase 3: US-004 Zones, CPU temperature row, sensor names, unrated rows (P1) ⏳ 🎯 MVP (~5h)
**Goal**: the Temperature and CPU panels and the process lists read like macOS. **Independent Test**: core and native tests below.

- [x] T008 [US4] Test first in `crates/vitalis-core/tests/panel_details.rs`: replace `windows_temperature_panel_keeps_the_sensor_order_and_the_sensor_indices` with a case where Windows zones 40, 70, 55 list as 70, 55, 40 with `zone_0` the hottest, labels follow their zone, and the hero is the hottest. Then remove the Windows gate at `crates/vitalis-core/src/panel.rs` (`largest_first`).
- [x] T009 [US4] Test first in `panel_details.rs`: on a Windows core the CPU panel has `numbers` ending with `temperature` and no `temperature` in the subtitle; a macOS core keeps the subtitle entry (update `cpu_panel_shows_the_temperature_with_the_tmp_indicator_hidden` and the exact-numbers case at lines 215-258). Then change `cpu_panel` in `panel.rs` (Windows only).
- [x] T010 [US4] Test first in `panel_details.rs`: Windows lists rows without a rate last with `value: null` and text `—` (replace `windows_process_lists_leave_out_a_row_without_a_rate_as_before`, and the 4-row pins listed in the design). Then set `keep_unrated` true on Windows in `process_list` (the row limit is done in T022).
- [x] T011 [US4] Test first: `crates/vitalis-sensors/src/windows/thermal.rs` unit test that names follow `accept_zones`; then read the PDH item names with the values and fill `zone_names` in `reading_from_zones`.
- [x] T012 [P] [US4] Native tests then code: `Platform/CoreJson.h/.cpp` `PanelText.label` and `ParsePanelText` (`core_json_panel_fields_tests.cpp`), and a parse test for a process row with `value: null` that keeps the text `—` (`panel_disk_network_tests.cpp` or `process_rows_tests.cpp`).
- [x] T013 [US4] Native tests then code: `Platform/PanelRules.h/.cpp` `NumberRow.detail` filled from `label` in `BuildNumberRows` (`panel_rules_tests.cpp`); `Vitalis/Panels/PanelCommon.cpp` `DrawNumbersGrid` draws the detail after the label in `kInkMuted`, cut to fit.
- [x] T014 [US4] `Vitalis/Panels/CpuPanelContent.cpp`: add the `temperature` row after `uptime`, subtitle without the temperature tail (`ComposeCpuSubtitle(model, clock, "")`); strings `panel.number.temperature` in `Strings/en-US/Panels.resw` ("Temperature") and `pt-BR` ("Temperatura"); update `cpu_subtitle_tests.cpp` and add a row case in `panel_module_tests.cpp`. Run `strings_parity_tests`.
**Checkpoint**: ✋ `cargo test` and the native tests for the Temperature and CPU panels pass.

## Phase 4: US-006 and US-007 Settings (P1) ⏳ (~3h)
**Goal**: Settings comes to the front on a second start; the disk preview shows real usage.

- [x] T015 [US6] Test first `native/windows/Tests/settings_activation_tests.cpp` with a fake `IWindowOps`: minimized window restores then foregrounds; a refused `SetForeground` falls back to `ForceForeground`; a visible window is not restored. Implement `Platform/SettingsActivation.h/.cpp`; use it in `VitalisSettings/main.cpp` `activateRunningWindow`.
- [x] T016 [US7] Test first `native/windows/Tests/disk_preview_usage_tests.cpp`: slot to volume to used percent, a missing volume or unknown usage returns none. Implement `Platform/DiskPreviewUsage.h/.cpp`.
- [x] T017 [US7] `VitalisSettings/IndicatorsModel.h/.cpp`: `PreviewSpecs` takes an optional slot-to-percent map; a slot without an entry keeps the 88 sample; test in `indicators_row_model_tests.cpp` or a new `indicators_model` test file.
- [x] T018 [US7] `VitalisSettings/IndicatorsPage.xaml.cpp`: on page open read the usage of the visible disk indicators on a worker with `ReadVolumeUsage` (as `DisksPage.xaml.cpp` does), then call `ShowPreview` on the UI thread. No timer, no repeat.
**Checkpoint**: ✋ Native build green.

## Phase 5: US-005 Hero colour and Network hero (P2) ⏳ (~3h)

- [x] T019 [US5] Test first in `panel_rules_tests.cpp`: `HeroValueRole(state)` gives ink for 0 and 4, warn for 1, crit for 2, muted for 3; contrast of `kStatusWarn` and `kStatusCrit` against the panel surface in light and dark is at least 3:1 (read the colours from `Platform/Tokens.h`; if a pair fails, report it, do not edit `Tokens.h`). Implement in `Platform/PanelRules.h/.cpp`.
- [x] T020 [US5] `Vitalis/Panels/PanelCommon.cpp` `DrawHero` colours the value with `HeroValueRole`; the dot, the word and the state line stay. Add a case in `state_line_tests.cpp` or `panel_wording_tests.cpp` that the line still renders. Superseded by T048 (owner decision 2026-12-08): the state line is no longer drawn in the popup header.
- [x] T021 [US5] Test first in `panel_disk_network_tests.cpp`: hero text equals `numbers.total` when present and the download text otherwise. Implement in `Vitalis/Panels/NetworkPanelContent.cpp` (`Update` rewrites `hero.text`; the `total` row is not added).
**Checkpoint**: ✋ Native build green.

## Phase 6: US-001 Process rows (P2) ⏳ (~6h)
**Goal**: a "Listed processes" setting that drives every Windows panel; default four.

- [x] T022 [US1] Test first: `settings_migration.rs` (default 4 on Windows and 10 on macOS through `cfg!`, the load, update and reset cases at lines 2056-2127), `panel_details.rs` (replace the 4-row pins at 312, 803, 1307, 1640, 3565, 3612 with `process_rows`-driven cases; a Windows core with `process_rows` 10 gives at most 10 rows), `core_tick.rs:309`. Tests that fix `Os::Windows` set `process_rows` explicitly. Then implement `settings.rs` (per-system default) and `panel.rs` (`process_list` uses `process_rows`, remove `PROCESS_LIMIT`).
- [x] T023 [US1] Sampler: unit tests in `crates/vitalis-sensors/src/windows/processes.rs` (`rank_union` with rows 4, 10 and 50) then `ProcessSampler.rows`, `set_process_rows` in `windows/mod.rs`, `rank_union` caps (`per_ranking = rows.max(8)`, total `per_ranking * ranking_count` capped at 200), and `net_processes.rs` `CANDIDATE_LIMIT = rows.max(8)`. Update the three `rank_union` and `gpu_candidates` tests.
- [x] T024 [US1] Shell geometry: tests in `panel_layout_tests.cpp` (card height grows with `rows`, same for any process count at one `rows`) and `process_rows_tests.cpp` (`BuildProcessRows` honours `maxRows`); then `Vitalis/Panels/PanelGeometry.h` (`ProcessCardHeight(rows)`, remove `kProcessRows`), `IPanelContent::SetProcessRows(int)` (defaulted), `ModulePanelContent`, `NetworkPanelContent`, `GpuPanelContent` (`kGpuProcessRows`), `PanelRules::BuildProcessViews`.
- [x] T025 [US1] `Platform/CoreBridge.cpp`: read `process_rows` with the settings; `Vitalis/Host/App.cpp` passes it to the content before `Measure` (on open and when it changes); `Host/PanelSnapshot.cpp` fixtures use the default.
- [x] T026 [US1] Settings row: test first in `general_page_model_tests.cpp` (`ProcessRowsPatch` accepts 1 and 50; refuses 0, 51 and 2.5; `ResetGeneralPatch` includes `process_rows: null`); implement in `Platform/GeneralPageModel.h/.cpp`; `VitalisSettings/GeneralPage.xaml.cpp` adds the `NumberBox` row after the interval row; strings `settings.general.process_rows.name` and `.help` in `Settings.General.resw` (both languages, copy the intent of the macOS strings). Run `strings_parity_tests`.
**Checkpoint**: ✋ `cargo test` and native build green; default panels still show four rows.

## Phase 7: US-002 Panel scroll and compact CPU rings (P2) ⏳ (~8h)
**Goal**: a panel taller than the work area scrolls with the native bar, wheel and keyboard.

- [x] T027 [US2] Test first in `panel_a11y_tests.cpp`: rectangles built in content coordinates are translated by the offset and clipped to the viewport; an item outside is offscreen; the fingerprint changes with the offset. Implement in `Platform/PanelA11yModel.h/.cpp` (viewport and offset inputs, defaults keep today's results).
- [x] T028 [US2] `Vitalis/Panels/PanelWindow.cpp/.h`: `WS_VSCROLL`, a `ScrollState` member, `Relayout` uses `PanelViewportHeight` and `PanelSizeForDpi` with the bar width, `SetScrollInfo`; `DrawPanelContent` applies a translation and a clip; pointer coordinates get the offset before they reach the content; `WM_MOUSEWHEEL` (lines from `SPI_GETWHEELSCROLLLINES`) and `WM_VSCROLL` (`SB_LINEUP`, `SB_PAGEDOWN`, `SB_THUMBTRACK`...); keys Page Up, Page Down, Home, End, Up and Down scroll when `content->OnKey` returned false; after a handled key scroll the focused item into view using the a11y model. `Host/PanelSnapshot.cpp` keeps offset 0 and an unlimited viewport.
- [x] T029 [US2] `Vitalis/Panels/PanelAccessibility.cpp`: `IScrollProvider` on the root element (`VerticallyScrollable`, `VerticalScrollPercent`, `VerticalViewSize`, `Scroll`, `SetScrollPercent`), a new `PanelA11yRequest::Action`, served in `PanelWindow::ServeAccessibility`; real `IsOffscreen`.
- [x] T030 [US2] CPU rings: tests first in `cpu_cores_layout_tests.cpp` (16 logical processors keep today's grid; 32, 64 and 128 give at most four rows, diameter at least 8 DIP, gap at least 2 DIP, nothing outside the 292 DIP column; a 200-processor case exceeds four rows); implement the dense mode in `Platform/CpuCoresLayout.h/.cpp`; keep `cpu_cores_a11y` tests green.
- [x] T031 [US2] Add `panel_scroll_tests.cpp` for the glue that has no window: the wheel and key mapping from `PanelWindow` is moved into a pure `Platform/PanelScrollInput.h/.cpp` (`KeyToScroll`, `WheelToLines`) with tests; `PanelWindow` calls it.
**Checkpoint**: ✋ Native build green; the hands-on checks of SC-009 are written in the validation README as Not run.

## Phase 8: US-003 Disk list of three rows (P2) ⏳ (~4h)
**Depends on**: Phase 7.

- [x] T032 [US3] Tests first in `disk_rows_layout_tests.cpp` (`CardHeight` caps at three visible rows: 188 DIP; eight disks give the same height; the hit test and the focus ring use the inner offset; a row below the viewport is not hit). Implement in `Platform/DiskRowsLayout.h`.
- [x] T033 [US3] `IPanelContent` gets defaulted `InnerScroll(InnerScrollInfo*)` and `SetInnerOffset(float)`; `DiskPanelContent` draws the rows in a clip with its own `ScrollState`, moves the offset when the focused row changes (`SelectRow`, row group focus), adds the offset to `OnExtraClick` and to the a11y rects.
- [x] T034 [US3] `PanelWindow`: one child `SBS_VERT` scroll bar over the inner rect when the rows exceed three (`WS_TABSTOP` off), wheel goes to the inner region first when the pointer is over it and then chains to the window; tests in `panel_scroll_tests.cpp` for the chaining rule (pure function).
**Checkpoint**: ✋ Native build green.

## Phase 9: US-008 Disk health (P3) ⏳ (~4h, the code half only if the spike passes)

- [x] T035 [US8] Spike on this machine (read-only): a PowerShell or small Rust test that opens each physical drive with access 0 and sends `IOCTL_STORAGE_QUERY_PROPERTY` for the temperature and the NVMe health log, then queries `MSFT_StorageReliabilityCounter` without elevation. Record per disk: type, source, Pass or Fail, whether elevation was needed, in `specs/archived/windows-popup-visual-parity/validation/disk-health-spike.md`. Other machines and disk types: Not run.
- [x] T036 [US8] Write `adr/0017-windows-disk-health.md` with the outcome (Accepted source, or Rejected with the reason), either way.
- [x] T037 [US8] Only if T035 passed without elevation: tests first for the parser in `crates/vitalis-sensors/src/windows/disk_health.rs`; the reader (cached, at most every ten minutes, only while the Disk panel is open) fills `DISK_HEALTH` and `DISK_TEMP`; core wiring to the existing `disks[i].health`, `health_pct_used`, `temp_text` members; `Vitalis/Panels/DiskPanelContent.cpp` "Health" row ("Saúde" and "Health", "Failing" in the critical colour without a percentage, no row when absent) with tests in `panel_disk_network_tests.cpp` and `panel_wording_tests.cpp`; strings in both languages. Note: only the health is kept for at most ten minutes; the system disk temperature is read on every sample while the Disk panel is open (ADR 0017, Amendment).
**Checkpoint**: ✋ Either the row ships with a spike record, or the spike record says why not.

## Final Phase: Polish ⏳ (~3h)

- [x] T038 [P] Update `docs/user-guide.md` (panels, Listed processes, scroll, Settings), `README.md:27`, `ARCHITECTURE.md:137`, `api.md` (lines 330, 374 and the `numbers.temperature`, `label` and null-row notes), `CHANGELOG.md` `## Unreleased` (Added and Changed; no measured values, hands-on items "Not run").
- [x] T039 Run the quality gates in full: `cargo fmt --all -- --check`, `cargo clippy --workspace --all-targets --locked -- -D warnings`, `cargo test --workspace --all-targets --locked`, `powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-windows.ps1` (delete the `obj` files if string ids changed). Fix what fails.
- [x] T040 Write `specs/archived/windows-popup-visual-parity/validation/windows-checklist.md` with Pass, Fail or Not run per item (build and unit results from T039 as Pass or Fail with the output; every hands-on item Not run).
- [x] T041 Run `/ks-codereview` on the branch and fix its findings (owner request), re-run T039.

## Dependencies & Execution Order

- Phase 1 first (design before code). Phase 2 blocks Phases 7 and 8 only.
- Phases 3, 4, 5, 6 are independent of each other once Phase 1 is done; they touch some of the same files (`PanelCommon.cpp`: T013, T020; `ModulePanelContent.cpp`: T024; `panel.rs`: T008-T010, T022), so run them one phase at a time. Within a phase `[P]` tasks may run in parallel when they touch different files.
- Phase 7 needs Phase 2. Phase 8 needs Phase 7. Phase 9 is independent (the spike can run any time).
- Order chosen: 1, 2, 3, 4, 5, 6, 7, 8, 9, Final.

## Implementation Strategy

- MVP (P1): Phases 1 to 4 (about 13h): the data and row changes and the Settings fixes, no window work.
- Then the larger window work (Phases 6 to 8), then the optional health row.
- Per the owner's rules: the orchestrator designs and verifies; Haiku agents do the edits with mechanical briefings (exact files, before and after, conventions, what not to touch). Independent files go to several agents at once, one file to one agent. The orchestrator runs the gates and reviews each diff.

## Progress Tracking

⏳ Not Started · ⏰ In Progress · ✅ Completed — update as you go, including the Notes sections per phase.

Notes: T015, T018 and the interval fix are untested by hand (hands-on items are Not run, see validation/README.md). T017 has no PreviewSpecs test because that model is WinRT-bound; the pure DiskUsedPercentFor has tests. Dense CPU rings start above 32 logical processors (the plan said 16). The Disk list scroll bar covers the right 17 DIP of the list when it is shown. Temperature of the Windows disk is read on every sample (ADR 0017 amendment).

