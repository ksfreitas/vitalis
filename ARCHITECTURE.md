# Vitalis Architecture

## Summary

Vitalis is a lightweight system monitor for Windows 10 22H2, Windows 11 (x64) and macOS 14 or later on Apple Silicon. The shared core and the Windows app are built; the macOS app is implemented (phases M1 to M3), and its hands-on checks are done and recorded as Pass. A Rust core owns the platform-free logic: settings, the metric catalog, thresholds and states, number formatting, history, daily totals and the logic of the optional network features. It also exports the C ABI. A sibling Rust crate owns the platform samplers. Each platform has a thin native shell that owns the clock, the operating-system surfaces, power and session events, and HTTP.

On Windows the always-running process is Win32 with Direct2D panels. Its tray context menu is a WinUI 3 window, loaded at the first right click and kept until the process exits (ADR 0008, amendment of 2026-12-27). The WinUI 3 settings window runs in its own process, which exists only while the window is open. A settings process that outlived its window is closed by Quit in the tray menu. On macOS, which is implemented (phases M1 to M3) and whose hands-on checks are done and recorded as Pass, one Swift and AppKit process hosts the menu bar items, the popovers and a SwiftUI settings window.

This document summarizes the design. The full text, with alternatives and trade-offs, is in the feature folder:

- [spec.md](specs/archived/vitalis-system-monitor/spec.md): user stories, functional requirements, success criteria and owner decisions.
- [architecture.md](specs/archived/vitalis-system-monitor/architecture.md): the technical decisions, components, data flows and risks.
- [contracts.md](specs/archived/vitalis-system-monitor/contracts.md): the C ABI, the JSON formats and the window messages.
- [plan.md](specs/archived/vitalis-system-monitor/plan.md): the phased tasks. Shared phases S1 to S4, Windows phases W1 to W6, macOS phases M1 to M3 and Polish.

Implementation follows the plan. Nothing is verified on hardware until its validation record says so.

## Decisions

1. **Two processes on Windows.** `Vitalis.exe` is Win32, and it loads XAML only for its tray context menu, from the first right click (ADR 0008, amendment of 2026-12-27); `VitalisSettings.exe` (WinUI 3) runs only while its window is open. A settings process that outlived its window is closed by Quit in the tray menu.
2. **Panels are Win32 popups drawn with Direct2D.** Each panel is a tool window anchored to its tray icon, with a small UI Automation provider for screen readers.
3. **Samplers live in Rust, in their own crate.** `vitalis-sensors` implements a `Sampler` trait per source, and `vitalis-core` depends on it only through the trait.
4. **The shell owns the clock.** One coalescable timer calls `vt_tick`; the core is synchronous and starts no thread of its own.
5. **History is a fixed-size round-robin file.** `history.vtr` keeps 10 s, 1 min and 10 min tiers for 7 days. No database is used.
6. **The C ABI has a binary hot path.** Each tick returns a fixed-size frame; cold calls return JSON or typed buffers.
7. **Tray icons are drawn at the exact pixel size.** Direct2D draws each icon for the current scale and taskbar theme, and an icon cache avoids redraws.
8. **Settings travel through a file and window messages.** Only the settings process writes `settings.json`, through the core, and then posts a message to the resident process.
9. **Each shell owns its strings.** The core formats numbers only, and pt-BR is the fallback language.
10. **The resident process runs efficiently.** It runs in EcoQoS and below-normal priority, leaves EcoQoS only while a panel is open, and pauses on lock, display off and sleep.
11. **Only what is visible is sampled.** Each tick reads only the sources that visible indicators and an open panel need.
12. **Network features follow the telaviva-oled pattern.** The core decides and parses; the shell performs HTTPS; each network use has an ADR.
13. **Sources are public APIs, plus two private macOS APIs.** Windows uses public APIs only. macOS adds IOReport and the HID temperature services, which are recorded in an ADR.
14. **Conventions come from telaviva-oled.** A Cargo workspace, `adr/`, en-US documentation and commits, and the MIT license. The phasing rule of this feature replaces its platform-parity rule.

ADRs 0001 to 0007 (plan tasks T009 to T013) record decisions 1, 3, 4, 5, 6, 12 and 13. ADR 0008 records the Windows context menu (FR-025), which no numbered decision covers. ADR 0009 records the per-process network list (FR-018) and ADR 0010 the optional elevated mode (FR-032), which no numbered decision above covers. There are 18 ADRs: 16 are Accepted, and 2 are Proposed, ADR 0007 since 2026-12-07 (until the owner confirms its trade-off) and ADR 0013 since 2026-12-08. See the ADR index under Implementation notes.

## Component Structure

- **Root `Cargo.toml`**: the workspace with `crates/vitalis-core`, `crates/vitalis-sensors` and two generators under `tools/`. The release profile favors size (`opt-level = "s"`, thin LTO, one codegen unit) and keeps `panic = "unwind"` so the ABI can catch panics.
- **`crates/vitalis-core`**: `settings`, `catalog`, `planner`, `state`, `format`, `frame`, `history/`, `totals`, `net/`, `capabilities`, `diagnostics` and `ffi`, which holds the exports. It builds as `rlib` and `staticlib` and contains no platform code.
- **`crates/vitalis-sensors`**: the `Sampler` trait and the reading structs, the `fake` sampler for tests, and `windows/` and `macos/` modules with one file per source.
- **`include/vitalis_core.h`**: the hand-written C ABI header.
- **`native/windows/Platform/`**: the UI-free static library (tray renderer, icon cache, efficiency controller, HTTP, paths, log, settings IPC and login item).
- **`native/windows/Vitalis/`**: the resident app, with `Host/` for the tray, the message windows and the menu thread host, `Panels/` for the charts, layouts and accessibility, and the WinUI 3 tray menu (`TrayMenuWindow`, `MenuApp`), which runs on the menu thread.
- **`native/windows/VitalisSettings/`**: the WinUI 3 settings process, with General, Indicators, Disks, Optional and About pages.
- **`native/windows/Strings/`** and **`native/macos/`**: shell strings in pt-BR and en-US. The macOS app (core bridge, status items, menu bar renderer, popovers and settings) is implemented (phases M1 to M3); its hands-on checks are done and recorded as Pass.
- **`tools/gen-tokens`** and **`tools/gen-assets`**: build-time generators from the design package. They are not shipped.
- **Other folders**: `adr/`, `licenses/`, `packaging/`, `scripts/`, `docs/`, `.github/workflows/` and `specs/`.

## Data Flows

