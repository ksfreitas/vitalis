# Architecture: Vitalis, a lightweight system monitor for Windows and macOS

**Feature**: Vitalis system monitor **Date**: 2026-12-05 **Branch**: `vitalis-system-monitor` **Specs**: [spec.md](spec.md), [contracts.md](contracts.md)

## Summary

Vitalis is a Rust core with thin native shells. The core owns settings, the metric catalog, thresholds and states, number formatting, history, daily totals and the optional network features' logic; a sibling Rust crate owns the platform samplers. The shell owns the clock, the OS surfaces (tray icons or menu bar items, panels, settings window), power and session events, and HTTP. On Windows the always-running process is plain Win32 with Direct2D drawing and no XAML; the WinUI 3 settings window runs in a separate process that exists only while it is open. On macOS one Swift/AppKit process hosts menu bar items, popovers and a SwiftUI settings window.

## Technical Context

**Language/Stack**: Rust (edition 2021, rust-version 1.80 from the `[workspace.package]` of the root `Cargo.toml`; an earlier note said 1.75, corrected 2026-12-07; toolchain here 1.99.1) for `crates/`; C++20 with MSVC v143 (VS 2022 17.14, Windows SDK 10.0.26100) for `native/windows/`; Swift 5.10+ with AppKit and SwiftUI (Xcode project) for `native/macos/`.
**Key Dependencies**: Rust: `serde`, `serde_json` (as telaviva-oled), `windows-sys` (Windows samplers, MIT/Apache-2.0), `libc` and `mach2` (macOS samplers). Windows: Win32, Direct2D, DirectWrite, WIC, DWM, UI Automation, WinHTTP, IP Helper, ETW (optional FPS); Windows App SDK (WinUI 3) for the settings process only, self-contained and unpackaged as in telaviva-oled. macOS: AppKit, SwiftUI, IOKit, URLSession.
**Storage**: `settings.json` (core-owned, versioned JSON), `state.json` (first-run flags, daily network totals), `history.vtr` (fixed-size tiered round-robin file, see Decision 5), `capabilities.json` (Windows only, written by the resident process for the settings process), `vitalis.log` (Windows, rotated at 1 MiB) or unified logging (macOS). Folder: `%LOCALAPPDATA%\Vitalis\` and `~/Library/Application Support/Vitalis/`.
**Testing**: `cargo test` with fake samplers and a fake clock; header contract test for the C ABI; C++ `tests.exe` with the telaviva-oled `CHECK` harness (renderer golden images, icon cache, IPC, string parity); Swift test executables compiled by scripts (telaviva-oled pattern); validation documents with "Not run / Pass / Fail" for hardware, accuracy and resource measurements.
**Platform**: Windows 10 22H2 and Windows 11, x64; macOS 14+ on Apple Silicon.

## Technical Decisions

### Decision 1: Two processes on Windows, WinUI 3 only in the settings process

**What**: `Vitalis.exe` is the resident process: a Win32 app with a hidden message window, the tray icons, the panels and the core. It never loads XAML or the Windows App SDK. `VitalisSettings.exe` is a WinUI 3 app (unpackaged, self-contained, as in telaviva-oled) that the resident process launches on "Settings" and that exits when its window closes.
**Why**: The owner chose WinUI 3 for UI parity with TelaViva OLED (Q8) and chose "the minimum possible" for resource use (Q5). Loading the XAML framework costs tens of MiB that cannot be unloaded from a process. Keeping it in a short-lived process gives the TelaViva-style settings window and a resident process with only Win32, Direct2D and the core loaded.
**Alternatives Considered**: (a) WinUI 3 in the resident process (telaviva-oled layout): simplest, but the XAML runtime stays resident forever. (b) Win32 settings window: lightest, but goes against Q8. (c) XAML Islands in a Win32 host: same resident cost as (a).
**Trade-offs**: Two executables and a small IPC contract (Decision 8). Opening Settings takes a process start (acceptable: it is not on a hot path). The settings live preview needs the tray renderer in a shared static library.

### Decision 2: Panels are Win32 popups drawn with Direct2D

**What**: Each panel is a `WS_POPUP` tool window anchored to the tray icon rectangle (`Shell_NotifyIconGetRect`), with DWM rounded corners and the system transient backdrop on Windows 11 22H2+ (`DWMWA_SYSTEMBACKDROP_TYPE`), a solid `surface` fill with a 1 px border on Windows 10. Content (values, charts, process bars, range selector) is drawn with Direct2D and DirectWrite using the design tokens. The window is created when the panel opens and destroyed when it closes.
**Why**: The design package says the system draws only the frame and Vitalis draws the panel content (rings, charts, bars); with Decision 1 there is no XAML in the resident process. Direct2D is already loaded for tray icons, so panels add only a window and a render target while open (FR-031).
**Alternatives Considered**: WinUI 3 flyouts (rejected by Decision 1); GDI (no antialiasing with alpha, poor text).
**Trade-offs**: Accessibility must be provided by hand: a small UI Automation fragment provider exposes the panel's text items, the chart summary, the range buttons and the process rows (FR-036). The range selector is an app-drawn control with the 2 px `focus` ring.

#### Amendment 2026-12-06: panel frame and accessibility

As built, the panel does not use the transient backdrop (`DWMWA_SYSTEMBACKDROP_TYPE`). Its client area is filled with the `surface` color on every system, and DWM rounds the corners on Windows 11 22H2 and later. The reason is recorded in `native/windows/Vitalis/Panels/PanelWindow.cpp`. The UI Automation provider is created at the first `WM_GETOBJECT` and raises events only while a client listens. A text-only change is throttled to one event per 5 s, and a change of structure is raised at once. The provider's content comes from the pure model `Platform/PanelA11yModel`.

### Decision 3: Samplers live in Rust, one crate per concern

**What**: `crates/vitalis-sensors` implements a `Sampler` trait per source with `#[cfg(windows)]` and `#[cfg(target_os = "macos")]` modules and a `fake` module for tests. `crates/vitalis-core` holds all platform-free logic and the C ABI, and depends on `vitalis-sensors` only through the trait.
**Why**: The owner asked for a Rust core, and most of the work of a monitor is sampling. Putting samplers in Rust lets the Windows and macOS shells stay thin (only surfaces and events) and lets the core be tested with fakes. Keeping them in a separate crate satisfies SC-013: `vitalis-core` builds and tests with no platform code.
**Alternatives Considered**: Samplers in each shell (telaviva-oled's "shells own OS observations"): duplicates the hot path in C++ and Swift and pushes raw data across the ABI every tick.
**Trade-offs**: Deviates from a telaviva-oled pattern; recorded as an ADR. `windows-sys` and IOKit bindings are unsafe code to review carefully.

### Decision 4: The shell owns the clock; the core is synchronous

**What**: The shell runs one coalescable timer at the update interval (Windows: `SetCoalescableTimer` on the message-window thread with a tolerance of 10% of the interval, capped at 250 ms; macOS: `DispatchSourceTimer` on the main queue with the same leeway) and calls `vt_tick`. The core samples what is needed, updates history and returns a frame. The core starts no thread of its own. The only extra threads belong to optional readings while they are enabled: the ICMP prober (one probe every 10 s), the ETW frame-rate consumer and, while the Network panel is open in the elevated mode, the ETW consumer of the per-process network list (thread `vitalis-net`, ETW session `Vitalis-NET`; ADR 0009).
**Why**: Timers that tolerate coalescing let the OS batch wakeups (lightness), and the shell already receives the lock, display and sleep events that pause the clock (FR-030). One thread calling the core means no locks in the hot path.
**Alternatives Considered**: A core thread with `std::thread::sleep` (cannot coalesce, needs synchronization with the UI thread); threadpool timers (telaviva-oled `Scheduler`) marshalling to the UI thread (one more hop for every tick).
**Trade-offs**: The shell must call the core from a single thread; the header documents it and the core checks it in debug builds.

### Decision 5: History in a fixed-size tiered round-robin file written by the core

**What**: `crates/vitalis-core/src/history/` stores, per series, three tiers of buckets (`avg`, `max` as `f32` plus a `u32` slot stamp): 10 s × 360 (1 h), 1 min × 1440 (24 h), 10 min × 1008 (7 days). The file `history.vtr` has a small index (series keys and offsets) and fixed-size rings; its size depends only on the number of series (about 33 KiB per series on disk). Completed buckets are kept in memory and written in place every 5 minutes, on suspend, lock and exit. A bucket is valid only if its stamp matches its slot, so a torn or stale write reads as a gap, never as wrong data. The index is replaced atomically when a series is added. Queries read only the requested tier from the file (OS cache) and downsample to the number of bars the shell asks for.
**Why**: The owner wants persistent, fast and very light history and allowed an embedded database (Q4). The data has a fixed shape and fixed retention, which is exactly what a round-robin store is: O(1) writes, no deletes or compaction, bounded size by construction, no dependency. The resident size is not measured.
**Alternatives Considered**: SQLite via `rusqlite` (bundled C library, page cache, WAL and retention deletes add writes and memory); `redb` (pure Rust, but copy-on-write B-tree pages make each commit write at least several 4 KiB pages); in-memory only (fails Q4).
**Trade-offs**: A custom format needs its own tests (crash, corruption, clock changes, schema growth). It is versioned in its header; a newer or unreadable file is kept aside and replaced (FR-022c).

### Decision 6: The C ABI has a binary hot path and a JSON cold path

**What**: `include/vitalis_core.h` (`VT_CORE_ABI_VERSION 1u`) is hand-written as in telaviva-oled. Every tick returns a pointer to a core-owned `VtFrame` of fixed-size `VtReading` structs (value, state, short formatted text, last five samples for the columns style, a changed flag), valid until the next call. Layout, settings, capabilities, panel details and history queries are cold-path calls: JSON or a typed binary buffer freed with `vt_buffer_free`. All exports wrap `catch_unwind` and validate the handle.
**Why**: A JSON snapshot every second (telaviva-oled style) means allocation and parsing on the hottest path. A POD frame costs nothing to read from C++ or Swift. Cold paths keep the flexibility and the versioning of JSON.
**Alternatives Considered**: JSON snapshots only (simpler, but steady garbage every tick); cbindgen-generated header (telaviva-oled chose hand-written headers with a contract test).
**Trade-offs**: Struct layout is part of the ABI; the header contract test checks sizes and offsets.

### Decision 7: Tray icons drawn per exact pixel size with Direct2D, cached

**What**: `native/windows/Platform/TrayRenderer` draws one indicator into a 32-bit premultiplied ARGB WIC bitmap at the size from `GetSystemMetricsForDpi(SM_CXSMICON, dpi)`, with DirectWrite (Segoe UI Variable Text, Segoe UI on Windows 10), grayscale antialiasing, integer baselines and the proportions of the design README (label 34% of height, number 64% or 56% with three digits, baseline 6% from the bottom). The "crisp icon" option blits the 3 × 5 pixel master at 16 px. Ink follows the taskbar theme (`SystemUsesLightTheme`). Icons are converted with `CreateIconIndirect` and cached by (indicator, text, state, style, size, theme); an unchanged reading is never redrawn (FR-014). Each indicator owns a stable GUID derived from a fixed table (`cpu`, `gpu`, `gtp`, `vram`, `mem`, `disk` slots 0 to 7, `net.down`, `net.up`, `tmp`, GPU slots 0 to 3; the battery slot `bat` was removed on 2026-12-06, see the amendment in Decision 13), so Windows remembers pinned icons.
**Why**: FR-010, FR-011 and SC-008. The renderer is a UI-free static library, so the settings process reuses it for the live preview and `tests.exe` can compare golden images at every scale.
**Alternatives Considered**: GDI text into a DIB (loses alpha on transparent backgrounds); pre-rendered icon sets (cannot cover every value, scale and theme).
**Trade-offs**: Direct2D and DirectWrite stay loaded in the resident process (a few MiB, measured in SC-001).

#### Amendment 2026-12-06: network tray icon

The network icons (`net.down`, `net.up`) follow the owner's updated design package. The label row is a solid arrow drawn as geometry by the shell, followed by `DN` (download) or `UP` (upload); the font's arrow character is never used. The arrow is 30% of the icon height and 26% of its width; its stem is 18% of the arrow width (at least 1 px) and its head is 60% of the arrow height. The number row is the value with its binary unit letter glued to it in the same size (`25K`, `181K`, `2M`), at 58% of the icon height, or 50% when the text has four characters. In crisp mode at 16 px, the number row uses a 16 px pixel master with two glyph sets, 4 × 7 digits for 2 or 3 characters and 3 × 5 digits for 4 characters, generated by `tools/gen-assets` from `tools/gen-assets/data/net-glyphs.json` (T147). Provenance of these values: the reference implementation in the owner's design package, `components/bundle.js`. The core sends only the label (`DN` or `UP`) and the unit letter (`unit_letter` in contracts.md); the shell does the drawing. These are Windows tray labels; the macOS menu bar is unaffected.

#### Amendment 2026-12-06: crisp network icon at 16 px

As built, in crisp mode at 16 px a network icon whose text the pixel tables cover is drawn whole by the pixel master. `DrawNetLabel16` draws the arrow and the `DN` or `UP` letters, and `DrawNetNumber16` draws the value with its unit letter. The vector drawing is used for every other network icon and at every other size. The code is in `native/windows/Platform/TrayRenderer.cpp` and `PixelMaster.cpp`.

### Decision 8: Settings IPC through the file system and registered window messages

**What**: Only `VitalisSettings.exe` writes `settings.json`, through the core (`vt_settings_update`), which validates and writes atomically. After a write it posts the registered message `Vitalis.SettingsChanged` to the resident message window (found by its class name); the resident process calls `vt_settings_reload` and re-lays out its icons. The resident process writes `capabilities.json` (available modules, reasons, GPUs, disks, frame-rate permission) at start and on hardware change, and broadcasts `Vitalis.CapabilitiesChanged` (`PostMessage(HWND_BROADCAST)`), which the settings window handles if it is open. On macOS settings and indicators share one process and one core handle, so no IPC exists there. The resident process writes only `state.json` and `history.vtr`. Single instance for each process uses a named mutex in the `Local\` namespace; a second `Vitalis.exe` start asks the first to open Settings.
**Why**: A single writer per file removes write conflicts; window messages are the lightest cross-process signal and need no listener thread.
**Alternatives Considered**: Named pipe (needs a server thread in the resident process); settings inside the resident process (Decision 1).
**Trade-offs**: The settings process cannot show live readings in the preview; it uses sample values, as the design package mockups do.

### Decision 9: Strings, language and number formatting

**What**: Each shell owns its strings (telaviva-oled ADR 0015). Windows has one source per language, `native/windows/Strings/{pt-BR,en-US}/Resources.resw`, used directly by the settings process and converted at build time to a `STRINGTABLE` resource for the resident process by `tools/windows/resw-to-rc.ps1`. The language follows the system UI language; anything other than pt-BR or en-US falls back to pt-BR (Q6). The core formats numeric readouts (unit scaling, binary units, digits, decimal and grouping separators passed by the shell at creation and on locale change); state words, labels and sentences come from the shell's strings.
**Why**: One translation source per platform, no runtime resource framework in the resident process, and identical number formatting on both platforms (FR-009) tested once in Rust.
**Alternatives Considered**: MRT Core in the resident process (pulls in the Windows App SDK); formatting in each shell (duplicated logic).
**Trade-offs**: A build step and a parity test (`tests.exe` checks that both languages have the same keys).

#### Amendment 2026-12-06: string files

As built, the Windows strings are split by area. Each language has several `.resw` files (for example `Settings.Indicators.resw` and `Panels.Gpu.resw`) plus `Resources.resw`, under `native/windows/Strings/{pt-BR,en-US}/`, instead of one `Resources.resw` per language. The two languages are compared by the parity test in `native/windows/Tests/strings_parity_tests.cpp`.

### Decision 10: Efficiency mode and pausing

**What**: The resident process turns on EcoQoS (`SetProcessInformation(ProcessPowerThrottling)` with execution-speed throttling and timer-resolution ignoring) and `BELOW_NORMAL_PRIORITY_CLASS` at start, and turns EcoQoS off only while a panel is open. It does not use idle priority, so readings keep updating under full CPU load. On session lock, display off (`GUID_SESSION_DISPLAY_STATUS`, as in telaviva-oled `SessionEvents.cpp`) and suspend, the shell stops the timer and calls `vt_set_activity(PAUSED)`, which flushes history; on resume it restarts the timer and the core records a gap instead of catching up. On macOS the tick runs at `.utility` QoS, App Nap is allowed while no popover is open, and `NSWorkspace` sleep, wake and screen notifications pause the clock.
**Why**: FR-030, FR-033, FR-034 and SC-005. telaviva-oled already uses EcoQoS while idle (`native/windows/Platform/EfficiencyController.cpp`, ADR 0020).
**Alternatives Considered**: Idle priority class (the monitor would freeze when the user most needs it).
**Trade-offs**: Task Manager may not show the green leaf, which it reserves for its own combination; SC-005 checks EcoQoS directly.

### Decision 11: Sampling only what is visible

**What**: The core computes, from settings and the open panel, the set of sources to sample on each tick: indicator values for visible indicators (and modules with "keep history while hidden"), panel-only secondary numbers (frequency, per-core class usage, commit, GPU clocks and fans) only while that panel is open, and process lists only while a panel showing them is open (FR-021). Slow-changing values use event sources where the platform has them (network connection type via interface change notifications; the battery, which used power notifications, was removed on 2026-12-06, see Decision 13) and are sampled at most once per minute otherwise (disk space).
**Why**: FR-029 and the owner's "disable to make it lighter" intent (Q9).
**Alternatives Considered**: Sample everything every tick (simpler, wasteful).
**Trade-offs**: The source planner is a small state machine with tests per combination.

### Decision 12: Optional network features follow the telaviva-oled update pattern

**What**: The core decides when a request is due and builds it (URL), the shell performs HTTPS with WinHTTP or URLSession and hands back status and body, and the core parses, validates and caches. This covers the About update check (GitHub `releases/latest`, cached 6 h on success, 30 s on failure, as in telaviva-oled). Latency is ICMP from `vitalis-sensors` (Windows `IcmpSendEcho2` to the default gateway from `GetBestRoute2` or a user host; macOS unprivileged ICMP datagram socket). Each network use gets an ADR. The only network uses are the update check and the latency probe. Weather (Open-Meteo forecast and geocoding) was removed by owner decision on 2026-12-06; it is no longer part of the design.
**Why**: FR-026, FR-026a, F2, SC-014; one HTTP stack per platform, already proven in telaviva-oled.
**Alternatives Considered**: A Rust HTTP client with TLS (adds a large dependency tree and certificate handling).
**Trade-offs**: HTTP code exists in both shells; it is small and copied from telaviva-oled.

#### Amendment 2026-12-06: host name lookup of the latency probe

When the latency target is a host name, the probe resolves it with `GetAddrInfoW` (IPv4 only). This DNS query belongs to the latency use. The gateway and an IPv4 literal are not looked up. The address is kept for 5 minutes, and a failed lookup is not kept. The rules are in the ADR 0006 amendment of 2026-12-06.

#### Amendment 2026-12-07: update check is user-initiated and not cached by the core

Owner decision, recorded 2026-12-07. This amendment replaces the cache window stated in the Decision text above ("cached 6 h on success, 30 s on failure"). The About update check runs only when the user acts: the About page runs it when the page opens, and "Check now" runs it again (`VitalisSettings/AboutPage.xaml.cpp`, the comment on the `Loaded` handler). The core keeps no cache window and sends every user-initiated check (`crates/vitalis-core/src/net/update.rs`, module comment). The outcome is stored only as `update_cache` in `state.json`, and the core does not use it to decide when to check again.

### Decision 13: Platform sources

**What**: Windows sources (all without administrator rights or drivers, except the per-process network list, which needs the optional elevated mode of ADR 0010; see the amendment of 2026-12-06 below the table):

| Reading | Source |
|---|---|
| CPU total, user, system | `GetSystemTimes` |
| Per-core and efficiency class (panel only) | `NtQuerySystemInformation(SystemProcessorPerformanceInformation)` + `GetSystemCpuSetInformation` (`EfficiencyClass`) |
| CPU frequency (panel only) | PDH `\Processor Information(_Total)\% Processor Performance` × `CallNtPowerInformation(ProcessorInformation)` max MHz; the PDH query exists only while the panel is open |
| Memory | `GlobalMemoryStatusEx`, `GetPerformanceInfo` (commit, cache) |
| Disk space | `GetDiskFreeSpaceExW` per monitored volume, at most once per minute and on volume arrival |
| Disk read/write | `IOCTL_DISK_PERFORMANCE` per physical disk; volume-to-disk map from `IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS` |
| Network rates and day totals | `GetIfTable2` octet counters, filtered to hardware interfaces; `NotifyIpInterfaceChange` for connection changes |
| GPU usage, VRAM | `D3DKMTEnumAdapters2`, `D3DKMTQueryStatistics` (node running time, segment usage) |
| GPU temperature, clocks, power, fan | `D3DKMTQueryAdapterInfo(KMTQAITYPE_ADAPTERPERFDATA)` (WDDM 2.4+); missing fields show "—" |
| Temperature | PDH `\Thermal Zone Information(*)\Temperature` (hottest zone); unavailable if no zone reports |
| Battery | `GetSystemPowerStatus` + `RegisterPowerSettingNotification(GUID_BATTERY_PERCENTAGE_REMAINING)` |
| Processes (panel only) | `NtQuerySystemInformation(SystemProcessInformation)` for CPU time, memory and I/O; `D3DKMTQueryStatistics` per process for GPU |
| Frame rate (optional) | ETW real-time session on `Microsoft-Windows-DxgKrnl` present events for the foreground process; needs "Performance Log Users" |
| Latency (optional) | `IcmpSendEcho2` |

macOS sources: `host_processor_info` (per-core ticks, the core class of each performance level from its `hw.perflevelN.name`, see `contracts.md`), `host_statistics64` (memory), `sysctl vm.swapusage` and `kern.memorystatus_vm_pressure_level`, IOKit `IOBlockStorageDriver` statistics (disk I/O), `statfs` (space), `getifaddrs` `if_data` (network), IOReport (Apple Silicon GPU usage, frequency, power), `IOHIDEventSystemClient` temperature services (processor and GPU temperatures; private API, precedent telaviva-oled ADR 0007), IOKit `IOPSCopyPowerSourcesInfo` (battery), `proc_pid_rusage` (processes). Per-process network traffic is not available without privileges on either platform; the Network panel shows the day totals in that space (spec FR-018).
**Why**: Lowest-cost public sources that Task Manager and Activity Monitor themselves rely on; no WMI (heavy COM service), no kernel driver (Q2, FR-032).
**Alternatives Considered**: PDH for everything (simpler, more CPU per query and heavy wildcard instances for GPU); WMI (much heavier); LibreHardwareMonitor driver (rejected by Q2).
**Trade-offs**: Thermal zones on desktops are often missing or not the CPU package; the module then shows as unavailable, which is the agreed behavior. `IOCTL_DISK_PERFORMANCE` and `D3DKMT` field availability must be validated on this machine (Phase W1 spike).

#### Amendment 2026-12-06: frame rate of helper processes

The frame rate (Frame rate (optional) in the table above) counts the presents of the foreground app's helper processes, not only of the process that owns the foreground window. A browser or an Electron app presents from a helper process (the Chrome GPU process, for example), so the owner alone reads 0. The set is every process whose image file name equals the file name of the foreground process, compared without case. The reading is the busiest process of that set, not the sum of the set, because one process presents the frames of all its windows and a sum would count them twice. The set is refreshed when the foreground executable changes or every 5 seconds, and only while the frame-rate option is on. The exclusions are unchanged: Vitalis, `VitalisSettings.exe` and `explorer.exe` read 0, and so does a missing foreground window. An image name that cannot be read counts the owner alone. Apps whose frames come from another process (UWP apps under `ApplicationFrameHost.exe`, Windows Terminal under `OpenConsole.exe`) are not checked on this machine yet.

Trade-off: the set comes from `EnumProcesses` and one `QueryFullProcessImageNameW` per process, because the crate enables those `windows-sys` features already. A ToolHelp process snapshot returns every name in one call and is the cheaper option; it needs a `windows-sys` feature that the crate does not enable yet, so it can replace this method later as a further amendment.

#### Amendment 2026-12-06: per-process network list

The Network panel lists the processes that use the network (`NET_PROCESSES`). The source reads the ETW provider `Microsoft-Windows-Kernel-Network` only while that panel is open, and only in an elevated process (the optional mode of ADR 0010). Without elevation it reports `needs_elevation` and starts nothing. It is a panel-only source, like the process lists of the other panels. See ADR 0009.

#### Amendment 2026-12-06: battery indicator removed

The battery indicator is removed from the product by owner decision (2026-12-06): Windows and macOS already have a native battery indicator (spec Decision 10). The battery source is removed with it: the `Battery` row of the Windows sources table (`GetSystemPowerStatus` with `GUID_BATTERY_PERCENTAGE_REMAINING`), the macOS `IOPSCopyPowerSourcesInfo` reading, the `battery.rs` sampler, the `bat` module and indicator, its inverted thresholds and its `bat.charge` series. Nothing reads the battery, and the rows above stay as the record of the first decision. The core and the sensor crate follow this amendment; the Windows shell removal is a separate task (T151 in `plan.md`).

### Decision 14: Repository structure and conventions copied from telaviva-oled

**What**: Cargo workspace with `crates/`, hand-written headers in `include/`, native shells in `native/windows/` (solution with `Platform/`, `Vitalis/`, `VitalisSettings/`, `Tests/`) and `native/macos/` (Xcode project), `adr/NNNN-slug.md`, `docs/user-guide.md`, root `README.md`, `ARCHITECTURE.md` with a "CodeAdvisor Conventions" section, `api.md`, `CHANGELOG.md`, `AGENTS.md`, `licenses/`, `packaging/`, `scripts/`, `tools/`. en-US for code comments, docs and commits; commits `type(scope): Sentence-case subject` with types feat, bug, hotfix, chore; branches as plain kebab slugs (stated explicitly in `ARCHITECTURE.md`). Gates: `cargo fmt --check`, `cargo clippy -D warnings`, `cargo test --locked`, MSVC warning level 4 with warnings as errors in `Platform`. Version source: the `version` field of `[workspace.package]` in the root `Cargo.toml`, which `crates/vitalis-core` inherits (`version.workspace = true`); its copies are checked by `crates/vitalis-core/tests/version_consistency.rs`. Bundle identifier `com.vitalis.monitor`; Windows folder name `Vitalis`; license MIT.
**Why**: Owner decision 3 and Q8.
**Trade-offs**: The platform-parity rule of telaviva-oled's `AGENTS.md` is replaced by the phasing in owner decision 1 for this feature.

## Architecture Overview

Before this feature the repository is empty. After it:

```
Windows                                              macOS (later phases)
┌──────────────── Vitalis.exe (resident) ────────┐   ┌──────────── Vitalis.app ─────────────┐
│ Message window: timer, tray msgs, power events  │   │ AppDelegate: timer, workspace events │
│ TrayHost ── TrayRenderer (D2D) ── IconCache     │   │ StatusItems ── MenuBarRenderer (CG)  │
│ PanelWindow (D2D + UIA)   EfficiencyController  │   │ NSPopover + SwiftUI Canvas panels    │
│ CoreBridge ──────────────┐   WinHttpGet         │   │ SettingsWindow (SwiftUI)  URLSession │
└──────────────────────────┼──────────────────────┘   │ CoreBridge ───────┐                  │
                           │ C ABI (vitalis_core.h)    └───────────────────┼──────────────────┘
                 ┌─────────▼──────────────────────────────────────────────▼───┐
                 │ vitalis-core (Rust staticlib): settings, catalog, planner,  │
                 │ thresholds/state, formatting, history (.vtr), day totals,   │
                 │ update logic, diagnostics, FFI                              │
                 └─────────┬───────────────────────────────────────────────────┘
                           │ Sampler trait
                 ┌─────────▼─────────────────────────────┐
                 │ vitalis-sensors: windows / macos / fake│
                 └────────────────────────────────────────┘
┌────── VitalisSettings.exe (WinUI 3, on demand) ──────┐
│ Pages: General, Indicators, Disks, Optional, About   │──writes settings.json via core──► posts Vitalis.SettingsChanged
│ Preview via Platform TrayRenderer; reads capabilities│◄─ capabilities.json ◄── resident
└──────────────────────────────────────────────────────┘
```

### Component Structure

**New Files/Modules:**

- `Cargo.toml` — workspace (`crates/vitalis-core`, `crates/vitalis-sensors`), `[workspace.package]`, `[workspace.dependencies]`, release profile (`lto = "thin"`, `codegen-units = 1`, `panic = "unwind"`, `opt-level = "s"` for size).
- `crates/vitalis-core/src/lib.rs` — crate root; `ffi.rs` (C ABI exports), `settings.rs` (schema, validation, clamp-on-load, `.corrupt`), `catalog.rs` (modules, indicators, metric keys, units, labels), `planner.rs` (which sources to sample per tick), `state.rs` (thresholds, state codes), `format.rs` (unit scaling, binary units, separators, tray text), `frame.rs` (`VtFrame` building, changed flags, five-sample columns), `history/` (`store.rs`, `tiers.rs`, `file.rs`, `query.rs`), `totals.rs` (daily network totals with local midnight), `net/` (`update.rs`), `capabilities.rs`, `diagnostics.rs` (bounded ring), `strict_json.rs` (as telaviva-oled), `version.rs`.
- `crates/vitalis-core/tests/` — `header_contract.rs`, `version_consistency.rs`, `history_crash.rs`, `settings_migration.rs`, `planner_matrix.rs`.
- `crates/vitalis-sensors/src/lib.rs` — `Sampler` trait, `Readings` structs; `fake.rs`; `windows/` (`cpu.rs`, `cpu_cores.rs`, `cpu_model.rs`, `memory.rs`, `memory_info.rs`, `disk.rs`, `network.rs`, `gpu.rs` (D3DKMT), `thermal.rs`, `processes.rs`, `net_processes.rs` (ETW, elevated mode only), `latency.rs`, `fps_etw.rs`; `battery.rs` was removed on 2026-12-06); `macos/` (same file names with IOKit/mach sources, `ioreport.rs`, `hid_temps.rs`).
- `include/vitalis_core.h` — the C ABI.
- `native/windows/Vitalis.sln`, `Directory.Build.props` — v143, C++20, warning level 4.
- `native/windows/Platform/` — UI-free static library: `TrayRenderer.*`, `PixelMaster.*` (3 × 5 digits from `design/.../assets/Tray/digits-3x5.json`; the 4 × 7 and 3 × 5 network glyph sets, see the Decision 7 amendment), `IconCache.*`, `Tokens.h` (generated from `design/vitalis-design-system/tokens.json` by `tools/gen-tokens`), `EfficiencyController.*` and `WinHttpGet.*` (ported from telaviva-oled), `AppPaths.*`, `Log.*`, `SettingsIpc.*` (registered messages, window lookup), `LoginItem.*` (HKCU Run), interfaces `I*.h` with fakes.
- `native/windows/Vitalis/` — resident app: `Main.cpp`, `Host/MessageWindow.*`, `Host/TrayHost.*` (multi-icon `Shell_NotifyIcon` v4, `NIF_SHOWTIP` kept, `NIN_SELECT` and `NIN_KEYSELECT` open or toggle panels, `NIN_POPUPOPEN` and `NIN_POPUPCLOSE` only logged, `WM_CONTEXTMENU`, `TaskbarCreated`), `Host/PowerEvents.*`, `Host/CoreBridge.*`, `Panels/PanelWindow.*`, `Panels/ChartRenderer.*` (stacked, mirrored, overlapping lines), `Panels/PanelLayouts.*` (CPU, GPU, Memory, Disk, Network, Temperature), `Panels/PanelAccessibility.*` (UIA), `Resources/Vitalis.rc` (icon, generated string table), `app.manifest` (per-monitor v2 DPI, version).
- `native/windows/VitalisSettings/` — WinUI 3 app: `App.xaml`, `SettingsWindow.xaml` with `GeneralPage`, `IndicatorsPage` (per module visibility, style, order, thresholds, alert color, keep history while hidden; live preview), `DisksPage` (add, remove, choose disk per indicator, short label), `OptionalPage` (frame rate and latency with cost notes and permission state), `AboutPage` (version, update check, licenses); `CoreSettings.*` (links the core for settings calls).
- `native/windows/Strings/{pt-BR,en-US}/Resources.resw` — strings for both executables.
- `native/windows/Tests/` — `TestHarness.h`, renderer golden tests, cache, IPC, string parity, layout tests.
- `native/macos/Vitalis.xcodeproj`, `native/macos/Vitalis/` — `App.swift`, `AppDelegate.swift`, `CoreBridge.swift`, `StatusItems.swift`, `MenuBarRenderer.swift`, `PopoverPanels/` (SwiftUI views with `Canvas` charts), `Settings/` (SwiftUI tabs mirroring Windows), `Strings/{pt-BR,en-US}.lproj/Localizable.strings`, `Vitalis-Bridging-Header.h`, `Info.plist` (`LSUIElement`, `LSMinimumSystemVersion` 14.0).
- `native/macos/Tests/`, `tools/tests/*.sh` — Swift test executables.
- `design/vitalis-design-system/` — the design package (already copied).
- `tools/gen-tokens/` — tiny Rust bin that turns `tokens.json` into `Tokens.h` and `Tokens.swift`.
- `tools/gen-assets/` — build-time Rust bin using `resvg` (Apache-2.0/MIT) that rasterizes the design SVGs into `Vitalis.ico` (16 to 256 px, small sizes from `vitalis-app-small.svg`), `Vitalis.icns` and glyph alpha masks for panels and the macOS menu bar, and embeds `digits-3x5.json` as a C++ header; it also generates the 4 × 7 and 3 × 5 network glyph sets from `tools/gen-assets/data/net-glyphs.json` (Decision 7 amendment). Not shipped in the app.
- JSON in the C++ shells: `Windows.Data.Json` through C++/WinRT (system API, as telaviva-oled `CoreBridge` does), used only on cold paths (layout, panel details, capabilities); no third-party JSON library.
- `tools/windows/resw-to-rc.ps1`, `tools/windows/check-dll-exports.ps1` (if a DLL is ever produced), `tools/windows/measure-idle.ps1` (CPU time and private bytes sampling for SC-001 to SC-004).
- `scripts/build-windows.ps1`, `scripts/build-macos.sh`; `packaging/windows/build-app.ps1`, `Install-Vitalis.ps1`, `Uninstall-Vitalis.ps1`; `packaging/macos/build-app.sh`.
- `.github/workflows/windows.yml`, `.github/workflows/macos.yml` (Rust job on macOS runs from the first phase so SC-013 is checked on both).
- `README.md`, `ARCHITECTURE.md`, `api.md`, `AGENTS.md`, `CHANGELOG.md`, `LICENSE`, `docs/user-guide.md`, `adr/0001-…` onward, `licenses/`.
- `specs/archived/vitalis-system-monitor/validation/` — `windows-checklist.md`, `macos-checklist.md`, `resource-baseline.md`, `accuracy.md`.

**Modified Files:** none (new repository). `.idea/` stays out of version control (`.gitignore`).

### Component Relationships

- The shells talk to the core only through `vitalis_core.h`. The core talks to samplers only through the `Sampler` trait. The settings process links the same core for settings and capability parsing but never samples.
- `TrayRenderer` and `Tokens.h` are shared by the resident process and the settings preview.
- The core never formats words, only numbers; shells map state, unit and reason codes to strings.

### Data Flow

**Tick (US-001, US-002, US-007):** timer fires → `CoreBridge` calls `vt_tick(now_mono_ms, now_wall_ms, utc_offset_min)` → the planner selects sources → `vitalis-sensors` reads counters → the core computes rates, states and formatted text, updates the in-memory history accumulators and day totals → returns `VtFrame` → `TrayHost` walks readings with `changed = 1`, asks `IconCache` for the icon (rendering on a miss) and calls `Shell_NotifyIcon(NIM_MODIFY)` with icon and tooltip.

**Panel (US-003, US-004):** `NIN_SELECT` (a click) or `NIN_KEYSELECT` (Enter or Space) for an indicator → `PanelController` decides to open, switch or close (`Platform/PanelController.*`) → `PanelWindow` opens at `Shell_NotifyIconGetRect` → `vt_set_panel(module)` (enables panel-only sources, EcoQoS off) → each tick `vt_panel_details` (JSON) refreshes numbers and the process list → range button → `vt_history_query(series, range, bars)` → `ChartRenderer`. A click outside the panel, Esc, or a second click on the same indicator → window destroyed → `vt_set_panel(NONE)` → EcoQoS on. Hovering changes nothing except the system tooltip (owner decision, 2026-12-06).

**Settings (US-005, US-006, US-010):** context menu "Settings" → resident starts `VitalisSettings.exe` (or focuses it) → pages read `settings.json` and `capabilities.json` through the core → each change calls `vt_settings_update` (validated, atomic write) → `Vitalis.SettingsChanged` → resident `vt_settings_reload` → `vt_layout` → `TrayHost` adds, removes or reorders icons (re-adding in order, since the shell orders by insertion).

**History persistence (US-009):** buckets complete in memory → every 5 min, on pause and on exit the core writes completed buckets in place → on start the core reads the index, validates the header and serves queries from the file; missing slots are gaps.
## Implementation Approach

### User Story Mapping

**US-001: Live readings** — Files: `vitalis-sensors/*`, `vitalis-core/{planner,frame,format,catalog}.rs`, `TrayHost`, `TrayRenderer`, `StatusItems`. Key components: samplers, planner, frame. Dependencies: Decisions 3, 4, 6, 7. Testing: fake samplers in Rust; golden renderer images; accuracy validation against Task Manager (SC-007).

**US-002: Alert states** — Files: `state.rs`, `format.rs`, `TrayRenderer`, strings. Testing: Rust table tests for thresholds and alert color off; tooltip text tests.

**US-003: Panels** — Files: `PanelWindow`, `ChartRenderer`, `PanelLayouts`, `PanelAccessibility`, `history/query.rs`, `vt_panel_details`. Testing: chart geometry unit tests in `tests.exe`; history query tests; manual checklist for click timing (SC-009) and screen reader (FR-036).

**US-004: GPUs** — Files: `sensors/windows/gpu.rs`, GPU panel layout, indicator modes. Testing: fake multi-GPU tests (1 to 4, hot add and remove); hardware check on this machine (two GPUs).

**US-005: Indicator settings** — Files: `settings.rs`, `IndicatorsPage`, `SettingsIpc`, `vt_layout`. Testing: settings migration and clamping tests; IPC test; SC-011 checklist.

**US-006: Disks** — Files: `sensors/windows/disk.rs`, `DisksPage`, catalog disk slots. Testing: fake volume arrival and removal; hardware check with a USB drive.

**US-007: Lifecycle** — Files: `LoginItem`, context menu in `TrayHost`, `AboutPage`, `net/update.rs`, `PowerEvents`. Testing: update evaluation tests (telaviva-oled pattern); install round trip in CI.

**US-008: Lightness** — Files: `EfficiencyController`, `planner.rs`, `IconCache`, `measure-idle.ps1`. Testing: planner matrix tests (disabled means no sampling); `resource-baseline.md` measurements (SC-001 to SC-006).

**US-009: Persistent history** — Files: `history/*`, `totals.rs`. Testing: crash and torn-write tests, clock change and DST tests, 7-day simulated run for SC-003, restart check SC-010.

**US-010: Optional readings** — Files: `latency.rs`, `fps_etw.rs`, `OptionalPage`, `WinHttpGet`. Testing: permission-state tests; network capture for SC-014.

**US-011: Sharp icons** — Files: `TrayRenderer`, `PixelMaster`, `MessageWindow` (`WM_DPICHANGED`, `WM_SETTINGCHANGE` "ImmersiveColorSet", `TaskbarCreated`). Testing: golden images at 16, 20, 24, 32, 40, 48 px on both inks (SC-008).

**US-012: Language** — Files: `Strings/*.resw`, `resw-to-rc.ps1`, `format.rs`. Testing: parity test (SC-012), formatting tests with comma and dot separators.

**US-013: Accessibility** — Files: `PanelAccessibility`, tray tooltips, Swift accessibility labels. Testing: Accessibility Insights and Narrator checklist on Windows; VoiceOver checklist on macOS.

## Integration Points

- **Windows shell ↔ core**: `vitalis_core.h` (contracts.md). Static linking of `vitalis_core.lib` into both executables.
- **Resident ↔ settings process**: `settings.json`, `capabilities.json`, registered messages `Vitalis.SettingsChanged`, `Vitalis.CapabilitiesChanged`, `Vitalis.OpenSettings` (contracts.md).
- **Operating system**: notification area, DWM, power and session notifications, HKCU `Run` for login, ETW (optional).
- **Network**: GitHub Releases API (update check) and ICMP echo (latency). Each has an ADR.
- **Design package**: tokens (generated headers), glyph SVGs (rasterized at build for panels and macOS menu bar), pixel master JSON, app icon (converted to `.ico` and `.icns` at build).
- **telaviva-oled**: code ported by copy, not linked. Paths are relative to `../telaviva-oled`:

| Vitalis component | Source | Port |
|---|---|---|
| `Platform/EfficiencyController`, `IEfficiency.h`, `Win32Efficiency` | `native/windows/Platform/EfficiencyController.{h,cpp}`, `IEfficiency.h`, `Win32Efficiency.{h,cpp}` | Copy. Add the panel-open hook that turns process EcoQoS off and on (telaviva only exempts the UI thread and never reverts). Add `BELOW_NORMAL_PRIORITY_CLASS` at start (telaviva never sets it). |
| `Platform/Scheduler` (threadpool timers for HTTP retries) | `native/windows/Platform/Scheduler.{h,cpp}` | Copy. The tick itself uses `SetCoalescableTimer` (Decision 4). |
| `Host/TrayHost` | `native/windows/TelaViva/Host/TrayHost.{h,cpp}` | Adapt: many icons instead of one, new GUID table, `NIF_SHOWTIP` kept (the system tooltip is the only hover feedback), panels opened by `NIN_SELECT` and `NIN_KEYSELECT`, `NIN_POPUPOPEN` and `NIN_POPUPCLOSE` only logged (owner decision, 2026-12-06), rendered `HICON` instead of `.ico` files. Keep `TaskbarCreated`, `WM_CONTEXTMENU`, `Shell_NotifyIconGetRect`, theme read from `SystemUsesLightTheme`. |
| `Host/MessageWindow`, single instance | `native/windows/TelaViva/Host/PlatformWindow.{h,cpp}` | Adapt: class `Vitalis.Resident`, mutex `Local\Vitalis.Resident`, message `Vitalis.OpenSettings`; keep the non-`HWND_MESSAGE` tool window (needed for taskbar broadcasts). |
| `Host/PowerEvents` | `native/windows/Platform/SessionEvents.{h,cpp}`, `PowerEvents.{h,cpp}` | Copy. Uses `GUID_SESSION_DISPLAY_STATUS`, `WTSRegisterSessionNotification`, `PBT_APMSUSPEND`/`PBT_APMRESUMEAUTOMATIC`, `GUID_ACDC_POWER_SOURCE`; no battery registration (`GUID_BATTERY_PERCENTAGE_REMAINING` is not added, since the battery was removed on 2026-12-06). Move the file-static registration handles into the object. |
| `Platform/WinHttpGet` | `native/windows/Platform/WinHttpGet.{h,cpp}` | Copy (HTTPS only, 1 MiB cap, no cookies). |
| Update check | `native/windows/Platform/UpdateChecker.{h,cpp}`, `crates/telaviva-core/src/update.rs` | Adapt endpoint (build constant), User-Agent `Vitalis/<version>`; core evaluation logic copied. |
| `Platform/AppPaths`, `Platform/Log` | `native/windows/Platform/AppPaths.{h,cpp}`, `Diagnostics.{h,cpp}` | Adapt folder and file names; keep one-generation 1 MiB rotation. |
| `Platform/LoginItem` | `native/windows/Platform/LaunchAtLogin.{h,cpp}` | Copy; Run value `Vitalis`, command `"<exe>" --background`. |
| `VitalisSettings` WinUI 3 project setup | `native/windows/TelaViva/TelaViva.vcxproj`, `main.cpp`, `SettingsWindow.xaml(.cpp)`, `Host/Strings.cpp` | Adapt: unpackaged, self-contained, Windows App SDK 2.5.1 and CppWinRT 3.0.260818.1 pins, custom `wWinMain`, `NavigationView` with pages, Mica backdrop, `Str(key)` lookup. Minimum target `10.0.19045.0` instead of telaviva's `10.0.22000.0`, because Windows 10 22H2 is supported (Q7). |
| `Directory.Build.props`, `HybridCRT.props` | `native/windows/Directory.Build.props` | Copy (v143, C++20, Level4, static CRT and STL with dynamic UCRT). |
| `Tests/TestHarness.h`, `TestMain.cpp`, fakes | `native/windows/Tests/TestHarness.h`, `Fakes.h` | Copy the harness; write new fakes per interface. |
| C ABI patterns | `crates/telaviva-core/src/ffi.rs`, `tests/header_contract.rs` | Adapt: `guarded()` with `catch_unwind`, null checks, Rust-owned buffers, `deny_unknown_fields` on options, 64 KiB option cap, typed function-pointer bindings and prototype table in the contract test. No callback is needed (synchronous ABI), so the `stopped` and `active_callbacks` machinery is not ported. |
| Settings load pattern | `crates/telaviva-core/src/settings.rs` (`load`, `backup_corrupt`, `store`) | Adapt: clamp on load, `.corrupt` backup, validate before store; unknown fields preserved instead of treated as corruption. |
| Packaging and CI | `packaging/windows/build-app.ps1`, `Install-TelaVivaOLED.ps1`, `Uninstall-TelaVivaOLED.ps1`, `scripts/build-windows.ps1`, `.github/workflows/windows.yml` | Adapt: no ONNX or DLL steps (static core), two executables, WASDK file pruning list, deterministic zip, install and uninstall round trip. |

## Technical Constraints

- No kernel driver, no administrator rights, no service (FR-032), with one exception: the optional elevated mode (ADR 0010, off by default) starts Vitalis through a logon scheduled task with highest privileges, and is needed only for the per-process network list (ADR 0009). Frame rate depends on group membership the user grants.
- Open-source dependencies only, with license and provenance in `licenses/` (telaviva-oled rule). The Windows App SDK runtime has the same open licensing question as in telaviva-oled (its ADR 0025). The same open position is taken: its Windows App SDK entry in `licenses/README.md` is being filled in and stays open until the owner decides (Vitalis has no ADR for it yet).
- Network use only for the update check and the ICMP latency probe, each behind an ADR; the latency probe is off by default.
- The core is called from one thread per handle.
- Tray icon width is always one square icon per indicator on Windows (the system decides the size).
- History storage is bounded by construction: about 33 KiB per series on disk (2808 records of 12 bytes); the resident size is not measured.
- Claims discipline: hardware and resource results are recorded only after a run, per platform.

## Risks & Mitigations

| Risk | Impact | Mitigation |
|---|---|---|
| `D3DKMT` perf data lacks temperature, fan or power on one of the GPUs here | GPU temperature indicator unavailable on that GPU | Phase W1 spike on both local GPUs; missing fields show "—"; `GTP` uses the GPUs that report it |
| No thermal zone on this desktop | Temperature module unavailable here | Agreed behavior (Q2); covered by the unavailable state and its reason text |
| `IOCTL_DISK_PERFORMANCE` disabled or blocked without elevation | No disk rates | Spike in W1; fallback to PDH `PhysicalDisk` counters created only for monitored disks |
| WinUI 3 settings process is slow to start | Settings opens in about a second | Acceptable off the hot path; show it immediately with cached data; measured in validation |
| Too many tray icons hidden by Windows 11 | Users do not see indicators | First-run hint (FR-015) and About help text |
| Multiple `Shell_NotifyIcon` updates per second cost CPU in Explorer | Explorer CPU grows with icons | Update only changed icons; cache by text; measure Explorer CPU in `resource-baseline.md` |
| Custom history format bugs lose data | History gaps | Slot-stamp validation, crash tests, unreadable file kept aside and replaced |
| ETW consumer cost | CPU while frame rate is on | Off by default; filter to present events of the foreground process; measured cost in validation (SC-004) |
| macOS private APIs (IOReport, HID temps) change | Readings unavailable on a new macOS | Treated as optional sources with unavailable states; macOS checklist per OS version |
| Hand-written UIA provider incomplete | Screen reader gaps in panels | Accessibility Insights checklist before the Windows phases close |

## Open Questions

None. Decisions that depend on measurements (D3DKMT fields, disk counters, thermal zones on this machine) are resolved by the Phase W1 spike, with the fallbacks above.

## Next Steps

1. Review this architecture and [contracts.md](contracts.md).
2. Run `/codeadvisor-dev:plan` (being done in this session at the owner's request).
