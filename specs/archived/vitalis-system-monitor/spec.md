# Feature Specification: Vitalis, a lightweight system monitor for Windows and macOS

**Feature Branch**: `vitalis-system-monitor`
**Input**: Owner request in this session (2026-12-05) for a menu bar and tray system monitor in the style of iStat-like tools, plus the visual standard package `Vitalis.zip` (README, tokens, assets and component previews, copied to `design/vitalis-design-system/`) and the conventions of the sibling project `../telaviva-oled`.

## Context and Understanding

The owner wants a system monitor that lives in the Windows notification area and in the macOS menu bar, shows live readings of the machine (processor, graphics, memory, disk, network, temperature), and opens a detail panel with history and the processes that use each resource. The existing tools in this category either cost noticeable CPU and memory themselves, depend on web runtimes, or look the same as each other. Vitalis must be the opposite: so light that running it is not a measurable cost, drawn with the native controls of each system, and with its own visual identity. Every indicator is optional, and turning one off removes its cost: the user decides how light the app is.

Three sources shape the product:

1. **Owner direction.** The core is Rust; each platform has a native shell (C++ on Windows, Swift on macOS). Minimum CPU and memory is the first criterion for every choice. Every indicator is configurable in Settings.
2. **Vitalis design package** (`design/vitalis-design-system/`). It defines the surfaces (one tray icon per indicator on Windows, one menu bar item per indicator on macOS), the hover panels, the per-module settings, the tokens (light and dark), the tray rendering rules per display scale, the tone of text (pt-BR by default, binary units, state words), and an originality rule: no art, name, layout or text copied from another monitor.
3. **telaviva-oled conventions** (`../telaviva-oled`, `AGENTS.md` and the "CodeAdvisor Conventions" section of its `ARCHITECTURE.md`). Rust workspace under `crates/`, native shells under `native/` (WinUI 3 on Windows, SwiftUI and AppKit on macOS), one versioned C ABI with hand-written headers under `include/`, core-owned JSON settings with schema versioning, a dedicated settings window with tabs, en-US documentation and commits, ADRs under `adr/`, specs under `specs/<slug>/`, open-source dependencies only, an ADR before any network use, and claims kept separate from verified results.

The working directory had no code and no git repository before this spec; the repository and this branch were created for it.

## Feature Description

Vitalis is a background app with no main window.

- **Live indicators.** Each enabled indicator shows a small live reading: on Windows a square tray icon with a short label on top and a number below (or a level bar, or the last five samples as columns); on macOS a menu bar item in one of several formats (chart, columns, bars, ring with value, glyph with value, text). The reading changes color at the warning and critical thresholds, and the state is also given in words in the tooltip and panel, never by color alone.
- **Detail panels.** A click on an indicator, or Enter or Space on a focused one, opens the module panel anchored to it (Decision 10). Hovering shows only the system tooltip. The panel shows the current value, secondary numbers, a history chart with a range selector (1 hour to 7 days), and the processes that use the resource most. All GPUs share one panel.
- **Settings.** A dedicated settings window, separate from the panels and organized like the TelaViva OLED one, lists every module with a visibility switch, a display style per platform, its order, its alert thresholds and the option to turn off the alert color, with a live preview of the tray or menu bar in both themes. It also holds the general options, the disk selection, the optional network feature (latency), and About.
- **Lightness.** Vitalis reads only what an enabled indicator or an open panel needs, runs in the operating system's efficiency mode, does no work while nothing visible can change, keeps history in a small persistent store, and keeps its memory bounded no matter how long it runs. Optional features that cost more (frame rate, latency) are off until the user turns them on.

## Decisions

Owner decisions, recorded so they are not lost.

