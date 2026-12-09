# Tasks: Code review — windows-temperature-fans-power

**Branch**: windows-popup-visual-parity **Context**: specs/windows-temperature-fans-power (owner request) **Target**: uncommitted working tree, 110 files (68 modified, 42 new) **Base**: main @ 5f4789f **Head**: 3fffd23 (plus uncommitted changes) **Reviewed**: 2026-12-08 **Status**: Fixes applied 2026-12-08 (owner request), pending the owner's review; hardware checks Not run ✅ cargo fmt/clippy/test, native build (1245 tests), round trip (75 checks) green

## Summary

Verdict: ship after fixes. The change does what the context asks in code: temperatures, fans, power by component and a measured total, per-disk temperature, the bundled PawnIO tier behind the elevated mode and the BUG-001 fix are all present, with tests, and the Rust and native gates are green. Hardware behaviour is Not run, and the report does not count that as a finding. One High item: a sensor-status change never rewrites `capabilities.json`, so Settings cannot show the real driver state in the elevated case. The Medium items are the unchecked launch of the elevated installer, a marker written over a foreign PawnIO, a processor source that never reports a failed read, a Super I/O scan that stops at the first unsupported chip, wasted work (GPU panel ENERGY, per-tick battery enumeration, 9 to 17 SMN calls per tick) and stale or overstated docs and licence records.

| Severity | Count |
|---|---|
| Critical | 0 |
| High | 1 |
| Medium | 12 |
| Low | 23 |
| Info | 1 |

Requirement fit:

