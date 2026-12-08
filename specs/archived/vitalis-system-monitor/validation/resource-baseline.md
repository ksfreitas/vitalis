# Resource baseline

Status: Windows measurements of T084 are recorded (2026-12-06, last section). SC-001 is recorded; SC-004 is Partial (indicator costs recorded, the disabled-from-full-set check and the optional readings are not run); the closed-panel half of SC-005 is measured; SC-008 is run at the current scale (125 %); SC-006 and the real-scale part of SC-008 need the owner; W3 code is committed; SC-002 and the open-panel half of SC-005 are not measured yet: the 2026-12-06 runs were taken with the desktop locked (the clock was paused) and are invalid. The owner repeats them unlocked (see windows-checklist.md, Session state of 2026-12-06). T117 still covers the full Windows validation (24-hour run, locked-session checks). Per-criterion status: [windows-checklist.md](windows-checklist.md).

## Purpose

This file records the idle resource measurements that the spec asks for (SC-001 to SC-006), for Windows and macOS, with the exact procedure used, so that each result can be repeated. The Windows results come from `tools/windows/measure-idle.ps1`. Every run writes a Markdown block to the console and, with `-OutputPath`, to a file. Save each run's file in `validation\runs\` (the script creates the folder), named after the criterion and the date, for example `validation\runs\SC-001-2026-12-10.md`.

## Machine

### Windows (the measurement desktop)

| Item | Value |
|---|---|
| Computer | KSDESK |
| CPU | AMD Ryzen 7 9800X3D, 8 cores, 16 logical processors |
| Memory | 61.6 GiB |
| Mainboard | B650M AORUS ELITE AX |
| GPUs | AMD Radeon(TM) Graphics (integrated); NVIDIA GeForce RTX 4080 SUPER |
| OS | Microsoft Windows 11 Pro, 10.0.26300 (build 26300) |
| Display scale and monitors | 125 % (system DPI 120, read with GetDpiForSystem on 2026-12-06); primary 3840x2160; dark taskbar. Each run file names its settings. |

### Menu bar update cost, 2026-12-08 (not SC-001)

Machine: Mac17,12, Apple M5 Pro, macOS 27.2.1, two displays.

Method: `tools/tests/measure-menubar-cpu.sh`, with a 10 s warm-up, a 20 s measured window, a temporary folder as `VITALIS_DATA_DIR`, and a seeded configuration of seven indicators (the two network ones share one item), with latency off and no panel open. Units: % of one core.

| Build | Interval | Result | Run file |
|---|---|---|---|
| Before: commit d2a44cb plus uncommitted work | 1 s | 2.85% and 3.05% (two runs) | [before](runs/menubar-cpu-macos-2026-12-08-before.md), [before-2](runs/menubar-cpu-macos-2026-12-08-before-2.md) |
| After: layer presentation (ADR 0014) | 1 s | 0.62% | [after](runs/menubar-cpu-macos-2026-12-08-after.md) |
| After: layer presentation (ADR 0014) | 3 s | 0.25% | [after-3s](runs/menubar-cpu-macos-2026-12-08-after-3s.md) |

There is no before run at 3 s, so the 3 s result is not compared. These runs are not SC-001, which is a 10-minute idle run (Procedure SC-001). Each file is one run on one Mac. SC-001 to SC-006 for macOS stay Not run, and the macOS cells of the Results table are unchanged.

## Common setup

1. Build the release app: `msbuild native\windows\Vitalis.sln /p:Configuration=Release /p:Platform=x64 /restore`, then start `native\windows\build\Release\x64\Vitalis.exe`.
2. Unless a procedure says otherwise, use the default indicators, a 1 s interval, no panel open and no settings window open.
3. Close the applications that you started for the run, and do not use the machine during a run.
4. Run the script from the repository root. The script never starts a process; Vitalis must already be running.
5. For a measured Vitalis session, use `tools\windows\run-vitalis-idle.ps1 -OutputPath <file.md> [-SettingsPath <settings.json>] [-Minutes N] [-IntervalSeconds N] [-CheckEcoQoS]`. It starts Vitalis with a fresh data folder and `VITALIS_NO_LOGIN_ITEM=1`, waits 20 s, runs the measurement, lets Vitalis exit by `--exit-after`, and appends the run notes (exit state, data folder files, settings hash, verbatim `vitalis.log`). It refuses to run while another Vitalis instance is present.

