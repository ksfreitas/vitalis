# ADR-0020: Floating row history charts in non-activating windows

**Status:** Proposed
**Date:** 2026-12-09
**Feature:** popup-history-storage
**Spec:** [Feature spec](../specs/archived/popup-history-storage/spec.md) · [Architecture](../specs/archived/popup-history-storage/architecture.md) · [Contracts](../specs/archived/popup-history-storage/contracts.md)
**Related:**
- [ADR 0019](0019-background-history-of-panel-readings.md): the series that the chart reads.
- [ADR 0004](0004-abi-binary-hot-path.md): the history reply, which gains the minimum and the average (amendment of 2026-12-09).
- [ADR 0005](0005-round-robin-history-file.md): the history store behind `vt_history_query`.
- [ADR 0011](0011-vitalis-system-monitor.md): lightness first.

## Context

A chart must not take focus or close the panel while the user reads it. On Windows the panel closes when it is deactivated (`native/windows/Vitalis/Panels/PanelWindow.cpp:923-933`). On macOS the panel is a transient popover (`PopoverController.swift:343`). A chart window that activates would therefore close the panel.

The rules of the panel are the rules block of the header comment of `native/windows/Platform/PanelController.h` (lines 7 to 16). They decide when a panel opens and when it closes, and they allow no timer that closes the panel.

The design package adds `RowHoverGraph`. When the pointer rests on a value row, or the row gets keyboard focus, a small chart opens beside the panel with that row's history (spec US-001, FR-010 to FR-016). The chart has its own range, which does not change the panel's range (US-002, FR-013). Its card must look like the panel's History card at a smaller size (FR-012). Two copies of the drawing code per platform would drift apart (architecture R7).

## Decision

The decisions below are architecture Decisions 9 to 11 of the feature, and they follow the contracts of the feature (`contracts.md`, "State Transitions").

1. **Windows: a non-activating chart window** (architecture Decision 9).
   - `RowGraphWindow` is a `WS_POPUP` window with `WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST`, owned by the panel window.
   - It is shown with `SW_SHOWNOACTIVATE`, and it answers `WM_MOUSEACTIVATE` with `MA_NOACTIVATE`.
   - It draws with Direct2D, as the panel does. It has its own 200 ms close timer.

2. **macOS: a non-activating child panel** (architecture Decision 9).
   - `RowGraphPanel` is an `NSPanel` with `.nonactivatingPanel` and `.borderless`, with `becomesKeyOnlyIfNeeded`, at a level above the popover window.
   - It is attached as a child window of the popover's window, and it hosts a SwiftUI card (`RowGraphCard`).

3. **Shared pure rules** (architecture Decision 9).
   - The hover state machine, the placement and the chart's range state live in pure code with no platform header: `native/windows/Platform/RowGraphRules.{h,cpp}` and `native/macos/Vitalis/PopoverPanels/RowGraphRules.swift`.
   - Placement: the chart opens on the left of the panel, centred on the row and kept on screen. It opens on the right when the left side has no room.
   - Range: the chart starts on the range of the panel. It never writes back to the panel's remembered range. On macOS that means never `PanelRangeMemory.shared`.
   - Only one chart is open at a time.

4. **Hover state machine** (contracts, "State Transitions"). A row with history and its chart form one hover region.
   - Closed to Open(row): the pointer enters a row with history, or the row gets focus.
   - Open(row) to Open(other row): the pointer enters another row.
   - Open(row) to Closing: the pointer leaves both the row and the chart. The deadline is now + 200 ms.
   - Closing to Open(row): the pointer enters the row or the chart again.
   - Closing to Closed: the deadline passes.
   - Open or Closing to Closed: Esc, the panel closes, or the row loses focus while the pointer is outside.
   - The chart queries `vt_history_query` when it opens, on each range change, and every 10 s while it is open.