1. **Platform scope and phasing (2026-12-05).** The spec covers Windows and macOS. Requirements and success criteria apply to both unless tagged `[Windows]` or `[macOS]`. This computer implements only Windows; the macOS work uses the same plan later on a Mac. `plan.md` MUST separate shared phases (core and ABI), Windows phases and macOS phases. Each macOS phase has its own checklist (tasks, verification, tests and the success criteria that can only be checked on a Mac), and that checklist is executed on the Mac, not here. The macOS checklists were executed on the Mac and are recorded as Pass.
2. **Stack (2026-12-05).** Rust core; native shells in C++ (Windows) and Swift (macOS).
3. **Standards (2026-12-05).** The Vitalis design package is the visual standard. telaviva-oled is the reference for repository structure, engineering conventions and UI technology.
4. **Decision change: weather removed (owner, 2026-12-06).** Weather, Open-Meteo forecast and geocoding, the location setting and the weather indicator and panel are removed from the product; the only network uses are the update check and the ICMP latency probe.
5. **Decision change: network tray label is DN/UP with the unit letter in the number row (owner, 2026-12-06).** The arrow is drawn as a vector shape by the shell; the number row shows the value with its binary unit letter, for example `25K`, `181K`, `2M` (see FR-010 and FR-011).
6. **Decision change: keep history while hidden is on by default for every indicator (owner, 2026-12-06).** A hidden indicator keeps its history and is sampled for it unless the user turns its option off, and then it is free again (FR-022d, F5). The sampling cost of default-hidden indicators (temperature, GPU temperature and GPU memory) must be re-measured (SC-001).
7. **Decision change: panel period defaults to 1 hour on every start (owner, 2026-12-06).** Every module panel opens at the 1 hour range each time the application starts, and its first history query asks for 1 hour. A range the person picks stays selected while the application runs, so a panel opened later in the same run keeps it. Nothing is written to the settings or the history files, so each start begins at 1 hour.
8. **Decision change: numbers use the thousands separator and decimal mark of the Windows regional format (owner, 2026-12-06); tray icon digits are exempt.** The digits follow the user's regional format, for example `14.776 KiB/s` in pt-BR, and the tray icon digits stay without a separator because an icon has room for four characters at most (FR-009).
9. **Decision change: the CPU panel shows a ring per logical CPU, colored by core class (efficiency / performance), with the group averages (owner, 2026-12-06).** A symmetric CPU has one class: every ring takes the performance color and one legend line is shown. The per-processor usage is the panel-only source `CPU_CORES`. Amendment 2026-12-08: on macOS the class of each ring is the kernel's name of its performance level (`Super`, `Performance` or `Efficiency`), so a Mac may have a super class as well; `contracts.md` holds the mapping.
10. **Decision change: panels open only by click (owner, 2026-12-06).** Panels open only by click (or Enter or Space on a focused indicator) and close only by a click outside, Esc, or a second click on the same indicator. Hovering shows the system tooltip only. The 200 ms close delay no longer exists (FR-017, SC-009).
11. **Decision change: the battery indicator is removed; Windows and macOS already have a native one (owner, 2026-12-06).** The battery module, its indicator, its panel, its thresholds and its history series are removed from the product. FR-008 is marked removed, and the battery parts of FR-001, FR-010, FR-013, FR-020 and the edge cases are dropped (Decision 11).
12. **Decision change: download and upload tray text can use a fixed unit (KiB/s or MiB/s), automatic by default; panel state words are shown with their thresholds; sections of the settings window restore defaults with a null merge patch (owner, 2026-12-06).**

Answers to the first round of clarification (2026-12-05):