Script summary: `tools\windows\measure-idle.ps1 [-Minutes 10] [-IntervalSeconds 5] [-ProcessName Vitalis] [-OutputPath <file>] [-CheckEcoQoS] [-CountThreadWakeups]`. It samples the target's CPU (as a share of one logical CPU and of the whole machine), private bytes, working set, handles and threads, and Explorer's CPU. The window is 1 to 1440 minutes.

## Procedures

### Procedure SC-001: idle CPU and private memory

Criterion: with the default indicators visible, no panel open and a 1 s interval, idle CPU and private memory are measured over 10 minutes and recorded. With every indicator disabled, the app causes no sampling at all, verified by instrumentation.

1. Start Vitalis with the default indicators and a 1 s interval. Wait 2 minutes for the steady state.
2. Run:

   ```
   powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\measure-idle.ps1 -Minutes 10 -IntervalSeconds 1 -CheckEcoQoS -OutputPath specs\vitalis-system-monitor\validation\runs\SC-001-default.md
   ```

3. Record the Vitalis CPU rows (average and P95) and the private bytes row (average and last value) in the results table.
4. Disable every indicator in the settings, wait 2 minutes, and run the same command with `-OutputPath specs\vitalis-system-monitor\validation\runs\SC-001-none.md`.
5. The "no sampling at all" part needs the instrumentation that the app provides (a count of sensor reads). The script cannot see it. Record that count in the run notes, not in the script output.

### Procedure SC-002: private memory returns after a panel or settings closes

Criterion: after a panel or the settings window closes, private memory returns to within 2 MiB of the idle value measured before it opened. The one-time framework load on the first open is recorded separately.

1. Idle value before opening: run `-Minutes 2 -IntervalSeconds 5 -OutputPath specs\vitalis-system-monitor\validation\runs\SC-002-before.md`, and note the last private bytes value.
2. Open one panel (or the settings window) and keep it open for 1 minute. Close it.
3. Wait 30 seconds, then run `-Minutes 2 -IntervalSeconds 5 -OutputPath specs\vitalis-system-monitor\validation\runs\SC-002-after.md`.
4. Pass when the difference between the last private bytes value of the after run and of the before run is at most 2 MiB. Repeat for each panel and for the settings window.
5. Measure the first open separately: start the run before the first open, and record the step up in private bytes.

### Procedure SC-003: memory and history storage over seven days

Criterion: after 7 days of continuous running (or a simulated equivalent), memory and history storage are within 2 MiB of their values after 1 day.

1. The script's window is limited to 1440 minutes, so run it once per day: `-Minutes 1440 -IntervalSeconds 60 -OutputPath specs\vitalis-system-monitor\validation\runs\SC-003-day1.md` after the first day, and the same with `SC-003-day7.md` after the seventh day. Each run's last private bytes value is the memory value.
2. Storage: record the size of the history file at the end of each day: `(Get-Item "$env:LOCALAPPDATA\Vitalis\history.vtr").Length`.
3. Pass when the day 7 values differ from the day 1 values by at most 2 MiB each.
4. Simulated equivalent, if seven days are not available: the crate test for the simulated seven-day history run (T044) covers the storage side. The memory side still needs a real run.

### Procedure SC-004: optional readings never raise idle CPU

Criterion: each disabled indicator or optional reading keeps or lowers idle CPU, and turning on frame rate or latency shows its measured cost.

1. Baseline with every optional reading off: `-Minutes 10 -IntervalSeconds 1 -OutputPath specs\vitalis-system-monitor\validation\runs\SC-004-base.md`.
2. Turn on one optional reading (frame rate or latency) and repeat with a file name for it, for example `SC-004-framerate.md`.
3. Turn on or off each indicator in the same way.
4. Pass for a disabled reading when its average CPU is at or below the baseline. For each enabled reading, record the difference from the baseline as its cost.

### Procedure SC-005: EcoQoS on while no panel is open, off while a panel is open

Criterion: while no panel is open, the process reports EcoQoS execution-speed throttling on (checked with `GetProcessInformation(ProcessPowerThrottling)`), and it is off while a panel is open.

