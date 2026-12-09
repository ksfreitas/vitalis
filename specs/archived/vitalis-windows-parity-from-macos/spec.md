# Feature Specification: Windows parity with the macOS improvements of 2026-12

**Status**: Archived 2026-12-08. This analysis fed the work of `specs/archived/windows-popup-visual-parity` and `specs/archived/windows-temperature-fans-power`; read their plans for what was built.
**Feature Branch**: `vitalis-windows-parity-from-macos` (suggested; not created)
**Input**: the macOS work of this session, read from `CHANGELOG.md` (`## Unreleased`), `api.md`, ADR 0007 and ADR 0013, and checked against the Windows code of the same working tree.

## Summary

Priority: P1 first. A dash means no work item. "Already on Windows" needs no change.

| ID | Title | Applicability | Size | Priority |
|---|---|---|---|---|
| WP-001 | Configurable process count on Windows | Applicable | M | P2 |
| WP-002 | Flyout body scrolls; fixed-height process card | Applicable | L | P2 |
| WP-003 | Disk list: three rows visible, the rest scroll | Applicable | M | P2 |
| WP-004 | Sort order and rows without a rate | Partially applicable | S | P3 |
| WP-005 | Temperature zones hottest first | Applicable | S | P1 |
| WP-006 | Fan speeds in the Temperature panel | Not applicable (macOS-specific) | - | - |
| WP-007 | Power card (component and system power) | Not applicable (macOS-specific) | - | - |
| WP-008 | Readable sensor names | Partially applicable | S | P3 |
| WP-009 | Wi-Fi module temperature | Not applicable (macOS-specific) | - | - |
| WP-010 | GPU temperature | Already on Windows | - | - |
| WP-011 | Memory temperature | Not applicable (macOS-specific) | - | - |
| WP-012 | Memory pressure | Not applicable (macOS-specific) | - | - |
| WP-013 | SSD health and disk temperature from Windows storage data | Needs decision | L | P2 |
| WP-014 | "Health" row in the Disk panel | Needs decision | S | P3 |
| WP-015 | Temperature scale per item (bar style) | Partially applicable | M | P3 |
| WP-016 | CPU temperature as a details row, not in the subtitle | Partially applicable | S | P1 |
| WP-017 | Value colour by state in the popup header | Needs decision | S | P3 |
| WP-018 | Remove the state line from the popup header | Needs decision | S | P3 |
| WP-019 | Network: one fused tray item | Not applicable (macOS-specific) | - | - |
| WP-020 | Network popup hero is download plus upload | Needs decision | S | P2 |
| WP-021 | Menu bar item layout (width, length, icon side, labels) | Not applicable (macOS-specific) | - | - |
| WP-022 | Menu bar chart group (30 samples, SSD charts, ring, bars) | Not applicable (macOS-specific) | - | - |
| WP-023 | Settings pages and dialogs scroll; no clipping found | Already on Windows | - | - |
| WP-024 | Settings window size limits and content column | Needs decision | S | P3 |
| WP-025 | Settings window comes to the front on the second start | Partially applicable | S | P1 |
| WP-026 | Caches and redraw rules (performance) | Partially applicable | S | P3 |
| WP-027 | Default update interval of 3 s on macOS | Needs decision | S | P3 |
| WP-028 | Latency probe runs while enabled, with the Network panel closed | Needs decision | S | P1 |

Count: 4 Applicable, 6 Partially applicable, 8 Not applicable (macOS-specific), 2 Already on Windows, 8 Needs decision.

## Context and Understanding

On macOS this session added process-list settings, a temperature and power view, new sensors, popup and menu bar changes and performance work. The owner asked which of them apply to Windows.

Claim labels used below, kept apart as AGENTS.md requires:

- **Intended**: what this spec asks for.
- **Implemented**: what the code does, shown by reading it. The macOS items are Implemented with unit tests, but their hands-on checklist items are "Not run" on the Mac. This spec copies behaviour, not results.
- **Verified**: nothing in this spec is Verified. Every Windows statement comes from reading the working tree on 2026-12-08, which has uncommitted changes. No build or test was run. Line numbers refer to that tree.

Sources read: `CHANGELOG.md` Unreleased, `api.md`, ADR 0007 (amendments) and ADR 0013, `specs/archived/vitalis-system-monitor/` (spec, architecture, contracts), the design package README and the component READMEs for Windows, the core (`crates/vitalis-core/src/`), the Windows sensors (`crates/vitalis-sensors/src/windows/`), and the Windows shells (`native/windows/`).

## Decisions made

Defaults chosen in this spec, so the work can start. The owner may change any of them.