5. **Panel rules unchanged.** The rules block of `native/windows/Platform/PanelController.h` (lines 7 to 16) is unchanged by this decision.
   - A click opens a panel, and hovering still opens no panel. The hover here opens the chart window only, which is not a panel.
   - A click on another indicator switches the panel. A click on the same indicator closes it.
   - The panel closes only when it is deactivated, on Esc, or on the toggle click. Nothing closes it on a timer or on the pointer's movement.
   - The 200 ms close timer belongs to the chart window. It does not belong to the panel or to its controller.
   - The chart window never activates, so it never causes the deactivation that closes the panel.
   - Esc still closes the panel. While a chart is open, the first Esc closes the chart and the second Esc closes the panel (item 6).

6. **Row focus and keys** (architecture Decision 11).
   - Numeric rows with history become focus stops after the range buttons and the panel's History card. A focused row opens its chart.
   - While a row has focus, Left and Right change the chart's range, and Esc closes the chart. A second Esc closes the panel.
   - The chart window takes no focus. The keys stay with the panel.
   - The row's accessible description adds the chart summary: range, peak, minimum and average.
   - Process rows get no chart and take no focus for it (FR-011).

7. **Shared History card drawing** (architecture Decision 10).
   - Windows: the inline History card of `ModulePanelContent::Draw` (`ModulePanelContent.cpp:147-165`) moves to `Panels/HistoryCardView.{h,cpp}`. It takes a rectangle, a series list, a range state and its texts. The panel and the chart window both use it.
   - macOS: `HistoryCard` is generalized over a `HistorySource` protocol (series list, range state and query), with size parameters. `PanelModel` implements it for the panel. `RowGraphModel` implements it for the chart, with its own `PanelRange` state.
   - The panel render tests (`PanelRenderTests` and `render-panels.ps1`) must stay pixel-identical after the extraction. That check runs before the chart window is added.

## Alternatives Considered

- **Draw the chart inside the panel.** Rejected. The design package does not change the panel.
- **An activating chart window, or focus inside the chart.** Rejected. The chart would activate and close the panel. Keys stay with the panel instead.
- **A tooltip window class.** Rejected. It cannot host the range buttons.
- **A close timer in the panel controller.** Rejected. The panel rules allow no timer that closes the panel. The timer belongs to the chart window.
- **A copy of the History card code for the chart.** Rejected. Two copies per platform drift apart.

## Consequences

- Each open chart is a second window per panel. On Windows it is owned by the panel window. On macOS it is a child window of the popover's window.
- Risk R1 (architecture): a click in the child `NSPanel` may count as an outside click for the transient `NSPopover`. Spike M0 settles it before the macOS chart work. If the spike fails, the fallbacks of architecture R1 apply. Either the range changes come from the panel's keys and the chart is click-through, or the popover uses `.applicationDefined` with the existing outside-click handling (`PopoverController.swift:430-438`).
- Trade-off on Windows: while a row has focus, its Left and Right keys take over from the body's arrow-key scrolling (`PanelWindow.cpp:910-912`).
- The pixel-identical render check (R7) must pass before the chart window is added. It guards against drift in the extracted card.
- The chart adds a 200 ms close timer and one query every 10 s while open. It adds no thread. The one-thread-per-handle rule of AGENTS.md applies to its queries.
- Claims. Intended: the decisions above. Implemented: the core, the macOS shell and the Windows shell. Verified: only as `specs/archived/popup-history-storage/validation/macos-2026-12-09.md` and `specs/archived/popup-history-storage/validation/windows-2026-12-10.md` show. The hands-on checks of both platforms are done, as reported by the owner on 2026-12-11. The records in `specs/archived/popup-history-storage/validation/` still list their rows as recorded, some of them Partial or Not run, and no measured value is recorded for the rest. SC-001 (every row of FR-010 opens its chart on hover and on focus, and no process row does) is checked on each platform's hands-on checklist.

## Amendment

**Date:** 2026-12-09.

On macOS the chart window never becomes key, so VoiceOver on a focused row cannot read the chart from the window. Instead of adding the summary to the row's accessible description (item 6), the shell announces the summary (range, peak, minimum and average) through `NSAccessibility` (`.announcementRequested`) when the chart opens or moves to another row and when its range changes. The row keeps its hint, "Shows the history chart".

