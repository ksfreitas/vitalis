# ADR-0024: macOS: the menu bar item menu opens when the mouse button is released

**Status:** Accepted
**Date:** 2026-12-28

## Context

A left click on a menu bar item opens the popover, and a right click or a control-click opens the menu. So the menu cannot stay attached to the status item, because an attached menu would take the left click from the popover. Before this change, the menu was attached to the status item and opened with `performClick` from the button action. The button was registered for `leftMouseUp` and `rightMouseUp`.

Observed on 2026-12-28 on one Mac with macOS 27.3.1 (build 26C91), with a throwaway probe:

- The menu was visible only while the button was held.
- The probe's action arrived with the button still held.
- Opening with `popUp` on a later run loop turn closed on release every time it was tried.
- `popUp` called directly in the action closed on release once.
- Both variants that waited for the release stayed open.
- The probe's copy of the app's own sequence stayed open. Why it differs from the app is not explained.

A third-party report says that macOS 27 performs the click on press and does not pass the real release to the app: https://actondon.com/blog/macos-27-status-item-clicks. This project has not verified that.

**Claim status**

- Intended: the decision below.
- Implemented: `StatusItemController.showMenu` and `runAfterMouseRelease` in `native/macos/Vitalis/StatusItems.swift`, covered by `native/macos/Tests/StatusItemsTests.swift`.
- Observed: the probe results above, on one Mac.
- Verified: not yet. The owner checked the menu by hand on 2026-12-28; there is no validation record.

## Decision

The menu is built during the action. It is attached and opened only after `NSEvent.pressedMouseButtons` is zero. While a button is held, a 20 ms timer in the common run loop modes polls `NSEvent.pressedMouseButtons`. No timer exists otherwise. Where the action already arrives after the release, the menu opens at once.

## Alternatives Considered

- **`popUp` at the button on press.** Rejected: in the probe, the release closed the menu.
- **A global event monitor for the release.** Rejected: it is more code, and the release can happen before the monitor is installed.
- **Keeping the menu attached.** Rejected: it would take the left click from the popover.

## Consequences

- On macOS 27 the menu appears on release instead of on press.
- Press, drag to a row and release no longer chooses a row.
- The check of the fix in the app itself is manual.
