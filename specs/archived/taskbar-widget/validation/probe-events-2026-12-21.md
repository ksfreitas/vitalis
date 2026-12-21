# Probe events of the Windows 11 taskbar — 2026-12-21

- Machine: the owner's PC
- Windows build: 10.0.26300 (Windows 11)
- Date: 2026-12-21
- Taskbar: bottom edge, centered, auto-hide on (original appbar state 1)
- Tester: the agent session that fixed the stale widget position (plan `specs/archived/taskbar-widget-stale-position-at-startup/plan.md`)

What this record covers: which UI Automation events the taskbar raises when its elements move, how long the layout keeps moving after the last event, and what the UI Automation tree holds while an auto-hide taskbar is hidden. It does not cover CPU, memory or wakeups.

## Method

- Client: the .NET UI Automation client (`System.Windows.Automation`) in Windows PowerShell 5.1, with the same subscriptions as `ProbeWorker` in `native/windows/Vitalis/Host/TaskbarProbe.cpp`: `StructureChanged` on the `Shell_TrayWnd` root with subtree scope, and `BoundingRectangle` property changes of `TaskbarFrame`, `StartButton` and the first element with automation id `SystemTrayIcon`.
- Shown-state runs: auto-hide was set off with `ABM_SETSTATE` for each run and restored to its original state (1) right after; the restored state was read back as 1.
- Changes made: Notepad opened and closed (one task button added and removed); one notification icon added by a separate process (it went to the overflow, with no visible change).
- Timing run: task button rectangles polled every 15 ms for 2.5 s after the Notepad launch, with the time of each `StructureChanged` event.
- Hidden-state observation: with auto-hide on and the taskbar hidden, the control view under `Shell_TrayWnd` was walked to depth 3, and `TaskbarFrame` was searched for 2 s.

## Results

| Item | Result | Detail |
|------|--------|--------|
| `BoundingRectangle` events for layout moves | Observed: none | Opening Notepad moved `StartButton` from x 1397 to x 1369, and closing it moved it back; no `BoundingRectangle` event came from `StartButton`, `TaskbarFrame` or the first `SystemTrayIcon`. |
| `StructureChanged` when the taskbar changes | Observed | 4 events when the hidden taskbar was shown (auto-hide set off); 20 when Notepad opened; 1 when it closed; 0 for the notification icon that went to the overflow. |
| Layout motion after the last event | Observed | `StructureChanged` events at 253 to 268 ms after the launch. Task buttons: `[1426, 2416]` at 261 ms, `[1426, 2471]` at 292 ms, then the left edge at 1452, 1451, 1436, 1429 and 1427, final 1426 at 556 ms. The layout kept moving for about 300 ms after the last event. |
| UI Automation tree while hidden | Observed | Taskbar window rectangle top at 2158 (hidden). The control view under `Shell_TrayWnd` held only `TrayNotifyWnd`, `ReBarWindow32` and its `MSTaskSwWClass`; a `TaskbarFrame` search failed for 2 s. |

## Caveats

- One run of each item, with the managed client. A native client may differ in detail; the absence of `BoundingRectangle` events is a behavior of the taskbar's provider, so it is expected to hold for the native probe too.
- The new notification icon went to the overflow, so a visible tray change was not measured.
- No resource value (CPU, memory, wakeups) was measured.
