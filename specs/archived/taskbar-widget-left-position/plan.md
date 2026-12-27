# Tasks: Taskbar mode as the Windows default, left position and missing Settings icons

**Branch**: `taskbar-widget-left-position` **Specs**: [spec.md](spec.md) **Architecture**: [architecture.md](architecture.md) **Contracts**: [contracts.md](contracts.md) **Status**: Implemented; Phase 6 pending ⏳

Times are agent working time for writing and review. Builds and test runs come on top and are not estimated, because they were not timed. Phase 6 is the owner's time.

Rules for every task: write the test first and see it fail; comments and documents in en-US; every string in pt-BR and en-US; no hand edit of generated files; nothing outside the listed files.

## Phase 1: Setup ✅ (~2 min)

- [x] T001 Run the baseline before any change and note the results in "Notes" below: `cargo fmt --all -- --check`, `cargo clippy --workspace --all-targets --locked -- -D warnings`, `cargo test --workspace --all-targets --locked`, and `scripts/build-windows.ps1 -NoZip` with its `tests.exe` run. List the tests that already fail, so that a later failure can be told apart.

**Checkpoint**: ✋ Baseline known

## Phase 2: Foundational, core settings ✅ (~4 min)

⚠️ CRITICAL: blocks everything below

- [x] T002 In `crates/vitalis-core/tests/settings_migration.rs`, write the `display_mode` tests of the contract: default is `taskbar`; no file loads as `taskbar`; a file without the member loads as `tray`; an unknown value loads as `tray`; a corrupt file and an unreadable file load as `tray`. Replace `display_mode_defaults_to_the_tray`. See them fail.
- [x] T003 In `crates/vitalis-core/tests/settings_restore.rs`, change the reset test: `{"display_mode": null}` gives `taskbar`, starting from `tray`. Add the case of a file without the member: load gives `tray`, then the reset gives `taskbar`. See them fail.
- [x] T004 In the same two files, write the `taskbar_position` tests: default `right`; absent and unknown in a file give `right`; `left` survives a store and a load; a patch with another value is `invalid_value` with the field name; `null` gives `right`. See them fail.
- [x] T005 In `crates/vitalis-core/src/settings.rs`, implement architecture Decision 1: the new default, the field-level serde default for an absent member, the explicit default in `apply_patch` on a reset, and `tray` in the corrupt and unreadable branches of `load`. Update the comments that say that the tray is the default.
- [x] T006 In `crates/vitalis-core/src/settings.rs`, add `TaskbarPosition` and `taskbar_position` with a lenient load and a strict patch, next to the `display_mode` code and in the same form.
- [x] T007 Run the core gates (fmt, clippy, tests). Fix tests elsewhere in the crate that relied on the old default only by naming the mode they need. Confirm that `include/vitalis_core.h` did not change.

**Checkpoint**: ✋ Core ready; macOS behavior unchanged (`macos_shows_the_macos_style_in_both_display_modes` passes)

## Phase 3: Default mode (US-001, US-002) (P1) ✅ 🎯 MVP (~5 min)

**Goal**: a new installation on Windows 11 starts on the taskbar, saved settings keep their mode, and no text calls the mode experimental.
**Independent Test**: with a private data folder, start with no file, with `tray`, with `taskbar` and with a file without the member; each one shows the expected mode.

### Tasks

