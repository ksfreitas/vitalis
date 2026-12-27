# Tasks: Popup open and close transition

**Branch**: `popup-open-transition` **Specs**: [spec.md](spec.md) **Architecture**: [architecture.md](architecture.md) **Status**: In Progress ⏰ (implemented on both platforms; pending on Windows: run-panel-check (T022) and idle cost (T024); hands-on checks not run on either platform)

Conventions for every task: tests first, seen failing before the code (AGENTS.md). Code comments and docs in en-US. No new user-visible string, setting or ABI change. The quality gates (`cargo fmt --all -- --check`, `cargo clippy --workspace --all-targets --locked -- -D warnings`, `cargo test --workspace --all-targets --locked`) pass before each commit. Phases tagged **[Mac]** run on the Mac, phases tagged **[Win]** need the Windows PC, and phases without a tag run anywhere.

Story map: US-001 macOS opening, US-002 Windows opening, US-003 closing, US-004 less motion, US-005 fast clicks, US-006 Settings window size. The phases follow the two shells, because each shell delivers all its stories in the same files. "Decision N" is a decision of architecture.md.

Times are for Claude Code to do the tasks and are rough: most of it is waiting for builds and tests, which was not measured. The hands-on checks are the owner's time and are listed apart.

## Phase 1: Setup ✅ (~2 min)

- [x] T001 Write `adr/0023-popup-open-close-transition.md` in the format of the other ADRs: the system animation on macOS, one popover per opening, closing at `popoverWillClose`, the reason table, the opacity fade on Windows with its alternatives (growth from the icon, `AnimateWindow`, flyout movement), the closing window as a picture only, the system motion setting, and gate R1 as a condition of the Windows part. Relate it to ADR 0020 and ADR 0021.

**Checkpoint**: ✋ Decision recorded before any code.

**Notes** (2026-12-24): The ADR is written, status Proposed.

## Phase 2: Foundational, the pure rules ✅ (~5 min)

⚠️ CRITICAL: T002 and T003 block Phase 3; T004 and T005 block Phase 5. Both pairs are done on the Mac.

- [x] T002 [P] [US3] [US4] Write failing tests in `native/macos/Tests/PopoverMotionTests.swift` for `PopoverMotion.animatesDismissal(clicked:open:reduceMotion:)`: no item under the pointer animates; the open item animates; another item does not; with `reduceMotion` nothing animates.
- [x] T003 [US3] [US4] Create `native/macos/Vitalis/PopoverMotion.swift` until T002 passes. Run `scripts/build-macos.sh --test`, which generates `Vitalis.xcodeproj` again when XcodeGen is installed; the regenerated project goes in the same commit.
- [x] T004 [P] [US2] [US3] Write failing tests in `native/windows/Tests/panel_fade_tests.cpp`, in the style of `widget_animation_tests.cpp`: idle until started; in goes 0 to 255 linearly in 150 ms; out goes 255 to 0 in 100 ms; out started halfway through in begins at the current opacity, never rises and takes the time in proportion; times before the start and long after the end clamp; `Active()` clears at the end.
- [x] T005 [US2] [US3] Create `native/windows/Platform/PanelFade.h` and `PanelFade.cpp` (standard library only) until T004 passes. On the Mac, compile the pair with `Tests/TestMain.cpp` using `c++ -std=c++20 -Wall -Wextra -Werror` and run it, with the output outside the repository.

**Checkpoint**: ✋ Rules tested on both sides, with no visible change in the apps.

**Notes** (2026-12-24): Tests were seen failing first (Swift: missing members; C++: missing header). PanelFade is not built with MSVC yet.

## Phase 3: macOS popup [Mac] (US-001, US-003, US-004, US-005) ✅ 🎯 MVP (~10 to 15 min) (implemented, not verified)

**Goal**: the macOS popup opens and closes like the one of `telaviva-oled`. **Independent Test**: open and dismiss popups on the Mac, with Reduce Motion off and on.