1. **Tick.** The timer calls `vt_tick` with monotonic time, wall-clock time and the UTC offset. The planner selects the sources, the samplers read the counters, and the core computes rates, states, text, history buckets and day totals. The shell redraws only the readings marked as changed.
2. **Panel.** A click on an indicator, or Enter or Space on a focused one, opens its panel at the icon, with the keyboard. `vt_set_panel` enables the panel-only sources and turns EcoQoS off. The open CPU panel adds the uptime source, which is read once per refresh and kept in no history. The open Network panel adds the `NET_LINK` source, which reads the link of the active interface from local system state only: the interface of the default route, then its Ethernet speed or its Wi-Fi connection through the Windows WLAN API. It starts no Wi-Fi scan and sends no network traffic, so it is not one of the network uses in ADR 0006. Each tick refreshes the panel, and a range change queries the history. A click outside the panel, Esc, or a second click on the same indicator closes it. Hovering shows only the system tooltip.
3. **Settings.** The settings process writes through `vt_settings_update`, which validates and writes atomically. It then posts `Vitalis.SettingsChanged`. The resident process reloads the settings, lays out the indicators again and adds, removes or reorders icons.
4. **History.** Completed buckets stay in memory and are written in place every 5 minutes, on pause and on exit. A bucket counts only when its slot stamp matches, so a torn write reads as a gap and never as wrong data.
5. **Optional network.** The core decides when a request is due and builds its URL. The shell performs HTTPS off the UI thread and passes back the status and body. The core parses and validates the result. It keeps no cache window: each user-initiated check is sent (owner decision, recorded 2026-12-07).

## Constraints

- No administrator rights by default, no kernel driver and no service (FR-032). The optional elevated mode (ADR 0010) is the one exception, and the user turns it on.
- Network use only for the update check and latency (ICMP). Each use has an ADR; latency is off by default.
- Open-source dependencies only, with license and provenance recorded in `licenses/`.
- The core is called from one thread per handle.
- History is bounded by construction: about 33 KiB per series on disk.
- No fixed resource budget is set. Lightness is the minimum possible, and each result is measured against a recorded baseline.
- On Windows, in tray mode, each indicator is one square tray icon, and the system decides the icon size.
- Hardware and resource results are recorded only after a run, per platform.

## Implementation notes

Status 2026-12-08. Released as v0.1.0 on 2026-12-08 with the macOS zip. The Windows zip was attached to the same release on 2026-12-09. Built: the shared core and the C ABI (`crates/`, `include/`), the Windows resident app and the WinUI 3 settings app (`native/windows/`), the Windows packaging and the CI native job. Implemented on a Mac (2026-12-07), with the automated checks passing there: the macOS samplers, the macOS app (`native/macos/`) and its packaging. Their hands-on checks are done and recorded as Pass. These notes state what the code does. Hardware and resource results are in `specs/archived/vitalis-system-monitor/validation/`. Version 0.1.1 is prepared on 2026-12-10 (row charts and background history; core and macOS built and checked on a Mac). Its Windows shell is implemented, includes the taskbar mode, and was built on a Windows PC on 2026-12-10 (`specs/archived/popup-history-storage/plan.md`, Phase 7). The hands-on checks of version 0.1.1 are done on both platforms, as reported by the owner on 2026-12-11. The records in `specs/archived/popup-history-storage/validation/` still list their rows as recorded, some of them Partial or Not run, and no measured value is recorded for the rest. The release is not tagged or published yet.

### Processes and IPC (Windows)

- `Vitalis.exe` has one message window, of class `Vitalis.Resident`, guarded by the mutex `Local\Vitalis.Resident`. It also has a hidden window of class `Vitalis.TrayMenuHost`, which receives the commands and the state of the tray menu thread. A second start posts `Vitalis.OpenSettings` to the `Vitalis.Resident` window and exits. Each panel is a `Vitalis.Panel` window, created when the panel opens and destroyed when it closes.
- `VitalisSettings.exe` has its own single-instance mutex, `Local\Vitalis.Settings`. It is unpackaged and self-contained, pinned to Windows App SDK 2.5.1 and C++/WinRT 3.0.260818.1. `Vitalis.exe` references the same Windows App SDK 2.5.1 runtime, self-contained, for its tray menu, so the resident process loads XAML from the first right click on. The settings process is the only one that hosts the settings window.
- The settings messages are registered once per process in `Platform/SettingsIpc`: `Vitalis.SettingsChanged` (to the resident window), `Vitalis.CapabilitiesChanged` (broadcast to top-level windows) and `Vitalis.OpenSettings` (wParam is the settings page index). `Vitalis.PanelA11yRequest` is a fourth registered message, used inside the resident process to carry UI Automation requests to a panel window.
- Both executables ask Windows for the integrated (power-saving) GPU through the per-app preference in `HKCU\Software\Microsoft\DirectX\UserGpuPreferences`, which the installer also writes and which an existing entry never overwrites (ADR 0001 amendment, 2026-12-07).

### C ABI

- The header declares 20 exported functions, and `ffi.rs` exports the same 20. The header contract test checks them.
- The weather exports were removed before any release, so neither the header nor `ffi.rs` has them.
- Frame flag bit 1 held `VT_FRAME_WEATHER_DUE` before the weather removal. It is reserved and never set.
- `VtReading` is 64 bytes, with `long_text[20]` (ADR 0004 amendment).

### UI Automation (Windows)

- The panel root provider (`Panels/PanelAccessibility`) is created at the first `WM_GETOBJECT` for the UI Automation root object. While no client asks, no provider exists.
- Its content comes from the pure model `Platform/PanelA11yModel` (`PanelA11yBuilder`), which `tests.exe` checks without a window. The model builds the accessible items and the chart summary, and a fingerprint of them.
- Events are raised only while a client listens (`UiaClientsAreListening`). A change of the structure (the number or the roles of the items) is raised at once. A change of text alone is throttled to one event per 5 s (`kA11yTextIntervalMs`), and a change held back by the interval is raised later.

### Panel geometry (Windows)

`Platform/PanelSizing` holds the pure functions of a panel: the width in DIP (340, from the design), the conversion of DIP to pixels at a DPI, the rounding of the height, the taskbar edge from the monitor and work-area rectangles, and `PlacePanel`, which places the panel beside the icon on the side away from the taskbar. `tests.exe` checks them without a display.

### Tray icons and settings (Windows)

- The resident app reads the "crisp icon" setting from `settings.json` at start and after a settings change, and passes it to `TrayHost::SetCrispIcon`.
- In crisp mode at 16 px, a network icon whose text the pixel tables cover is drawn whole by the pixel master: the arrow and `DN` or `UP` come from `DrawNetLabel16`, and the value from `DrawNetNumber16`. Other network icons use vector drawing. This extends the amendment to decision 7 in `specs/archived/vitalis-system-monitor/architecture.md`.
- The network icon proportions in `native/windows/Platform/TrayRenderer.cpp` (arrow, label and number rows) match the amendment to decision 7.

### Tray context menu (Windows)