- **D1. Windows keeps four process rows by default.** `DEFAULT_PROCESS_ROWS` is one constant for both systems (`crates/vitalis-core/src/settings.rs:48`). WP-001 must make the default per system (4 on Windows, 10 on macOS), as `DEFAULT_UPDATE_INTERVAL_S` already is (`settings.rs:45`).
- **D2. Windows keeps a 1 s update interval.** FR-014 and the Q3 answer say 1 s; macOS keeps 3 s (WP-027).
- **D3. Windows keeps two network tray icons.** `design/vitalis-design-system/README.md` line 39 and FR-010 require it (WP-019).
- **D4. Windows keeps the 20 to 100 degree scale as its default.** Per-item scales are opt-in (WP-015).
- **D5. Windows keeps its settings window limits and has no content column cap.** The design gives no Windows column width (WP-024). Unrated process rows stay dropped on Windows until the owner decides (WP-004).
- **D6. The visible state word stays on Windows.** FR-013 says the panel "MUST state the state as a word" (WP-018).
- **D7. No ADR is written by this spec.** ADR 0014 is proposed for WP-013, to be written when its spike runs. ADR 0013 is the latest.
- **D8. Fans, power, Wi-Fi temperature and memory temperature stay out of Windows scope.** FR-001 excludes fan and power. No public Windows source exists for the others, and AGENTS.md forbids drivers.

## Design conflicts to resolve first

The design README wins over component files and over code (AGENTS.md). These conflicts block the items marked below.

- **C1. Hover opens the panel.** `design/vitalis-design-system/README.md` line 88 and `components/HoverDetail/README.md` say hover or focus opens the panel. Decision 10 and FR-017 say click only, and the code follows that (`native/windows/Vitalis/Host/App.cpp:635`). Fix the design files before any popup work.
- **C2. Colour only on the meter and a dot.** README line 23 limits status colours to "o preenchimento do medidor e um ponto de estado". FR-013 says "Only the value changes color". Blocks WP-017.
- **C3. System scroll bars.** README line 5 says the system draws the scroll bars. A Windows flyout scroll (WP-002) needs a decision: a native scroll bar or a drawn thumb that matches it.
- **C4. Stale tray label.** README line 35 lists `BAT`, but the battery was removed (Decision 11). Not an item of this spec; fix it with the other design edits.

## Design package changes

Listed so the design files are edited before the code that depends on them.

- `README.md` lines 88, 23, 5 and 35 (C1 to C4); `components/HoverDetail/README.md` (C1).
- `components/WindowsSettings/README.md`: the "Escala" pair under "Limiares" (WP-015) and the "Processos listados" row in General (WP-001).
- `components/ModuleDetails/README.md`, `LiveMeters/README.md`, `PopoverPanel/README.md`: list caps and scroll (WP-001 to WP-003), Health row (WP-014), temperature row (WP-016), bar scale (WP-015), state colour (WP-017).

## Requirements

Each block gives applicability, evidence (Windows files, line numbers, and the core support that exists), the Windows work by layer, acceptance criteria, and the existing test locations to extend. "Hands-on" means a run on a Windows machine, which is Not run.

### WP-001 Configurable process count on Windows

**Applicability**: Applicable. **Size**: M. **Risk**: sampler cost grows with the rows, only while a panel is open. **Priority**: P2. **Depends on**: WP-002 (above four rows the card needs a fixed height).

Intended: the `process_rows` setting (1 to 50) sets the rows of each Windows panel, and Windows keeps four by default (D1).

Evidence:
- `crates/vitalis-core/src/panel.rs:31` (`PROCESS_LIMIT` = 4) and `:213-223` (`process_list` takes four on Windows, `os_is_windows()`).
- `crates/vitalis-core/src/settings.rs:48` and `:52` (default 10 and maximum 50, the same for both systems); `:411-412` load rule.
- `crates/vitalis-sensors/src/windows/processes.rs:35-37` (`TOP_TOTAL` = 16, `TOP_PER_RANKING` = 8) and `:399-431` (the union is cut to `TOP_TOTAL`): the sampler's caps must follow `process_rows` for more rows to reach the panel.
- No process-rows control in `native/windows/VitalisSettings/` (searched).

Implement:
- Core: drop the OS gate; make the default per system; the sampler takes its ranking size from `process_rows`.
- Shell: a "Listed processes" row (pt-BR "Processos listados") in General. Model in `native/windows/Platform/GeneralPageModel.*`. Strings in `native/windows/Strings/en-US/Settings.General.resw` and `pt-BR`.

