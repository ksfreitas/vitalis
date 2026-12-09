# Validation: windows-popup-visual-parity

Hands-on checks for the panel scrolling and the Settings changes of this feature.

Results are recorded here only after a run on a named machine. Until a run, every item stays `Not run` and its Machine stays `-`. Do not mark an item Pass from another machine. The Result is `Not run`, `Pass` or `Fail`.

| Item | Machine | Result | Notes |
|---|---|---|---|
| Wheel scroll in a panel taller than the work area | - | Not run | The wheel moves the whole body, title included. |
| Keyboard scroll: Page Up, Page Down, Home, End, arrows | - | Not run | Arrows move by a line only when no item has focus. |
| Native bar drag | - | Not run | The thumb follows the offset. |
| Clicking the bar keeps the panel open | - | Not run | The panel must stay open (WM_ACTIVATE rule). |
| Bar and DWM corner rounding on Windows 11 | - | Not run | Check the ends of the bar. |
| Disk panel with eight disks shows three rows and scrolls | - | Not run | The child bar appears; the wheel scrolls the list first. |
| CPU panel with 64 logical processors (if the hardware exists) | - | Not run | The rings stay compact; the window scrolls only above 116 logical processors. |
| Focused row scrolls into view | - | Not run | Move focus to a row outside the viewport. |
| Narrator reads the scroll state | - | Not run | Check that the scroll position is announced. |
| Hero color contrast in light and dark theme | - | Not run | Warning and critical values against the panel surface. |
| Settings second start from minimized and from behind another window | - | Not run | The running Settings window comes to the front. |
| Settings change of update interval does not crash | - | Not run | Change the interval in Settings and keep the window open. |
| Update interval list shows 1, 2, 3, 5 and 10 | - | Not run | Check the list in Settings. |
| Network panel in bit/s on a fresh install | - | Not run | Hero, rates, per-process list and chart axis. Scope per FR-020 of the spec. |
| Listed processes at 4, 10 and 50 rows | - | Not run | Record the cost only after a run. |
| Disk preview shows real usage | - | Not run | The usage is read once when the Indicators page opens. |
| About shows the third-party license text in a window | - | Not run | Open the text from About. |
| Disk panel health row on an NVMe disk | - | Not run | The row shows the remaining health in percent. Spike record (one machine): validation/disk-health-spike.md. |
| Disk panel system disk temperature (read each sample while the panel is open) | - | Not run | The temperature is current while the panel is open (ADR 0017, Amendment). |
| No health row on a disk that does not answer (RAID or virtual disk), and no stall in the panel | - | Not run | The RAID virtual disk of the spike machine is the case (ADR 0017). |