1. No panel open: run `-Minutes 1 -IntervalSeconds 5 -CheckEcoQoS -OutputPath specs\vitalis-system-monitor\validation\runs\SC-005-closed.md`. Pass when the start and end rows read `On (EcoQoS execution-speed throttling ...)`.
2. Panel open: open a panel and keep it open for the whole run. A panel opens by a click on its indicator, or by Enter or Space on the focused indicator, and closes only by a click outside it, by Esc, or by a second click on the same indicator (contracts.md, "Panel"; owner decision, 2026-12-06). Do not click outside the panel or press Esc during the run. Then run `-Minutes 1 -IntervalSeconds 5 -CheckEcoQoS -OutputPath specs\vitalis-system-monitor\validation\runs\SC-005-open.md`. Pass when the rows read `Off (explicitly disabled ...)`.

### Procedure SC-006: no timer wakeups beyond one per minute while locked or the screens are off

Criterion: while the session is locked or the screens are off, Vitalis causes no wakeups from its own timers beyond one per minute.

This procedure is owner-only. The script cannot lock the session by itself. The counters keep working while the session is locked, because the process runs in the user session.

1. Start Vitalis and make sure no panel and no settings window are open.
2. In a console, start the run: `powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\measure-idle.ps1 -Minutes 10 -IntervalSeconds 5 -CountThreadWakeups -OutputPath specs\vitalis-system-monitor\validation\runs\SC-006-locked.md`.
3. Within a few seconds, lock the session (Win+L). Keep it locked until the window ends, then unlock.
4. Read the average of `thread context switches per second (wakeup proxy)`. Every timer wakeup produces at least one thread context switch, so a switch rate of at most 1/60 per second (0.0167) over the window means at most one timer wakeup per minute. Pass when the average is at or below 0.0167. Otherwise the result is Inconclusive, and an ETW timer trace is needed to separate timer wakeups from other waits.
5. Screens off: repeat steps 1 and 2 without locking. Turn the display off (power button or the power settings) for the whole run, then turn it on again. Use a file name such as `SC-006-screens-off.md`.

## Results

| Criterion | Procedure | Windows result | macOS result |
|---|---|---|---|
| SC-001: idle CPU and private memory over 10 minutes; no sampling with every indicator disabled | Procedure SC-001 | Recorded (5-minute run; the no-sampling clause has no instrumentation, see the last section) | Not run (needs a Mac) |
| SC-002: private memory returns within 2 MiB after a panel or settings closes | Procedure SC-002 | Not run (W3 is committed; the 2026-12-06 runs were taken with the desktop locked and are invalid; owner repeats unlocked) | Not run (needs a Mac) |
| SC-003: memory and history storage within 2 MiB after 7 days | Procedure SC-003 | Not run - needs owner (7 days) | Not run (needs a Mac) |
| SC-004: optional readings never raise idle CPU | Procedure SC-004 | Partial (indicator costs recorded; the disabled-from-full-set check and the optional readings are not run) | Not run (needs a Mac) |
| SC-005: EcoQoS on with no panel open, off with a panel open | Procedure SC-005 | Not run (closed-panel half Pass; panel-open half not measured yet (2026-12-06 reading was taken in a locked session; see windows-checklist.md)) | Not run (needs a Mac) |
| SC-006: no timer wakeups beyond one per minute while locked or the screens are off | Procedure SC-006 | Not run - needs owner (pause logic verified by unit tests only) | Not run (needs a Mac) |

SC-005 is marked Windows-only in the spec. Its macOS cell stays in the table so every criterion has the same columns.

## Measured values, Windows, 2026-12-06 (T084)

Machine and build: the Windows table above, and the run environment in [windows-checklist.md](windows-checklist.md). Vitalis.exe is the Release x64 build in `native\windows\build-mvp` (SHA-256 `0A63C49A04325657A0EFC41D1473875A9B8A86C7DF8EDE99343AB0468FCFC41D`).

Method. Each Vitalis run used a new `VITALIS_DATA_DIR` folder, `VITALIS_NO_LOGIN_ITEM=1`, a 20 s warm-up, the window of `measure-idle.ps1`, and an exit by `--exit-after` (`tools\windows\run-vitalis-idle.ps1`). The Explorer baseline ran with no Vitalis and measured the shell process (PID 10500, `C:\WINDOWS\Explorer.EXE`), which the script picks among the two `explorer.exe` processes. Units: CPU as % of one logical CPU (% of the machine = the value / 16) and memory in MiB. Process CPU time is counted in 15.6 ms ticks, so with 1 s samples one tick reads 1.56 %; use the window averages, not single samples. Every configuration was run once.

