# Windows checklist: temperature, fans and power

**Feature**: [spec.md](../spec.md). **Plan**: T066 in [plan.md](../plan.md). **Created**: 2026-12-08, before any run.

Hands-on checks for the owner's desktop (KSDESK), to run with a Release build after the quality gates of T067. Sections SC-001 to SC-007 follow the success criteria of the spec, with SC-003a for the driver install. The last section covers checks that no criterion names.

Claim level: **Intended**. Nothing here has run on hardware. Every hardware item is `Not run`, so no hardware item is Pass, Fail or Partial, no value is measured, and the Machine and Date fields are empty. Item O.4 is the one Partial: a render with fixture data on the development machine, which is not a hardware check. An item changes status only after a run on a named machine, with its date and evidence.

Status values, as in the archived Windows checklist: `Not run`, `Pass`, `Fail` and `Partial`. A Partial is never a Pass.

## Run environment

Empty until a run. Fill it in for each run.

| Item | Value |
|---|---|
| Machine | |
| OS and build | |
| Vitalis build (SHA-256 of `Vitalis.exe`) | |
| Date | |

## SC-001: power without a driver or elevation

**Criterion.** On the owner's desktop, the Temperature panel shows a Power card with the processor package and per-core power, and the CPU panel shows a Power row. No driver and no elevation are involved.

**Procedure.** Run without elevation. Open the panel that each item names.

| Item | Check | Status | Machine | Date |
|---|---|---|---|---|
| 1.1 | The Power card lists the Energy Meter channels: processor package and processor cores. | Not run | | |
| 1.2 | `Total (measured)` adds only the measured parts. Cores are not added, and no part is estimated. | Not run | | |
| 1.3 | No `System` row on this desktop. | Not run | | |
| 1.4 | The NVIDIA GeForce RTX 4080 SUPER shows board power in W, in the Power card and the GPU panel. | Not run | | |
| 1.5 | The GPU fan row shows only when D3DKMT reports a fan. | Not run | | |
| 1.6 | The CPU panel shows a `Power` row with the package watts. | Not run | | |
| 1.7 | On a laptop running on battery, `System` shows the battery discharge rate. Needs a laptop: KSDESK has no battery. | Not run | | |

## SC-002: disk temperature per disk

**Criterion.** On the owner's desktop, the Disk panel shows the NVMe temperature, and shows no temperature row for the RAID array.

**Procedure.** Open the Disk panel and select each disk in turn.

| Item | Check | Status | Machine | Date |
|---|---|---|---|---|
| 2.1 | The Disk panel shows a temperature row for the NVMe SSD, from its own reading. | Not run | | |
| 2.2 | The AMD-RAID array shows no temperature row. | Not run | | |

## SC-003: processor temperature, board zones and fans

**Criterion.** On the owner's desktop with the elevated mode on, the `tmp` indicator shows the processor temperature within two ticks. The Temperature panel lists the processor (Tctl and CCD) and board zones and one Fans row per connected fan. With the elevated mode off, `tmp` behaves as today and the panel gives the reason.

**Procedure.** Elevated mode on: start Vitalis elevated through the logon task, open the Temperature panel, and check items 3.1 to 3.7. Elevated mode off: run without elevation and check items 3.8 and 3.9.

| Item | Check | Status | Machine | Date |
|---|---|---|---|---|
| 3.1 | With the elevated mode on, `tmp` shows the processor temperature (Tctl) within two ticks. | Not run | | |
| 3.2 | The Temperature panel lists Tctl and each CCD, hottest first, with the raw name as secondary text. | Not run | | |
| 3.3 | Intel package temperature is shown. Needs an Intel machine: KSDESK is AMD. | Not run | | |
| 3.4 | Board temperatures from the ITE chip are listed as motherboard sensors, with the raw name as secondary text. | Not run | | |
| 3.5 | One Fans row per connected fan, fastest first. Empty fan headers stay hidden. | Not run | | |
| 3.6 | DDR5 module temperatures are listed as memory modules. | Not run | | |
| 3.7 | With no EMI package channel, processor package power comes from the RAPL MSR fallback. Needs a machine without that channel. | Not run | | |
| 3.8 | Elevated mode off: `tmp` behaves as today, from the ACPI zones. | Not run | | |
| 3.9 | Elevated mode off: the Temperature panel's reason card shows "Requires the elevated mode" for the CPU temperature. Plan T055 reads "Requires elevated mode", so confirm the text before the run. | Not run | | |

## SC-003a: driver install and removal

**Criterion.** Turning the elevated mode on, on a machine without PawnIO, installs it with the one UAC consent and no other user step. Turning the mode off does not leave Vitalis reading the driver.

