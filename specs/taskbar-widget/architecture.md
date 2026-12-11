# Architecture: Taskbar widget

**Feature**: Taskbar widget **Date**: 2026-12-10 **Branch**: `taskbar-widget` **Specs**: [spec.md](spec.md), [contracts.md](contracts.md)

## Summary

Windows 11 gets an optional, experimental display mode in which the resident process draws the indicators in one small layered window placed on the primary taskbar, next to the notification area, with the macOS menu bar drawing vocabulary. A new core setting `display_mode` selects it, and the core then hands the macOS style of each indicator to the Windows shell. The taskbar geometry comes from the shell appbar API and from WinEvent hooks, and the space of the tray and of the app buttons comes from UI Automation in one dedicated thread that exists only in this mode.

## Technical Context

**Language/Stack**: Rust core (`crates/vitalis-core`), C++20 Win32 resident (`native/windows/Vitalis`, `native/windows/Platform`), WinUI 3 settings app (`native/windows/VitalisSettings`). **Key Dependencies**: none new. Platform facilities only: `SHAppBarMessage`, `SetWinEventHook`, `UpdateLayeredWindow`, Direct2D and DirectWrite (already used), UI Automation client (`UIAutomationCore`, a Windows component), `SHQueryUserNotificationState`. **Storage**: `settings.json` through the core (one new member). **Testing**: `cargo test`; the native test runner (`native/windows/Tests`, own `TEST`/`CHECK` harness, golden PNGs); a hardware validation record on the owner's PC. **Platform**: Windows 11 (build 22000 or later). macOS is untouched.

## Technical Decisions

### Decision 1: Hardware spike first