| Criterion | Status | file:line |
|---|---|---|
| Temperature panel lists CPU, board, memory, ACPI zones with kinds and fans | Met | crates/vitalis-core/src/panel.rs:1326 |
| Power card with components and "Total (measured)" | Met | crates/vitalis-core/src/panel.rs:1494 |
| Unavailable data shows nothing or a reason, never a wrong number | Partial | crates/vitalis-sensors/src/windows/pawnio/amd_cpu.rs:111 (Tctl offset 0), hw_sensors.rs:278 |
| CPU, Disk and GPU panels show temperature and power | Met | panel.rs:330, :872, windows/mod.rs:353 |
| Disabled means free | Partial | planner.rs:161 (GPU ENERGY), windows/mod.rs:384 (RAPL on the baseline tick) |
| Strings in pt-BR and en-US, core returns codes | Met | native/windows/Strings/*/Panels.Misc.resw |
| Licences recorded for bundled dependencies | Partial | licenses/README.md:173 (stale), THIRD-PARTY-NOTICES.md:49 |
| BUG-001: elevated switch shows the real state | Met in code; hardware Not run | native/windows/Platform/ElevatedMode.cpp:207 |
| Tier B only behind the elevated mode, installer on enable | Partial | native/windows/Platform/SensorDriverInstall.cpp:95, :101 |

Not fully checked: SonarLint headless supports no Rust, C++ or PowerShell here and the IntelliJ source was not available, so no diagnostics source covered the 85 changed source files (see Diagnostics Coverage). The clones did not build or run anything; the orchestrator's own gates (cargo fmt, clippy, tests; MSVC build with 1225 native tests; round-trip script with 67 checks) were green before the review.

## Phase 1: Critical and High ⏳

- [ ] T001 [High] crates/vitalis-core/src/capabilities.rs:273 — make `changed_on` compare `ProbeResult.sensors`.
  - Problem: a change of only a sensor status does not count as a change, so the `sensors` object is never rewritten.
  - Why (trace): in an elevated process every Tier B source starts Closed and `status_of` gives None (hw_sensors.rs:217), so the object is left out; later `reprobe` (engine.rs:928-944) stores the new probe but `changed_on` ignores `sensors`, so the file keeps the old content. Settings reads the file (api.md:364), so the state line cannot show ok, driver_missing or driver_blocked.
  - Fix direction: add the comparison; add tests `changed_when_only_a_sensor_status_differs` (None vs Some(Ok), Some(DriverMissing) vs Some(Ok)) and a core test that a reprobe with a new sensor status rewrites the file.
  - Verify: `cargo test -p vitalis-core --locked`.

**Checkpoint**: ✋ Run the related specs, typecheck and lint for the changed files. Never the full suite.

## Phase 2: Medium ⏳

- [ ] T002 [Medium] crates/vitalis-core/src/planner.rs:161 — drop ENERGY from the GPU panel plan.
  - Problem: the GPU panel requests ENERGY but reads `GpuInfo.power_w` (panel.rs:580, filled under GPU_DETAIL), never `sample.energy`.
  - Why (trace): ENERGY opens the PDH query, enumerates batteries, may open the driver for RAPL and loads NVML each tick while the GPU panel is open (windows/mod.rs:373-436), for no output. AGENTS.md: lightness first, disabled means free.
  - Fix direction: remove the union and the comment at planner.rs:156; update crates/vitalis-core/tests/planner_matrix.rs (:88, :450-455, :1085-1100); fix the `ENERGY` doc in crates/vitalis-sensors/src/lib.rs:129 and the `ZoneKind::Cpu` doc (lib.rs:462, now also Windows Tctl/package); fix architecture.md, CHANGELOG.md:20 and the user guide where they say the GPU panel adds ENERGY.
  - Verify: `cargo test -p vitalis-core --test planner_matrix --locked`.
- [ ] T003 [Medium] crates/vitalis-sensors/src/windows/battery_rate.rs:91 — keep the battery device paths between ticks.
  - Problem: each ENERGY tick without PSYS runs a SetupAPI enumeration and opens, queries and closes each battery device.
  - Why (trace): windows/mod.rs:432 and :540 call `battery.sample()`; battery_rate.rs:95-105 enumerates every call; only "no battery" is remembered.
  - Fix direction: keep the paths after the first enumeration until `release` (or refresh on a slow interval).
  - Verify: unit test with a counting fake: two samples enumerate once.
- [ ] T004 [Medium] crates/vitalis-sensors/src/windows/pawnio/amd_cpu.rs:192 — read only the CCD slots that were valid.
  - Problem: each AMD temperature read issues one SMN call for every CCD slot of the layout (8 or 16), so the always-on tray `tmp` costs 9 to 17 driver calls per tick.
  - Why (trace): `read_locked` loops the full layout (amd_cpu.rs:192-200), each `read_smn` allocates three vectors (executor.rs:237-252) under the Access_PCI mutex; a slot with the valid bit clear is re-read each tick.
  - Fix direction: remember the valid slots on the first read and read only those; rescan on release. Fix ADR 0018 Decision 7 ("one module call per tick", adr/0018-windows-hardware-sensors.md:54) to the real count.
  - Verify: fake-module test: the second read logs fewer `ioctl_read_smn` calls than the first.
- [ ] T005 [Medium] crates/vitalis-sensors/src/windows/hw_sensors.rs:278 — a failed Tctl or package read must fail the processor source.
  - Problem: `amd_cpu.rs:206-217` and `intel_cpu.rs:142-150` turn every PawnError into None, so `TierBSource::fail` is never reached and the probe reports ok with no value.
  - Why (trace): read_cpu (hw_sensors.rs:279, :293) only copies values; statuses() (L419-423) reports Ok; contracts.md:146 requires an unavailable reading until release after a failed execute. Board and memory already do it (L339, L383).
  - Fix direction: return the PawnError for the Tctl, package and RAPL-unit calls and call `self.cpu.fail(error.status())`; keep None only for an absent CCD.
  - Verify: Rust test with a fake module whose `ioctl_read_smn` fails: `statuses().cpu_temperature` is not Ok.
- [ ] T006 [Medium] crates/vitalis-sensors/src/windows/pawnio/superio_ite.rs:169 — keep scanning after an unsupported slot.
  - Problem: `detect` aborts on the first slot whose chip is unsupported, so an ITE chip on slot 0x4E is never probed on a board with another Super I/O on 0x2E.
  - Why (trace): `probe_slot(...)?` (L167-173); `identify` returns Unsupported (L258) or NotFound (L264-266).
  - Fix direction: remember the first error, continue to the next slot, return the first supported chip.
  - Verify: test with a fake that answers an unknown id on slot 0 and an ITE id on slot 1.
- [ ] T007 [Medium] native/windows/Platform/SensorDriverInstall.cpp:95 — write the ownership marker only when no PawnIO existed before the run.
  - Problem: the marker is written after any successful installer run, including an upgrade of an older foreign PawnIO, so the uninstaller then removes a driver another tool installed (architecture.md:218 says Vitalis never does).
  - Why (trace): :95-98 treats only 2.2.0 or later as present, :101 runs the installer, :110 writes the marker on exit 0 or 3010; :116-118 substitutes "2.2.0" when the version cannot be read after the run and logs "installed".
  - Fix direction: record whether a PawnIO uninstall entry existed before the run, write the marker only when none did, and require the version to read back before the marker and the log line.
  - Verify: test in native/windows/Tests/sensor_driver_install_tests.cpp with a fake registry reporting 2.1.0 before the run: no marker (this also adds the missing `markerWrites == 0` case).
- [ ] T008 [Medium] native/windows/Platform/SensorDriverInstall.cpp:101 — check the installer before launching it elevated.
  - Problem: `pawnio\PawnIO_setup.exe` is launched elevated with no SHA-256 or Authenticode check at run time; the install folder is user-writable.
  - Why (trace): ElevatedTask.cpp:96 builds the path, :111 calls EnsureSensorDriver, SensorDriverInstall.cpp:101 runs CreateProcessW at :169; only the Rust blobs are hash-checked (executor.rs:277). The shipped installer is validly signed and pinned today; the gap is the missing check at launch.
  - Fix direction: compare the installer's SHA-256 with a compiled constant (kept in step with SHA256SUMS by a test) and verify the signature with WinVerifyTrust immediately before CreateProcessW; refuse with a log line otherwise. Pass `%SystemRoot%\System32` as the current directory (F-A02). Add an `## Amendment` to ADR 0010 and the contract line, and state the TOCTOU residue between the check and the launch.
  - Verify: test with a fake runner and a tampered file: refused, no run, no marker.
- [ ] T009 [Medium] api.md:330 — update the consumer reference.
  - Problem: api.md says there is no `fan_<n>` and no power entries on Windows and omits `kind`, `sum`, `power_total`, `power_system`, the `needs_elevation` hero reason, the per-disk `temp_text` rule and the `sensors` object of `vt_capabilities` (lines 364 and 525).
  - Why (trace): panel.rs:1297-1322, :1417-1545 and capabilities.rs:155-170 emit them.
  - Fix direction: update the panel JSON paragraph and the `vt_capabilities` section.
- [ ] T010 [Medium] crates/vitalis-sensors/src/windows/hw_sensors.rs:463 — stop the `HwSensors` tests from taking the real `Global\Access_*` mutexes.
  - Problem: with elevation on, the tests take the shared named mutexes; a running vendor tool holding one makes the tests fail (it already did on the development machine until `HwMutex::open` was hardened).
  - Fix direction: make the mutex source injectable like the opener (fake can be busy) or use `Local\` names under cfg(test); drop `serial()`. Then add the untested branches (F-B14): busy mutex keeps the last value for three ticks and the fourth gives None; a failing chip read leaves the source Unavailable(NoSensor) until release; release drops the kept reading.
- [ ] T011 [Medium] specs and ADR claims — remove or substantiate every "verified" and measured statement.
  - Problem: crates/vitalis-sensors/src/windows/pawnio/spd5118.rs:5 says "confirmed on hardware (spike S-1)"; adr/0018-windows-hardware-sensors.md:15, :21, :84-87, spec.md:18-21 and :29, architecture.md:74, contracts.md:178 and energy.rs:516 state measured values and "checked by the spike", but the spike was not run and no validation record exists.
  - Why (trace): AGENTS.md Claims; specs/windows-temperature-fans-power/validation/sensors-spike.md says nothing ran.
  - Fix direction: reword to "to be confirmed on hardware (plan T006, Not run)" and move the spike items to Intended; for the 2026-12-08 probe numbers either add a validation record (machine, date, method, output) or word them as "seen in a probe, no validation record yet".
- [ ] T012 [Medium] licenses/README.md:173 — bring the licence records to the real packaging state.
  - Problem: licenses/README.md:173 and :186 and THIRD-PARTY-NOTICES.md:49 and :56-57 say build-app.ps1 has no PawnIO step; it has (build-app.ps1:110, :180, :216-231). THIRD-PARTY-NOTICES.md:46-47 keeps an open point that licenses/README.md:152 and `PawnIO-README-license-notice.txt` already close, and :53 leaves the module copyright open.
  - Fix direction: update Status and Redistribution (files ship under `pawnio\`, including `pawnio\licenses`), close the exception-text open point, list `PawnIO-README-license-notice.txt` in THIRD-PARTY-NOTICES, and read the module copyright from the release or keep the open item visible.
- [ ] T013 [Medium] README.md:77 — correct the product claims.
  - Problem: README.md:77 says Vitalis does not install a driver or a service and :32 says the elevated mode is needed only for the Network per-process list; both are false now. packaging/windows/README.md:36-37 and :101-108 omit `pawnio\`.
  - Fix direction: "Vitalis installs no service; the elevated mode can install one read-only sensor driver (PawnIO)"; add the sensor readings at :32; add `pawnio\` to the packaging README.

**Checkpoint**: ✋ Run the related specs only: `cargo test -p vitalis-core --locked`, `cargo test -p vitalis-sensors --locked`, then the native build and tests.

## Phase 3: Low and conventions ⏳

- [ ] T014 [Low] crates/vitalis-sensors/src/windows/mod.rs:384 — decide the RAPL fallback only after the meter produced a reading.
  - Why (trace): the first meter reading returns None (energy.rs:240-247, :271-289), so `want_rapl` is true and an elevated process opens the PawnIO processor source for one tick whenever the CPU or Temperature panel opens, even when the meter lists the package (hw_sensors.rs:272, mod.rs:388).
  - Fix direction: extract a pure gate function (`meter_has_package`, `want_rapl`, `want_thermal`), test its truth table, skip the fallback on the baseline tick.
- [ ] T015 [Low] crates/vitalis-sensors/src/windows/mod.rs:810 — the tests `energy_is_read_only_while_it_is_requested` and `suspend_optional_releases_the_energy_query` (mod.rs:819, :832) run the real PDH query, battery enumeration and `nvml.dll`; mark them `#[ignore]` live tests or inject fakes.
- [ ] T016 [Low] crates/vitalis-sensors/src/windows/hw_sensors.rs:143 — a failed hardware-mutex open is cached for the process and treated as busy while the probe reports ok (hwmutex.rs:33-52): report an unavailable status and retry after release.
- [ ] T017 [Low] crates/vitalis-sensors/src/windows/pawnio/spd5118.rs:80 — an empty hub set (DDR4, laptops) reports ok and keeps the source open with two port-select calls per MEM_TEMP tick: return NoSensor for an empty set, as the board path does (superio_ite.rs:265).
- [ ] T018 [Low] crates/vitalis-sensors/src/windows/pawnio/amd_cpu.rs:111 — `family_tctl_offset` always returns 0, so Tctl of family 17h X-series and Threadripper reads 10 to 27 degrees high while contracts.md:174 says to subtract the k10temp offset: report Tctl unavailable for a family 17h model with an unknown offset, or amend contracts.md and ADR 0018 and the test.
- [ ] T019 [Low] crates/vitalis-sensors/src/windows/pawnio/amd_cpu.rs:246 — RAPL counter state survives ticks where power is not wanted, so the first read after a gap averages over the gap and a gap longer than one 32-bit wrap gives a wrong wattage: reset `last` on a tick without power, or drop samples above a bound (same in intel_cpu.rs:84-138).
- [ ] T020 [Low] crates/vitalis-sensors/src/windows/hw_sensors.rs:433 — `statuses()` hard-codes `power: None` and `gpu_power: None` though contracts.md:113-119 lists both: fill them from the Tier A readings or amend contracts.md and the test (windows/mod.rs:873-882) together; also unelevated FANS and MEM_TEMP return Reason::NoSensor (mod.rs:409-415) while the probe says needs_elevation.
- [ ] T021 [Low] crates/vitalis-sensors/src/windows/nvml.rs:96 — `NvmlPower` has no Drop, so an open session is unloaded without `nvmlShutdown` (Core::close_now never calls suspend_optional): add `impl Drop` calling `release()`.
- [ ] T022 [Low] crates/vitalis-sensors/src/windows/disk_health.rs:163 — with only DISK_TEMP on, the kept disk list changes only on the 10-minute health read and a failed temperature query is remembered until the table changes; the planner turns both bits on together, so the lag is real: document it (ADR 0017 amendment) or re-check the table each temperature tick, and fix the comments at :186-190.
- [ ] T023 [Low] crates/vitalis-sensors/src/windows/pawnio/executor.rs:285 — `encode_input` accepts NUL via `is_ascii()`: accept only 0x21–0x7E and check the allow-list; test with `"ioctl_read_msr\0x"`.
- [ ] T024 [Low] crates/vitalis-sensors/src/windows/pawnio/modules.rs:108 — `open()` reads the blob with no size cap and opens the device before the hash check (hash at executor.rs:277): bound the length and verify the hash before `WinDevice::open()`. Also reword the comment at modules.rs:6 ("decoded at compile time from SHA256SUMS" is wrong: the constants are literals and a test checks them).
- [ ] T025 [Low] crates/vitalis-sensors/src/windows/pawnio/mod.rs:31 — the driver opens on the process token alone, not on the elevated-mode switch (windows/mod.rs:552-557, hw_sensors.rs:254): document in ADR 0018 Decision 1 that an elevated process counts as the mode, or pass the mode in.
- [ ] T026 [Low] packaging/windows/build-app.ps1:224 — copied files under `pawnio\modules` and `pawnio\licenses` are not checked against SHA256SUMS and the dist copies are not re-hashed: fail on an unlisted file and hash the dist copies.
- [ ] T027 [Low] packaging/windows/Uninstall-Vitalis.ps1:375 — the PawnIO uninstall step: check elevation first (warn and keep the marker when not elevated; `Start-Process` of a `requireAdministrator` binary raises a UAC prompt, header lines 15 and 359-361 say it does not); remove only the marker value (:389 deletes the whole `HKLM\SOFTWARE\Vitalis` key) and delete the key only when empty; treat exit 3010 like 0 with a reboot note (the install side does, SensorDriverInstall.h:19); pass the `schtasks.exe` arguments as an array instead of interpolating `$Name` into a `-Command` string (:196-202). Extend `Test-InstallRoundTrip.ps1`.
- [ ] T028 [Low] tools/windows/validate/Run-SensorSpike.ps1:37 — add `--locked` to `cargo build`, check `$LASTEXITCODE` before printing "Done", reword the header ("writes nothing else": the template writes LDN, slot and port selects), use a repo-relative module path, print only that the task exists in `task_user` (sensors_spike.rs:455-481), and add the default output file to .gitignore (no personal path or identity in a record).
- [ ] T029 [Low] AGENTS.md:45 — "read-only use" overstates: ADR 0018 allows the index, bank and configuration-key writes and the SMBus command phase that reading requires (adr/0018:41-42). Reword in AGENTS.md:45, docs/user-guide.md:188 and CHANGELOG.md:23 to "reads, plus the index and select writes that reading needs".
- [ ] T030 [Low] adr/0010-optional-elevated-mode.md:68 — the original "needs no service and no driver" and ADR 0011:80 and ADR 0002:22 contradict ADR 0018: extend the ADR 0010 amendment to name the Consequences line and add a short `## Amendment 2026-12-08` to ADR 0011 and ADR 0002 pointing to ADR 0010 and 0018. Do not rewrite original text.
- [ ] T031 [Low] docs/user-guide.md:133 — says each zone shows the sensor's own name as secondary text, but no sensor row draws secondary text now (TemperaturePanelContent.cpp:43-46, test panel_dynamic_rows_tests.cpp:260): remove the sentence; CHANGELOG.md removed the bullet, so add one line under Changed that the Temperature rows no longer show the sensor id (the earlier entry came from commit 6e851f4).
- [ ] T032 [Low] crates/vitalis-core/src/frame.rs:652 — `tmp.max` now records `cpu_c` when present, so one stored series has two meanings by platform and elevation: keep the key and document the Windows rule at the series definition in catalog.rs and the history docs.
- [ ] T033 [Low] native/windows/third_party/pawnio/README.md:5 — the table omits `licenses/PawnIO-README-license-notice.txt` (pinned in SHA256SUMS, cited at licenses/README.md:170), and the module COPYING source is "master at download time" there but "the release tag above" in licenses/README.md:183: add the row and use one reference in both.
- [ ] T034 [Low] native/windows/Vitalis/Panels/TemperaturePanelContent.cpp:17 — a zone row without a label has an empty label (the core sends none for an unnamed ACPI zone, panel.rs:1362-1367) and no test covers it: choose a localized fallback label and add a test with an entry that has no label.
- [ ] T035 [Low] native/windows/Vitalis/Panels/CodedPanelContent.cpp:28 — duplicates the card geometry of ModulePanelContent.cpp (:48, :82, :89), and `SensorStateTextId` (VitalisSettings/GeneralPage.xaml.cpp:91-115) repeats the keys of `SensorStateKey` (Platform/GeneralPageModel.cpp:128) with no test tying them: move the geometry helpers to `Vitalis/Panels/PanelGeometry.h` and test them; add a test that every `SensorStateKey` has an id.
- [ ] T036 [Low] specs/windows-temperature-fans-power/validation/windows-checklist.md — plan.md:174 ticks T043 with a look at the rendered PNGs but the checklist has no entry: add it as Partial (fixtures only, date, machine) and keep hardware items Not run.

**Checkpoint**: ✋ Run the related specs only.

## Phase 4: Tests and docs ⏳

Tests belong to the tasks above (T001, T003, T004, T005, T006, T007, T008, T010, T014, T017, T023, T034, T035). Docs belong to T002, T009, T011 to T013, T029 to T033.

## Needs Verification

- F-C07: GPL-2.0 (installer) and LGPL-2.1 (modules) redistribution needs a stated source route (written offer or link) in `licenses/`; this is the owner's legal decision. No task.
- F-C15: whether `Start-Process` of the PawnIO uninstaller raises a UAC prompt from a non-elevated uninstall (T027 acts on the safe side); needs a hands-on run.
- F-C19 (Info): `PanelText::kind` is parsed but no shell code reads it (native/windows/Platform/CoreJson.cpp:444); use it or remove it when convenient.
- SensorDriverInstall.cpp:186-189 kills only the parent installer process on timeout; installer children and the marker registry view need hardware checks.
- ElevatedMode.cpp:223-226: a bare owner name that resolves to a different same-named account skips the fallback; low, hardware-dependent.
- F-A03 is covered by T025 as a documentation decision; confirm with the owner that an elevated process counts as the mode.

## Diagnostics Coverage

| Source | Status (ran, failed or skipped) | Notes |
|---|---|---|
| SonarLint | skipped | The headless collector enables only JS, TS, CSS, HTML, YAML, JSON, Docker and secrets; the 85 changed source files (.rs, .cpp, .h, .ps1, .toml, .resw) were passed and it printed "nothing to analyze". |
| TypeScript | skipped | Not applicable: no TypeScript in the change. |
| IntelliJ | skipped | `mcp__idea__get_file_problems` was not available in the session. |

Files not covered by any source: every changed non-Markdown source file (85 files); binaries (.exe, .bin), .txt and SHA256SUMS were skipped by design. The cargo clippy (`-D warnings`) and MSVC /W4 gates of the project ran green before this review.

## Not Flagged

- BUG-001 SID resolution: resolver first, name/SID fallback only on failure, empty identities never match.
- PawnIO executor and hwmutex unsafe blocks and the module hash gate (single read, one buffer, no TOCTOU); module names are constants.
- `LoadLibraryExW` with `LOAD_LIBRARY_SEARCH_SYSTEM32` for nvml.dll; PDH, battery and NVML unit math and battery sign.
- capabilities.rs serializer, planner source sets, panel.rs power and zone code; no ABI struct changed (include/vitalis_core.h needs no change).
- pt-BR and en-US resw files: identical key sets, no empty values, no hard-coded user-visible strings.
- SHA256SUMS: all nine lines match the files and the five constants in modules.rs; PawnIO_setup.exe Authenticode is valid.
- ADR 0010 diff only adds lines at the end; the design package and generated files are untouched; no new network code, thread or timer in the core; no new crate (only a `windows-sys` feature).

## Dependencies & Execution Order

- T001, T002 touch vitalis-core; T003 to T006, T010, T014 to T025 touch vitalis-sensors. T004, T005, T010, T016, T019, T020 share hw_sensors.rs, amd_cpu.rs and intel_cpu.rs and should go to one worker.
- T007 and T008 share SensorDriverInstall.cpp and its tests; T008 adds a hash constant that a test ties to SHA256SUMS.
- T011, T012, T013, T029 to T033 and T036 are documentation and can run in parallel with the code tasks, except that T004 and T002 change numbers and statements the docs repeat.
- T027 extends `Test-InstallRoundTrip.ps1` and must run after T026 touches the same packaging folder (different files, no ordering needed).

## Progress Tracking

| Phase | Tasks | Done |
|---|---|---|
| 1: Critical and High | 1 | 0 |
| 2: Medium | 12 | 0 |
| 3: Low and conventions | 23 | 0 |
| Total | 36 | 0 |

---

_Generated by /ks-codereview. Read-only review; nothing implemented. Next step: `/codeadvisor-dev:implement specs/codereview/codereview-windows-temperature-fans-power.md`_
