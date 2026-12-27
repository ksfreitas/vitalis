# ADR-0023: Open and close the popup with a short transition

**Status:** Proposed
**Date:** 2026-12-24
**Feature:** popup-open-transition
**Spec:** [Feature spec](../specs/archived/popup-open-transition/spec.md) · [Architecture](../specs/archived/popup-open-transition/architecture.md)
**Related:**
- [ADR 0020](0020-floating-row-history-charts.md): the row chart closes at once when the popup starts to close. A click in the chart still keeps the popup open.
- [ADR 0021](0021-windows-taskbar-widget.md): the taskbar widget already fades a window by its opacity.

## Context

Today the popup appears and disappears in one frame. On macOS it is a system popover, and its animation has been turned off since the first version. No ADR, spec or commit message explains why. On Windows it is a window drawn by the app, shown and destroyed at once. The only animation in the app is the 100 ms fade of the taskbar widget (ADR 0021).

On 2026-12-22 the owner asked for the same transition as the popup of `telaviva-oled`, on both platforms. That app keeps the system default on macOS, so its popover fades while it grows from, or shrinks to, the arrow. Its Windows code defines no transition for the popup, so it is not a reference for the Windows effect.

The macOS transition was measured on 2026-12-24 with a throwaway program, on one machine (macOS 27.3.1, one display, Reduce Motion off). These are results on one machine, not limits of the system.

- Opening: a fade with growth from the arrow. Nearly full size and opacity after about 150 ms, then a very small settling of about 200 ms.
- Closing: a fade with shrink toward the arrow. Gone after about 100 to 150 ms.
- Notices: `popoverWillClose` comes in the same millisecond as `close()`. `popoverDidClose` comes about 520 ms later. `isShown` is still true right after `close()` returns.
- With `animates = false`: one frame, and `popoverDidClose` arrives before `close()` returns.

**Claim status**

- Intended: the decisions below.
- Implemented: the macOS decisions (1 to 4 and 7) and, since the amendment of 2026-12-26, the Windows decisions (4 to 7).
- Verified: the automated checks, the idle CPU measurement and the rows marked Pass in the automated on-screen run of [the macOS record](../specs/archived/popup-open-transition/validation/macos.md), and on Windows what [the Windows record](../specs/archived/popup-open-transition/validation/windows.md) marks Pass. The transition as used by hand is not verified on either platform. The timings above are measurements, not a validation record.

## Decision

1. **Use the system popover animation on macOS.** `NSPopover.animates` is true unless Reduce Motion is on. There is no duration, curve or layer code. This is what `telaviva-oled` does. The animation runs in the system compositor and follows later macOS changes. The look and the duration belong to macOS, and Apple describes `animates` as a hint.

2. **One `NSPopover` object per opening on macOS.** `PopoverController` creates a popover on each `show`. A closing popover moves to a `closing` list and keeps its content until `popoverDidClose`. Then the content is released, and `MemoryRelief.trim()` runs if no popover is shown or closing. The closing now lasts about half a second. With one object, a click during the close would reuse a popover that is still closing. Identity (`notification.object === shown.popover`) replaces the `pendingOwnCloses` counter.

3. **The session closes at `popoverWillClose`, not at `popoverDidClose`.** For a close the system starts, such as a click outside, the controller sends `.clickOutside` from `popoverWillClose`. The row chart closes there too. `popoverDidClose` only releases. This keeps the extra readings from running on, and it keeps the 0.3 s rule against reopening measured from the same instant as today.

4. **The reason decides whether a close is animated.** One rule on both platforms:

   | Reason | Transition |
   |---|---|
   | Click outside, Esc, second click on the same indicator | Yes |
   | Click on another indicator | Old popup: no. New popup: yes |
   | Pause, sleep, session inactive, layout change, quit | No |
   | Any reason, with less motion requested | No |

   On macOS, `PopoverEffect.hide` gets an `animated` flag set by the state machine. For a system close, `popoverShouldClose` checks the pointer. Over the button of another indicator, the close is immediate. The rule is the pure function `PopoverMotion`. Size changes while the popup is open stay immediate (spec FR-010).

5. **Fade the Windows panel with window opacity.** The panel window is created with `WS_EX_LAYERED`. `SetLayeredWindowAttributes` with `LWA_ALPHA` sets its opacity. A 16 ms window timer runs only during a fade: 150 ms in, 100 ms out, linear in opacity, no movement. Progress comes from the clock, so late timer messages skip steps and do not make the fade longer. The Direct2D painting stays as it is. The taskbar widget already fades a window by its opacity (ADR 0021), there through the constant alpha of `UpdateLayeredWindow`.

6. **A closing Windows panel is a picture only.** `FadeOut` sets a closing state, closes the row chart and adds `WS_EX_TRANSPARENT`, so that clicks reach what is under the panel. While closing, the window drops mouse, wheel, key, scroll, activation and DPI messages, and it answers no accessibility request. At the end it destroys itself. `App::ClosePanel` does everything else at once: the open flag, the core panel, efficiency mode and the tick pace. If the timer cannot start, the window is destroyed at once.

