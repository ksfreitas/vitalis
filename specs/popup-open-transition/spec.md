# Feature Specification: Popup open and close transition

**Feature Branch**: `popup-open-transition`
**Input**: owner request of 2026-12-22 (this session). In short: the detail popup of Vitalis should appear with the same transition as the popup of the owner's sibling app `telaviva-oled`, on macOS and on Windows. On 2026-12-26 the owner added one item to this feature: the Settings window has the same size on macOS and on Windows, the one of `telaviva-oled` (US-006).

## Context and Understanding

A click on an indicator (the small chart in the menu bar, the notification area or the taskbar widget) opens the detail popup. In Vitalis the popup appears and disappears in a single frame. In `telaviva-oled` it appears with a short system transition. The owner uses both apps and wants Vitalis to feel the same.

Claim labels follow AGENTS.md. Everything below was read in the code, except the macOS transition, which was measured on 2026-12-24 with a throwaway program (architecture.md, Measurements). Neither app was run.

**Reference app (`telaviva-oled`, HEAD `f40cf5a`)**

- macOS: the popup is a system popover, and the app leaves its animation at the system default (`native/macos/TelaViva/MenuBarController.swift:209-210`, `:533-534`). There is no custom effect: the transition is the one macOS gives to every popover, on open and on close: the popover fades while it grows from, or shrinks to, its arrow.
- Windows: the code defines no transition for the popup (`native/windows/TelaViva/App.xaml.cpp:279-283`). Its architecture asks for the "system entrance motion" (`specs/archived/windows-version/architecture.md:103`), but no code implements it, and its validation lists the motion as still to check. So the Windows app is not a usable reference for the effect. See Decision 1.

**Vitalis today (HEAD `21a410c`)**

- macOS: the popup is the same kind of system popover, with the animation explicitly turned off since the first version (`native/macos/Vitalis/PopoverController.swift:347`). No ADR, spec or commit message found explains why.
- Windows: the popup is a window drawn by the app. It is shown and destroyed immediately (`native/windows/Vitalis/Panels/PanelWindow.cpp:168`, `:179-186`). The only animation in the app is the 100 ms fade of the taskbar widget (ADR 0021).
- The design package has one motion rule (`design/vitalis-design-system/README.md:29`). It covers tray icons and charts, asks to respect "reduce motion", and says nothing about how the popup appears.

## Feature Description

The popup appears and disappears with a short, discreet transition, the same on every way of opening it. The transition is only about the popup as a whole. What is inside it (values, charts, lists) keeps changing without animation, as the design package requires.

The transition never makes the app feel slower: the popup starts to appear as quickly as today and accepts clicks and keys while the transition runs. It costs nothing while no popup is opening or closing. People who ask the system for less motion keep today's immediate behavior.

## Requirements *(mandatory)*

### Proposed solution

- **US-001**: As a macOS user, I see the popup appear with the same transition as in `telaviva-oled`, so both apps feel alike.
- **US-002**: As a Windows user, I see an equivalent transition when the popup opens from the notification area or from the taskbar widget.
- **US-003**: As a user, I see the popup leave with a matching transition when I dismiss it.
- **US-004**: As a user who turned on "reduce motion" (macOS) or turned off animation effects (Windows), I see the popup appear and disappear at once.
- **US-005**: As a user who clicks quickly, I always get the popup I asked for, even when I click during a transition.
- **US-006**: As a user of both systems, I see the Settings window open with the same size as the one of `telaviva-oled`.

### Functional Requirements

- **FR-001**: On macOS, the popup MUST open with the system's standard popover transition, the one `telaviva-oled` uses. No custom effect is created.
- **FR-002**: On Windows, the popup MUST open with a short transition from every entry point: tray icon, taskbar widget and keyboard. The effect is a short fade in, in place, without movement (Decision 1).
- **FR-003**: The popup MUST close with a matching transition when the user dismisses it (click outside, Esc, second click on the same indicator): the system's own on macOS, a short fade out on Windows (Decision 2).
- **FR-004**: When the system asks for less motion, the popup MUST appear and disappear at once on both platforms. The setting MUST be read at each opening and closing, so a change applies without a restart.
- **FR-005**: Closing caused by the app or the system (quit, sleep, screen lock, removed indicator) MUST NOT wait for a transition.
- **FR-006**: The popup MUST accept clicks, the wheel and keys from the moment it starts to open. While it closes it MUST NOT accept input.
- **FR-007**: The content MUST stay complete and drawn until the closing transition ends. It MUST NOT go blank or change size first.
- **FR-008**: A click during a transition MUST lead to the same final state as today: same indicator closes, another indicator opens its popup, and a click that just dismissed a popup does not reopen it.
- **FR-009**: With a popup open, a click on another indicator MUST make the old popup leave at once and open the new one with the transition (Decision 3).
- **FR-010**: Changes of size while the popup is open MUST stay immediate (Decision 4).
- **FR-011**: The work that exists only for an open popup (faster updates, extra readings, per-process network list) MUST stop when the popup is dismissed, and MUST NOT be prolonged by the closing transition.
- **FR-012**: The transition MUST create no timer, thread or memory use that outlives it (AGENTS.md, "Lightness first").
- **FR-013**: On Windows, the transition MUST look right with the taskbar on any edge, on any monitor and scale, with rounded corners and shadow, and in light, dark and high contrast themes.
- **FR-014**: The motion rule of the design package, the user guide, the changelog and the code comments that say the panels never animate MUST be updated in the same change. The decision MUST be recorded in an ADR.
- **FR-015**: On both platforms the Settings window MUST open at 1100 x 800 (points on macOS, DIP on Windows), smaller only when the screen cannot hold it, with a minimum of 760 x 560 and no maximum. The widths of the sidebar and of the navigation pane do not change (Decision 6).

