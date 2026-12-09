# Feature Specification: Windows temperature, fans and power

**Feature Branch**: `windows-popup-visual-parity` (owner decision of 2026-12-08: the work continues on the current branch; the spec folder keeps the slug `windows-temperature-fans-power`)
**Input**: Owner request of 2026-12-08 in the session (no ticket). Turn on temperature on Windows with a display close to the macOS one. Show temperatures in the CPU, disk and network popups when a reading exists, fans inside the Temperature panel, and power use as on the Mac. The owner named LibreHardwareMonitor and HWiNFO64 as places to look and asked for a check. On review the owner ruled out reading another application: Vitalis reads the hardware itself, at most through an external library. The same request adds a bug: the elevated-mode switch in Settings shows off while Vitalis runs elevated.

## Context and Understanding

### What Windows shows today

- The `tmp` indicator and the Temperature panel read only the ACPI thermal zones, through the PDH counter `\Thermal Zone Information(*)\Temperature` (`crates/vitalis-sensors/src/windows/thermal.rs:27`). Readings outside 20 to 125 °C are dropped. The CPU panel's temperature row comes from the same zones.
- The GPU temperature comes from D3DKMT (`crates/vitalis-sensors/src/windows/gpu.rs:85-121`). The system disk's temperature comes from `IOCTL_STORAGE_QUERY_PROPERTY` (`crates/vitalis-sensors/src/windows/disk_health.rs`, ADR 0017). Neither needs elevation.
- Fans, power, memory temperature and Wi-Fi temperature are never filled on Windows (`crates/vitalis-sensors/src/lib.rs:120-148`).
- The original architecture rejected WMI and the LibreHardwareMonitor driver (`specs/archived/vitalis-system-monitor/architecture.md:149-150`, decision Q2). AGENTS.md says "Never a kernel driver and never a service".

### Probe of the owner's machine (2026-12-08, KSDESK, standard user, read-only)

- Everything in this list was seen in a probe on 2026-12-08, with no validation record yet.
- Hardware: AMD Ryzen 7 9800X3D, Gigabyte B650M AORUS ELITE AX. Disks: one NVMe SSD (GIGABYTE AG4732TB) and one AMD-RAID array. Memory Integrity (HVCI) is off.
- The thermal zone counter has one zone, `\_tz.tz10`. Its "High Precision Temperature" reads 2900 tenths of a kelvin (16.85 °C): not the processor.
- The "Energy Meter" counter set (pt-BR "Medidor de Energia") answers without elevation. It has instances `rapl_package0_pkg` and `rapl_package0_core0_core` to `core7_core`, cumulative energy counters. Processor package power and per-core power are therefore readable without a driver on this AMD machine. This is the Windows Energy Metering Interface (EMI), which reports in picowatt-hours (Microsoft Learn, "Energy Meter Interface").
- `Win32_Fan` returns no instance.
- Two readings of `rapl_package0_pkg`, 3.04 s apart, gave 5.11e10 units. Read as picowatt-hours, that is 60.6 W, and the total since boot (82 h) is 1,850 Wh. Both figures were seen in the probe. The unit is confirmed on hardware (windows-checklist SC-001, Pass).
- GPUs: AMD Radeon integrated graphics and an NVIDIA GeForce RTX 4080 SUPER. `C:\Windows\System32\nvml.dll` exists. Memory: two G.Skill DDR5 modules. No battery.
- PawnIO 2.2.0 is already installed (service `PawnIO`, manual start, running; `C:\Program Files\PawnIO`). It probably came with another tool, since GIGABYTE Control Center is installed.

### Research (2026-12-08; sources in the session's research reports)

- **No driver-free path** exists on Windows for the processor temperature on AMD or Intel desktops, for motherboard fans and temperatures (the Super I/O chip), or for a network adapter's temperature. ACPI `_FST` and `Win32_Fan` do not give real fan speeds on common hardware. No standard NDIS OID or WMI class reports adapter temperature.
- **Driver-free paths that exist:**
  - processor power through EMI or the Energy Meter counters (seen in a probe on 2026-12-08, no validation record yet);
  - GPU temperature, fan speed and power through D3DKMT `ADAPTERPERFDATA`;
  - NVMe temperature per physical disk through `StorageDeviceTemperatureProperty`. Some drives answer error 1117 on a zero-access handle, and RAID arrays do not answer.