**What**: Phase 0 runs a PowerShell spike (`tools/windows/validate/taskbar-spike.ps1`, C# through `Add-Type`, extending the approach of `walk-uia.ps1`) on the owner's PC before any product code. It records: the build and whether the taskbar can be moved to each edge; `ABM_GETTASKBARPOS`, `ABM_GETSTATE` and `ABN_*` notifications per edge; whether `Shell_TrayWnd` moves (`EVENT_OBJECT_LOCATIONCHANGE`) during the auto-hide animation, and how many events per animation; the UI Automation tree of the taskbar per edge (names, class names, automation ids, bounding rectangles of the task list container, the tray container and the clock); the time of one cached UI Automation request; whether `ABN_FULLSCREENAPP` and `SHQueryUserNotificationState` fire for an exclusive game, a borderless game, a browser in F11 and a video player; and whether a topmost layered window stays above the taskbar after a click on Start, the taskbar and the clock.
**Why**: the study rests on community reports, and three choices below (auto-hide path, UI Automation names, fullscreen sources) depend on facts that only this machine can give. AGENTS.md forbids claiming hardware behavior before a run.
**Alternatives Considered**: building the widget and discovering on the way (rework risk); a C++ spike executable (heavier to write than a script for a throwaway).
**Trade-offs**: one phase with no product code. The phase gates the plan: a Fail on an item switches the design to the fallback written for it below.

### Decision 2: `display_mode` is a core settings enum

**What**: `display_mode` with the values `tray` (default) and `taskbar`, modeled as a `snake_case` serde enum next to `crisp_icon`. A wrong value in the file is replaced by the default on load (tolerant, like the network unit), so one bad member does not send the whole file to `settings.json.corrupt`. A wrong value in a patch is an `invalid_value` error naming the member. It is part of the General reset. macOS reads and ignores it.
**Why**: D-001; it follows the existing settings path (merge patch, `Vitalis.SettingsChanged`, reload), so no new IPC.
**Alternatives Considered**: the strict enum pattern of `gpu_tray_mode` (a bad value corrupts the file); a shell-only preference (D-001 rejected it).
**Trade-offs**: none worth noting.

### Decision 3: The core selects the macOS style in taskbar mode

**What**: `Layout::build` takes `style_macos` when the OS is macOS or when the OS is Windows and `display_mode` is `taskbar`; otherwise `style_windows`, as today. The layout JSON keeps its shape; the `style` member carries the macOS names. Changing `display_mode` changes the layout, so the layout revision moves and the shell re-reads it on the next frame. The Settings app writes `style_macos` in taskbar mode.
**Why**: D-002; today `style_macos` never reaches the Windows shell, because the layout uses `style_windows` on Windows. Selecting in the core keeps the shell free of settings parsing and keeps the binary ABI unchanged (layout is a cold JSON call).
**Alternatives Considered**: a second `style_alt` member in the layout (two styles to keep in step); the shell reading `settings.json` (breaks "core owns settings").
**Trade-offs**: the shell maps the aliases `bars` and `columns` to the area chart and `read_write` to the mirrored chart, as macOS does.

### Decision 4: One layered window, drawn in software Direct2D

**What**: `TaskbarWidgetWindow` is one `WS_POPUP` with `WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE`, created already topmost, with no owner. It draws into a 32-bit premultiplied DIB section through a software `ID2D1DCRenderTarget` and presents with `UpdateLayeredWindow`. The fade uses the constant alpha of `UpdateLayeredWindow` and the slide moves the window in the same call, so the animation never redraws the content. The background is filled with alpha 1/255 so that the whole rectangle takes the mouse; the taskbar shows through.
**Why**: per-pixel alpha is needed over a Mica or acrylic taskbar; software Direct2D on a small surface (about 400x48 px) is cheap and avoids a Direct3D device and a swap chain; the content is redrawn at most once per tick and only when an item changed.
**Alternatives Considered**: DirectComposition with a premultiplied swap chain (needs D3D; heavier when idle); `SetParent` into `Shell_TrayWnd` (undocumented tree, dies with Explorer, cross-process input queues); a window owned by `Shell_TrayWnd` to stay above it (cross-process owner attaches the input queues; a hung Explorer would hang Vitalis). The spike checks the owner variant only as information.
**Trade-offs**: the taskbar may cover the widget for an instant after it takes focus (D-010). Topmost is re-applied on `EVENT_SYSTEM_FOREGROUND` and on any `EVENT_OBJECT_REORDER` or location change of `Shell_TrayWnd`, never on a timer.

**Amendment 2026-12-11:** the content is redrawn on any change, in one pass over all items. The design accepts this as cheap at this size. A chart item is dirty only when its quantized levels change, so a flat window neither redraws nor presents. One `ID2D1Factory`, created by the host, serves both the renderer and the window's render target, because Direct2D rejects resources of another factory. This note refines the statement above on when the content is redrawn. See ADR 0019, amendment of 2026-12-11.

### Decision 5: Taskbar geometry from the appbar API and two WinEvent hooks

**What**: `TaskbarWatcher`, on the UI thread, only in taskbar mode: registers a callback-only appbar (`ABM_NEW`, never `ABM_SETPOS`, so no space is reserved; `ABM_REMOVE` on exit) to receive `ABN_POSCHANGED`, `ABN_STATECHANGE` and `ABN_FULLSCREENAPP`; reads `ABM_GETTASKBARPOS` (rectangle and edge) and `ABM_GETSTATE` (auto-hide); installs an out-of-context `SetWinEventHook` for `EVENT_OBJECT_LOCATIONCHANGE` and `EVENT_OBJECT_REORDER` scoped to the Explorer process, filtered to `Shell_TrayWnd`; and a second hook for `EVENT_SYSTEM_FOREGROUND`. It re-runs on `TaskbarCreated`, `WM_DISPLAYCHANGE`, `WM_DPICHANGED` and `WM_SETTINGCHANGE`.
**Why**: all documented, event driven, no polling (FR-011); the location hook lets the widget move in the same callback as the taskbar.
**Alternatives Considered**: polling the taskbar rectangle (FR-011 forbids); a hook on all processes (noisy).
**Trade-offs**: if the spike shows that registering a callback-only appbar has a side effect (space reserved, flicker), the watcher drops it and relies on the hooks plus `WM_SETTINGCHANGE` with `SPI_SETWORKAREA`.

**Amendment 2026-12-11:** `WM_DISPLAYCHANGE` and `WM_DPICHANGED` do not re-arm the watcher. A fresh read of the taskbar rectangle and state is enough for them. The other messages of the list are unchanged. The hooks of Explorer are process-scoped; that is an accepted trade-off, and its event volume is not measured (ADR 0019, amendment of 2026-12-11).

### Decision 6: Auto-hide: follow, or slide plus fade

**What**: Path A (if the spike shows `Shell_TrayWnd` moves during the animation): on each location event the widget keeps its offset from the taskbar rectangle and is clipped to the monitor; nothing else animates. Path B (if only the content animates): when the taskbar hides or shows (detected from the location of the taskbar frame element reported by the probe, or from the location hook of its child bridge window, as the spike shows), the widget runs a 167 ms ease-out slide of its own thickness toward the taskbar edge with a fade from 255 to 0 alpha, and the reverse on show. The animation timer exists only during the animation.
**Why**: D-008 and FR-006.
**Alternatives Considered**: a fixed polling of the taskbar during auto-hide (cost).
**Trade-offs**: Path B can lag the taskbar by one event; SC-003 accepts it if the widget ends attached.

**Amendment 2026-12-11:** the words "as the spike shows" above do not stand. The spike did not confirm either detection route (spike record, Decision 6). The route is the appbar auto-hide state (`ABM_GETSTATE`) together with the taskbar rectangle (`ABM_GETTASKBARPOS`). The location of the probe's taskbar frame element and the location hook of the child bridge window are not used for it. Path A and Path B are otherwise unchanged. See ADR 0019, amendment of 2026-12-11.

### Decision 7: UI Automation probe in one thread, only in taskbar mode

**What**: `TaskbarProbe` owns one thread, started when taskbar mode starts and joined when it stops. The thread initializes COM as MTA, creates `CUIAutomation8` and sets connection and transaction timeouts of 500 ms (`IUIAutomation2`). It builds one cache request (`BoundingRectangle`, `ClassName`, `AutomationId`, `Name`) and reads, from the `Shell_TrayWnd` root, only the elements named in a per-build table: the task list container, the tray container (notification icons, system buttons, clock) and, when present, the Start button and the widgets button. It never enumerates the app buttons; the container rectangle gives the app area. It subscribes to `StructureChanged` on the root (subtree) and to `BoundingRectangle` changes of the found containers, debounces 100 ms, and posts a `ProbeSnapshot` (rectangles in screen pixels plus a status code) to the message window. On timeout or a missing element it posts the status, and the host applies the fallback of Decision 9.
**Why**: the only documented way to learn the space taken by the tray, the clock and the apps on Windows 11 (the Win32 children are empty there); UI Automation must not run on the UI thread, because a hung Explorer can block a call for seconds.
**Alternatives Considered**: enumerating app buttons (cost, D-005 needs only the edge); a fixed margin with no UI Automation (cannot honor FR-010 with centered or left alignment).
**Trade-offs**: one extra thread and COM while the mode is on. This needs ADR 0020 and amendments to ADR 0001 and ADR 0011. The element names change by build: the table lives in `Platform/TaskbarProbeModel.cpp`, is checked by the spike, and a mismatch is a status code, not a crash.

**Amendment 2026-12-11:** (1) The probe does not report `taskbar_hidden`. The host decides it from the appbar auto-hide state and the taskbar rectangle, and ignores probe failures while the taskbar is hidden (ADR 0020, amendment of 2026-12-11). (2) `Stop` does not join the thread on the UI thread. It signals the thread, which ends on its own, so the word "joined" above no longer holds (ADR 0020, item 3 amendment). (3) The probe hands its snapshot to the host through a mailbox, and the message carries no pointer (ADR 0020, item 6 amendment).

### Decision 8: Layout, drop order and hysteresis

**What**: `WidgetLayout` (pure) receives the taskbar rectangle and edge, the free span (from the app container end plus 8 DIP to the tray start minus 8 DIP, along the taskbar axis), the item sizes and the DPI. Horizontal taskbars lay items left to right, right-aligned to the tray side, 14 DIP apart, centered on the taskbar thickness. Vertical taskbars stack items top to bottom, bottom-aligned to the tray side; an item wider than the thickness minus 2x4 DIP is drawn in its compact form (stack above the chart, 18 DIP + 16 DIP high), and if still too wide it counts as not fitting. When the span is short, items are dropped from the end of the user's layout order (the right end horizontally, the bottom end vertically); the first items are the last to go (D-005). With zero items, the widget hides and the single application icon appears. Hysteresis: dropping happens at once; restoring an item happens only after the span has had room for it for 1 s, checked on the next probe snapshot or tick.
**Why**: D-005 and clarification 2 of the spec; flicker would cost redraws and attention.
**Alternatives Considered**: shrinking fonts (macOS draws at fixed sizes; fitting text already scales a value down to 70%).
**Trade-offs**: the 1 s delay keeps an item hidden briefly after space frees.

### Decision 9: Fallbacks and the single application icon

**What**: the widget is unavailable when: the OS build is below 22000; the probe reports a status other than OK for 3 s; the taskbar rectangle cannot be read. While unavailable or while zero items fit, `TrayHost` shows one static application icon (`IDI_APP`, new fixed GUID) whose left and right clicks open the existing tray context menu (open Settings, quit). Per-indicator tray icons never show in taskbar mode. A fullscreen hide (Decision 10) does not show the icon.
**Why**: D-005, D-006, clarification 1 of the spec.
**Alternatives Considered**: falling back to the full per-indicator tray (D-006 rejected it).
**Trade-offs**: in a fallback the user sees no readings until space returns.

**Amendment 2026-12-11:** (1) The application icon is also shown in the `Starting` phase. This is deliberate in the code: the icon stands in until the widget is shown. (2) On Windows below build 22000, a stored `taskbar` value keeps the tray indicators, and the General page selects the tray item. The stored value is not changed. The rule that per-indicator tray icons never show in taskbar mode applies on build 22000 or later, where taskbar mode runs. (3) A fullscreen hide still does not show the icon.

### Decision 10: Fullscreen rule on the widget's monitor

**What**: `FullscreenRule` (pure) hides the widget when the foreground window is on the widget's monitor and covers the whole monitor rectangle and is not the desktop or shell (`Progman`, `WorkerW`, `Shell_TrayWnd`, `Shell_SecondaryTrayWnd`), or when `ABN_FULLSCREENAPP` reported open for that monitor, or when `SHQueryUserNotificationState` returns `QUNS_RUNNING_D3D_FULL_SCREEN`, `QUNS_BUSY` or `QUNS_PRESENTATION_MODE` and the foreground window is on that monitor. Inputs are refreshed on `EVENT_SYSTEM_FOREGROUND`, on `ABN_FULLSCREENAPP` and on location changes of the foreground window, through a third out-of-context hook scoped to the foreground window's process and moved when the foreground changes. While hidden for fullscreen, no drawing and no probe snapshot handling happen; the tick keeps updating the sample buffers so the charts are current when the widget returns.
**Why**: D-007, FR-012, FR-013; borderless windows are caught by the rectangle rule.
**Alternatives Considered**: a global location hook (noisy); hiding on every monitor (D-007 rejected it).
**Trade-offs**: a borderless window that leaves a 1 px gap is not treated as fullscreen; the spike checks common games.

**Amendment 2026-12-11:** (1) The spike ran no fullscreen case, so none of the three sources is confirmed (spike record, Decision 10). (2) The host does not gate probe snapshots on the fullscreen state. Snapshots are still taken in, so the placement is current when the widget returns. Only drawing stops. The probe is not stopped by the fullscreen state (ADR 0020, item 10 amendment). This departs from the wording of FR-011, which asks that readings stop while the widget is hidden. It is open for the owner. (3) The watcher installs four WinEvent hooks in total; the third hook named in this decision is one of them (ADR 0019, amendment of 2026-12-11). (4) `ABN_FULLSCREENAPP` is taken as applying to the widget's monitor. Whether Windows sends it per monitor is Not verified.

### Decision 11: Colors from theme, accent and transparency

**What**: `TaskbarPalette` (pure) takes `SystemUsesLightTheme`, `ColorPrevalence` (accent on taskbar), the accent color (`HKCU\...\Explorer\Accent\AccentColorMenu`) and `EnableTransparency`. Base color: the accent color when `ColorPrevalence` is 1, otherwise the `taskbar` token of the theme. Ink: the light or dark `tray-ink` token, whichever has the higher WCAG contrast against the base; track, label, dim and status colors come from the same token set as the chosen ink, with the macOS alpha rules (label 0.65, dim 0.5, label dim 0.35). Re-read on `WM_SETTINGCHANGE` (`ImmersiveColorSet`) and `WM_DWMCOLORIZATIONCOLORCHANGED`.
**Why**: D-004, FR-009; no pixel sampling.
**Alternatives Considered**: sampling pixels (D-004 rejected it).
**Trade-offs**: with transparency on, a bright wallpaper can lower contrast; the validation record checks it.

**Amendment 2026-12-11:** `EnableTransparency` is not read. The palette depends on the theme and the accent only: the accent color and whether it shows on the taskbar (`ColorPrevalence`). The accent color is read from `HKCU\Software\Microsoft\Windows\DWM\AccentColor`, not from `AccentColorMenu`. The wallpaper effect above stays. See ADR 0019, amendment of 2026-12-11.

### Decision 12: Drawing parity with macOS, ported to Direct2D

**What**: `WidgetRenderer` (Platform, UI-free) draws the macOS styles from the specification in `contracts.md`: text stack, glyph with value, ring, area chart, mirrored chart and the fused network item. Sizes are in DIPs equal to the macOS points (height 18, chart 32x16, ring 16, gaps 5 within an item, 14 between items). Fonts: Segoe UI Variable with tabular digits (DirectWrite `DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES`), weights as macOS (label 8 bold with 0.6 tracking, stack value 11 semibold, side value 13 medium, fused value 10 semibold). Labels come from the layout; the network labels in the fused item are shell strings (`DWN`/`UPL` equivalents in pt-BR and en-US). Value text comes from the core (`tray_text` plus unit letter for rates, `long_text` otherwise). Glyph shapes are ported from the macOS paths. Golden PNGs in `native/windows/Tests/golden/` lock the output.
**Why**: FR-007, SC-007, D-002.
**Alternatives Considered**: reusing the tray renderer (no ring, area or mirrored style).
**Trade-offs**: font metrics differ from San Francisco, so widths differ; SC-007 allows it.

**Amendment 2026-12-11:** the text family is `Segoe UI Variable Text`, with `Segoe UI` as the fallback when it is not installed. The name "Segoe UI Variable" above is short for it. See ADR 0019, amendment of 2026-12-11.

### Decision 13: Series buffers in the shell, with one exception

**What**: `WidgetSeries` keeps, per drawn item, a ring of 30 samples pushed on each tick: the reading `level` for percent and temperature items; the raw bytes per second for the network, with a common scale of max(upload max, download max, 8 KiB/s) in the fused item and max(series max, 8 KiB/s) in a single network item. Quantization: round(v*64) limited to 0..64, NaN and infinity to 0, missing samples as leading zeros. The disk mirrored chart (read above as series 2, write above as series 1, as macOS) needs read and write apart, which the frame does not carry: it queries the core history (`disk.<vol>.read` and `.write`, 60 s, 30 bars) once per 2 s bucket, only while a disk item in that style is shown, exactly as the macOS `DiskIOProvider`.
**Why**: D-003 and clarification 4; the disk exception keeps parity without a new ABI field.
**Alternatives Considered**: adding read and write to the frame (ABI change for one style); dropping the mirrored disk style (breaks D-002).
**Trade-offs**: the disk exception is a cold JSON call every 2 s while shown. It is a deviation from D-003 to confirm with the owner. The single network area does not reproduce the macOS behavior that pushes `level` (zero for rates); the Windows port normalizes the raw rate.

### Decision 14: Accessibility and input

**What**: left click on an item opens that indicator's panel through `App::OpenPanel(module, itemRect)`; right click opens the existing context menu at the cursor. The window exposes a UI Automation fragment root with one list item per indicator (name from the existing tooltip format: name, value, state) and `Invoke` to open the panel; events are raised only when `UiaClientsAreListening`. The widget never takes keyboard focus (`WS_EX_NOACTIVATE`), so keyboard-only users reach the readings through the screen reader or through tray mode. This is a documented limit of the experimental mode.
**Why**: FR-013 forbids focus stealing; FR-015 asks for parity with the tray, which is reachable with Win+B. Full keyboard parity would need a global hotkey, which the spec does not ask for.
**Alternatives Considered**: a global hotkey (new input surface, not requested).
**Trade-offs**: FR-015 is met for screen readers and mouse, not for keyboard-only navigation. To confirm with the owner.

### Decision 15: Settings UI

**What**: General page, a new card "Display" with a ComboBox: "Tray icons" and "Taskbar (experimental)"; disabled with a reason below build 22000. Indicators page: in taskbar mode the style ComboBox lists the macOS styles allowed for the indicator's module (names "Label and chart", "Ring and value", "Icon and value", "Text only", "Read and write" in en-US, with pt-BR equivalents) and writes `style_macos`; in tray mode it stays as today. The allowed list lives in `Platform/WidgetStyles.h` and a Rust test checks it against `catalog.rs`. The preview draws the widget with `WidgetRenderer` in taskbar mode.
**Why**: clarification 3 of the spec; the table is maintained by hand on the C++ side, so a consistency test guards it (same idea as `version_consistency.rs`).
**Alternatives Considered**: a new ABI call that returns the catalog (ABI change for a static list).
**Trade-offs**: one more hand-kept table, guarded by a test.

## Architecture Overview

Before: the resident process has a hidden message window, the tray icons (`TrayHost` over `TrayModel`), the panels on demand and the core, all on the UI thread. One coalescable timer drives `vt_tick`. The layout comes from the core with `style_windows`.

After, in tray mode: identical. No new window, thread, hook, timer or COM object exists (FR-002, SC-008).

After, in taskbar mode: `App` creates a `TaskbarHost` instead of showing indicator tray icons. `TaskbarHost` owns `TaskbarWatcher` (appbar callback and WinEvent hooks, UI thread), `TaskbarProbe` (UI Automation thread), `TaskbarWidgetWindow` (layered window) and the pure models (`WidgetLayout`, `WidgetSeries`, `TaskbarPalette`, `FullscreenRule`, `WidgetAnimation`). The tick still drives everything: `TaskbarHost::ApplyFrame` pushes samples and redraws changed items. Events from the watcher and snapshots from the probe change the placement between ticks. `TrayHost` keeps the context menu and shows the single application icon when the widget is unavailable or empty.

### Component Structure

**New Files/Modules:**
- `crates/vitalis-core/tests/taskbar_styles_consistency.rs` - checks `Platform/WidgetStyles.h` against `catalog.rs`.
- `native/windows/Platform/WidgetStyles.h` - macOS style names per module, aliases, string ids.
- `native/windows/Platform/WidgetSeries.h/.cpp` - sample rings, quantization, network scale.
- `native/windows/Platform/WidgetLayout.h/.cpp` - item measures (through a text-measure seam), placement per edge, compact form, drop order, hysteresis.
- `native/windows/Platform/WidgetRenderer.h/.cpp` - Direct2D drawing of every style into a given render target.
- `native/windows/Platform/WidgetGlyphs.h/.cpp` - glyph paths ported from macOS.
- `native/windows/Platform/TaskbarPalette.h/.cpp` - colors from theme, accent and transparency.
- `native/windows/Platform/TaskbarGeometry.h/.cpp` - edge, free span, rectangles in DIP and pixels.
- `native/windows/Platform/FullscreenRule.h/.cpp` - the fullscreen decision.
- `native/windows/Platform/WidgetAnimation.h/.cpp` - slide plus fade progress.
- `native/windows/Platform/TaskbarProbeModel.h/.cpp` - per-build element table, snapshot struct, status codes, matching of cached elements.
- `native/windows/Platform/TaskbarSupport.h/.cpp` - build check (22000) through `RtlGetVersion`.
- `native/windows/Vitalis/Host/TaskbarHost.h/.cpp` - owns the mode, wires watcher, probe, window, models and the tray fallback.
- `native/windows/Vitalis/Host/TaskbarWatcher.h/.cpp` - appbar callback, hooks, fullscreen inputs.
- `native/windows/Vitalis/Host/TaskbarProbe.h/.cpp` - UI Automation thread.
- `native/windows/Vitalis/Host/TaskbarWidgetWindow.h/.cpp` - layered window, DIB, hit test, input.
- `native/windows/Vitalis/Host/TaskbarWidgetAccessibility.h/.cpp` - UI Automation provider of the widget.
- `native/windows/Tests/widget_series_tests.cpp`, `widget_layout_tests.cpp`, `widget_renderer_tests.cpp` (golden), `taskbar_palette_tests.cpp`, `taskbar_geometry_tests.cpp`, `fullscreen_rule_tests.cpp`, `widget_animation_tests.cpp`, `taskbar_probe_model_tests.cpp`, `widget_styles_tests.cpp`.
- `tools/windows/validate/taskbar-spike.ps1` - Phase 0 spike.
- `specs/taskbar-widget/validation/` - spike record and hands-on record.
- `adr/0019-windows-taskbar-widget.md`, `adr/0020-taskbar-probe-thread.md`.
- `design/vitalis-design-system/components/TaskbarWidget/README.md`.

**Modified Files:**
- `crates/vitalis-core/src/settings.rs` - `DisplayMode` enum, field, default, tolerant load, reset membership.
- `crates/vitalis-core/src/frame.rs` - `Layout::build` style selection.
- `crates/vitalis-core/tests/settings_migration.rs`, `settings_restore.rs` - new cases.
- `native/windows/Vitalis/Host/App.h/.cpp` - mode switch on start and on settings change, tick fan-out, TaskbarCreated, theme, display and DPI forwarding, UIPI filter for the appbar callback message.
- `native/windows/Vitalis/Host/CoreBridge.h/.cpp` - `SettingsSummary::displayMode`.
- `native/windows/Vitalis/Host/TrayHost.h/.cpp`, `native/windows/Platform/TrayModel.h/.cpp` - application-icon-only mode, context menu reuse from the widget.
- `native/windows/Vitalis/Host/MessageWindow.cpp` - forward `WM_DWMCOLORIZATIONCOLORCHANGED`, the appbar callback and the probe message.
- `native/windows/Platform/GeneralPageModel.h/.cpp` - display mode patch, reset.
- `native/windows/Platform/IndicatorsRowModel.h/.cpp` - style values per mode.
- `native/windows/VitalisSettings/GeneralPage.xaml.cpp/.h`, `IndicatorsPage.xaml.cpp`, `IndicatorsModel.cpp`, `IndicatorsPreview.cpp` - UI.
- `native/windows/Strings/{en-US,pt-BR}/Settings.General.resw`, `Settings.Indicators.resw`, `Resources.resw` - strings.
- `design/vitalis-design-system/README.md` - third drawn surface; `tokens.json` plus regenerated `Platform/Tokens.h` (widget sizes).
- `adr/0001-two-process-windows-shell.md`, `adr/0011-vitalis-system-monitor.md` - amendments.
- `ARCHITECTURE.md`, `docs/user-guide.md`, `CHANGELOG.md` (Unreleased).

### Component Relationships

`App` reads `SettingsSummary::displayMode` and owns either nothing extra (tray) or one `TaskbarHost` (taskbar). `TaskbarHost` implements the delegate of `TaskbarWidgetWindow` (click, right click) and calls back into `App` through `ITaskbarHostDelegate` (`OnWidgetSelect(slot, rect)`, `OnWidgetContextMenu(point)`), which reuse the tray paths. `TaskbarWatcher` and `TaskbarProbe` post to `MessageWindow`; `App` forwards to `TaskbarHost`. All models in `Platform` have no Win32 window code and are tested with fakes. `TrayHost` gains `SetMode(Indicators | AppIconOnly | None)`.

### Data Flow

- **Tick (US-004, US-005)**: timer, `vt_tick`, `TaskbarHost::ApplyFrame(frame)`: re-read layout on revision change, push samples into `WidgetSeries`, mark items whose text, state or series changed, and when visible and not fullscreen-hidden redraw those items with `WidgetRenderer` and present with `UpdateLayeredWindow`.
- **Taskbar change (US-002, US-003)**: Explorer moves or resizes `Shell_TrayWnd`, the location hook fires on the UI thread, `TaskbarGeometry` recomputes, `WidgetLayout` places, the window moves (Path A) or `WidgetAnimation` runs (Path B).
- **Content change (US-006)**: an app opens, UI Automation raises a structure or rectangle event on the probe thread, the probe debounces, re-reads the cached containers, posts a `ProbeSnapshot`, `WidgetLayout` recomputes the span, items drop or return with hysteresis, and zero items switch `TrayHost` to the application icon.
- **Fullscreen (US-007)**: foreground change or `ABN_FULLSCREENAPP`, `FullscreenRule`, hide (alpha 0, no drawing) or show.
- **Settings (US-001, US-004)**: Settings writes `display_mode` or `style_macos`, the core stores, `Vitalis.SettingsChanged`, `App::OnSettingsChanged` creates or destroys `TaskbarHost` and switches `TrayHost` mode; the layout revision moves, so the next frame brings the new styles.

## Implementation Approach

### User Story Mapping

**US-001: Choose the mode** - Files: `settings.rs`, `GeneralPageModel`, `GeneralPage.xaml.cpp`, `CoreBridge`, `App`, strings. Key components: `DisplayMode`, `TaskbarHost` lifetime. Dependencies: none. Testing: Rust settings tests; `general_page_model_tests`; hands-on switch with no restart (SC-001).

**US-002: Four edges** - Files: `TaskbarGeometry`, `WidgetLayout`, `TaskbarWatcher`, `TaskbarWidgetWindow`. Dependencies: spike items 1, 2, 4. Testing: geometry and layout unit tests per edge; hands-on 8 combinations (SC-002).

**US-003: Auto-hide** - Files: `TaskbarWatcher`, `WidgetAnimation`, `TaskbarWidgetWindow`. Dependencies: spike item 3 chooses Path A or B. Testing: animation unit tests; hands-on (SC-003).

**US-004: macOS styles** - Files: `frame.rs`, `WidgetStyles.h`, `WidgetSeries`, `WidgetRenderer`, `WidgetGlyphs`, `IndicatorsPage`, `IndicatorsModel`, `IndicatorsPreview`. Dependencies: Decision 3. Testing: Rust layout test; series unit tests; golden PNGs per style and state; side-by-side review with macOS goldens (SC-007).

**US-005: Colors** - Files: `TaskbarPalette`, `MessageWindow`, `TaskbarHost`. Testing: palette unit tests (themes, accent, contrast choice); hands-on with three accents and transparency on and off (SC-004).

**US-006: Something under the widget** - Files: `TaskbarProbe`, `TaskbarProbeModel`, `WidgetLayout`, `TrayHost`, `TrayModel`. Dependencies: spike item 4 (names) and 5 (timing). Testing: probe model tests with recorded snapshots; layout drop and hysteresis tests; hands-on with many apps, left and center alignment (SC-006).

**US-007: Fullscreen** - Files: `FullscreenRule`, `TaskbarWatcher`. Dependencies: spike item 6. Testing: rule unit tests; hands-on with an exclusive game, a borderless game, F11 browser, video and a presentation (SC-005).

**US-008: Click and menu** - Files: `TaskbarWidgetWindow`, `TaskbarHost`, `App`, `TaskbarWidgetAccessibility`. Testing: hit-test unit test in `WidgetLayout`; hands-on with mouse and Narrator.

**US-009: Fallback** - Files: `TaskbarSupport`, `TaskbarHost`, `TrayHost`, `TrayModel`. Testing: tray model test for application-icon mode; hands-on by renaming the probe table entry in a debug build and by an Explorer restart.

## Integration Points

- Core: settings member, layout style selection, history query for the disk mirrored chart (existing `vt_history_query`).
- Windows shell API: `SHAppBarMessage`, `SetWinEventHook`, `UpdateLayeredWindow`, `SHQueryUserNotificationState`, `RtlGetVersion`, UI Automation client.
- Existing shell parts: `App::OpenPanel`, `TrayMenuWindow`, `TrayModel`, `MessageWindow`, `Tokens.h`, `PanelSizing` (the panel anchors on the item rectangle; the panel edge logic already infers the taskbar edge from the work area).
- Settings app: `GeneralPage`, `IndicatorsPage`, `IndicatorsPreview`, `CoreSettings` patch path.
- Elevated mode: add the appbar callback message to the UIPI allow list of `App.cpp`; WinEvent hooks and UI Automation from an elevated process to Explorer are allowed by design of UIPI (higher reads lower); checked hands-on.

## Technical Constraints

- Lightness first, disabled means free: nothing of this exists in tray mode (FR-002, SC-008).
- One thread per core handle; the probe thread never calls the core. The core stays synchronous with no thread.
- No elevation, driver, service, hook inside Explorer, `SetWindowBand` or `uiAccess` (FR-017, D-010).
- Core returns codes; all widget strings come from the shell `.resw` files in pt-BR and en-US.
- No ABI struct change. Layout stays JSON. The header contract test must keep passing.
- Generated tokens come from `design/vitalis-design-system/tokens.json` through `gen-tokens`; `Tokens.h` is not edited by hand.
- MSVC warning level 4 with warnings as errors in `Platform`.
- No measured value is written in docs before the validation record has it.

## Risks & Mitigations

| Risk | Impact | Mitigation |
| --- | --- | --- |
| UI Automation names change by build | Widget cannot find the tray or app area | Per-build table, status code, fallback to the application icon; spike per build; the table is the only place to update |
| `Shell_TrayWnd` does not move during auto-hide | Widget detached during the animation | Path B slide plus fade |
| Taskbar covers the widget after focus | Brief hide | Re-apply topmost on foreground and reorder events; D-010 accepts it |
| Explorer hang blocks UI Automation | Stale placement | Calls only on the probe thread, 500 ms timeouts, status code, fallback after 3 s |
| Callback-only appbar has side effects | Work area flicker | Spike item; drop it and use hooks plus `SPI_SETWORKAREA` |
| Fullscreen not detected for a borderless game | Widget over the game | Three sources combined; spike with real games; the rule is one pure function to adjust |
| Elevated mode blocks Explorer messages | No appbar notifications | UIPI allow list; hooks still work; hands-on check |
| Cost above tray mode | Breaks lightness | Redraw only changed items, software D2D on a small DIB, no timers outside animations; measured in the validation record (SC-009) |
| Keyboard-only users cannot reach the widget | Accessibility gap | Screen reader `Invoke`; tray mode stays the default; documented |

## Open Questions

None that block the plan. Two decisions deviate from the spec and are flagged for the owner, with the design choice already made: the disk mirrored chart reads the core history every 2 s (Decision 13, against D-003), and keyboard-only navigation is not offered (Decision 14, against the letter of FR-015).

## Next Steps

1. Review this architecture.
2. Confirm or reverse the two flagged deviations.
3. Run `/codeadvisor-dev:plan`.

## Spike results

**Date**: 2026-12-10. **Record**: [validation/spike-record.md](validation/spike-record.md). Items that the record marks as Not verified are not settled here.

### Decision 5: Keep the callback-only appbar

The watcher keeps the callback-only appbar (`ABM_NEW`, never `ABM_SETPOS`). In one programmatic toggle on KSDESK (build 10.0.26300, bottom edge), only `ABN_POSCHANGED` was observed: 9 notifications and no `ABN_STATECHANGE`. The work area did not change (the record marks this Pass for the bottom edge). Edges other than bottom are not verified. The fallback in the Decision 5 trade-offs stays as written.

### Decision 6 (default, not settled by the record): Path B is the default

In the programmatic toggle (`ABM_SETSTATE`), the `Shell_TrayWnd` window took two positions, shown and hidden, with no intermediate value. That supports the default Path B. A real hide animation was not exercised, so the record does not settle the path. The default for the build is Path B (own slide and fade), because it ends attached whether or not `Shell_TrayWnd` moves. Path A is a change only in `TaskbarHost`, to take if a later record shows the taskbar moving. The location events on `Shell_TrayWnd` fired with an unchanged rectangle during a state toggle, so the hook must compare the rectangle and not react to every event. No location event of a child bridge window of `Shell_TrayWnd` was observed in the run, so the detection route named in Path B stays unconfirmed.

### Decision 7: Element table for build 26300

Elements are found by class name and automation id, never by Name, because names are localized. For build 26300:

- Start button: automationId `StartButton`. Widgets: automationId `WidgetsButton`. Clock: class `SystemTray.OmniButton`.
- Tray start: the left edge of the first element with automationId `SystemTrayIcon` (the chevron).
- App area: there is no task list container that covers the buttons (the pane of class `MSTaskSwWClass` ends at x 2113, before the last button). The probe makes one cached `FindAll(Children)` on the `TaskbarFrame` element per change (median 2.544 ms, max 3.331 ms, `childCount` 18 (16 task buttons, Start and Widgets), on the probe thread; measured on KSDESK, build 10.0.26300, bottom edge, one run of 20 timed calls after one discarded warm-up, with the session locked; to be repeated) and takes the right edge of the last `Taskbar.TaskListButtonAutomationPeer`; with none, the right edge of the Start button.

This amends the sentence "It never enumerates the app buttons": the probe enumerates the direct children of the frame once per change, because no container exists. While auto-hide hides the taskbar, the tree has only 4 panes: observed once with an earlier script version and not reproduced in the re-run; the probe must still keep the last snapshot taken while shown and report `taskbar_hidden`, not `element_missing`. The spike script does not do this. Other builds: not verified.

**Amendment 2026-12-11:** the `taskbar_hidden` sentence above is superseded in part. The probe does not report `taskbar_hidden`. The host decides it and keeps the last snapshot taken while the taskbar was shown (see Decision 7, amendment of 2026-12-11).

### Decision 10 (default, not verified): Fullscreen sources not verified

No fullscreen case was run, so this run does not confirm which sources fire. The three sources stay as designed, and T077 confirms them.

### Open items

Items marked Not verified in the spike record stay open in T007 and T008, and are re-run when the PC is unlocked. The choices above are the defaults chosen so the work could continue.
