# Hands-on checks: Taskbar widget

- Machine: KSDESK
- Windows build: 10.0.26300
- Date: 2026-12-11
- Tester: the implementing session

What this record covers: the placement of the taskbar widget (T069), a click on an item, and the widget while the Start menu is open (auto-hide off and on). On 2026-12-11 the session was unlocked for part of the day: the items marked Pass ran then (one monitor, 3840x2160 at 120 DPI, taskbar at the bottom edge; the early checks on the owner's Release build, the auto-hide and Start menu checks on a Debug build).

| Item | Result | Notes |
|------|--------|-------|
| Placement at the bottom center and left alignment (T069) | Pass | Bottom edge, one monitor: the widget sits in the free span between the app buttons and the notification area, with live data (Release build, 2026-12-11). Other edges, many apps and the drop order are not covered by this row's run. |
| Click on an item opens its panel | Pass | A click on the CPU item opened the CPU panel (Release build, 2026-12-11). |
| Start menu open: the widget stays visible (auto-hide off and on) | Pass | Debug build, 2026-12-11. Before the fix the widget disappeared while the Start menu was open (the taskbar window moves to z-order band 6 and covered it). With the widget window owned by the taskbar it stays visible with auto-hide off, and with auto-hide on it stays while the taskbar is shown for the menu and hides with the taskbar after the menu closes, with nothing left drawn over the empty strip. |
