# Tasks: Vitalis, a lightweight system monitor for Windows and macOS

**Branch**: `vitalis-system-monitor` **Specs**: [spec.md](spec.md) **Architecture**: [architecture.md](architecture.md) **Contracts**: [contracts.md](contracts.md) **Status**: In Progress ⏰

## How this plan is split

The owner's phasing decision (spec, Decision 1) shapes the plan:

- **Shared phases (S1 to S4)** build the Rust core, the sampler trait and the C ABI. They run here and are checked on Windows and, through CI, on macOS.
- **Windows phases (W1 to W6)** run on this computer.
- **macOS phases (M1 to M3)** were built on a Mac on 2026-12-07, with the same plan. Each one ends with a **macOS checklist** that is executed on the Mac, not here. Every checklist item stays "Not run" until a run on a Mac records it. `/codeadvisor-dev:implement` on this computer executes S and W phases only.
- **Polish (P)** is platform-neutral documentation; run it after W6 for the Windows release and refresh it after M3.

Tests come before the code they verify (the spec's success criteria and the telaviva-oled conventions require them). Each test task must fail first.

Task IDs are sequential. `[P]` marks tasks that touch different files with no ordering dependency on their neighbors. Story tags map to spec user stories (US-001 to US-013).

## Phase S1: Setup ✅ (~4h)

- [x] T001 Create `.gitignore` covering `target/`, `native/windows/build/`, `dist/`, `.vs/`, `*.user`, `.idea/`, `DerivedData/`, `xcuserdata/`, `*.corrupt`.
- [x] T002 Create the root `Cargo.toml` workspace (members `crates/vitalis-core`, `crates/vitalis-sensors`, `tools/gen-tokens`, `tools/gen-assets`; `resolver = "2"`; `[workspace.package]` version `0.1.0`, edition 2021, rust-version 1.80 (needed for `std::mem::offset_of!` in the header contract test), license MIT; `[workspace.dependencies]` serde with derive, serde_json; `[profile.release]` `lto = "thin"`, `codegen-units = 1`, `panic = "unwind"`, `opt-level = "s"`).
- [x] T003 [P] Create `crates/vitalis-core/Cargo.toml` (crate-type `rlib` and `staticlib`, depends on `vitalis-sensors`, serde, serde_json) and a `src/lib.rs` stub.
- [x] T004 [P] Create `crates/vitalis-sensors/Cargo.toml` (target-specific deps: `windows-sys` with only the features the Windows samplers need, `libc` and `mach2` for macOS) and a `src/lib.rs` stub.
- [x] T005 [P] Create `LICENSE` (MIT), a short `README.md` (what Vitalis is, platforms, build entry points) and `CHANGELOG.md` with an `## Unreleased` section.
- [x] T006 [P] Create `AGENTS.md` adapted from `../telaviva-oled/AGENTS.md`: lightness first, the shared/Windows/macOS phasing rule for this feature, network only with an ADR, en-US docs and commits, pt-BR and en-US UI strings, open-source dependencies only, intended vs. implemented vs. verified claims.
- [x] T007 [P] Create `ARCHITECTURE.md` summarizing `specs/archived/vitalis-system-monitor/architecture.md` with a "CodeAdvisor Conventions" section (`language: en-US`, `docs_location: root`, `adr_policy: full`, `branch_template: <kebab-slug>`, `commit_types: feat, bug, hotfix, chore`, `sonarqube_mode: none`, `platform_scope: shared core + Windows + macOS phases`).
- [x] T008 [P] Create `api.md` as the ABI reference skeleton pointing to `include/vitalis_core.h` and `specs/archived/vitalis-system-monitor/contracts.md`.
- [x] T009 [P] Write `adr/0001-two-process-windows-shell.md` and `adr/0002-rust-samplers-crate.md` (architecture Decisions 1 and 3) in the telaviva-oled ADR format.
- [x] T010 [P] Write `adr/0003-shell-owned-clock.md` and `adr/0004-abi-binary-hot-path.md` (Decisions 4 and 6).
- [x] T011 [P] Write `adr/0005-round-robin-history-file.md` (Decision 5, with the SQLite and redb comparison).
- [x] T012 [P] Write `adr/0006-network-uses.md` (update check, Open-Meteo weather and geocoding, ICMP latency; Decision 12). (weather part removed)
- [x] T013 [P] Write `adr/0007-macos-private-sensor-apis.md` (IOReport and IOHIDEventSystemClient; Decision 13).
- [x] T014 [P] Create `tools/gen-tokens` (Rust bin) that reads `design/vitalis-design-system/tokens.json` and writes `native/windows/Platform/Tokens.h` and `native/macos/Vitalis/Tokens.swift` (light and dark colors, type sizes, spacing, radii, icon sizes), with a test that the output is deterministic.
- [x] T015 [P] Create `tools/gen-assets` (Rust bin with `resvg`) that writes `native/windows/Vitalis/Resources/Vitalis.ico` (16 to 256 px, small sizes from `vitalis-app-small.svg`), glyph alpha masks under `native/windows/Vitalis/Resources/glyphs/` and `native/windows/Platform/PixelMasterData.h` from `assets/Tray/digits-3x5.json`.
- [x] T016 [P] Create `.github/workflows/windows.yml` (windows-2022, Rust job: `cargo fmt --all -- --check`, `cargo clippy --workspace --all-targets --locked -- -D warnings`, `cargo test --workspace --all-targets --locked`) and `.github/workflows/macos.yml` (macos-14, same Rust job).
- [x] T017 [P] Create `licenses/README.md` listing every dependency and the design package assets with license and provenance. (Note 2026-12-07: the Windows App SDK entry in `licenses/README.md` is still "to be filled when added"; the task is ticked for the file's creation and stays open for that entry.)

**Checkpoint**: ✋ `cargo build` and `cargo test` pass on the empty workspace; both CI Rust jobs are green.

**Notes**: Done 2026-12-05. T001 and `.gitignore` extended later for `native/windows/build-*/`. windows-sys resolved to 0.61.2 (the `Win32_Graphics_Direct3D` feature does not exist there; D3DKMT comes from `Wdk_Graphics_Direct3D`). resvg is pinned to 0.45.1 (newer releases need a rustc above the workspace rust-version 1.80). `tools/gen-tokens` uses a small built-in JSON reader instead of serde_json. CI workflows exist but cannot be run here (no remote), so the "both CI Rust jobs are green" checkpoint item is not verified; the same commands pass locally.

## Phase S2: Foundational core ✅ (~14h)

⚠️ CRITICAL: blocks every phase below.

- [x] T018 [P] Write unit tests in `crates/vitalis-core/src/catalog.rs` asserting the indicator table of contracts.md (ids, labels, modules, default visibility, default thresholds, allowed macOS styles per module) and the series keys.
- [x] T019 Implement `crates/vitalis-core/src/catalog.rs` to pass T018.
- [x] T020 [P] Write `crates/vitalis-core/tests/settings_migration.rs`: defaults, clamp on load (interval 1 to 10, thresholds, disk labels 1 to 4 characters), `crit >= warn`, disk slots 0 to 7 (battery part removed 2026-12-06), unknown fields preserved on write, invalid JSON moved to `settings.json.corrupt`, rejected patch leaves the file unchanged, atomic write.
- [x] T021 Implement `crates/vitalis-core/src/settings.rs` (serde models, `load`, `validate`, `clamp`, `store` via temp file and rename, `apply_patch` returning the typed error JSON of contracts.md) to pass T020; port the load and `.corrupt` pattern from `../telaviva-oled/crates/telaviva-core/src/settings.rs`.
- [x] T022 [P] Write unit tests in `crates/vitalis-core/src/format.rs`: binary units and scaling, decimal and group separators (`,`/`.` and `.`/`,`), `%` without space, `79°`, two- and three-digit tray text, network unit letter `K`/`M`/`G` with the 999 rollover, `long_text` examples from the design README.
- [x] T023 Implement `crates/vitalis-core/src/format.rs` to pass T022.
- [x] T024 [P] Write unit tests in `crates/vitalis-core/src/state.rs`: normal, warning, critical at the thresholds, alert color off keeps the state code, unavailable and no-threshold modules (battery part removed 2026-12-06).
- [x] T025 Implement `crates/vitalis-core/src/state.rs` to pass T024.
- [x] T026 Define the `Sampler` trait, the per-source reading structs (CPU, memory, disk, network, GPU, thermal, processes, latency, frame rate) with optional fields and reason codes, and the `SourceSet` flags in `crates/vitalis-sensors/src/lib.rs` (battery part removed 2026-12-06).
- [x] T027 Implement `crates/vitalis-sensors/src/fake.rs`: a scripted sampler with deterministic sequences, device add and remove, counter wrap and reset, unavailable sources.
- [x] T028 [P] Write `crates/vitalis-core/tests/planner_matrix.rs`: visible indicators select their sources; hidden ones select none; `keep_history_hidden` keeps value sources only; an open panel adds panel-only sources and processes; disabled optional readings select nothing; disk space at most once per minute.
- [x] T029 Implement `crates/vitalis-core/src/planner.rs` to pass T028.
- [x] T030 [P] Write unit tests in `crates/vitalis-core/src/frame.rs`: rates from counters with wrap or reset never negative, `changed` set only when text, state or columns change, five-sample columns normalized, `layout_revision` bumps on settings reload and capability change, GPU `busiest` vs. `per_gpu` mapping, disk slot mapping, `VT_FRAME_*` flags.
- [x] T031 Implement `crates/vitalis-core/src/frame.rs` and the `Core` struct in `crates/vitalis-core/src/lib.rs` (settings, planner, sampler, frame, `tick`) to pass T030.
- [x] T032 Implement `crates/vitalis-core/src/capabilities.rs` (probe results to the capabilities JSON of contracts.md) with unit tests.
- [x] T033 [P] Implement `crates/vitalis-core/src/diagnostics.rs` (bounded ring, JSON-lines drain) and port `strict_json.rs` from telaviva-oled, with unit tests.
- [x] T034 [P] Write `include/vitalis_core.h` exactly as in contracts.md (including `vt_take_first_run_hint`).
- [x] T035 Write `crates/vitalis-core/tests/header_contract.rs` (typed function-pointer bindings, prototype table compared with the header text, `VtReading` size 64 and field offsets with `offset_of!`), following `../telaviva-oled/crates/telaviva-core/tests/header_contract.rs`.
- [x] T036 Implement `crates/vitalis-core/src/ffi.rs` (all exports of the header; `guarded()` with `catch_unwind`; null and handle checks; options with `deny_unknown_fields` and a 64 KiB cap; `role` resident or settings; Rust-owned buffers and `vt_buffer_free`; debug-build single-thread check) to pass T035.
- [x] T037 [P] Write `crates/vitalis-core/tests/version_consistency.rs` comparing `crates/vitalis-core/Cargo.toml` with `native/windows/Vitalis/app.manifest` and `native/macos/Vitalis/Info.plist`, skipping files that do not exist yet.

**Checkpoint**: ✋ The core passes all tests with the fake sampler on Windows and in the macOS CI job (SC-013).

**Notes**: Done. Contract amendment: `VtReading.long_text` is 20 bytes (the original 24 gave a 68-byte struct); the `vt_history_query` response puts all period peaks after the series blocks; `vt_create` took an optional `language` ("pt"/"en", default pt) for the geocoding search; that option was removed on 2026-12-06 with weather (see the removal note in contracts.md). The macOS style lists in the catalog come from the design package MenuBarItems preview and do not include `columns`; macOS is deferred. ADR 0007 records macOS private APIs, which conflicts with FR-007 ("public sources only") for macOS temperature: needs owner acceptance before phase M1. The User-Agent `Vitalis/<version>` applies to every HTTPS request (ADR 0006). Sampler design: sensors return cumulative counters for CPU, disk and network (the core computes rates); GPU and process samplers are stateful. The CI Rust jobs cannot be run here (no remote); the same commands pass locally.

## Phase S3: Persistent history and day totals (US-009) ✅ (~10h)

**Goal**: 7-day history that survives restarts with bounded size and memory. **Independent Test**: `cargo test` simulates 7 days, restarts and torn writes with the fake clock.

- [x] T038 [P] [US9] Write tests in `crates/vitalis-core/src/history/file.rs`: header and CRC, index rewritten atomically, slot stamp validity, NaN gaps, bad CRC or unknown version moved to `history.vtr.corrupt` and replaced.
- [x] T039 [US9] Implement `crates/vitalis-core/src/history/file.rs` (layout of contracts.md) to pass T038.
- [x] T040 [P] [US9] Write tests in `crates/vitalis-core/src/history/tiers.rs`: aggregation into 10 s, 1 min and 10 min buckets (avg and max), pause writes a gap, wall-clock jumps backward and forward, series added and dropped after 7 days unseen.
- [x] T041 [US9] Implement `crates/vitalis-core/src/history/tiers.rs` and `store.rs` (pending buckets in memory, flush every 5 minutes, on pause and on destroy) to pass T040.
- [x] T042 [P] [US9] Write tests in `crates/vitalis-core/src/history/query.rs`: range to tier choice, downsampling to N bars, period peak, merge of unflushed buckets, the 7-day range.
- [x] T043 [US9] Implement `crates/vitalis-core/src/history/query.rs` and the binary encoding of `vt_history_query` in `ffi.rs` to pass T042.
- [x] T044 [US9] Write `crates/vitalis-core/tests/history_crash.rs`: truncated and byte-flipped files read as gaps, never wrong values; a simulated 7-day run keeps file size constant and resident history memory bounded (SC-003 proxy).
- [x] T045 [P] [US9] Write tests in `crates/vitalis-core/src/totals.rs`: day rollover at local midnight with the UTC offset from `vt_tick`, offset change, persistence through `state.json`.
- [x] T046 [US9] Implement `crates/vitalis-core/src/totals.rs` and the `state.json` reader and writer (atomic, at most every 5 minutes, on pause and destroy; includes `first_run_hint_shown` and `vt_take_first_run_hint`) to pass T045.
- [x] T047 [US9] Wire history and totals into `Core::tick`, `vt_set_activity(VT_PAUSED)` and `vt_destroy` in `crates/vitalis-core/src/lib.rs` and `ffi.rs`, with an integration test through the C ABI.

**Checkpoint**: ✋ History and totals survive a simulated restart and crash.

**Notes**: Done. History file, tiers, store, binary query and day totals with `state.json` are implemented and tested, including crash tests (`tests/history_crash.rs`). Records carry no per-record checksum (ADR 0005 amendment 2026-12-06: a corrupted stamp can only masquerade as another lap of the same slot; header and index are CRC-protected). Coarser tiers accumulate samples directly (identical values). History is recorded only for modules with a visible indicator or `keep_history_hidden` (FR-022d), also while a panel-only source is sampled.

## Phase S4: Network logic in the core (US-007, US-010) ✅ (~5h)

**Goal**: the core decides, builds and parses every network request; after the removal of weather on 2026-12-06 (owner decision) the only HTTP request is the update check. Shells only transport. **Independent Test**: parser tests with recorded responses.

- [x] T048 [P] [US7] Port the tests of `../telaviva-oled/crates/telaviva-core/src/update.rs` to `crates/vitalis-core/src/net/update.rs` (200, 404, 403, 429, three- and four-part tags, 6 h and 30 s caching, "not configured" when the repository constant is empty).
- [x] T049 [US7] Implement `crates/vitalis-core/src/net/update.rs` and `vt_update_evaluate` to pass T048.
- [~] T050 (removed: weather dropped by owner decision 2026-12-06) [P] [US10] Add recorded Open-Meteo responses under `crates/vitalis-core/tests/fixtures/open-meteo/` and write tests in `crates/vitalis-core/src/net/weather.rs`: URL with 4 decimals, WMO code to condition code, due every 30 minutes, backoff 5, 15, 30 minutes, `offline` reason, cache in `state.json`.
- [~] T051 (removed: weather dropped by owner decision 2026-12-06) [US10] Implement `crates/vitalis-core/src/net/weather.rs`, `vt_weather_request`, `vt_weather_response` and `VT_FRAME_WEATHER_DUE` to pass T050.
- [~] T052 (removed: weather dropped by owner decision 2026-12-06) [US10] Write tests and implement `crates/vitalis-core/src/net/geocode.rs`, `vt_geocode_request` and `vt_geocode_response` (URL encoding, `pt`/`en` language, empty results).
- [x] T053 [US10] Add planner tests and code so that disabled latency, frame rate and weather produce no sampling and no request flags (`crates/vitalis-core/tests/planner_matrix.rs`, `planner.rs`). (weather part removed)

**Checkpoint**: ✋ Shared phases complete; the macOS phases can start from here on a Mac.

**Notes**: Done. `vt_update_evaluate`, weather request/response, geocoding and the planner flags are implemented and tested through the C ABI. `evaluate` takes no cache argument (`is_due` gates the request); 404 counts as a failure cached for 30 s. The weather request has a 60 s in-flight guard inside Core. Hidden optional readings produce no flags. Weather was removed from the product on 2026-12-06 by owner decision: T050 to T052 are removed and the weather part of T053 is dropped; the weather code is deleted by the code phase, and the update check remains.

## Phase W1: Windows samplers (US-001, US-004, US-006) ✅ (~16h)

**Goal**: every Windows source of architecture Decision 13 behind the `Sampler` trait. **Independent Test**: `cargo run --example probe` prints plausible values or reasons for every source on this machine.

- [x] T054 [US1] Spike: write `crates/vitalis-sensors/examples/probe.rs` that reads each Windows source once (D3DKMT perf data per GPU, `IOCTL_DISK_PERFORMANCE` without elevation, PDH thermal zones) and record results and the chosen fallbacks in `specs/archived/vitalis-system-monitor/validation/windows-sources-spike.md` (battery part removed 2026-12-06).
- [x] T055 [P] [US1] Implement `crates/vitalis-sensors/src/windows/cpu.rs`: `GetSystemTimes` total, user and system; panel-only per-core and efficiency-class usage; frequency through a PDH query that exists only while the CPU panel is open.
- [x] T056 [P] [US1] Implement `crates/vitalis-sensors/src/windows/memory.rs`: `GlobalMemoryStatusEx` and `GetPerformanceInfo` (used, cached, commit, page file).
- [x] T057 [P] [US6] Implement `crates/vitalis-sensors/src/windows/disk.rs`: volume enumeration with stable GUID paths and the system volume, free space at most once per minute, volume-to-disk extents, read and write counters (`IOCTL_DISK_PERFORMANCE` or the fallback chosen in T054), arrival and removal.
- [x] T058 [P] [US1] Implement `crates/vitalis-sensors/src/windows/network.rs`: `GetIfTable2` filtered to hardware interfaces, primary connection type, `NotifyIpInterfaceChange` change flag.
- [x] T059 [P] [US4] Implement `crates/vitalis-sensors/src/windows/gpu.rs`: `D3DKMTEnumAdapters2`, node running time to usage, segment usage to VRAM, `KMTQAITYPE_ADAPTERPERFDATA` to temperature, clocks, power and fan, integrated or discrete kind, re-enumeration on adapter change.
- [x] T060 [P] [US1] Implement `crates/vitalis-sensors/src/windows/thermal.rs` (PDH thermal zones, hottest, `no_sensor` when none). Battery part removed 2026-12-06: no `battery.rs`.
- [x] T061 [P] [US3] Implement `crates/vitalis-sensors/src/windows/processes.rs`: `NtQuerySystemInformation(SystemProcessInformation)` deltas for top CPU, memory and I/O; per-process GPU through `D3DKMTQueryStatistics` for the top candidates only.
- [x] T062 [US1] Implement `crates/vitalis-sensors/src/windows/mod.rs` (`WindowsSampler` implementing the trait and the capability probe).
- [x] T063 [US1] Write `crates/vitalis-sensors/tests/windows_smoke.rs` (cfg windows): each source returns values or a reason, never panics, and a second sample completes within 50 ms.
- [x] T064 [US1] Write the accuracy procedure in `specs/archived/vitalis-system-monitor/validation/accuracy.md` and run it against Task Manager on this machine (SC-007), recording Pass or Fail per reading.

**Checkpoint**: ✋ All Windows sources work or report a reason on this machine.

**Notes**: Done. (Correction 2026-12-07: the CPU accuracy statement below is not a Pass. `validation/accuracy.md` records the CPU row against `% Processor Utility` as Fail, because the difference is not within 3 pp every second.) Started before S4 finished to work in parallel (the sensors crate is independent of the core). Spike results are in `validation/windows-sources-spike.md`. Decisions: `IOCTL_DISK_PERFORMANCE` works unelevated with access 0; thermal zones are accepted only between 20 and 125 degrees Celsius (this desktop's only zone reads 16.9 C, so Temperature is `no_sensor` here); GPU VRAM used is the dedicated segment RESIDENT bytes (matches Task Manager's `GPU Adapter Memory Dedicated Usage` within 0.01 pp; committed bytes did not); GPU power in watts is not reported by the drivers, so `power_w` stays empty; CPU frequency uses PDH `% Processor Performance` times the max MHz; per-process GPU needs PROCESS_QUERY_INFORMATION plus PROCESS_VM_READ and fails for protected processes; the machine has no battery (`no_hardware`). Accuracy (SC-007) in `validation/accuracy.md`: usage, memory, rates and VRAM Pass; CPU vs `% Processor Utility` (Task Manager's measure) is within 3 pp on average (2 to 4 pp) but not every second: recorded honestly, owner decision pending whether the reference is Utility or Processor Time; the sampler uses `GetSystemTimes` (Processor Time). The first MVP run measured the GPU source at about 14 ms per tick (1.39% of one core): a GPU sampler optimization task was started.

## Phase W2: Resident process and tray icons (US-001, US-002, US-007, US-008, US-011) ⏰ 🎯 MVP (~20h)

**Goal**: `Vitalis.exe` shows live, sharp, themed tray icons with states and tooltips, in efficiency mode, paused while locked or asleep. **Independent Test**: run the exe, watch icons update at 1 s, change scale and theme, lock the session, and run `measure-idle.ps1`.

- [x] T065 Create `native/windows/Vitalis.sln` with `Platform` (static library), `Vitalis` (Win32 app) and `Tests` (`tests.exe`); copy `Directory.Build.props` and `HybridCRT.props` from telaviva-oled; add `tools/windows/build-rust.ps1` (cargo build of `vitalis_core.lib`) as a pre-build step.
- [x] T066 [P] Copy `TestHarness.h` and `TestMain.cpp` from `../telaviva-oled/native/windows/Tests/` to `native/windows/Tests/`.
- [x] T067 [P] Port `AppPaths` and `Diagnostics` to `native/windows/Platform/AppPaths.{h,cpp}` and `Log.{h,cpp}` (folder `Vitalis`, log `vitalis.log`, 1 MiB rotation).
- [x] T068 [P] [US8] Port `EfficiencyController`, `IEfficiency.h` and `Win32Efficiency` to `native/windows/Platform/`, adding the panel-open hook that switches process EcoQoS off and on and `BELOW_NORMAL_PRIORITY_CLASS` at start, with a fake-based test in `native/windows/Tests/efficiency_tests.cpp`.
- [x] T069 [P] [US11] Write `native/windows/Tests/pixel_master_tests.cpp` and implement `native/windows/Platform/PixelMaster.{h,cpp}` from `PixelMasterData.h` (digits and labels at 16 px).
- [x] T070 [US11] Write `native/windows/Tests/tray_renderer_tests.cpp` with golden PNGs under `native/windows/Tests/golden/`: 16, 20, 24, 32, 40, 48 px; light and dark ink; number, bar and columns styles; two and three digits; warning and critical colors; alert color off; crisp mode with the three-digit fallback.
- [x] T071 [US11] Implement `native/windows/Platform/TrayRenderer.{h,cpp}` (Direct2D on a WIC premultiplied bitmap, DirectWrite grayscale, design README proportions, `Tokens.h` colors) to pass T070; add `tools/windows/update-golden.ps1`.
- [x] T072 [P] [US8] Write tests and implement `native/windows/Platform/IconCache.{h,cpp}` (key: indicator, text, state, style, size, theme; bounded to 64 entries; destroys `HICON`s on eviction).
- [x] T073 Port `PlatformWindow` and `SingleInstance` to `native/windows/Vitalis/Host/MessageWindow.{h,cpp}` (class `Vitalis.Resident`, mutex `Local\Vitalis.Resident`, message `Vitalis.OpenSettings`).
- [x] T074 [US1] Implement `native/windows/Vitalis/Host/CoreBridge.{h,cpp}`: `vt_create` options with separators from `GetLocaleInfoEx`, `vt_tick` with monotonic, wall and UTC offset times, `vt_layout` parsing with `Windows.Data.Json`, RAII buffers, `vt_set_locale` on `WM_SETTINGCHANGE` "intl".
- [x] T075 [US1] Implement `native/windows/Vitalis/Host/TrayHost.{h,cpp}` adapted from telaviva-oled: GUID table per indicator slot, add in layout order, modify only changed readings, delete removed ones, tooltip "name: long_text — state word", `TaskbarCreated` re-add, `NIN_POPUPOPEN`/`NIN_POPUPCLOSE` and `NIN_KEYSELECT` events, `WM_CONTEXTMENU` with Settings, About and Quit (Settings and About disabled until W4).
- [x] T076 [US1] Add the tick timer to `native/windows/Vitalis/Host/MessageWindow.cpp`: `SetCoalescableTimer` at the settings interval with 10% tolerance capped at 250 ms; on `WM_DPICHANGED`, taskbar theme or DPI change, clear the cache and redraw every icon.
- [x] T077 [US8] Port `SessionEvents` and `PowerEvents` to `native/windows/Vitalis/Host/PowerEvents.{h,cpp}` (handles owned by the object): lock, display off and suspend stop the timer and call `vt_set_activity(VT_PAUSED)`; the reverse restarts it.
- [x] T078 [P] [US12] Create `native/windows/Strings/{pt-BR,en-US}/Resources.resw` with module names, state words, tooltips, menu items, reasons and the first-run hint; write `tools/windows/resw-to-rc.ps1`; write `native/windows/Tests/strings_parity_tests.cpp`.
- [x] T079 [US1] Create `native/windows/Vitalis/Resources/Vitalis.rc` (app icon, generated string table, version info) and `native/windows/Vitalis/app.manifest` (per-monitor v2 DPI, version `0.1.0.0`).
- [x] T080 [US7] Implement `native/windows/Vitalis/Main.cpp`: single instance, EcoQoS start, core creation, tray, message loop, `--background`, flush and icon removal on quit; language from the system UI language with pt-BR fallback.
- [x] T081 [P] [US7] Port `LaunchAtLogin` to `native/windows/Platform/LoginItem.{h,cpp}` (Run value `Vitalis`) and apply `start_at_login` on start.
- [x] T082 [US11] Show the first-run pin hint (FR-015) as a tray balloon when `vt_take_first_run_hint` returns 1.
- [x] T083 [P] [US8] Write `tools/windows/measure-idle.ps1` (CPU time, private bytes and Explorer CPU over N minutes; timer wakeups while locked) and `specs/archived/vitalis-system-monitor/validation/resource-baseline.md`.
- [x] T084 [US8] Run the MVP on this machine and record SC-001, SC-005, SC-006 and SC-008 (at the current scale) in the validation files. (Note 2026-12-07: SC-006 is `Not run - needs owner` in `validation/windows-checklist.md`, and SC-008 at real scales is owner-only there; the tick covers only what the validation files record.)
- [x] T147 [US2] Network tray icon layout of 2026-12-06 (DN/UP label, vector arrow, unit letter in the number row, 4x7/3x5 pixel glyphs): catalog, TrayModel, TrayRenderer, PixelMaster, gen-assets, IndicatorsModel, tests, goldens
- [x] T148 [US2] CPU panel ring per core (sensors CPU_CORES, panel details cores and core_groups done in this change; shell card: CpuPanelContent ring card, strings pt-BR and en-US, UIA names). Implemented 2026-12-07; owner verification pending.
- [ ] T149 [US2] Network panel per-process list (sensors NET_PROCESSES, planner, panel details done; shell card NetworkPanelContent shown only when elevated, strings, UIA; owner verification of the ETW layout in an elevated run)
- [x] T150 [US2] Elevated mode: Platform/ElevatedMode, --elevated-task helper, Vitalis.Quit message, UIPI filter, mutex ACL, settings launched unelevated, start-at-login semantics, installer; settings UI by the settings layout work; owner verification of the UAC flow. Implemented 2026-12-07; owner verification pending (the UAC flow).
- [x] T151 Remove the battery from the Windows shell (tray model, panel content, settings pages, strings, tests). Implemented 2026-12-07; owner verification pending. The only other battery references are comments in the generated icon files (`Platform/ModuleIconData.h`, `VitalisSettings/ModuleIcons.xaml`, which state that battery is not emitted) and in tests.
- [x] T152 [US5] Settings window: net unit option, restore defaults per section (null patch), disk usage read by the settings process (GetDiskFreeSpaceExW), shell pages (core side done in this change). Implemented 2026-12-07; owner verification pending.

**Checkpoint**: ✋ MVP: live tray icons with states, efficiency mode and pausing, measured.

**Notes**: Done except the owner-only items. MVP verified by running `Vitalis.exe --exit-after` with a temp data dir (`VITALIS_DATA_DIR`, and `VITALIS_NO_LOGIN_ITEM=1` so the Run key is never written during tests): 6 icons added, first-run hint shown, EcoQoS on, second instance exits 0. Solution builds with `msbuild native\windows\Vitalis.sln /p:Configuration=Release /p:Platform=x64 /restore` (MSBuild at `C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe`); parallel agents use `/p:VitalisBuildRoot=...build-<name>\`; `Tests.vcxproj` alone does not build (uses `$(SolutionDir)`). The pixel master covers digits only (the design package has no label bitmaps); labels in crisp mode are drawn by the vector renderer. IconCache does not pin icons because `Shell_NotifyIcon` copies them. Tray golden tests run at 125% scale on this machine; real scale changes (SC-008) and lock/screen-off wakeups (SC-006) are `Not run - needs owner` in `validation/windows-checklist.md`. Measured baseline in `validation/resource-baseline.md` (recorded, not Pass: no fixed budget). Resident panel integration (T088, T089, T106) is in place; 3 tray renderer goldens for the network icons were generated late (see git log). T147 (network tray icons of 2026-12-06, from the owner's updated design package) is done in commit 9ececaa, with its goldens.

## Phase W3: Panels (US-003, US-004, US-013) ⏰ (~20h)

**Goal**: click panels with history, numbers and processes, accessible (a click or Enter or Space opens a panel; a click outside, Esc or a second click closes it; hovering shows only the system tooltip, decision 2026-12-06). **Independent Test**: click each indicator, change ranges, compare with Task Manager, use Narrator.

- [x] T085 [US3] Write tests and implement `vt_panel_details` per module in `crates/vitalis-core/src/panel.rs` (CPU, GPU, Memory, Disk, Network with day totals instead of processes, Temperature, Weather; envelope of contracts.md). (weather and battery parts removed)
- [x] T086 [P] [US3] Write `native/windows/Tests/chart_tests.cpp`: stacked bars, mirrored bars, overlapping lines, gaps, hover hit testing.
- [x] T087 [US3] Implement `native/windows/Vitalis/Panels/ChartRenderer.{h,cpp}` to pass T086.
- [x] T088 [US3] Implement `native/windows/Vitalis/Panels/PanelWindow.{h,cpp}`: `WS_POPUP` tool window anchored with `Shell_NotifyIconGetRect` and the monitor work area, 340 DIP wide, 8 px edge margin, DWM rounded corners and transient backdrop on Windows 11 22H2+, solid surface on Windows 10, `ID2D1HwndRenderTarget`, created on open and destroyed on close.
- [x] T089 [US3] Implement the click lifecycle in `PanelController`, `TrayHost` and the panel window (re-scoped 2026-12-07: the hover lifecycle this task first built was removed by owner decision on 2026-12-06): open on `NIN_SELECT` or `NIN_KEYSELECT`, close on a click outside, on Esc, or on a second click on the same indicator, switch module on another click; `NIN_POPUPOPEN` only logs (`TrayHost.cpp`). Call `vt_set_panel` and the EcoQoS hook.
- [x] T090 [US3] Implement `native/windows/Vitalis/Panels/PanelLayouts.{h,cpp}` for CPU, Memory, Disk (all monitored disks) and Network (day totals, latency line when enabled).
- [x] T091 [US4] Add the GPU panel layout: 1 to 4 GPUs with fixed series colors, per-GPU numbers, overlapping-line chart, processes with a GPU badge, frame rate line when enabled.
- [x] T092 [P] [US3] Add Temperature and Weather layouts (CPU pattern; weather condition and attribution text). (weather and battery parts removed)
- [x] T093 [US3] Implement the range selector (app-drawn buttons, arrow keys, 2 px focus ring), chart hover readout, period peak, history queries on range change. Reduced motion (FR-036): the panels and charts have no animation at all (`ChartRenderer.h` and `ChartGeometry.h` say so), so the rule holds because there is nothing to reduce; the helper that would read `SPI_GETCLIENTAREAANIMATION` is not called anywhere.
- [x] T094 [US13] Implement `native/windows/Vitalis/Panels/PanelAccessibility.{h,cpp}` (UI Automation fragment provider: texts, range buttons, chart summary with time window, process rows).
- [x] T095 [P] [US12] Add panel strings to both `Resources.resw` files and extend the parity test.
- [ ] T096 [US3] Validate on this machine: SC-009 click timing (logged with `QueryPerformanceCounter`), both GPUs in the GPU panel, Narrator and Accessibility Insights pass; record in `validation/windows-checklist.md`.

**Checkpoint**: ✋ Panels complete and accessible.

**Notes**: In progress. Code is done for all panels, including the UI Automation provider (`PanelAccessibility.cpp`, commit 99424e8), and the core sends `disks[].volume_id` and `fps_reason`, which the shells read. Open: T096 on this machine (SC-009 timing, both GPUs, Narrator and Accessibility Insights); Narrator and Accessibility Insights are owner-only, and the 125% clipping and the mouse-only disk rows noted earlier are not re-checked. The UI Automation run of 2026-12-06 (`validation/runs/T096-gpu-panel-2026-12-06.md`) used a build older than the provider (the dist was built at 18:58), so the panel showed an empty pane; it must be re-run on a current build with `tools/windows/validate/walk-uia.ps1`. The DWM transient backdrop was dropped because the window was invisible on Windows 11 build 26300, so the panel uses rounded corners and a solid surface. Weather was removed from the system on 2026-12-06 by owner decision.

## Phase W4: Settings application (US-005, US-006, US-007, US-012) ⏰ (~22h)

**Goal**: the TelaViva-style settings window in its own WinUI 3 process, with live preview and IPC. **Independent Test**: every option changes the tray within one interval and survives a restart (SC-011).

- [x] T097 Create `native/windows/VitalisSettings/VitalisSettings.vcxproj` adapted from `../telaviva-oled/native/windows/TelaViva/TelaViva.vcxproj` (unpackaged, self-contained, Windows App SDK 2.5.1, CppWinRT 3.0.260818.1, minimum `10.0.19045.0`) with a custom `wWinMain`, mutex `Local\Vitalis.Settings` and `--page`.
- [x] T098 [US5] Implement `native/windows/VitalisSettings/CoreSettings.{h,cpp}` (core handle with role `settings`, settings get and update, capabilities read, typed validation errors).
- [x] T099 [US5] Implement `SettingsWindow.xaml(.cpp)` with a `NavigationView` (General, Indicators, Disks, Optional, About), Mica backdrop, 880 × 640 DIP, centered on the tray's monitor, and port `Strings.cpp` (`Str(key)`, pt-BR fallback).
- [x] T100 [US7] Implement `GeneralPage.xaml(.cpp)`: start at login, update interval 1 to 10 s, crisp icon, GPU tray mode.
- [x] T101 [US5] Implement `IndicatorsPage.xaml(.cpp)`: per indicator visibility, style, order up and down (keyboard reachable), warning and critical number boxes, alert color, keep history while hidden, unavailable state with reason; live preview from `Platform/TrayRenderer` into a `SoftwareBitmap` on light and dark taskbar swatches.
- [x] T102 [US6] Implement `DisksPage.xaml(.cpp)`: volumes from capabilities, add and remove up to 8, 1 to 4 character label, choose which disk each slot shows, disconnected state.
- [x] T103 [US10] Implement `OptionalPage.xaml(.cpp)`: frame rate with permission state and the "Performance Log Users" instructions, latency (gateway or host), weather (enable, city search through `vt_geocode_*` and `WinHttpGet` off the UI thread, result choice), cost notes. (weather part removed)
- [x] T104 [US7] Port `WinHttpGet` and `UpdateChecker` to `native/windows/Platform/` and implement `AboutPage.xaml(.cpp)` (version, update check, licenses). (weather part removed)
- [x] T105 [US5] Implement `native/windows/Platform/SettingsIpc.{h,cpp}`: settings to resident `Vitalis.SettingsChanged`; resident reload, layout diff and icon re-add; resident writes `capabilities.json` and broadcasts `Vitalis.CapabilitiesChanged`; the settings window subclass refreshes.
- [x] T106 [US7] Enable Settings and About in the resident context menu (launch `VitalisSettings.exe --page`), and make a second `Vitalis.exe` start send `Vitalis.OpenSettings`.
- [x] T107 [P] [US5] Write `native/windows/Tests/ipc_tests.cpp` and `layout_diff_tests.cpp` (add, remove, reorder icons) and extend the strings parity test to settings keys.
- [ ] T108 [US12] Validate SC-011 and SC-012 on this machine and record them in `validation/windows-checklist.md`.

**Checkpoint**: ✋ Settings complete; every option takes effect live.

**Notes**: Code done for all five pages and the IPC; validation T108 not run. Foundation: CoreSettings (a fresh core handle per operation, because the core merges patches into the settings loaded at handle creation), SettingsWindow with NavigationView, SettingsIpc, merged per-area resw files. Pages: General, Indicators (live preview with TrayRenderer), Disks, Optional (frame rate and latency), About (update check through `vt_update_request` and `WinHttpGetUtf8`; the repository constant is empty so it shows 'not configured'). Runtime checks through UI Automation with `VITALIS_DATA_DIR` set to a temp folder: General, Indicators, Disks and Optional verified; About never seen on screen. Tray menu launches Settings and About (T106), second start hands over to the first. Non-ASCII literals in .cpp files must be `\u` escapes (no BOM). Windows App SDK 2.5.1 and CppWinRT 3.0.260818.1 resolved exactly; no Visual Studio workload blocker. Weather was removed from the system on 2026-12-06 by owner decision.

## Phase W5: Optional readings on Windows (US-010) ⏰ (~12h)

**Goal**: frame rate and latency work when enabled and cost nothing when disabled. **Independent Test**: enable each one, see it in its panel, disable it, confirm no thread, session or traffic remains.

- [x] T109 [P] [US10] Implement `crates/vitalis-sensors/src/windows/latency.rs`: a worker thread that exists only while enabled, `IcmpSendEcho2` with a 1 s timeout every 10 s, gateway from `GetBestRoute2`, `offline` after 3 timeouts; tests with the fake clock.
- [x] T110 [P] [US10] Implement `crates/vitalis-sensors/src/windows/fps_etw.rs`: real-time ETW session `Vitalis-FPS` on `Microsoft-Windows-DxgKrnl` present events for the foreground process, stale-session cleanup at start, stop on disable, membership check for `S-1-5-32-559` returning `needs_perf_log_users`.
- [~] T111 (removed: weather dropped by owner decision 2026-12-06) [US10] Implement weather transport in the resident process: on `VT_FRAME_WEATHER_DUE`, a threadpool work item runs `WinHttpGet` (15 s timeout) and posts the result back for `vt_weather_response`; show the `EXT` indicator.
- [ ] T112 [US10] Measure the cost of each optional reading (SC-004) and capture a full session's network traffic with `pktmon` (SC-014); record both in the validation files.

**Checkpoint**: ✋ Optional readings complete and measured.

**Notes**: In progress. The latency probe (T109) and the frame-rate session (T110) are wired in daf02ac (the samplers were added in 3e23017) through `WindowsSampler` (`crates/vitalis-sensors/src/windows/mod.rs`) and `crates/vitalis-core/src/planner.rs`, and run only while the tick plan requests them. Host-name targets are resolved with `GetAddrInfoW`, which ADR 0006 covers by its 2026-12-06 amendment. The frame-rate reading is not validated on hardware: an earlier live run got no present events from the foreground app, and Chromium-style GPU-process presenters may be missed. Open: T112. The cost of each optional reading is not measured yet (SC-004), and the `pktmon` capture (SC-014) is not run; no value is recorded. The automated runs of 2026-12-06 were invalid because the desktop session was locked (the app pauses its clock then). The settings files and scripts for the runs are in `validation/runs/settings` and `tools/windows/validate`; the owner runs them with the session unlocked. `pktmon` needs elevation, so it is also an owner run. T111 was removed with weather.

## Phase W6: Windows packaging and validation (US-007, US-008) ⏰ (~10h)

**Goal**: an installable Windows build and a full validation record.

- [x] T113 Write `scripts/build-windows.ps1` adapted from telaviva-oled (toolchain checks for VS 17.14 and SDK 10.0.26100, Rust build, msbuild, `tests.exe`).
- [x] T114 Write `packaging/windows/build-app.ps1`: `dist/Vitalis/` with both executables and the pruned Windows App SDK runtime, deterministic `Vitalis-<version>-win-x64.zip` and SHA-256.
- [x] T115 [P] Write `packaging/windows/Install-Vitalis.ps1` and `Uninstall-Vitalis.ps1` adapted from telaviva-oled (per user, Start menu shortcut, Run value, `-RemoveUserData`).
- [x] T116 Extend `.github/workflows/windows.yml` with the native job: msbuild, `tests.exe`, packaging, install and uninstall round trip, Run value removed.
- [ ] T117 [US8] Run the full Windows validation in `validation/windows-checklist.md` and `resource-baseline.md`: SC-001 to SC-014 Windows items, including 100% to 250% scale, a 24-hour run plus the simulated 7-day check, lock and sleep wakeups, restart history (SC-010).

**Checkpoint**: ✋ Windows complete and validated.

**Notes**: The build, package, install and uninstall scripts and the native job of `windows.yml` are committed (commit f89c520). The CI native job has not run on GitHub Actions yet. T117 (the full Windows validation, SC-001 to SC-014) is open, and several of its items are owner-only, as recorded in `validation/windows-checklist.md`.

## Phase M1: macOS samplers (US-001, US-004, US-006) ⏰ (~16h) — run on a Mac (status: sampler code and spike done on a Mac, 2026-12-07; the Activity Monitor comparison is still open)

**Goal**: every macOS source of architecture Decision 13 behind the `Sampler` trait.

- [x] T118 [P] [US1] Implement `crates/vitalis-sensors/src/macos/cpu.rs` (`host_processor_info`, P and E clusters from `hw.perflevel*`, panel-only frequency through IOReport).
- [x] T119 [P] [US1] Implement `crates/vitalis-sensors/src/macos/memory.rs` (`host_statistics64` app, wired and compressed; `vm.swapusage`; pressure level).
- [x] T120 [P] [US6] Implement `crates/vitalis-sensors/src/macos/disk.rs` (volumes with UUIDs, `statfs`, `IOBlockStorageDriver` statistics, mount and unmount).
- [x] T121 [P] [US1] Implement `crates/vitalis-sensors/src/macos/network.rs` (`getifaddrs` `if_data`, primary interface type).
- [x] T122 [P] [US4] Implement `crates/vitalis-sensors/src/macos/ioreport.rs` and `gpu.rs` (Apple Silicon GPU usage, frequency, power; memory in use from the accelerator statistics).
- [x] T123 [P] [US1] Implement `crates/vitalis-sensors/src/macos/hid_temps.rs` (processor and GPU temperatures for `tmp` and `gtp`). Battery part removed 2026-12-06: no `battery.rs` (`IOPSCopyPowerSourcesInfo`).
- [x] T124 [P] [US3] Implement `crates/vitalis-sensors/src/macos/processes.rs` (`proc_listpids`, `proc_pid_rusage`; per-process GPU unavailable with a reason).
- [x] T125 [P] [US10] Implement `crates/vitalis-sensors/src/macos/latency.rs` (unprivileged ICMP datagram socket, same rules as Windows).
- [x] T126 [US1] Implement `crates/vitalis-sensors/src/macos/mod.rs`, extend `examples/probe.rs` and `tests/macos_smoke.rs`, and record `validation/macos-sources-spike.md`.

### macOS checklist M1 (execute on a Mac; status: partly Pass, see `validation/macos-checklist.md`)

- [x] `cargo test --workspace --locked` passes on Apple Silicon, macOS 14 or later. Pass on macOS 27.2.1 only; macOS 14 not run.
- [x] `cargo run -p vitalis-sensors --example probe` reports every source or its reason; results recorded in `validation/macos-sources-spike.md`.
- [ ] Readings match Activity Monitor within SC-007 tolerances; recorded in `validation/accuracy.md` (macOS column). Not run.
- [x] Frame rate reports `unsupported_os`. Pass on macOS 27.2.1. Per-process network is read from NetworkStatistics (ADR 0007 amendment of 2026-12-07); its comparison with `nettop` is Not run.

**Checkpoint**: ✋ macOS sources complete. (gate partly met: Activity Monitor comparison Not run)

**Notes**: Built and checked on a Mac on 2026-12-07 (Apple M5 Pro, macOS 27.2.1, Xcode 27.2, Rust 1.100.1). The test-first rule was followed per module by the workers, with some exceptions. The ADR 0007 exception for the private IOReport and IOKit HID APIs still awaits the owner; the amendment of 2026-12-07 in the ADR records the status as Proposed. `mach2` stays a dependency (used by `cpu.rs` and `memory.rs`). A clippy lint of Rust 1.100 in `crates/vitalis-core/src/history/tiers.rs` failed the gate at the previous commit too; it is fixed here. The cost optimization of 2026-12-07 (temperature and GPU detail reads) and the measured costs are in `validation/macos-sources-spike.md`. Follow-ups: the Activity Monitor comparison (SC-007) and the other macOS versions (14 to 26).

## Phase M2: macOS menu bar and popovers (US-001, US-002, US-003, US-008, US-012, US-013) ⏰ (~22h) — built on a Mac (2026-12-07); the checklist is Not run

**Goal**: one menu bar item per indicator in every allowed format, click popovers with history.

- [x] T127 Create `native/macos/Vitalis.xcodeproj` and `native/macos/Vitalis/Info.plist` (`LSUIElement`, `LSMinimumSystemVersion` 14.0, bundle id `com.vitalis.monitor`, `CFBundleDevelopmentRegion` pt-BR), the bridging header, a build phase linking `libvitalis_core.a` for `aarch64-apple-darwin`, and `scripts/build-macos.sh`. The project is generated by XcodeGen 2.49 from `native/macos/project.yml` and committed with it (ADR 0012).
- [x] T128 [US1] Implement `native/macos/Vitalis/CoreBridge.swift` (options with locale separators, tick, layout, panel details, history queries, buffer release).
- [x] T129 [US1] Write golden-image tests in `tools/tests/test-menubar-renderer.sh` and implement `native/macos/Vitalis/MenuBarRenderer.swift` (chart, read/write, columns, bars, ring, glyph, text; template images; 18 pt height; 1x and 2x).
- [x] T130 [US1] Implement `native/macos/Vitalis/StatusItems.swift` (one `NSStatusItem` per indicator in order, update only changed items, accessibility labels with name, value and state).
- [x] T131 [US8] Implement the clock and activity in `AppDelegate.swift`: `DispatchSourceTimer` with leeway, `NSWorkspace` sleep, wake, screen and session notifications to `vt_set_activity`, `.utility` QoS, App Nap allowed while no popover is open.
- [x] T132 [US3] Implement click popovers (rule of 2026-12-06, as FR-017): a click on a status item, or Enter or Space on a focused one, opens a transient `NSPopover`; a click outside, Esc, or a second click on the same item closes it; the status item's tooltip is the only hover feedback; `vt_set_panel`.
- [x] T133 [US3] Implement `native/macos/Vitalis/PopoverPanels/*.swift` for all modules with SwiftUI `Canvas` charts (stacked, mirrored, lines), range selector, hover readout, reduce motion.
- [x] T134 [P] [US12] Create `native/macos/Vitalis/{pt-BR,en-US}.lproj/Localizable.strings` and a parity test script in `tools/tests/`. The tables are `Localizable`, `Popover`, `Panels` and `Settings`; the parity check passes (290 keys in both languages). The strings are not checked on screen.
- [x] T135 [US7] Add the item menu with Settings, About and Quit.

### macOS checklist M2 (execute on a Mac; status Not run)

- [ ] Every indicator appears in every allowed format, in light and dark menu bars, at 1x and 2x (golden tests pass).
  automated: `tools/tests/test-menubar-renderer.sh` passed on 2026-12-07. Not seen on screen.
- [ ] Popovers open within 150 ms of a click (SC-009) and close on a click outside, Esc, or a second click on the same item.
- [ ] Lock, display sleep and system sleep stop the timer; wake resumes without catch-up (SC-006).
- [ ] VoiceOver reads name, value and state of each item and chart (FR-036).
- [ ] Idle CPU and memory measured and recorded in `resource-baseline.md` (macOS column, SC-001 to SC-003).

**Checkpoint**: ✋ macOS indicators and popovers complete. (gate not met: hands-on checklist Not run)

**Notes**: Built on a Mac on 2026-12-07 (Apple M5 Pro, macOS 27.2.1, Xcode 27.2). The checklist above is Not run. Deviations and limits:

- T127: `scripts/build-macos.sh` regenerates the project with XcodeGen when XcodeGen is installed; otherwise it builds the committed project (ADR 0012).
- T128: `vt_tick` takes the UTC offset in minutes, as `include/vitalis_core.h` says.
- T130: the status items are created last slot first, because macOS adds a new item to the left of the existing ones. The order on screen matches the indicator order, but the creation order is not the one the task text gives.
- T129: the renderer draws the `columns` format, although the catalog lists it for no macOS module. The chart and bar formats use the five columns of the reading. The disk read and write bars read the core history and fall back to flat ticks when no series exists; whether the core records disk history for a visible disk slot on macOS is not confirmed.
- T133: macOS records only the `mem.used` history series, with no cached, app, wired or compressed series, and no memory pressure number is shown.

## Phase M3: macOS settings, optional readings and packaging (US-005, US-006, US-007, US-010) ⏰ (~16h) — built on a Mac (2026-12-07); the checklist is Not run

- [x] T136 [US5] Implement `native/macos/Vitalis/Settings/` (SwiftUI window like TelaViva OLED, fixed size, tabs General, Indicators, Disks, Optional, About) calling the same core handle (no IPC on macOS).
- [x] T137 [US5] Implement the Indicators tab with the live preview from `MenuBarRenderer`, and the Disks tab.
- [x] T138 [US10] Implement the Optional tab (frame rate shown unavailable, latency). (Weather removed 2026-12-06 by owner decision: no geocoding, no `URLSession` weather request and no `VT_FRAME_WEATHER_DUE` transport.)
- [x] T139 [US7] Implement the About tab (update check through `URLSession`, attribution, licenses) and start at login with `SMAppService.mainApp`.
- [x] T140 Write `packaging/macos/build-app.sh` (ad-hoc codesign, `ditto` zip) and add `Info.plist` to the version consistency test.
- [x] T141 Extend `.github/workflows/macos.yml` with the native arm64 job (build, `tools/tests`, package smoke test). CI not run: there is no remote yet, and the macOS sources are not committed.

### macOS checklist M3 (execute on a Mac; status Not run)

- [ ] Every Settings option changes the menu bar within one interval and survives a restart (SC-011).
- [ ] Every string exists in pt-BR and en-US; another system language falls back to pt-BR (SC-012).
  automated: the parity check passes (290 keys in both languages, 2026-12-07). The fallback to pt-BR and the on-screen check are not run.
- [ ] Network capture shows only the update check, plus latency while enabled (SC-014).
- [ ] History survives app and system restarts (SC-010).
- [ ] Full macOS pass of `validation/macos-checklist.md` with every applicable success criterion marked Pass or Fail.

**Checkpoint**: ✋ macOS complete and validated. (gate not met: hands-on checklist Not run)

**Notes**: Built on a Mac on 2026-12-07; the checklist above is Not run. Deviations and limits:

- T136: the Settings window is SwiftUI, 880 x 640 pt, with the tabs General, Indicators, Disks, Optional and About. It calls the same core handle; there is no IPC.
- Omitted on macOS: the crisp tray icon, the elevated mode, and weather (removed from the product, T138).
- T139: start at login goes through `SMAppService` behind a protocol; the environment variable `VITALIS_NO_LOGIN_ITEM=1` makes it inert. The update check runs through `URLSession`: the core builds and parses the request and the answer, and no request is sent while the repository constant is empty. The About tab shows the licenses from the bundled `THIRD-PARTY-NOTICES.md`.
- T140: the app is signed ad-hoc (`codesign --sign -`), without a Developer ID, and it is not notarized. The zip is written with `ditto --norsrc`, so it holds no AppleDouble (`._`) entries. `Info.plist` is in the version consistency test. ADR 0007 is still Proposed.
- T141: the `native` job of `macos.yml` has not run on GitHub Actions, because there is no remote yet and the macOS sources are not committed.

## Final Phase: Polish ⏳ (~6h)

Run after W6 for the Windows release; refresh after M3.

- [ ] T142 [P] Write `docs/user-guide.md` (indicators, panels, settings, optional readings and their cost, privacy and network use, pinning tray icons on Windows 11).
- [ ] T143 [P] Complete `api.md` with every ABI function, struct and status code.
- [ ] T144 [P] Update `README.md` (install, build) and the `CHANGELOG.md` `Unreleased` entry.
- [ ] T145 Reconcile `ARCHITECTURE.md`, `AGENTS.md` and the ADRs with what was built; add `## Amendment` sections where a decision changed.
- [ ] T146 Run `/codeadvisor-dev:finalize` when the platform phases in scope are validated (Windows now; macOS checklists noted as pending until run).

**Notes**: Weather was removed from the product on 2026-12-06 by owner decision; the Polish documents (user guide, API, README, CHANGELOG) must not describe it. The battery indicator was removed on 2026-12-06 too (owner decision: Windows and macOS have a native one); its Windows shell removal is T151, and the core, sensors, generator and documents are done without it.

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

Status at commit 9ececaa. A task counts as implemented when its code is committed and its automated tests pass. A task whose own text needs a hardware run stays open until a validation record marks it done.

- S1 to S4 ✅; W1 ✅.
- W2 ⏰: implemented. Open in `validation/windows-checklist.md`: SC-005 (panel-open half), SC-006 and SC-008 at real scales (the last two are owner-only).
- W3 ⏰: implemented. Open: T096 (SC-009 click timing, both GPUs, Narrator and Accessibility Insights; owner-only for the screen readers).
- W4 ⏰: implemented. Open: T108 (SC-011, SC-012).
- W5 ⏰: T109 and T110 implemented and wired. Open: T112 (SC-004 cost, SC-014 capture).
- W6 ⏰: T113 to T116 implemented. Open: T117 (full Windows validation). The CI native job has not run on GitHub Actions yet.
- M1 ⏰: implemented on a Mac (2026-12-07); its checklist is partly Pass, and the Activity Monitor comparison is open.
- M2 ⏰ and M3 ⏰: implemented on a Mac (2026-12-07), with their automated checks passing there. Their checklists are Not run until someone executes them on a Mac. The CI native job has not run on GitHub Actions yet.
- Polish ⏳: T142 to T146 untouched. It runs after W6 for the Windows release, and it is refreshed after M3.
