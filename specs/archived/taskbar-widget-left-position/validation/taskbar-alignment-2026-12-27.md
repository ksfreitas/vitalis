# Measurement: taskbar alignment and element positions

- Date: 2026-12-27
- Windows build: 10.0.26300, the owner's PC, one monitor, 3840 px wide, taskbar at the bottom, 60 px thick
- Method: a UI Automation client read the taskbar about every 90 ms for 2.5 s after each change and counted `StructureChanged` events on `Shell_TrayWnd` (subtree). Auto-hide was turned off for the run. `TaskbarAl` was written in `HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced`.
- After the run, the saved values were restored and read back: `TaskbarAl` 1, `TaskbarDa` 0, auto-hide on.

| Item | Result |
| --- | --- |
| Centered, Widgets off, 17 task buttons | Start 1424 to 1480, task buttons 1481 to 2416, first tray element 2923 |
| Left-aligned, Widgets off, same buttons | Start 0 to 69, task buttons 68 to 1003, first tray element 2923 |
| Events, centered to left | 0 `StructureChanged` events; the last change of position was seen at +713 ms |
| Events, left to centered | 0 `StructureChanged` events; the last change of position was seen at +699 ms |
| Explorer applies a registry write of `TaskbarAl` | Yes, at once, with no restart |
| Widgets button on | Not measured. Windows refused the write of `TaskbarDa` (unauthorized operation), and the run did not try to get around it. The button has to be turned on by hand in Windows Settings |

Limits: the run had no control event (nothing that is known to raise `StructureChanged` was done in it), so "0 events" rests on this listener alone. The position of the Widgets button on a left-aligned taskbar is still not known.