| # | Topic | Decision |
|---|---|---|
| Q1 | Modules | CPU, GPU, Memory, Disk, Network down and up, Temperature. GPU temperature and GPU memory are also offered as their own indicators. Fan, power and clock are out of scope. The Temperature panel follows the CPU panel layout. |
| Q2 | Temperature on Windows | Public sources only (ACPI thermal zone, GPU temperature from the graphics driver); no driver, no third-party helper. Where none exists the module shows as unavailable. It has to be very light. |
| Q3 | Update interval | 1 s by default on Windows and 3 s on macOS (ADR 0004, amendment of 2026-12-08), configurable. |
| Q4 | History | Persisted across restarts. It must be fast and light. An embedded database (SQLite or similar, preferably Rust-native and extremely light) is allowed; the choice goes to design. |
| Q5 | Lightness budget | No fixed numbers: the minimum possible. Use the OS efficiency mode on Windows (EcoQoS) and the closest equivalent on macOS where available. |
| Q6 | Languages | pt-BR and en-US, following the system language; any other language falls back to pt-BR. |
| Q7 | Minimum systems | Windows 10 22H2 and Windows 11 on x64; macOS 14 or later on Apple Silicon. |
| Q8 | Lightness versus telaviva-oled parity | Follow telaviva-oled also in UI technology (WinUI 3 on Windows, SwiftUI and AppKit on macOS). |
| Q9 | GPU frame rate, network latency | Keep both, each configurable. Disabling them makes the app lighter; that is the intent. |
| Q10 | App menu and general options | Right-click (Windows) or item menu (macOS) with Settings, About and Quit. Settings is a separate, dedicated window like the TelaViva OLED one, with a General tab and an About tab among the others. |
| Q11 | Conflicts inside the design package | `README.md` wins over component files; component files win over token comments. GPU history uses overlapping lines; up to 4 GPUs; Temperature off by default; "Disco" in Settings and panel, `SSD` on the tray; three-digit values use the narrower vector digits, and "crisp icon" mode falls back to vector for them, except network readings, which use the pixel glyphs of decision 5 (changed 2026-12-06). |
| Q12 | Metric definitions | Disk space from the system volume by default and read/write summed over physical disks; the user can add more disks to monitoring in Settings and choose which disk each indicator represents. Network summed over physical interfaces, loopback and virtual adapters excluded. Memory on Windows shows "Em uso" and "Confirmada" instead of "Pressão". |
| Q13 | Design package location | Copied into the repository as `design/vitalis-design-system/`. |
| Q14 | Distribution | As telaviva-oled: Windows zip with SHA-256 and per-user PowerShell install and uninstall, unsigned for now; macOS ad-hoc signed zip, no notarization for now. |

Second round (2026-12-05). The owner asked to proceed with design and plan and to decide the follow-up questions; the recommended defaults were adopted:

| # | Topic | Decision |
|---|---|---|
| F1 | Weather source and location | Removed by owner decision 2026-12-06. The earlier source, location and refresh choices no longer apply. |
| F2 | Latency target | ICMP echo (no administrator rights) to the default gateway by default, or a host the user types. One probe every 10 seconds while enabled. |
| F3 | GPU frame rate | Windows only, off by default. It works when the user belongs to the "Performance Log Users" group (a one-time step the user does); otherwise Settings shows it as unavailable with that reason. macOS shows it as unavailable. |
| F4 | Tray labels for the new GPU indicators | `GTP` for GPU temperature and `VRAM` for GPU memory. |
| F5 | History of hidden indicators | Recorded for a hidden indicator only while its "keep history while hidden" option is on; the option is per indicator. Changed by owner decision 2026-12-06: on by default for every indicator (Decision 6). |

## Requirements *(mandatory)*

### Proposed solution

- **US-001**: As a user, I want to see the current processor, graphics, memory, disk, network and temperature readings next to the clock (Windows) or in the menu bar (macOS), so I know how the machine is doing at a glance.
- **US-002**: As a user, I want each reading to tell me when it reaches a warning or critical level, in color and in words, so I notice problems without reading numbers.
- **US-003**: As a user, I want to click an indicator, or press Enter or Space on it, and see a panel with the current value, secondary numbers, a history chart over a range I choose, and the processes using that resource most.
- **US-004**: As a user with more than one GPU, I want one panel that compares all of them, to choose between one tray icon with the busiest GPU or one icon per GPU, and to show GPU temperature and GPU memory as their own indicators.
- **US-005**: As a user, I want to choose in Settings which indicators appear, in which order, in which display style, with which alert thresholds, and whether the alert color is used.
- **US-006**: As a user with more than one disk, I want to add the disks I care about to monitoring and choose which disk each indicator represents.
- **US-007**: As a user, I want the app to start with the system and stay out of my way, with a way to open Settings, see About and quit.
- **US-008**: As a user who keeps the monitor running all day, I want it to cost so little CPU and memory that it does not show up as a load in Task Manager or Activity Monitor, and I want each feature I turn off to make it lighter.
- **US-009**: As a user, I want the history I chose to see (up to 7 days) to still be there after I restart the app or the computer.
- **US-010**: As a user who wants more detail, I want to turn on optional readings (GPU frame rate, network latency), knowing they cost a little more.
- **US-011**: As a user on a high-resolution screen, I want sharp tray icons at every display scale and in both light and dark taskbars.
- **US-012**: As a pt-BR or en-US speaker, I want the interface in my language with numbers formatted the way my system formats them.
- **US-013**: As a keyboard or screen reader user, I want to reach every indicator and panel and hear its name, value and state.