- **LibreHardwareMonitor** (MPL-2.0) is a .NET library. Since v0.9.5 it reads hardware through the **PawnIO** driver, which replaces WinRing0 (flagged by Defender, CVE-2020-14979).
- **PawnIO** is a signed kernel driver:
  - It runs small bytecode modules.
  - Licences: the driver is GPL-2.0-or-later with a linking exception for programs that use only its IOCTL interface; the modules are LGPL-2.1.
  - It installs machine-wide with administrator rights (winget `namazso.PawnIO`).
  - Its device opens only for Administrators and SYSTEM by default.
  - Its modules include `AMDFamily17` (families 17h to 1Ah: SMN temperatures and RAPL), `IntelMSR`, `LpcIO` (Super I/O fans and temperatures) and SMBus.
  - FACEIT's anti-cheat blocks it.
  - LibreHardwareMonitor 0.9.6 and FanControl use it.

Conclusion: power, GPU values and NVMe temperatures can be done within today's rules. The processor temperature, motherboard fans and board temperatures need a kernel driver on this machine. The owner approved the PawnIO driver in the first delivery, behind the elevated mode that already exists (Q1, 2026-12-08). Network adapter temperature has no generic source, with or without a driver.

### macOS reference

The macOS Temperature panel has:

- a hero (the hottest zone);
- a history card;
- a zone list, hottest first, 14 visible rows, then a scroll;
- a "Fans" card (rpm, at most 4 rows);
- a "Power" card (W, largest first, at most 8 rows).

Sources: `native/macos/Vitalis/PopoverPanels/TemperaturePanelView.swift` and the core JSON in `crates/vitalis-core/src/panel.rs:1239-1432`. The Windows Temperature panel exists (`native/windows/Vitalis/Panels/TemperaturePanelContent.cpp`), but it shows only the chart and up to eight zones.

## Feature Description

Vitalis on Windows shows the same thermal and power picture as on the Mac, read by Vitalis itself, without another application:

- the processor temperature in the tray and in the CPU panel;
- the temperature of each disk in the Disk panel, and of the network adapter in the Network panel when a reading exists;
- a Temperature panel with every zone hottest first, a Fans card and a Power card.

What Windows exposes without a driver works for every user: processor power, GPU values and NVMe temperatures. The processor temperature and the motherboard fans and temperatures come from the open-source PawnIO driver. They work only while the elevated mode (ADR 0010) is on, with no other user step. Vitalis stays light: every new source is read only while a reading that needs it is enabled.

The same package fixes the elevated-mode switch in Settings, which shows off while the elevated mode is on.

## Requirements *(mandatory)*

### Proposed solution

- **US-001**: As a Windows user, I want my processor temperature in the tray and in the CPU panel, so that I do not need another tool.
- **US-002**: As a Windows user, I want a Temperature panel with every zone hottest first, a Fans card and a Power card, laid out like the macOS one, so that both systems read the same way.
- **US-003**: As a Windows user, I want a temperature row in the Disk panel for each disk, and in the Network panel when the adapter reports one, so that I see the heat where the device is.
- **US-004**: As a Windows user, I want to see processor power (package and cores) and GPU power, so that I know what the machine draws.
- **US-005**: As a Windows user, when a reading cannot exist on my machine, I want a short reason instead of a dead value.
- **US-006**: As a user of the elevated mode, I want the Settings switch to show on while the mode is on, so that I trust what the window tells me.

### Functional Requirements

Sources

- **FR-001**: Vitalis MUST read every new value itself, through operating-system interfaces or an open-source library. It MUST NOT read the output of another running application, such as HWiNFO64 shared memory or the LibreHardwareMonitor web server (owner decision, 2026-12-08).
- **FR-002**: Vitalis MUST read processor power from the Windows Energy Metering Interface (or its "Energy Meter" counters), without a driver and without elevation. It reads the package channel, and the per-core channels when present. Power is the energy difference over the time difference.
- **FR-002a**: The Power card MUST list power by component and for the system, as LibreHardwareMonitor and the Mac do, not the processor alone (owner, 2026-12-08). Every component with a measured source appears:
  - processor package;
  - processor cores;
  - memory (Intel DRAM RAPL);
  - each NVIDIA GPU board;
  - platform or system (Intel PSYS, or the battery discharge rate on a laptop running on battery);
  - a "Total" that is the sum of the measured parts and is labelled as such.

  A component with no measured source is absent, never estimated.
