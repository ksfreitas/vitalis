# Tasks: Taskbar widget

**Branch**: `taskbar-widget` **Specs**: [spec.md](spec.md) **Architecture**: [architecture.md](architecture.md), [contracts.md](contracts.md) **Status**: In Progress ⏰

Story groups: A = US-001 and US-009 (mode and fallback); B = US-004 and US-005 (drawing and colors); C = US-002 and US-008 (placement, window and input); D = US-006 (something under the widget); E = US-003 (auto-hide); F = US-007 (fullscreen).

Rules for every phase: write each test before the code it checks and see it fail first (AGENTS.md). Code comments and docs are en-US; every user-visible string goes to the `.resw` files in pt-BR and en-US. `Platform` builds at warning level 4 with warnings as errors. `Tokens.h` is generated, never edited by hand. Hardware claims are written only after a validation record has them. No commit unless the owner asks.

## Phase 1: Setup and hardware spike ⏰ (~6h)

⚠️ GATE: the spike results decide Decisions 5, 6, 7 and 10 of the architecture. No product code before the checkpoint.

- [x] T001 Create `specs/taskbar-widget/validation/README.md` listing the records of this feature (spike, rendering parity, hands-on, resources) and the format: machine name, Windows build, date, Pass or Fail per item, notes.
- [x] T002 Create `tools/windows/validate/taskbar-spike.ps1` with a `-Section` parameter and a `-Out` JSON path; section `basics` prints the OS build (`RtlGetVersion` through `Add-Type` C#), `ABM_GETTASKBARPOS` rectangle and edge, `ABM_GETSTATE`, `TaskbarAl`, `SystemUsesLightTheme`, `ColorPrevalence`, `EnableTransparency` and the accent color.
- [x] T003 In `tools/windows/validate/taskbar-spike.ps1`, add section `autohide`: for `-Seconds` N, an out-of-context `SetWinEventHook` for `EVENT_OBJECT_LOCATIONCHANGE` and `EVENT_OBJECT_REORDER` scoped to the Explorer process, logging time, class name and rectangle; plus a callback-only appbar (`ABM_NEW`, never `ABM_SETPOS`) that logs every `ABN_*` notification and checks that the work area does not change.
- [x] T004 In `tools/windows/validate/taskbar-spike.ps1`, add section `uia`, reusing the approach of `tools/windows/validate/walk-uia.ps1`: dump the `Shell_TrayWnd` subtree (name, class name, automation id, control type, bounding rectangle) to depth 6, then time 20 cached requests (`BoundingRectangle`, `ClassName`, `AutomationId`, `Name`) of the task list container and the tray container and report the median and the maximum.
- [x] T005 In `tools/windows/validate/taskbar-spike.ps1`, add section `fullscreen`: for N seconds, on each `EVENT_SYSTEM_FOREGROUND`, log the foreground class, rectangle, monitor rectangle, `SHQueryUserNotificationState` and any `ABN_FULLSCREENAPP`.
- [x] T006 In `tools/windows/validate/taskbar-spike.ps1`, add section `zorder`: create a topmost, layered, no-activate tool window over the taskbar for N seconds, re-assert topmost on `EVENT_SYSTEM_FOREGROUND`, and log on each foreground change whether it is above `Shell_TrayWnd` in the z-order; with `-Owned`, create it owned by `Shell_TrayWnd` instead and log the same, for information only.
- [ ] T007 Run sections `basics`, `autohide`, `uia` and `zorder` on the owner's PC for the taskbar at the bottom, top, left and right, each with auto-hide off and on, in the light and dark themes, with left and center alignment; save the JSON files under `specs/taskbar-widget/validation/spike/` and write `specs/taskbar-widget/validation/spike-record.md` with Pass or Fail per item. Record an edge that the build cannot set as not verified. Partly run on 2026-12-10 (bottom edge, auto-hide on and off); the rest is Not verified, see spike-record.md.
- [ ] T008 Run section `fullscreen` on the owner's PC with an exclusive fullscreen game, a borderless fullscreen game, a browser in F11, a fullscreen video player and a PowerPoint presentation; add the results to `specs/taskbar-widget/validation/spike-record.md`. Not run on 2026-12-10; the fullscreen cases are Not verified, see spike-record.md.
- [x] T009 Add a `## Spike results` section to `specs/taskbar-widget/architecture.md` that settles Decisions 5 and 7 from the record; Decisions 6 and 10 get defaults, see `## Spike results`.

**Checkpoint**: ✋ Spike recorded; architecture settled by the results.

### Notes
- The spike is a throwaway diagnostic; it ships nowhere.
- The script is per-monitor DPI aware, so its coordinates are the physical ones.
- The checkpoint is passed on the defaults of `## Spike results`, by the owner's instruction to decide without waiting. Decisions 6 and 10 of the architecture are defaults, not settled by the record, and the Not verified rows of the spike record stay open (T007, T008).
- T007 and T008 stay open for the hands-on runs.
- T004 now times a cached FindAll of the TaskbarFrame children and GetUpdatedCache of the tray start and Start elements, because build 26300 has no task list container element; see `## Spike results` in architecture.md.

## Phase 2: Foundational ⏳ (~9h)

⚠️ CRITICAL: blocks everything below

- [x] T010 [P] Write `adr/0019-windows-taskbar-widget.md`: the experimental taskbar mode, one layered topmost no-activate window, appbar callback and WinEvent hooks, fullscreen rule, colors from theme and accent, fallback to the single application icon, the accepted z-order limit, and the exclusions (`SetWindowBand`, hooks in Explorer, `uiAccess`, `SetParent`), with the spike results.
- [x] T011 [P] Write `adr/0020-taskbar-probe-thread.md`: the UI Automation thread, alive only in taskbar mode, MTA, 500 ms timeouts, cached requests, events with 100 ms debounce, never on the UI thread, status codes and fallback.
- [x] T012 [P] Add an `## Amendment` dated 2026-12-10 to `adr/0001-two-process-windows-shell.md` (the resident process owns the widget window and the probe thread in taskbar mode; record that `Host/CoreBridge.cpp` already initializes MTA on the UI thread for `Windows.Data.Json`) and to `adr/0011-vitalis-system-monitor.md` (the probe thread joins the list of allowed extra threads, alive only while taskbar mode is on).
- [x] T013 [P] Write `design/vitalis-design-system/components/TaskbarWidget/README.md` (sizes, item spacing, horizontal and vertical layouts, compact form, drop order, colors by theme and accent, hide and fade behavior, single application icon) from `contracts.md`, and add to `design/vitalis-design-system/README.md` that Vitalis now draws a third surface, the taskbar widget, on Windows only.
- [x] T014 Add the widget sizes (item height 18, chart 32x16, ring 16, part gap 5, item gap 14, tray margin 8, vertical inset 4) to `design/vitalis-design-system/tokens.json`, run `cargo run -p gen-tokens` to regenerate `native/windows/Platform/Tokens.h` and the other generated outputs, then run the generator's `--check`.
- [x] T015 Tests first in `crates/vitalis-core/tests/settings_migration.rs`: the default is `tray`; a patch with `taskbar` is stored; a patch with `bogus` fails with `invalid_value` on `display_mode`; a file with `"display_mode": "bogus"` loads as `tray` and keeps the other members; and in `crates/vitalis-core/tests/settings_restore.rs` the General reset with `null` restores `tray`. Run `cargo test -p vitalis-core --locked` and see them fail.
- [x] T016 Implement `DisplayMode` (`tray` default, `taskbar`, `snake_case`) and the `display_mode` member in `crates/vitalis-core/src/settings.rs`, with a tolerant read that falls back to `tray`; run the tests of T015 until they pass.
- [x] T017 Tests first in `crates/vitalis-core/src/frame.rs` (test module): on Windows with `display_mode` `taskbar`, each slot `style` is its `style_macos`; with `tray`, it is `style_windows`; on macOS it is `style_macos` in both modes; changing `display_mode` changes the layout revision. See them fail.
- [x] T018 Implement the style selection in `Layout::build` of `crates/vitalis-core/src/frame.rs`; run the tests of T017 until they pass, then `cargo test --workspace --all-targets --locked`, including the header contract test.
- [x] T019 [P] Tests first in `native/windows/Tests/taskbar_support_tests.cpp`: build 21999 is not supported, 22000 and later are.
- [x] T020 Implement `native/windows/Platform/TaskbarSupport.h/.cpp`: a pure `IsTaskbarModeSupported(build)` and a `CurrentBuild()` wrapper over `RtlGetVersion`.
- [x] T021 [P] Add `displayMode` to `SettingsSummary` in `native/windows/Vitalis/Host/CoreBridge.h` and parse it in `ParseSettingsSummary` of `native/windows/Vitalis/Host/CoreBridge.cpp` (`taskbar` gives taskbar, anything else gives tray).
- [x] T022 Tests first in `native/windows/Tests/tray_model_tests.cpp`: the application-icon mode adds one icon with the application GUID and removes the indicator icons; `ReAddAll` in that mode adds only the application icon; back in indicator mode the layout icons return; the mode `None` shows nothing.
- [x] T023 Implement the modes (`Indicators`, `AppIconOnly`, `None`) in `native/windows/Platform/TrayModel.h/.cpp`, with a new fixed GUID for the application icon; run T022 until it passes.
- [x] T024 Add `SetMode` to `native/windows/Vitalis/Host/TrayHost.h/.cpp`: the application icon uses `IDI_APP` and the tooltip string from `Resources.resw`; its left and right clicks open the existing context menu at the cursor.
- [x] T025 Create `native/windows/Vitalis/Host/TaskbarHost.h/.cpp` with `Start`, `Stop`, an empty `ApplyFrame` and `ITaskbarHostDelegate` (`OnWidgetSelect(slot, rect)`, `OnWidgetContextMenu(point)`); in `native/windows/Vitalis/Host/App.h/.cpp` create it on start and in `OnSettingsChanged` when `displayMode` is taskbar and the build is supported, destroy it otherwise, and set the `TrayHost` mode (`AppIconOnly` while the widget is not shown, `Indicators` in tray mode).

**Checkpoint**: ✋ Foundation ready: settings and layout in the core, tray modes, host lifetime; all tests pass.

## Phase 3: Group A, mode and fallback (US-001, US-009) ⏳ 🎯 MVP (~4h)

**Goal**: the user switches mode in Settings with no restart; Vitalis falls back to the single application icon. **Independent Test**: switch to taskbar in Settings; the indicator tray icons give way to one application icon; switch back; they return.

### Tasks
- [x] T026 [P] [A] Tests first in `native/windows/Tests/general_page_model_tests.cpp`: a display mode patch gives `{"display_mode":"taskbar"}`; `ResetGeneralPatch` contains `"display_mode": null`.
- [x] T027 [A] Implement the display mode patch and the reset member in `native/windows/Platform/GeneralPageModel.h/.cpp`.
- [x] T028 [P] [A] Add the strings of the Display card (title, help, "Tray icons", "Taskbar (experimental)", the disabled reason for Windows 10) to `native/windows/Strings/en-US/Settings.General.resw` and `native/windows/Strings/pt-BR/Settings.General.resw`, and the application icon tooltip to both `Resources.resw`; run the strings parity test.
- [x] T029 [A] Add the Display card with its ComboBox to `native/windows/VitalisSettings/GeneralPage.xaml.cpp/.h`: read the stored value, save the patch, disable it with the reason when `IsTaskbarModeSupported` is false, include it in the reset.
- [x] T030 [P] [A] Tests first in `native/windows/Tests/widget_state_tests.cpp`: every transition of the widget state table in `contracts.md` (starting, shown, empty, unavailable, fullscreen_hidden, taskbar_hidden), including the 3 s probe failure and the 1 s restore.
- [x] T031 [A] Implement `native/windows/Platform/WidgetState.h/.cpp` as a pure state machine with the time passed in; run T030 until it passes.
- [x] T032 [A] Drive `TrayHost::SetMode` from `WidgetState` in `native/windows/Vitalis/Host/TaskbarHost.cpp`: application icon in `unavailable` and `empty`, nothing in `shown`, `fullscreen_hidden` and `taskbar_hidden`.

**Checkpoint**: ✋ Mode switch and fallback work and are testable on their own.

## Phase 4: Group B, drawing and colors (US-004, US-005) ⏳ 🎯 MVP (~14h)

**Goal**: the widget draws the macOS styles in the taskbar colors. **Independent Test**: the golden PNGs of every style and state pass in light and dark at 100% and 150%.

### Tasks
- [x] T033 [P] [B] Tests first in `native/windows/Tests/widget_styles_tests.cpp`: allowed styles and default per module as in `contracts.md`; `bars` and `columns` map to the area chart, `read_write` to the mirrored chart, an unknown name to text.
- [x] T034 [P] [B] Tests first in `crates/vitalis-core/tests/taskbar_styles_consistency.rs`: read `native/windows/Platform/WidgetStyles.h` and compare its per-module lists and defaults with `catalog.rs`; it fails while the header does not exist.
- [x] T035 [B] Create `native/windows/Platform/WidgetStyles.h` with the table, the alias mapping and the string ids; run T033 and T034 until they pass.
- [x] T036 [P] [B] Tests first in `native/windows/Tests/widget_series_tests.cpp`: quantization `round(v*64)` in 0..64 with NaN and infinity to 0; a ring of 30 with leading zeros; the fused network scale `max(up, down, 8192)`; the single network scale `max(series, 8192)`.
- [x] T037 [B] Implement `native/windows/Platform/WidgetSeries.h/.cpp`; run T036 until it passes.
- [x] T038 [P] [B] Tests first in `native/windows/Tests/taskbar_palette_tests.cpp`: light theme gives the dark ink, dark theme the white ink; accent on taskbar with a light accent gives the dark ink and with a dark accent the white ink; label, dim and label-dim alphas 0.65, 0.5 and 0.35; warning and critical from the token set of the chosen ink.
- [x] T039 [B] Implement `native/windows/Platform/TaskbarPalette.h/.cpp` (pure, WCAG contrast choice); run T038 until it passes.
- [x] T040 [P] [B] Tests first in `native/windows/Tests/widget_layout_tests.cpp` (measure part) with a fake text measure: stack column width, the 70% scale-down then clip, glyph item, ring item, area item, fused network item, compact form for vertical taskbars.
- [x] T041 [B] Implement the measure part of `native/windows/Platform/WidgetLayout.h/.cpp` behind an `ITextMeasure` seam; run T040 until it passes.
- [x] T042 [P] [B] Port the six glyph paths (cpu, gpu, memory, disk, network, sensors) from `native/macos/Vitalis/MenuBarRendererDrawing.swift` (lines 758 to 847) to `native/windows/Platform/WidgetGlyphs.h/.cpp`; the y values are kept as in the Swift file, with no `18 - y` conversion.
- [x] T043 [B] Tests first in `native/windows/Tests/widget_renderer_tests.cpp`: one golden PNG per style (text, glyph, ring, area, mirrored disk, fused network, single network area) times state (normal, warning, critical, unavailable) times theme (light, dark) at 100% and one set at 150%, under `native/windows/Tests/golden/widget/`; they fail with no golden.
- [x] T044 [B] Implement the text stack and the glyph item in `native/windows/Platform/WidgetRenderer.h/.cpp` (DirectWrite Segoe UI Variable, tabular figures, the weights and sizes of `contracts.md`).
- [x] T045 [B] Implement the ring and the area chart in `native/windows/Platform/WidgetRenderer.cpp`.
- [x] T046 [B] Implement the mirrored chart, the fused network item and the unavailable drawing in `native/windows/Platform/WidgetRenderer.cpp`.
- [x] T047 [B] Compare the rendered PNGs with `native/macos/Tests/golden/` side by side, write the differences in `specs/taskbar-widget/validation/rendering-parity.md`, fix any that are not font metrics, then accept the goldens with `tests.exe --update-golden widget` and re-run T043.
- [x] T048 [P] [B] Tests first in `native/windows/Tests/disk_mirror_tests.cpp`: one query per 2 s bucket; scale `max(largest finite, 1 MiB/s)`; values limited to 0..1; NaN to 0; an error gives no data.
- [x] T049 [B] Implement `native/windows/Platform/DiskMirrorSource.h/.cpp` over `HistoryResult` (series `disk.<vol>.read` and `.write`, 60 s, 30 bars); run T048 until it passes.
- [x] T050 [P] [B] Tests first in `native/windows/Tests/indicators_row_model_tests.cpp` (create it if missing): the style values for tray mode are `number`, `bar`, `columns`; for taskbar mode they are the module's macOS list from `WidgetStyles.h`.
- [x] T051 [B] Implement the per-mode style values in `native/windows/Platform/IndicatorsRowModel.h/.cpp` and read `style_macos` in taskbar mode in `native/windows/VitalisSettings/IndicatorsModel.cpp`; run T050 until it passes.
- [x] T052 [P] [B] Add the five style names ("Label and chart", "Ring and value", "Icon and value", "Text only", "Read and write") to both `Settings.Indicators.resw`, and the fused network labels and the widget accessibility names to both `Resources.resw`; run the strings parity test.
- [x] T053 [B] Make the style ComboBox of `native/windows/VitalisSettings/IndicatorsPage.xaml.cpp` list the per-mode values and write `style_macos` in taskbar mode.
- [x] T054 [B] Draw the widget preview with `WidgetRenderer` in taskbar mode in `native/windows/VitalisSettings/IndicatorsPreview.cpp`.

**Checkpoint**: ✋ Goldens pass; Settings edits the macOS styles in taskbar mode.

## Phase 5: Group C, placement, window and input (US-002, US-008) ⏳ 🎯 MVP (~10h)

**Goal**: the widget sits on the taskbar edge in use, takes clicks and is read by screen readers. **Independent Test**: unit tests of geometry and layout for the four edges pass; the widget opens the panel on click once Phase 6 gives it the free span.

### Tasks
- [x] T055 [P] [C] Tests first in `native/windows/Tests/taskbar_geometry_tests.cpp`: edge and thickness from appbar data; the free span between the task list and the tray, with the 8 DIP margins, for the bottom, top, left and right edges; DIP and pixel conversion at 100%, 125% and 150%.
- [x] T056 [C] Implement `native/windows/Platform/TaskbarGeometry.h/.cpp`; run T055 until it passes.
- [x] T057 [P] [C] Tests first in `native/windows/Tests/widget_layout_tests.cpp` (placement part): horizontal items right-aligned to the tray, 14 DIP apart, centered on the thickness; vertical items bottom-aligned to the tray; drop from the end of the layout order; zero items gives empty; an item returns only after 1 s of room; hit test from a point to a slot and its rectangle.
- [x] T058 [C] Implement the placement, drop, hysteresis and hit test in `native/windows/Platform/WidgetLayout.h/.cpp`; run T057 until it passes.
- [x] T059 [C] Create `native/windows/Vitalis/Host/TaskbarWidgetWindow.h/.cpp`: the layered, topmost, tool, no-activate popup created already topmost; a 32-bit premultiplied DIB with a software `ID2D1DCRenderTarget`; `Present(position, alpha)` through `UpdateLayeredWindow`; alpha 1/255 background; `WM_MOUSEACTIVATE` returns `MA_NOACTIVATE`; left button up, right button up and `WM_CONTEXTMENU` go to a delegate.
- [x] T060 [C] Create `native/windows/Vitalis/Host/TaskbarWatcher.h/.cpp`: appbar reads, the callback appbar if the spike kept it, the Explorer-scoped location and reorder hook filtered to `Shell_TrayWnd`, the foreground hook; restart on `TaskbarCreated`; remove everything on `Stop`.
- [x] T061 [C] Forward the appbar callback message, `WM_DWMCOLORIZATIONCOLORCHANGED`, the probe message, `WM_DISPLAYCHANGE`, `WM_DPICHANGED` and `WM_SETTINGCHANGE` to `TaskbarHost` in `native/windows/Vitalis/Host/MessageWindow.cpp` and `native/windows/Vitalis/Host/App.cpp`, and add the appbar callback message to the UIPI allow list used in elevated mode.
- [x] T062 [C] Implement `TaskbarHost::ApplyFrame` in `native/windows/Vitalis/Host/TaskbarHost.cpp`: re-read the layout on a revision change, push samples into `WidgetSeries`, redraw only the changed items with `WidgetRenderer`, present; reposition on watcher events; re-apply topmost on foreground and reorder events; read the palette inputs from the registry on start and on theme messages.
- [x] T063 [C] Wire clicks in `native/windows/Vitalis/Host/TaskbarHost.cpp` and `native/windows/Vitalis/Host/App.cpp`: left click calls `App::OpenPanel(module, item rectangle in screen pixels)` (the fused network item opens the network panel); right click opens the existing context menu at the cursor.
- [x] T064 [C] Create `native/windows/Vitalis/Host/TaskbarWidgetAccessibility.h/.cpp`: a fragment root with one list item per drawn indicator, named with the tooltip format (name, value, state), `Invoke` opening the panel, events only when `UiaClientsAreListening`; answer `WM_GETOBJECT` in `TaskbarWidgetWindow`.

**Checkpoint**: ✋ Build and all tests pass; the window, watcher and input are wired.

## Phase 6: Group D, something under the widget (US-006) ⏳ 🎯 MVP (~8h)

**Goal**: the widget never covers the tray, the clock or the app buttons. **Independent Test**: on the owner's PC, opening many apps drops items from the end, then shows the application icon; closing them restores the items after 1 s.

### Tasks
- [x] T065 [P] [D] Tests first in `native/windows/Tests/taskbar_probe_model_tests.cpp`, with element lists copied from the spike JSON as inline data: the table finds the task list, the tray and Start; a missing element gives `element_missing`; a stale sequence number is dropped. Amended 2026-12-10: build 26300 exposes no task list container element; the app area is derived from the task buttons, see `## Spike results` in architecture.md.
- [x] T066 [D] Implement `native/windows/Platform/TaskbarProbeModel.h/.cpp` with the per-build element table from `spike-record.md`; run T065 until it passes.
- [x] T067 [D] Create `native/windows/Vitalis/Host/TaskbarProbe.h/.cpp`: start and join of the thread; `CoInitializeEx` MTA; `CUIAutomation8` with 500 ms connection and transaction timeouts; one cache request; structure-changed and bounding-rectangle handlers added and removed on the probe thread; 100 ms debounce; `PostMessage` of a heap-owned `ProbeSnapshot` that the UI thread frees.
- [x] T068 [D] Consume snapshots in `native/windows/Vitalis/Host/TaskbarHost.cpp`: compute the span with `TaskbarGeometry`, place with `WidgetLayout`, feed `WidgetState` (3 s failure to unavailable, empty to the application icon).
- [ ] T069 [D] Hands-on on the owner's PC with the bottom taskbar, center and left alignment: placement, click, context menu, Narrator, many apps (drop order, application icon, 1 s restore); record Pass or Fail in `specs/taskbar-widget/validation/hands-on.md`.

**Checkpoint**: ✋ MVP: taskbar mode works at the bottom edge with fallback, drawing parity and Settings.

## Phase 7: Group E, auto-hide (US-003) ⏳ (~4h)

**Goal**: the widget moves or fades with the taskbar. **Independent Test**: with auto-hide on, no frame shows the widget detached at the end of a hide or show.

### Tasks
- [x] T070 [P] [E] Tests first in `native/windows/Tests/widget_animation_tests.cpp`: 167 ms ease-out progress; slide distance equal to the thickness toward the edge for each edge; alpha from 255 to 0 and back; reverse mid-way.
- [x] T071 [E] Implement `native/windows/Platform/WidgetAnimation.h/.cpp`; run T070 until it passes.
- [x] T072 [E] In `native/windows/Vitalis/Host/TaskbarHost.cpp`, implement the path chosen in `## Spike results`: Path A keeps the offset to the taskbar rectangle in the location callback; Path B runs `WidgetAnimation` on hide and show with a timer that exists only during the animation.
- [ ] T073 [E] Hands-on: the four edges with auto-hide on; record SC-003 in `specs/taskbar-widget/validation/hands-on.md`.

**Checkpoint**: ✋ Auto-hide works on every edge the build allows.

## Phase 8: Group F, fullscreen (US-007) ⏳ (~4h)

**Goal**: the widget never covers a game, a video or a presentation on its monitor. **Independent Test**: the fullscreen cases of the spike hide the widget and show it again.

### Tasks
- [x] T074 [P] [F] Tests first in `native/windows/Tests/fullscreen_rule_tests.cpp`: a foreground window covering the widget's monitor hides; `Progman`, `WorkerW` and the taskbar classes do not; a fullscreen window on another monitor does not; the three `SHQueryUserNotificationState` values hide when the foreground is on the widget's monitor; `ABN_FULLSCREENAPP` open hides and close shows.
- [x] T075 [F] Implement `native/windows/Platform/FullscreenRule.h/.cpp`; run T074 until it passes.
- [x] T076 [F] In `native/windows/Vitalis/Host/TaskbarWatcher.cpp`, add the location hook scoped to the foreground window's process, moved on each foreground change, and the `SHQueryUserNotificationState` read; in `native/windows/Vitalis/Host/TaskbarHost.cpp`, hide with no drawing while the rule says so, keep pushing samples, and show again.
- [ ] T077 [F] Hands-on with the fullscreen cases of T008; record SC-005 in `specs/taskbar-widget/validation/hands-on.md`.

**Checkpoint**: ✋ Fullscreen rule verified on the owner's PC.

## Final Phase: Polish ⏳ (~7h)

- [ ] T078 Hands-on matrix on the owner's PC, recorded in `specs/taskbar-widget/validation/hands-on.md`: the four edges with auto-hide off and on (SC-002), light and dark with three accents and transparency on and off (SC-004), mode switch with no restart (SC-001), Explorer restart, DPI change between 100% and 150%, a second monitor (widget on the primary only), elevated mode.
- [ ] T079 Measure CPU, memory, wakeups, threads and windows in tray mode and in taskbar mode with the same indicators, following the method of `tools/windows/validate/run-optional-cost.ps1`; record the values and the machine in `specs/taskbar-widget/validation/resources.md` (SC-008, SC-009).
- [x] T080 [P] Add a "Taskbar mode (experimental)" section to `docs/user-guide.md`: how to turn it on, the styles, the fallback icon, fullscreen behavior, the keyboard limit.
- [x] T081 [P] Update the Windows shell section of `ARCHITECTURE.md` with the widget, the watcher and the probe thread.
- [x] T082 [P] Add the feature to `## Unreleased` in `CHANGELOG.md`.
- [x] T083 [P] Document `display_mode` and the layout style rule in `api.md`, next to the settings and layout references.
- [x] T084 Run the quality gates: `cargo fmt --all -- --check`, `cargo clippy --workspace --all-targets --locked -- -D warnings`, `cargo test --workspace --all-targets --locked`, `scripts/build-windows.ps1` (builds and runs `tests.exe`), the `gen-tokens` check and the strings parity test; then update the status of this plan and of the spec claims from the validation records only.

## Implementation notes (2026-12-11)

Phases 2 to 8 and the Polish documents are implemented. What is open needs the owner's unlocked PC (the session was locked on 2026-12-11): T007, T008 (remainders of the spike), T069, T073, T077, T078 and T079. Their records, `validation/hands-on.md` and `validation/resources.md`, list every check as Not verified.

- Quality gates passed on 2026-12-11: `cargo fmt --all -- --check`, `cargo clippy --workspace --all-targets --locked -- -D warnings`, `cargo test --workspace --all-targets --locked`, the `gen-tokens --check`, the MSBuild Debug build of the native solution (MSVC /W4, warnings as errors in `Platform`) and `tests.exe` (1582 tests; the only failures are the 19 `tray_renderer_golden_*` text goldens, which come from the font of this machine and exist without this branch). The Release package step of `scripts/build-windows.ps1` was not run.
- The glyph conversion `18 - y` of T042 is not used: the Swift source flips the context itself, so the literals are y-down in the 16 grid and the renderer adds the 1 DIP offset.
- The probe snapshot has three full rectangles (`startRect`, `appAreaRect`, `trayStartRect`) and `taskbar_hidden` is decided by the host, see the amendments of ADR 0020 and contracts.md.
- The core layout slot gained an optional `disk_id` (the resolved volume id) for the mirrored disk chart.
- `/ks-codereview` of the whole branch: 0 Critical, 2 High, 33 Medium, 70 Low, 14 Info; every task of `specs/codereview/codereview-taskbar-widget-impl.md` was fixed and verified by the gates above.
- Design questions left for the owner: the warning color contrast on a light accent with the accent shown on the taskbar (about 2.8 to 1, hand computed); the Release build and package; the hardware checks.
## Dependencies & Execution Order

```
Phase 1 (spike, gate)
  -> Phase 2 (foundational)
       -> Phase 3 (A: mode, fallback)
       -> Phase 4 (B: drawing, colors)      [parallel with Phase 3]
       -> Phase 5 (C: placement, window)    [after Phase 3 for WidgetState]
            -> Phase 6 (D: probe)           [needs Phases 4 and 5]  = MVP
                 -> Phase 7 (E: auto-hide)
                 -> Phase 8 (F: fullscreen) [parallel with Phase 7]
                      -> Polish
```

- Phase 1 gates everything: its results fix the appbar use, the auto-hide path, the element table and the fullscreen sources.
- Phase 4 touches only `Platform`, `VitalisSettings` and strings, so it can run beside Phase 3.
- Phase 5 needs `WidgetState` from Phase 3 and `WidgetLayout` measures from Phase 4.
- Phases 7 and 8 touch different Platform files, but both edit `TaskbarHost.cpp` and `TaskbarWatcher.cpp`; run their host tasks one after the other.
- Inside a phase, `[P]` tasks touch different files with no logical dependency; test tasks come before the code they check.

## Implementation Strategy

- MVP first: Phases 1 to 6 (~51h) give taskbar mode at the bottom edge with drawing parity, Settings, the probe and the fallback. Top, side and auto-hide placement come from the same geometry code but are verified in Phases 7 and Polish.
- Each phase ends with all tests passing and nothing of the mode active in tray mode (SC-008 is checked by T079, but every phase must keep tray mode free).
- If the spike fails a critical item (for example no usable UI Automation element for the tray), stop after Phase 1 and bring the result to the owner before Phase 2.
- Two architecture deviations stay flagged for the owner: the disk mirrored chart reads the core history every 2 s (Decision 13), and keyboard-only navigation is not offered (Decision 14).
- Total estimate: ~66h.

## Progress Tracking

⏳ Not Started · ⏰ In Progress · ✅ Completed — update as you go, including the Notes sections per phase.
