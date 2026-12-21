# Hands-on checks: Taskbar widget

- Machine: KSDESK
- Windows build: 10.0.26300
- Date: 2026-12-11
- Tester: the implementing session

What this record covers: the placement, interaction, auto-hide, fullscreen, display and mode checks of the taskbar widget, planned in T069, T073, T077 and T078 (SC-001 to SC-005). On 2026-12-11 the session was unlocked for part of the day: the items marked Pass ran then (one monitor, 3840x2160 at 120 DPI, taskbar at the bottom edge; the early checks on the owner's Release build, the auto-hide and Start menu checks on a Debug build). Every item that still says Not verified did not run: the session was locked (LogonUI) when it was tried, or the check needs hardware or settings that were not changed. Each of those needs the owner's unlocked PC.

| Item | Result | Notes |
|------|--------|-------|
| Placement at the bottom center and left alignment (T069) | Pass | Bottom edge, one monitor: the widget sits in the free span between the app buttons and the notification area, with live data (Release build, 2026-12-11). Other edges, many apps and the drop order are not covered by this row's run; see the rows below. |
| Click on an item opens its panel | Pass | A click on the CPU item opened the CPU panel (Release build, 2026-12-11). |
| Right click opens the tray menu | Not verified | Needs the owner's unlocked PC; the session was locked (LogonUI) on 2026-12-11. |
| Narrator reads the list of indicators | Not verified | Needs the owner's unlocked PC; the session was locked (LogonUI) on 2026-12-11. |
| Many apps: drop order, application icon, 1 s restore (T069) | Not verified | Needs the owner's unlocked PC; the session was locked (LogonUI) on 2026-12-11. |
| Auto-hide on the four edges (T073, SC-003) | Not verified | Only the bottom edge was run; see the new row. Top, left and right need StuckRects3 changes and an Explorer restart and were not run. |
| Fullscreen: exclusive game (T077, SC-005) | Not verified | Needs the owner's unlocked PC; the session was locked (LogonUI) on 2026-12-11. |
| Fullscreen: borderless game (T077, SC-005) | Not verified | A borderless full-screen window made by a test script (not a game) hid the widget while it was up and the widget came back when it closed (Debug build, 2026-12-11). No game was run. |
| Fullscreen: browser F11 (T077, SC-005) | Not verified | Needs the owner's unlocked PC; the session was locked (LogonUI) on 2026-12-11. |
| Fullscreen: video player (T077, SC-005) | Not verified | Needs the owner's unlocked PC; the session was locked (LogonUI) on 2026-12-11. |
| Fullscreen: PowerPoint (T077, SC-005) | Not verified | Needs the owner's unlocked PC; the session was locked (LogonUI) on 2026-12-11. |
| The four edges with auto-hide off and on (T078, SC-002) | Not verified | Needs the owner's unlocked PC; the session was locked (LogonUI) on 2026-12-11. |
| Light and dark, three accents, transparency on and off (T078, SC-004) | Not verified | Run on 2026-12-11 (Release build): light and dark switch live, the dark theme with accent #0063B1, transparency off. Not run: the light accent and the other accents. Design decision pending: the warning color on the dark token set has about 2.8 to 1 contrast against a light accent such as #FFB900 (hand computed, not measured). |
| Switch between tray icons and taskbar mode with no restart (SC-001) | Not verified | Needs the owner's unlocked PC; the session was locked (LogonUI) on 2026-12-11. |
| Explorer restart | Not verified | A spike with two test processes showed that a window owned across processes is not destroyed with its owner; the widget sets the new owner on TaskbarCreated. The restart itself was not run. |
| DPI change between 100% and 150% | Not verified | Needs the owner's unlocked PC; the session was locked (LogonUI) on 2026-12-11. |
| Second monitor: widget on the primary monitor only | Not verified | Needs the owner's unlocked PC; the session was locked (LogonUI) on 2026-12-11. |
| Elevated mode | Not verified | Needs the owner's unlocked PC; the session was locked (LogonUI) on 2026-12-11. |
| Keyboard limit: the widget takes no keyboard focus | Not verified | Needs the owner's unlocked PC; the session was locked (LogonUI) on 2026-12-11. |
| Auto-hide, bottom edge: the widget leaves and returns with the taskbar (T073) | Not verified | Decisions of 2026-12-11: hide fades out in 100 ms, show waits for the full, stable taskbar and fades in over 100 ms; the earlier runs of this row used other animations and are superseded. Not re-run on the real taskbar yet. |
| Start menu open: the widget stays visible (auto-hide off and on) | Pass | Debug build, 2026-12-11. Before the fix the widget disappeared while the Start menu was open (the taskbar window moves to z-order band 6 and covered it). With the widget window owned by the taskbar it stays visible with auto-hide off, and with auto-hide on it stays while the taskbar is shown for the menu and hides with the taskbar after the menu closes, with nothing left drawn over the empty strip. |
| Click on the empty taskbar and on the clock keep the widget above the taskbar | Not verified | Debug build, 2026-12-11: after a click on the empty taskbar the widget window was visible and in the same band as the taskbar. The clock and the app buttons were clicked but the screen was locked before the images could be read, so those are not verified. |
| Maximized window in front with auto-hide on: the widget stays | Not verified | Found on 2026-12-11: a maximized window extends past the monitor with auto-hide on and the fullscreen rule hid the widget. Fixed by ignoring windows with a caption (unit tests added). Not re-run on the real taskbar yet. |
| Context menu is drawn above the widget and the Start menu | Not verified | Fix made on 2026-12-11 (the widget no longer raises itself over the menu; the menu window is owned by the taskbar). Not run on the real taskbar yet. |
| Hide fades out in 100 ms when the taskbar starts to hide | Not verified | Decision of 2026-12-11; not run on the real taskbar yet. |
| Show waits for the full, stable taskbar, then fades in over 100 ms | Not verified | Decision of 2026-12-11; not run on the real taskbar yet. |
| Shell windows (XAML hosts, flyouts) in front do not hide the widget | Not verified | The owner's PC showed the foreground class XamlExplorerHostIslandWindow hiding the widget for about one second; fixed by listing the shell classes (unit tests added). Not re-run on the real taskbar yet. |
| Start menu closed by a click outside or on the taskbar: the widget leaves with the taskbar | Not verified | Bug found on 2026-12-11 with a 2 ms sampler and stack samples: the taskbar's events arrived 430 to 680 ms late. Fixed with the watch timer. Not re-run on the real taskbar yet. |
| Hide: the widget moves with the taskbar while it fades out | Not verified | Decision of 2026-12-11; not run on the real taskbar yet. |
| Widget appears when Vitalis starts while the taskbar is hidden | Not verified | Found on 2026-12-11: no probe reading existed, so the widget did not appear on the first show. A probe is now asked for on show. Not re-run yet. |
| Widget moves when task buttons or tray icons appear at startup and after an auto-hide show | Not verified | Bug of 2026-12-21: the probe read once, 100 ms after the last StructureChanged event, while the taskbar was still moving; the taskbar raises no BoundingRectangle event. Fixed with settle readings (ADR 0022, amendment of 2026-12-21) and a reading on every auto-hide show. Not run on the real taskbar yet. |