Acceptance:
- `crates/vitalis-core/tests/panel_details.rs` `cpu_processes_are_the_top_four_by_cpu_and_sorted` stays green on the Windows path with the default.
- New case in `panel_details.rs`: Windows with `process_rows` 10 gives at most 10 rows.
- `crates/vitalis-core/tests/settings_migration.rs`: Windows default 4, macOS default 10.
- `native/windows/Tests/general_page_model_tests.cpp`: bounds 1 and 50; refuses 0, 51 and 2.5.
- `native/windows/Tests/strings_parity_tests.cpp` passes.
- Cost at 4 and at 50 rows: hands-on, Not run.

### WP-002 Flyout body scrolls; fixed-height process card

**Applicability**: Applicable. **Size**: L. **Risk**: input and accessibility (wheel, keyboard, UI Automation). **Priority**: P2. **Depends on**: none. Blocks WP-001 (above four rows) and WP-003.

Intended: a Windows flyout taller than its area scrolls instead of losing its bottom. The process card keeps one height and scrolls its rows. macOS does this above 720 pt (`native/macos/Vitalis/PopoverController.swift:211`).

Evidence:
- No scroll code in `native/windows/Vitalis/Panels/` or `native/windows/Platform/Panel*` (searched, no match).
- The panel height is the content's measure (`native/windows/Vitalis/Panels/PanelWindow.cpp:285-288`). `PlacePanel` keeps it inside the work area (`native/windows/Platform/PanelSizing.cpp:92-93`). `ClampAxis` (`:18-24`) keeps the low end when the panel is taller than the area, so its bottom leaves the screen.
- Not measured: whether any current panel reaches that height at a given scale.

Implement: a scroll offset and viewport in `PanelWindow` and the content, wheel and keyboard (arrow, page, home, end), a clip, and a scroll bar per C3. Keep the scroll state in `native/windows/Platform/PanelA11yModel.*` so Narrator reads the rows. The cap is the work area minus the margins, per DPI, in `PanelSizing`.

Acceptance:
- `native/windows/Tests/panel_sizing_tests.cpp`: cap and clamp.
- `native/windows/Tests/panel_layout_tests.cpp`: rows fit the viewport; the focused row scrolls into view.
- `native/windows/Tests/panel_a11y_tests.cpp`: scroll state is exposed.
- Wheel and keyboard on a real monitor: hands-on, Not run.

### WP-003 Disk list: three rows visible, the rest scroll

**Applicability**: Applicable. **Size**: M. **Priority**: P2. **Depends on**: WP-002.

Intended: the Disk flyout shows at most three monitored disks and scrolls the rest. Windows can monitor up to eight.

Evidence:
- `native/windows/Vitalis/Panels/DiskPanelContent.cpp:226-231`: the card height grows with `raw_.disks.size()`; `:239-242` draws every row.
- `native/windows/Platform/DisksRowModel.h:17-18`: `kMaxMonitoredDisks` = 8.
- `native/windows/Platform/DiskRowsLayout.h:20-40`: 48 DIP row pitch, so eight rows need 384 DIP before the rest of the card.

Implement: cap the visible count at three in `disk_rows::CardHeight` and the row placement, and put the rows in the WP-002 viewport. The focus moves the viewport.

Acceptance: `native/windows/Tests/disk_rows_layout_tests.cpp` (cap of three, height, row four outside the viewport until scrolled, focus scrolls); `native/windows/Tests/panel_disk_network_tests.cpp`. Eight disks on hardware: Not run.

### WP-004 Sort order and rows without a rate

**Applicability**: Partially applicable. Sort is already on Windows; the unrated rows need a decision. **Size**: S. **Priority**: P3.

Intended: all lists largest first, rows with no rate last, shown as `—` (macOS). Windows drops those rows (D5).

Evidence:
- `native/windows/Platform/ProcessRows.cpp` ranks by value; `native/windows/Tests/process_rows_tests.cpp` header: "ranked by value, the larger first"; NaN ranks last.
- `crates/vitalis-core/src/panel.rs:213-223`: `keep_unrated: false` on Windows, `true` on macOS.

Implement, if the owner chooses to keep them: set `keep_unrated` on Windows; the shell draws the `—` row. Otherwise nothing.

Acceptance: `crates/vitalis-core/tests/panel_details.rs`: unrated rows last with `value` null and text `—` (if kept). `process_rows_tests.cpp` stays green.

### WP-005 Temperature zones hottest first

**Applicability**: Applicable. **Size**: S. **Priority**: P1. **Depends on**: none.

Intended: the Temperature panel lists zones from the hottest. Fans are not on Windows (WP-006).

