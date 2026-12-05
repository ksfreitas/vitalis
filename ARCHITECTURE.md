# Vitalis Architecture

## Summary

Vitalis is a planned lightweight system monitor for Windows 10 22H2, Windows 11 (x64) and macOS 14 or later on Apple Silicon. A Rust core owns the platform-free logic: settings, the metric catalog, thresholds and states, number formatting, history, daily totals and the logic of the optional network features. It also exports the C ABI. A sibling Rust crate owns the platform samplers. Each platform has a thin native shell that owns the clock, the operating-system surfaces, power and session events, and HTTP.

On Windows the always-running process is plain Win32 with Direct2D and no XAML. The WinUI 3 settings window runs in its own process, which exists only while the window is open. On macOS one Swift and AppKit process hosts the menu bar items, the popovers and a SwiftUI settings window.

This document summarizes the design. The full text, with alternatives and trade-offs, is in the feature folder:

- [spec.md](specs/vitalis-system-monitor/spec.md): user stories, functional requirements, success criteria and owner decisions.
- [architecture.md](specs/vitalis-system-monitor/architecture.md): the technical decisions, components, data flows and risks.
- [contracts.md](specs/vitalis-system-monitor/contracts.md): the C ABI, the JSON formats and the window messages.
- [plan.md](specs/vitalis-system-monitor/plan.md): the phased tasks. Shared phases S1 to S4, Windows phases W1 to W6, macOS phases M1 to M3 and Polish.

Implementation follows the plan. Nothing is verified on hardware until its validation record says so.

## Decisions

1. **Two processes on Windows.** `Vitalis.exe` is plain Win32 and never loads XAML; `VitalisSettings.exe` (WinUI 3) runs only while its window is open.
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

ADRs 0001 to 0007 (planned, plan tasks T009 to T013) record decisions 1, 3, 4, 5, 6, 12 and 13.

## Component Structure

- **Root `Cargo.toml`**: the workspace with `crates/vitalis-core`, `crates/vitalis-sensors` and two generators under `tools/`. The release profile favors size (`opt-level = "s"`, thin LTO, one codegen unit) and keeps `panic = "unwind"` so the ABI can catch panics.
- **`crates/vitalis-core`**: `settings`, `catalog`, `planner`, `state`, `format`, `frame`, `history/`, `totals`, `net/`, `capabilities`, `diagnostics` and `ffi`, which holds the exports. It builds as `rlib` and `staticlib` and contains no platform code.
- **`crates/vitalis-sensors`**: the `Sampler` trait and the reading structs, the `fake` sampler for tests, and `windows/` and `macos/` modules with one file per source.
- **`include/vitalis_core.h`**: the hand-written C ABI header.
- **`native/windows/Platform/`**: the UI-free static library (tray renderer, icon cache, efficiency controller, HTTP, paths, log, settings IPC and login item).
- **`native/windows/Vitalis/`**: the resident app, with `Host/` for the tray and message window and `Panels/` for the charts, layouts and accessibility.
- **`native/windows/VitalisSettings/`**: the WinUI 3 settings process, with General, Indicators, Disks, Optional and About pages.
- **`native/windows/Strings/`** and **`native/macos/`**: shell strings in pt-BR and en-US, and the macOS app (core bridge, status items, menu bar renderer, popovers and settings).
- **`tools/gen-tokens`** and **`tools/gen-assets`**: build-time generators from the design package. They are not shipped.
- **Other folders**: `adr/`, `licenses/`, `packaging/`, `scripts/`, `docs/`, `.github/workflows/` and `specs/`.

## Data Flows

1. **Tick.** The timer calls `vt_tick` with monotonic time, wall-clock time and the UTC offset. The planner selects the sources, the samplers read the counters, and the core computes rates, states, text, history buckets and day totals. The shell redraws only the readings marked as changed.
2. **Panel.** Hovering or focusing an indicator opens its panel at the icon. `vt_set_panel` enables the panel-only sources and turns EcoQoS off. Each tick refreshes the panel, and a range change queries the history. The panel closes 200 ms after the pointer leaves both the icon and the panel.
3. **Settings.** The settings process writes through `vt_settings_update`, which validates and writes atomically. It then posts `Vitalis.SettingsChanged`. The resident process reloads the settings, lays out the indicators again and adds, removes or reorders icons.
4. **History.** Completed buckets stay in memory and are written in place every 5 minutes, on pause and on exit. A bucket counts only when its slot stamp matches, so a torn write reads as a gap and never as wrong data.
5. **Optional network.** The core decides when a request is due and builds its URL. The shell performs HTTPS off the UI thread and passes back the status and body. The core parses, validates and caches the result.

## Constraints

- No administrator rights, no kernel driver and no service (FR-032).
- Network use only for the update check, latency (ICMP) and weather (Open-Meteo, including geocoding). Each use has an ADR, and the last two are off by default.
- Open-source dependencies only, with license and provenance recorded in `licenses/`.
- The core is called from one thread per handle.
- History is bounded by construction: about 34 KiB per series on disk and a few KiB resident.
- No fixed resource budget is set. Lightness is the minimum possible, and each result is measured against a recorded baseline.
- On Windows each indicator is one square tray icon, and the system decides the icon size.
- Hardware and resource results are recorded only after a run, per platform.

## CodeAdvisor Conventions

- `language: en-US`
- `docs_location: root`
- `adr_policy: full`
- `branch_template: <kebab-slug>`
- `commit_types: feat, bug, hotfix, chore`
- `sonarqube_mode: none`
- `platform_scope: shared core + Windows + macOS phases`

Documentation and commit messages are en-US. Permanent decision records live in `adr/`, named `NNNN-slug.md`, and a changed decision gets an `## Amendment` section in its ADR. Feature specifications stay under `specs/<slug>/` and are archived when a feature is finalized. Branches are plain kebab-case slugs. Shared core work is planned in the shared phases, and each platform phase runs on its own machine.
