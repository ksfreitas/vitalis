# Spike record: Taskbar widget

- **Machine**: KSDESK
- **Windows build**: 10.0.26300
- **Date**: 2026-12-10
- **Tester**: Claude Code run on the owner's PC; the Windows session was locked (LogonUI running), so nothing that needs a mouse, a keyboard or a screenshot of the live desktop was run

## Settings of the runs

The values come from the JSON files in `spike/`.

- **Taskbar edge**: bottom (`appBarPosition`, rectangle 0,2100,3840,2160, 60 px)
- **Auto-hide**: on in `basics-bottom-autohide-dark.json`, `uia-bottom-autohide-dark.json` and `autohide-bottom-dark.json`; off in `uia-bottom-noautohide-dark.json`. In the `autohide` run the state was toggled with `-ToggleAutoHide` and restored: `taskbarStateBefore` and `taskbarStateAfter` are both auto-hide on and always on top off, and `taskbarStateRestored` is true. The owner's setting is unchanged. In `uia-bottom-autohide-dark.json` the taskbar did not hide (see the UI Automation rows).
- **TaskbarAl**: 1 (center)
- **Theme**: dark (`SystemUsesLightTheme` 0, `AppsUseLightTheme` 0)
- **Accent**: #0063B1 (`accentColorMenuHex`)
- **ColorPrevalence**: 0 (accent color not shown on the taskbar)
- **EnableTransparency**: 1 (on)
- **DPI and screen**: taskbar DPI 120; screen 3840x2160; process DPI aware (`dpiAware` true in all four files)

## Items