Evidence:
- `crates/vitalis-core/src/panel.rs:1223-1232`: `let largest_first = !core.os_is_windows();` (the comment says Windows keeps sensor order).
- `crates/vitalis-sensors/src/windows/thermal.rs:1-12` and `accept_zones` (`:127`): Windows zones are ACPI thermal zones read through PDH.

Implement: core only. Remove the gate for zones. The Wi-Fi zone sorting is not needed on Windows.

Acceptance: `crates/vitalis-core/tests/panel_details.rs` with a fake sampler of three zones (40, 70, 55 degrees): order 70, 55, 40 and `zone_0` is 70. `native/windows/Tests/panel_module_tests.cpp` renders in the core's order. Hands-on, Not run.

### WP-006 Fan speeds in the Temperature panel

**Applicability**: Not applicable (macOS-specific). The macOS fan list reads the SMC. FR-001 leaves fans out of scope, and no public Windows source reports chassis fans. `FANS` is never filled on Windows (`crates/vitalis-sensors/src/lib.rs:123`; `windows/mod.rs` has no reference). GPU fan speed already comes from D3DKMT (`crates/vitalis-sensors/src/windows/gpu.rs:98`).

### WP-007 Power card

**Applicability**: Not applicable (macOS-specific). The Energy Model and SMC `PSTR` are macOS sources. FR-001 excludes power, and no public per-component energy source exists on Windows without a driver or helper (AGENTS.md). `ENERGY` (`lib.rs:132`) is never filled on Windows.

### WP-008 Readable sensor names

**Applicability**: Partially applicable. The raw name can be shown on Windows; a readable name needs a mapping that no public source gives. **Size**: S (raw name), M (readable names). **Priority**: P3.

Evidence:
- The core sends the `label` member only where the platform gives names; api.md (`vt_panel_details`, line 328) says Windows has none.
- `crates/vitalis-sensors/src/windows/thermal.rs:275-283`: the PDH reply carries the instance name per item, and the sampler keeps only the value.

Implement: keep the instance name, pass it as `label` (a code the shell shows as secondary text). Readable names need the owner's decision (no source, so no text in pt-BR or en-US yet).

Acceptance: a new case in `thermal.rs` tests keeps the name; `native/windows/Tests/core_json_panel_fields_tests.cpp` reads `label`. Name content on hardware: Not run.

### WP-009 Wi-Fi module temperature

**Applicability**: Not applicable (macOS-specific). It reads the SMC key `TW0P`, an Apple key described only by community documentation (ADR 0007). The Windows WLAN API exposes no temperature.

### WP-010 GPU temperature

**Applicability**: Already on Windows. D3DKMT `ADAPTERPERFDATA` gives the temperature (`crates/vitalis-sensors/src/windows/gpu.rs:101-102`, `:116`), shown by the GTP indicator and the GPU panel (FR-003a). The SMC `Tg` fallback is macOS-only. Keep the dash for a missing value (GpuPanel README).

### WP-011 Memory temperature

**Applicability**: Not applicable (macOS-specific). It reads SMC `Tm` keys. No public Windows source reports memory temperature; the SPD sensors need a driver, which AGENTS.md forbids.

### WP-012 Memory pressure

**Applicability**: Not applicable (macOS-specific). Windows already shows the equivalent number, "Confirmada" (commit charge, FR-004).

### WP-013 SSD health and disk temperature from Windows storage data (candidate)

**Applicability**: Needs decision. The feature is a candidate. Nothing here is claimed to work. **Size**: L (spike M). **Priority**: P2. **Depends on**: ADR 0014 (proposed, D7).

Intended (candidate): show the SSD's remaining health and its temperature on Windows, as macOS does (ADR 0013), with no driver, no elevation and no third-party tool.

Evidence:
- Architecture Decision 13 (`specs/archived/vitalis-system-monitor/architecture.md`, Windows table, about lines 131-146) has no disk health or disk temperature source.
- `crates/vitalis-sensors/src/windows/disk.rs:1-6`: the disk sampler uses `IOCTL_DISK_PERFORMANCE` and volume extents with access 0.
- Core support exists: `DISK_HEALTH` (`crates/vitalis-sensors/src/lib.rs:137`) and `DISK_TEMP` (`:143`) are bits the Windows sampler never fills; api.md `disks[i]` `health`, `health_pct_used`, `temp_text` (line 328) are the shared output.

Candidates to test, not verified:
- (a) The Storage Management WMI class `MSFT_StorageReliabilityCounter` (namespace `root\Microsoft\Windows\Storage`), documented by Microsoft with temperature and wear fields.
- (b) `IOCTL_STORAGE_QUERY_PROPERTY` for a temperature or NVMe health-log query, with the access-0 handle style of `disk.rs`.

