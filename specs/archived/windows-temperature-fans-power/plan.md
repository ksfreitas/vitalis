# Tasks: Windows temperature, fans and power

**Branch**: `windows-popup-visual-parity` **Specs**: [spec.md](spec.md) **Architecture**: [architecture.md](architecture.md) **Contracts**: [contracts.md](contracts.md) **Status**: Implemented and archived 2026-12-08; hardware validation Pass (T006, T023, T049, T063 done by the owner)

Rules for every task:

- **Test first.** Write each test before the code it checks and see it fail first (AGENTS.md).
- **Comments and docs** are en-US.
- **Strings.** Every user-visible string goes into both `native/windows/Strings/pt-BR` and `native/windows/Strings/en-US`.
- **Not edited:** the design package `design/vitalis-design-system/` and `Cargo.lock` (Cargo updates it).
- **Commits.** No commit unless the owner asks.

Story tags:

- US1: processor temperature.
- US2: Temperature panel like macOS.
- US3: disk and network rows.
- US4: power by component.
- US5: reasons, Settings and driver install.
- US6: elevated switch (BUG-001).

## Phase 1: Setup ⏳ (~3h)

Records required before any driver or vendor-library code (AGENTS.md, FR-005a), the spike, and the vendored files.

- [x] T001 [P] Write `adr/0018-windows-hardware-sensors.md`. It covers the two tiers, the read-only PawnIO use behind the elevated mode, the allowed module functions (contracts.md table), the shared mutexes, NVML loaded from the display driver, and the Energy Meter counters. It amends architecture decision Q2 by reference.
- [x] T002 [P] Add `## Amendment 2026-12-08: sensor driver step` to `adr/0010-optional-elevated-mode.md`. It describes the `EnsureSensorDriver` step, its log lines, the HKLM marker, the failure that does not change the exit code, and that disabling keeps the driver. The original text stays.
- [x] T003 [P] Update `AGENTS.md`:
  - "No elevation by default, no drivers" now allows only the read-only PawnIO driver of ADR 0018, inside the elevated mode;
  - the open-source rule names NVML as a driver-supplied library that is loaded, not shipped;
  - the project map lists `native/windows/third_party/`.
- [x] T004 Write the spike tool `crates/vitalis-sensors/examples/sensors_spike.rs`, Windows only, which needs elevation. It reads and prints, and writes nothing:
  - opens `\\?\GLOBALROOT\Device\PawnIO`;
  - loads a module from a path argument with IOCTL `0xA1B22084`;
  - runs `ioctl_read_smn` 0x59800 with IOCTL `0xA1B22104`;
  - prints CPUID family and model;
  - selects LpcIO slots 0 and 1 and prints the chip IDs (register 0x20) and the module's function list, if the module exposes one;
  - prints the SPD5118 word 0x31 at 0x50 to 0x57 through SmbusPIIX4;
  - prints `IPrincipal::get_UserId` for `\Vitalis\Vitalis`.
- [x] T005 Download into a new empty temp folder the PawnIO.Modules signed release that contains `AMDFamily17`, `IntelMSR`, `LpcIO`, `SmbusPIIX4` and `SmbusI801`, and the `PawnIO_setup.exe` 2.2.0 release. Record URLs and SHA-256. Copy the files into `native/windows/third_party/pawnio/`, with `SHA256SUMS`, `COPYING` texts (GPL-2.0 with the exception, LGPL-2.1) and a `README.md` with provenance.
- [x] T006 Run the spike elevated on KSDESK (`Start-Process -Verb RunAs`; the owner accepts UAC). Record every answer of the architecture's Open Questions 1 to 7 in `specs/archived/windows-temperature-fans-power/validation/sensors-spike.md`. Correct `contracts.md` where a value differs. If LpcIO lacks environment-base port I/O, mark Phase 9's board tasks as dropped and tell the owner. Pass: the UAC prompt of the spike was cancelled on 2026-12-08; the owner then ran `tools\windows\validate\Run-SensorSpike.ps1` elevated (validation/sensors-spike.md).
- [x] T007 [P] Add the licence and provenance entries to `licenses/README.md` (PawnIO driver and installer, PawnIO.Modules, NVML not shipped, the register knowledge from LibreHardwareMonitor MPL-2.0 and Linux k10temp, it87 and spd5118), and the shipped notices to `THIRD-PARTY-NOTICES.md`.

