# macOS validation checklist

Companion to [resource-baseline.md](resource-baseline.md) (macOS column) and [windows-checklist.md](windows-checklist.md). This file gives one section per success criterion (SC-001 to SC-014) with the criterion text, the procedure, the status and the evidence. At the end it lists the checks of the macOS phases M1 to M3 from [plan.md](../plan.md).

Status values: `Not run`, `Pass`, `Fail`, `Partial`, `Recorded` (only where the criterion asks for a baseline with no budget, as in SC-001 on Windows).

**Every item in this file is `Not run`.** The file was written on the Windows computer. No Mac has run any check, and no macOS build exists yet. AGENTS.md: a macOS item is never marked Pass from another machine. The macOS phases run on a Mac, following the same plan, and each one ends with the checks below.

## Run environment

| Item | Value |
|---|---|
| Machine | Not run. No Mac has been used. The platform minimum is macOS 14 or later on Apple Silicon (spec Q7). |
| OS | Not run. Record the macOS version, the chip and the display setup with the first Mac run. |
| Display | Not run. Menu bar checks need 1x and 2x, and light and dark menu bars. |
| Build | Not built. `native/macos/` holds only `Vitalis/Tokens.swift` in this repository. The Xcode project (plan T127) and the Swift shell do not exist yet. |
| Tools | Not run. Activity Monitor for SC-007 and VoiceOver for FR-036; the macOS procedure of most criteria below is not written yet. |
| Run files | None. Save each Mac run under `validation\runs\` with a macOS name and the date, for example `SC-001-macos-<date>.md`. |

## Known gaps before the first Mac run

1. No macOS procedure exists for SC-001 to SC-004, SC-006 or SC-014. `resource-baseline.md` defines the Windows script `tools\windows\measure-idle.ps1` only. A macOS procedure and any script must be written and reviewed before the first run.
2. `validation/macos-sources-spike.md`, named by plan M1, does not exist. The first Mac run of M1 creates it.
3. The private APIs IOReport and IOHIDEventSystemClient (ADR 0007) are unverified. Each must report an unavailable state when it fails (AGENTS.md, private macOS APIs).
4. Frame rate is unavailable on macOS by design (spec FR-003b). Its check is "unavailable with a reason", not a cost.

## SC-001: idle CPU and private memory

**Criterion.** With the default indicators visible, no panel open and a 1 s interval, idle CPU and memory are measured over 10 minutes and recorded. With every indicator disabled, the app causes no sampling at all, verified by instrumentation.

**Procedure.** Not written. A macOS procedure is needed first (see Known gaps, item 1). The baseline has no budget: the numbers are recorded and later changes must not worsen them.

**Status.** `Not run`.

**Evidence.** None. No Mac measurement exists.

## SC-002: private memory returns after a panel or the settings window closes

**Criterion.** After a popover or the settings window closes, memory returns to within 2 MiB of the idle value measured before it opened. The one-time framework load on the first open is recorded separately.

**Procedure.** Not written (see Known gaps, item 1).

**Status.** `Not run`.

**Evidence.** None.

## SC-003: memory and history storage over seven days

**Criterion.** After 7 days of continuous running (or a simulated equivalent), memory and history storage are within 2 MiB of their values after 1 day.

**Procedure.** Not written. The history file is `history.vtr` in `~/Library/Application Support/Vitalis/` (architecture.md, Storage). Its size is fixed by design (ADR 0005), so the day-1 and day-7 sizes should match.

**Status.** `Not run`.

**Evidence.** None.

## SC-004: optional readings never raise idle CPU

**Criterion.** Each disabled indicator or optional reading keeps or lowers idle CPU, and turning on latency shows its measured cost. Frame rate is unavailable on macOS (FR-003b), so it has no cost to measure.

**Procedure.** Not written (see Known gaps, item 1).

**Status.** `Not run`.

**Evidence.** None.

## SC-005: EcoQoS while no panel is open, off while a panel is open `[Windows]`

**Criterion.** The Windows criterion: EcoQoS execution-speed throttling is on while no panel is open, and off while a panel is open. The spec tags SC-005 `[Windows]`. The macOS equivalent in the design is background quality of service and App Nap while nothing is visible (FR-034, plan M1 and M2), but no macOS criterion is defined for it.

**Procedure.** Not applicable as a Windows test. Any macOS check needs a new criterion in spec.md, decided by the owner.

**Status.** `Not run`.

**Evidence.** None.

## SC-006: no timer wakeups beyond one per minute while locked or the screens are off

**Criterion.** While the session is locked or the screens are off, Vitalis causes no wakeups from its own timers beyond one per minute. On macOS the clock pauses on screen sleep, system sleep and session change (plan M2 and architecture Decision 10).

**Procedure.** Not written. The Windows procedure counts thread context switches with `measure-idle.ps1 -CountThreadWakeups`, which has no macOS counterpart. The method for macOS is open.

**Status.** `Not run`.

**Evidence.** None.

## SC-007: readings match Activity Monitor

**Criterion.** Readings match Activity Monitor within 3 percentage points for usage and 5% for rates, sampled at the same moments.

**Procedure.** The procedure of `accuracy.md` (tolerance rules, same-moment pairing), with Activity Monitor as the reference, recorded in the macOS column of `accuracy.md`. Memory is compared as used memory, with the macOS "Memory Pressure" reading of FR-004 recorded as information.

**Status.** `Not run` (needs a Mac).

**Evidence.** None. The macOS column of `accuracy.md` reads "Not run (needs a Mac)" for every row.

## SC-008: tray icons pixel-exact `[Windows]`

**Criterion.** The Windows criterion for tray icons at 100% to 250% scale. The spec tags SC-008 `[Windows]`. On macOS the menu bar item is a template image at 1x and 2x (FR-012).

**Procedure.** Not applicable as a Windows test. The macOS menu bar check is the plan M2 golden test set (see the M2 checks below).

**Status.** `Not run`.

**Evidence.** None.

## SC-009: a popover opens within 150 ms of a click

**Criterion.** A popover opens within 150 ms of a click (or Enter or Space) on its status item, and shows the selected history range, including the 7-day range, immediately. It closes on a click outside it, on Esc, or on a second click on the same item. Hovering shows only the system tooltip (owner decision, 2026-12-06).

**Procedure.** Not written. The timing needs the first Mac build: the time from the input to the first paint, logged by the app, and one run with the owner's screen. Narrator equivalents are not defined for macOS.

**Status.** `Not run`.

**Evidence.** None.

## SC-010: history survives app and system restarts

**Criterion.** History from before an app restart and before a system restart is visible in the popovers afterwards.

**Procedure.** Not written. Plan M3 check: history survives app and system restarts.

**Status.** `Not run`.

**Evidence.** None.

## SC-011: settings change the menu bar within one interval and survive a restart

**Criterion.** Every module, style, threshold, disk selection and alert-color option in Settings changes the menu bar item within one update interval and survives an app restart.

**Procedure.** Not written. The macOS settings window (plan M3, T136) does not exist yet.

**Status.** `Not run`.

**Evidence.** None.

## SC-012: every interface string exists in pt-BR and en-US

**Criterion.** Every interface string exists in pt-BR and en-US, and no string is shown untranslated. Another system language falls back to pt-BR (FR-035).

**Procedure.** A parity check of the `Localizable.strings` files of `native/macos/Vitalis/{pt-BR,en-US}.lproj/` (plan T134), and a visual check of every string on the Mac. Neither exists yet.

**Status.** `Not run`.

**Evidence.** None.

## SC-013: the shared core builds and passes its tests

**Criterion.** The shared core builds and passes its tests with no platform-specific code outside the platform modules, so the macOS phases start from a working core.

**Procedure.** `cargo test --workspace --locked` on Apple Silicon with macOS 14 or later (plan M1 check 1), and a scan for platform code outside the platform modules.

**Status.** `Not run`. The macOS job of `.github/workflows/macos.yml` is not a recorded Mac run in this repository.

**Evidence.** None.

## SC-014: network traffic only for the update check and latency when enabled

**Criterion.** A network capture over a full session shows only the update check, plus latency traffic when, and only when, latency is enabled.

**Procedure.** Not written. A capture tool and its elevation needs are open. The Windows capture used `pktmon`, which needs elevation.

**Status.** `Not run`.

**Evidence.** None.

## Phase checks (plan.md)

The checks of plan.md, which the first Mac run of each phase executes. Each one is `Not run`.

### M1: macOS samplers

- [ ] Not run: `cargo test --workspace --locked` passes on Apple Silicon, macOS 14 or later.
- [ ] Not run: `cargo run -p vitalis-sensors --example probe` reports every source or its reason; results recorded in `validation/macos-sources-spike.md`.
- [ ] Not run: readings match Activity Monitor within the SC-007 tolerances, recorded in the macOS column of `validation/accuracy.md`.
- [ ] Not run: frame rate reports `unsupported_os`; per-process network is absent as designed.

### M2: macOS menu bar and popovers

- [ ] Not run: every indicator appears in every allowed format, in light and dark menu bars, at 1x and 2x (golden tests pass).
- [ ] Not run: popovers open within 150 ms of a click (SC-009) and close on a click outside, Esc, or a second click on the same item.
- [ ] Not run: lock, display sleep and system sleep stop the timer; wake resumes without catch-up (SC-006).
- [ ] Not run: VoiceOver reads name, value and state of each item and chart (FR-036).
- [ ] Not run: idle CPU and memory measured and recorded in `resource-baseline.md` (macOS column, SC-001 to SC-003).

### M3: macOS settings, optional readings and packaging

- [ ] Not run: every Settings option changes the menu bar within one interval and survives a restart (SC-011).
- [ ] Not run: every string exists in pt-BR and en-US; another system language falls back to pt-BR (SC-012).
- [ ] Not run: network capture shows only the update check, plus latency while enabled (SC-014).
- [ ] Not run: history survives app and system restarts (SC-010).
- [ ] Not run: full macOS pass of this checklist with every applicable success criterion marked Pass or Fail.