- [x] T008 [P] [US1] In `native/windows/Strings/pt-BR/Settings.General.resw` and `native/windows/Strings/en-US/Settings.General.resw`, change `display.help`, `display.taskbar` and `start_at_login.help` to the texts of architecture Decision 8.
- [x] T009 [P] [US1] In `native/windows/Vitalis/Host/TaskbarHost.h` and `TaskbarHost.cpp`, add `StartFailed()`: true when the host is not started and its start retries are used up.
- [x] T010 [US1] In `native/windows/Vitalis/Host/App.h` and `App.cpp`, move the "back to tray icons" part of `ApplyDisplayMode` to a helper, and call it from `OnTick` when `StartFailed()` is true, with one log line. Keep the stored mode.
- [x] T011 [US1] In `native/windows/Vitalis/Host/App.cpp`, show the first-run hint only when no taskbar host is running, and do not call `TakeFirstRunHint` otherwise.
- [x] T012 [P] [US1] In `native/windows/VitalisSettings/AboutPage.xaml.h` and `AboutPage.xaml.cpp`, keep the hint bar in a member and set `IsOpen` on each `Loaded` from a newly opened settings core: closed when the stored mode is `taskbar` and Windows supports it.
- [x] T013 [P] [US1] Remove "experimental" and "tray, the default" from the comments of `native/windows/Platform/GeneralPageModel.h`, `native/windows/VitalisSettings/GeneralPage.xaml.cpp` and `native/windows/Vitalis/Host/CoreBridge.h`. State the absent-member rule instead.
- [x] T014 [US1] Build, run `tests.exe` and the string parity test in `tools/tests/`.

**Checkpoint**: ✋ The default mode works on its own and could ship without the left position

## Phase 4: Left position and Widgets button (US-003, US-004) (P1) ✅ (~10 min)

**Goal**: the widget sits at the left on a centered taskbar, beside the Widgets button when it is there, and covers no button on either side.
**Independent Test**: set `taskbar_position` to `left` in a private `settings.json` and start in taskbar mode; the widget is at the left. Change the alignment in Windows; it goes to the right and comes back.

### Pure rules, tests first

- [x] T015 [P] [US4] In `native/windows/Tests/taskbar_probe_model_tests.cpp`, write tests for `widgetsRect` (present, absent, zero size) and for the app area without task buttons, which is now Start alone. Update the existing cases that expect the union with Widgets. Add settle cases: a run goes on while only `widgetsRect` or `centered` differs. Use the measured layouts of 2026-12-10 and 2026-12-27.
- [x] T016 [US4] In `native/windows/Platform/TaskbarProbeModel.h` and `TaskbarProbeModel.cpp`, implement T015. `centered` is a field that the probe thread fills; `Interpret` leaves it true.
- [x] T017 [P] [US3] In `native/windows/Tests/taskbar_geometry_tests.cpp`, write span tests for every row of "Free span" in the contracts: left with and without Widgets, left with no room, right with Widgets near the tray, right with Widgets before Start (no effect), and both sides on a vertical taskbar and at 150%.
- [x] T018 [US3] In `native/windows/Platform/TaskbarGeometry.h` and `TaskbarGeometry.cpp`, add the side, the Start rectangle and the Widgets rectangle to `ComputeFreeSpan`. The results of the right side without Widgets do not change.
- [x] T019 [P] [US3] In `native/windows/Tests/widget_layout_tests.cpp`, write placer tests for stacking from the span begin: first item at the begin, 14 DIP gaps, same drop order, 1 s restore, hit test, vertical.
- [x] T020 [US3] In `native/windows/Platform/WidgetLayout.h` and `WidgetLayout.cpp`, add the stacking end to `PlacementInput`. The default is the current one.
- [x] T021 [P] [US3] In `native/windows/Tests/taskbar_rules_tests.cpp` and `taskbar_support_tests.cpp`, write tests for the position text (`left` only when exact, otherwise right), for the three rows of "Side in effect", and for the alignment value (0, 1, another value, missing).
- [x] T022 [US3] Implement T021 in `native/windows/Platform/TaskbarRules.h` and `TaskbarRules.cpp` (text and side) and in `TaskbarSupport.h` and `TaskbarSupport.cpp` (registry read plus its pure rule).

### Host