- **FR-003**: Vitalis MUST read the GPU fan speed from D3DKMT `ADAPTERPERFDATA` when the driver reports it. It MUST read NVIDIA board power in watts from NVML, which comes with the NVIDIA display driver and is loaded at run time, never shipped. D3DKMT reports power only as a percentage. The GPU temperature stays as today.
- **FR-004**: Vitalis MUST read the temperature of each listed physical disk, not only the system disk, with the zero-access handle of ADR 0017. A drive that refuses (for example error 1117) or a RAID array shows no temperature row.
- **FR-005**: The processor temperature, the motherboard temperatures and the motherboard fans MUST come from the PawnIO driver, through its user-mode library and modules (Q1, owner decision of 2026-12-08). The rules for this path:
  - **Read only.** Vitalis calls only module functions that read. It never writes an MSR, a Super I/O register or a fan setting.
  - **Elevated mode only.** The path is active only while the elevated mode of ADR 0010 is on, because the PawnIO device opens only for Administrators. Vitalis never widens the device ACL.
  - **Installed by Vitalis.** The owner installs nothing by hand. The signed PawnIO package and its signed modules ship inside the Vitalis repository and app folder, at pinned versions with checked hashes (owner, 2026-12-08: "coloque-a no projeto"). When the elevated mode is turned on and PawnIO is missing, the elevated helper installs that bundled package, after the same UAC consent. Vitalis talks to the driver directly and needs no third-party DLL. A failed install leaves the elevated mode working without these readings, and shows the reason.
  - **Processor.** AMD families 17h to 1Ah through `AMDFamily17` (Tctl/Tdie and each CCD), and Intel through `IntelMSR` (package and cores, TjMax).
  - **Board.** The Super I/O through `LpcIO`. The chip logic is written in this project, after the LibreHardwareMonitor sources, starting with the ITE chips of the owner's B650M board. Other chips report "not supported" until added.
  - **Fallback.** Without the path (elevated mode off, driver missing, CPU or chip not supported) these readings stay unavailable with a reason code. The ACPI zones stay as today's fallback for `tmp`.
- **FR-005a**: The use of a kernel driver MUST be recorded before any code. This takes a new ADR that reverses "never a kernel driver" for this read-only use, amendments to ADR 0010 and to architecture decision Q2, and an AGENTS.md update. The PawnIO driver (GPL-2.0-or-later with its linking exception) and its modules (LGPL-2.1) MUST have their licence and provenance in `licenses/`, with the exact version and a link to the source. The user guide MUST say that some anti-cheat systems (FACEIT) block PawnIO, and how to remove it.
- **FR-006**: The network adapter temperature MUST be shown only when a source reports it for the active adapter. No generic Windows source exists today, so the requirement is a hook, and the row is absent, not a dash, when no source exists.
- **FR-007**: Every new source MUST be read only while an enabled indicator or an open panel needs it, as the planner decides (`crates/vitalis-core/src/planner.rs`). A disabled reading causes no read, no timer and no handle ("Disabled means free"). A source that fails MUST back off rather than retry every tick.
- **FR-008**: The core MUST keep returning codes and numbers only. Sensor and channel names (for example `rapl_package0_core3_core`) are data, mapped to labels by the shell.

Display

- **FR-009**: When a processor temperature exists, the `tmp` value (hero and tray) MUST be the processor temperature (Tctl/Tdie on AMD, package on Intel), or the hottest core when no package value exists. The zone list still shows every zone, hottest first (Q5, accepted).
- **FR-010**: The Windows Temperature panel MUST follow the macOS layout:
  - a hero;
  - a history card;
  - a zone list, hottest first, with the raw name as secondary text, 14 visible rows, then a scroll (ADR 0016);
  - a "Fans" card, fastest first, in rpm, at most 4 rows;
  - a "Power" card, largest first, in W, at most 8 rows.

  The Fans and Power cards appear only when data exists. The Power card appears even when no temperature exists.
- **FR-011**: The CPU panel MUST show the processor temperature as a "Temperature" row in the numbers card, not in the subtitle (WP-016 of the parity spec), and MUST show the package power as a "Power" row when it exists.
- **FR-012**: The Disk panel MUST show a temperature row for each listed disk that has a reading.
- **FR-013**: The GPU panel MUST show the fan speed and power rows when D3DKMT reports them.
- **FR-014**: Units and formats MUST follow the design package: "79°", "1.513 rpm", "45 W" or "45,3 W", the regional number format and the mono readout. Every new label MUST exist in pt-BR and en-US resource files, with UI Automation names.
- **FR-015**: When the processor temperature is unavailable, the Temperature panel's reason card MUST say why in a short line that follows the tone rules (Q3, accepted). The user guide MUST explain which readings need what.
- **FR-016**: The `tmp` row in Settings MUST stop being dimmed as "Not available on this computer" when a processor temperature source works.

Settings

- **FR-017**: Settings MUST show which sources Vitalis uses for temperature, fans and power. Near the elevated-mode switch it MUST show the sensor driver's state: installed, missing, or not supported on this processor or board. The elevated-mode text MUST say that turning it on also installs the sensor driver.

Elevated-mode bug