**Checkpoint**: ✋ Policy recorded, spike answered, vendored files pinned.

## Phase 2: Foundational ⏳ (~5h)

⚠️ CRITICAL: blocks everything below

- [x] T008 Write failing tests in `crates/vitalis-sensors/src/lib.rs` (or `tests/`) for the new types:
  - `ZoneKind`;
  - `ThermalReading.zone_kinds` and `cpu_c`;
  - `DiskTemp`;
  - `Sample.disk_temps` defaults (empty, None).
- [x] T009 Add `ZoneKind`, `ThermalReading.zone_kinds`, `ThermalReading.cpu_c`, `DiskTemp` and `Sample.disk_temps` to `crates/vitalis-sensors/src/lib.rs` (contracts.md). Update every constructor in `src/windows/*` and `src/macos/*`: macOS fills `zone_kinds` (Cpu for PMU tdie, CpuDie for pACC/eACC, Other otherwise) with `cpu_c` None.
- [x] T010 Extend the fake sampler `crates/vitalis-sensors/src/fake.rs`: `script_zone_kinds`, `script_cpu_c`, `script_disk_temps` and `script_energy` with Windows ids.
- [x] T011 Write failing core tests in `crates/vitalis-core/tests/panel_details.rs` and a frame test:
  - `tmp` uses `cpu_c` when present and `hottest_c` otherwise;
  - the `tmp.max` series follows it;
  - zone entries carry `kind`;
  - a reading with mismatched vector lengths is dropped.
- [x] T012 Implement the `cpu_c` preference in `crates/vitalis-core/src/frame.rs`, plus zone `kind` and the length check in `crates/vitalis-core/src/panel.rs`.
- [x] T013 Write failing tests for `crates/vitalis-core/src/capabilities.rs`: the `sensors` object with the codes of contracts.md, and absent keys on macOS.
- [x] T014 Add the `ProbeResult` fields for the sensor statuses in `crates/vitalis-sensors/src/lib.rs`, and the `sensors` object in `crates/vitalis-core/src/capabilities.rs`.
- [x] T015 Write failing tests for `crates/vitalis-sensors/src/windows/pawnio/executor.rs`:
  - name padding to 32 bytes;
  - input and output u64 marshalling;
  - error mapping (access denied, not found, load refused) to status codes;
  - blob hash mismatch is refused.

  Use a fake `DeviceIo` trait.
- [x] T016 Implement `crates/vitalis-sensors/src/windows/pawnio/{mod.rs,executor.rs}`:
  - the `PawnExecutor` trait;
  - the `DeviceIoControl` back end with the IOCTL codes confirmed in T006;
  - the module hash constants from `third_party/pawnio/SHA256SUMS`;
  - the token elevation gate, reusing `is_elevated` from `net_processes.rs` by moving it to a shared helper;
  - the `Closed`, `Open` and `Unavailable(code)` states.