### Table 1: runs (averages unless marked)

| Run file | Configuration | Window; Vitalis tick; sampling | Vitalis CPU % of one core: avg / P50 / P95 / max | Vitalis CPU % of machine, avg | Private MiB: avg / last | Working set MiB, avg | Handles, avg | Threads, avg | Explorer CPU % of one core: avg (P95) |
|---|---|---|---|---|---|---|---|---|---|
| `SC-001-explorer-baseline` | no Vitalis; the target is explorer | 5 min; none; 1 s | - | - | - | - | - | - | 0.49 (1.58) |
| `SC-001-default` | six defaults (cpu, gpu, mem, disk:0, net.down, net.up) | 5 min; 1 s; 1 s | 1.42 / 1.56 / 1.58 / 6.34 | 0.089 | 10.7 / 11.6 | 28.9 | 267 | 5 | 0.59 (3.12) |
| `SC-005-closed` | six defaults, EcoQoS checked | 1 min; 1 s; 5 s | 1.46 / 1.56 / 1.87 / 1.87 | 0.091 | 10.6 / 10.5 | 28.9 | 266 | 6 | 0.42 (1.25) |
| `SC-004-B1-all-hidden` | all eleven indicators of the catalog before the battery and weather removal hidden (`bat` and `weather` are in the file; the B runs used that catalog and need re-measuring) | 2 min; 1 s; 1 s | 0.00 / 0.00 / 0.00 / 0.00 | 0.000 | 8.5 / 8.5 | 21.1 | 195 | 3 | 0.25 (1.57) |
| `SC-004-B2-cpu-only` | cpu | 2 min; 1 s; 1 s | 0.05 / 0.00 / 0.00 / 1.58 | 0.003 | 10.5 / 11.0 | 28.5 | 265 | 5 | 0.33 (1.57) |
| `SC-004-B3-net-only` | net.down, net.up | 2 min; 1 s; 1 s | 0.10 / 0.00 / 1.56 / 1.57 | 0.007 | 10.5 / 10.5 | 28.6 | 267 | 5 | 0.31 (1.57) |
| `SC-004-B4-gpu-only` | gpu | 2 min; 1 s; 1 s | 1.39 / 1.56 / 1.58 / 3.19 | 0.087 | 10.5 / 10.5 | 28.4 | 267 | 5 | 0.39 (1.57) |
| `SC-004-B5-mem-disk0` | mem, disk:0 | 2 min; 1 s; 1 s | 0.08 / 0.00 / 0.00 / 1.57 | 0.005 | 10.4 / 10.3 | 28.4 | 256 | 5 | 0.22 (1.57) |
| `SC-004-B6-default6-interval5` | six defaults, update_interval_s 5 | 2 min; 5 s; 1 s | 0.30 / 0.00 / 1.57 / 3.14 | 0.019 | 10.5 / 10.5 | 28.7 | 267 | 5 | 0.23 (1.57) |