- **BUG-001**: With the elevated mode on, the Settings switch MUST show on. This also covers the "elevated mode:" line of `vitalis.log` at start. Evidence gathered on this machine on 2026-12-08:
  - `schtasks /Query /TN "\Vitalis\Vitalis" /V` run without elevation shows the task with "Executar como Usuário: cassio", running, logon trigger, command `Vitalis.exe --background`. The task exists and a non-elevated process can read it.
  - `vitalis.log` shows, at 21:58:01Z, "elevated mode: task registered", then "the task started Vitalis", then "process: elevated" followed by "elevated mode: off". The elevated resident also fails to recognise its own task.
  - `QueryElevationState` (`native/windows/Platform/ElevatedMode.cpp:210-224`) compares the task principal's `UserId` with the SAM name (`DOMAIN\user`) or the SID string, by exact match ignoring case. The task service reports the bare name `cassio`, so neither form matches. Probable cause: identity form mismatch. The check of what `IPrincipal::get_UserId` returns on this machine is Pass (validation/sensors-spike.md, question 7).
  - The fake-store tests (`native/windows/Tests/elevated_request_tests.cpp:199-308`) do not cover a bare user name. No test covers the page's `ReadElevatedState`.

## Success Criteria *(mandatory)*

### Measurable Outcomes

- **SC-001**: On the owner's desktop, the Temperature panel shows a Power card with the processor package and per-core power, and the CPU panel shows a Power row. No driver and no elevation are involved.
- **SC-002**: On the owner's desktop, the Disk panel shows the NVMe temperature, and shows no temperature row for the RAID array.
- **SC-003**: On the owner's desktop with the elevated mode on, the `tmp` indicator shows the processor temperature within two ticks. The Temperature panel lists the processor (Tctl and CCD) and board zones and one Fans row per connected fan. With the elevated mode off, `tmp` behaves as today and the panel gives the reason.
- **SC-003a**: Turning the elevated mode on, on a machine without PawnIO, installs it with the one UAC consent and no other user step. Turning the mode off does not leave Vitalis reading the driver.
- **SC-004**: With every temperature, fan and power reading disabled and no related panel open, Vitalis opens no EMI handle and no driver handle and reads no counter. This is checked in the validation record.
- **SC-005**: The CPU and memory use of Vitalis with the new sources enabled is recorded in a validation record on a named machine, compared with them disabled. No value is claimed before that run.
- **SC-006**: With the elevated mode on, reopening Settings shows the switch on, and `vitalis.log` writes "elevated mode: logon task present" at start.
- **SC-007**: The quality gates pass: `cargo fmt`, `cargo clippy -D warnings`, `cargo test`, MSVC /W4 with warnings as errors in `Platform`, the native tests and the pt-BR and en-US strings parity test.

## Clarification Needed

None open. Left to design: whether to remove PawnIO when the elevated mode is turned off, the exact UAC flow of the install, and whether PawnIO's user-mode library is linked or its IOCTLs are called directly.

Resolved on 2026-12-08:
- Q1 (second round): PawnIO in the first delivery, behind the elevated mode that already exists (FR-005, FR-005a).
- Q6: the work continues on the current branch `windows-popup-visual-parity`.
- Q1/Q2 (first round): no external application is read. Vitalis reads the hardware itself, or through an open-source library.
- Q3: when a reading is unavailable, the panel gives a short reason. Today's ACPI zones stay as the fallback.
- Q4: the Settings source choice between external monitors is dropped with Q1. Settings shows the sources in use (FR-017).
- Q5: `tmp` is the processor temperature, not the hottest zone of the whole machine.

## Notes

- Lightness:
  - EMI and the counters are cumulative, so one read per tick and a subtraction give the power.
  - The disk temperature IOCTL is one call per disk.
  - A driver path adds a module call per tick while enabled.
  - All of them sit behind the planner bits that already exist: THERMAL, FANS, ENERGY and DISK_TEMP (`crates/vitalis-core/src/planner.rs:147-185`).
- The ABI already carries temperatures, fans and power as generic `VtReading` values and panel JSON (`include/vitalis_core.h:58-83, 159`). Design must check whether per-disk temperature or new power channels change struct sizes. Struct sizes are part of the ABI contract.
- The PDH counter names are localized on this machine ("Informações de Zona Termal", "Medidor de Energia"). Any PDH path must use `PdhAddEnglishCounter` or the EMI IOCTLs directly.
- The Windows shell's `TemperaturePanelContent.cpp` lists `zone_0` to `zone_7`, with strings `panel.tmp.zone_1..8`. The macOS layout uses raw names and 14 rows plus a scroll, so those strings may go away.
- Hardware validation runs on the owner's machine. Every hardware item is Pass (validation/windows-checklist.md).
- BUG-001 is independent of the temperature work and can ship first.
- Owner rule (memory, 2026-12-08): no commit unless the owner asks.
