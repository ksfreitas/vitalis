# Windows validation checklist

Companion to [resource-baseline.md](resource-baseline.md), which holds the procedures and the measured tables. This file gives one section per success criterion (SC-001 to SC-014) with the criterion text, the procedure, the status and the evidence.

Status values: `Not run`, `Pass`, `Fail`, `Not run - needs owner`. `Recorded` is used only for SC-001, where the owner set no fixed budget: the numbers are the baseline, and the result is not a Pass.

## Run environment (T084, 2026-12-06)

| Item | Value |
|---|---|
| Machine | KSDESK, AMD Ryzen 7 9800X3D (8 cores, 16 logical processors), 61.6 GiB, 2 GPUs (AMD Radeon(TM) Graphics, NVIDIA GeForce RTX 4080 SUPER) |
| OS | Microsoft Windows 11 Pro 10.0.26300 (build 26300) |
| Display | Scale 125% (system DPI 120, read with GetDpiForSystem), primary 3840x2160, dark taskbar |
| Build | Release x64, `native\windows\build-mvp`, MSBuild 17.14.60; Vitalis.exe SHA-256 `0A63C49A04325657A0EFC41D1473875A9B8A86C7DF8EDE99343AB0468FCFC41D` |
| Tools | Windows PowerShell 5.1.26100.9818; `tools\windows\measure-idle.ps1`; `tools\windows\run-vitalis-idle.ps1` (one measured session, fresh data folder, log captured) |
| Run files | `validation\runs\*.md`; breakdown settings in `validation\runs\settings\` |

## Problems found (product code not edited)

1. **No sensor-read counter.** SC-001 asks that all-disabled indicators cause no sampling "verified by instrumentation". The code has no read counter, so that clause cannot be verified. The CPU evidence (run SC-004-B1) and the planner rule (hidden indicators need no sources, `crates\vitalis-core\src\planner.rs`) are the only evidence.
2. **tests.exe did not link on the first build.** `native\windows\Tests\ipc_tests.cpp` calls `vitalis::ipc::SettingsPageName` and related functions, and `native\windows\Platform\SettingsIpc.cpp` was created at 10:53, after the build had started. The `/t:Tests` build succeeded at 11:26 without any change by this task.
3. **Largest CPU cost is the GPU source.** At the default settings the GPU indicator alone accounts for about 14 ms of CPU per one-second tick, while the other five indicators together cost about 2 ms per tick (CPU 0.5, net 1.0, mem and disk 0.8). Optimize there first (see resource-baseline.md, Table 2).
4. **Screens-off event source is unconfirmed.** `native\windows\Vitalis\Host\PowerEvents.cpp` subscribes to `GUID_SESSION_DISPLAY_STATUS` for display off, not to `GUID_CONSOLE_DISPLAY_STATE`. Whether the first one fires on a plain screens-off (not only on lock) is not verified here; the owner's screens-off run for SC-006 must confirm it.
5. **Unexplained extra Vitalis process.** During the breakdown batch the helper's guard saw a Vitalis process at about 11:14 that was not its own (B3 to B6 were refused and then rerun, with the guard now waiting up to 30 s for a clear slot). A process was seen again once at 11:25:57 and was gone by 11:26:02. No duplicate-process warning appeared in any measured run, and the source was not identified (possibly the parallel VitalisSettings work).

## SC-001: idle CPU and private memory

**Criterion.** With the default indicators visible, no panel open and a 1 s interval, idle CPU and private memory are measured over 10 minutes and recorded. With every indicator disabled, the app causes no sampling at all, verified by instrumentation.

**Procedure.** resource-baseline.md, Procedure SC-001. T084 deviation: the default run was 5 minutes (orchestrator instruction); the criterion text says 10 minutes, so a 10-minute repeat is still needed for the record.

**Status.** `Recorded`. No budget set; not a Pass.

**Evidence.**
- `validation\runs\SC-001-default-2026-12-06.md` (5 min, 1 s, EcoQoS checked): Vitalis CPU avg 1.42 % of one logical CPU (P50 1.56, P95 1.58, max 6.34); 0.089 % of the machine. Private bytes avg 10.7 MiB, last 11.6 MiB (+0.8 MiB in the window). Working set avg 28.9 MiB. Handles avg 267. Threads avg 5.
- Disabled indicators: `validation\runs\SC-004-B1-all-hidden-2026-12-06.md`: Vitalis CPU 0.00 %, private bytes 8.5 MiB. The log has no sampling lines, only start, tray (no icons), tick interval and stop.
- The "no sampling, verified by instrumentation" clause is not verified (problem 1).

## SC-002: private memory returns after a panel or settings window closes

**Criterion.** After a panel or the settings window closes, private memory returns to within 2 MiB of the idle value measured before it opened. The one-time framework load on the first open is recorded separately.

**Procedure.** resource-baseline.md, Procedure SC-002.

**Status.** `Not run`.

**Evidence.** No panel or settings window exists in this build: `OnPopupOpen`, `OnPopupClose`, `OnOpenSettings` are stubs in `native\windows\Vitalis\Host\App.cpp` (W3 and W4). The one-time sampling load is visible in the data: about +2 MiB from the hidden baseline (8.5 MiB) to any run with a visible indicator (10.4 to 10.7 MiB, averages), see resource-baseline.md, Table 2.

## SC-003: memory and history storage over seven days

**Criterion.** After 7 days of continuous running (or a simulated equivalent), memory and history storage are within 2 MiB of their values after 1 day.

**Procedure.** resource-baseline.md, Procedure SC-003: daily 24-hour runs, plus `history.vtr` size at the end of each day.

**Status.** `Not run - needs owner`.

**Evidence.** Seven days of continuous running is owner work. Reference values from this session: `history.vtr` is 68 bytes with no indicators (B1) and 539,662 bytes after run A (six indicators); the file size is fixed by design (ADR 0005), so the day-1 and day-7 values should match.

## SC-004: optional readings never raise idle CPU

**Criterion.** Each disabled indicator or optional reading keeps or lowers idle CPU, and turning on frame rate or latency shows its measured cost.

**Procedure.** resource-baseline.md, Procedure SC-004.

**Status.** `Not run` (partial). Indicator costs are recorded; the optional readings (frame rate, latency) are not measured.

**Evidence.** Per-indicator costs (2-minute runs, 1 s interval, CPU % of one logical CPU, average): all hidden 0.00 (B1); CPU only 0.05 (B2); net down and up 0.10 (B3); GPU only 1.39 (B4); mem and disk:0 0.08 (B5); six defaults at 5 s 0.30 (B6). The six-indicator default at 1 s was 1.42 (run A). All subsets are at or below the default, so none raised CPU. The disabled-from-full-set check (default minus one indicator) was not run. Details: resource-baseline.md, Table 2.

## SC-005: EcoQoS on with no panel open, off with a panel open

**Criterion.** While no panel is open, the process reports EcoQoS execution-speed throttling on (checked with `GetProcessInformation(ProcessPowerThrottling)`), and it is off while a panel is open. `[Windows]`

**Procedure.** resource-baseline.md, Procedure SC-005: a 1-minute run with `-CheckEcoQoS` and no panel; then the same with a panel open for the whole run.

**Status.** `Not run`. Closed-panel half: Pass. Panel-open half: Not run (waits for W3).

**Evidence.**
- Closed panel: `validation\runs\SC-005-closed-2026-12-06.md`, EcoQoS "On (EcoQoS execution-speed throttling; ControlMask 0x5, StateMask 0x5)" at start and end. Run A reads the same at start and end.
- Log of run A: `efficiency: ecoqos-requested, throttled`.
- Panel-open half: `OnPopupOpen` is a stub, so `SetPanelOpen(true)` is not reached in this build.

## SC-006: no timer wakeups beyond one per minute while locked or the screens are off

**Criterion.** While the session is locked or the screens are off, Vitalis causes no wakeups from its own timers beyond one per minute.

**Procedure.** resource-baseline.md, Procedure SC-006 (owner-only: lock with Win+L for 10 minutes while `measure-idle.ps1 -CountThreadWakeups` runs; then the screens-off run).

**Status.** `Not run - needs owner`.

**Evidence (code path verified by reading; logic covered by unit tests only).**
- `native\windows\Vitalis\Host\PowerEvents.cpp`: `WM_WTSSESSION_CHANGE` lock and unlock call `ActivityTracker::setLocked`; `GUID_SESSION_DISPLAY_STATUS` 0 calls `setDisplayOff(true)`; `PBT_APMSUSPEND` and `PBT_APMRESUMEAUTOMATIC` call `setSuspended`.
- `native\windows\Vitalis\Host\App.cpp`, `SetPaused(true)`: `window_->StopTick()` and `core_->SetActivity(VT_PAUSED)`; a resume restarts the tick and does one tick.
- `native\windows\Platform\ActivityTracker.cpp` pause logic: unit tests `native\windows\Tests\activity_tracker_tests.cpp`, 10 tests, all pass in the 226-test run (0 failed). The event wiring from PowerEvents to SetPaused to StopTick has no unit test.
- Problem 4 (screens-off GUID) must be confirmed in the owner run.

## SC-007: readings match Task Manager and Activity Monitor

**Criterion.** Readings match the system tools (Task Manager on Windows, Activity Monitor on macOS) within 3 percentage points for usage and 5% for rates, sampled at the same moments.

**Procedure.** Not part of T084. The accuracy record is `validation\accuracy.md`.

**Status.** `Not run`.

**Evidence.** None in this run. No simultaneous Task Manager reading was taken.

## SC-008: tray icons pixel-exact at 100, 125, 150, 200 and 250 percent

**Criterion.** Tray icons are pixel-exact (no stretched bitmap) at 100%, 125%, 150%, 200% and 250% scale on light and dark taskbars. `[Windows]`

**Procedure.** At the current scale (125%): run `native\windows\build-mvp\Release\x64\tests.exe tray_renderer`. Real scales (owner): Settings > System > Display > Scale, set 100, 125, 150, 200 and 250 percent in turn; at each, check the Vitalis tray icons in the taskbar for crispness with the light and the dark Windows mode (Settings > Personalization > Colors, default Windows mode). Return the scale to 125 percent afterwards.

**Status.** `Not run - needs owner` (real scales). Partial at the current scale: the renderer tests pass.

**Evidence.**
- `tests.exe tray_renderer`: 29 tests, 0 failed (11 of them golden tests, one per golden case, comparing with `native\windows\Tests\golden`, at the sizes 16, 20, 24, 32, 40 and 48 px, light and dark).
- Full `tests.exe`: 226 tests, 0 failed.
- Current scale 125% corresponds to the 20 px tray size. The golden tests check the renderer output, not the on-screen result, so the taskbar check is still owner work.

## SC-009: panel opens within 150 ms of hover, with the selected history range

**Criterion.** A panel opens within 150 ms of hover and shows the selected history range, including the 7-day range, immediately.

**Procedure.** Not run in T084 (panels are W3).

**Status.** `Not run`.

**Evidence.** Panel code is a stub (`App.cpp`, `OnPopupOpen`).

## SC-010: history survives app and system restarts

**Criterion.** History from before an app restart and before a system restart is visible in the panels afterwards.

**Procedure.** Not run in T084 (needs the panels, W3).

**Status.** `Not run`.

**Evidence.** Not measured. The history file persists between runs (`history.vtr` is written in the data folder); the panels that would show it do not exist yet.

## SC-011: settings change the indicator within one update interval and survive a restart

**Criterion.** Every module, style, threshold, disk selection and alert-color option in Settings changes the indicator within one update interval and survives an app restart.

**Procedure.** Not run in T084 (Settings window is W4). The settings file contract is exercised by the breakdown runs: the six hand-written `settings.json` files were read without the corrupt-file fallback (see the run notes, "Corrupt files: none").

**Status.** `Not run`.

**Evidence.** `validation\runs\settings\*.json`. Each breakdown run file records the settings hash, "Corrupt files: none", and the number of "tray icon added" log lines, which equals the visible indicators (B1 0, B2 1, B3 2, B4 1, B5 2, B6 6; the default run A 6).

## SC-012: every interface string exists in pt-BR and en-US

**Criterion.** Every interface string exists in pt-BR and en-US, and no string is shown untranslated.

**Procedure.** Strings parity test (`native\windows\Tests\strings_parity_tests.cpp`) and a visual check of every string (owner).

**Status.** `Not run`.

**Evidence.** The 10 strings tests (`strings_resw_*`, from `strings_parity_tests.cpp`) are in the 226-test run, which had 0 failures. The visual check of every string was not done.

## SC-013: shared core builds and passes its tests with no platform code outside the platform modules

**Criterion.** The shared core builds and passes its tests with no platform-specific code outside the platform modules, so the macOS phases start from a working core.

**Procedure.** `cargo test` of `vitalis-core`, and a scan for platform code outside the platform modules.

**Status.** `Not run`.

**Evidence.** The core was built in Release (MSBuild step `cargo build -p vitalis-core --release`); its tests and the scan were not run in T084.

## SC-014: network traffic only for the update check and latency when enabled

**Criterion.** A network capture over a full session shows only the update check, plus latency traffic when, and only when, latency is enabled.

**Procedure.** Network capture over a full session (owner), with latency disabled.

**Status.** `Not run`.

**Evidence.** Not measured in T084.
