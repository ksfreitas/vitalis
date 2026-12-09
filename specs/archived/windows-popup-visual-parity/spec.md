# Feature Specification: Windows popup and Settings visual parity with macOS

**Feature Branch**: `windows-popup-visual-parity`
**Input**: owner request of 2026-12-08 (this session), cross-checked with `specs/archived/vitalis-windows-parity-from-macos/spec.md`, `CHANGELOG.md` (0.1.0), `specs/archived/network-unit-bit-per-second/plan.md` and the macOS commits of 2026-12-08. In short: bring to Windows every visual and interface improvement made on macOS that applies there, for the detail panels (popups) and Settings. Tray and taskbar items are out.

## Context and Understanding

On 2026-12-08 the macOS app received many interface changes: process lists with a configurable size, scrolling panels, a three-row disk list, hottest-first temperature zones, the CPU temperature as a details row, a coloured hero value, one Network hero and a Settings window that comes to the front. A first review (`vitalis-windows-parity-from-macos`) classified 28 items and implemented none of them. This feature takes the visual and interface subset of that review, adds the macOS differences the review did not cover, and turns them into one deliverable for the Windows shell.

Claim labels (AGENTS.md):

- **Intended**: what this spec asks for.
- **Implemented**: what the code does, by reading HEAD `5f4789f` (clean tree, 2026-12-08). Read by Haiku research agents and checked against the parity spec; no build or test was run.
- **Verified**: nothing in this spec is Verified. Hands-on items on Windows stay "Not run" until a validation record says otherwise.