- [x] T006 [US3] [US5] In `native/macos/Tests/PopoverControllerTests.swift`, change the expected effects to `hide(returnFocus:animated:)` and see them fail: `animated` is true for the second click, `clickSame` and Esc, and false for a click on another item, pause, terminate and layout removal. Extend `FakePresenter` and its log lines.
- [x] T007 [US3] [US5] In `native/macos/Vitalis/PopoverController.swift`, add `animated` to `PopoverEffect.hide`, to `closeEffects` and to `PopoverPresenting.hide`, until T006 passes.
- [x] T008 [P] [US5] Add `indicator(atScreenPoint:)` to `native/macos/Vitalis/StatusItems.swift`: the id of the item whose button frame, in screen coordinates, contains the point, or nil. First add a test in `native/macos/Tests/StatusItemsTests.swift`: nil with no items and for a point far outside the menu bar.
- [x] T009 [US1] [US5] In `PopoverController.swift`, replace the single `popover` with one `NSPopover` per `show`, kept in `Shown`, and a `closing` list. Remove `pendingOwnCloses`. `hide` closes the row chart, moves the popover to `closing`, sets `animates` and then calls `close()` (Decision 2).
- [x] T010 [US1] [US4] In `show`, set `animates` to `!PanelMotion.reduceMotionRequested` before `popover.show`. Set `contentSize` through one helper that turns `animates` off for the assignment and restores it (Decision 1; FR-010).
- [x] T011 [US3] [US4] [US5] Delegate methods (Decisions 3 and 4): `popoverShouldClose` keeps the chart rule first, then sets `animates` from `PopoverMotion` and the item under the pointer. A new `popoverWillClose` handles a system close of the popover in `shown`: chart closed, popover moved to `closing`, `.clickOutside` sent. `popoverDidClose` removes the popover from `closing`, releases its content on the next turn, and calls `MemoryRelief.trim()` only when none is shown or closing. If it arrives for a popover still in `shown`, it does the work of `popoverWillClose` first (Risk R3).
- [x] T012 [P] [US4] Update the comments that are no longer exact: `native/macos/Vitalis/PopoverPanels/PanelComponents.swift:5-7` and `:95-96` (the content never animates; the popover does and uses this reading), and the header comment of `PopoverController.swift`.
- [x] T013 Run `scripts/build-macos.sh --test` and the release build. Review the diff against Decisions 1 to 4 and 7.
- [x] T014 Create `specs/archived/popup-open-transition/validation/macos.md` with one row per check, all "Not run", and hand it to the owner: side by side with `telaviva-oled` on open and close (SC-001); no delay felt (SC-002); Reduce Motion turned on and off while the app runs (SC-004); 20 fast clicks on one item and 20 alternating between two (SC-005); Esc, second click, click outside; a click on another item with the popup open; a click and a range button in the row chart keep the popup open; a height change while open is immediate; no blank popup while closing; quit and sleep with the popup open; the second display if there is one.

**Checkpoint**: ✋ macOS complete. It can be merged without the Windows phases.

**Owner's time**: ~15 min for T014.

**Notes** (2026-12-24): Done as planned, with three additions. (1) PopoverLifecycleTests opens real popovers. It needed two read-only accessors and an injectable reduceMotion closure in PopoverController, and it was written after the code. (2) release() closes the row chart again, in case the pointer opened it while the popover was closing. (3) Finding: with the screen locked, the system does not finish an animated close, so popoverDidClose does not come. A close without the transition still finishes. Pause, sleep and quit close without it.

## Phase 4: Windows gate [Win] (US-002) ✅ (~5 min, plus the build)

⚠️ CRITICAL: Risk R1. Blocks Phase 5. The change of T015 is not committed.

- [x] T015 [US2] In a scratch copy of `PanelWindow.cpp`, add `WS_EX_LAYERED` to the panel and hold it at opacity 128, then run a loop from 0 to 255. Look at a real panel (`--debug-open-panel cpu`) on the PC.
- [x] T016 [US2] Record in `specs/archived/popup-open-transition/validation/windows.md`, with the Windows build and the GPU: is the Direct2D picture blended and complete; are the corners round; does the shadow follow the opacity; does the native scroll bar and the inner bar of the disk list blend too; does a panel at opacity 255 look the same as today; does a click pass through with `WS_EX_TRANSPARENT`. If only the shadow fails, repeat without `CS_DROPSHADOW`. If the picture fails, **stop** and take the choice of R1 to the owner.

**Checkpoint**: ✋ Pass recorded, or the owner has chosen another way and architecture.md is amended.

**Owner's time**: ~10 min to look at the panel.

**Notes** (2026-12-26): Gate R1 passed, record in `validation/windows.md`. The temporary build also used another single-instance name, to run beside the installed app, and an external script instead of a loop in the code.