The right-click menu of an indicator, and of the taskbar widget, is the WinUI 3 window of telaviva-oled, inside `Vitalis.exe` (ADR 0008, amendment of 2026-12-27). It has Settings, About, a divider and Quit, with line icons and the system backdrop. Nothing XAML exists until the first right click (or the diagnostic `--debug-open-menu` start). That click starts the menu thread, a single-threaded apartment that runs the XAML application (`Host/TrayMenuHost.cpp`, `MenuApp.xaml.cpp`). The window is then kept, hidden, until the process exits. Its commands return to the main thread as a message posted to `Vitalis.TrayMenuHost`. The placement is the pure `Platform/TrayMenuPlacement`, which `tests.exe` checks. The Direct2D window of the 2026-12-06 amendment, with its own UI Automation provider, is gone. The accessible names of the rows come from the XAML controls.

### Taskbar widget (Windows)

The taskbar mode is designed in [ADR 0021](adr/0021-windows-taskbar-widget.md) and [ADR 0022](adr/0022-taskbar-probe-thread.md), and specified in `specs/archived/taskbar-widget/`. Its hardware records are in `specs/archived/taskbar-widget/validation/`.

The mode is chosen by the `display_mode` setting (`taskbar` by default, or `tray`). The side of the taskbar for the widget is chosen by the `taskbar_position` setting (`right` by default, or `left`). Taskbar mode needs Windows 11; on Windows 10 the tray icons show and the stored `display_mode` is kept. In taskbar mode the resident process has these parts:

- **Widget window.** `TaskbarWidgetWindow` is one layered, topmost, no-activate window (`WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE`), created topmost and owned by the taskbar window, so that it stays above the taskbar and the Start menu (ADR 0021, amendment of 2026-12-11). It draws with software Direct2D (`ID2D1DCRenderTarget`) into a 32-bit premultiplied DIB and presents it with `UpdateLayeredWindow`. The fade and the slide use that same call, so an animation does not redraw the content.
- **Watcher.** `TaskbarWatcher` runs on the UI thread. It registers a callback-only appbar (`ABM_NEW`, never `ABM_SETPOS`, so no work area is reserved) for the taskbar notifications, and reads the taskbar rectangle, the edge and the auto-hide state. It also installs out-of-context WinEvent hooks for the location and reorder events of `Shell_TrayWnd` and for foreground changes. These are window event hooks, not input hooks. Nothing polls the taskbar.
- **Probe.** `TaskbarProbe` is the one extra thread of the mode. It initializes COM as MTA, uses UI Automation with 500 ms timeouts, and reads only the taskbar elements it needs, found by class name and automation id, never by their localized names. It debounces the change events and posts a `ProbeSnapshot` (status, rectangles, the Widgets rectangle, the alignment and sequence number) to the message window. It never calls the core. It also reads the Explorer registry values `TaskbarAl` and `TaskbarDa` (read only) and waits for their change on this same thread, with no new thread and no timer. It starts when taskbar mode starts and is joined when the mode stops.
- **Models.** The pure parts live in `Platform/`, without window code: `WidgetLayout`, `WidgetRenderer`, `WidgetSeries`, `WidgetStyles`, `TaskbarPalette`, `TaskbarGeometry`, `FullscreenRule`, `WidgetAnimation` and `TaskbarProbeModel`.
- **Layout.** In taskbar mode `Layout::build` gives each slot its `style_macos` value, so the shell draws the macOS styles. In tray mode the layout is as before, with `style_windows`.
- **Position.** `left` puts the widget before the Start button, after the Windows Widgets button when that button is on. `right` puts it next to the notification area, ending before the Widgets button when that button is there. On a vertical taskbar, `left` is the top end and `right` the bottom end. The card is disabled in tray mode and on a left-aligned taskbar, and the stored value is kept. On a left-aligned taskbar, the widget stays at the right.
- **Fallback.** If the widget cannot be created, the per-indicator tray icons show until Vitalis starts again, and the stored `display_mode` does not change. While the widget is unavailable for another reason, or while no item fits, `TrayHost` shows one application icon. Apart from these cases, per-indicator tray icons do not show in taskbar mode, except while the widget is hidden for full screen: then they show as in tray mode, and the stored `display_mode` does not change ([ADR 0021](adr/0021-windows-taskbar-widget.md), amendment of 2026-12-11).

In tray mode none of this exists: no widget window, appbar registration, hook, probe thread, animation timer or taskbar model is created (FR-002, SC-008).

Open item, recorded in ADR 0021: keyboard-only navigation is not offered.

### Popup transition

On macOS, `PopoverController` creates one `NSPopover` per opening and keeps a closing one, with its content, until `popoverDidClose`. The session counts the popover as closed at `popoverWillClose`, so the extra readings stop when the transition starts. The pure rule `PopoverMotion` and the state machine decide which closes are animated, and Reduce Motion turns all of them off.

On Windows the panel window is layered, and a 16 ms timer that exists only during a fade sets its opacity from the pure model `Platform/PanelFade`: 150 ms in, 100 ms out. `App::ClosePanel` closes the panel's state at once; a window that is fading out is a picture only and destroys itself at the end. `ClientAreaAnimationEnabled()` (`Platform/SystemMotion`), the system's animation effects setting, turns both fades off ([ADR 0023](adr/0023-popup-open-close-transition.md)).

### Elevated mode (Windows, optional)

The optional elevated mode (ADR 0010) makes Vitalis run elevated only when the user turns it on, for the per-process network list (ADR 0009). The state is the Task Scheduler task `\Vitalis\Vitalis`, read through `Platform/ElevatedMode` when the settings page opens and once at start. Turning the mode on or off runs `Vitalis.exe --elevated-task enable|disable` elevated once; that helper registers or deletes the task, quits the running resident through the `Vitalis.Quit` message (it leaves a running settings process alone, because the settings window starts the helper), and starts the copy that the mode needs. The decisions that keep the elevated copy safe are in `Platform/ElevatedTask` (the start decision, the single-instance rule and the helper flows, all tested with fakes): the resident's message window allows the settings messages through UIPI, the single-instance mutex can be seen by the user's unelevated processes, and the settings window is started with the token of the shell (ADR 0010, amendment 2026-12-07) so that it never runs elevated.

### Latency and frame rate (Windows, optional)

- The latency worker (`crates/vitalis-sensors/src/windows/latency.rs`) sends one echo every 10 s, with a 32-byte payload and a 1 s timeout. From the third failed probe on, each further failure doubles the interval, up to 60 s, and one reply resets it. Disabling sets a stop flag and returns at once. Dropping the probe waits for the worker for at most 2 s and then detaches it. Latency does not use the HTTPS flow of Data Flows item 5. The host name lookup and its rules are in the ADR 0006 amendments.
- The frame-rate session (`crates/vitalis-sensors/src/windows/fps_etw.rs`) is the real-time ETW session `Vitalis-FPS` on `Microsoft-Windows-DxgKrnl`. It exists only between enabling and disabling. Disabling stops the session on the calling thread and joins the consumer thread.

### Packaging and CI (Windows)