Open questions for the spike: whether each works without administrator rights on Windows 10 22H2 and 11; which disks report; the cost of a WMI call (COM start-up) in a resident app, which sets the cache interval (macOS reads at most every ten minutes).

Implement after the decision: a Windows module that fills `DISK_HEALTH` and `DISK_TEMP` only while the Disk panel is open, and the core output of api.md. Strings through WP-014.

Acceptance: the spike writes a validation record in this spec's `validation/` folder with Pass or Fail per disk type (Not run until run on Windows). Unit tests for the parsing in `disk.rs`. ADR 0014 written before the code.

### WP-014 "Health" row in the Disk panel

**Applicability**: Needs decision (depends on WP-013). **Size**: S. **Priority**: P3.

Intended: one row, "Health 97%" (remaining health, 100 minus the used percent). A failing disk shows the critical colour and the word "Failing" when it gives no percentage. No row when nothing is reported (ADR 0013, amendment 2026-12-08).

Evidence: the macOS row and its rules are ADR 0013 (Decision items 6 and 7, amendment). The Windows Disk panel has its extra card in `native/windows/Vitalis/Panels/DiskPanelContent.cpp` (`DrawExtraCard`, line 234).

Implement: the row, strings `panel.disk.health` (pt-BR "Saúde", en-US "Health") and the state words already used by the panel. The accessible name reads label and value.

Acceptance: `native/windows/Tests/panel_disk_network_tests.cpp` and `panel_wording_tests.cpp`: text, no row when absent, "Failing" without a percentage, critical colour.

### WP-015 Temperature scale per item (bar style)

**Applicability**: Partially applicable. The setting exists in the core; the Windows bar style has a fixed scale. **Size**: M. **Priority**: P3. **Depends on**: design update (WindowsSettings "Escala" row, LiveMeters bar scale).

Intended: `scale_min_c` and `scale_max_c` (for `tmp` and `gtp`) set the scale of each item. Windows gains it for the bar and column styles; the default stays 20 to 100 (D4).

Evidence:
- `crates/vitalis-core/src/frame.rs:555-558` (`CelsiusScale::WINDOWS` = 20 to 100); `:571-574` (`celsius_scale_of` returns it whenever `os_windows`); `:1159` and `:1177` (`normalize`, `columns_of` use the scale).
- `crates/vitalis-core/src/settings.rs:160-167` (fields), `:216-232` (scale and span), `:886-903` (validation); these run on both systems.
- No scale string in `native/windows/Strings/en-US`; the WindowsSettings README has no scale row.

Implement: `celsius_scale_of` ignores the OS gate; the Indicators row for Windows gets a "Escala" pair of NumberBox controls, 20 degrees apart, with the same limits as the core; strings in pt-BR and en-US.

Acceptance: `crates/vitalis-core/src/frame.rs` test at `:2014-2032` asserts the Windows fixed scale and must change to the default case; new case: 30 to 90 scales the bar. `crates/vitalis-core/tests/settings_migration.rs` range cases. `native/windows/Tests/indicators_row_model_tests.cpp` for the row.

### WP-016 CPU temperature as a details row, not in the subtitle

**Applicability**: Partially applicable. The change is the CPU panel only; memory, disk and Wi-Fi have no Windows temperature source (WP-009, WP-011, WP-013). **Size**: S. **Priority**: P1. **Depends on**: none.

Intended: the processor temperature leaves the subtitle and becomes a "Temperature" row in the numbers card, as macOS does.

Evidence:
- `crates/vitalis-core/src/panel.rs:336-342`: the temperature is a subtitle entry on both systems.
- `native/windows/Vitalis/Panels/CpuPanelContent.cpp:140-142`: the subtitle tail is the temperature; `native/windows/Platform/CpuSubtitleText.*` composes model, clock and tail.

Implement: core moves the entry to `numbers` as `temperature`, after the existing rows. Shell: the subtitle keeps model and clock; the row uses the label "Temperature" (pt-BR "Temperatura"), added to `native/windows/Strings/*/Panels.Cpu.resw`.

Acceptance: `crates/vitalis-core/tests/panel_details.rs:251` (`cpu_panel_shows_the_temperature_with_the_tmp_indicator_hidden`) moves to the numbers key; `native/windows/Tests/cpu_subtitle_tests.cpp` has no temperature in the subtitle; `panel_module_tests.cpp` lists the row. No design change needed for this one.

### WP-017 Value colour by state in the popup header

**Applicability**: Needs decision (C2 first). **Size**: S. **Priority**: P3.