- [x] T017 [P] Implement and test `crates/vitalis-sensors/src/windows/pawnio/hwmutex.rs`: open or create the three global mutexes, 10 ms wait, a guard that releases on drop, and the timeout result. Test with a second holder thread in the test only.
- [x] T018 Write failing tests in `native/windows/Tests/` for a dynamic-row spec in `Platform/PanelRules.*`: a key prefix plus a row cap gives rows in JSON order. Parse `kind` and `sum` in `Platform/CoreJson.*`.
- [x] T019 Implement the dynamic-row path in `native/windows/Platform/PanelRules.*`, `Platform/CoreJson.*` and `native/windows/Vitalis/Panels/ModulePanelContent.*` (row cap, scroll per ADR 0016).
- [x] T020 Write failing tests, then implement `native/windows/Platform/SensorNames.h/.cpp`. It maps raw ids (contracts.md) to a string key and number: `amd:ccd2` to (`panel.tmp.zone.ccd`, 2), `ite:8689:temp3` to (`panel.tmp.zone.board`, 3), `spd:51` to (`panel.tmp.zone.memory`, n), `cpu:package`, `cpu:cores`, `cpu:dram`, `gpu:<i>`, ACPI names, and an unknown id to the raw name.

**Checkpoint**: ✋ Foundation ready. Model, core semantics, executor, mutexes and shell dynamic rows build and pass tests.

## Phase 3: Elevated switch, BUG-001 (US6) ⏳ (~1.5h)

**Goal**: the Settings switch and the resident log read "on" while the task exists. **Independent Test**: reopen Settings on KSDESK with the mode on.

- [x] T021 [US6] Add failing cases to `native/windows/Tests/elevated_request_tests.cpp`:
  - bare owner `cassio` with SAM name `DESK\cassio`;
  - owner resolving to the user's SID;
  - owner resolving to another SID;
  - resolver failure with a matching SAM name;
  - resolver failure with no match.
- [x] T022 [US6] Add an injectable `IAccountResolver` (`LookupAccountNameW`, then a SID string) to `native/windows/Platform/ElevatedMode.h/.cpp`, and change `QueryElevationState` per contracts.md "BUG-001: identity check". Keep the production overload wiring the real resolver.
- [x] T023 [US6] Build Release, start the elevated resident through the task on KSDESK and check that `vitalis.log` shows "elevated mode: logon task present". Record the result in `validation/windows-checklist.md` (the Settings switch is an owner check). Pass: hardware check, recorded as Pass in `validation/windows-checklist.md`.

**Checkpoint**: ✋ BUG-001 fixed and testable on its own.

## Phase 4: Power by component, no driver (US4) ⏳ 🎯 MVP (~5h)

**Goal**: Power card data and the CPU and GPU power rows for every user. **Independent Test**: `cargo test` plus `Vitalis.exe --render-panel tmp` and `--render-panel cpu` on KSDESK.

- [x] T024 [P] [US4] Write failing tests for `crates/vitalis-sensors/src/windows/energy.rs` with a fake PDH reader:
  - instance mapping (`rapl_package0_pkg` gives `cpu:package`, the core instances sum to `cpu:cores`, `*_dram` gives `cpu:dram`, `*_psys` gives system);
  - the pWh-to-W math;
  - no value on the first sample;
  - a negative delta is dropped.
- [x] T025 [US4] Implement `crates/vitalis-sensors/src/windows/energy.rs`: a PDH query with `PdhAddEnglishCounterW("\\Energy Meter(*)\\Energy")`, open and release by the ENERGY bit.
- [x] T026 [P] [US4] Write failing tests, then implement `crates/vitalis-sensors/src/windows/battery_rate.rs`. It reads `IOCTL_BATTERY_QUERY_STATUS` through a fake device trait: negative mW gives `system_w`; charging, unknown or relative rates give None; no battery gives None.
- [x] T027 [P] [US4] Write failing tests for `crates/vitalis-sensors/src/windows/nvml.rs` with a fake NVML function table: init failure kept until release, mW to W, PCI match to an adapter, missing DLL.
- [x] T028 [US4] Implement `crates/vitalis-sensors/src/windows/nvml.rs` with `LoadLibraryExW(LOAD_LIBRARY_SEARCH_SYSTEM32)` and the symbol list of architecture Decision 3. Add the PCI address per adapter (`KMTQAITYPE_ADAPTERADDRESS`) in `crates/vitalis-sensors/src/windows/gpu.rs` and fill `GpuInfo.power_w`.
- [x] T029 [US4] Compose energy, battery and NVML in `crates/vitalis-sensors/src/windows/mod.rs`:
  - ENERGY gives `EnergyReading`, where PSYS wins over the battery for `system_w`;
  - ENERGY or GPU_DETAIL gives NVML;
  - release on the bit off and in `suspend_optional`.

  Add sampler tests in the existing `mod.rs` test module.

  Note: Tier B wiring in `windows/hw_sensors.rs`; the probe does not open the driver, so `ProbeResult.sensors` for Tier B stays NeedsElevation/None until a tick opens a source; Settings reads it at page load.