## Phase 5: Windows popup [Win] (US-002, US-003, US-004, US-005) ⏰ (~10 to 15 min, plus the build) (implemented, not verified)

**Goal**: the Windows popup fades in and out from every entry point. **Independent Test**: open and dismiss panels from the tray, the widget and the keyboard, with animation effects on and off.

- [x] T017 [P] [US4] Create `native/windows/Platform/SystemMotion.h` and `SystemMotion.cpp` with `ClientAreaAnimationEnabled()` (`SPI_GETCLIENTAREAANIMATION`, false when the read fails).
- [x] T018 [US2] In `native/windows/Vitalis/Panels/PanelWindow.h` and `.cpp`: `WS_EX_LAYERED`, the `animate` constructor parameter, `ArmFadeIn` and `StartFadeIn` (calls `UpdateWindow`, starts `PanelFade` and a 16 ms timer), and the `WM_TIMER` step that sets the opacity, stops the timer at the end and raises `OnPanelFadeFinished`. A timer that does not start sets opacity 255. The opacity is set before `ShowWindow` (Decision 5).
- [x] T019 [US3] [US5] In the same files: `FadeOut` and the `closing_` rules of Decision 6, at the top of `Dispatch`. `WM_PAINT`, `WM_TIMER`, `WM_DESTROY` and `WM_NCDESTROY` are still handled. A timer that does not start destroys the window. Update the header comment about the lifetime.
- [x] T020 [US2] [US3] [US4] [US5] In `native/windows/Vitalis/Host/App.h` and `App.cpp`: `ClosePanel(bool animate = false)`; `ApplyPanelCommands` closes with `ClientAreaAnimationEnabled()`; `OpenPanel` destroys a window that is still fading before anything else and calls `StartFadeIn` after `RefreshPanel`; `SwitchPanel` arms the fade before `SetContent` and starts it after `RefreshPanel`; `Shutdown` stays immediate.
- [x] T021 [US2] In `App.cpp`, log the end of a transition at Info: `panel: fade in 150 ms, 9 steps` or `panel: fade out ...`. Do not change the line `panel: opened <module> in N ms`, which the header of `run-panel-check.ps1` names as the source of the opening time.
- [ ] T022 Run `scripts/build-windows.ps1` (builds, then runs `tests.exe`), `render-panels.ps1` and `run-panel-check.ps1`. Compare failures with the known list of the machine. Review the diff against Decisions 4 to 7.
- [x] T030 [US2] [US3] Update the design README, the user guide, `CHANGELOG.md`, `ARCHITECTURE.md` and ADR 0023 for the Windows transition: a fade of 150 ms in and 100 ms out.
- [x] T023 Add the hands-on rows to `validation/windows.md`, all "Not run", and hand them to the owner: tray, widget and keyboard; taskbar at the bottom and on one other edge; Esc, second click, click outside, and that click reaching the window under the panel; another indicator from the tray and from the widget; 20 fast clicks and 20 alternating (SC-005); animation effects turned off and on while the app runs (SC-004); light, dark and high contrast; another scale or monitor; a tall panel with its scroll bar; the row chart during both fades; quit with a panel open; the opening time and the fade lines of the log (SC-002, SC-003).
- [ ] T024 Measure idle cost with no panel open, before and after the change on the same PC, with `tools/windows/measure-idle.ps1` (SC-006), and record the values in `validation/windows.md`.

**Checkpoint**: ✋ Windows complete.

**Owner's time**: ~30 min for T023, with the measuring time of T024 apart.

**Notes** (2026-12-26): T017 to T021, T030 and T023 done as designed. T022 is partial: the build, `tests.exe` and `render-panels.ps1` passed; `run-panel-check.ps1` needs the installed app closed. T024 was started and stopped at the owner's request. The first visible frame may miss SC-002 (see the record).

## Phase 6: Settings window size (US-006) ✅ (~10 min on the PC, plus the build) (implemented, not verified by hand)

**Goal**: the Settings window has the size of `telaviva-oled` on both platforms: opens at 1100 x 800, minimum 760 x 560, no maximum (FR-015, Decision 8). **Independent Test**: open the Settings window and try to shrink it, on each platform. This phase does not depend on Phases 4 and 5 or on gate R1.