- [x] T023 [US4] In `native/windows/Vitalis/Host/TaskbarProbe.h` and `TaskbarProbe.cpp`, add `widgetsRect` and `centered` to `ProbeSnapshot`, and read the alignment with each reading, before the settle decision.
- [x] T024 [US4] In `native/windows/Vitalis/Host/TaskbarProbe.cpp`, add the registry notification of architecture Decision 4 to the wait of `RunProbe`: register, register again before comparing, and signal only when `TaskbarAl` or `TaskbarDa` changed. If the key cannot be watched, log it once and go on without it. Release the key and the event when the thread ends.
- [x] T025 [P] [US3] In `native/windows/Vitalis/Host/CoreBridge.h` and `CoreBridge.cpp`, read `taskbar_position` into `SettingsSummary`.
- [x] T026 [US3] In `native/windows/Vitalis/Host/TaskbarHost.h` and `TaskbarHost.cpp`, add `SetPosition`, compute the side in effect in `ComputePlacement`, pass the side and the new rectangles, reset the placer when the side changes, and include the new fields in `SameRects`. Keep the last placement while the taskbar is hidden.
- [x] T027 [US3] In `native/windows/Vitalis/Host/App.cpp`, give the position to the host before `Start` and on `OnSettingsChanged` when it changed.
- [x] T028 [US3] Build at warning level 4, run `tests.exe`, and compare the widget golden images. None may change.

**Checkpoint**: ✋ Both sides work from `settings.json`, without the Settings card

## Phase 5: Position card and icons (US-005, US-003) (P2) ✅ (~8 min)

**Goal**: the user chooses the side in Settings, and every card of the General page has an icon.
**Independent Test**: render the General page in both themes and languages; every card has an icon, and the position card follows the enabling table of the contracts.

### Tasks

- [x] T029 [P] [US5] In `design/vitalis-design-system/components/WindowsSettings/preview.html`, add the symbols `i-display`, `i-position` and `i-list` with the shapes of architecture Decision 9, and the cards Display, Position on the taskbar and Listed processes. Update the card list of `components/WindowsSettings/README.md`.
- [x] T030 [P] [US5] Add the three names to the lists in `native/windows/Tests/ui_icon_tests.cpp` and in the tests of `tools/gen-assets/src/ui_icons.rs`. See them fail.
- [x] T031 [US5] Add `ui.display`, `ui.position` and `ui.list` to `tools/gen-assets/data/ui-icons.json` and to the name list in `tools/gen-assets/src/ui_icons.rs`, extend the provenance text, and run `gen-assets`. Check that only `UiIcons.xaml` and `UiIconData.h` changed, and that `gen-assets --check` passes.
- [x] T032 [P] [US5] In `native/windows/Tests/general_page_model_tests.cpp`, write tests for the position patch, the box index, the three rows of "Position card in Settings", and the reset patch with `taskbar_position`.
- [x] T033 [US5] Implement T032 in `native/windows/Platform/GeneralPageModel.h` and `GeneralPageModel.cpp`.
- [x] T034 [P] [US5] Add the `position.*` strings and the new `reset.help` to both `Settings.General.resw` files.
- [x] T035 [US5] In `native/windows/VitalisSettings/GeneralPage.xaml.h` and `GeneralPage.xaml.cpp`, add the position card and its note after Display, give the three cards their icons, load and save the value, and update the enabled state when the display mode changes, on load and on reset.
- [x] T036 [US5] Add a window-activated call to `native/windows/VitalisSettings/IRefreshablePage.h` that does nothing by default, call it from `SettingsWindow.xaml.cpp` for the page shown, and use it in `GeneralPage` to read the alignment again.
- [x] T037 [US5] Build, run `tests.exe` and string parity, and run `tools/windows/validate/render-settings-pages.ps1`. Look at the General page in both themes and both sizes; correct the icon shapes in T029 and T031 if one is not readable at 16 px.

**Checkpoint**: ✋ Feature complete in code

## Phase 6: Hands-on checks on Windows 11 ⏳ (owner, about 30 min)

Record each row as Pass or Fail, with machine, build and date, in `specs/archived/taskbar-widget-left-position/validation/hands-on.md`. Use a private data folder where the row needs one, and keep a copy of the owner's `settings.json`.