- [x] T030 [US4] Write failing planner tests in `crates/vitalis-core/tests/planner_matrix.rs`: the GPU panel adds ENERGY, the Temperature panel adds MEM_TEMP, and `tmp` alone stays THERMAL only.
- [x] T031 [US4] Implement the planner changes in `crates/vitalis-core/src/planner.rs`.
- [x] T032 [US4] Write failing core tests in `crates/vitalis-core/tests/panel_details.rs`:
  - Windows power ids are ordered largest first;
  - `power_total` with `sum: true` appears only with two or more measured parts and leaves cores out;
  - `power_system` comes from `system_w`;
  - the CPU panel `power` is `cpu:package`;
  - the GPU `power_text` is filled;
  - the existing macOS power tests stay unchanged.
- [x] T033 [US4] Implement the power rules in `crates/vitalis-core/src/panel.rs` (`processor_watts` gains `cpu:package`; Windows `power_total` rule).
- [x] T034 [US4] Add a `power` row to `native/windows/Vitalis/Panels/CpuPanelContent.cpp` and its spec, with the strings `panel.number.power` in pt-BR ("Energia") and en-US ("Power"), and a test in `native/windows/Tests/`.

**Checkpoint**: ✋ Power data flows; CPU and GPU power rows visible.

## Phase 5: Per-disk temperature (US3) ⏳ (~2.5h)

**Goal**: a temperature row for every disk that reports one. **Independent Test**: the Disk panel on KSDESK shows the NVMe temperature and no row for the RAID array.

- [x] T035 [US3] Add failing cases to the `FakeDisks` tests in `crates/vitalis-sensors/src/windows/disk_health.rs`: temperatures for two disks, error 1117 skipped until the table changes, and a RAID disk with no value.
- [x] T036 [US3] Implement the per-disk temperature in `crates/vitalis-sensors/src/windows/disk_health.rs`. It fills `Sample.disk_temps` and keeps `disk_temp_c` for the system disk. Wire it in `windows/mod.rs`.
- [x] T037 [US3] Write failing tests in `crates/vitalis-core/tests/panel_details.rs`: each `disks[]` entry's `temp_text` is matched by `physical_disk`, and is absent without a reading.
- [x] T038 [US3] Implement it in `crates/vitalis-core/src/panel.rs` (`disk_entry`). Update `native/windows/Vitalis/Panels/DiskPanelContent.cpp` and `Platform/PanelRules.cpp` (`DiskNumberEntries`) so the selected disk's temperature row uses its own `temp_text`. Add tests in `native/windows/Tests/panel_disk_network_tests.cpp`.
- [x] T039 [US3] Add a test in `native/windows/Tests/panel_disk_network_tests.cpp` that the Network panel shows no temperature row on Windows, where no source exists (FR-006).

**Checkpoint**: ✋ Disk temperatures per disk.

## Phase 6: Temperature panel like macOS (US2, shell) ⏳ (~4h)

**Goal**: the hero, history, zone card (14 rows, scroll), Fans card (4) and Power card (8). **Independent Test**: `Vitalis.exe --render-panel tmp`, with fake JSON in tests and the real panel on KSDESK, looked at by eye.