Intended: the large value takes the state colour (normal ink, warning orange, critical red, unavailable dimmed), as on macOS.

Evidence:
- `native/windows/Vitalis/Panels/PanelCommon.cpp:466-481` (`DrawHero`): the value is always `theme.kInk`; the state shows only as a dot (`StateColor`, `:480`).
- FR-013 (`specs/archived/vitalis-system-monitor/spec.md:115`) supports it; design README line 23 and LiveMeters forbid it (C2).

Implement after the design: `DrawHero` colours the value by state; the unavailable value is dimmed; the accessible name is unchanged.

Acceptance: `native/windows/Tests/panel_snapshot_tests.cpp` and the golden images in `native/windows/Tests/golden/` updated; `panel_wording_tests.cpp`; contrast checked in both themes against the tokens.

### WP-018 Remove the state line from the popup header

**Applicability**: Needs decision (conflicts with FR-013). **Size**: S. **Priority**: P3.

Intended (macOS): the state line is no longer drawn; the state is still spoken.

Evidence:
- Windows draws the state line with its thresholds: `PanelCommon.cpp:466-481`, `ModulePanelContent.cpp:533-538`; tests `native/windows/Tests/state_line_tests.cpp`.
- FR-013: "The tooltip and panel MUST state the state as a word."
- Already on Windows: the subtitle sits directly under the title (`ModulePanelContent.cpp:118-134`, `kSubtitleTop`).

Recommendation: keep the visible word (D6) and move only the thresholds out of the line. Removing the word from the visible panel needs an FR-013 amendment.

Acceptance: `native/windows/Tests/state_line_tests.cpp` and `panel_a11y_header_tests.cpp`: the state is still spoken and read.

### WP-019 Network: one fused tray item

**Applicability**: Not applicable (macOS-specific). Windows keeps two icons: design README line 39 and the WindowsTray README ("Download e upload são ícones separados"), and FR-010. "No ring for network" is already true (the Windows tray has no ring style).

### WP-020 Network popup hero is download plus upload

**Applicability**: Needs decision. The core is ready on both systems; the Windows hero is the download rate. **Size**: S. **Priority**: P2.

Intended: the Network hero is the sum of download and upload (macOS). The title "Network" already matches on Windows (`native/windows/Strings/en-US/Resources.resw:79-80`).

Evidence:
- `crates/vitalis-core/src/panel.rs:976-981`: the hero is the `net.down` rate on both systems.
- `crates/vitalis-core/src/panel.rs:994`: the `total` entry is added on both systems; `network_total` (`:1055`).
- api.md (`vt_panel_details`, line 328): on macOS the `total` entry is the hero.

Implement, if approved: `native/windows/Vitalis/Panels/NetworkPanelContent.cpp` takes the hero from `numbers["total"]`. Shell only. The design defines no network hero (ModuleDetails), so the owner confirms the change.

Acceptance: `native/windows/Tests/panel_disk_network_tests.cpp`: hero equals down plus up; without `total` the download stays the hero. Not run on hardware.

### WP-021 Menu bar item layout (width, length, icon side, labels)

**Applicability**: Not applicable (macOS-specific). Status-item length, the variable width, the right-hand icon, the dimmed right-aligned label and the `DWN`/`UPL` abbreviations are menu bar layout (`native/macos/Vitalis/StatusItems.swift`, `MenuBarRendererDrawing.swift`). Windows icons are fixed 16 px logical squares with DN/UP labels (design README lines 35, 68). Nothing to port.

### WP-022 Menu bar chart group (30 samples, SSD charts, ring, bars)

**Applicability**: Not applicable (macOS-specific). The 30-point chart (`native/macos/Vitalis/MenuBarRendererModel.swift:75`), the SSD write and read chart, the SSD ring and the removal of bar and column styles belong to the macOS styles table. Windows keeps label plus number, bar and columns, with five samples by design (design README lines 40 and 71).

### WP-023 Settings pages and dialogs scroll; no clipping found

**Applicability**: Already on Windows. Found by reading, not run. **Size**: none. **Priority**: none.

Evidence:
- All settings pages except Indicators use `MakeSettingsPage` (`native/windows/VitalisSettings/SettingsControls.cpp:267-280`, vertical scroll only; About, Disks, General, Optional call it). Indicators has its own `PageScroll` (`IndicatorsPage.xaml:36`), so an expanded row scrolls with the page.
- The two dialogs hold one short wrapped text each: `GeneralPage.xaml.cpp:564-583` and `IndicatorsPage.xaml.cpp:1072-1085`.
- Narrow-window rules exist: controls wrap below 476 DIP and navigation goes compact below 780 DIP (`native/windows/Platform/SettingsLayout.h:8-9`, `:41`; `native/windows/VitalisSettings/SettingsWindow.xaml.cpp:198`).

