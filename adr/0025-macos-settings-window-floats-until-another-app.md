# ADR-0025: macOS: the settings window floats until another app is activated

**Status:** Accepted
**Date:** 2026-12-28

## Context

Vitalis is a menu bar app. When the user chooses Settings or About from the menu of a menu bar item, the app is not active. On macOS 14 and later, activating an app is a request that the system may refuse.

Observed on 2026-12-28 on one Mac with macOS 27.3.1:

- Opening Settings from the menu sometimes left the window behind the front app.
- In the unified log, the app asked to come to the front in both the working and the failing attempts. In the failing ones the system did not do it and ordered the window below the front app's window.
- Asking earlier, before the window was built, did not fix it.
- A throwaway probe started from the terminal reproduced a normal window ordered below the front app while `NSApp.isActive` and `isKeyWindow` both read true. So those two values cannot decide the window level.
- In the probe, a floating window stayed on top. Setting it back to the normal level when Safari or Finder was activated put it behind that app.

**Claim status**

- Intended: the decision below.
- Implemented: `SettingsWindowController.bringToFront` in `native/macos/Vitalis/Settings/SettingsWindowController.swift`, covered by `native/macos/Tests/SettingsWindowTests.swift`.
- Observed: the log and probe results above, on one Mac.
- Verified: not yet. The check of the fix in the app is manual.

## Decision

The window level is floating each time the window is shown. It goes back to normal when `NSWorkspace` reports that another application was activated. There is no timer and no polling. The workspace notification is observed only while the window floats.

## Alternatives Considered

- **Ask for activation earlier.** Tried, and it did not work.
- **Ask again later.** The retries in the log were refused too.
- **Decide from `NSApp.isActive`.** Rejected: it read true with the window hidden.
- **Keep the window floating always.** Rejected: it would cover other apps after the user switched away.

## Consequences

- The window is visible even when activation is refused. It may then need a click to take the keyboard.
- While the user stays in the app that was already in front, the window stays above it until it is closed or another app is activated.
- The check in the app itself is manual and not done yet.