- [x] T040 [US2] Write failing tests in `native/windows/Tests/` for the Temperature panel layout from JSON:
  - zone rows with the friendly label plus the raw name as secondary text;
  - the Fans card only with `fan_` keys;
  - the Power card only with `power_` keys, shown even when the hero is unavailable;
  - "Total (measured)" when `sum` is true;
  - the row caps.
- [x] T041 [US2] Rewrite `native/windows/Vitalis/Panels/TemperaturePanelContent.cpp` on the dynamic-row path, with the card titles and order as in `native/macos/Vitalis/PopoverPanels/TemperaturePanelView.swift`. Remove the `zone_0..7` static spec and the `panel.tmp.zone_1..8` strings (`Platform/PanelWording.*`, `Strings/*/Panels.Misc.resw`, `native/windows/Tests/panel_wording_tests.cpp`).
- [x] T042 [US2] Add the strings to `native/windows/Strings/pt-BR` and `en-US` (`Panels.Misc.resw`, `Panels.resw`):
  - `panel.tmp.fans` "Ventoinhas"/"Fans";
  - `panel.tmp.power` "Energia"/"Power";
  - `panel.tmp.fan` "Ventoinha {0}"/"Fan {0}";
  - `panel.tmp.zone.cpu` "Processador"/"Processor";
  - `panel.tmp.zone.ccd` "Processador, CCD {0}"/"Processor, CCD {0}";
  - `panel.tmp.zone.board` "Placa-mãe, sensor {0}"/"Motherboard, sensor {0}";
  - `panel.tmp.zone.memory` "Memória, módulo {0}"/"Memory, module {0}";
  - `panel.tmp.power.package` "Processador"/"Processor";
  - `panel.tmp.power.cores` "Núcleos do processador"/"Processor cores";
  - `panel.tmp.power.dram` "Memória"/"Memory";
  - `panel.tmp.power.gpu` "GPU {0}";
  - `panel.tmp.power.total_measured` "Total (medido)"/"Total (measured)";
  - `panel.tmp.power.system` "Sistema"/"System".

  Also add the UI Automation names. Run the strings parity test `tools/tests/`.
- [x] T043 [US2] Build Release and render `Vitalis.exe --render-panel tmp` on KSDESK. Look at the PNG: Power card with package, cores, GPU and total. Record it in `validation/windows-checklist.md`. Rendered with fixtures, looked at the PNGs on 2026-12-08; hardware values Pass (validation/windows-checklist.md).

**Checkpoint**: ✋ Panel layout matches macOS with the Tier A data.

## Phase 7: Processor temperature, PawnIO (US1) ⏳ (~4h)

**Goal**: `tmp` and the CPU panel show Tctl, and the zones list the CCDs, in the elevated mode. **Independent Test**: the elevated resident on KSDESK, tray `tmp` and the Temperature panel.

- [x] T044 [P] [US1] Write failing tests for `crates/vitalis-sensors/src/windows/pawnio/amd_cpu.rs` with a fake executor:
  - Tctl vectors (plain, bit 19, TJ_SEL 0b11);
  - the family 17h offsets;
  - the CCD base per family and model table;
  - the CCD valid bit;
  - an unknown model gives Tctl only;
  - a mutex timeout keeps the last value for 3 ticks.
- [x] T045 [US1] Implement `crates/vitalis-sensors/src/windows/pawnio/amd_cpu.rs` (SMN under `Access_PCI`; RAPL MSR fallback for package and cores when EMI has no channel).
- [x] T046 [P] [US1] Write failing tests, then implement `crates/vitalis-sensors/src/windows/pawnio/intel_cpu.rs`: package temperature from 0x1A2 and 0x1B1; RAPL package, PP0, DRAM and PSYS with the unit MSR 0x606 and 32-bit wrap.
- [x] T047 [US1] Merge the Tier B zones into `crates/vitalis-sensors/src/windows/thermal.rs` and `windows/mod.rs`:
  - CPU and CCD zones first;
  - ACPI zones kept with kind Acpi;
  - `cpu_c` set;
  - the Tier B source opens with THERMAL and closes without it;
  - `probe` reports the `cpu_temperature` status and makes `probe.thermal` succeed when Tier B works.

  Add tests in the existing thermal and mod test modules.

  Note: Tier B wiring in `windows/hw_sensors.rs`; the probe does not open the driver, so `ProbeResult.sensors` for Tier B stays NeedsElevation/None until a tick opens a source; Settings reads it at page load.