Acceptance: none needed. Re-check if a page or dialog gains a long list.

### WP-024 Settings window size limits and content column

**Applicability**: Needs decision. **Size**: S. **Priority**: P3.

Evidence: Windows minimum 640 by 560 DIP and default 1040 by 760 DIP (`native/windows/Platform/WindowSizing.h:13`, `:17`), held inside the work area and applied in `SettingsWindow.xaml.cpp` (`WM_GETMINMAXINFO`). The 560 and 640 pt column comes from macOS (`design/vitalis-design-system/components/MacSettings/README.md` line 8). The WindowsSettings README sets no column width.

Recommendation: keep Windows as it is (D5) until the design gives a Windows column width.

### WP-025 Settings window comes to the front on the second start

**Applicability**: Partially applicable. Restore is on Windows; the foreground fallback is not. **Size**: S. **Priority**: P1.

Intended: a second start brings the open settings window forward, also when minimized or behind other windows (the macOS fix).

Evidence:
- `native/windows/VitalisSettings/main.cpp:108-128` (`activateRunningWindow`): restores an iconic window, then calls `SetForegroundWindow` directly.
- `native/windows/Platform/ForegroundWindow.cpp:6-17` (`ForceForeground`, which shares input with the foreground thread) is used by the panels (`native/windows/Vitalis/Panels/PanelWindow.cpp:222-226`) and the tray menu (`native/windows/Vitalis/Host/TrayMenuWindow.cpp:248-249`).
- The first instance handles only the page message (`SettingsWindow.xaml.cpp:264-272`).

Implement: call `ForceForeground` in `activateRunningWindow` and keep the restore. Whether a plain call fails on hardware is not known.

Acceptance: a test with the window seam in `native/windows/Tests/settings_launcher_tests.cpp` for the call order. Hands-on (minimized, behind another app), Not run.

### WP-026 Caches and redraw rules (performance)

**Applicability**: Partially applicable. Most of it is already on Windows. **Size**: S. **Priority**: P3.

Already on Windows:
- Change-only redraw: `native/windows/Platform/TrayModel.cpp:520-550` (`Redraw` only when `changed` or pending); the core sets `changed` by comparing frames (`crates/vitalis-core/src/frame.rs:919`).
- Bounded icon cache, 64 entries, least recently used: `native/windows/Platform/IconCache.h:55-57`.
- Brush, stroke and typography cache: `native/windows/Vitalis/Panels/PanelCommon.cpp:59-128`; text styles built once per content (`ModulePanelContent.cpp:96`).
- No bitmap cache of charts, so there is nothing to remove.

Missing: `MeasureLine` builds a text layout on every call (`PanelCommon.cpp:425-435`).

Implement only if a measurement shows a cost: a small measurement cache keyed by format and text, bounded.

Acceptance: a test in `native/windows/Tests/panel_layout_tests.cpp` if added. Measured cost: Not run.

### WP-027 Default update interval of 3 s on macOS

**Applicability**: Needs decision. The Windows default is 1 s (D2). **Size**: S. **Priority**: P3.

Evidence: `crates/vitalis-core/src/settings.rs:45` (`if cfg!(target_os = "macos") { 3 } else { 1 }`). FR-014 and Q3 say 1 s.

Recommendation: keep 1 s on Windows. Decide only after a measured Windows CPU figure, recorded in a validation record. Not run.

**Related behavior (both platforms)**: the update interval paces only the menu bar or tray rendering. While a popover or panel is open the app samples and redraws once per second. The owner decided on 2026-12-08 that Windows follows the same rule; it is implemented in `App.cpp` (`ApplyTickPace`) and Not run on Windows.

### WP-028 Latency probe runs while enabled, with the Network panel closed

**Applicability**: Needs decision (disabled-means-free check). **Size**: S. **Priority**: P1. **Depends on**: owner decision (Clarification 1).

Finding: the same happens on Windows and macOS, because the planner is shared. The latency probe starts whenever `latency.enabled` is set, even when the Network panel is closed and no indicator shows it.

