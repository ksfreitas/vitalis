# ADR-0011: Platform-free Rust core behind a C ABI, with thin native shells per platform, built for minimum CPU and memory

**Status:** Accepted
**Date:** 2026-12-07
**Feature:** vitalis-system-monitor
**Spec:** [Archived spec](../specs/archived/vitalis-system-monitor/spec.md)

## Context

Vitalis is a lightweight system monitor for the Windows notification area and the macOS menu bar, in the style of iStat-like tools. It shows live readings of processor, graphics, memory, disk, network and temperature. Its detail panels show history and the processes that use each resource (spec.md, Context and Understanding).

The owner set these constraints (spec.md, AGENTS.md):

- Lightness first. Minimum CPU and memory is the first criterion for every choice, before convenience. The owner set no fixed numbers. Each result is measured against a recorded baseline (spec.md Q5, architecture.md Technical Constraints).
- The core is Rust. Each platform has its own native shell: WinUI 3 on Windows, SwiftUI and AppKit on macOS (spec.md Decision 2 and Q8).
- Telaviva-oled is the reference for conventions: a Cargo workspace under `crates/`, native shells under `native/`, one versioned C ABI with hand-written headers, ADRs under `adr/`, en-US documentation, and open-source dependencies only (spec.md Decision 3 and Context item 3).
- Windows is built first. The macOS phases M1 to M3 run later, on a Mac (AGENTS.md, plan.md).

## Decision

The feature is one platform-free Rust core, with a C ABI, and one thin native shell per platform. The core owns settings, the metric catalog, thresholds, number formatting, history and the logic of the optional network features. The shell owns the clock, the operating-system surfaces, power and session events, and HTTP (architecture.md Summary).

The detailed decisions are in the ADRs below. This record does not repeat them.

- **Samplers.** The platform samplers live in their own crate, `crates/vitalis-sensors`, behind a `Sampler` trait. See [ADR 0002](0002-rust-samplers-crate.md).
- **Clock and threads.** The shell calls `vt_tick` from one timer. The core is synchronous and starts no thread of its own. See [ADR 0003](0003-shell-owned-clock.md).
- **C ABI.** Each tick returns a fixed-size binary frame. Cold calls return JSON. See [ADR 0004](0004-abi-binary-hot-path.md).
- **History.** A fixed-size, tiered round-robin file, `history.vtr`. No database. See [ADR 0005](0005-round-robin-history-file.md).
- **Windows shell.** Two processes. `Vitalis.exe` is Win32 with Direct2D panels and never loads XAML. `VitalisSettings.exe` is WinUI 3 and runs only while its window is open. See [ADR 0001](0001-two-process-windows-shell.md).
- **Network.** Only the update check and the ICMP latency probe, each with its own ADR. See [ADR 0006](0006-network-uses.md), amended 2026-12-06.
- **Tray context menu.** A native menu first, then a Direct2D window. See [ADR 0008](0008-tray-context-menu-native.md).
- **Per-process network list.** ETW, only while the Network panel is open, and only in an elevated process. See [ADR 0009](0009-per-process-network-etw.md).
- **Optional elevated mode.** Off by default. The user turns it on in Settings. See [ADR 0010](0010-optional-elevated-mode.md).
- **macOS private APIs.** IOReport and the HID temperature services are optional, and each reports an unavailable state when it fails. See [ADR 0007](0007-macos-private-sensor-apis.md), which is Proposed.

The owner decisions of 2026-12-06 changed the product in these ways (spec.md, Decisions):

- Weather is removed, with its location setting and its panel (Decision 4).
- The battery indicator is removed (Decision 11).
- Panels open only by click, not by hover (Decision 10).
- Each panel opens at the 1 hour range on every start (Decision 7).
- Numbers use the regional format of Windows, with the thousands separator and the decimal mark of the user (Decision 8).
- An optional elevated mode is available for the per-process network list (ADR 0010).

Other decisions of 2026-12-06 are in spec.md Decisions 5, 6, 9 and 12.

## Alternatives Considered

Only the alternatives that architecture.md or the ADRs list as rejected or not chosen:

- **WinUI 3 in the resident process, as in telaviva-oled.** Not chosen: the XAML runtime would stay resident for the life of the app (architecture.md Decision 1, ADR 0001).
- **A Win32 settings window.** Not chosen: it is the lightest option, but it goes against owner decision Q8 (architecture.md Decision 1).
- **Samplers in each shell.** Not chosen: it duplicates the hot path in C++ and Swift and pushes raw data across the ABI on every tick (architecture.md Decision 3).
- **A core thread, or a thread pool timer that marshals to the UI thread.** Not chosen: the first cannot coalesce and needs synchronization, and the second adds a hop on every tick (architecture.md Decision 4).
- **SQLite, `redb` or in-memory history only.** Not chosen: SQLite adds writes and memory, `redb` makes each commit write at least several 4 KiB pages, and in-memory history fails Q4 (architecture.md Decision 5).
- **JSON snapshots only, or a cbindgen-generated header.** Not chosen: JSON on every tick creates steady garbage. The header is hand-written, as in telaviva-oled (architecture.md Decision 6).
- **A Rust HTTP client with TLS in the core.** Not chosen: it adds a large dependency tree and certificate handling. Both shells already provide HTTPS (architecture.md Decision 12, ADR 0006).
- **PDH for everything, WMI, or a hardware monitor driver.** Not chosen: PDH costs more CPU per query, WMI is much heavier, and the driver was rejected by Q2 (architecture.md Decision 13).
- **A helper service, an elevated child process, a UAC prompt at each launch, or `requireAdministrator`.** Not chosen: see ADR 0010.

## Consequences

- **Two Windows processes and two toolchains.** The resident process loads only Win32, Direct2D and the core. Only the settings process loads XAML (ADR 0001).
- **New dependencies.** The Rust crates listed in architecture.md are `serde`, `serde_json`, `windows-sys` (MIT or Apache-2.0), `libc` and `mach2`. The Windows shell uses the Windows App SDK 2.5.1 (WinUI 3) for the settings process only, and Microsoft.Windows.CppWinRT 3.0.260818.1 at build time (MIT, `licenses/README.md`).
- **Windows App SDK licensing is an accepted exception.** The runtime's Microsoft Software License Terms are not an open-source license. The owner accepted them as a named exception to the open-source-only rule on 2026-12-07 (amendment of ADR 0001, recorded in `licenses/README.md` and `AGENTS.md`). The package's NOTICE.txt is not in `licenses/`; the owner decides whether to add it before the zip is distributed to others.
- **macOS is built and checked on a Mac.** Phases M1 to M3 were built on a Mac on 2026-12-07 (plan.md). Their checklist items are recorded as Pass in `specs/archived/vitalis-system-monitor/validation/macos-checklist.md`.
- **Hardware validation is partial.** The records are in `specs/archived/vitalis-system-monitor/validation/`. No Windows criterion in `windows-checklist.md` is a full Pass. SC-001 is recorded as a baseline with no budget. SC-007 is Partial: in the 2026-12-07 accuracy run, the CPU reading differs from `% Processor Utility` beyond tolerance, and the reference counter is an open owner decision. The runs of 2026-12-06 made while the desktop was unavailable are marked invalid.
- **Checks waiting for the owner.** The records name these checks: the unlocked desktop runs, a real click and Enter or Space on a tray icon, Narrator and Accessibility Insights, real display scales, the UAC flow of the elevated mode (plan T150), and the elevated network capture for SC-014.
- **Elevated mode trade-offs.** ADR 0010 sets out the attack surface of the elevated copy. The 2026-12-07 review also lists trade-offs that ADR 0010 does not record: the install folder is user-writable, and the TaskbarCreated filter and the thread list need a record.
- **Review of 2026-12-07.** `specs/codereview/codereview-vitalis-system-monitor.md` gives the verdict "ship after fixes". Its counts are 2 High, 33 Medium and 152 Low, with no Critical findings. The two High findings (the disk panel document and the General settings page) are marked done. The review has 188 tasks: 173 are checked, and 15 remain open as "Partly done". Examples of the open items are the Windows App SDK terms and notices, actions pinned by tag instead of SHA, and UI Automation focus that is not reported.
- **Open plan items.** plan.md still has 48 unchecked tasks at archive time. Examples are the owner check of the elevated-mode UAC flow (T150) and of the per-process ETW layout (T149).