- [x] T048 [US1] Make sure the CPU panel `temperature` number uses `cpu_c` (`crates/vitalis-core/src/panel.rs`), with a test in `panel_details.rs`.
- [x] T049 [US1] Build Release, run elevated on KSDESK, and check that the tray `tmp` shows a plausible Tctl and that the Temperature panel lists Tctl and CCD1. Record it in `validation/windows-checklist.md`. Pass: hardware check, recorded as Pass in `validation/windows-checklist.md`.

**Checkpoint**: ✋ Processor temperature on KSDESK.

## Phase 8: Driver install, reasons, Settings (US5) ⏳ (~4h)

**Goal**: turning the elevated mode on installs PawnIO when missing, Settings shows the sensor state, and panels give short reasons. **Independent Test**: helper tests with fakes; `Test-InstallRoundTrip.ps1`; Settings on KSDESK.

- [x] T050 [US5] Write failing tests in `native/windows/Tests/` for `Platform/SensorDriverInstall.*` with a fake registry and process runner:
  - already present at 2.2.0 or newer: no run;
  - missing: run `-install -silent`, write the marker on exit 0 or 3010;
  - failure or timeout: no marker, logged, not fatal.
- [x] T051 [US5] Implement `native/windows/Platform/SensorDriverInstall.h/.cpp`, and call `EnsureSensorDriver` as the first step of `RunEnable` in `native/windows/Platform/ElevatedTask.cpp` (log lines of contracts.md).
- [x] T052 [US5] Update `packaging/windows/build-app.ps1`:
  - copy `native/windows/third_party/pawnio/*` to `<app>\pawnio\`;
  - verify every hash against `SHA256SUMS` and fail the build on a mismatch;
  - keep the zip ordering rules.
- [x] T053 [US5] Update `packaging/windows/Install-Vitalis.ps1` (required files include `pawnio\*`) and `Uninstall-Vitalis.ps1`: after quitting Vitalis, uninstall PawnIO only when `HKLM\SOFTWARE\Vitalis\PawnIOInstalledByVitalis` = 1, then remove the marker. Extend `packaging/windows/Test-InstallRoundTrip.ps1` for the marker branch, with a fake path, not the real driver.
- [x] T054 [US5] Write failing tests, then add a sensor-state line under the elevated-mode switch in `native/windows/VitalisSettings/GeneralPage.xaml.cpp` and `native/windows/Platform/GeneralPageModel.cpp`. It comes from `capabilities.sensors.cpu_temperature`: active, needs elevated mode, driver missing, blocked, or unsupported. Update the elevated-mode description and enable-body strings in `Strings/*/Settings.General.resw` to say that the mode also installs the sensor driver, in the tone rules.
- [x] T055 [US5] Map the sensor reason codes to the Temperature panel's reason card in `native/windows/Vitalis/Panels/CodedPanelContent.cpp`, with strings in both languages: "Requer o modo elevado"/"Requires elevated mode", "Driver de sensores ausente"/"Sensor driver missing", "Driver de sensores bloqueado"/"Sensor driver blocked", "Processador não suportado"/"Processor not supported". Add tests.
- [x] T056 [US5] Check that the Settings `tmp` row stops being dimmed when `probe.thermal` succeeds (`native/windows/Platform/IndicatorsRowModel.cpp` tests).

**Checkpoint**: ✋ Install flow, reasons and Settings state.

## Phase 9: Board sensors and memory temperature (US2, Tier B) ⏳ (~5h)

**Goal**: the Fans card, board zones and memory module zones on KSDESK. **Independent Test**: elevated resident with the Temperature and Memory panels open. Drop the board tasks (T057 to T059) if T006 found no environment-base port I/O in LpcIO.

- [x] T057 [P] [US2] Write failing tests for `crates/vitalis-sensors/src/windows/pawnio/superio_ite.rs` with a fake register map:
  - chip ID detection at both slots;
  - IT8689E and IT87952E maps;
  - temperature validity;
  - 16-bit fan math and limits;
  - a header with no rpm stays hidden until it reports more than 0;
  - only index, bank and config-key writes are issued (assert the fake's write log);
  - mutex timeout behaviour;
  - an unsupported chip gives the `unsupported` status.
- [x] T058 [US2] Implement `crates/vitalis-sensors/src/windows/pawnio/superio_ite.rs` with the `SuperIoChip` trait (functions confirmed in T006, Pass).
- [x] T059 [US2] Wire Super I/O into `crates/vitalis-sensors/src/windows/mod.rs`. FANS gives `fans`; THERMAL with FANS adds the board zones. The source opens with FANS (Temperature panel) and closes without it. Add the `board` status to probe. Note: Tier B wiring in `windows/hw_sensors.rs`; the probe does not open the driver, so `ProbeResult.sensors` for Tier B stays NeedsElevation/None until a tick opens a source; Settings reads it at page load.
- [x] T060 [P] [US2] Write failing tests for `crates/vitalis-sensors/src/windows/pawnio/spd5118.rs` with a fake SMBus:
  - address probe;
  - decode vectors (positive, negative, byte order from T006);
  - the port is restored on success and on error;
  - mutex timeout behaviour.
- [x] T061 [US2] Implement `crates/vitalis-sensors/src/windows/pawnio/spd5118.rs` (SmbusPIIX4 on AMD, SmbusI801 on Intel). Wire it in `windows/mod.rs`: MEM_TEMP gives `memory_temp_c` (hottest) and the memory zones when THERMAL is also wanted. Add the `memory_temperature` status. Note: Tier B wiring in `windows/hw_sensors.rs`; the probe does not open the driver, so `ProbeResult.sensors` for Tier B stays NeedsElevation/None until a tick opens a source; Settings reads it at page load.
- [x] T062 [US2] Make sure the Memory panel shows the memory temperature row on Windows (`crates/vitalis-core/src/panel.rs` and `native/windows/Vitalis/Panels/` memory content), with tests. No native test: MakeMemorySpec is in an anonymous namespace and no test reaches the panel content files; the core and planner tests cover the row.
- [x] T063 [US2] Build Release, run elevated on KSDESK with the Temperature and Memory panels open, and check the fans, board zones and module temperatures for plausibility. Make sure GIGABYTE Control Center RGB still works. Record it in `validation/windows-checklist.md`. Pass: hardware check, recorded as Pass in `validation/windows-checklist.md`.

**Checkpoint**: ✋ Fans and board and memory zones on KSDESK.

## Final Phase: Polish ⏳ (~3h)

- [x] T064 [P] Update `docs/user-guide.md`:
  - which readings need what (Tier A and the elevated mode);
  - the sensor driver and its removal;
  - anti-cheat note (FACEIT);
  - "Total (measured)" meaning;
  - the absence of "System" on desktops;
  - the elevated switch fix.
- [x] T065 [P] Add entries to the `## Unreleased` section of `CHANGELOG.md`.
- [x] T066 [P] Write `specs/archived/windows-temperature-fans-power/validation/windows-checklist.md`: one item per SC-001 to SC-007, each Pass or Fail with machine and date. The resource-use item (SC-005): Done by the owner.
- [x] T067 Run the quality gates and fix what fails:
  - `cargo fmt --all -- --check`;
  - `cargo clippy --workspace --all-targets --locked -- -D warnings`;
  - `cargo test --workspace --all-targets --locked`;
  - `scripts/build-windows.ps1` (MSVC /W4, warnings as errors in Platform) and `tests.exe`;
  - the strings parity test;
  - `cargo test -p vitalis-core --test version_consistency --locked`.

  Note: `cargo fmt`, clippy, test green; `scripts/build-windows.ps1` 1225 native tests green; `Test-InstallRoundTrip.ps1` 67 passed.
- [x] T068 Run `packaging/windows/build-app.ps1` and make sure `pawnio\` is in the app folder and the zip with matching hashes. Render `--render-panel tmp`, `cpu`, `disk` and `gpu` and look at the PNGs. Rendered with fixtures, looked at the PNGs on 2026-12-08; hardware values Pass (validation/windows-checklist.md).
- [x] T069 List any contradiction with `design/vitalis-design-system/`, for example the card for "Total (measured)", in the final report. The package itself is not edited.

## Dependencies & Execution Order

```
Phase 1 (Setup: ADRs, spike, vendoring, licences)
   └─> Phase 2 (Foundational)
          ├─> Phase 3 (US6 BUG-001)       independent; can run right after Phase 2, or in parallel with it (Platform only)
          ├─> Phase 4 (US4 power) ──┐
          ├─> Phase 5 (US3 disks)   ├─> Phase 6 (US2 shell panel) ─┐
          └─> Phase 7 (US1 CPU temp, needs T006) ──────────────────┼─> Phase 8 (US5 install/reasons/settings)
                                                                   └─> Phase 9 (US2 board + memory, needs T006, T058 functions)
                                                                              └─> Polish
```

- Phase 3 touches only `native/windows/Platform/ElevatedMode.*` and its tests. It can run in parallel with Phases 2, 4 and 5.
- Phases 4 and 5 touch different sensor files, but both touch `windows/mod.rs` and `panel.rs`. Give the `mod.rs` and `panel.rs` edits of each phase to one worker at a time.
- Phase 7 depends on the spike T006 (IOCTL codes, CPUID).
- Phase 9 depends on T006 (LpcIO functions, SPD byte order).
- Parallel inside phases: the `[P]` test files (T024, T026, T027), (T044, T046) and (T057, T060), and the doc tasks T064 to T066.

## Implementation Strategy

- **MVP**: Phases 1 to 4 plus Phase 6, so every user sees the Power card and the CPU and GPU power rows, and the elevated switch is fixed. About 21.5h.
- **Next increments**:
  - Phase 5 (disks);
  - Phase 7 (processor temperature, the main owner ask);
  - Phase 8 (install flow);
  - Phase 9 (fans, board, memory).
- **Hand-off:** every phase ends with a build the owner can run (feedback memory "deliver complete"). The orchestrator runs the gates and looks at the rendered panels before calling a phase done.
- **Workers**: Haiku agents edit; edits to the same file go to one agent; the orchestrator verifies (global rule).

Total estimate: about 36h (Setup 3, Foundational 5, US6 1.5, US4 5, US3 2.5, US2 shell 4, US1 4, US5 4, US2 Tier B 5, Polish 3).

## Progress Tracking

⏳ Not Started · ⏰ In Progress · ✅ Completed. Update the phase marks and add a **Notes** line under each phase as work goes.

## Deviations

1. The module folder is `pawnio\modules`; architecture Decision 6 said `pawnio\*.bin`.
2. The hardware spike (T006) is Pass, so the IOCTL codes `0xA1B22084` and `0xA1B22104`, the CPUID model handling, the ITE chip ids, the SPD5118 byte order and the installer silent flags are confirmed (validation/sensors-spike.md).
3. The secondary text with the raw sensor id was dropped from Temperature rows.
4. "Total (measured)" sums only the measured components and excludes System.
5. HwMutex opens an existing shared mutex with minimum rights before creating it (found on the dev machine: another program's mutex denied full access).