Evidence:
- `crates/vitalis-core/src/planner.rs:74-76`: `LATENCY` is requested whenever `settings.latency.enabled`.
- The value appears only in the Network panel (`crates/vitalis-core/src/panel.rs:1006-1007`); no indicator uses it.
- Windows: the worker starts on the request (`crates/vitalis-sensors/src/windows/mod.rs:313-317`) and sends one echo every 10 s (`windows/latency.rs` header).
- The test `crates/vitalis-core/tests/planner_matrix.rs:543-546` pins the behaviour.
- The contract state machine (`specs/archived/vitalis-system-monitor/contracts.md:340`) already lists "no longer requested by the tick plan" as an exit.
- AGENTS.md ("disabled means free") and FR-029 cover disabled readings. F2 says "one probe every 10 seconds while enabled", so the owner decides.

Recommendation: request `LATENCY` only while the Network panel is open. The first reply after opening shows `—`. The latency stays an optional reading that costs nothing while closed.

Acceptance (if approved): `planner_matrix.rs`: enabled with no panel gives no `LATENCY`; with the Network panel open it does. `windows/latency.rs` tests stay green. Hands-on: Not run.

## Phases and dependencies

| Phase | Work packages | Depends on | Gate |
|---|---|---|---|
| 0. Decide and design | D1 to D8, C1 to C4, the design files of the list above, ADR 0014 proposal | owner answers | design README conflicts resolved first |
| 1. Quick wins | WP-005, WP-016, WP-025, and WP-028 if approved | Phase 0 for WP-028 | unit tests green; Windows defaults unchanged |
| 2. Flyouts and lists | WP-002, then WP-003 and WP-001 | WP-002 first | scroll and cap tests; default rows still 4 |
| 3. Disk health | WP-013 spike and ADR 0014, then WP-014 | ADR 0014 accepted | validation record, Not run until run on Windows |
| 4. Header and scale | WP-017, WP-018 if decided, WP-015, WP-020 if approved | design updated (C2, C3, scale and settings rows) | snapshot tests; FR-013 amendment if the word leaves the panel |
| 5. Measure and close | WP-026 and WP-027 measurements; validation record | all above | numbers recorded only after the run |

Priority order: P1 (WP-005, WP-016, WP-025, WP-028), then P2 (WP-002, WP-001, WP-003, WP-013, WP-020), then P3.

## Success criteria

- **SC-001**: after Phases 1 and 2, the default Windows output is unchanged: four process rows, the 20 to 100 degree scale, the 1 s interval and two network icons. Checked by unit tests of the Windows defaults.
- **SC-002**: every new user-visible string exists in pt-BR and en-US and passes `strings_parity_tests.cpp`.
- **SC-003**: no cost, accuracy or hardware result is written into docs or comments before a run. Validation records hold Pass or Fail per item, and Windows hands-on items stay Not run until executed.
- **SC-004**: each change passes the quality gates of AGENTS.md (`cargo fmt`, `clippy -D warnings`, `cargo test --workspace --all-targets --locked`, and MSVC warning level 4 for `native/windows/Platform`). The implementer runs them; this spec did not.

## Edge cases

- Process rows above the number of processes: the list is shorter, with no blank rows.
- A disk with no health data, on either system: no row.
- No zone or fan reading: the hero is unavailable with its reason, not zero.
- Keyboard focus on the last row of a scrolled list: the viewport follows it, and Narrator reads the position.

## Out of scope

- Any change to macOS code, its tests or its validation records.
- Windows fans, power, memory temperature and Wi-Fi temperature (D8).
- New indicators or new tray styles.
- Edits to ADRs, the design files, `CHANGELOG.md` or `api.md`. This spec only proposes them.
- The IPv6 latency question in contracts.md (an open owner decision of its own).

## Not run / unverified

- Nothing here is verified on Windows hardware. Every Windows statement is Implemented by reading the tree of 2026-12-08 (uncommitted changes present). No build and no test run, as instructed.
- Unverified: storage counter feasibility (WP-013), the foreground behaviour of the second start (WP-025), flyout scrolling and hit testing (WP-002), the cost of extra rows (WP-001), the PDH zone names (WP-008).
- The macOS items being copied are themselves Not run on the Mac checklist, so their behaviour is not verified either. No measured value appears in this spec.

## Clarification needed

1. **WP-028**: approve gating the latency probe to the open Network panel (changes F2 wording "while enabled")?
2. **WP-017 and WP-018**: colour the popup value by state (needs C2 resolved), and may the visible state line go (needs an FR-013 amendment)?
3. **WP-020**: should the Windows Network hero become the sum of download and upload?
4. **WP-004**: keep Windows dropping rows without a rate, or show them last as on macOS?
5. **WP-013**: approve a feasibility spike for Windows storage health and temperature, and the ADR 0014 it would need?
6. **WP-015**: add a per-item temperature scale to the Windows Settings Indicators page?
7. **WP-027**: keep 1 s on Windows until a measurement exists?
