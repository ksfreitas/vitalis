# Tasks: Code review — Vitalis macOS implementation

**Branch**: main (working tree, uncommitted) **Context**: free text + specs/archived/vitalis-system-monitor + AGENTS.md **Target**: working tree vs HEAD, 194 files (tracked changes and untracked macOS port) **Base**: main @ 89822d4 **Head**: 89822d4 plus uncommitted changes **Reviewed**: 2026-12-08 **Status**: Phases 1 to 4 implemented in the same change on 2026-12-08, except the items listed under Needs Verification; all gates passed afterwards (fmt, clippy, 1103 Rust tests, 504 XCTest, strings parity, renderer script). The checkboxes below are the original task list.

## Summary

Verdict: **ship after fixes**. The change does what the context asks: the macOS port, the latest-round items (header redesign, configurable process rows and temperature scale, one chart resolution, Wi-Fi temperature, sorted Consumo, 3 s macOS default, Settings window caps, performance work) are present, and Windows behavior is unchanged (4 rows, 1 s, 20..100). The orchestrator's gates were green on a copy of this tree (cargo fmt, clippy `-D warnings`, 1094 Rust tests, 488 XCTest with 2 skipped, strings parity, renderer script). No Critical or High finding survived. The Medium findings are one broken promise (a disk chart that does not redraw every tick), one incomplete pause release, one likely decoding defect, one routing edge case, two weak test areas and stale documentation.

| Severity | Count |
|---|---|
| Critical | 0 |
| High | 0 |
| Medium | 8 |
| Low | 41 |
| Info | 5 |

Requirement fit:

