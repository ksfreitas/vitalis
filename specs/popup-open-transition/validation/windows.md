# Validation: popup open and close transition, Windows

**Feature**: `popup-open-transition` ([spec](../spec.md), [architecture](../architecture.md), [plan](../plan.md)). Plan tasks T016, T022, T023, T024, T034 and T035.
**Date**: 2026-12-26.
**Machine**: Windows 11 Pro, build 26300; AMD Ryzen 7 9800X3D; NVIDIA GeForce RTX 4080 SUPER (driver 32.0.16.2147) and AMD Radeon Graphics (driver 32.0.21041.1000); display scale 125 % (120 DPI).
**Build**: version 0.1.1 plus the uncommitted changes of branch `popup-open-transition` (base `5db2927`).

Claims, kept apart:

- **Implemented**: the fade of the Windows panel and the Settings window size. Unit tests prove the fade model and the sizing rules, not how they look.
- **Verified**: gate R1, the automated checks and the scripted runs below that are marked Pass, on this PC.
- **Not verified**: the fade and the window size as used by hand (every hands-on row is Not run), the panel check script and the idle cost.

## Gate R1 (T015, T016)

A temporary build with a layered panel and another single-instance name ran beside the installed app. A solid green window was placed behind the panel, the opacity was set from outside and pixels were sampled from screen captures. The temporary changes were reverted and not committed.

| Question | Result | Notes |
|---|---|---|
| Is the Direct2D picture blended and complete at 128? | Pass | Panel surface (23,24,27) at 255, (12,92,14) at 128 and the green (0,160,0) at 0 |
| Are the corners round? | Pass | The corner pixel shows the window behind |
| Does the shadow follow the opacity? | Pass | Left of the panel, darkest sample (0,143,0) at 255, (0,152,0) at 128, no shadow at 0 |
| Do the native scroll bar and the inner bar of the disk list blend? | Pass | Both bars were forced in the temporary build: a body cut to 500 DIP and a list that always shows its bar |
| Does the panel at 255 look as today? | Pass | Same samples with the layered style removed |
| Does a click pass through with `WS_EX_TRANSPARENT`? | Pass | `WindowFromPoint` returned the window behind; no click was sent |

`CS_DROPSHADOW` stays. A first attempt was disturbed by a click on the installed app and is not counted.

## Automated checks (T022, T034)

| Check | Result | Notes |
|---|---|---|
| `scripts/build-windows.ps1` before the fade | Pass | `tests.exe`: 1812 tests, 0 failed |
| `scripts/build-windows.ps1` with the fade | Pass | No compiler warning; `tests.exe`: 1812 tests, 0 failed; package written. The 19 known failures of 2026-12-10 did not show on this PC |
| `tools/windows/validate/render-panels.ps1` | Pass | 60 of 60 files. Run from a copy whose process guard looked only at the tested executable, because the installed app was running |
| `tools/windows/validate/render-settings-pages.ps1` | Pass | 24 of 24 renders at 1100 x 800 and 640 x 640. Every page was looked at at both sizes, in one theme each; no control was cut off. The Disks page shows the message that the volumes could not be read in the offscreen render. 640 x 640 is below the new minimum window size |
| `tools/windows/validate/run-panel-check.ps1` | Not run | It refuses to start while another Vitalis runs, and the installed app (elevated) was left running |

## Scripted runs on real windows

A temporary build that differs only in the single-instance name ran with its own data folder. Messages were posted to its windows; this is not a mouse or keyboard test.

| Observation | Result | Notes |
|---|---|---|
| The panel fades in from 0 to 255 | Pass | Log: 159 to 191 ms, 6 or 7 steps (5 openings) |
| Esc and a deactivation fade it out from 255 to 0 and the window goes | Pass | Log: 101 to 119 ms, 4 or 5 steps; click-through from the first sample |
| Esc partway through the fade in | Pass | It started at the current opacity (111), never rose and ended in about 100 ms |
| 20 and 21 selections of one indicator, 80 ms apart | Pass | Ended closed and with one opaque panel |
| 20 selections alternating between two indicators, 80 ms and 30 ms apart (switch path) | Pass | One opaque panel at the end |
| 20 selections with a deactivation before each, on two indicators (60 ms) and on one (40 ms) | Pass | Ended with one opaque panel and closed |
| During all the series | Pass | Never more than one panel window; no error line in the log |

During one run, real clicks reached the icons of the temporary build: a second click on the same icon closed the panel without opening it again.

## Opening time (SC-002)

Not determined, and at risk. The log line `panel: opened` marks the first paint, which now happens while the window is still transparent. In the scripted runs the fade started 5 to 24 ms after that line, and the first visible step came one timer tick later. The logged times were 145 to 198 ms (the first panel of a process was the slowest), so the first visible frame came later than the 150 ms of SC-002 in at least some of these openings. The times before the change were not measured the same way.

## Idle cost (SC-006, T024)

Not run. A measurement was started and stopped before the end at the owner's request. Only one of its runs was free of panel activity, so no comparison exists.

## Hands-on checks (owner)

| # | Check | Result | Notes |
|---|---|---|---|
| 1 | Open and close from the tray icon | Not run | |
| 2 | Open and close from the taskbar widget | Not run | |
| 3 | Open and close with the keyboard | Not run | |
| 4 | Taskbar at the bottom and on one other edge | Not run | |
| 5 | Esc, second click and click outside fade out | Not run | |
| 6 | A click outside reaches the window under the panel | Not run | |
| 7 | Another indicator from the tray and from the widget | Not run | |
| 8 | 20 fast clicks on one indicator (SC-005) | Not run | |
| 9 | 20 fast clicks alternating between two (SC-005) | Not run | |
| 10 | Animation effects turned off and on while the app runs (SC-004) | Not run | |
| 11 | Light, dark and high contrast | Not run | |
| 12 | Another scale or monitor | Not run | |
| 13 | A tall panel with its scroll bar | Not run | |
| 14 | The row chart during both fades | Not run | |
| 15 | Quit with a panel open | Not run | |
| 16 | No delay felt when opening; opening time and fade lines of the log (SC-002, SC-003) | Not run | |
| 17 | The Settings window opens at 1100 x 800 at 100 % and at a larger scale | Not run | |
| 18 | It is smaller on a work area that cannot hold it | Not run | |
| 19 | It cannot be resized below 760 x 560 | Not run | |
| 20 | Every Settings page at the minimum size (icons only in the navigation) and maximized | Not run | |
| 21 | The Settings window on a second monitor | Not run | |