- `scripts/build-windows.ps1` runs MSBuild on `native/windows/Vitalis.sln` (targets `Vitalis`, `VitalisSettings` and `Tests`), then `packaging/windows/build-app.ps1`, then `tests.exe`. The `BuildRustCore` target runs `tools/windows/build-rust.ps1`, so cargo builds the core inside MSBuild.
- `packaging/windows/build-app.ps1` packages the last build without running MSBuild. It writes `dist/Vitalis`, removes the Windows App SDK files that Vitalis never loads (an explicit list), and writes the release zip with its `.sha256` file; `-NoZip` skips both. `scripts/build-windows.ps1` runs it after MSBuild, so one command writes the package and runs the tests. The zip is deterministic: entries are sorted ordinally, the timestamps are fixed, and `Install-Vitalis.ps1` and `Uninstall-Vitalis.ps1` sit at its root.
- `Install-Vitalis.ps1` and `Uninstall-Vitalis.ps1` install per user. `Test-InstallRoundTrip.ps1` runs the install and the uninstall in scratch folders and a scratch registry key.
- macOS: `packaging/macos/build-app.sh` builds the app with `scripts/build-macos.sh`, signs it ad-hoc and writes `Vitalis-<version>-macos-arm64.zip` with its `.sha256` file. `packaging/macos/smoke-test.sh` starts the unpacked app once. The zip is not notarized. `.github/workflows/macos.yml` uploads the zip as a workflow artifact only. The GitHub Release asset is attached outside CI.
- `.github/workflows/windows.yml` (windows-2022) has two jobs. `rust` runs the format check, clippy with `-D warnings` and the workspace tests. `native` runs `build-windows.ps1` (build, package and tests), two round trips of `Test-InstallRoundTrip.ps1`, and uploads the zip and its `.sha256`. `.github/workflows/macos.yml` ("macOS checks") runs on the `macos-15` runner with two jobs: `rust` runs the Rust gates, and `native` runs the app tests, builds the release zip and runs its smoke test. GitHub retired the `macos-14` runner image, so the workflow moved to `macos-15`.

### Generators and tools

- `tools/gen-tokens` writes `native/windows/Platform/Tokens.h` and `native/macos/Vitalis/Tokens.swift` from `design/vitalis-design-system/tokens.json`.
- `tools/gen-assets` writes `native/windows/Platform/PixelMasterData.h`. Its inputs are `design/vitalis-design-system/assets/Tray/digits-3x5.json` and `tools/gen-assets/data/net-glyphs.json`, which holds the 4 × 7 digits, the letters and the arrows of the network icon and must carry a provenance note.
- Both generators are build-time tools and are not shipped.
- `tools/windows/` holds `build-rust.ps1`, `resw-to-rc.ps1`, `measure-idle.ps1`, `accuracy-check.ps1`, `update-golden.ps1`, `run-vitalis-idle.ps1`, and the checks in `tools/windows/validate/` (`run-optional-cost.ps1`, `run-panel-check.ps1`, `walk-uia.ps1`). The plan's `check-dll-exports.ps1` was not created, because no DLL is produced.

### Source layout differences from the plan

- There is no `Panels/PanelLayouts`. Each module has its own panel content class (`Panels/CpuPanelContent`, `GpuPanelContent`, `MemoryPanelContent`, `DiskPanelContent`, `NetworkPanelContent`, `TemperaturePanelContent`), built by `PanelContentFactory` on the shared base `ModulePanelContent`.
- The strings are one `.resw` file per area and language (for example `Settings.Indicators.resw` and `Panels.Gpu.resw`), plus `Resources.resw`, not one file per language.
- `Host/` holds `App`, `CoreBridge`, `MessageWindow`, `TrayHost`, `PowerEvents` and `TrayMenuHost`, which runs the menu thread of ADR 0008 (amendment of 2026-12-27). The menu window is `Vitalis/TrayMenuWindow.xaml`, with `MenuApp.xaml`.
- `Platform/` also holds units the plan does not list, among them `PanelSizing`, `PanelA11yModel`, `GpuPanelModel`, `ChartGeometry`, `ChartReadout`, `RangeSelection`, `ProcessRows`, `WindowSizing`, `Win32Efficiency` and `UpdateChecker`.
- `crates/vitalis-core/src/` also has `engine.rs` and `panel.rs`. `panel.rs` ranks the processes of a panel and keeps `process_rows` of them on both systems (1 to 50; default 4 on Windows and 10 on macOS).

### ADR index

- 0001: Two-process Windows shell with Win32 Direct2D panels (Accepted; amended 2026-12-06, 2026-12-07, 2026-12-10 and 2026-12-27).
- 0002: Platform samplers in a separate Rust crate (Accepted).
- 0003: The shell owns the clock and the core is synchronous (Accepted; amended 2026-12-07 and 2026-12-27).
- 0004: Binary hot path and JSON cold path in the C ABI (Accepted; amended 2026-12-05, 2026-12-07, 2026-12-08 and 2026-12-09).
- 0005: Persistent history in a fixed-size tiered round-robin file (Accepted; amended 2026-12-06 and 2026-12-09).
- 0006: Network use limited to the update check and the ICMP latency probe (Accepted; amended 2026-12-06).
- 0007: Private IOReport and IOHIDEventSystemClient APIs for macOS readings (Proposed since 2026-12-07; macOS readings implemented; hands-on checks done and recorded as Pass).
- 0008: Tray context menu, first a native menu with the undocumented dark-mode opt-in, then a custom drawn Direct2D window, then the WinUI 3 window of telaviva-oled (Accepted; amended 2026-12-06, 2026-12-07 and 2026-12-27).
- 0009: Per-process network usage from ETW, only while the Network panel is open and only elevated (Accepted).
- 0010: Optional elevated mode, a logon task with highest privileges (Accepted).
- 0011: Platform-free Rust core behind a C ABI, with thin native shells per platform, built for minimum CPU and memory (Accepted, 2026-12-07; amended 2026-12-08, 2026-12-10 and 2026-12-27).
- 0012: XcodeGen generates the macOS Xcode project from `native/macos/project.yml`, and the generated project is committed (Accepted, 2026-12-07).
- 0013: Solid-state disk health from the public NVMe SMART plug-in of IOKit, for the macOS Disk panel (Proposed since 2026-12-08; amended 2026-12-08).
- 0014: Draw the macOS menu bar items into a layer (Accepted, 2026-12-08).
- 0015: Network rates in bits per second, a fourth unit with lowercase tray letters (Accepted, 2026-12-08; amended 2026-12-08).
- 0016: Panel scrolling (Accepted, 2026-12-08).
- 0017: Read the health and the temperature of the Windows disks through the storage IOCTL (Accepted, 2026-12-08; amended 2026-12-08).
- 0018: Windows hardware sensors in two tiers, the second through the bundled read-only PawnIO driver (Accepted, 2026-12-08).
- 0019: Background history of panel readings (Proposed, 2026-12-09).
- 0020: Floating row history charts in non-activating windows (Proposed, 2026-12-09).
- 0021: Show the indicators on the Windows 11 taskbar in one layered window, as a mode (Proposed, 2026-12-10; amended 2026-12-11 and 2026-12-27).
- 0022: Read the taskbar space through a UI Automation probe thread, alive only in taskbar mode (Proposed, 2026-12-10; amended 2026-12-21 and 2026-12-27).
- 0023: Open and close the popup with a short transition (Proposed, 2026-12-24; amended 2026-12-26).

