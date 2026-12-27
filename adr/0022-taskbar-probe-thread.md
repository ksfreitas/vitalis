# ADR-0022: Read the taskbar space through a UI Automation probe thread, alive only in taskbar mode

**Status:** Proposed
**Date:** 2026-12-10
**Feature:** taskbar-widget
**Spec:** [Feature spec](../specs/archived/taskbar-widget/spec.md) · [Architecture](../specs/archived/taskbar-widget/architecture.md) · [Contracts](../specs/archived/taskbar-widget/contracts.md) · [Spike record](../specs/archived/taskbar-widget/validation/spike-record.md)
**Related:**
- [ADR 0021](0021-windows-taskbar-widget.md): the taskbar widget that uses the snapshots of this thread.
- [ADR 0001](0001-two-process-windows-shell.md): amended for the COM apartments of the resident process and for the probe thread.
- [ADR 0011](0011-vitalis-system-monitor.md): the thread rule, amended for this thread.

## Context

The widget must keep clear of the app buttons, the tray and the clock (FR-010, US-006). Decision 7 of the architecture gets their rectangles through UI Automation. UI Automation can block for several seconds when the shell is hung, so no UI Automation call may run on the UI thread (spec, Notes; architecture Decision 7).

The architecture first said that the Win32 child windows of `Shell_TrayWnd` are empty on Windows 11. The spike listed nine child windows on the bottom edge, recorded as information only. This ADR does not rely on that statement.

The spike found a build 26300 layout that changes the first design. No task list container covers the app buttons. The app area is derived from the task buttons that are direct children of `TaskbarFrame`. Elements are matched by class name and automation id, never by their localized `Name` (architecture, Spike results; spike record).

The resident process already starts a multithreaded apartment (MTA) on the calling thread, before it parses JSON with `Windows.Data.Json` (ADR 0001, amendment of 2026-12-10). The probe thread initializes its own MTA.

## Decision

1. **One thread, only in taskbar mode.** `TaskbarProbe` owns one thread, the UI Automation probe. It starts when taskbar mode starts and is joined when it stops (architecture Decision 7; contracts.md, state transitions). It does not exist in tray mode (FR-002, SC-008). The architecture describes it as the one dedicated thread of the feature, and it exists only in taskbar mode (architecture, Summary).

2. **Never on the UI thread, never the core.** No UI Automation call runs on the UI thread. The probe thread never calls the core (architecture, Technical Constraints; Decision 7).

3. **COM and timeouts.** The thread initializes COM as MTA, creates `CUIAutomation8` and sets the connection and transaction timeouts to 500 ms through `IUIAutomation2` (architecture Decision 7). A timeout or a failed call becomes a status (item 7). It never blocks the UI thread.

4. **Cached requests and matching.** One cache request holds `BoundingRectangle`, `ClassName`, `AutomationId` and `Name`. Elements are matched by class name and automation id only, never by `Name`, because the names are localized (spike record, Decision 7 results).

5. **Elements of build 26300.** Under the `Shell_TrayWnd` root, the probe reads only these elements:
   - Start button: automationId `StartButton`. Widgets button, when present: automationId `WidgetsButton`.
   - Clock: class `SystemTray.OmniButton`.
   - Tray start: the left edge of the first element with automationId `SystemTrayIcon`.
   - App area: there is no task list container on this build. The probe makes one cached `FindAll(Children)` on the `TaskbarFrame` element per change. The app area ends at the right edge of the last `Taskbar.TaskListButtonAutomationPeer` element. With no task button, it ends at the right edge of the Start button.

   This amends the first wording of architecture Decision 7, which said the probe never enumerates the app buttons. The probe enumerates the direct children of the frame, once per change, because no container exists (architecture, Spike results).

   The snapshot `tray` rectangle covers the tray container and the clock (contracts.md). The architecture does not say how the container rectangle is taken from the tray start and the clock elements, so that is open for the implementation.

6. **Events and debounce.** The probe subscribes to `StructureChanged` on the root, with subtree scope, and to `BoundingRectangle` changes of the elements it found. It debounces the events for 100 ms, reads the cached elements again, and posts a `ProbeSnapshot` to the message window (`MessageWindow`). A snapshot carries the status, the rectangles in screen pixels and an increasing `sequence` number, so the host drops stale snapshots (contracts.md).

7. **Status codes.** The statuses are `ok`, `no_taskbar`, `element_missing`, `timeout` and `com_error` (contracts.md). A missing element gives `element_missing`. A call that exceeds the 500 ms timeout gives `timeout`. The spike results add `taskbar_hidden`: while auto-hide hides the taskbar, the probe keeps the last snapshot taken while the taskbar was shown and reports `taskbar_hidden`, not `element_missing`. `contracts.md` does not list `taskbar_hidden` yet, so its contract needs an update before the code uses it.

8. **Fallback.** The probe reports, and the host decides. A status other than `ok` for 3 s, or a taskbar rectangle that cannot be read, makes the widget unavailable and shows the application icon (ADR 0021, item 6; architecture Decision 9). When the probe reports `ok` again, the widget returns (contracts.md, state transitions).