## Non-Obvious Constraints

- **Disabled means free.** The planner (`crates/vitalis-core/src/planner.rs`) decides what each tick reads. A disabled indicator or optional reading causes no sampling, no timer, no history write and no network use. Do not add a source outside the plan (AGENTS.md).
- **Hidden indicators keep history by default.** A hidden indicator is sampled for its history unless its "keep history while hidden" option is off (spec.md Decision 6 and F5). Turning that option off makes it free.
- **One thread per core handle.** A shell calls one core handle from one thread. The core starts no thread. The only extra threads are the optional readings, and only while they are enabled. The ETW readings of the Network panel exist only while that panel is open (ADR 0009).
- **The ABI is a contract.** `include/vitalis_core.h` and the Rust structs change together. Struct sizes and field offsets are part of the ABI. The header contract test must pass. The per-tick path passes binary data only (AGENTS.md, api.md).
- **Network only with an ADR.** The only network uses are the update check and the ICMP latency probe (ADR 0006). Write the ADR before any code that makes a request.
- **No elevation by default, no drivers, no services.** The only elevation is the optional mode of ADR 0010, which the user turns on.
- **Core returns codes.** The core returns status codes, reason codes and numbers, never display text. Shells own their strings.
- **Strings in both languages.** Every user-visible string exists in pt-BR and en-US and comes from the shell's resource files. Unknown system languages fall back to pt-BR.
- **Design package as standard.** `design/vitalis-design-system/` is the visual standard. Its `README.md` wins over component files, and component files win over comments in the token files (AGENTS.md).
- **Claims kept apart.** Intended, Implemented and Verified are separate claims. A measured value is written only after a validation record holds it (AGENTS.md).
- **Decision changes are amendments.** A changed decision gets an `## Amendment` section in its ADR. The original decision is not rewritten (AGENTS.md).

## Amendment 2026-12-08: the elevated mode and the sensor driver

The constraint "No elevation by default, no drivers, no services" (Non-Obvious Constraints, above) is amended. The elevated mode, still off by default, may also install the bundled PawnIO driver, and it reads the processor, motherboard and memory sensors through that driver (ADR 0018, and the ADR 0010 amendment of 2026-12-08). Vitalis still ships no driver and no service of its own. The original text above is kept unchanged.

## Amendment 2026-12-10: taskbar probe thread

- **Allowed extra threads.** The bullet "One thread per core handle" under Non-Obvious Constraints says that the only extra threads are the optional readings. The taskbar probe thread of ADR 0022 joins that list. It is not an optional reading.
- **Lifetime.** It is alive only while taskbar mode is on. It starts when the mode starts and is joined when the mode stops. In tray mode there is no probe thread.
- **Core rule.** It never calls the core. The core still starts no thread, and a shell still calls one core handle from one thread, the UI thread.
- The original text above is kept unchanged.

## Amendment 2026-12-27: tray menu in WinUI 3, inside Vitalis.exe

- **Windows shell (Decision, and Consequences line 29).** `Vitalis.exe` is Win32 with Direct2D panels. Its tray context menu is a WinUI 3 window, loaded at the first right click and kept until the process exits (ADR 0008, amendment of 2026-12-27). `VitalisSettings.exe` is unchanged.
- **Tray context menu (line 31).** The Direct2D window is replaced by the WinUI 3 menu. "A native menu first, then a Direct2D window" is now history, and the menu is the one of ADR 0008.
- **Processes (line 63) and the Windows App SDK (line 64).** The resident process loads Win32, Direct2D and the core. From the first right click it also loads XAML and the Windows App SDK 2.5.1 runtime for its menu. The settings process is still the only one that hosts the settings window.
- **Threads (line 77).** The tray menu thread joins the allowed extra threads. It starts at the first right click, lasts until the process exits and never calls the core.
- The original text above is kept unchanged.