The run files are in `validation\runs\` (`SC-001-*.md`, `SC-004-*.md`, `SC-005-closed-2026-12-06.md`); the breakdown settings are in `validation\runs\settings\`, with the SHA-256 in each run's notes.

### Table 2: cost per indicator

CPU per tick = average % of one core x tick interval (s) / 100. Private memory is compared with the all-hidden run (8.5 MiB).

| Configuration | Avg % of one core | CPU per tick | Private MiB (change vs hidden) |
|---|---|---|---|
| all hidden (B1) | 0.00 | about 0 (less than one 15.6 ms tick in 2 min) | 8.5 (0.0) |
| cpu | 0.05 | 0.5 ms | 10.5 (+2.0) |
| net.down + net.up | 0.10 | 1.0 ms | 10.5 (+2.0) |
| gpu | 1.39 | 13.9 ms | 10.5 (+2.0) |
| mem + disk:0 | 0.08 | 0.8 ms | 10.4 (+1.9) |
| six defaults, tick 1 s (run A) | 1.42 | 14.2 ms | 10.7 (+2.2) |
| six defaults, tick 5 s (B6) | 0.30 | 15 ms | 10.5 (+2.0) |

### Reading the numbers

- The default at 1 s costs 1.42 % of one logical CPU over 5 minutes (P50 1.56 %), that is 0.089 % of the machine. The earlier estimate of about 1.8 % is not reproduced in this run; it is the same order of magnitude.
- The GPU indicator is almost all of it: 1.39 of 1.42. CPU, net, mem and disk together add about 0.2 (0.05 + 0.10 + 0.08 in separate runs).
- The cost is per tick, not per second. The default falls from 1.42 % at a 1 s tick to 0.30 % at a 5 s tick, so each tick costs about 14 to 15 ms of CPU whatever the interval.
- Sampling and icon rendering cannot be separated in this build (no counters). Indirect evidence: the CPU number icon and the GPU number icon both change at every tick, yet cost 0.5 ms and 13.9 ms per tick, so the gap comes from the GPU source, not from the icon. The net pair, whose icon changes at every tick, costs 1.0 ms per tick. The mem icon changes rarely and was not measured on its own.
- Private memory: 8.5 MiB with every indicator hidden, 10.4 to 10.7 MiB (averages) with any sampling. About 2 MiB appears once sampling starts and does not grow with the number of indicators. Two runs also rose within their windows (run A from 10.7 to 11.6 MiB; B2 from 10.4 to 11.0 MiB); these are single observations, to be followed in the SC-002 and SC-003 runs.
- Explorer (shell): 0.22 to 0.59 % of one core in every run, with and without Vitalis indicators, against 0.49 % for the baseline. The difference is inside the spread of the shell's own readings, so no Vitalis effect on Explorer is detectable with single runs.
- EcoQoS: On at the start and at the end in both the closed-panel run and run A (ControlMask 0x5, StateMask 0x5). The log of run A says `efficiency: ecoqos-requested, throttled`.
- `history.vtr` is 68 bytes with no indicators and 539,662 bytes after run A (fixed size per series count, ADR 0005).

### Limitations

- Each configuration ran once, for 2 minutes (5 minutes for run A and the Explorer baseline). Differences below about 0.1 % are inside the 15.6 ms tick quantization and the run-to-run spread.
- SC-001 says 10 minutes; run A is 5 minutes, as the T084 instruction set. A 10-minute repeat, `run-vitalis-idle.ps1 -Minutes 10 -CheckEcoQoS`, is still needed for the record.
- Four breakdown runs (B3 to B6) were first refused by the helper's guard: a Vitalis process that was not the run's own was seen right after B2 ended. They were rerun after the helper was changed to wait up to 30 s for a clear slot. No measured run has a duplicate-process warning. The source of that process is not known (see windows-checklist.md, problem 5).

### Optional readings, 2026-12-06 (T112): not valid yet

Procedure: `tools\windows\validate\run-optional-cost.ps1` runs `measure-idle.ps1 -CheckEcoQoS` for 2 minutes at 1 s, after a 20 s warm-up, with the Release package `dist\Vitalis\Vitalis.exe` (SHA-256 `5B25D86905044A41A38F4B0E03DC27707E9BF70944D61E67078E33621C466872`). Around the window it records the Vitalis-FPS ETW session, the TCP connections and UDP endpoints of the process, the system-wide ICMP counters, the foreground process and the CPU seconds of the process.

| Run file | Configuration | Result | Status |
|---|---|---|---|
| `runs\SC-004-T112-control-2026-12-06.md` | defaults, no optional reading | CPU 0.00 % of one core; `clock paused` in the log | Invalid: the interactive session was locked or its display was off, so the tick did not run for the window |
| latency on (`runs\settings\T112-latency-gateway.json`) | ICMP echo to the gateway every 10 s | not run | Not run - needs owner (unlocked desktop) |
| frame rate on (`runs\settings\T112-fps-on.json`) | ETW session `Vitalis-FPS` | not run | Not run - needs owner (unlocked desktop) |

The cost of latency and frame rate is not measured. The indicator costs in Table 2 are from T084, with the screen on. The paused-tick finding and its evidence are in windows-checklist.md, "Session state of 2026-12-06".
