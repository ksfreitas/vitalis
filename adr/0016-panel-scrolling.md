# ADR-0016: Panel scrolling

**Status:** Accepted
**Date:** 2026-12-08
**Feature:** windows-popup-visual-parity
**Spec:** [Spec](../specs/archived/windows-popup-visual-parity/spec.md)
**Related:** [ADR 0001](0001-two-process-windows-shell.md) (panel frame), [ADR 0011](0011-vitalis-system-monitor.md) (lightness first).

## Context

The Windows panels were as tall as their content. The content grows with the number of disks, the listed processes and the logical processors, so a tall panel ran past the work area. The macOS panels scroll. The design package says the system draws scroll bars (spec FR-004, owner option B).

## Decision

The panels use the system's own scroll bar. The owner rejected a drawn thumb. The decision has these parts.

1. **Native bar on the panel window.** The panel window has the `WS_VSCROLL` style. `Relayout` measures the content at 340 DIP and caps the window height to the work area minus two margins (`PanelViewportHeight`). When the content is taller than that viewport, the window shows the bar (`SetScrollInfo` with `SIF_RANGE`, `SIF_PAGE` and `SIF_POS`) and widens by the bar width (`GetSystemMetricsForDpi(SM_CXVSCROLL, dpi)`). The client stays 340 DIP wide, so the content layout does not change.
2. **Offset as a translation and a clip.** The scroll offset is a Direct2D translation plus a clip in `DrawPanelContent`. The window adds the offset to pointer coordinates before it passes them to the content. The whole body scrolls, title included.
3. **One pure scroll model.** `ScrollModel` in `native/windows/Platform` holds `ScrollState` (viewport, content and offset) and the scroll arithmetic: clamping, scrolling by a step, revealing a range, wheel lines, pages, Home and End. The window and the Disk list each hold one `ScrollState`. The model has no window, so its arithmetic is tested alone.
4. **Keyboard and wheel.** The window handles `WM_MOUSEWHEEL` and `WM_VSCROLL`. For keys, the content handles the key first. Page Up and Page Down move by a viewport, and Home and End go to the ends. Up and Down move by a line when no item has focus. After a handled key, the window finds the rectangle of the focused item and scrolls it into view. The focus rectangles already come from the accessibility model, so the content interface needs no method for focus.
5. **UI Automation.** `PanelElement` exposes `IScrollProvider` on the root. Its requests go through `PanelA11yRequest`: `VerticallyScrollable`, `VerticalScrollPercent`, `VerticalViewSize`, `Scroll` and `SetScrollPercent`. The accessible rectangles are translated by the offset and clipped to the viewport, so `IsOffscreen` reports the real state. `FingerprintOf` includes the offset, so a scroll raises the structure event.
6. **Disk list viewport.** The Disk list shows three rows (`kVisibleDiskRows = 3`) inside a clip, with its own `ScrollState`. When there are more than three rows, the window creates one child `SBS_VERT` scroll bar over the list. The wheel goes to the list first and to the window when the list is at its end. Row focus moves the list offset. Hit tests and accessibility rectangles add the list offset. The child bar is not a tab stop, so focus stays with the panel. `IPanelContent` gets two defaulted methods for the inner region.
7. **Compact CPU rings.** Up to 32 logical processors keep eight rings per row. Above that, the rings per row grow so the block never exceeds four rows. The diameter and the gap shrink to a floor of 8 DIP and 2 DIP. At the floor a row holds 29 rings, so 116 logical processors fill four rows. Above 116 logical processors the window scroll takes over. The CPU rings do not scroll on their own.

## Consequences

- **Spec text.** The title and the header scroll with the body, so no header stays in place. Spec FR-003 is amended to say that the body scrolls. Spec FR-006 is amended from "scroll its rings" to "compact rings".
- **Cost.** The scroll path adds no timer, no thread, no request and no sampling source. It runs on input and on relayout. The native bar and the Disk list scroll exist only while their content is taller than the viewport. These are costs by construction; nothing was measured.
- **Unverified, hands-on.** These checks stay Not run until someone runs them on a named machine (see `specs/archived/windows-popup-visual-parity/validation/README.md`):
  - A click on the native bar keeps the panel open. The close rule keys on `WM_ACTIVATE(WA_INACTIVE)`, and a click on the non-client bar of the active window should not send it. If the check fails, the fix is decided then. The candidates are handling `WM_NCACTIVATE` or `WM_MOUSEACTIVATE`.
  - How DWM rounds the corners at the ends of the bar.
  - Wheel and keyboard scrolling on a real monitor.
  - The CPU ring layout with 64 logical processors.
- **Claims.** Intended: the behavior above. Implemented: only what the code and the unit tests show. The unit tests prove the logic, not the hardware behavior. Verified: nothing yet.

## Alternatives Considered

- **A child `SBS_VERT` control for the whole panel.** Not chosen. It is an extra window to place and to focus. The Disk list uses one, because it needs a region inside the panel.
- **A drawn scroll thumb.** Not chosen. The owner rejected it, and it adds drawing code.
- **Scroll code in `PanelWindow` only.** Not chosen. It cannot be tested without a window, and the Disk list would repeat it.
- **A height input to `IPanelContent::Measure`.** Not chosen. Every content class would change. The cap is applied in `PanelWindow` instead.
- **A sticky header.** Not chosen. The content would draw twice, or the header would be exposed separately. The panel scrolls only on small screens or with very tall content, so the cost does not pay.
- **The window scroll for the Disk list.** Not chosen. Eight disks make a 428 DIP card.

## Amendment (2026-12-09): design package reference removed

The statement in Context that the design package says the system draws scroll bars refers to the design package documentation, which was removed from `design/vitalis-design-system/` on 2026-12-09 (see the amendment of ADR 0011). The documentation remains readable in the git history, and the decision here is unchanged.
