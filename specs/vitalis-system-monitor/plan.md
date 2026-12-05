# Tasks: Vitalis, a lightweight system monitor for Windows and macOS

**Branch**: `vitalis-system-monitor` **Specs**: [spec.md](spec.md) **Architecture**: [architecture.md](architecture.md) **Contracts**: [contracts.md](contracts.md) **Status**: Not Started ⏳

## How this plan is split

The owner's phasing decision (spec, Decision 1) shapes the plan:

- **Shared phases (S1 to S4)** build the Rust core, the sampler trait and the C ABI. They run here and are checked on Windows and, through CI, on macOS.
- **Windows phases (W1 to W6)** run on this computer.
- **macOS phases (M1 to M3)** use the same plan later on a Mac. Each one ends with a **macOS checklist** that is executed on the Mac, not here. Until then every macOS item stays "Not run". `/codeadvisor-dev:implement` on this computer executes S and W phases only.
- **Polish (P)** is platform-neutral documentation; run it after W6 for the Windows release and refresh it after M3.

Tests come before the code they verify (the spec's success criteria and the telaviva-oled conventions require them). Each test task must fail first.

Task IDs are sequential. `[P]` marks tasks that touch different files with no ordering dependency on their neighbors. Story tags map to spec user stories (US-001 to US-013).

## Phase S1: Setup ⏳ (~4h)

- [ ] T001 Create `.gitignore` covering `target/`, `native/windows/build/`, `dist/`, `.vs/`, `*.user`, `.idea/`, `DerivedData/`, `xcuserdata/`, `*.corrupt`.
- [ ] T002 Create the root `Cargo.toml` workspace (members `crates/vitalis-core`, `crates/vitalis-sensors`, `tools/gen-tokens`, `tools/gen-assets`; `resolver = "2"`; `[workspace.package]` version `0.1.0`, edition 2021, rust-version 1.80 (needed for `std::mem::offset_of!` in the header contract test), license MIT; `[workspace.dependencies]` serde with derive, serde_json; `[profile.release]` `lto = "thin"`, `codegen-units = 1`, `panic = "unwind"`, `opt-level = "s"`).
- [ ] T003 [P] Create `crates/vitalis-core/Cargo.toml` (crate-type `rlib` and `staticlib`, depends on `vitalis-sensors`, serde, serde_json) and a `src/lib.rs` stub.
- [ ] T004 [P] Create `crates/vitalis-sensors/Cargo.toml` (target-specific deps: `windows-sys` with only the features the Windows samplers need, `libc` and `mach2` for macOS) and a `src/lib.rs` stub.
- [ ] T005 [P] Create `LICENSE` (MIT), a short `README.md` (what Vitalis is, platforms, build entry points) and `CHANGELOG.md` with an `## Unreleased` section.
- [ ] T006 [P] Create `AGENTS.md` adapted from `../telaviva-oled/AGENTS.md`: lightness first, the shared/Windows/macOS phasing rule for this feature, network only with an ADR, en-US docs and commits, pt-BR and en-US UI strings, open-source dependencies only, intended vs. implemented vs. verified claims.
- [ ] T007 [P] Create `ARCHITECTURE.md` summarizing `specs/vitalis-system-monitor/architecture.md` with a "CodeAdvisor Conventions" section (`language: en-US`, `docs_location: root`, `adr_policy: full`, `branch_template: <kebab-slug>`, `commit_types: feat, bug, hotfix, chore`, `sonarqube_mode: none`, `platform_scope: shared core + Windows + macOS phases`).
- [ ] T008 [P] Create `api.md` as the ABI reference skeleton pointing to `include/vitalis_core.h` and `specs/vitalis-system-monitor/contracts.md`.
- [ ] T009 [P] Write `adr/0001-two-process-windows-shell.md` and `adr/0002-rust-samplers-crate.md` (architecture Decisions 1 and 3) in the telaviva-oled ADR format.
- [ ] T010 [P] Write `adr/0003-shell-owned-clock.md` and `adr/0004-abi-binary-hot-path.md` (Decisions 4 and 6).
- [ ] T011 [P] Write `adr/0005-round-robin-history-file.md` (Decision 5, with the SQLite and redb comparison).
- [ ] T012 [P] Write `adr/0006-network-uses.md` (update check, Open-Meteo weather and geocoding, ICMP latency; Decision 12).
- [ ] T013 [P] Write `adr/0007-macos-private-sensor-apis.md` (IOReport and IOHIDEventSystemClient; Decision 13).
- [ ] T014 [P] Create `tools/gen-tokens` (Rust bin) that reads `design/vitalis-design-system/tokens.json` and writes `native/windows/Platform/Tokens.h` and `native/macos/Vitalis/Tokens.swift` (light and dark colors, type sizes, spacing, radii, icon sizes), with a test that the output is deterministic.
- [ ] T015 [P] Create `tools/gen-assets` (Rust bin with `resvg`) that writes `native/windows/Vitalis/Resources/Vitalis.ico` (16 to 256 px, small sizes from `vitalis-app-small.svg`), glyph alpha masks under `native/windows/Vitalis/Resources/glyphs/` and `native/windows/Platform/PixelMasterData.h` from `assets/Tray/digits-3x5.json`.
- [ ] T016 [P] Create `.github/workflows/windows.yml` (windows-2022, Rust job: `cargo fmt --all -- --check`, `cargo clippy --workspace --all-targets --locked -- -D warnings`, `cargo test --workspace --all-targets --locked`) and `.github/workflows/macos.yml` (macos-14, same Rust job).
- [ ] T017 [P] Create `licenses/README.md` listing every dependency and the design package assets with license and provenance.

**Checkpoint**: ✋ `cargo build` and `cargo test` pass on the empty workspace; both CI Rust jobs are green.

## Phase S2: Foundational core ⏳ (~14h)

⚠️ CRITICAL: blocks every phase below.

- [ ] T018 [P] Write unit tests in `crates/vitalis-core/src/catalog.rs` asserting the indicator table of contracts.md (ids, labels, modules, default visibility, default thresholds, allowed macOS styles per module) and the series keys.
- [ ] T019 Implement `crates/vitalis-core/src/catalog.rs` to pass T018.
- [ ] T020 [P] Write `crates/vitalis-core/tests/settings_migration.rs`: defaults, clamp on load (interval 1 to 10, thresholds, disk labels 1 to 4 characters), `crit >= warn` and the inverted battery rule, disk slots 0 to 7, unknown fields preserved on write, invalid JSON moved to `settings.json.corrupt`, rejected patch leaves the file unchanged, atomic write.
- [ ] T021 Implement `crates/vitalis-core/src/settings.rs` (serde models, `load`, `validate`, `clamp`, `store` via temp file and rename, `apply_patch` returning the typed error JSON of contracts.md) to pass T020; port the load and `.corrupt` pattern from `../telaviva-oled/crates/telaviva-core/src/settings.rs`.
- [ ] T022 [P] Write unit tests in `crates/vitalis-core/src/format.rs`: binary units and scaling, decimal and group separators (`,`/`.` and `.`/`,`), `%` without space, `79°`, two- and three-digit tray text, network unit letter `K`/`M`/`G` with the 999 rollover, `long_text` examples from the design README.
- [ ] T023 Implement `crates/vitalis-core/src/format.rs` to pass T022.
- [ ] T024 [P] Write unit tests in `crates/vitalis-core/src/state.rs`: normal, warning, critical at the thresholds, inverted battery (20/10), alert color off keeps the state code, unavailable and no-threshold modules.
- [ ] T025 Implement `crates/vitalis-core/src/state.rs` to pass T024.
- [ ] T026 Define the `Sampler` trait, the per-source reading structs (CPU, memory, disk, network, GPU, thermal, battery, processes, latency, frame rate) with optional fields and reason codes, and the `SourceSet` flags in `crates/vitalis-sensors/src/lib.rs`.
- [ ] T027 Implement `crates/vitalis-sensors/src/fake.rs`: a scripted sampler with deterministic sequences, device add and remove, counter wrap and reset, unavailable sources.
- [ ] T028 [P] Write `crates/vitalis-core/tests/planner_matrix.rs`: visible indicators select their sources; hidden ones select none; `keep_history_hidden` keeps value sources only; an open panel adds panel-only sources and processes; disabled optional readings select nothing; disk space at most once per minute.
- [ ] T029 Implement `crates/vitalis-core/src/planner.rs` to pass T028.
- [ ] T030 [P] Write unit tests in `crates/vitalis-core/src/frame.rs`: rates from counters with wrap or reset never negative, `changed` set only when text, state or columns change, five-sample columns normalized, `layout_revision` bumps on settings reload and capability change, GPU `busiest` vs. `per_gpu` mapping, disk slot mapping, `VT_FRAME_*` flags.
- [ ] T031 Implement `crates/vitalis-core/src/frame.rs` and the `Core` struct in `crates/vitalis-core/src/lib.rs` (settings, planner, sampler, frame, `tick`) to pass T030.
- [ ] T032 Implement `crates/vitalis-core/src/capabilities.rs` (probe results to the capabilities JSON of contracts.md) with unit tests.
- [ ] T033 [P] Implement `crates/vitalis-core/src/diagnostics.rs` (bounded ring, JSON-lines drain) and port `strict_json.rs` from telaviva-oled, with unit tests.
- [ ] T034 [P] Write `include/vitalis_core.h` exactly as in contracts.md (including `vt_take_first_run_hint`).
- [ ] T035 Write `crates/vitalis-core/tests/header_contract.rs` (typed function-pointer bindings, prototype table compared with the header text, `VtReading` size 64 and field offsets with `offset_of!`), following `../telaviva-oled/crates/telaviva-core/tests/header_contract.rs`.
- [ ] T036 Implement `crates/vitalis-core/src/ffi.rs` (all exports of the header; `guarded()` with `catch_unwind`; null and handle checks; options with `deny_unknown_fields` and a 64 KiB cap; `role` resident or settings; Rust-owned buffers and `vt_buffer_free`; debug-build single-thread check) to pass T035.
- [ ] T037 [P] Write `crates/vitalis-core/tests/version_consistency.rs` comparing `crates/vitalis-core/Cargo.toml` with `native/windows/Vitalis/app.manifest` and `native/macos/Vitalis/Info.plist`, skipping files that do not exist yet.

**Checkpoint**: ✋ The core passes all tests with the fake sampler on Windows and in the macOS CI job (SC-013).

## Phase S3: Persistent history and day totals (US-009) ⏳ (~10h)

**Goal**: 7-day history that survives restarts with bounded size and memory. **Independent Test**: `cargo test` simulates 7 days, restarts and torn writes with the fake clock.

- [ ] T038 [P] [US9] Write tests in `crates/vitalis-core/src/history/file.rs`: header and CRC, index rewritten atomically, slot stamp validity, NaN gaps, bad CRC or unknown version moved to `history.vtr.corrupt` and replaced.
- [ ] T039 [US9] Implement `crates/vitalis-core/src/history/file.rs` (layout of contracts.md) to pass T038.
- [ ] T040 [P] [US9] Write tests in `crates/vitalis-core/src/history/tiers.rs`: aggregation into 10 s, 1 min and 10 min buckets (avg and max), pause writes a gap, wall-clock jumps backward and forward, series added and dropped after 7 days unseen.
- [ ] T041 [US9] Implement `crates/vitalis-core/src/history/tiers.rs` and `store.rs` (pending buckets in memory, flush every 5 minutes, on pause and on destroy) to pass T040.
- [ ] T042 [P] [US9] Write tests in `crates/vitalis-core/src/history/query.rs`: range to tier choice, downsampling to N bars, period peak, merge of unflushed buckets, the 7-day range.
- [ ] T043 [US9] Implement `crates/vitalis-core/src/history/query.rs` and the binary encoding of `vt_history_query` in `ffi.rs` to pass T042.
- [ ] T044 [US9] Write `crates/vitalis-core/tests/history_crash.rs`: truncated and byte-flipped files read as gaps, never wrong values; a simulated 7-day run keeps file size constant and resident history memory bounded (SC-003 proxy).
- [ ] T045 [P] [US9] Write tests in `crates/vitalis-core/src/totals.rs`: day rollover at local midnight with the UTC offset from `vt_tick`, offset change, persistence through `state.json`.
- [ ] T046 [US9] Implement `crates/vitalis-core/src/totals.rs` and the `state.json` reader and writer (atomic, at most every 5 minutes, on pause and destroy; includes `first_run_hint_shown` and `vt_take_first_run_hint`) to pass T045.
- [ ] T047 [US9] Wire history and totals into `Core::tick`, `vt_set_activity(VT_PAUSED)` and `vt_destroy` in `crates/vitalis-core/src/lib.rs` and `ffi.rs`, with an integration test through the C ABI.

**Checkpoint**: ✋ History and totals survive a simulated restart and crash.

## Phase S4: Network logic in the core (US-007, US-010) ⏳ (~5h)

**Goal**: the core decides, builds and parses every network request; shells only transport. **Independent Test**: parser tests with recorded responses.

- [ ] T048 [P] [US7] Port the tests of `../telaviva-oled/crates/telaviva-core/src/update.rs` to `crates/vitalis-core/src/net/update.rs` (200, 404, 403, 429, three- and four-part tags, 6 h and 30 s caching, "not configured" when the repository constant is empty).
- [ ] T049 [US7] Implement `crates/vitalis-core/src/net/update.rs` and `vt_update_evaluate` to pass T048.
- [ ] T050 [P] [US10] Add recorded Open-Meteo responses under `crates/vitalis-core/tests/fixtures/open-meteo/` and write tests in `crates/vitalis-core/src/net/weather.rs`: URL with 4 decimals, WMO code to condition code, due every 30 minutes, backoff 5, 15, 30 minutes, `offline` reason, cache in `state.json`.
- [ ] T051 [US10] Implement `crates/vitalis-core/src/net/weather.rs`, `vt_weather_request`, `vt_weather_response` and `VT_FRAME_WEATHER_DUE` to pass T050.
- [ ] T052 [US10] Write tests and implement `crates/vitalis-core/src/net/geocode.rs`, `vt_geocode_request` and `vt_geocode_response` (URL encoding, `pt`/`en` language, empty results).
- [ ] T053 [US10] Add planner tests and code so that disabled latency, frame rate and weather produce no sampling and no request flags (`crates/vitalis-core/tests/planner_matrix.rs`, `planner.rs`).

**Checkpoint**: ✋ Shared phases complete; the macOS phases can start from here on a Mac.

## Phase W1: Windows samplers (US-001, US-004, US-006) ⏳ (~16h)

**Goal**: every Windows source of architecture Decision 13 behind the `Sampler` trait. **Independent Test**: `cargo run --example probe` prints plausible values or reasons for every source on this machine.

- [ ] T054 [US1] Spike: write `crates/vitalis-sensors/examples/probe.rs` that reads each Windows source once (D3DKMT perf data per GPU, `IOCTL_DISK_PERFORMANCE` without elevation, PDH thermal zones, battery) and record results and the chosen fallbacks in `specs/vitalis-system-monitor/validation/windows-sources-spike.md`.
- [ ] T055 [P] [US1] Implement `crates/vitalis-sensors/src/windows/cpu.rs`: `GetSystemTimes` total, user and system; panel-only per-core and efficiency-class usage; frequency through a PDH query that exists only while the CPU panel is open.
- [ ] T056 [P] [US1] Implement `crates/vitalis-sensors/src/windows/memory.rs`: `GlobalMemoryStatusEx` and `GetPerformanceInfo` (used, cached, commit, page file).
- [ ] T057 [P] [US6] Implement `crates/vitalis-sensors/src/windows/disk.rs`: volume enumeration with stable GUID paths and the system volume, free space at most once per minute, volume-to-disk extents, read and write counters (`IOCTL_DISK_PERFORMANCE` or the fallback chosen in T054), arrival and removal.
- [ ] T058 [P] [US1] Implement `crates/vitalis-sensors/src/windows/network.rs`: `GetIfTable2` filtered to hardware interfaces, primary connection type, `NotifyIpInterfaceChange` change flag.
- [ ] T059 [P] [US4] Implement `crates/vitalis-sensors/src/windows/gpu.rs`: `D3DKMTEnumAdapters2`, node running time to usage, segment usage to VRAM, `KMTQAITYPE_ADAPTERPERFDATA` to temperature, clocks, power and fan, integrated or discrete kind, re-enumeration on adapter change.
- [ ] T060 [P] [US1] Implement `crates/vitalis-sensors/src/windows/thermal.rs` (PDH thermal zones, hottest, `no_sensor` when none) and `battery.rs` (`GetSystemPowerStatus`, `no_hardware` when absent).
- [ ] T061 [P] [US3] Implement `crates/vitalis-sensors/src/windows/processes.rs`: `NtQuerySystemInformation(SystemProcessInformation)` deltas for top CPU, memory and I/O; per-process GPU through `D3DKMTQueryStatistics` for the top candidates only.
- [ ] T062 [US1] Implement `crates/vitalis-sensors/src/windows/mod.rs` (`WindowsSampler` implementing the trait and the capability probe).
- [ ] T063 [US1] Write `crates/vitalis-sensors/tests/windows_smoke.rs` (cfg windows): each source returns values or a reason, never panics, and a second sample completes within 50 ms.
- [ ] T064 [US1] Write the accuracy procedure in `specs/vitalis-system-monitor/validation/accuracy.md` and run it against Task Manager on this machine (SC-007), recording Pass or Fail per reading.

**Checkpoint**: ✋ All Windows sources work or report a reason on this machine.

## Phase W2: Resident process and tray icons (US-001, US-002, US-007, US-008, US-011) ⏳ 🎯 MVP (~20h)

**Goal**: `Vitalis.exe` shows live, sharp, themed tray icons with states and tooltips, in efficiency mode, paused while locked or asleep. **Independent Test**: run the exe, watch icons update at 1 s, change scale and theme, lock the session, and run `measure-idle.ps1`.

- [ ] T065 Create `native/windows/Vitalis.sln` with `Platform` (static library), `Vitalis` (Win32 app) and `Tests` (`tests.exe`); copy `Directory.Build.props` and `HybridCRT.props` from telaviva-oled; add `tools/windows/build-rust.ps1` (cargo build of `vitalis_core.lib`) as a pre-build step.
- [ ] T066 [P] Copy `TestHarness.h` and `TestMain.cpp` from `../telaviva-oled/native/windows/Tests/` to `native/windows/Tests/`.
- [ ] T067 [P] Port `AppPaths` and `Diagnostics` to `native/windows/Platform/AppPaths.{h,cpp}` and `Log.{h,cpp}` (folder `Vitalis`, log `vitalis.log`, 1 MiB rotation).
- [ ] T068 [P] [US8] Port `EfficiencyController`, `IEfficiency.h` and `Win32Efficiency` to `native/windows/Platform/`, adding the panel-open hook that switches process EcoQoS off and on and `BELOW_NORMAL_PRIORITY_CLASS` at start, with a fake-based test in `native/windows/Tests/efficiency_tests.cpp`.
- [ ] T069 [P] [US11] Write `native/windows/Tests/pixel_master_tests.cpp` and implement `native/windows/Platform/PixelMaster.{h,cpp}` from `PixelMasterData.h` (digits and labels at 16 px).
- [ ] T070 [US11] Write `native/windows/Tests/tray_renderer_tests.cpp` with golden PNGs under `native/windows/Tests/golden/`: 16, 20, 24, 32, 40, 48 px; light and dark ink; number, bar and columns styles; two and three digits; warning and critical colors; alert color off; crisp mode with the three-digit fallback.
- [ ] T071 [US11] Implement `native/windows/Platform/TrayRenderer.{h,cpp}` (Direct2D on a WIC premultiplied bitmap, DirectWrite grayscale, design README proportions, `Tokens.h` colors) to pass T070; add `tools/windows/update-golden.ps1`.
- [ ] T072 [P] [US8] Write tests and implement `native/windows/Platform/IconCache.{h,cpp}` (key: indicator, text, state, style, size, theme; bounded to 64 entries; destroys `HICON`s on eviction).
- [ ] T073 Port `PlatformWindow` and `SingleInstance` to `native/windows/Vitalis/Host/MessageWindow.{h,cpp}` (class `Vitalis.Resident`, mutex `Local\Vitalis.Resident`, message `Vitalis.OpenSettings`).
- [ ] T074 [US1] Implement `native/windows/Vitalis/Host/CoreBridge.{h,cpp}`: `vt_create` options with separators from `GetLocaleInfoEx`, `vt_tick` with monotonic, wall and UTC offset times, `vt_layout` parsing with `Windows.Data.Json`, RAII buffers, `vt_set_locale` on `WM_SETTINGCHANGE` "intl".
- [ ] T075 [US1] Implement `native/windows/Vitalis/Host/TrayHost.{h,cpp}` adapted from telaviva-oled: GUID table per indicator slot, add in layout order, modify only changed readings, delete removed ones, tooltip "name: long_text — state word", `TaskbarCreated` re-add, `NIN_POPUPOPEN`/`NIN_POPUPCLOSE` and `NIN_KEYSELECT` events, `WM_CONTEXTMENU` with Settings, About and Quit (Settings and About disabled until W4).
- [ ] T076 [US1] Add the tick timer to `native/windows/Vitalis/Host/MessageWindow.cpp`: `SetCoalescableTimer` at the settings interval with 10% tolerance capped at 250 ms; on `WM_DPICHANGED`, taskbar theme or DPI change, clear the cache and redraw every icon.
- [ ] T077 [US8] Port `SessionEvents` and `PowerEvents` to `native/windows/Vitalis/Host/PowerEvents.{h,cpp}` (handles owned by the object): lock, display off and suspend stop the timer and call `vt_set_activity(VT_PAUSED)`; the reverse restarts it.
- [ ] T078 [P] [US12] Create `native/windows/Strings/{pt-BR,en-US}/Resources.resw` with module names, state words, tooltips, menu items, reasons and the first-run hint; write `tools/windows/resw-to-rc.ps1`; write `native/windows/Tests/strings_parity_tests.cpp`.
- [ ] T079 [US1] Create `native/windows/Vitalis/Resources/Vitalis.rc` (app icon, generated string table, version info) and `native/windows/Vitalis/app.manifest` (per-monitor v2 DPI, version `0.1.0.0`).
- [ ] T080 [US7] Implement `native/windows/Vitalis/Main.cpp`: single instance, EcoQoS start, core creation, tray, message loop, `--background`, flush and icon removal on quit; language from the system UI language with pt-BR fallback.
- [ ] T081 [P] [US7] Port `LaunchAtLogin` to `native/windows/Platform/LoginItem.{h,cpp}` (Run value `Vitalis`) and apply `start_at_login` on start.
- [ ] T082 [US11] Show the first-run pin hint (FR-015) as a tray balloon when `vt_take_first_run_hint` returns 1.
- [ ] T083 [P] [US8] Write `tools/windows/measure-idle.ps1` (CPU time, private bytes and Explorer CPU over N minutes; timer wakeups while locked) and `specs/vitalis-system-monitor/validation/resource-baseline.md`.
- [ ] T084 [US8] Run the MVP on this machine and record SC-001, SC-005, SC-006 and SC-008 (at the current scale) in the validation files.

**Checkpoint**: ✋ MVP: live tray icons with states, efficiency mode and pausing, measured.

## Phase W3: Panels (US-003, US-004, US-013) ⏳ (~20h)

**Goal**: hover panels with history, numbers and processes, accessible. **Independent Test**: hover each indicator, change ranges, compare with Task Manager, use Narrator.

- [ ] T085 [US3] Write tests and implement `vt_panel_details` per module in `crates/vitalis-core/src/panel.rs` (CPU, GPU, Memory, Disk, Network with day totals instead of processes, Temperature, Battery, Weather; envelope of contracts.md).
- [ ] T086 [P] [US3] Write `native/windows/Tests/chart_tests.cpp`: stacked bars, mirrored bars, overlapping lines, gaps, hover hit testing.
- [ ] T087 [US3] Implement `native/windows/Vitalis/Panels/ChartRenderer.{h,cpp}` to pass T086.
- [ ] T088 [US3] Implement `native/windows/Vitalis/Panels/PanelWindow.{h,cpp}`: `WS_POPUP` tool window anchored with `Shell_NotifyIconGetRect` and the monitor work area, 340 DIP wide, 8 px edge margin, DWM rounded corners and transient backdrop on Windows 11 22H2+, solid surface on Windows 10, `ID2D1HwndRenderTarget`, created on open and destroyed on close.
- [ ] T089 [US3] Implement the hover lifecycle in `PanelWindow` and `TrayHost`: open on `NIN_POPUPOPEN` or `NIN_KEYSELECT`, close 200 ms after leaving both icon and panel (`TrackMouseEvent`), switch module on another hover, Esc closes; call `vt_set_panel` and the EcoQoS hook.
- [ ] T090 [US3] Implement `native/windows/Vitalis/Panels/PanelLayouts.{h,cpp}` for CPU, Memory, Disk (all monitored disks) and Network (day totals, latency line when enabled).
- [ ] T091 [US4] Add the GPU panel layout: 1 to 4 GPUs with fixed series colors, per-GPU numbers, overlapping-line chart, processes with a GPU badge, frame rate line when enabled.
- [ ] T092 [P] [US3] Add Temperature, Battery and Weather layouts (CPU pattern; weather condition and attribution text).
- [ ] T093 [US3] Implement the range selector (app-drawn buttons, arrow keys, 2 px focus ring), chart hover readout, period peak, history queries on range change, and reduced motion from `SPI_GETCLIENTAREAANIMATION`.
- [ ] T094 [US13] Implement `native/windows/Vitalis/Panels/PanelAccessibility.{h,cpp}` (UI Automation fragment provider: texts, range buttons, chart summary with time window, process rows).
- [ ] T095 [P] [US12] Add panel strings to both `Resources.resw` files and extend the parity test.
- [ ] T096 [US3] Validate on this machine: SC-009 hover timing (logged with `QueryPerformanceCounter`), both GPUs in the GPU panel, Narrator and Accessibility Insights pass; record in `validation/windows-checklist.md`.

**Checkpoint**: ✋ Panels complete and accessible.

## Phase W4: Settings application (US-005, US-006, US-007, US-012) ⏳ (~22h)

**Goal**: the TelaViva-style settings window in its own WinUI 3 process, with live preview and IPC. **Independent Test**: every option changes the tray within one interval and survives a restart (SC-011).

- [ ] T097 Create `native/windows/VitalisSettings/VitalisSettings.vcxproj` adapted from `../telaviva-oled/native/windows/TelaViva/TelaViva.vcxproj` (unpackaged, self-contained, Windows App SDK 2.5.1, CppWinRT 3.0.260818.1, minimum `10.0.19045.0`) with a custom `wWinMain`, mutex `Local\Vitalis.Settings` and `--page`.
- [ ] T098 [US5] Implement `native/windows/VitalisSettings/CoreSettings.{h,cpp}` (core handle with role `settings`, settings get and update, capabilities read, typed validation errors).
- [ ] T099 [US5] Implement `SettingsWindow.xaml(.cpp)` with a `NavigationView` (General, Indicators, Disks, Optional, About), Mica backdrop, 880 × 640 DIP, centered on the tray's monitor, and port `Strings.cpp` (`Str(key)`, pt-BR fallback).
- [ ] T100 [US7] Implement `GeneralPage.xaml(.cpp)`: start at login, update interval 1 to 10 s, crisp icon, GPU tray mode.
- [ ] T101 [US5] Implement `IndicatorsPage.xaml(.cpp)`: per indicator visibility, style, order up and down (keyboard reachable), warning and critical number boxes, alert color, keep history while hidden, unavailable state with reason; live preview from `Platform/TrayRenderer` into a `SoftwareBitmap` on light and dark taskbar swatches.
- [ ] T102 [US6] Implement `DisksPage.xaml(.cpp)`: volumes from capabilities, add and remove up to 8, 1 to 4 character label, choose which disk each slot shows, disconnected state.
- [ ] T103 [US10] Implement `OptionalPage.xaml(.cpp)`: frame rate with permission state and the "Performance Log Users" instructions, latency (gateway or host), weather (enable, city search through `vt_geocode_*` and `WinHttpGet` off the UI thread, result choice), cost notes.
- [ ] T104 [US7] Port `WinHttpGet` and `UpdateChecker` to `native/windows/Platform/` and implement `AboutPage.xaml(.cpp)` (version, update check, Open-Meteo CC BY 4.0 attribution, licenses).
- [ ] T105 [US5] Implement `native/windows/Platform/SettingsIpc.{h,cpp}`: settings to resident `Vitalis.SettingsChanged`; resident reload, layout diff and icon re-add; resident writes `capabilities.json` and broadcasts `Vitalis.CapabilitiesChanged`; the settings window subclass refreshes.
- [ ] T106 [US7] Enable Settings and About in the resident context menu (launch `VitalisSettings.exe --page`), and make a second `Vitalis.exe` start send `Vitalis.OpenSettings`.
- [ ] T107 [P] [US5] Write `native/windows/Tests/ipc_tests.cpp` and `layout_diff_tests.cpp` (add, remove, reorder icons) and extend the strings parity test to settings keys.
- [ ] T108 [US12] Validate SC-011 and SC-012 on this machine and record them in `validation/windows-checklist.md`.

**Checkpoint**: ✋ Settings complete; every option takes effect live.

## Phase W5: Optional readings on Windows (US-010) ⏳ (~12h)

**Goal**: frame rate, latency and weather work when enabled and cost nothing when disabled. **Independent Test**: enable each one, see it in its panel, disable it, confirm no thread, session or traffic remains.

- [ ] T109 [P] [US10] Implement `crates/vitalis-sensors/src/windows/latency.rs`: a worker thread that exists only while enabled, `IcmpSendEcho2` with a 1 s timeout every 10 s, gateway from `GetBestRoute2`, `offline` after 3 timeouts; tests with the fake clock.
- [ ] T110 [P] [US10] Implement `crates/vitalis-sensors/src/windows/fps_etw.rs`: real-time ETW session `Vitalis-FPS` on `Microsoft-Windows-DxgKrnl` present events for the foreground process, stale-session cleanup at start, stop on disable, membership check for `S-1-5-32-559` returning `needs_perf_log_users`.
- [ ] T111 [US10] Implement weather transport in the resident process: on `VT_FRAME_WEATHER_DUE`, a threadpool work item runs `WinHttpGet` (15 s timeout) and posts the result back for `vt_weather_response`; show the `EXT` indicator.
- [ ] T112 [US10] Measure the cost of each optional reading (SC-004) and capture a full session's network traffic with `pktmon` (SC-014); record both in the validation files.

**Checkpoint**: ✋ Optional readings complete and measured.

## Phase W6: Windows packaging and validation (US-007, US-008) ⏳ (~10h)

**Goal**: an installable Windows build and a full validation record.

- [ ] T113 Write `scripts/build-windows.ps1` adapted from telaviva-oled (toolchain checks for VS 17.14 and SDK 10.0.26100, Rust build, msbuild, `tests.exe`).
- [ ] T114 Write `packaging/windows/build-app.ps1`: `dist/Vitalis/` with both executables and the pruned Windows App SDK runtime, deterministic `Vitalis-<version>-win-x64.zip` and SHA-256.
- [ ] T115 [P] Write `packaging/windows/Install-Vitalis.ps1` and `Uninstall-Vitalis.ps1` adapted from telaviva-oled (per user, Start menu shortcut, Run value, `-RemoveUserData`).
- [ ] T116 Extend `.github/workflows/windows.yml` with the native job: msbuild, `tests.exe`, packaging, install and uninstall round trip, Run value removed.
- [ ] T117 [US8] Run the full Windows validation in `validation/windows-checklist.md` and `resource-baseline.md`: SC-001 to SC-014 Windows items, including 100% to 250% scale, a 24-hour run plus the simulated 7-day check, lock and sleep wakeups, restart history (SC-010).

**Checkpoint**: ✋ Windows complete and validated.

## Phase M1: macOS samplers (US-001, US-004, US-006) ⏳ (~16h) — run on a Mac

**Goal**: every macOS source of architecture Decision 13 behind the `Sampler` trait.

- [ ] T118 [P] [US1] Implement `crates/vitalis-sensors/src/macos/cpu.rs` (`host_processor_info`, P and E clusters from `hw.perflevel*`, panel-only frequency through IOReport).
- [ ] T119 [P] [US1] Implement `crates/vitalis-sensors/src/macos/memory.rs` (`host_statistics64` app, wired and compressed; `vm.swapusage`; pressure level).
- [ ] T120 [P] [US6] Implement `crates/vitalis-sensors/src/macos/disk.rs` (volumes with UUIDs, `statfs`, `IOBlockStorageDriver` statistics, mount and unmount).
- [ ] T121 [P] [US1] Implement `crates/vitalis-sensors/src/macos/network.rs` (`getifaddrs` `if_data`, primary interface type).
- [ ] T122 [P] [US4] Implement `crates/vitalis-sensors/src/macos/ioreport.rs` and `gpu.rs` (Apple Silicon GPU usage, frequency, power; memory in use from the accelerator statistics).
- [ ] T123 [P] [US1] Implement `crates/vitalis-sensors/src/macos/hid_temps.rs` (processor and GPU temperatures for `tmp` and `gtp`) and `battery.rs` (`IOPSCopyPowerSourcesInfo`).
- [ ] T124 [P] [US3] Implement `crates/vitalis-sensors/src/macos/processes.rs` (`proc_listpids`, `proc_pid_rusage`; per-process GPU unavailable with a reason).
- [ ] T125 [P] [US10] Implement `crates/vitalis-sensors/src/macos/latency.rs` (unprivileged ICMP datagram socket, same rules as Windows).
- [ ] T126 [US1] Implement `crates/vitalis-sensors/src/macos/mod.rs`, extend `examples/probe.rs` and `tests/macos_smoke.rs`, and record `validation/macos-sources-spike.md`.

### macOS checklist M1 (execute on a Mac; status Not run)

- [ ] `cargo test --workspace --locked` passes on Apple Silicon, macOS 14 or later.
- [ ] `cargo run -p vitalis-sensors --example probe` reports every source or its reason; results recorded in `validation/macos-sources-spike.md`.
- [ ] Readings match Activity Monitor within SC-007 tolerances; recorded in `validation/accuracy.md` (macOS column).
- [ ] Frame rate reports `unsupported_os`; per-process network is absent as designed.

**Checkpoint**: ✋ macOS sources complete.

## Phase M2: macOS menu bar and popovers (US-001, US-002, US-003, US-008, US-012, US-013) ⏳ (~22h) — run on a Mac

**Goal**: one menu bar item per indicator in every allowed format, hover popovers with history.

- [ ] T127 Create `native/macos/Vitalis.xcodeproj` and `native/macos/Vitalis/Info.plist` (`LSUIElement`, `LSMinimumSystemVersion` 14.0, bundle id `com.vitalis.monitor`, `CFBundleDevelopmentRegion` pt-BR), the bridging header, a build phase linking `libvitalis_core.a` for `aarch64-apple-darwin`, and `scripts/build-macos.sh`.
- [ ] T128 [US1] Implement `native/macos/Vitalis/CoreBridge.swift` (options with locale separators, tick, layout, panel details, history queries, buffer release).
- [ ] T129 [US1] Write golden-image tests in `tools/tests/test-menubar-renderer.sh` and implement `native/macos/Vitalis/MenuBarRenderer.swift` (chart, read/write, columns, bars, ring, glyph, text; template images; 18 pt height; 1x and 2x).
- [ ] T130 [US1] Implement `native/macos/Vitalis/StatusItems.swift` (one `NSStatusItem` per indicator in order, update only changed items, accessibility labels with name, value and state).
- [ ] T131 [US8] Implement the clock and activity in `AppDelegate.swift`: `DispatchSourceTimer` with leeway, `NSWorkspace` sleep, wake, screen and session notifications to `vt_set_activity`, `.utility` QoS, App Nap allowed while no popover is open.
- [ ] T132 [US3] Implement hover popovers: tracking areas on status buttons, transient `NSPopover`, 200 ms close, keyboard activation, `vt_set_panel`.
- [ ] T133 [US3] Implement `native/macos/Vitalis/PopoverPanels/*.swift` for all modules with SwiftUI `Canvas` charts (stacked, mirrored, lines), range selector, hover readout, reduce motion.
- [ ] T134 [P] [US12] Create `native/macos/Vitalis/{pt-BR,en-US}.lproj/Localizable.strings` and a parity test script in `tools/tests/`.
- [ ] T135 [US7] Add the item menu with Settings, About and Quit.

### macOS checklist M2 (execute on a Mac; status Not run)

- [ ] Every indicator appears in every allowed format, in light and dark menu bars, at 1x and 2x (golden tests pass).
- [ ] Popovers open within 150 ms of hover (SC-009) and close 200 ms after leaving.
- [ ] Lock, display sleep and system sleep stop the timer; wake resumes without catch-up (SC-006).
- [ ] VoiceOver reads name, value and state of each item and chart (FR-036).
- [ ] Idle CPU and memory measured and recorded in `resource-baseline.md` (macOS column, SC-001 to SC-003).

**Checkpoint**: ✋ macOS indicators and popovers complete.

## Phase M3: macOS settings, optional readings and packaging (US-005, US-006, US-007, US-010) ⏳ (~16h) — run on a Mac

- [ ] T136 [US5] Implement `native/macos/Vitalis/Settings/` (SwiftUI window like TelaViva OLED, fixed size, tabs General, Indicators, Disks, Optional, About) calling the same core handle (no IPC on macOS).
- [ ] T137 [US5] Implement the Indicators tab with the live preview from `MenuBarRenderer`, and the Disks tab.
- [ ] T138 [US10] Implement the Optional tab (frame rate shown unavailable, latency, weather with geocoding through `URLSession`) and weather transport on `VT_FRAME_WEATHER_DUE`.
- [ ] T139 [US7] Implement the About tab (update check through `URLSession`, attribution, licenses) and start at login with `SMAppService.mainApp`.
- [ ] T140 Write `packaging/macos/build-app.sh` (ad-hoc codesign, `ditto` zip) and add `Info.plist` to the version consistency test.
- [ ] T141 Extend `.github/workflows/macos.yml` with the native arm64 job (build, `tools/tests`, package smoke test).

### macOS checklist M3 (execute on a Mac; status Not run)

- [ ] Every Settings option changes the menu bar within one interval and survives a restart (SC-011).
- [ ] Every string exists in pt-BR and en-US; another system language falls back to pt-BR (SC-012).
- [ ] Network capture shows only the update check, plus latency and weather while enabled (SC-014).
- [ ] History survives app and system restarts (SC-010).
- [ ] Full macOS pass of `validation/macos-checklist.md` with every applicable success criterion marked Pass or Fail.

**Checkpoint**: ✋ macOS complete and validated.

## Final Phase: Polish ⏳ (~6h)

Run after W6 for the Windows release; refresh after M3.

- [ ] T142 [P] Write `docs/user-guide.md` (indicators, panels, settings, optional readings and their cost, privacy and network use, pinning tray icons on Windows 11).
- [ ] T143 [P] Complete `api.md` with every ABI function, struct and status code.
- [ ] T144 [P] Update `README.md` (install, build) and the `CHANGELOG.md` `Unreleased` entry.
- [ ] T145 Reconcile `ARCHITECTURE.md`, `AGENTS.md` and the ADRs with what was built; add `## Amendment` sections where a decision changed.
- [ ] T146 Run `/codeadvisor-dev:finalize` when the platform phases in scope are validated (Windows now; macOS checklists noted as pending until run).

## Dependencies & Execution Order

```
S1 Setup ─► S2 Foundational ─► S3 History ─┬─► S4 Network core ─┬─► W1 ─► W2 (MVP) ─┬─► W3 Panels ──┐
                                            │                    │                   ├─► W4 Settings ─┼─► W5 Optional ─► W6 Package ─► Polish
                                            │                    │                   └───────────────┘
                                            │                    └─► M1 ─► M2 ─► M3 ─► Polish refresh   (on a Mac)
```

- S1 to S4 block everything. W1 blocks W2. W3 and W4 both need W2 and can run in parallel (different projects: `Vitalis/Panels` vs. `VitalisSettings`). W5 needs W3 (panel lines) and W4 (Optional page). W6 needs W5.
- The macOS chain depends only on S1 to S4. It reuses the core, contracts, strings keys and validation templates, never Windows code.
- Parallel opportunities: ADRs (T009 to T013) and tooling (T014 to T017); the test-first pairs in S2 across different modules; Windows samplers T055 to T061; W3 and W4 as whole phases; M1 samplers T118 to T125.

## Implementation Strategy

- **MVP** = S1 to S4 plus W1 and W2 (~69h): live, themed, sharp tray icons with states and tooltips, persistent history recorded in the background, efficiency mode and pausing, measured. Panels and Settings follow.
- **Incremental delivery**: each W phase ends with a validation record; nothing is claimed as supported before its checklist is Pass.
- **Measure early**: `measure-idle.ps1` runs at the end of W2 and again after W3, W4 and W5, so a regression is caught in the phase that caused it.
- **Mac later**: start M1 on a Mac from the S4 checkpoint; the macOS checklists are the acceptance gate for those phases.

## Estimates

| Phase | Hours |
|---|---|
| S1 Setup | 4 |
| S2 Foundational | 14 |
| S3 History | 10 |
| S4 Network core | 5 |
| W1 Windows samplers | 16 |
| W2 Resident and tray (MVP) | 20 |
| W3 Panels | 20 |
| W4 Settings | 22 |
| W5 Optional readings | 12 |
| W6 Packaging and validation | 10 |
| M1 macOS samplers | 16 |
| M2 macOS menu bar and popovers | 22 |
| M3 macOS settings and packaging | 16 |
| Polish | 6 |
| **Total** | **193** (shared 33, Windows 100, macOS 54, polish 6) |

## Progress Tracking

⏳ Not Started · ⏰ In Progress · ✅ Completed — update phase markers and add a **Notes** line under each phase as work proceeds (deviations, spike results, measured values).