### Functional Requirements

#### Modules and readings

- **FR-001**: System MUST provide these modules: Processor (CPU), Graphics (GPU), Memory, Disk, Network download, Network upload and Temperature. Fan, power and clock modules are out of scope.
- **FR-002**: Processor MUST show total usage split into user and system, frequency and, where the platform exposes it, package temperature. Efficiency and performance core usage MUST be shown where the processor has both kinds of core.
  Amendment 2026-12-08: on macOS, the core usage MUST be shown for each class the Mac has (Super, Performance and Efficiency, by the kernel's performance level names); see `contracts.md`, CPU panel.
- **FR-003**: Graphics MUST show, per GPU, usage, video memory used and total, and, where available, temperature, frequency, power and fan speed. A value the platform does not expose MUST show "—", never an invented number.
- **FR-003a**: GPU temperature and GPU memory MUST be available as their own indicators, in addition to GPU usage, each with its own visibility, style, order and thresholds. Tray labels are `GTP` and `VRAM` (F4).
- **FR-003b** `[Windows]`: GPU frame rate of the foreground app MUST be an optional reading, off by default, shown in the GPU panel when enabled. It works without administrator rights when the user belongs to "Performance Log Users"; otherwise it is unavailable with that reason (F3). On macOS it is unavailable.
- **FR-004**: Memory MUST show used percentage, the used composition the platform reports (app, compressed, wired or standby), free memory and swap or page file use. On Windows the secondary number is "Confirmada" (commit charge); on macOS it is "Pressão" (memory pressure).
- **FR-005**: Disk MUST monitor the system volume by default and show its occupied percentage, free space and read and write rates (summed over physical disks for the default indicator).
- **FR-005a**: Settings MUST let the user add more disks or volumes to monitoring, remove them, and choose which disk each Disk indicator represents. Each monitored disk can have its own indicator and appears in the Disk panel. A disk that disappears (removed USB drive) shows as unavailable and comes back when reconnected, keeping its settings.
- **FR-006**: Network MUST show current received and sent rates, summed over physical interfaces with loopback and virtual adapters excluded, the connection type of the primary interface (for example "Wi-Fi · conectado"), and received and sent totals for the current day, reset at local midnight and kept across restarts.
- **FR-006a**: Network latency MUST be an optional reading, off by default, shown in the Network panel when enabled: ICMP echo to the default gateway or a host the user types, once every 10 seconds (F2).
- **FR-007**: Temperature MUST show the hottest available processor or system sensor reading from public platform sources only. On a machine where no reading is available, the module MUST be shown as unavailable in Settings with a reason, not silently empty. It is off by default.
- **FR-008 (removed)**: Removed by owner decision on 2026-12-06 (Decision 11); the battery indicator is no longer part of the product, because Windows and macOS have a native one.
- **FR-008a (removed)**: Removed by owner decision on 2026-12-06 (Decision 4); the weather module is no longer part of the product.
- **FR-009**: Readings MUST use binary units with a space (`KiB`, `MiB`, `GiB`, `KiB/s`), the decimal separator of the system locale, tabular figures, and `%` without a space, as defined by the design package.

#### Indicators

- **FR-010** `[Windows]`: Each enabled indicator MUST have its own square notification-area icon showing a short uppercase label on top (`CPU`, `GPU`/`GPU0`…, `MEM`, `SSD`, `TMP`, and `DN`/`UP` for the network icons, with a solid arrow drawn by the shell in front of the text and never an arrow character from a font) and the value below, in one of three styles: label + number, label + bar, label + columns (last five samples). On a network icon the number row shows the value with its binary unit letter glued to it in the same size (`25K`, `181K`, `2M`; `K`, `M` and `G` are KiB/s, MiB/s and GiB/s). One icon never shows two values.
- **FR-011** `[Windows]`: Icons MUST be drawn at the exact pixel size the system asks for at the current display scale (16, 20, 24, 32, 40, 48 px and up), redrawn on value, scale and taskbar theme change, never stretched, and follow the taskbar theme, not the app theme. A "crisp icon" setting MUST use the pixel master at 100% scale; three-digit values of other indicators fall back to the vector drawing. For network readings at 16 px in crisp mode, the number row (value and unit letter, for example `181K`) is drawn with pixel glyphs: 4x7 digits for 2 or 3 characters and 3x5 digits for 4 characters (changed 2026-12-06, decision 5).
- **FR-012** `[macOS]`: Each enabled indicator MUST have its own menu bar item in one of the formats the design package allows for that module (label + chart, label + read/write, label + columns, label + bars, ring + value, glyph + value, text only), drawn as a template image tinted by the system.

  Amendment 2026-12-08: the macOS menu bar items are no longer template images; see ADR 0014.
- **FR-013**: Only the value changes color, to warning at or above the warning threshold and to critical at or above the critical threshold (defaults 70% and 90%). The tooltip and panel MUST state the state as a word ("Normal", "Atenção", "Crítico"). The user MUST be able to turn the alert color off per indicator.
- **FR-014**: Indicators MUST update without animation, at the configured update interval (1 s by default on Windows, 3 s by default on macOS) and never faster than once per second. An indicator whose displayed value did not change MUST NOT be redrawn.
- **FR-015** `[Windows]`: Vitalis MUST tell the user, on first run, that Windows 11 may hide new tray icons and how to pin them.
- **FR-016**: GPU usage indicators MUST support "one icon with the highest usage" (default) and "one icon per GPU"; every GPU indicator opens the same GPU panel.

#### Panels

- **FR-017**: A click on an indicator, or Enter or Space on a focused indicator, MUST open its module panel anchored to it (native flyout on Windows, native popover on macOS). The panel MUST close only by a click outside it, by Esc, or by a second click on the same indicator. Hovering an indicator shows only the system tooltip. A panel MUST NOT open on a timer without user interaction. Changed by owner decision on 2026-12-06 (Decision 10): the earlier rule that opened the panel on hover and closed it 200 ms after the pointer left no longer applies.
- **FR-018**: Processor, Memory, Disk and Network panels MUST show the current value, secondary numbers, a history chart with a range selector (1 h default, 6 h, 12 h, 24 h, 7 days), the period peak, and the processes using the resource most: four on Windows, and `process_rows` (1 to 50, default 10) on macOS (for Network on Windows only in the optional elevated mode, ADR 0010; otherwise the panel shows the day totals in that space). Processor and memory charts use stacked bars; disk and network use mirrored bars (read or received above the axis, write or sent below). Hovering the chart shows the time and each series value. Status 2026-12-06: per-process list implemented from ETW Kernel-Network while the Network panel is open, only in the optional elevated mode (ADR 0009 and 0010); without elevation the list is not shown and the panel keeps rates, latency and day totals.
- **FR-019**: The GPU panel MUST show 1 to 4 GPUs together, each with a fixed series color, its name and type, its per-GPU numbers, an overlapping-line history chart and the processes using any GPU, with a badge of which GPU.
- **FR-020**: The Temperature panel MUST follow the Processor panel layout: current value, state word, secondary numbers and a history chart with the same range selector.
- **FR-021**: The process list MUST be collected only while a panel that shows it is open.

#### History

- **FR-022**: History MUST cover up to 7 days per enabled metric and MUST survive app and system restarts.
- **FR-022a**: History MUST keep full resolution for the most recent period and coarser aggregates for older periods, so storage and memory stay bounded regardless of uptime. Data older than 7 days MUST be removed automatically.
- **FR-022b**: Writing history MUST NOT wake the disk on every sample; writes are batched. Opening a panel MUST show the selected range without a perceptible delay.
- **FR-022c**: A missing or unreadable history store MUST NOT block startup: Vitalis keeps the unreadable store aside, starts a new one and records the event in the local diagnostic log.
- **FR-022d**: A metric whose indicator is hidden MUST NOT be sampled or stored once the user turns off that indicator's "keep history while hidden" option. The option is on by default for every indicator (F5, Decision 6).

#### Settings and app lifecycle

- **FR-023**: Settings MUST be a dedicated, separate window like the TelaViva OLED one, built with the native controls of each platform, with tabs. It MUST list every module with: visibility, display style for the current platform, order, warning and critical thresholds, and alert color on/off, plus a live preview of the indicators in light and dark.
- **FR-024**: Settings MUST include a General tab (start at login, on by default after install; update interval, 1 s by default on Windows and 3 s by default on macOS, configurable; the Windows "crisp icon" option; the GPU indicator mode), the disk selection, the optional readings (frame rate, latency) with a note that each one costs some resources, and an About tab.
- **FR-025**: Right-clicking an indicator (Windows) or using its menu (macOS) MUST offer Settings, About and Quit.
- **FR-026**: About MUST show the version and offer an update check that runs only when About opens or the user presses "Check now". It MUST NOT download or install anything.
- **FR-026a**: The app MUST make no network request other than the update check and the ICMP latency probe (the probe only while latency is enabled). Each network use MUST have an ADR, as telaviva-oled requires.
- **FR-027**: Settings MUST be stored in a versioned JSON file in the per-user app data folder. A stored value out of range MUST be clamped on load; an unreadable file MUST be kept aside as `.corrupt` and defaults loaded, without losing the rest of a readable file.
- **FR-028**: A module or reading the hardware does not support MUST be shown in Settings as unavailable with a reason and MUST NOT produce an indicator.

#### Resource use

- **FR-029**: A disabled indicator or optional reading MUST cost nothing: no sampling, no timer, no history writes and no network use for it.
- **FR-030**: While the session is locked, the screens are off or the system is asleep, Vitalis MUST stop sampling and drawing; after wake it MUST resume without a burst of catch-up work. The history gap MUST be shown as a gap, not interpolated.
- **FR-031**: Panels and the settings window MUST release their resources when closed, as far as the UI framework allows.
- **FR-032**: Vitalis MUST NOT install a kernel driver, require administrator rights, or keep a service running. Decision change 2026-12-06 (owner): optional elevated mode, off by default (ADR 0010).
- **FR-033** `[Windows]`: The always-running Vitalis process MUST run in Windows efficiency mode (EcoQoS) while no panel is visible, and leave it only while a panel is visible. The settings window, which exists only while open (architecture Decision 1), is exempt.
- **FR-034** `[macOS]`: Vitalis MUST use the macOS equivalent where available (background quality of service and allowing App Nap while nothing is visible).

#### Language, accessibility and originality

- **FR-035**: All interface text MUST be translatable and ship in pt-BR and en-US, following the system language, with pt-BR as fallback for any other language. The core returns codes, never display text. Text follows the package tone: "você", short nouns as labels, no emoji, no exclamation, no marketing text.
- **FR-036**: Every indicator and chart MUST have an accessible name with module, value and state (and time window for charts). App-drawn elements MUST show a 2 px focus ring; native controls keep the system focus. Charts MUST respect the system "reduce motion" setting.
- **FR-037**: All art MUST come from the design package or be drawn for Vitalis under its originality rules, and Vitalis MUST NOT ship font files.

### Edge cases

- A display-scale change, a monitor change or a taskbar theme change while the app runs redraws every icon at the new size and ink.
- A GPU or disk added or removed (external GPU, driver reset, USB drive) updates panels and indicators without a restart.
- A counter that resets or wraps (network or disk after a driver reset or long uptime) MUST NOT show a negative or absurd rate.
- The system clock changes or a daylight saving change happens: "today" totals and history positions stay consistent.
- The app is killed or the computer loses power: at most the last unwritten batch of history is lost, and the store stays readable.
- Network rates above 999 of a unit move to the next unit (`K` to `M` to `G`).
- No discrete GPU, no temperature source or no network: the module is unavailable or shows "—", not broken.
- Latency enabled while offline: the reading shows "—" and retries on a bounded schedule, not in a tight loop.

## Success Criteria *(mandatory)*

### Measurable Outcomes

The owner set no fixed budget: lightness is the minimum possible. Each value is measured on a named reference machine with a written procedure (`specs/archived/vitalis-system-monitor/validation/`), recorded as "Not run", "Pass" or "Fail" per platform, and kept as the baseline that later changes must not worsen.

- **SC-001**: The idle CPU and private memory of Vitalis, with the default indicators visible, no panel open and a 1 s interval on Windows or a 3 s interval on macOS, are measured over 10 minutes and recorded; with every indicator disabled the app causes no sampling at all (verified by instrumentation).
- **SC-002**: After a panel or the settings window closes, private memory returns to within 2 MiB of the idle value measured before it opened (allowing for one-time framework loading on first open, recorded separately).
- **SC-003**: Memory and history storage after 7 days of continuous running (or a simulated equivalent) are within 2 MiB of their values after 1 day.
- **SC-004**: Each disabled indicator or optional reading reduces or keeps idle CPU (never raises it), and turning on frame rate or latency shows its measured cost in the validation record.
- **SC-005** `[Windows]`: While no panel is open, the always-running Vitalis process reports EcoQoS execution-speed throttling on (checked with `GetProcessInformation(ProcessPowerThrottling)`), and it is off while a panel is open.
- **SC-006**: While the session is locked or the screens are off, Vitalis causes no wakeups from its own timers beyond one per minute.
- **SC-007**: Readings match the system tools (Task Manager on Windows, Activity Monitor on macOS) within 3 percentage points for usage and 5% for rates, sampled at the same moments.
- **SC-008** `[Windows]`: Tray icons are pixel-exact (no stretched bitmap) at 100%, 125%, 150%, 200% and 250% scale on light and dark taskbars.
- **SC-009**: A panel opens within 150 ms of a click (or Enter or Space) on its indicator, measured from the input to the first paint (Decision 10), and shows the selected history range, including the 7-day range, immediately.
- **SC-010**: History from before an app restart and before a system restart is visible in the panels afterwards.
- **SC-011**: Every module, style, threshold, disk selection and alert-color option in Settings changes the indicator within one update interval and survives an app restart.
- **SC-012**: Every interface string exists in pt-BR and en-US, and no string is shown untranslated.
- **SC-013**: The shared core builds and passes its tests with no platform-specific code outside the platform modules, so the macOS phases start from a working core.
- **SC-014**: A network capture over a full session shows only the update check, plus latency traffic when, and only when, latency is enabled.

## Clarification Needed

None. Every question was answered or decided (see Decisions).

## Notes

- **Checked on the owner's machines.** Sensor availability, accuracy and CPU cost were checked against the success criteria; the results are recorded as Pass in the validation records.
- **UI technology versus lightness.** Q8 keeps WinUI 3 (as in telaviva-oled). WinUI 3 loads a sizeable runtime, so `/codeadvisor-dev:design` must keep the idle state free of it (tray icons drawn without XAML, XAML loaded only when a panel or Settings opens) and measure the cost of first load for SC-002.
- **Originality.** The package forbids resembling any other monitor. Comparisons to existing tools are about the product category only. The app icon is "in the same visual family" as TelaViva OLED, which is the owner's own app.
- **telaviva-oled rule override.** Its `AGENTS.md` requires every feature to ship on both platforms in the same change unless the owner scopes it. Decision 1 is that scoping. Its rule of an ADR before any network use applies to latency (FR-026a); the weather use was removed on 2026-12-06 (Decision 4).
- **Branch name.** telaviva-oled documents `<type>/<short-description>` but uses plain kebab slugs in practice; this branch follows the practice. The Vitalis `ARCHITECTURE.md` should state the convention explicitly.