## Amendment

**Date:** 2026-12-10.

The range item of the decision changes in one respect. The chart no longer starts on the panel's range every time it opens. Until the user picks a range in a floating chart, it starts on the panel's range, as decided. After a pick, every floating chart that opens, on any row, starts on the range picked last. One value is shared by all floating charts, not one per row, and it is kept in memory until the app restarts. Nothing is written to disk and no timer is added. The rule that the chart never writes back to the panel stays: the value is separate from the panel's range and from `PanelRangeMemory`. On macOS it is `RowGraphRangeMemory`, read by `RowGraphModel` when it is created and written by `select(range:)`, so the range buttons and the Left and Right keys both store it. The Windows shell is intended to behave the same way when it is built. Reason: a user who chose 6 hours found the chart back on 1 hour each time the pointer left the chart and returned.

## Amendment

**Date:** 2026-12-10.

The Windows shell is implemented in this branch. It follows the decision above, with the differences below. The decision text above is not changed, and the Claims line in Consequences describes the state on 2026-12-09 and stays as written. Updated on 2026-12-11, see the Claims line above.

- **Chart window (item 1).** The chart is `RowGraphWindow` (`native/windows/Vitalis/Panels/RowGraphWindow.h`). It is owned by the panel window and reads the history through the `IRowGraphHost` interface that is passed to it. The panel drives it with `PointerEnteredRow` and `PointerLeftRow` for the pointer, `RowFocused` and `RowBlurred` for the keyboard focus, `Escape` and `StepRange` for the keys, `Refresh` on each panel tick, and `PanelClosed`.
- **Close timer (items 1 and 4).** The chart has a one-shot close timer of 200 ms. It is armed only while the chart is closing, after the pointer has left both the row and the chart, and no timer runs while the chart is open. The query every 10 s runs on the panel's tick: `Refresh` queries again when 10 s have passed.
- **Panel deactivation (item 5).** The panel still closes when it is deactivated. Its `WM_ACTIVATE` deactivation is ignored when the window that becomes active is the chart window. No other rule of item 5 changes.
- **Range (item 3 and decision D10).** The chart starts on the panel's range until the user picks a range in a floating chart. After a pick, every floating chart that opens, on any row, starts on the range picked last. That value is kept in memory until Vitalis restarts and is never written to disk. A range picked in the chart never changes the panel's range. This is the Windows form of the amendment of 2026-12-10 above, and it follows spec FR-013.
- **Focus and keys (item 6).** The rows that have history are focus stops after the range buttons, the chart and, in the Disk panel, the disk list. Shift+Tab moves backward. While a row with a chart has focus, Left and Right change the range of its chart (`StepRange`), and Up, Down, Home and End still scroll the panel. Esc closes a visible chart first (`Escape` consumes the key), and a second Esc closes the panel. The chart window takes no focus, so the keys stay with the panel.
- **Accessible description (item 6).** The row keeps the UI Automation help text "Shows the history chart". The row description does not carry the chart summary (range, peak, minimum and average). Those values are shown in the chart itself. On Windows this replaces the description rule of item 6.
- **Diagnostic.** `Vitalis.exe --render-row-graph <module> --row <n> --out <png> ...` renders a row chart offscreen, as `--render-panel` renders a panel. It is a development diagnostic, not part of the user interface.
- **Claims.** Implemented: the Windows shell is in this branch, so it is no longer pending. Its automated checks ran on the development machine on 2026-12-10. It built clean at warning level 4. `tests.exe` ran with 19 known failures that also fail on the tree before this work (tray golden pixel differences of the tray font on that machine). The offscreen panel renders were compared. `render-panels.ps1` and `run-panel-check.ps1` were not run. Verified: nothing for Windows yet. Its hands-on checklist, which checks SC-001 on Windows, has not run, and no Windows validation record is written yet.
