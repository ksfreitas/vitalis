# Validation: popup open and close transition, macOS

**Feature**: `popup-open-transition` ([spec](../spec.md), [architecture](../architecture.md), [plan](../plan.md)). Plan task T014, and the record part of T028.
**Date**: 2026-12-24; on-screen run and second test run 2026-12-26. Settings window size: 2026-12-26.
**Machine**: `Mac17,12`, Apple M5 Pro, macOS 27.3.1, one display on 2026-12-24, two on 2026-12-26.
**Build**: version 0.1.1 plus the uncommitted changes of branch `popup-open-transition` (base `21a410c`).

Claims, kept apart:

- **Implemented**: the code of the branch in `native/macos/`, and the PanelFade code of `native/windows/Platform/`, which is compiled on the Mac only. Unit tests prove the logic, not how the transition looks.
- **Verified**: the automated checks and the idle CPU measurement below, and the rows marked Pass in the automated on-screen run, on this Mac, on 2026-12-24 and 2026-12-26.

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

**SC-006: Recorded.** No growth of idle CPU was seen.

Run with `tools/tests/measure-menubar-cpu.sh --warmup 15 --window 60`, with no popover open and the screen unlocked. The before and after builds ran alternately.

| Run | Before (% of one core) | After (% of one core) |
|---|---|---|
| 1 | 0.75 | 0.78 |
| 2 | 0.82 | 0.82 |

The difference is within the variation between runs, so no growth was seen.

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

Observed, not judged: in this build the content of the panel went on changing after the opening fade, until 0.6 to 0.9 s after the click in the four openings by click that were read, and until about 0.4 s with less motion. The plain `NSPopover` held a solid color block, so it has no content to compare, and the previous build was not recorded.

To run the build: `open build/macos/Vitalis.app` (quit any running Vitalis first).
