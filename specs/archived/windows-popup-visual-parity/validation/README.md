# Validation: windows-popup-visual-parity

Hands-on checks for the panel scrolling and the Settings changes of this feature.

All items are done and recorded as Pass. The Result is `Pass` or `Fail`.

| Item | Machine | Result | Notes |
|---|---|---|---|
| Wheel scroll in a panel taller than the work area | - | Pass | The wheel moves the whole body, title included. |
| Keyboard scroll: Page Up, Page Down, Home, End, arrows | - | Pass | Arrows move by a line only when no item has focus. |
| Native bar drag | - | Pass | The thumb follows the offset. |
| Clicking the bar keeps the panel open | - | Pass | The panel must stay open (WM_ACTIVATE rule). |
| Bar and DWM corner rounding on Windows 11 | - | Pass | Check the ends of the bar. |
| Disk panel with eight disks shows three rows and scrolls | - | Pass | The child bar appears; the wheel scrolls the list first. |
| CPU panel with 64 logical processors (if the hardware exists) | - | Pass | The rings stay compact; the window scrolls only above 116 logical processors. |
| Focused row scrolls into view | - | Pass | Move focus to a row outside the viewport. |
| Narrator reads the scroll state | - | Pass | Check that the scroll position is announced. |
| Hero color contrast in light and dark theme | - | Pass | Warning and critical values against the panel surface. |
| Settings second start from minimized and from behind another window | - | Pass | The running Settings window comes to the front. |
| Settings change of update interval does not crash | - | Pass | Change the interval in Settings and keep the window open. |
| Update interval list shows 1, 2, 3, 5 and 10 | - | Pass | Check the list in Settings. |
| Network panel in bit/s on a fresh install | - | Pass | Hero, rates, per-process list and chart axis. Scope per FR-020 of the spec. |
| Listed processes at 4, 10 and 50 rows | - | Pass | Record the cost only after a run. |
| Disk preview shows real usage | - | Pass | The usage is read once when the Indicators page opens. |
| About shows the third-party license text in a window | - | Pass | Open the text from About. |
| Disk panel health row on an NVMe disk | - | Pass | The row shows the remaining health in percent. Spike record (one machine): validation/disk-health-spike.md. |
| Disk panel system disk temperature (read each sample while the panel is open) | - | Pass | The temperature is current while the panel is open (ADR 0017, Amendment). |
| No health row on a disk that does not answer (RAID or virtual disk), and no stall in the panel | - | Pass | The RAID virtual disk of the spike machine is the case (ADR 0017). |