State of the code at HEAD (all gaps below are still open; the parity spec's line numbers are stale, the ones here are current):

- The process list is capped at four on Windows (`crates/vitalis-core/src/panel.rs:31`, `:215-227`; the shell hard-codes `kProcessRows = 4` in `native/windows/Vitalis/Panels/PanelGeometry.h:14`). No Settings control exists.
- No scroll code exists in `native/windows/Vitalis/Panels/` or `native/windows/Platform/Panel*`. A panel taller than the work area runs past the bottom edge (`PanelSizing.cpp:18-25`, `:92-93`).
- The Disk card grows with every disk, up to eight (`DiskPanelContent.cpp:224-243`).
- Temperature zones keep sensor order on Windows (`panel.rs:1239`).
- The CPU temperature is a subtitle entry (`panel.rs:339-346`, `CpuPanelContent.cpp:138-143`).
- The hero value is always the ink colour and the state line is still drawn (`PanelCommon.cpp:466-480`, `ModulePanelContent.cpp:531-539`). Note of 2026-12-08: the owner later decided that the value takes the state colour and that the state line is no longer drawn, as on macOS (FR-009, FR-010, Clarification 1).
- The Network hero is the download rate only (`panel.rs:983-989`).
- A second start of Settings calls a bare `SetForegroundWindow` (`native/windows/VitalisSettings/main.cpp:123-127`).
- The Indicators preview of the disk uses a fixed 88 % (`native/windows/VitalisSettings/IndicatorsModel.cpp:44-47`, `:261-277`).
- The CPU per-core block has no height cap: rings per row is 8, so 64 logical processors give 292 DIP and 128 give 592 DIP before the card adds its legend (`native/windows/Platform/CpuCoresLayout.h:22-26`, `CpuCoresLayout.cpp:21-42`, `:124-132`).
- Windows panels do not honour the tray unit: the Network panel always writes binary byte rates (`panel.rs:986-1001`, `format.rs:191`). ADR 0015 made that deliberate.

## Feature Description

The Windows detail panels and the Settings window behave and read like their macOS counterparts wherever the design allows:

- Panels list as many processes as the user chooses, and any panel taller than the screen scrolls instead of losing its bottom.
- The Disk panel keeps one height for up to eight disks, and the CPU panel keeps one height for any number of cores.
- The Temperature panel lists the hottest zone first, the CPU panel shows its temperature as a row, and the Network panel leads with total traffic.
- The header value takes the colour of its state.
- Settings opens in front on a second start, and its disk preview shows the real used share.

Defaults do not change for a user who touches nothing: four process rows, the 1 s interval, two network tray icons.

## Requirements *(mandatory)*

### Proposed solution

- **US-001**: As a user, I choose how many processes each panel lists, so I see more than four when I want to.
- **US-002**: As a user with a small screen or many cores, I scroll a panel that does not fit, so no card is cut off.
- **US-003**: As a user with several disks, I see three rows at a time and scroll the rest, so the Disk panel stays compact.
- **US-004**: As a user, I read the hottest temperature zone first, and the processor temperature as a row of the CPU card.
- **US-005**: As a user, I see the colour of a state on the large value and read total network traffic at the top of the Network panel.
- **US-006**: As a user, a second start of Settings brings the open window to the front, also from the taskbar or when it is minimized.
- **US-007**: As a user, the disk preview in Settings reflects the real usage of the disk I monitor.
- **US-008**: As a user with an SSD that reports it, I see the remaining health in the Disk panel.

### Functional Requirements

- **FR-001** (WP-001): The system MUST add a "Listed processes" setting (pt-BR "Processos listados") in Settings, General, with the core's range 1 to 50, applied to every panel that lists processes. The default on Windows MUST stay 4, and on macOS 10 (per-system default in `settings.rs`).
- **FR-002** (WP-001): The sampler caps (`TOP_TOTAL`, `TOP_PER_RANKING` in `crates/vitalis-sensors/src/windows/processes.rs`) MUST follow the setting, so more rows reach the panel, and only while a panel is open.
- **FR-003** (WP-002): A panel taller than its available area MUST scroll its body with the mouse wheel and the keyboard (arrows, Page Up and Down, Home, End), and MUST NOT run past the work area. The whole body scrolls, title included (design decision 1; a sticky header was dropped as costlier than the case needs).
- **FR-004** (WP-002, C3): The scroll bar MUST be the native system scroll bar if it can be used in the panel; the design README (line 5) already says the system draws scroll bars. If the panel's rendering makes that unworkable, the design stage records the reason and proposes the fallback to the owner before building a drawn bar. The scroll state MUST be exposed to UI Automation, and the focused row MUST scroll into view.
- **FR-005** (WP-003): The Disk panel MUST show at most three monitored disks and scroll the others inside a card of fixed height.
- **FR-006** (WP-002, new): The CPU per-core block MUST stay compact: above 32 logical processors the rings shrink and sit more per row, up to four rows (as macOS commit 529bb0b), so a machine with 64 logical processors does not make the panel taller than the screen. Beyond what four rows can hold, the panel scroll of FR-003 applies. The legend stays visible.
- **FR-007** (WP-005): The Temperature panel MUST list zones from the hottest to the coolest, and the zone hero MUST be the hottest.
- **FR-008** (WP-016): The CPU panel MUST show the processor temperature as a "Temperature" row (pt-BR "Temperatura") in the numbers card, after the existing rows, and MUST NOT show it in the subtitle. The subtitle keeps model and clock.
- **FR-009** (WP-017, C2): The header value MUST take the colour of its state (normal ink, warning, critical; the unavailable value dimmed) in both themes, with contrast checked against the tokens. The accessible name does not change.
- **FR-010** (WP-018, owner decision 2026-12-08, reverses the earlier wording): The popup header MUST NOT draw the state line (the state dot, the state word and the limit) under the hero value, as on macOS. The state stays in the accessible name of the header and in the tray tooltip. The README of the design package is amended so the colour of the value is allowed (conflict C2).
- **FR-011** (WP-020): The Network panel hero MUST be the sum of download and upload, with the download rate as the fallback when the sum is not available.
- **FR-012** (WP-025): A second start of Settings MUST restore a minimized window and bring it to the foreground through the same helper the panels use (`ForceForeground`).
- **FR-013** (new): The Indicators preview of a disk MUST use the real used share of the monitored volume, and keep the sample only when no volume is monitored.
- **FR-014** (WP-004): Process rows without a known rate MUST be listed after the rated rows, with `—` as the value, on Windows too (`keep_unrated` on). They never push a rated row out of the list.
- **FR-015** (WP-008): The Temperature panel MUST show the raw sensor instance name as secondary text where the Windows source provides one. No readable-name table is built.
- **FR-016** (WP-013, WP-014): A feasibility spike MUST test the Windows storage sources (the Storage Management class and the storage query IOCTL) with no elevation, no driver and no third-party tool, and record Pass or Fail per disk type. ADR 0014 MUST be written before the code. Only if the spike passes, the Disk panel gets a "Health" row ("Saúde", remaining health in percent; "Failing" in the critical colour when no percentage), read while the panel is open and at most every ten minutes, and no row when the disk reports nothing. The health keeps that cadence; the system disk temperature is read on every sample while the panel is open (see the Amendment of ADR 0017). If it fails, the row is not built and the result stays in the validation record.
- **FR-020** (owner request, 2026-12-08): The Network panel (hero, download, upload, total, per-process rates, chart axis and readout) MUST follow the network unit setting, so a fresh install (bit/s) reads in bit/s with decimal steps; `auto`, KiB/s and MiB/s keep their texts, and the volumes in bytes ("today") stay in bytes.
- **FR-021** (owner request, 2026-12-08): Settings MUST not crash when the update interval is changed, and the interval list MUST offer 1, 2, 3, 5 and 10 seconds (the macOS list), with the Windows default unchanged at 1 second.
- **FR-022** (owner request, 2026-12-08): The About page MUST show the third-party license text in a window, as the macOS Settings does, and MUST NOT open the licenses folder.
- **FR-017**: Every new user-visible string MUST exist in pt-BR and en-US and pass the string parity test, following the tone of the design package.
- **FR-018**: Every change MUST keep "disabled means free": no new timer, thread, request or reading outside the planner, and the extra process rows cost sampling only while a panel is open.
- **FR-019**: The design package MUST be edited in this same delivery, before the code that depends on it, with `README.md` first (conflicts C1 to C4 of the parity spec: hover against click, colour of the value, system scroll bars, the stale `BAT` label), then `HoverDetail`, `WindowsSettings`, `ModuleDetails`, `LiveMeters` and `PopoverPanel` as needed.

## Success Criteria *(mandatory)*

### Measurable Outcomes

- **SC-001**: With default settings, a fresh Windows install still shows four process rows, the 1 s interval and two network tray icons (unit test of the defaults).
- **SC-002**: With 10 as the setting, a panel that lists processes shows ten rows; with 50, fifty, in a viewport that scrolls (unit and layout tests).
- **SC-003**: At 100 % and 200 % scale, a panel never extends outside the work area, whatever the process rows, the disk count or the core count (sizing test).
- **SC-004**: Eight monitored disks give a Disk card with the height of three rows (layout test).
- **SC-005**: Zones given as 40, 70 and 55 degrees list as 70, 55, 40, and the zone hero is 70 (core test).
- **SC-006**: The CPU temperature appears as a row and is absent from the subtitle (core and native tests).
- **SC-007**: The Network hero equals download plus upload (native test).
- **SC-008**: All new strings pass `strings_parity_tests.cpp`, and the quality gates of AGENTS.md pass.
- **SC-009**: Hands-on checks on a real Windows machine (wheel and keyboard scroll, foreground from a minimized state, colour contrast, 64-core layout if available) are recorded in a validation record as Pass, Fail or Not run. No measured value appears before the run.

## Clarification Needed

None open. Decisions of the owner (2026-12-08):

1. **State line and hero colour**: colour the value, keep the state word, amend the design README (option A). Amended 2026-12-08: the state line is no longer drawn in the popup header (FR-010); the state word stays in the accessible name and in the tray tooltip.
2. **Rows without a rate**: list them last as `—` (option A).
3. **SSD health on Windows**: feasibility spike and ADR 0014 first, then the row only if it passes (option A).
4. **Scroll bar**: the native system scroll bar (option B). Design stage must check it is workable in the panel and report back if it is not.
5. **Sensor names**: raw instance name as secondary text (option A).
6. **Design package edits**: done in this delivery, before the code (option A).
7. **Pace**: the owner asked to continue through design, plan and implementation to the end without further stops.

## Notes

- **Out of scope (taskbar and tray)**: network unit letters, tray temperature scale (WP-015), chart and ring styles, fused network item, menu bar layout (WP-019, WP-021, WP-022).
- **Out of scope (not visual)**: gating the latency probe to the open Network panel (WP-028, P1 in the parity spec), the 3 s default interval (WP-027), and the redraw cache (WP-026). They stay in the parity spec.
- **Out of scope (not applicable)**: fans, power card, memory pressure and memory and Wi-Fi temperatures (WP-006, 007, 009, 011, 012); the "Super" CPU class, because the Windows sampler yields only Performance and Efficiency classes (`cpu_cores.rs:46-85`); "Show in Dock".
- **Already on Windows, no work**: subtitle under the title, settings pages and dialogs that scroll, settings content that follows the window width, disk size and disconnected volumes on the Disks page.
- **Network panel in bit/s**: added to the scope by the owner on 2026-12-08 (FR-020). ADR 0015 left the panels out; its amendment (plan T046) records the change.
- **Settings Limits row**: the comment at `IndicatorsPage.xaml.cpp:254` says the limit pair "wraps as a whole", but it is a horizontal stack that flips to vertical under 560 DIP. Not a visible defect found; recheck if the row clips.
- Phasing for the plan (suggested): P1 FR-007, FR-008, FR-012, FR-013; then FR-003 to FR-006 (scroll, the base of FR-001, FR-005 and FR-006) and FR-001, FR-002; then FR-009, FR-011, and the decided items; then FR-016 behind its spike and ADR 0014.
- The parity spec stays as the review record. When this feature is done, mark its WPs as done here.
- The four code review reports staged for deletion in this working tree (`git rm specs/codereview`) are unrelated to this feature and are not committed.