- [ ] T038 Start with no data twice: indicators on the taskbar both times, no tray hint (SC-001). Start with `tray`, `taskbar` and no member (SC-002).
- [ ] T039 Left position, centered taskbar, Widgets off: position, click opens the panel, right click opens the menu, both inside the screen (FR-020).
- [ ] T040 The owner turns the Widgets button on in Windows Settings. Left position: the widget moves beside it and covers nothing; then off again (SC-003, SC-004).
- [ ] T041 Left-aligned taskbar with Widgets on: record where the button is. The widget is at the right and does not cover it. The Settings card is disabled with its note. Center again: the widget returns to the left.
- [ ] T042 Open apps until the room at the left ends, then close them (SC-005).
- [ ] T043 Auto-hide, a full-screen app and an Explorer restart, with the widget at the left (FR-021).
- [ ] T044 Fix what failed in T038 to T043 and run the failed rows again.

**Checkpoint**: ✋ Results recorded

## Final Phase: Polish ✅ (~6 min)

- [x] T045 [P] Add an amendment to `adr/0021-windows-taskbar-widget.md`: default mode, end of the experimental label, two positions, tray icons after a failed start.
- [x] T046 [P] Add an amendment to `adr/0022-taskbar-probe-thread.md`: Widgets rectangle, app area rule, registry notification, with the measurement of 2026-12-27.
- [x] T047 [P] Update `docs/user-guide.md`: taskbar mode as the default, position, icons, reset list, and no "experimental".
- [x] T048 [P] Update `README.md`, `ARCHITECTURE.md`, `AGENTS.md` and `api.md`: default, new member, no "experimental" for the current version.
- [x] T049 [P] Update `design/vitalis-design-system/README.md` and `components/TaskbarWidget/README.md`: default mode and the rules of the left side.
- [x] T050 [P] Add the three icons to `licenses/README.md` as the owner's art under MIT.
- [x] T051 Fill `## Unreleased` in `CHANGELOG.md`. Say that a user who never saved a setting moves to taskbar mode on update.
- [x] T052 Search for "experimental" and for "off by default" near the mode. Only released changelog entries, release notes, original ADR text and archived specs may remain (SC-007).
- [x] T053 Run all quality gates again and compare with T001. Review the whole diff against the functional requirements. Write only results that a record holds.

## Dependencies & Execution Order

```text
Phase 1 -> Phase 2 -> Phase 3 (MVP) ----------------+
                  \-> Phase 4 -> Phase 5 (card) ----+-> Phase 6 -> Polish
                             \-> icons (T029-T031) can start after Phase 1
```

- Phase 3 and Phase 4 both change `App.cpp` and `TaskbarHost.*`, so T009 to T011 come before T026 and T027.
- Phase 5 needs the core member (Phase 2) and the alignment read (T022). Its icons need nothing.
- T008 and T034 change the same string files and run in order.
- Parallel: T015, T017, T019 and T021 are four test files. T045 to T050 are separate documents.

## Implementation Strategy

- **MVP**: Phases 1 to 3. It gives the new default and can ship alone.
- **Then**: Phase 4 brings the riskier part and is tested from the settings file before there is any interface.
- **Last**: Phase 5, the checks with the owner, and the documents.
- Haiku agents make the edits from mechanical briefings. The coordinator runs every build, test and check, reviews each diff, and announces each launch.

## Progress Tracking

⏳ Not Started · ⏰ In Progress · ✅ Completed

### Notes

- Phase 1: baseline clean before any change: fmt, clippy, `cargo test`, the Windows build, `tests.exe` (1803 run, 0 failed) and the strings parity test (368 keys).
- Phase 3: done. Build, `tests.exe` (1803 run, 0 failed) and the strings parity test passed.
- Phase 2: done. Two older tests (`frame.rs`, `core_tick.rs`) relied on the tray default and now name the mode. `include/vitalis_core.h` did not change.
- Phase 4: done. Tests failed first, then build at level 4 and `tests.exe` passed; the widget golden images did not change.
- Phase 5: done. The General page rendered in pt-BR at both sizes and themes (4 of 4). The Indicators strings and the two elevated-mode messages that named the tray were made neutral, because the taskbar is now the default.
- Polish: done. Final gates: fmt, clippy, `cargo test` (1623 passed, 0 failed), the generators in check mode, the Windows build, `tests.exe` (1829 run, 0 failed) and the strings parity test.
- Phase 6 is not run: it is the owner's hands-on check.