| Criterion | Status | file:line |
|---|---|---|
| 1. Lightness, disabled means free | Partial (pause keeps panel readers open) | crates/vitalis-sensors/src/macos/mod.rs:388 |
| 2. Core returns codes, strings in both languages | Met | native/macos/Vitalis/{pt-BR,en-US}.lproj (357 keys, parity script) |
| 3. ABI and structs together, binary hot path | Met (doc Partial) | api.md:328 |
| 4. One thread per core handle | Met | crates/vitalis-core/src/engine.rs |
| 5. Network only update check + ICMP; open source only | Met | native/macos/Vitalis/Settings/UpdateCheck.swift:21 |
| 6. Private APIs optional and fail to unavailable | Met | crates/vitalis-sensors/src/macos/* |
| 7. Claims apart; TW0P unverified; checklist Not run | Partial (numbers in ADR and comments, UI label states TW0P as fact) | adr/0007-macos-private-sensor-apis.md:79 |
| 8. Design package is the standard | Partial (owner decisions listed under Needs Verification) | design/vitalis-design-system/components/MenuBarItems/README.md:5 |
| 9. Windows unchanged | Met in behavior; stored `process_rows` is 10 on Windows (inert) | crates/vitalis-core/src/settings.rs:48 |
| 10. Comments and docs en-US | Partial (pt-BR comments in one strings file) | native/macos/Vitalis/pt-BR.lproj/Settings.strings:1 |
| Charts redraw every tick (user rule) | Partial (disk chart) | native/macos/Vitalis/StatusItems.swift:323 |

Not fully checked: runtime and hardware behavior (no builds or tests by the clones; no screen capture on this Mac). SonarLint and TypeScript collectors covered none of the Rust and Swift files.

## Phase 1: Medium ⏳

- [ ] T001 [Medium] StatusItems.swift: mark a disk chart item dirty on every tick. (F-B01)
  - Problem: the mirrored disk I/O chart redraws only when the occupancy text changes (`apply(frame:)` marks dirty on `reading.changed`), not every tick.
  - Why (trace): StatusItems.swift:323 `guard reading.changed || !displayed`; the second loop (:328-335) covers fused-network rates and area-chart levels only; `drawsAreaChart` excludes `disk:` (:271-276); the rates come from `DiskIOProvider.io(for:)`, which runs only inside `render`.
  - Fix direction: treat a disk chart item as dirty each tick (the identical-pixel skip keeps the cost low); keep one history query per tick; keep `volumeIDs` on a load error so a persistent failure does not re-decode settings each tick (DiskIOProvider.swift:111-115).
  - Verify: StatusItemsTests: a disk chart slot with two `changed: false` frames presents once per frame (also F-B24: record the slot in `LevelSpy`).
- [ ] T002 [Medium] crates/vitalis-sensors/src/macos/mod.rs: release every panel-only and process reader in `suspend_optional`. (F-A01, F-B08)
  - Problem: pause stops only the latency probe; NetworkStatistics, SMC connections, HID disk temperature, NVMe SMART, IOReport energy and process samplers stay open for the whole pause.
  - Why (trace): engine.rs:338 returns before `plan()`/`sample()` while paused, so the per-tick releases (mod.rs:261-351) do not run until resume plus one tick.
  - Fix direction: call the idempotent release paths in `suspend_optional` (same ones the unwanted-source branches use); reopen on the first requested tick.
  - Verify: a unit test that opens sources, calls `suspend_optional` and asserts they are closed.
- [ ] T003 [Medium] native/macos/Vitalis/CoreBridge.swift: decode the capabilities document without `.convertFromSnakeCase`. (F-A02)
  - Problem: `capabilities()` decodes `JSONValue` through `makeDecoder()`; the snake-case strategy rewrites nested dictionary keys, so `entry["total_bytes"]` (Settings/SettingsCore.swift:64) never matches and every disk size shows 0 B.
  - Why (trace): CoreBridge.swift:638-655 (`decode` uses `makeDecoder()`), :750-753; panel details already work around it (:401-402).
  - Fix direction: decode `JSONValue` documents with a plain `JSONDecoder`; add a test through the real `CoreBridge` path with `{"volumes":[{"id":"A","total_bytes":5}]}`. Write the test first; if it already passes, keep the test and report.
  - Verify: the new XCTest.
- [ ] T004 [Medium] crates/vitalis-sensors/src/macos/latency.rs:432: skip interface-scoped default routes (RTF_IFSCOPE) when picking the gateway. (F-A03)
  - Why (trace): `read_gateway_routes` (:470-478) returns scoped defaults too; network.rs:353 already skips them.
  - Verify: unit test with a scoped-first synthetic table.
- [ ] T005 [Medium] crates/vitalis-core/tests/panel_details.rs:2158-3324: run the macOS-only panel tests on `macos_core_in` and pin the Windows result. (F-B21)
  - Why (trace): `core_in` builds a Windows core (`tests/common/mod.rs:104`), so fans, disk health, power, memory/disk temperature and energy-request tests do not exercise the macOS gates; add Windows tests pinning no power, fan or health entries.
  - Verify: `cargo test -p vitalis-core --test panel_details`.
- [ ] T006 [Medium] crates/vitalis-sensors/tests/macos_net_processes.rs:116: the live test asserts `<= 8` without setting 8 rows (real cap 50); also fixed sleeps. (F-B22)
  - Fix direction: call `set_rows(8)` first or assert `<= 50`; poll with a bound instead of fixed sleeps; `#[ignore = "..."]` when the framework is missing.
- [ ] T007 [Medium] docs: the "four processes" statements are stale. (F-B10, F-C01, F-A19)
  - Files: README.md:26, docs/user-guide.md:123, api.md:328, ARCHITECTURE.md:136, specs/archived/vitalis-system-monitor/spec.md:123 (FR-018), specs/archived/vitalis-system-monitor/contracts.md:271. Say four on Windows, `process_rows` (1 to 50, default 10) on macOS.
- [ ] T008 [Medium] adr/0007-macos-private-sensor-apis.md:78: "at most eight rows" is stale (limit is `process_rows`, 1 to 50). (F-B11) Add an amendment note; do not rewrite the original text.

**Checkpoint**: ✋ cargo fmt, clippy, `cargo test --workspace --all-targets --locked`, `scripts/build-macos.sh --test` on a copy.

## Phase 2: Low, bugs and robustness ⏳

- [ ] T009 [Low] SettingsRules.swift:211, DisksPage.swift:218-219: count the disk label in unicode scalars like the core (`chars().count()`). (F-A04) Test: "A\u{0301}" x4.
- [ ] T010 [Low] PopoverPanels/DiskPanelView.swift:158, GpuPanelView.swift:145, PanelComponents.swift:501: a missing percentage draws an empty bar that reads as 0 %; give `ShareBar` an optional fraction and draw a neutral track for nil. (F-A05)
- [ ] T011 [Low] PopoverPanels/PanelTexts.swift:146 and :218: a single disconnected disk shows its reason twice; suppress `reasonLine` when equal to `subtitleHead`. (F-A06)
- [ ] T012 [Low] PopoverPanels/PanelTexts.swift:103 and Panels.strings (both languages): `PowerName.parse` drops the instance number of `AMCC<n>`, `ISP<n>`, `AVE<n>`; keep it and add `{0}` to the three keys. (F-A07)
- [ ] T013 [Low] crates/vitalis-sensors/src/macos/hid_temps.rs:237: one implausible reading must not leave a name `Rejected` until the client closes. (F-A09) Test: reading 19.5 then 24.
- [ ] T014 [Low] crates/vitalis-sensors/src/macos/net_processes.rs:155: a source first described after the baseline tick must not count its whole counter as one interval. (F-A10) Test: a large counter appearing at tick 2.
- [ ] T015 [Low] native/macos/Vitalis/DiskIOProvider.swift:96: a volume id with a comma breaks the series mapping; skip such ids and check the answer's series count equals the request. (F-A12)
- [ ] T016 [Low] native/macos/Vitalis/AppDelegate.swift:188: when the core cannot open, create a minimal status item with Quit (strings in both languages) and log once. (F-A13)
- [ ] T017 [Low] native/macos/Vitalis/CoreBridge.swift:603: compare `vt_abi_version()` with `VT_CORE_ABI_VERSION` in `init`; throw `.unsupported` on mismatch. (F-A14)
- [ ] T018 [Low] native/macos/Vitalis/Settings/UpdateCheck.swift:21: refuse non-https or off-host redirects with a task delegate and cap the body length. (F-A15)
- [ ] T019 [Low] native/macos/Vitalis/Settings/SettingsModel.swift:233: apply the core patch first, or undo the login item when `apply` returns false. (F-A16)
- [ ] T020 [Low] native/macos/Vitalis/Settings/SettingsModel.swift:496, SettingsRules.swift:226-230: disable Add Disk and list patches while `settings == nil` or `isUnreadable`. (F-A17)
- [ ] T021 [Low] crates/vitalis-core/src/capabilities.rs:132-138 and :316-327 plus Settings/SettingsCore.swift:33, SettingsRules.swift:260: write `connected` in `WireVolume` (additive) and use it in `isDisconnected` and `firstFreeVolume`. (F-A18)
- [ ] T022 [Low] native/macos/Vitalis/Settings/OptionalPage.swift:58: bind the FPS switch through a getter and setter and pick the state word from `settings.fps.enabled`. (F-C09)
- [ ] T023 [Low] `try?` on core calls (AppDelegate.swift:145, :295, :300; PopoverController.swift:173; PanelModel.swift:78): log through `DiagnosticLog.error` where a failure is unexpected. (F-C17)
- [ ] T024 [Low] Dead Swift members `OwnedBuffer.copyString()` (CoreBridge.swift:113), `CoreBridge.reloadSettings()` (:790), `Reading.isAvailable` (:191): delete them if no test uses them; fix CoreBridgeTests.swift:98 (`try?` first-run hint test asserts nothing). (F-C05, F-C06)
- [ ] T025 [Low] packaging/macos/smoke-test.sh:101: `find | sort` under `set -eu` has no pipefail; write find to a temp file, check its status, then sort. (F-C14)
- [ ] T026 [Low] crates/vitalis-sensors/src/macos/mod.rs:401-446: the two latency tests use the real worker against 127.0.0.1; inject the fake pinger (`LatencySampler::with_parts`) and assert no echo while suspended and the worker ends. (F-B23)

## Phase 3: Low, conventions and claims ⏳

- [ ] T027 [Low] Strings: `panel.tmp.zone.performance` pt-BR "Núcleo de performance {0}" to "Núcleo de desempenho {0}" (Panels.strings:101); pick one word between "Ajustes" (Localizable.strings:46) and "Configurações" (Settings.strings:4) by majority of use and unify; pt-BR comments in `pt-BR.lproj/Settings.strings` and SettingsLogic.swift:10 example to en-US. (F-C07, F-C08)
- [ ] T028 [Low] .gitignore: add `.DS_Store`, widen `build/macos/` to `build/` (check nothing else belongs there). (F-C03)
- [ ] T029 [Low] Remove debug dumps: `print(` in native/macos/Tests/MenuBarRendererTests.swift:553, :567, :600 and PanelsTests.swift:1837; `println!("{gpu:?}")` at crates/vitalis-sensors/src/macos/gpu.rs:431 and the same pattern in the other macOS live tests (move to `#[ignore]` or examples/probe.rs). (F-C04)
- [ ] T030 [Low] Measured numbers: move the timing figures from code comments (hid_temps.rs:19, smc.rs:607) and ADR 0007 (:79, :93, :112) and ADR 0013 (:25, :39) into `validation/macos-sources-spike.md` with the machine and OS named; keep the mechanism in comments and point to the record. (F-C10, F-B12)
- [ ] T031 [Low] include/vitalis_core.h:116 and api.md:249-252: document both accepted `os` values (`windows`, `macos`) in comments/text (no struct change). (F-C02)
- [ ] T032 [Low] specs/archived/vitalis-system-monitor/contracts.md:47-63: add `process_rows`, `scale_min_c`, `scale_max_c` rows with ranges and the macOS-only defaults; spec.md:116, :139, :178 and validation/macos-checklist.md:29 qualify "1 s by default" by platform; state that `process_rows` is stored as 10 on Windows and inert there. (F-B13, F-B14, F-A08, F-C13)
- [ ] T033 [Low] ARCHITECTURE.md:138-151, :178: add the ADR 0013 line, correct the counts (13 ADRs, 11 Accepted, 2 Proposed) and the 0004 amendment dates. (F-B15)
- [ ] T034 [Low] Stale statements: docs/user-guide.md:3 (the guide now has a macOS section), README.md:38 (macOS validation records exist, items stay Not run), api.md:5 ("will call"), api.md:125 (19 bytes cut at a character boundary), README.md:94/ARCHITECTURE.md:151/ADR 0012 ("is committed") wording that holds after the commit. (F-B16, F-B20c)
- [ ] T035 [Low] CHANGELOG.md:7-51: add the macOS "Show in Dock" setting and a user-guide line; rewrite the two Added bullets that describe removals (:31, :44) as what the Mac offers. (F-B17)
- [ ] T036 [Low] docs/user-guide.md macOS section: one sentence that the Network card (Wi-Fi) temperature uses SMC key TW0P and is not verified yet. (F-B18)
- [ ] T037 [Low] packaging/macos/README.md:48-49, :68-70: check empirically whether `TZ` changes the `ditto` bytes and fix the text or the script; list SMC and NetworkStatistics among the private interfaces and say which are panel-only. (F-B19)
- [ ] T038 [Low] crates/vitalis-core/src/panel.rs:991: the comment says the sum is the Network hero on macOS; the core hero is the download and the shell substitutes `total`. Fix the comment. latency.rs:19: add a short ADR 0006 amendment for the macOS resolver. (F-B20a, F-B20b)
- [ ] T039 [Low] specs/archived/vitalis-system-monitor/validation/macos-checklist.md:198: compare the M1 criterion in plan.md with the line and mark Partial or narrow the criterion to the machine that ran. (F-C12)

## Phase 4: Tests ⏳

- [ ] T040 [Low] ActivityTests.swift:69-86: assert the stopped timer stops firing (count fires, stop, wait three intervals). (F-B25)
- [ ] T041 [Low] crates/vitalis-core/tests/macos_power.rs:199-200: delete the tautology; make skip-by-return hardware tests `#[ignore = "needs ..."]` or report the skip; same for macos_pressure.rs:126-131, macos_fans.rs:140,153. (F-B26)
- [ ] T042 [Low] crates/vitalis-core/tests/macos_process_cards.rs:199-216: read between `set_panel` and the tick, or fix the doc. (F-B27)
- [ ] T043 [Low] Missing cases (F-B28): scale minimum alone checked against the default maximum and a load with out-of-range maximum (settings_migration.rs); fresh macOS core lists 10 and fresh Windows core 4 (panel_details.rs); Wi-Fi zone sorting on a macOS core (panel_details.rs:2076-2110, drop the Windows-core Wi-Fi case at :3597-3640); `readings[disk0].level` 0.6 and a clamped 10 degree reading (frame.rs:2173); `set_process_rows` forwarding observed by `FakeSampler` (mod.rs:383-387, engine.rs:347); `assert_eq!(settings::MAX_PROCESS_ROWS as usize, vitalis_sensors::MAX_PROCESS_ROWS)`; `set_rows(8)` then `<= 32` in processes.rs:802, :865, :877.
- [ ] T044 [Low] Test hygiene (F-B29): refuse `UPDATE_GOLDEN` when `CI` is set; `XCTSkipUnless` for a missing screen in SettingsWindowTests.

**Checkpoint**: ✋ the same gates as phase 1.

## Needs Verification

- TW0P (Wi-Fi card temperature) is a community-documented SMC key, unverified on hardware; checklist item stays Not run.
- F-A11 net_processes.rs:603: the completion block of `NStatManagerQueryAllSourcesUpdate` is a stack block; correct only if the private framework copies it. Needs a hands-on run with the Network panel open and an induced timeout; not changed.
- F-C11 design/vitalis-design-system/components/MenuBarItems/README.md:5 was edited by the macOS work (bars removed, 30-point chart); and ModuleDetails/README.md:5 says 12 h while PanelRange.swift:14-15 and FR-018 say 1 h. Owner decisions; the design README wins per AGENTS.md.
- F-A21 "Restore defaults" sends `{"indicators": null}` and returns only the catalog list; other listed disks lose their bar items. Matches contracts.md literally; owner intent unclear. F-A22 the tick timer keeps firing with an empty layout (documented `keep_history_hidden` default).
- Performance items that need a measurement before any change (not changed): HID reads of 14 die names per tick (F-B02), per-process GPU registry walk for every process panel (F-B03), two bitmap reps plus hash per changed chart item (F-B04), eager row `VStack` for 10 to 50 rows (F-B05), double decode of panel details (F-B06), the 60 s reprobe reading all HID services while temperatures are off (F-B07), and the small allocations listed in F-B09 (the repeated reopen after a failed IOReport delta, F-B09e, is the one to measure first).
- F-C15 duplicated CoreFoundation/IOKit externs across disk.rs, network.rs and ioreport.rs; F-C16 `PanelStrings` vs `PanelTexts` naming and test-only types in the app target: refactors, owner preference.
- F-A20 `WindowsSampler` has no `suspend_optional`: the Windows latency thread and ETW sessions keep running during a pause (predates this diff); tracked in the Windows parity spec.
- F-A02 relies on Foundation's treatment of dictionary keys under `.convertFromSnakeCase`; task T003 starts with a test.

## Diagnostics Coverage

| Source | Status | Notes |
|---|---|---|
| SonarLint | ran, exit 0 | Covered 4 files (yml, shell); `.rs`, `.swift`, `.h` have no SonarLint language here. Not a clean result for them. |
| TypeScript | ran, exit 0 | No TS/JS files in the change set. |
| IntelliJ | ran | About 140 files; no problems except 6 "Undefined parameter" warnings in `.github/workflows/macos.yml` (SHA-pinned actions the IDE cannot resolve; the Windows workflow uses the same parameters). Empty results for Rust and Swift do not prove those inspections ran. |

Files not covered by any source: all `.rs`, `.swift`, `.h` (compiler and clippy covered them in the orchestrator's run), plist, pbxproj, strings and PNG resources.

## Not Flagged

- pt-BR/en-US key sets identical (357 keys), no emoji or exclamation marks, no hard-coded user-visible text in Swift.
- ABI header and `repr(C)` structs unchanged; only additive JSON fields planned (T021).
- New dependencies: libc and mach2 only, both recorded in `licenses/README.md`; AppIcon and VitalisGlyphs recorded.
- Private APIs: absolute `dlopen` paths with null checks; every one reports unavailable on failure; ICMP parsing, SMART plug-in COM lifetime, SMC struct layout, CF ownership, FFI buffers checked without a defect.
- Packaging scripts: no unsafe shell handling beyond T025.
- Windows gates hold: 1 s interval, fixed 20..100 scale, 4 process rows; new panel sources are ignored by the Windows sampler.

## Dependencies & Execution Order

- T021 (Rust `connected` flag) before its Swift side; both go to workers that coordinate by file: the Rust worker adds the field, the Swift worker reads it.
- T002 and T026 touch the same file (`macos/mod.rs`); T005, T041, T042, T043 touch core tests; T001 and T040 touch Swift renderer tests. Each file goes to one worker.
- Docs tasks T007, T008, T030 to T039 run last-writer-safe: CHANGELOG.md, api.md and the ADRs are edited by the docs worker only.

## Progress Tracking

| Phase | Tasks | Done |
|---|---|---|
| 1: Medium | 8 | 0 |
| 2: Low, bugs and robustness | 18 | 0 |
| 3: Low, conventions and claims | 13 | 0 |
| 4: Tests | 5 | 0 |
| Total | 44 | 0 |

---

_Generated by /ks-codereview. Read-only review; nothing implemented. Next step: `/codeadvisor-dev:implement specs/codereview/codereview-vitalis-macos-app.md`_