9. **Per-build table.** The element table lives in `native/windows/Platform/TaskbarProbeModel.cpp` (architecture Decision 7). Element names and classes change by build. The table is the only place to update for a new build (architecture, Risks). A mismatch gives a status code, not a crash. Build 26300 is the only build with a recorded entry.

10. **Reads on events, not on a timer.** The probe reads on events and their debounce, never on a fixed timer (FR-011). Taskbar mode costs one thread and one COM apartment while it is on. That cost is not measured (SC-009).

    The spec says that any reading stops while the widget is hidden (FR-011). The architecture says that while the widget is hidden for fullscreen, the host does not handle snapshots (architecture Decision 10). It does not say whether the probe stops reading in that state. This is open.

## Alternatives Considered

- **Enumerating every app button for its rectangle.** It costs more on each change, and the free span needs only the right edge of the last button (architecture Decision 7).
- **A fixed margin with no UI Automation.** It cannot honor FR-010 with centered or left alignment (architecture Decision 7). The spec keeps it as a possible fallback to test (spec, Notes).
- **UI Automation on the UI thread.** A hung Explorer can block one call for seconds (architecture Decision 7).
- **A fixed timer that reads the taskbar.** FR-011 forbids it.

## Consequences

- Taskbar mode adds one thread and one COM apartment in the resident process. Tray mode adds neither (FR-002).
- Each new Windows build needs a table entry, checked by the spike on that build (architecture, Risks).
- The cost of the children call grows with the number of app buttons. The spike ran with 16 task buttons (Spike results).
- Elevated mode: the architecture states that UI Automation from an elevated process to Explorer is allowed by the UIPI design, because higher reads lower (architecture, Integration Points).

## Non-Obvious Constraints

- **Intended:** the decisions above.
- **Implemented:** none at the date of this ADR (spec, Context).
- **Verified:** only the Pass rows under Spike results, on build 26300 with the bottom edge and the session locked.

## Spike results

**Date**: 2026-12-10, on KSDESK, build 10.0.26300, bottom edge. Record: [validation/spike-record.md](../specs/archived/taskbar-widget/validation/spike-record.md). Only the rows the record marks Pass are quoted here. The session was locked during the runs. The tree rows rest on structure and rectangles, and the live values may be stale.

Pass:

- **Timed calls.** Each call type ran 20 times after one discarded warm-up. The record has two runs, one per UI Automation file.
  - Auto-hide off: control-view `FindAll(Children)` of `TaskbarFrame` inside a cache activation, with `childCount` 18: median 2.544 ms, max 3.331 ms. `GetUpdatedCache` of the tray start element: median 0.093 ms, max 0.188 ms. `GetUpdatedCache` of the Start button: median 0.093 ms, max 0.152 ms.
  - Auto-hide on, same script: `FindAll` median 3.898 ms, max 10.018 ms. The taskbar did not hide in that run.
  - Pass criterion: each call well inside the 500 ms timeout. The largest maximum recorded is 10.018 ms. The record says the timings are to be repeated with more apps.
  - These are timings of the spike script. No timing of the probe thread exists.
- **UI Automation tree, auto-hide off.** 68 elements to depth 6, not truncated. The chain is `Shell_TrayWnd`, then the InputSite pane (class `Windows.UI.Input.InputSite.WindowClass`), then `TaskbarFrame` (automationId `TaskbarFrame`, at 0,2100, 3840x60). The direct children of `TaskbarFrame` are `WidgetsButton`, `StartButton` (at 1452,2100, 56x60) and 16 `Taskbar.TaskListButtonAutomationPeer` buttons (first left edge 1508, last right edge 2388). No element covers the buttons: the `MSTaskSwWClass` pane (at 1453,2100, 660x50) ends at x 2113, before the last button. The tray elements have `SystemTray.*` classes. The first element with automationId `SystemTrayIcon` (class `SystemTray.NormalButton`) is at x 3013. The clock, `SystemTray.OmniButton` (automationId `SystemTrayIcon`), is at 3733,2100, 87x60, and the clock rule matched.
- **Win32 child windows of `Shell_TrayWnd`, information only.** Nine, with auto-hide on and off: `Windows.UI.Composition.DesktopWindowContentBridge`, `Windows.UI.Input.InputSite.WindowClass`, `Windows.UI.Core.CoreWindow`, `Start`, `TrayDummySearchControl`, `TrayNotifyWnd`, `ReBarWindow32`, `MSTaskSwWClass` and `MSTaskListWClass`.

## Amendment

Dated 2026-12-11. This amends items 1, 3, 4, 5, 6, 7 and 10. The original text stays as written.