| Item | Result | Notes |
|------|--------|-------|
| Method and script version | Pass | All four files have `scriptVersion` 2026-12-10.3, `osBuild` 10.0.26300, `machine` KSDESK, `dpiAware` true and the `taskbarState` header. The `autohide` run used `-ToggleAutoHide`: the script sets always on top (`ABM_SETSTATE` flags 2) at about one third of the 14 seconds and auto-hide (flags 1) at about two thirds, and restores the original state in a `finally`. The JSON does not store the switch name or the toggle times, only the states before, after and restored. All four runs were made with the session locked. The `timestampUtc` values fall on 2026-12-11 (UTC); the runs are dated 2026-12-10 in local time. |
| Basics at the bottom edge, auto-hide on, dark theme | Pass | `basics-bottom-autohide-dark.json`: edge bottom, rectangle 0,2100,3840,2160 (60 px) at DPI 120 on a 3840x2160 screen; `ABM_GETSTATE` autoHide true. The `Shell_TrayWnd` rectangle in this file is the shown one (top 2100). |
| Taskbar at top, left, right | Not verified | Changing the edge needs an Explorer restart and a visible screen; not run. |
| Left and center alignment | Not verified | `TaskbarAl` read as 1 (center) in the basics run, not changed. Left alignment was not set or run. |
| Light theme, accent colors, transparency off and on | Not verified | Only the dark theme, accent #0063B1 with `ColorPrevalence` 0, and transparency on were run. The light theme, other accents and transparency off were not run. |
| Callback-only appbar (`ABM_NEW`, no `ABM_SETPOS`), bottom edge | Pass | `appBarRegistered` true. In `autohide-bottom-dark.json`, `ABN_POSCHANGED` was received 9 times (`abnTotal` 9), with no `ABN_STATECHANGE` and `callbackErrors` 0. Work area 0,0,3840,2160 before the appbar, after `ABM_REMOVE` and at the end; `workAreaChanged` false. |
| `Shell_TrayWnd` moves during the auto-hide animation | Not verified | In the programmatic toggle (`ABM_SETSTATE`), `Shell_TrayWnd` took two positions only: 0,2100,3840,2160 (shown) and 0,2158,3840,2218 (hidden), with no intermediate rectangle (`trayWndRectsDistinct` 2, `trayWndRectsDistinctAtLeast3` false). Of the 27 `EVENT_OBJECT_LOCATIONCHANGE` events, 25 were on `Shell_TrayWnd` and 2 on `ApplicationFrameWindow`, which is outside the tray tree (rectangles 0,0,3840,2100 and 0,0,3840,2160). All 27 are attributed to process `explorer`. Eight events in a row repeated the shown rectangle. A mouse-triggered hide animation was not exercised, so the animation itself is not verified. |
| UI Automation tree, bottom edge, auto-hide off | Pass | `uia-bottom-noautohide-dark.json`: 68 elements to depth 6, not truncated. `Shell_TrayWnd` > InputSite pane (`Windows.UI.Input.InputSite.WindowClass`) > `TaskbarFrame` (automationId `TaskbarFrame`, 0,2100 3840x60). The direct children of `TaskbarFrame` are `WidgetsButton`, `StartButton` (1452,2100 56x60) and 16 `Taskbar.TaskListButtonAutomationPeer` buttons (first left 1508, last right 2388). No container element covers the buttons: the pane of class `MSTaskSwWClass` (1453,2100 660x50, under `ReBarWindow32`) ends at x 2113, before the last button. The tray cluster elements are `SystemTray.*` classes; the first with automationId `SystemTrayIcon` (`SystemTray.NormalButton`) is at x 3013. The clock rule matches (`clock.found` true): `SystemTray.OmniButton` (automationId `SystemTrayIcon`) at 3733,2100 87x60. The session was locked, so live values can be stale; this row rests on structure and rectangles. |
| UI Automation tree with auto-hide on and the taskbar hidden | Not verified | `uia-bottom-autohide-dark.json` (`taskbarState` autoHide true): the taskbar did not hide in this run. The dump has 68 elements, the same count as with auto-hide off, and the same rectangles at y 2100 (`TaskbarFrame` at 0,2100, 16 task buttons, and the `start`, `widgets`, `trayStart` and `clock` elements found). The hidden-taskbar behavior was not reproduced. An earlier run (script version 2026-12-10.1, file replaced, not in `spike/`) saw only 4 panes at y 2158 while the taskbar was hidden. That observation is unconfirmed, so it is Not verified and not a Pass or a Fail. The probe must keep the last snapshot taken while shown and report `taskbar_hidden`, not `element_missing`. [Superseded 2026-12-11: the probe does not report `taskbar_hidden`. The host decides it from the appbar auto-hide state and the taskbar rectangle, and keeps the last snapshot taken while the taskbar was shown. See ADR 0020, amendment of 2026-12-11.] |
| Timed calls (20 calls each, warm-up discarded) | Pass | `uia-bottom-noautohide-dark.json`, `timings`. Control-view `FindAll(Children)` of `TaskbarFrame` inside a cache activation, `childCount` 18: median 2.544 ms, max 3.331 ms. `GetUpdatedCache` of the tray start element: median 0.093 ms, max 0.188 ms. `GetUpdatedCache` of the Start button: median 0.093 ms, max 0.152 ms. One warm-up call of each kind runs first and is discarded, so the maximum does not include it. Pass criterion: each call well inside the 500 ms probe timeout of Decision 7; the largest maximum here is 3.331 ms. `uia-bottom-autohide-dark.json` (same script) gave `FindAll` median 3.898 ms and max 10.018 ms, also well inside. Two runs, one per uia file, on KSDESK with the session locked; to be repeated with more apps. |
| Win32 children of `Shell_TrayWnd` | Pass | 9 child windows (`win32Children.count` 9) in `uia-bottom-noautohide-dark.json`, recorded as information: `Windows.UI.Composition.DesktopWindowContentBridge`, `Windows.UI.Input.InputSite.WindowClass`, `Windows.UI.Core.CoreWindow`, `Start`, `TrayDummySearchControl`, `TrayNotifyWnd`, `ReBarWindow32`, `MSTaskSwWClass`, `MSTaskListWClass`. The auto-hide-on file lists the same nine classes. |
| Z-order of a topmost layered window after Start, taskbar and clock clicks (section `zorder`, both variants) | Not verified | Needs real clicks; the session was locked. No `zorder` JSON exists in `spike/`. |
| Fullscreen sources (section `fullscreen`: exclusive game, borderless game, F11 browser, video player, PowerPoint) | Not verified | Not run (T008). |
| Visual capture of the taskbar | Not verified | The session was locked; the capture showed only the wallpaper. |
| Personal data in the JSON | Pass | Checked by reading the four files. Element names are `<redacted, N chars>` or empty, and automation ids starting with `Appid:` read `Appid: <redacted>`. No window title is in the files (the fullscreen section did not run). Kept: class names, automation ids, control types, rectangles, counts and the length of each redacted name. The machine name (KSDESK) and the UTC timestamps are also kept. The `-KeepNames` switch exists for a local run only; its output must not be committed. |

## To finish T007 and T008

- Unlock the PC.
- Run `autohide` and `zorder` by hand for each edge (bottom, top, left and right), with auto-hide off and on, light and dark themes, and left and center alignment. Run `basics` and `uia` for the same cases.
- Run `fullscreen` by hand for each case: exclusive game, borderless game, F11 browser, video player and PowerPoint presentation.
- Save the JSON files under `spike/` and update the rows above with Pass or Fail.