- [x] T031 [US6] macOS, tests first: `SettingsComponents.swift` and `SettingsWindowController.swift` (new sizes, `openingSize(visible:)`, no maximum) and their tests.
- [x] T032 [US6] Windows sizing rules, tests first: `Platform/WindowSizing.h`, `Platform/RenderPageOptions.h`, `window_sizing_tests.cpp`, `render_page_options_tests.cpp`, the first size of `tools/windows/validate/render-settings-pages.ps1` and the stale minimum in a comment of `RenderPageMode.cpp`. Compiled and run on the Mac with `c++` only.
- [x] T033 [US6] Update `docs/user-guide.md` and `CHANGELOG.md`.
- [x] T034 [US6] [Win] Run `scripts/build-windows.ps1` (MSVC warning level 4, then `tests.exe`) and compare failures with the known list of the machine. Run `tools/windows/validate/render-settings-pages.ps1` and look at the pictures of every page at 1100 x 800 and 640 x 640.
- [x] T035 [US6] [Win] Add to `validation/windows.md` the hands-on rows, all "Not run", and hand them to the owner: the window opens at 1100 x 800 at 100% and at a larger scale; smaller on a work area that cannot hold it; it cannot be resized below 760 x 560; every page at the minimum (icons only in the navigation) and maximized; on a second monitor if there is one.

**Checkpoint**: ✋ Windows build and render checked; hands-on rows handed to the owner.

**Notes** (2026-12-26): T031 to T033 done on the Mac. The record is in `validation/macos.md`. T034 and T035 were done on the Windows PC on the same day; the record is in `validation/windows.md`.

## Final Phase: Polish ⏰ (~5 min, plus the gates)

- [x] T025 [P] Extend the Motion rule in `design/vitalis-design-system/README.md`: the panel as a whole appears and leaves with a short transition, the system one on macOS; its content does not animate; with "reduce motion" there is none; on Windows it still appears and leaves at once until Phase 5.
- [x] T026 [P] Add one short paragraph to `docs/user-guide.md` about the transition and the system setting that turns it off, for each system.
- [x] T027 [P] Update the shell sections of `ARCHITECTURE.md` and add an entry under `## Unreleased` in `CHANGELOG.md`.
- [x] T028 Measure idle CPU of the macOS app with no popup open, before and after, with `tools/tests/measure-menubar-cpu.sh` (SC-006), and record it in `validation/macos.md`.
- [x] T029 Run every quality gate. Update the status of this plan and the claims of spec.md from the validation records only.

**Notes** (2026-12-24): The documents describe macOS only, as planned for a macOS-first delivery; the Windows text follows with Phase 5. ARCHITECTURE.md also lists ADR 0023. A code review on the same day found two gaps in the macOS part, now fixed: a closing popover took input, and a popover whose close never ends stayed held.

## Dependencies & Execution Order

```
Phase 1 (ADR)
  -> Phase 2 (pure rules)
       T002 -> T003 -> Phase 3 [Mac]
       T004 -> T005 -------------------> Phase 5 [Win]
     Phase 4 [Win] (gate R1) ----------> Phase 5 [Win]
Phase 3 and Phase 5 -> Final Phase
```

- Phase 3 and Phases 4 and 5 do not depend on each other.
- Phase 6 depends on no other phase. T034 -> T035.
- Phase 3: T006 -> T007 -> T009 -> T010 -> T011 -> T013 -> T014, because they share `PopoverController.swift`. T008 can run beside T006 and T007 but must be ready for T011. The part of T012 in `PanelComponents.swift` is independent; its header comment of `PopoverController.swift` goes after T011.
- Phase 5: T018 -> T019 -> T020 -> T021 -> T022. T017 can run beside T018 but must be ready for T020.
- Final Phase: T025 to T027 touch different files. If macOS ships first, they describe macOS only and the Windows part follows with Phase 5.

## Implementation Strategy

- **MVP**: Phases 1, 2 and 3, all on the Mac: the transition the owner already sees in `telaviva-oled`.
- **Then the gate**: Phase 4 is small and decides whether Phase 5 goes as designed. It is worth running early, on the next use of the PC.
- **Commits**: one for the ADR and the pure rules, one per shell and one for the documents, for example `feat(macos): Animate the popup when it opens and closes`.

## Progress Tracking

⏳ Not Started · ⏰ In Progress · ✅ Completed. Update as the work goes, with notes per phase. A phase whose code is done but whose hands-on rows are "Not run" is implemented, not verified (AGENTS.md, Claims).