- **No `taskbar_hidden` status from the probe.** The probe thread does not report `taskbar_hidden`. Its statuses are `ok`, `no_taskbar`, `element_missing`, `timeout` and `com_error`. The host decides `taskbar_hidden` from the appbar auto-hide state and the taskbar window rectangle. While the taskbar is hidden, the host ignores probe failures and keeps the last snapshot taken while the taskbar was shown.
- **Three full rectangles in the snapshot.** The snapshot carries `startRect`, `appAreaRect` and `trayStartRect`, each a full rectangle in screen pixels, instead of edge values only. This lets left and right taskbars work. The probe model is `native/windows/Platform/TaskbarProbeModel.h`.
- **Stop does not block (items 1 and 3).** `Stop` signals the thread and returns. It does not join the thread on the UI thread, so the UI thread returns at once. The thread leaves its wait when the signal arrives. A snapshot in progress finishes first. Each UI Automation call of that snapshot is limited by the 500 ms timeouts. This is the accepted bound: after `Stop` returns, the thread can run for the rest of the snapshot in progress. Then it removes its event handlers, releases COM and ends. The thread is detached, and it keeps the shared state it uses alive until it ends. Once the thread has ended, no probe thread exists.
- **Cache request (item 4).** The one cache request holds `BoundingRectangle`, `ClassName`, `AutomationId` and `ControlType`. `Name` is not cached, because it is localized and matching never uses it. This replaces the list in item 4.
- **Tray start and clock (item 5).** The tray start is the leftmost element with automation id `SystemTrayIcon`: the match with the smallest x, then the smallest y, whatever the tree order. The clock is not read, and the tray container is not read. This replaces the tray start rule of item 5.
- **Snapshot delivery (item 6).** The probe posts a wake-up message with no pointer in `lParam`. The host takes the latest snapshot from a mailbox that the probe fills under a mutex. Each start of the probe has a generation, and the host drops a snapshot of an earlier start. So a snapshot read before a `Stop` cannot reach the host after a new start. The message does not carry the snapshot, and the App frees nothing for it.
- **Fullscreen state (item 10).** The probe is not stopped by the fullscreen state, and the host does not gate its snapshots on that state (architecture Decision 10, amendment of 2026-12-11). This departs from FR-011, which asks that readings stop while the widget is hidden. It is open for the owner.

## Amendment (2026-12-21)

Dated 2026-12-21. This amends items 6 and 10. The original text stays as written. Plan: [specs/archived/taskbar-widget-stale-position-at-startup/plan.md](../specs/archived/taskbar-widget-stale-position-at-startup/plan.md).

- **Events (item 6).** Measured on 2026-12-21 on the owner's PC (build 26300, bottom edge, centered), with a .NET UI Automation client and auto-hide off for the run (`specs/archived/taskbar-widget/validation/probe-events-2026-12-21.md`): the Windows 11 taskbar raises no `BoundingRectangle` property-changed event when its elements move by layout. Opening Notepad moved the Start button from x 1397 to x 1369 with no such event on the Start button, the first `SystemTrayIcon` or `TaskbarFrame`. `StructureChanged` on the root does fire (20 events when a task button was added, 1 when it was removed, 4 when an auto-hide taskbar was shown), but before the layout settles: the task buttons kept sliding for about 300 ms after the last event (last event at 268 ms, final position at 556 ms after the launch).
- **Settle readings (items 6 and 10).** Each reading that an event (after the 100 ms debounce), `RequestProbe` or the thread start caused is followed by settle readings every 150 ms, until two readings in a row give the same Start, app area and tray start rectangles, at most 8 readings per run counting the first one, about 1.15 s after the last event, the 100 ms debounce included (`ProbeSettle` and `ProbeWaitMs` in `Platform/TaskbarProbeModel.h`). A reading whose status is not ok ends the run. This applies FR-011 as no reading while the taskbar is at rest: the 150 ms interval runs only after an event, a request or the thread start, and ends by itself. A run costs at most 7 cached readings beyond the one that started it.
- **Show of an auto-hide taskbar.** While an auto-hide taskbar is hidden, its XAML tree was not in the UI Automation tree (observed once on 2026-12-21, same record), so every reading is element_missing and is ignored. The host now asks for a reading on every show, not only when it has no snapshot. This request has no automated test.

## Amendment (2026-12-27): Widgets button and taskbar alignment

Dated 2026-12-27. This adds to the reading and to the events that start one. The original text stays as written.

- **Widgets rectangle.** The snapshot also carries `widgetsRect`, the Widgets button when it is drawn, from the same reading of the children of `TaskbarFrame`. No UI Automation call is added.
- **App area.** With no task button, the app area is the Start button alone. The Widgets button is no longer part of it.
- **Registry notification.** A change of the taskbar alignment raised no `StructureChanged` event in the measurement of 2026-12-27, recorded in the [validation record](../specs/archived/taskbar-widget-left-position/validation/taskbar-alignment-2026-12-27.md). The probe thread therefore also waits on `RegNotifyChangeKeyValue` for the `Explorer\Advanced` key of the user. A change of `TaskbarAl` or `TaskbarDa` starts a reading through the same debounce and settle path as an event. Each snapshot carries `centered`. When the key cannot be watched, the alignment is still read with each reading. No thread and no timer is added.
- Spec: [archived spec](../specs/archived/taskbar-widget-left-position/spec.md).