## CodeAdvisor Conventions

- `language: en-US`
- `docs_location: root`
- `adr_policy: full`
- `branch_template: <kebab-slug>`
- `commit_types: feat, bug, hotfix, chore`
- `sonarqube_mode: none`
- `platform_scope: shared core + Windows + macOS phases`

Documentation and commit messages are en-US. Permanent decision records live in `adr/`, named `NNNN-slug.md`, and a changed decision gets an `## Amendment` section in its ADR. Feature specifications stay under `specs/<slug>/` and are archived when a feature is finalized. Branches are plain kebab-case slugs. Shared core work is planned in the shared phases, and each platform phase runs on its own machine.

## vitalis-system-monitor — 2026-12-07

Windows is built. macOS is implemented (phases M1 to M3), and its hands-on checks are done and recorded as Pass. The final shape of the feature:

- **Core.** `crates/vitalis-core` holds the platform-free logic and exports the C ABI in `include/vitalis_core.h`. It returns codes and numbers, not display text, and starts no thread.
- **Samplers.** `crates/vitalis-sensors` holds the `Sampler` trait, the Windows samplers, the macOS samplers and a fake sampler for tests. The macOS samplers are implemented; their hands-on checks are done and recorded as Pass.
- **Tick.** The shell owns the clock and calls `vt_tick`. The planner decides what each tick reads, and a disabled indicator is not sampled.
- **Windows shell.** `Vitalis.exe` is the resident Win32 process, with tray icons and click-opened Direct2D panels. It loads XAML only for its tray context menu, from the first right click (ADR 0008, amendment of 2026-12-27). `VitalisSettings.exe` is the WinUI 3 settings window and runs only while it is open. A settings process that outlived its window is closed by Quit in the tray menu. The settings process writes `settings.json` through the core.
- **Files.** `settings.json`, `state.json`, `capabilities.json` and `history.vtr` (a fixed-size round-robin file, no database) live under `%LOCALAPPDATA%\Vitalis\`.
- **Network.** Only the update check and the ICMP latency probe, each with an ADR (ADR 0006).
- **Elevation.** None by default. The optional elevated mode (ADR 0010) runs Vitalis elevated only for the per-process network list (ADR 0009).
- **macOS.** One Swift and AppKit process is implemented for phases M1 to M3, built on a Mac on 2026-12-07. Its hands-on checks are done and recorded as Pass.
- **Sources.** The archived spec files are in `specs/archived/vitalis-system-monitor/`: `spec.md`, `architecture.md`, `contracts.md`, `plan.md` and `validation/`. The decision record is [ADR 0011](adr/0011-vitalis-system-monitor.md). The review is `specs/codereview/codereview-vitalis-system-monitor.md`.
- **Count.** There are 15 ADRs, 0001 to 0015. 13 are Accepted, and 2 are Proposed: ADR 0007 and ADR 0013.

## windows-popup-visual-parity — 2026-12-08

Implemented on Windows. The hands-on checks are done and recorded as Pass in its validation record. The final shape of the feature:

- **Panel scrolling.** A Windows panel taller than the work area scrolls its body with the native system scroll bar on the panel window (`WS_VSCROLL`), the wheel and the keyboard. The scroll arithmetic is the pure `Platform/ScrollModel`, and UI Automation exposes the scroll state ([ADR 0016](adr/0016-panel-scrolling.md)).
- **Disk list.** The Disk panel shows three disks at a time in a card of fixed height, and a child scroll bar scrolls the rest.
- **Listed processes.** A "Listed processes" setting (1 to 50; default 4 on Windows and 10 on macOS) sets the rows that each process panel lists, and the sampler reads them only while a panel is open. Process rows without a known rate are listed last, with `—` as the value.
- **Disk health.** The Disk panel shows a Health row for an NVMe disk that reports its health log, read through the storage IOCTL with no elevation and no driver. The health is read at most every ten minutes and the system disk temperature on every sample, only while the panel is open ([ADR 0017](adr/0017-windows-disk-health.md)).
- **Network in bit/s.** The Network panel follows the network unit of the visible download indicator, or of the upload one when download is hidden, so bit/s reads in decimal steps (`kbit/s`, `Mbit/s`) and the byte units keep their binary texts ([ADR 0015](adr/0015-network-rates-in-bits.md), amendment of 2026-12-08).
- **Header.** The hero value takes the colour of its state, and the state line is no longer drawn under it; the state word stays in the accessible name and in the tray tooltip. The Network hero is the sum of download and upload, with the download as the fallback.
- **Panel content.** The Temperature panel lists zones hottest first, and the CPU panel shows its temperature as a row of the numbers card, not in the subtitle. Above 32 logical processors the CPU rings shrink so that the block stays within four rows ([ADR 0016](adr/0016-panel-scrolling.md)).
- **Settings.** A second start of Settings restores a minimized window and brings it to the front through `ForceForeground` (`Platform/SettingsActivation`), and the Indicators preview of a disk uses the real used share of the monitored volume.
- **Sources.** The archived spec files are in `specs/archived/windows-popup-visual-parity/`: [spec.md](specs/archived/windows-popup-visual-parity/spec.md), [architecture.md](specs/archived/windows-popup-visual-parity/architecture.md), [plan.md](specs/archived/windows-popup-visual-parity/plan.md) and `validation/`. The decision records are [ADR 0015](adr/0015-network-rates-in-bits.md), [ADR 0016](adr/0016-panel-scrolling.md) and [ADR 0017](adr/0017-windows-disk-health.md).

## windows-temperature-fans-power — 2026-12-08

Implemented on Windows. The hardware checks are done and recorded as Pass in the validation records. The final shape of the feature, in two tiers ([ADR 0018](adr/0018-windows-hardware-sensors.md)):

- **Tier A.** Tier A runs for every user, with no driver and no elevation: processor package and core power from the Energy Meter counters, NVIDIA board power from NVML, GPU fan speed from D3DKMT, the temperature of each NVMe disk, and the battery discharge rate on a laptop. NVML is loaded at run time from `System32` and is never shipped.
- **Tier B.** Tier B reads the processor temperature, the CCD and memory module temperatures, the board temperatures and fans, and RAPL power where the Energy Meter lists no channel, through the read-only PawnIO driver, but only while the process is elevated and the plan asks for the reading. HVCI and the vulnerable-driver blocklist can refuse PawnIO, which the sensors report as `driver_blocked`, and anti-cheat systems such as FACEIT block it; Tier A is unaffected.
- **PawnIO.** The PawnIO 2.2.0 installer and its signed modules ship in `native/windows/third_party/pawnio/` and in the app folder `pawnio\`, pinned by SHA-256, and each module's hash is checked again before it loads. Vitalis never ships a driver of its own, never widens the device ACL, and never writes an MSR, a fan-control register or a limit (ADR 0018).
- **Elevation.** This amends the Elevation bullet above: the elevated mode ([ADR 0010](adr/0010-optional-elevated-mode.md)) now also runs for the Tier B sensors, and turning it on first installs the bundled PawnIO when it is missing or older than 2.2.0. A failed install does not fail the mode and leaves the sensors at `driver_missing`, and turning the mode off keeps the driver.
- **Installer.** `build-app.ps1` checks the PawnIO hashes and copies the files into `pawnio\`, and `Install-Vitalis.ps1` lists them as required files. The elevated helper checks the installer's SHA-256 and Authenticode signature before it runs it, and `Uninstall-Vitalis.ps1` removes PawnIO only when the marker `PawnIOInstalledByVitalis` says that Vitalis installed it.
- **Sampler.** `vitalis-sensors` gains `ZoneKind`, the processor temperature `cpu_c`, the per-disk readings `disk_temps`, and the Windows modules `energy`, `nvml`, `battery_rate` and `pawnio/`. The per-tick structs of the C ABI do not change: the new data travels as panel and capabilities JSON.
- **Core.** `crates/vitalis-core` lists the temperature zones hottest first, each with a kind (`cpu`, `cpu_die`, `board`, `memory`, `acpi` or `other`), and takes `tmp` from the processor temperature when one exists. It adds `power_total`, the sum of the measured package, memory and GPU board power, marked `"sum": true`, a `temp_text` for each disk, and a `sensors` object in `capabilities.json` with a status code for the processor, board and memory temperature sources.
- **Planner.** The planner bits THERMAL, FANS, MEM_TEMP and ENERGY open each new source on the first tick that asks for it and close it on the first tick that does not, and a failed open stays unavailable until release. The Temperature panel asks for all four, and the tray `tmp` asks for THERMAL only.
- **Shell panels.** The Windows Temperature panel follows the macOS layout (a hero, a history card, a zone list of 14 rows and then a scroll, a Fans card of 4 rows and a Power card of 8 rows), and the Fans and Power cards appear only when they have data. Its rows come from the panel JSON by key prefix (`zone_`, `fan_`, `power_`), and the CPU, Disk and GPU panels gain their power, temperature and fan rows.
- **Sensor names.** `Platform/SensorNames` maps raw ids such as `ite:<chip>:temp<i>`, `amd:ccd<i>` and `spd:<addr>` to labels in both languages, and the raw id stays as secondary text.
- **Settings.** The General page shows the sensor driver state (installed, missing or not supported) near the elevated-mode switch, and the switch text says that turning the mode on also installs the driver. The switch compares the task owner by SID, so it shows on while the mode is on (BUG-001).
- **Licences.** `licenses/` records PawnIO (GPL-2.0-or-later with its IOCTL-interface exception), the PawnIO modules (LGPL-2.1-or-later) and NVML, which is loaded from the display driver and not shipped.
- **Sources.** The archived spec files are in `specs/archived/windows-temperature-fans-power/`: [spec.md](specs/archived/windows-temperature-fans-power/spec.md), [architecture.md](specs/archived/windows-temperature-fans-power/architecture.md), [contracts.md](specs/archived/windows-temperature-fans-power/contracts.md), [plan.md](specs/archived/windows-temperature-fans-power/plan.md) and `validation/`. The decision records are [ADR 0018](adr/0018-windows-hardware-sensors.md), the amendment of [ADR 0010](adr/0010-optional-elevated-mode.md) and [ADR 0017](adr/0017-windows-disk-health.md) for the disk temperature.

## network-unit-bit-per-second — 2026-12-08

Implemented in the core, the Windows shell and the macOS shell. The Rust, generator and macOS checks passed on the Mac. The macOS and Windows hands-on checks are done and recorded as Pass. The Windows build and the native tests are done.

- **Unit.** `bit` is a fourth tray unit of `net.down` and `net.up`, stored as `"unit": "bit"` in `settings.json`. An absent member still means automatic, and an existing `settings.json` keeps its unit ([ADR 0015](adr/0015-network-rates-in-bits.md)).
- **Default.** A missing `settings.json` and Restore default give bit/s for the two network indicators. There is no schema bump and no migration.
- **Scale and letters.** bit/s is decimal (`kbit/s`, `Mbit/s`, `Gbit/s`, `Tbit/s`) and its tray letters are lowercase (`k`, `m`, `g`, `t`), so `12m` is 12 Mbit/s and `12M` is 12 MiB/s. Byte units keep their binary steps. The core writes the letter in `unit_letter`, and `tools/gen-assets` generates the lowercase glyphs of the Windows pixel font.
- **ABI.** No struct, size or field offset changes, so the C ABI is unchanged. The Network panel follows the unit of the visible download indicator, as the windows-popup-visual-parity section above describes.
- **Sources.** The archived plan is [plan.md](specs/archived/network-unit-bit-per-second/plan.md). The decision record is [ADR 0015](adr/0015-network-rates-in-bits.md).

## optimize-macos-menu-bar-cpu — 2026-12-08

Implemented on the Mac. Its measurements are in the validation runs, not a Pass or Fail record. The hands-on checks of the layer presentation are done and recorded as Pass.

- **Drawing.** Each menu bar item is drawn into a `CALayer` sublayer of its `NSStatusBarButton`, and the layer's contents is a `CGImage`. On the tick path `button.image` is never assigned, so AppKit draws no button cell and makes no replicant snapshot. The only image ever assigned is a 10 pt probe that measures the button's padding and is cleared at once ([ADR 0014](adr/0014-macos-menu-bar-layer-presentation.md)).
- **Ink.** Every item, normal or alert, uses the `tray-ink` palette of its button's effective appearance, so no item is a template image. Each item is drawn at the backing scale of its button and again when that scale changes, and the cache key includes the scale and the appearance. The design package changes its macOS icon rule to match; Windows is unchanged.
- **Two displays.** When two displays have separate menu bars, the renderer also marks the button as needing display after its layer changes, because AppKit keeps a copy of each item on the other menu bar (ADR 0014, amendment of 2026-12-08).
- **Disk history.** The disk chart's history is queried at most once per 2 s bar (a 60 s range with 30 bars). The saving applies when the tick is shorter than a bar, such as a 1 s interval.
- **Die temperature.** While neither the Temperature panel nor the CPU panel is open, the die temperature reads only the three hottest sensor names on each tick, with a full pass at least every 30 s. While either panel is open, every tick is a full pass.
- **Sources.** The archived plan is [plan.md](specs/archived/optimize-macos-menu-bar-cpu/plan.md). The decision record is [ADR 0014](adr/0014-macos-menu-bar-layer-presentation.md). The hands-on checks are in [macos-checklist.md](specs/archived/vitalis-system-monitor/validation/macos-checklist.md).

## popup-history-storage — 2026-12-11

Implemented in the core, the macOS shell and the Windows shell. The automated checks of the core and the macOS shell passed on the Mac (2026-12-09). The automated checks of the Windows shell ran on the Windows development machine on 2026-12-10: the build was clean at warning level 4, and `tests.exe` ran with 19 known failures that also fail on the tree before this work. The hands-on checks are done on macOS and on Windows, as reported by the owner on 2026-12-11. The records in `specs/archived/popup-history-storage/validation/` still list their rows as recorded, some of them Partial or Not run, and no measured value is recorded for the rest. The final shape of the feature:

- **Planner and sampler.** `Planner::plan` returns `Plan { read, keep }`, and `Sampler::sample` takes both sets. For each monitored module (an indicator is visible, or hidden with `keep_history_hidden`) the planner adds that module's history sources to `keep` while its panel is closed, and to `read` when the background interval is due. The sources of the open panel stay in `read` on every tick. Process and text-only sources are never kept ([ADR 0019](adr/0019-background-history-of-panel-readings.md), [ADR 0002](adr/0002-rust-samplers-crate.md) amendment). A module that is neither visible nor kept causes no sampling, no timer and no history write.
- **Background interval.** The setting `history_interval_s` (whole seconds, 1 to 60, default 10) sets how often the background sources are read. The due check runs on the existing tick, with no new thread and no new timer. A series fed only by background reads holds its last value once per 10 s window for the interval plus 10 s, then shows a gap.
- **Series.** `catalog.rs` publishes the new series keys (frequency per core class, power, fans, zones, swap, latency, frame rate, GPU clock and power, disk temperature and others). The panel details JSON gains a `history` member on every numeric row, with the unit and one to four series keys. The history gate (`KeptHistory`) records a key only while the indicator that monitors it is visible or kept.
- **History file and reply.** The file format, the version and the 5-minute flush do not change. `write_batch` adds all new keys of a flush with one index rewrite, and `write_buckets` coalesces contiguous records ([ADR 0005](adr/0005-round-robin-history-file.md) amendment). The reply of `vt_history_query` gains `period_min` and `period_avg` per series, announced by bit 0 of the new `flags` header field, which both shells require ([ADR 0004](adr/0004-abi-binary-hot-path.md) amendment).
- **Clock per core class.** `CpuReading` gains `class_frequency_mhz`. The core stores `cpu.freq.p` and `cpu.freq.e` when two classes are reported and `cpu.freq` when one is. The Windows reading uses the `\Processor Information(*)\% Processor Performance` counter times each processor's `MaxMhz`. The macOS reading uses the IOReport performance-state channels mapped through `hw.perflevel*`.
- **Row charts.** A numeric row opens a floating chart beside the panel (`RowHoverGraph` of the design package) on hover or focus. On Windows it is the non-activating `RowGraphWindow`; on macOS it is a non-activating child `NSPanel` (`RowGraphPanel`) that hosts `RowGraphCard`. The hover state machine, the placement and the range state are pure code in `Platform/RowGraphRules` and `RowGraphRules.swift`. The chart has its own range, queries `vt_history_query` when it opens, on a range change and every 10 s, and never changes the panel's remembered range. The panel rules are unchanged: nothing closes a panel on a timer ([ADR 0020](adr/0020-floating-row-history-charts.md)).
- **Settings.** Both Settings apps offer 1, 2, 5, 10, 30 and 60 s for the background interval.
- **Cost.** Handles of the monitored sources stay open between reads. Each new series adds one fixed block of 33,696 bytes to the history file ([ADR 0005](adr/0005-round-robin-history-file.md)). The CPU, memory and wakeup cost is not measured yet.
- **Sources.** The archived spec files are in `specs/archived/popup-history-storage/`: [spec.md](specs/archived/popup-history-storage/spec.md), [architecture.md](specs/archived/popup-history-storage/architecture.md), [contracts.md](specs/archived/popup-history-storage/contracts.md), [plan.md](specs/archived/popup-history-storage/plan.md) and `validation/`. The decision records are [ADR 0019](adr/0019-background-history-of-panel-readings.md) and [ADR 0020](adr/0020-floating-row-history-charts.md).

## taskbar-widget — 2026-12-11

Implemented on Windows as a display mode. The drawing is compared with the macOS goldens in `rendering-parity.md`. The cost of the mode is not measured. The final shape of the feature:

- **Mode.** The core setting `display_mode` (`taskbar` by default, or `tray`) chooses how the Windows shell shows the indicators. macOS ignores it. In taskbar mode the layout `style` of each slot is its `style_macos`. Taskbar mode needs Windows build 22000 or later; below it a stored `taskbar` keeps the tray indicators and the stored value is not changed ([ADR 0021](adr/0021-windows-taskbar-widget.md)).
- **Widget window.** `TaskbarWidgetWindow` is one layered, topmost, non-activating popup window drawn into a DIB with software Direct2D and presented with `UpdateLayeredWindow`. It is owned by the taskbar window so that it stays above the taskbar and the Start menu. It takes no focus and no keyboard input.
- **Geometry.** `TaskbarWatcher` registers a callback-only appbar (no space is reserved) and installs four WinEvent hooks, only in taskbar mode. Pure `Platform` code does the rest: `WidgetLayout` (placement and drop order), `TaskbarGeometry`, `FullscreenRule`, `TaskbarPalette` (theme and accent) and `WidgetAnimation`.
- **Probe thread.** One UI Automation probe thread (`TaskbarProbe`) reads the rectangles of the Start button, the app buttons and the tray start, and posts a `ProbeSnapshot` to the UI thread. It never calls the core and never blocks the UI thread. It exists only in taskbar mode ([ADR 0022](adr/0022-taskbar-probe-thread.md)).
- **Drawing.** `WidgetRenderer` draws the five macOS styles (text stack, glyph, ring, area chart, mirrored chart) and the fused network item. `WidgetSeries` keeps a ring of 30 samples per item in the shell. A disk item in the mirrored style reads the core history once per 2 s.
- **Auto-hide and fullscreen.** On auto-hide the widget fades out in 100 ms when the taskbar starts to leave and fades in after the taskbar has been fully visible for 150 ms. A 32 ms watch timer exists only while the widget is on screen and the auto-hide taskbar is shown. The widget hides on the monitor of a full-screen app by the fullscreen rule.
- **Single application icon.** In taskbar mode, while the widget is unavailable or no item fits, one static application icon replaces the per-indicator tray icons. Both clicks open the tray context menu.
- **Settings.** The General page has a Display card (Tray icons or Taskbar), and the Indicators page lists the macOS styles that the widget draws. `crates/vitalis-core/tests/taskbar_styles_consistency.rs` checks the style list of the catalog against `Platform/WidgetStyles.h`.
- **Open points.** Two departures from the spec wait for the owner: the disk chart reads the history every 2 s, and keyboard-only navigation is not offered in this mode (ADR 0021, Consequences). Disabled means free: in tray mode there is no widget window, no hook, no appbar, no probe thread and no timer.
- **Sources.** The archived spec files are in `specs/archived/taskbar-widget/`: [spec.md](specs/archived/taskbar-widget/spec.md), [architecture.md](specs/archived/taskbar-widget/architecture.md), [contracts.md](specs/archived/taskbar-widget/contracts.md), [plan.md](specs/archived/taskbar-widget/plan.md) and `validation/`. The decision records are [ADR 0021](adr/0021-windows-taskbar-widget.md) and [ADR 0022](adr/0022-taskbar-probe-thread.md).

## taskbar-widget-stale-position-at-startup — 2026-12-21

A bug fix of the taskbar widget (Windows). At startup, and whenever task buttons or tray icons appeared, the widget kept its first position and covered them. The probe read the taskbar once, 100 ms after the last `StructureChanged` event, while the taskbar was still moving its elements, and the Windows 11 taskbar raises no `BoundingRectangle` event for that motion. The fix is implemented and its automated checks pass.

- **Settle readings.** Each probe reading caused by an event, a request or the thread start is followed by readings every 150 ms until two in a row give the same rectangles, at most 8 readings per run counting the first. The rule is the pure `ProbeSettle`, and the wait of the probe thread is the pure `ProbeWaitMs`, both in `Platform/TaskbarProbeModel.h` and unit tested. No timer runs while the taskbar is at rest.
- **Auto-hide show.** The host asks for a probe reading on every show of an auto-hide taskbar, because readings taken while it is hidden fail and are ignored.
- **Evidence.** The events and the hidden tree were observed with a .NET UI Automation client on the owner's PC (`specs/archived/taskbar-widget/validation/probe-events-2026-12-21.md`).
- **Sources.** The archived plan is [plan.md](specs/archived/taskbar-widget-stale-position-at-startup/plan.md). The decision record is the amendment of 2026-12-21 of [ADR 0022](adr/0022-taskbar-probe-thread.md).

## taskbar-widget-left-position — 2026-12-27

Taskbar mode is the default display mode and is no longer experimental. The widget can sit at the left or the right end of the taskbar. The amendments of 2026-12-27 of [ADR 0021](adr/0021-windows-taskbar-widget.md) and [ADR 0022](adr/0022-taskbar-probe-thread.md) cover these changes. The current description is in [Taskbar widget (Windows)](#taskbar-widget-windows).

- **Mode.** `display_mode` is `taskbar` by default, on a new installation and after the General reset. The load and update rules are in [`api.md`](api.md#taskbar-widget).
- **Position.** The `taskbar_position` setting is `right` by default, or `left`. Its load and update rules are in [`api.md`](api.md#taskbar-widget).
- **Probe.** The probe thread reads the Explorer registry values `TaskbarAl` and `TaskbarDa` (read only) and waits for their change, with no new thread and no timer. The probe snapshot carries the Widgets rectangle and the alignment.
- **Fallback.** If the widget cannot be created, the indicator tray icons show until Vitalis starts again, and the stored mode does not change.
- **No taskbar support.** Below Windows 11 the shell passes `taskbar_supported` `false` to `vt_create`, and the layout keeps the Windows chart styles.
- **Sources.** The archived spec files are in `specs/archived/taskbar-widget-left-position/`: [spec.md](specs/archived/taskbar-widget-left-position/spec.md), [architecture.md](specs/archived/taskbar-widget-left-position/architecture.md), [contracts.md](specs/archived/taskbar-widget-left-position/contracts.md), [plan.md](specs/archived/taskbar-widget-left-position/plan.md) and `validation/`.

## popup-open-transition — 2026-12-27

Implemented on macOS and on Windows, and the feature is finalized. The fade itself is described in [Popup transition](#popup-transition) above. What this feature changed in the architecture:

- **macOS popup.** It uses the system popover transition, with no custom effect. `NSPopover.animates` is true unless Reduce Motion is on. A close caused by pause, sleep, session inactive, layout change or quit is immediate (ADR 0023, Decisions 1 and 4).
- **Windows panel.** It fades in for 150 ms and out for 100 ms, in place, with no movement. The pure model `Platform/PanelFade` gives the opacity, and a 16 ms timer exists only during a fade (ADR 0023, Decision 5).
- **Animation effects off.** On Windows, `ClientAreaAnimationEnabled()` (`Platform/SystemMotion`) is read at each opening and closing, and a failed read means no transition. On macOS, Reduce Motion does the same. The popup then appears and leaves at once (ADR 0023, Decision 7).
- **Closing window.** A Windows panel that is fading out takes no input: it drops mouse, wheel, key and activation messages, and it lets clicks reach the window beneath (`WS_EX_TRANSPARENT`). It destroys itself at the end of the fade (ADR 0023, Decision 6).
- **Settings window.** On both platforms it has one size: it opens at 1100 x 800 (points on macOS, DIP on Windows), smaller only when the screen cannot hold it, with a minimum of 760 x 560 and no maximum (spec FR-015; feature architecture, Decision 8).

**Status.** From the validation records, [macOS](specs/archived/popup-open-transition/validation/macos.md) and [Windows](specs/archived/popup-open-transition/validation/windows.md):

- Checked on the Mac: the automated checks (`scripts/build-macos.sh --test` with no failure, and the release build) and the idle CPU of the menu bar app, with no growth seen in two runs. An on-screen run posted events to the popovers, not a real mouse or keyboard. Its rows passed, except the row chart closed by a click outside or by a second click, which was not determined.
- Checked on the Windows PC: gate R1 (the Direct2D picture, the rounded corners, the shadow and the scroll bars follow the window opacity), the build and `tests.exe` with no failure, `render-panels.ps1` and `render-settings-pages.ps1`, and the fade in scripted runs of a temporary build.
- Not checked: every hands-on row on both platforms, all Not run. On Windows: the opening time (SC-002), not determined and at risk; `run-panel-check.ps1` and the idle cost, not run. On macOS: wakeups and memory, not run (the idle CPU check is Partial).
- **Sources.** The archived spec files are in `specs/archived/popup-open-transition/`: [spec.md](specs/archived/popup-open-transition/spec.md), [architecture.md](specs/archived/popup-open-transition/architecture.md), [plan.md](specs/archived/popup-open-transition/plan.md) and `validation/`. The decision record is [ADR 0023](adr/0023-popup-open-close-transition.md).
