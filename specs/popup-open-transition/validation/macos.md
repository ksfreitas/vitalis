# Validation: popup open and close transition, macOS

**Feature**: `popup-open-transition` ([spec](../spec.md), [architecture](../architecture.md), [plan](../plan.md)). Plan task T014, and the record part of T028.
**Date**: 2026-12-24; on-screen run and second test run 2026-12-26. Settings window size: 2026-12-26.
**Machine**: `Mac17,12`, Apple M5 Pro, macOS 27.3.1, one display on 2026-12-24, two on 2026-12-26.
**Build**: version 0.1.1 plus the uncommitted changes of branch `popup-open-transition` (base `21a410c`).

Claims, kept apart:

- **Implemented**: the code of the branch in `native/macos/`, and the PanelFade code of `native/windows/Platform/`, which is compiled on the Mac only. Unit tests prove the logic, not how the transition looks.
- **Verified**: the automated checks and the idle CPU measurement below, and the rows marked Pass in the automated on-screen run, on this Mac, on 2026-12-24 and 2026-12-26.
- **Not verified**: the transition as used by hand, with a real mouse and keyboard (the hands-on rows are Not run), and the row marked Not determined.

## Automated checks (run on this Mac)

- `scripts/build-macos.sh --test`: 718 tests, 2 skipped, 0 failures. Pass. It includes `PopoverMotionTests`, `PopoverControllerTests` and `PopoverLifecycleTests` (17 tests on real popovers, none skipped; repeated 10 times in a row without a failure).
- `scripts/build-macos.sh --test` again on 2026-12-26, with the screen locked, after three lifecycle tests with the row chart shown were added (20 in `PopoverLifecycleTests`): 721 tests, 3 skipped, 0 failures. Pass. The third skip is `testAfterTheTransitionAClosedPopoverIsReleased`, because no transition ends on a locked screen; it ran and passed on 2026-12-24. With the line that takes the chart down removed from `PopoverController.retire`, two of the three new tests failed. After a code review of these tests, run again on 2026-12-26 with the screen unlocked: 721 tests, 2 skipped, 0 failures, and `testAfterTheTransitionAClosedPopoverIsReleased` passed. Pass.
- `scripts/build-macos.sh` (release build): Pass.
- `cargo fmt --all -- --check` and `cargo clippy --workspace --all-targets --locked -- -D warnings`: Pass. `cargo test --workspace --all-targets --locked`: 1444 passed, 0 failed, 17 ignored. Pass.
- `tools/tests/test-design-english.sh` and `tools/tests/test-strings-parity.sh`: Pass.
- The PanelFade tests of the Windows part, compiled and run on the Mac with `c++ -Wall -Wextra -Werror`: 9 tests (8 of PanelFade and 1 of the harness), 0 failed. Not built with MSVC.
- Settings window size (US-006), 2026-12-26, on `4ba5b72` plus this change: `scripts/build-macos.sh --test`: 722 tests, 3 skipped, 0 failures. Pass. The skips are two opt-in `SettingsWindowTests` and `testAfterTheTransitionAClosedPopoverIsReleased`, whose transition did not end in that session. `scripts/build-macos.sh` (release build): Pass. The sizing tests of the Windows part, compiled and run on the Mac with `c++ -std=c++17 -Wall -Wextra -Werror`: 26 tests, 0 failed. Not built with MSVC.
- Pictures of the pages at the minimum size, made by the tests, offscreen: the General page and the Menu bar page were looked at. No control was cut off; on the Menu bar page the item names wrap onto two or three lines.

## Idle CPU (SC-006)

**SC-006: Partial.** No growth of idle CPU was seen; wakeups and memory are Not run.

Run with `tools/tests/measure-menubar-cpu.sh --warmup 15 --window 60`, with no popover open and the screen unlocked. The before and after builds ran alternately.

| Run | Before (% of one core) | After (% of one core) |
|---|---|---|
| 1 | 0.75 | 0.78 |
| 2 | 0.82 | 0.82 |

The difference is within the variation between runs, so no growth was seen. Wakeups and memory were not measured.

The measurement was taken before the fixes of the code review, which change what happens on closing, pause and quit, not the idle path.

## Automated on-screen run (2026-12-26)

