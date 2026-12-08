# Windows validation checklist

Companion to [resource-baseline.md](resource-baseline.md), which holds the procedures and the measured tables. This file gives one section per success criterion (SC-001 to SC-014) with the criterion text, the procedure, the status and the evidence.

Status values: `Not run`, `Pass`, `Fail`, `Partial`, `Not run - needs owner`. `Recorded` is used only for SC-001, where the owner set no fixed budget: the numbers are the baseline, and the result is not a Pass. `Partial` means that part of the criterion is recorded and the rest is not run or not decided; a Partial is never a Pass.

## Run environment (T084, 2026-12-06)

| Item | Value |
|---|---|
| Machine | KSDESK, AMD Ryzen 7 9800X3D (8 cores, 16 logical processors), 61.6 GiB, 2 GPUs (AMD Radeon(TM) Graphics, NVIDIA GeForce RTX 4080 SUPER) |
| OS | Microsoft Windows 11 Pro 10.0.26300 (build 26300) |
| Display | Scale 125% (system DPI 120, read with GetDpiForSystem), primary 3840x2160, dark taskbar |
| Build | Release x64, `native\windows\build-mvp`, MSBuild 17.14.60; Vitalis.exe SHA-256 `0A63C49A04325657A0EFC41D1473875A9B8A86C7DF8EDE99343AB0468FCFC41D` |
| Tools | Windows PowerShell 5.1.26100.9818; `tools\windows\measure-idle.ps1`; `tools\windows\run-vitalis-idle.ps1` (one measured session, fresh data folder, log captured) |
| Run files | `validation\runs\*.md`; breakdown settings in `validation\runs\settings\` |

## Session state of 2026-12-06 (T096, T108, T112 automated run)

Machine and build for this part: KSDESK, the same Windows build and CPU as above. Display scale 125 % (AppliedDPI 120, read from the registry). The binaries used are the Release package `dist\Vitalis\Vitalis.exe` (SHA-256 `5B25D86905044A41A38F4B0E03DC27707E9BF70944D61E67078E33621C466872`, written 18:58:48) and `dist\Vitalis\VitalisSettings.exe` (SHA-256 `D41C1E1E741BAFDD44408968B60AE786C8E91CFFB736782809284A2AB2AAB9F4`). The T084 binary `native\windows\build-mvp` no longer exists in the tree.

- **The desktop was not available from about 19:35 local time.** `LogonUI.exe` was running, a full-screen capture of the primary display averaged 0.7 of 255 (black) at 19:52 and again at 19:54, and the System log has Kernel-Power session transitions 43 to 45 at 19:34:57 and 45 to 46 at 19:35:57. Whether the session was locked, the display was off or both could not be told apart without elevation. The session stayed active in `quser`. In the control run the foreground process was `LockApp` (the Windows lock screen), so the session was locked; whether the display was also off could not be told apart without elevation.
- **Vitalis paused at start in every run made in that state.** `vitalis.log` has `clock paused` 41 to 55 ms after `first-run hint shown` in three of three runs: the GPU panel run, the control cost run, and a run of the older `build-pl1` binary. A paused tick means no sampling, no latency probe and no frame-rate session. The T084 runs, made with the screen on, have no such line.
- **Consequence.** The steps that need the unlocked desktop (SC-004 optional readings, SC-009 panel timing, SC-011 settings UI, a panel screenshot, the SC-005 panel-open record) are `Not run - needs owner` with this reason. The runs made in the paused state are kept, marked as invalid, in `validation\runs\T096-gpu-panel-2026-12-06.md` and `validation\runs\SC-004-T112-control-2026-12-06.md`. The owner has to unlock the session and wake the screen, then the scripts in `tools\windows\validate\` can be run again.

**Findings to act on (2026-12-06):**

- (a) Clock paused seen after the panel opened on an unlocked session. Investigated 2026-12-06: no defect found. The pause at start is the initial value of GUID_SESSION_DISPLAY_STATUS (0 = display off), delivered 37 to 55 ms after start; the earlier log did not say which signal paused the clock. The log now has one line per transition: `clock paused: reason=<lock|display|suspend> code=<n>`. The unlocked case is not confirmed by a run: the session was locked when it was reproduced. Owner check: screen on and session unlocked, `Vitalis.exe --exit-after 30` with `VITALIS_DATA_DIR=<temp>` and `VITALIS_NO_LOGIN_ITEM=1`: expect no `clock paused` line.
- (b) `--exit-after` does not fire while the clock is paused (problem 6). Fixed in e7b0bf2: the deadline has its own timer.
- (c) Private memory 67.1 MiB average with the GPU panel open (`runs\T096-gpu-panel-2026-12-06.md`), against 10.6 MiB average (last sample 10.5 MiB) with no panel in the paused control run (`runs\SC-004-T112-control-2026-12-06.md`). Re-measure after the panel closes (SC-002) with the session unlocked. Open 2026-12-06.
- (d) Lock state at start is not queried: if Vitalis starts while the session is locked and the screen is still on, the clock runs until the screen turns off or a lock event arrives (possible fix: `WTSQuerySessionInformation` with `WTSSessionInfoEx` at registration). Open, low priority.
- (e) Open item 4 of this checklist (whether `GUID_SESSION_DISPLAY_STATUS` fires on a plain screens-off) is still unresolved.

## Problems found (product code not edited)

1. **No sensor-read counter.** SC-001 asks that all-disabled indicators cause no sampling "verified by instrumentation". The code has no read counter, so that clause cannot be verified. The CPU evidence (run SC-004-B1) and the planner rule (hidden indicators need no sources, `crates\vitalis-core\src\planner.rs`) are the only evidence.
2. **tests.exe did not link on the first build.** `native\windows\Tests\ipc_tests.cpp` calls `vitalis::ipc::SettingsPageName` and related functions, and `native\windows\Platform\SettingsIpc.cpp` was created at 10:53, after the build had started. The `/t:Tests` build succeeded at 11:26 without any change by this task.
3. **Largest CPU cost is the GPU source.** At the default settings the GPU indicator alone accounts for about 14 ms of CPU per one-second tick, while the other five indicators together cost about 2 ms per tick (CPU 0.5, net 1.0, mem and disk 0.8). Optimize there first (see resource-baseline.md, Table 2).
4. **Screens-off event source is unconfirmed.** `native\windows\Vitalis\Host\PowerEvents.cpp` subscribes to `GUID_SESSION_DISPLAY_STATUS` for display off, not to `GUID_CONSOLE_DISPLAY_STATE`. Whether the first one fires on a plain screens-off (not only on lock) is not verified here; the owner's screens-off run for SC-006 must confirm it.
5. **Unexplained extra Vitalis process.** During the breakdown batch the helper's guard saw a Vitalis process at about 11:14 that was not its own (B3 to B6 were refused and then rerun, with the guard now waiting up to 30 s for a clear slot). A process was seen again once at 11:25:57 and was gone by 11:26:02. No duplicate-process warning appeared in any measured run, and the source was not identified (possibly the parallel VitalisSettings work).

6. **`--exit-after` does not fire while the clock is paused.** The exit timer is checked in the tick handler (`native\windows\Vitalis\Host\App.cpp`, `OnTick`, `exitAtMs_`). A paused clock keeps the process running past its timer, so the diagnostic runs of 2026-12-06 that were paused did not exit and had to be stopped by the helper. The product behavior when the user runs the app is not changed by this, but automated runs must not assume the timer. Fixed in e7b0bf2 (the deadline has its own timer).
7. **Superseded 2026-12-06: the provider exists since 99424e8; the run used an older build. Re-run with `tools\windows\validate\walk-uia.ps1` on a current build.** Original observation (older build): ~~The panel exposes no UI Automation children. The GPU panel window (`Vitalis.Panel`) has one unnamed pane and no child elements, so neither the GPU columns nor the range selector can be checked through UI Automation. The UIA provider (T094) is not started.~~
8. **Panel open time in the debug path: 153.6 ms** for the GPU panel, in one sample (log line `panel: opened gpu in 153.6 ms`, 2026-12-06 19:42, paused session). This is above the 150 ms budget, but it is one sample, measured from the debug open call and not from a click, in a paused session. It is not an SC-009 result.
9. **Closed 2026-12-06: plan.md was corrected; latency and frame rate are wired in daf02ac.** Original note: ~~plan.md, T112 note is out of date. It says latency and frame rate are not wired into `crates\vitalis-sensors\src\windows\mod.rs`. The code wires them now (`windows\mod.rs` lines 242 to 253, `crates\vitalis-core\src\engine.rs` lines 303 to 304, `planner.rs` lines 72 to 78). Not changed here.~~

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

**Evidence.** ~~No panel or settings window exists in this build: `OnPopupOpen`, `OnPopupClose`, `OnOpenSettings` are stubs in `native\windows\Vitalis\Host\App.cpp` (W3 and W4).~~ Superseded 2026-12-06: the panels, the settings window launch and click and keyboard open exist at HEAD (`App.cpp` OnPopupOpen, OnPopupClose, OnOpenSettings and OnSelect have bodies). The SC-002 measurement itself is not run, see "Session state of 2026-12-06". The one-time sampling load is visible in the data: about +2 MiB from the hidden baseline (8.5 MiB) to any run with a visible indicator (10.4 to 10.7 MiB, averages), see resource-baseline.md, Table 2.

## SC-003: memory and history storage over seven days

**Criterion.** After 7 days of continuous running (or a simulated equivalent), memory and history storage are within 2 MiB of their values after 1 day.

**Procedure.** resource-baseline.md, Procedure SC-003: daily 24-hour runs, plus `history.vtr` size at the end of each day.

**Status.** `Not run - needs owner`.

**Evidence.** Seven days of continuous running is owner work. Reference values from this session: `history.vtr` is 68 bytes with no indicators (B1) and 539,662 bytes after run A (six indicators); the file size is fixed by design (ADR 0005), so the day-1 and day-7 values should match.

## SC-004: optional readings never raise idle CPU

**Criterion.** Each disabled indicator or optional reading keeps or lowers idle CPU, and turning on frame rate or latency shows its measured cost.

**Procedure.** resource-baseline.md, Procedure SC-004.

**Status.** `Partial`. The indicator costs from T084 are recorded and show no subset above the default (see the evidence), but the disabled-from-full-set check was not run, and the optional readings (frame rate, latency) are `Not run - needs owner`. The T112 runs of 2026-12-06 are invalid: the tick was paused (see "Session state of 2026-12-06"). Frame rate and latency have no measured cost yet. The criterion is not a Pass.

**T112 run of 2026-12-06 (control only, invalid).** `validation\runs\SC-004-T112-control-2026-12-06.md`: 2 min, default settings, EcoQoS checked, `clock paused` in the log, CPU 0.00 %. The latency and frame-rate runs (`validation\runs\settings\T112-latency-gateway.json`, `T112-fps-on.json`) were not made, because a paused tick does not request either reading. Run them with the unlocked desktop using `tools\windows\validate\run-optional-cost.ps1`.

**Evidence.** Per-indicator costs (2-minute runs, 1 s interval, CPU % of one logical CPU, average): all hidden 0.00 (B1); CPU only 0.05 (B2); net down and up 0.10 (B3); GPU only 1.39 (B4); mem and disk:0 0.08 (B5); six defaults at 5 s 0.30 (B6). The six-indicator default at 1 s was 1.42 (run A). All subsets are at or below the default, so none raised CPU in these runs. The disabled-from-full-set check (default minus one indicator) was not run, so SC-004 stays Partial. Details: resource-baseline.md, Table 2.

## SC-005: EcoQoS on with no panel open, off with a panel open

**Criterion.** While no panel is open, the process reports EcoQoS execution-speed throttling on (checked with `GetProcessInformation(ProcessPowerThrottling)`), and it is off while a panel is open. `[Windows]`

**Procedure.** resource-baseline.md, Procedure SC-005: a 1-minute run with `-CheckEcoQoS` and no panel; then the same with a panel open for the whole run.

**Status.** `Not run - needs owner` for the panel-open half to be recorded unlocked. Closed-panel half: Pass (T084, unlocked). Panel-open half: observed 2026-12-06 in the paused session, EcoQoS "Off (explicitly disabled)" at start and end with the GPU panel open (`validation\runs\T096-gpu-panel-2026-12-06.md`); the closed-panel reading of the same package in the same paused session was "On" at start and end (`validation\runs\SC-004-T112-control-2026-12-06.md`). These two readings are not a Pass until repeated with the desktop unlocked.

**Evidence.**
- Closed panel: `validation\runs\SC-005-closed-2026-12-06.md`, EcoQoS "On (EcoQoS execution-speed throttling; ControlMask 0x5, StateMask 0x5)" at start and end. Run A reads the same at start and end.
- Log of run A: `efficiency: ecoqos-requested, throttled`.
- ~~Panel-open half: `OnPopupOpen` is a stub, so `SetPanelOpen(true)` is not reached in this build.~~ Superseded 2026-12-06: `OnPopupOpen` has a body at HEAD. The panel-open reading is in the Status above and is not a Pass.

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

**Status.** `Partial` (2026-12-07). The accuracy run (`validation\accuracy.md`, 30 seconds, `Get-Counter` against the performance counters of Task Manager) has 10 of 11 SC-007 readings within tolerance; the CPU reading against `% Processor Utility` fails (mean difference 2.09 pp, 23 of 30 seconds within 3 pp). Which CPU counter is the reference is an open owner decision. The two GPU video memory rows come from a run with no run file. This is not a Pass.

**Evidence.** `validation\accuracy.md`: the results table, the per-second values and the explanation of the Fail.

## SC-008: tray icons pixel-exact at 100, 125, 150, 200 and 250 percent

**Criterion.** Tray icons are pixel-exact (no stretched bitmap) at 100%, 125%, 150%, 200% and 250% scale on light and dark taskbars. `[Windows]`

**Procedure.** At the current scale (125%): run `native\windows\build-mvp\Release\x64\tests.exe tray_renderer`. Real scales (owner): Settings > System > Display > Scale, set 100, 125, 150, 200 and 250 percent in turn; at each, check the Vitalis tray icons in the taskbar for crispness with the light and the dark Windows mode (Settings > Personalization > Colors, default Windows mode). Return the scale to 125 percent afterwards.

**Status.** `Not run - needs owner` (real scales). Partial at the current scale: the renderer tests pass.

**Evidence.**
- `tests.exe tray_renderer`: 29 tests, 0 failed (11 of them golden tests, one per golden case, comparing with `native\windows\Tests\golden`, at the sizes 16, 20, 24, 32, 40 and 48 px, light and dark).
- Full `tests.exe`: 226 tests, 0 failed.
- Current scale 125% corresponds to the 20 px tray size. The golden tests check the renderer output, not the on-screen result, so the taskbar check is still owner work.

## SC-009: panel opens within 150 ms of a click, with the selected history range

**Criterion.** A panel opens within 150 ms of a click (or Enter or Space) on its indicator, and shows the selected history range, including the 7-day range, immediately. Hovering shows only the system tooltip (owner decision, 2026-12-06).

**Procedure.** T096 (2026-12-06): debug open of the GPU panel with `--debug-open-panel gpu`, the open time from the log (`panel: opened gpu ... ms`, measured in the app from the open call to the first paint), and a real click on a tray icon by the owner.

**Status.** `Not run - needs owner` (real click and Enter or Space on a tray icon, Narrator and Accessibility Insights, 7-day range check, unlocked timing). The timing row below is an observation, not a result.

**Evidence.**
- 2026-12-06 19:42, `validation\runs\T096-gpu-panel-2026-12-06.md`: `panel: opened gpu in 153.6 ms` (one sample, paused session; above 150 ms; see problem 8). The UI Automation tree of that run had no panel content (problem 7, superseded for the disk panel: its tree was read on a current build on 2026-12-06, see the run file; the GPU panel has not been walked yet), so the range selector and the 7-day range could not be read or selected in that run.
- Not run: the real click on a tray icon (needs the owner at the desktop), Narrator, Accessibility Insights.
- Not run: the GPU columns visually. The screenshot step of `tools\windows\validate\run-panel-check.ps1` was added after this run and needs the unlocked desktop.

## SC-010: history survives app and system restarts

**Criterion.** History from before an app restart and before a system restart is visible in the panels afterwards.

**Procedure.** Not run in T084 (needs the panels, W3).

**Status.** `Not run`.

**Evidence.** Not measured. The history file persists between runs (`history.vtr` is written in the data folder); the panels that would show it do not exist yet.

## SC-011: settings change the indicator within one update interval and survive a restart

**Criterion.** Every module, style, threshold, disk selection and alert-color option in Settings changes the indicator within one update interval and survives an app restart.

**Procedure.** Not run in T084 (Settings window is W4). T108 (2026-12-06) was planned as UI Automation on `VitalisSettings.exe` (toggle, style, threshold and alert-colour controls on the Indicators page), measuring the time from the change to the resident log line `layout applied, revision N`, then a restart check. It was not run, see Status. The settings file contract is exercised by the breakdown runs: the six hand-written `settings.json` files were read without the corrupt-file fallback (see the run notes, "Corrupt files: none").

**Status.** `Not run - needs owner` (the Settings UI needs the unlocked desktop; the T108 UI run was not made on 2026-12-06). The settings-file evidence below is from T084.

**Evidence.** `validation\runs\settings\*.json`. Each breakdown run file records the settings hash, "Corrupt files: none", and the number of "tray icon added" log lines, which equals the visible indicators (B1 0, B2 1, B3 2, B4 1, B5 2, B6 6; the default run A 6).

## SC-012: every interface string exists in pt-BR and en-US

**Criterion.** Every interface string exists in pt-BR and en-US, and no string is shown untranslated.

**Procedure.** Strings parity test (`native\windows\Tests\strings_parity_tests.cpp`) and a visual check of every string (owner). T108 (2026-12-06) ran the automated part: `tests.exe strings` and a key comparison of the .resw files, in `validation\runs\SC-012-strings-2026-12-06.md`.

**Status.** `Not run - needs owner` for the visual check of every string. The automated part passed on 2026-12-06: `tests.exe strings` 14 tests run, 0 failed, and the pt-BR and en-US .resw files had the same 240 keys with no empty value, at that time 11 files per language (`validation\runs\SC-012-strings-2026-12-06.md`). The 2026-12-07 recount of the tree has 14 .resw files per language and 289 data entries per language, with the same keys in both languages and no empty value; it ran no tests (`validation\runs\SC-012-strings-2026-12-07.md`). The 2026-12-06 counts are superseded by that record.

**Evidence.** The 10 strings tests (`strings_resw_*`, from `strings_parity_tests.cpp`) are in the 226-test run, which had 0 failures. The visual check of every string was not done.

## SC-013: shared core builds and passes its tests with no platform code outside the platform modules

**Criterion.** The shared core builds and passes its tests with no platform-specific code outside the platform modules, so the macOS phases start from a working core.

**Procedure.** `cargo test` of `vitalis-core`, and a scan for platform code outside the platform modules.

**Status.** `Not run`.

**Evidence.** The core was built in Release (MSBuild step `cargo build -p vitalis-core --release`); its tests and the scan were not run in T084.

## SC-014: network traffic only for the update check and latency when enabled

**Criterion.** A network capture over a full session shows only the update check, plus latency traffic when, and only when, latency is enabled.

**Procedure.** Network capture over a full session (owner), with latency disabled. `pktmon` needs elevation, and this session is not elevated.

**Status.** `Not run - needs owner` (pktmon capture, elevated). Latency-on traffic was not observed on 2026-12-06 either: the latency run needs the unlocked desktop (a paused tick does not start the probe).

**Evidence.** Not measured in T084.

## Network panel link row (not an SC criterion)

**Status.** `Not run - needs owner` (the Network panel link row on a Wi-Fi machine: the standard, the band and the channel).

**Evidence.** On the development machine the Ethernet branch read 1 Gbps in the sensors smoke test (`crates\vitalis-sensors\tests\windows_smoke.rs`, `NET_LINK`). That is a smoke test, not a validation record, and it does not make this item a Pass.