### Out of scope

- The tray icons, the menu bar items and the taskbar widget itself, including its existing fade.
- Animation of values, charts or lists inside the popup.
- The small floating chart shown when hovering a row, the right-click menu and the Settings window (Decision 5; the size of that window is a separate requirement, FR-015).
- A Vitalis setting to turn the transition on or off: the system setting decides.
- Any change to `telaviva-oled`.

## Success Criteria *(mandatory)*

### Measurable Outcomes

- **SC-001**: On the same Mac, side by side, the owner sees no difference between the transitions of the Vitalis and `telaviva-oled` popups, on open and on close.
- **SC-002**: The first visible frame still comes within 150 ms of the click, on both platforms (existing SC-009 of `vitalis-system-monitor`).
- **SC-003**: On Windows, each transition ends within 200 ms of its first frame (proposed limit, to be confirmed in the design) and shows no flicker, blank frame or jump.
- **SC-004**: With less motion requested in the system, no intermediate frame is seen on open or close, on either platform.
- **SC-005**: In 20 fast repeated clicks on one indicator, and 20 alternating between two, the popup is never stuck, blank, duplicated or left open.
- **SC-006**: With no popup open, idle CPU use, wakeups and memory do not grow compared with the version before the change, measured with the existing scripts on the same machine.
- **SC-007**: All existing automated checks pass. The rules for reduced motion and for clicks during a transition have automated tests.
- **SC-008**: On both platforms the Settings window opens at 1100 x 800 on a screen that holds it and cannot be resized below 760 x 560.

## How it should be tested

- Automated: the open and close rules, including clicks during a transition and the reduced-motion choice, are tested without a real window, like the existing `PopoverControllerTests.swift` and `panel_controller_tests.cpp`. On Windows, the progress of the effect over time is tested the same way as the widget fade (`widget_animation_tests.cpp`).
- Hands-on on macOS: SC-001, SC-002, SC-004 and SC-005.
- Hands-on on a Windows PC: SC-002 to SC-005, with the taskbar at least at the bottom and one other edge, from the tray icon and from the widget. It cannot be done on this Mac, so the Windows part stays "implemented" and not "verified" until that run is recorded.
- Settings window size: the sizing rules have automated tests (`SettingsViewLogicTests.swift`, `SettingsWindowTests.swift`, `window_sizing_tests.cpp`); SC-008 also needs a hands-on check on each platform.

## Clarification Needed

None open.

### Decisions

The owner was asked on 2026-12-22, with one recommended option per question, and was told that a skipped question takes the recommendation. On 2026-12-24 the owner asked to go on to the design and the plan without changing any of them.

1. **Windows effect.** A short fade in and out, close to the look of macOS. Not chosen: the Windows 11 flyout movement. The measurement made later shows that the macOS effect also grows from the arrow; the Windows fade does not reproduce that part (architecture.md, Decision 5).
2. **Closing.** Both open and close have the transition. Not chosen: open only.
3. **Changing indicator with the popup open.** The old popup leaves at once and the new one opens with the transition. Not chosen: change with no transition.
4. **Size changes while open.** They stay immediate. Not chosen: the system animation.
5. **Other surfaces.** Only the main popup changes. Not chosen: the floating row chart.
6. **Settings window size** (2026-12-26). The owner asked for the size of `telaviva-oled` on both platforms. The macOS maximum size is removed, because `telaviva-oled` has none. The rule that shows only icons in the Windows navigation below 780 DIP stays, because only the size was asked for: at the minimum width the Vitalis navigation shows icons, and the one of `telaviva-oled` does not.

## Notes

- **Closing on macOS.** Today the content is released right after the close request (`PopoverController.swift:461-472`). With a closing transition that could blank the popup while it is still visible (FR-007). The design must cover it.
- **Close notice on macOS.** The app learns of a click outside only when the system says the popover has closed, and with a transition that notice is expected later. It affects the 0.3 s rule that avoids reopening (`PopoverController.swift:65-66`, `:79`), the bookkeeping of the app's own closes (`:420`, `:452-454`) and FR-011.
- **Closing on Windows.** The window is destroyed on the spot when it loses focus. A closing transition needs the window to live a little longer, without focus and without input. The 300 ms rule against reopening (`PanelController.h:43`) must keep working.
- **Reduced motion.** Windows has no reading of this system setting in the code today, and the macOS helper that reads it (`PanelComponents.swift:97-101`) is used only by a test.
- **Validation script.** `tools/windows/validate/run-panel-check.ps1` names the app log as the source of the opening time. The meaning of that number (click to first frame) must not change.
- **Release.** Version 0.1.1 is prepared but not published. This change goes under `Unreleased` in the changelog unless the owner decides otherwise.