A throwaway driver, not kept in the repository, ran the popover code of this build on real status items. It posted mouse and key events to its own windows, without the Accessibility permission, so no real pointer or keyboard was involved and "a click outside" means a click on a window of the driver. Reduce Motion was injected, not switched in System Settings. The screen was recorded and read frame by frame. The rows were observed with the screen unlocked, two displays connected and the popovers on the main one. These results do not replace the hands-on rows.

| Observation | Result |
|---|---|
| A click on an item opens the popover, which takes the key window | Pass |
| A second click on the item, Esc and a click outside close with the transition: the visible fade ends about 100 to 120 ms after the close starts, and `popoverDidClose` comes about 0.5 s after `popoverWillClose` | Pass |
| The same close on a plain `NSPopover`, standing in for telaviva-oled: about 110 ms, so the two match | Pass |
| The opening fade lasts about 200 ms, like that of the plain `NSPopover` | Pass |
| After Esc the focus is on the item | Pass |
| A click on another item closes the old popover at once and opens the new one | Pass |
| A click on the item while the popover closes opens a new one, and Esc works in it | Pass |
| With less motion, the popover appears and leaves without intermediate frames | Pass |
| A height change while open is drawn in one frame | Pass |
| 20 fast clicks on one item end closed; 20 alternating between two items end with one popover, with its content, and none left closing | Pass |
| Quit with the popover open closes it at once | Pass |
| With the row chart shown, a click inside the chart keeps the popover and the chart open | Pass |
| With the row chart shown, a click outside and a second click on the item | Not determined |

On the last row: on this build, with the screen unlocked, both posted clicks left the popover and the chart open, and after the click outside AppKit did not ask the app whether to close. No valid run of the previous build with the screen unlocked exists to compare: real clicks disturbed its unlocked runs, and the other repetitions ran after the screen locked. The lifecycle tests above show that the controller closes the popover and the chart when it gets a close request or a second activation of the item, not that macOS sends either one on a real click. Check rows 7 and 8 by hand also with the row chart shown.

Observed, not judged: in this build the content of the panel went on changing after the opening fade, until 0.6 to 0.9 s after the click in the four openings by click that were read, and until about 0.4 s with less motion. The plain `NSPopover` held a solid color block, so it has no content to compare, and the previous build was not recorded. Watch for it in rows 1 to 3.

## Hands-on checks (owner)

| # | Check | Result | Notes |
|---|---|---|---|
| 1 | Open and close side by side with telaviva-oled (SC-001) | Not run | |
| 2 | No delay felt when opening (SC-002) | Not run | |
| 3 | Reduce Motion turned on and off while the app runs (SC-004) | Not run | |
| 4 | 20 fast clicks on one item (SC-005) | Not run | |
| 5 | 20 fast clicks alternating between two items (SC-005) | Not run | |
| 6 | Esc closes with the transition | Not run | |
| 7 | A second click on the same item closes with the transition | Not run | |
| 8 | A click outside closes with the transition | Not run | |
| 9 | A click on another item with the popup open: the old one leaves at once, the new one opens with the transition | Not run | |
| 10 | A click and a range button in the row chart keep the popup open | Not run | |
| 11 | A height change while the popup is open is immediate | Not run | |
| 12 | No blank popup while it closes | Not run | |
| 13 | Quit with the popup open | Not run | |
| 14 | Sleep or screen lock with the popup open | Not run | |
| 15 | The second display, if there is one | Not run | |
| 16 | Lock the screen (not only display sleep) with a popup open, and again while one closes; unlock: nothing stays on screen | Not run | |
| 17 | Second display: with a popup open, a click on another item there closes the old one at once | Not run | |
| 18 | Keyboard: focus stays on the item after Esc, and Esc works in a popup opened while the previous one closes | Not run | |
| 19 | A closing popup takes no click: click a range button during the fade and nothing changes | Not run | |
| 20 | The Settings window opens at 1100 x 800, or at the visible area of a screen that cannot hold it (SC-008) | Not run | |
| 21 | It cannot be resized below 760 x 560 and has no maximum (SC-008) | Not run | |
| 22 | Every Settings page at the minimum size: nothing cut off | Not run | |

To run the build: `open build/macos/Vitalis.app` (quit any running Vitalis first).

The macOS part is implemented and not verified until these rows have results.