7. **Read the system motion setting at each use.** macOS reads `accessibilityDisplayShouldReduceMotion` through the existing `PanelMotion`. Windows reads `SPI_GETCLIENTAREAANIMATION` through a new `ClientAreaAnimationEnabled()`. If that read fails, there is no transition. Both are read when a popup opens and when it closes, with no observer. Vitalis has no setting of its own for the transition: the system setting decides. macOS does not document whether the popover follows Reduce Motion by itself, so the app decides.

8. **Gate R1 before the Windows part.** The Windows part is not implemented yet. Before it is built, gate R1 must pass on a Windows PC, with a minimal change. R1 asks whether the Direct2D picture, the rounded corners and the shadow (`CS_DROPSHADOW`) follow the window opacity. The architecture reads Microsoft's documentation as excluding rounding only for per-pixel layered windows and window regions. No source confirms this window. If the picture fails, the owner chooses between a snapshot window (`UpdateLayeredWindow`, as the widget does) and no effect on Windows. If only the shadow fails, the test is repeated without `CS_DROPSHADOW` on Windows 11.

## Alternatives Considered

- **Growth from the icon on Windows.** It needs per-pixel transparency around a scaled picture, through a DirectComposition painting path or a second window that shows a snapshot. That is more code and memory for 150 ms of effect.
- **`AnimateWindow`.** It blocks the UI thread and does not suit a window painted with Direct2D.
- **Windows 11 flyout movement.** Not chosen by the owner.
- **A custom fade on macOS.** A fade of the popover window would not match the reference, and it costs more code.
- **One reused `NSPopover` with a queued opening.** The next opening waits for `popoverDidClose`, which adds up to 520 ms to a click. Reopening the same object during its close is not documented.
- **A longer reopen guard.** It would block deliberate second clicks.

## Lightness

- **Disabled means free.** With no popup opening or closing, nothing extra runs: no timer, no thread and no observer. The motion setting is read only when a popup opens or closes.
- **No leftovers.** The transition creates no timer, thread or memory that outlives it (spec FR-012). The 16 ms timer exists only during a Windows fade. One exception is measured: with the screen locked, an animated close does not end. On pause and at quit the app releases every popover that is still closing.
- **Small objects.** Each macOS opening creates a small popover object. The memory of a closed panel is returned about half a second later than today.
- **Less motion costs nothing extra.** The layered style stays on for the life of the Windows panel. With less motion the opacity is 255 from the start, so there is one code path.
- **Work stops at once.** Faster updates, extra readings and the per-process network list stop when the popup is dismissed, not when the closing transition ends (spec FR-011). The core is not changed.

## Consequences

- The 0.3 s reopen rule and the stop of the extra readings still follow the start of a close, as today. The bookkeeping of the app's own closes changes: the identity check replaces the counter.
- The notice order was measured on macOS 27.3.1 only. If an older version differs, `popoverDidClose` sends `.clickOutside` as a fallback when the popover is still `shown` (architecture Risk R3).
- On Windows, the old panel may show a few frames of fade between the press and the release of the mouse button. The shell sends the tray selection only on release.
- On Windows, after Esc the panel keeps the keyboard for up to 100 ms more, and keys typed in that time are lost.
- The Windows effect is a fade only. It does not grow from the icon as the macOS effect does.
- The core, the C ABI, the settings and the strings do not change. The design package, the user guide, the changelog and the code comments that say panels never animate must be updated in the same change (spec FR-014).
- A closing popover takes no pointer or keyboard input, and no row opens a chart on it (spec FR-006).
- With the screen locked, macOS does not finish an animated close and `popoverDidClose` does not come. `closeIfOpen`, which runs on pause and at quit, releases the popovers that are still closing.
- The transition as used by hand is not verified. The macOS part needs a hands-on check next to `telaviva-oled` (spec SC-001, SC-002, SC-004 and SC-005). The Windows part needs gate R1, then a hands-on check on a Windows PC. Until a validation record says so, both stay unverified.

## Amendment (2026-12-26): the Windows part

Gate R1 passed on a Windows 11 PC: the Direct2D picture, the rounded corners, the shadow, both scroll bars and the hit test follow the layered window, so Decision 5 stands as written and `CS_DROPSHADOW` stays. The record is [validation/windows.md](../specs/archived/popup-open-transition/validation/windows.md). Decisions 4 to 7 are implemented. Two details were settled in the code:

- A window whose fade in was armed but not started is destroyed without a fade out, because nothing of it was seen.
- `ArmFadeIn` forgets a fade that is running, so a timer message already queued changes nothing.

The fade as used by hand is not verified. The first visible step comes after the first paint, so the 150 ms opening limit (spec SC-002) is at risk on Windows and is still to be checked.
