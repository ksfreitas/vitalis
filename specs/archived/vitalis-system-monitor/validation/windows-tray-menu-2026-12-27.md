# Windows tray menu (ADR 0008, amendment of 2026-12-27), 2026-12-27

## Run environment

| Item | Value |
|---|---|
| Machine | The development PC, Windows 11 build 26300, display scale 125%, pt-BR, primary monitor 3840 x 2160 |
| Build | Release x64 (numbered 0.1.4 when it was measured, before the version was set back to 0.1.2), branch `tray-menu-winui`, not elevated, temporary data folder (`VITALIS_DATA_DIR`, `VITALIS_NO_LOGIN_ITEM=1`) |
| Method | Values from `Get-Process` (private memory, working set, thread count), 15 s after start, with the menu open, and 10 s after closing. Right clicks were simulated by posting the tray callback message to the resident window, or `WM_RBUTTONUP` to the taskbar widget window. Keys were sent to the menu while it was in front. Focus was read with UI Automation. |

## First build of the port (runtime loaded at process start)

- Before the first right click: private 31.8 MB, working set 54.0 MB, 7 threads.
- First open: private 114.4 MB, working set 160.5 MB, 46 threads. 10 s after closing: private 127.5 MB, working set 174.6 MB, 50 threads.
- Three later runs, menu closed after use: 84.4 to 98.8 MB private.
- Previous Direct2D menu (build numbered 0.1.3), same steps: 39.4 MB private before the request, 38.9 MB 10 s after.

## After the review fixes (runtime loaded at the first right click)

- Before the first right click, eight runs: private 30.7 to 39.8 MB, working set 53.5 to 63.8 MB, 7 to 13 threads. `Microsoft.WindowsAppRuntime.dll` was not loaded in any of them.
- With the menu open, two runs: private 88.1 and 93.2 MB, working set 130.0 and 137.6 MB, 46 and 48 threads.
- 10 s after closing, the same two runs: private 88.1 and 93.4 MB.
- Time from the request to the window shown, from the log: 56 to 66 ms on the first open, 2 to 8 ms afterwards.

## Checks

| Item | Result |
|---|---|
| Runtime not loaded before the first right click | Pass |
| Menu opens with the pt-BR labels, Escape closes, click outside closes, About opens the About page, Quit exits with code 0 (first build of the port) | Pass |
| Keyboard request on an indicator icon focuses Settings; End, Home, Down and Up move the focus | Pass |
| Mouse open after keyboard use leaves no row focused, and Enter does nothing | Pass |
| Down and Up from a mouse-opened menu go to the first and the last row | Pass |
| Without Microsoft.WindowsAppRuntime.dll the system menu appears, also on a second request, and Quit works | Pass |
| Quit request while the menu is open exits with code 0 | Pass |
| Keyboard request on the single application icon (taskbar mode) focuses Settings | Fail |
| Raise to the top over another topmost window | Not run |
| Light theme | Not run |
| High contrast | Not run |
| Elevated mode | Not run |
| Second monitor with another scale | Not run |
| Windows 10 | Not run |
| Screen reader | Not run |
| CPU cost compared with the Direct2D menu | Not run |

The Fail: the shell gave no rectangle for the single application icon (log line `requested by mouse, icon rectangle unknown`), so the request counted as a mouse request. The arrow keys, Home and End still reach the rows.