**Procedure.** Items 3a.1 and 3a.2 need a machine without PawnIO. KSDESK already has PawnIO 2.2.0, probably from another tool, so run those two items on another machine or a virtual machine. Item 3a.5 runs on KSDESK.

| Item | Check | Status | Machine | Date |
|---|---|---|---|---|
| 3a.1 | Turning the elevated mode on with PawnIO missing installs it, with one UAC consent and no other step. | Not run | | |
| 3a.2 | The log writes `sensor driver: installed <version>`, and `HKLM\SOFTWARE\Vitalis` has `PawnIOInstalledByVitalis` = 1. | Not run | | |
| 3a.3 | Turning the mode off keeps PawnIO installed, and Vitalis opens no driver handle. | Not run | | |
| 3a.4 | Uninstall removes PawnIO only when the marker is present, then removes the marker. | Not run | | |
| 3a.5 | Uninstall keeps PawnIO when the marker is absent. Run on KSDESK, where PawnIO was installed before Vitalis. | Not run | | |
| 3a.6 | `Test-InstallRoundTrip.ps1` passes, including the marker branch with a fake path. | Not run | | |

## SC-004: no sensor handle or read when disabled

**Criterion.** With every temperature, fan and power reading disabled and no related panel open, Vitalis opens no Energy Meter handle and no driver handle, and reads no counter. This is checked in the validation record.

**Procedure.** Vitalis has no read counter, so the check uses the process's handle list and its wakeup count, not instrumentation. The archived Windows checklist records this gap (problem 1).

| Item | Check | Status | Machine | Date |
|---|---|---|---|---|
| 4.1 | With every temperature, fan and power indicator disabled and no related panel open, the process holds no Energy Meter counter and no PawnIO handle. | Not run | | |
| 4.2 | With the Temperature panel closed, the new sources add no timer wakeups. Measure the wakeups as in the archived resource checks. | Not run | | |

## SC-005: CPU and memory with the new sources

**Criterion.** The CPU and memory use of Vitalis with the new sources enabled is recorded in a validation record on a named machine, compared with them disabled. No value is claimed before that run.

**Procedure.** Same session and same interval: first with the new sources on (elevated mode on, Temperature panel open), then with them off. Record the values only after the run.

| Item | Check | Status | Machine | Date |
|---|---|---|---|---|
| 5.1 | CPU and private memory with the new sources on, compared with them off. | Not run | | |

## SC-006: elevated switch and log (BUG-001)

**Criterion.** With the elevated mode on, reopening Settings shows the switch on, and `vitalis.log` writes "elevated mode: logon task present" at start.

**Procedure.** Owner check at the desktop, KSDESK, with the elevated mode on.

| Item | Check | Status | Machine | Date |
|---|---|---|---|---|
| 6.1 | Reopen Settings: the elevated-mode switch shows on. | Not run | | |
| 6.2 | Same check after a reboot, with the logon task present. | Not run | | |
| 6.3 | `vitalis.log` writes `elevated mode: logon task present` at start. | Not run | | |

## SC-007: quality gates and strings

**Criterion.** The quality gates pass: `cargo fmt`, `cargo clippy -D warnings`, `cargo test`, MSVC /W4 with warnings as errors in `Platform`, the native tests and the pt-BR and en-US strings parity test.

**Procedure.** The orchestrator runs the gates of plan T067 after the build.

| Item | Check | Status | Machine | Date |
|---|---|---|---|---|
| 7.1 | The quality gates of plan T067 pass. | Not run | | |
| 7.2 | Every new label exists in pt-BR and en-US, with its UI Automation name, and no string shows untranslated. | Not run | | |

## Other checks

Checks that no success criterion names.

| Item | Check | Status | Machine | Date |
|---|---|---|---|---|
| O.1 | Settings, General page: the sensor state line under the elevated-mode switch shows the state: active, needs elevated mode, driver missing, blocked or unsupported. | Not run | | |
| O.2 | The elevated-mode text says that turning it on also installs the sensor driver. | Not run | | |
| O.3 | `docs/user-guide.md` covers which readings need what, the sensor driver and its removal, the FACEIT note (FACEIT blocks PawnIO) and how to remove it, the meaning of "Total (measured)", the absence of "System" on desktops, and the elevated switch fix. | Not run | | |
| O.4 | Fixture render: `Vitalis.exe --render-panel` for the `tmp`, `cpu`, `disk` and `gpu` panels, with fixture data, and the PNGs checked by eye (plan T043 and T068). Fixtures only: no hardware value is shown, and the hardware items above stay Not run. | Partial | Development machine (fixtures only) | 2026-12-08 |
