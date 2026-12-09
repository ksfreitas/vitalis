# Architecture: Windows popup and Settings visual parity with macOS

**Feature**: windows-popup-visual-parity **Date**: 2026-12-08 **Branch**: `windows-popup-visual-parity` **Specs**: [spec.md](spec.md)

## Summary

Bring the macOS panel and Settings improvements to the Windows shell. Most of the work is in the shell (a scroll model for the panel window, a configurable process count, a few new rows, colour by state) and a small core change (per-system defaults, ordering and one moved row). The panel window gets the native system scroll bar through `WS_VSCROLL` and a pure, tested scroll model; the Disk list uses the same model with a child scroll bar.

## Technical Context

**Language/Stack**: Rust core and sensors (`crates/`), C++20 Win32 + Direct2D/DirectWrite panel (`native/windows/Vitalis`), UI-free C++ library (`native/windows/Platform`), WinUI 3 Settings (`native/windows/VitalisSettings`).
**Key Dependencies**: none new. Native Win32 scroll bar, PDH and `DeviceIoControl` are platform facilities.
**Storage**: `settings.json` (member `process_rows` already exists in the core).
**Testing**: `cargo test --workspace --all-targets --locked`; native `tests.exe` (custom `TEST()` registry, run with a name substring), strings parity test. Build with `scripts/build-windows.ps1`.
**Platform**: Windows 10 22H2 and 11. macOS code is not touched except where the shared core changes; those changes are gated so the macOS wire format stays as it is.

## Technical Decisions

### Decision 1: Panel scrolling uses the native `WS_VSCROLL` bar on the panel window

**What**: The panel window (`Vitalis.Panel`, a plain `WS_POPUP` with a `ID2D1HwndRenderTarget`, no layering or DirectComposition) gets `WS_VSCROLL`. `Relayout` measures the content at 340 DIP, caps the window height to the work area minus two margins, and when the content is taller it shows the bar (`SetScrollInfo`, `SIF_RANGE|SIF_PAGE|SIF_POS`) and widens the window by the bar width (`GetSystemMetricsForDpi(SM_CXVSCROLL, dpi)`), so the client stays 340 DIP wide and the content layout does not change. The offset is applied as a Direct2D translation plus a clip in `DrawPanelContent`. The window converts pointer coordinates by adding the offset before it calls the content.
**Why**: The design README says the system draws scroll bars (spec FR-004, owner option B). The window is opaque and has no backdrop, so nothing blocks a non-client bar.
**Alternatives Considered**: a child `SBS_VERT` control (extra window to place and focus), a drawn thumb (rejected by the owner, and extra drawing code).
**Trade-offs**: the title and header scroll away with the body (spec FR-003 asked for a header that stays). A sticky header needs the content to draw twice or to expose its header, which costs more than the case needs: the panel scrolls only on small screens or very tall content. The spec text is amended to "the body scrolls".
**Hands-on, Pass (owner run)**: that clicking the bar keeps the panel open (the close rule keys only on `WM_ACTIVATE(WA_INACTIVE)`; a click on the non-client bar of the active window should not send it), and how DWM corner rounding treats the bar ends. Recorded as Pass in `validation/`.

### Decision 2: One pure scroll model, shared by the window and the Disk list

**What**: A new UI-free `Platform/ScrollModel.h/.cpp`: `ScrollState{ viewport, content, offset }` with `Clamp`, `ScrollBy`, `ScrollToRevealed(top, bottom)`, `WheelLines(delta, linesPerNotch)` (reads `SPI_GETWHEELSCROLLLINES` in the shell), `Page`, `Home`, `End`, `Fraction`. All the arithmetic and the tests live here. The window and the Disk card each hold one.
**Why**: Testable without a window, and one rule for both.
**Alternatives Considered**: scroll code in `PanelWindow` only (untestable, duplicated for the Disk list).

### Decision 3: Cap the window height in `PanelWindow`, not in `Measure`

**What**: `Measure` stays monotonic and unaware of the screen (`ModulePanelContent` keeps `maxHeight_`). `PanelSizing` gets a pure `PanelViewportHeight(contentHeight, workArea, margin, dpi)` and `PanelSizeForDpi` takes the bar width. `PlacePanel` is unchanged apart from the new size.
**Why**: `IPanelContent::Measure` has no height input, and changing it touches every content class.

### Decision 4: Input, focus and keyboard

**What**: `PanelWindow` handles `WM_MOUSEWHEEL` and `WM_VSCROLL` (new). Keys: `ModulePanelContent::OnKey` runs first; when it returns false (no focus stop active), `PanelWindow` scrolls: Up and Down by a line, Page Up and Page Down by a viewport, Home and End to the ends. After any handled key the window builds the accessible model (already cheap), finds the focused item's rectangle and calls `ScrollToRevealed`. No new `IPanelContent` method is needed for focus.
**Why**: The focus rectangles are already computed in the a11y model; reusing them avoids a new interface.

### Decision 5: UI Automation exposes the scroll state

**What**: `PanelElement` (hand-rolled COM provider) gains `IScrollProvider` on the root, served through a new `PanelA11yRequest::Action`: `VerticallyScrollable`, `VerticalScrollPercent`, `VerticalViewSize`, `Scroll`, `SetScrollPercent`. The accessible rectangles are translated by the offset, clipped to the viewport and `IsOffscreen` is real. `PanelA11yModel` rectangles are built in content coordinates and clipped last. `FingerprintOf` includes the offset so a scroll raises the structure event.
**Why**: FR-004 and the existing accessibility standard of the panels.

### Decision 6: The Disk list is a viewport of three rows with its own scroll

**What**: `disk_rows::CardHeight` caps the visible rows at `kVisibleDiskRows = 3` (card 188 DIP at three rows). `DiskPanelContent` draws the rows inside a clip with its own `ScrollState`. `IPanelContent` gets two defaulted methods: `bool InnerScroll(InnerScrollInfo*)` (rect in content DIP, content height, offset) and `void SetInnerOffset(float)`. `PanelWindow` creates one child `SBS_VERT` scroll bar over that rect when the rows exceed three, and routes the wheel to the inner region first, then to the window when the inner region is at its end. The row focus moves the offset (`ScrollToRevealed`). Hit tests and a11y rects add the inner offset.
**Why**: Spec FR-005 asks for a fixed-height card with three rows.
**Alternatives Considered**: let the window scroll cover the Disk list (rejected: eight disks make a 428 DIP card).

### Decision 7: Process rows are a setting, the shell reserves the configured count

**What**:
- Core: `DEFAULT_PROCESS_ROWS` becomes per system, as the update interval already is (`if cfg!(target_os = "macos") { 10 } else { 4 }`). `process_list` loses its Windows branch: limit is `process_rows`, `keep_unrated` is true on both systems (Decision 8). `PROCESS_LIMIT` is removed.
- Sampler: `WindowsSampler` implements `set_process_rows`; `ProcessSampler` gets a `rows` field. `rank_union` takes `per_ranking = rows.max(8)` and a total of `per_ranking * ranking_count`, capped at 200. `net_processes.rs` `CANDIDATE_LIMIT` becomes `rows.max(8)`. The cost grows with the rows only while a panel that lists processes is open (the planner already requests `PROCESSES` only then).
- Shell: `kProcessRows` becomes a value. `PanelGeometry` functions take `rows`. `App` reads `process_rows` from the settings (`CoreBridge`) and hands it to the panel content through a new defaulted `IPanelContent::SetProcessRows(int)`, called before `Measure`. `ProcessCardHeight(rows)` reserves `rows` rows. The GPU card (`kGpuProcessRows`), the Network card and `BuildProcessRows(maxRows)` use the same value.
- Settings: a "Listed processes" row (`NumberBox`, 1 to 50, pt-BR "Processos listados") in General, a model in `GeneralPageModel` (`ProcessRowsPatch`, bounds from the core, reset patch gets `process_rows: null`), strings `settings.general.process_rows.name` and `.help` in both languages.
**Why**: One value drives the whole chain, and the default stays four on Windows.
**Trade-off**: above about eight rows a panel taller than a small screen scrolls through Decision 1. A process card with its own inner scroll was not added: one inner region (the Disk list) is enough for the spec.

### Decision 8: Rows without a rate are listed last as `—`

**What**: `keep_unrated` is true on Windows. The core already sorts NaN last and writes `{"value": null, "text": "—"}`. `ParseProcessRow` in `CoreJson.cpp` turns null into 0.0; the row keeps its text `—` and a zero bar. A native test pins the parse of a null value. The network list keeps its own filter.

### Decision 9: Temperature zones hottest first, CPU temperature as a row

**What**: `largest_first` loses the Windows gate (`panel.rs:1239`); fans share the flag and Windows has none. The zone hero is already `thermal.hottest_c`. The CPU temperature moves to `numbers` as `temperature` after the existing rows only when `os_is_windows()`; macOS keeps its wire format (its shell reads either place). The Windows CPU panel adds the row (`panel.number.temperature`, "Temperature" and "Temperatura", in `Panels.resw`), drops the subtitle tail and keeps `ComposeCpuSubtitle(model, clock, "")`.
**Why**: The macOS shell is not testable here, so its wire format is not changed.

### Decision 10: Sensor names as secondary text

**What**: `thermal.rs` reads the PDH instance name with each value (`PdhGetFormattedCounterArray` item names) and fills `zone_names` parallel to the accepted zones, with the same mask as `accept_zones`. The core already writes `label`. The shell: `PanelText` gets `label`, `ParsePanelText` reads it, `NumberRow` gets `detail`, `BuildNumberRows` fills it, `DrawNumbersGrid` draws it after the label in `kInkMuted`, cut to fit. The zone labels "Zone 1" to "Zone 8" stay.
**Why**: Spec FR-015, raw name only, no table.

### Decision 11: Hero value colour by state, state line unchanged (amended)

**What**: A pure `HeroValueRole(state)` in `Platform/PanelRules`: 0 and 4 give ink, 1 warning, 2 critical, 3 muted. `DrawHero` uses it for the value only; the dot, the word and the state line stay. A native test checks the contrast of `kStatusWarn` and `kStatusCrit` against the panel surface in both themes at the large-text threshold (3:1), and the design README is amended so the value may take the state colour.
**Why**: Owner decision A. Mapping `4` (no thresholds) to ink matches macOS and keeps the Network hero in ink.

**Amendment (2026-12-08)**: the state line is no longer drawn. `DrawHero` keeps only the value, coloured by `HeroValueRole`; the dot, the state word and the limit are not drawn in the popup header, as on macOS. The accessible name of the header keeps the state line, and the tray tooltip keeps the state word. The "state line stays" part of this decision is reversed; the colour part stands.

### Decision 12: Network hero is the total

**What**: `NetworkPanelContent` rewrites `data.hero.text` from `numbers["total"]` when present, and keeps the download text otherwise. The `total` row is not added to the grid. The chart series are unchanged.

### Decision 13: CPU core rings stay compact, no new scroll

**What**: `CoreRingGridFor` gets a dense mode: up to 32 logical processors keep today's 8 per row. Above that, the rings per row grow so the block never exceeds four rows, with the diameter and gap shrinking to a floor (diameter 8 DIP, gap 2 DIP, 29 per row). Above 116 logical processors the window scroll of Decision 1 takes over. Constants in `CpuCoresLayout.h`, tests in `cpu_cores_layout_tests.cpp`.
**Why**: macOS commit 529bb0b did the same (compact rings so the panel does not scroll). It is cheaper than a second inner scroll. The spec's FR-006 is amended from "scroll its rings" to "compact rings".

### Decision 14: Second start of Settings uses `ForceForeground`

**What**: A new `Platform/SettingsActivation.h/.cpp` with `IWindowOps` (`IsIconic`, `Restore`, `SetForeground`, `ForceForeground`) and `ActivateSettingsWindow(hwnd, ops)`: restore if minimized, then `SetForeground`; if refused, `ForceForeground`. `main.cpp` passes real ops. A test with a fake records the call order.

### Decision 15: The Indicators disk preview uses the real used share

**What**: A pure `DiskUsedPercentFor(slot, disks, capabilities, usageByVolume)` in `Platform` (uses `UsedPercent` of `DisksRowModel`). `PreviewSpecs` gets an optional map slot to percent; a slot not in the map keeps the 88 sample. `IndicatorsPage` reads the usage of the visible disk indicators once when the page opens, on a worker thread with `ReadVolumeUsage` (as `DisksPage` does), then re-runs `ShowPreview` on the UI thread. Never on a tick.

### Decision 16: Disk health is a spike first, with the IOCTL as the preferred source

**What**: A task runs the feasibility check on this Windows machine before any code: (a) `IOCTL_STORAGE_QUERY_PROPERTY` with `StorageDeviceTemperatureProperty` and the NVMe health-log protocol query on a handle opened with access 0, as `disk.rs` opens volumes; (b) the WMI class `MSFT_StorageReliabilityCounter`. Rule: take (a) if it works without elevation, since it needs no COM start-up in a resident app; take (b) only if (a) fails and its cost is acceptable; if neither works, the row is not built. The result goes to `specs/archived/windows-popup-visual-parity/validation/disk-health-spike.md` (this machine only, Pass or Fail per disk; other machines and disk types are outside the spike) and ADR 0017 records the outcome in either case. If it passes: `DISK_HEALTH` and `DISK_TEMP` filled by a new `windows/disk_health.rs` only while the Disk panel is open, at most every ten minutes, and a "Health" row in `DiskPanelContent` with the macOS rules (ADR 0013). Note: only the health keeps the ten-minute cadence; the temperature is read on every sample while the Disk panel is open (see the Amendment of ADR 0017).

### Decision 17: Design package first, generated files untouched

**What**: Edit `design/vitalis-design-system/README.md` (lines 5, 23, 35, 88) first, then `components/HoverDetail`, `PopoverPanel`, `ModuleDetails` and `WindowsSettings` READMEs. Never `api/`, `tokens.*` or `bundle.js`. ADR 0016 records the panel scrolling; ADR 0017 the disk health spike outcome. `docs/user-guide.md`, `README.md`, `ARCHITECTURE.md:137`, `api.md` (lines 330, 374) and `CHANGELOG.md` (`## Unreleased`) follow.

## Architecture Overview

Before: the panel window is as tall as its content, the process list is four rows, the Disk card grows with the disks, and the CPU rings grow without a bound.

After: the content reports its natural height; the window caps it to the work area and, when it must, shows the native bar and a pure `ScrollState` offset. Content classes stay absolute-positioned and unaware of the screen, except the Disk card (its own `ScrollState`) and the process count they receive.

### Component Structure

**New Files/Modules:**
- `native/windows/Platform/ScrollModel.h/.cpp` - pure scroll arithmetic (Decision 2)
- `native/windows/Platform/SettingsActivation.h/.cpp` - activation order of the second start (Decision 14)
- `native/windows/Platform/DiskPreviewUsage.h/.cpp` - `DiskUsedPercentFor` (Decision 15)
- `native/windows/Tests/scroll_model_tests.cpp`, `settings_activation_tests.cpp`, `disk_preview_usage_tests.cpp`, `panel_scroll_tests.cpp` - native tests
- `crates/vitalis-sensors/src/windows/disk_health.rs` - only if the spike passes
- `adr/0016-panel-scrolling.md`, `adr/0017-windows-disk-health.md`
- `specs/archived/windows-popup-visual-parity/validation/` - spike and hands-on records

**Modified Files:**
- `crates/vitalis-core/src/settings.rs` - per-system `DEFAULT_PROCESS_ROWS`
- `crates/vitalis-core/src/panel.rs` - `process_list`, `largest_first`, CPU temperature row (Windows)
- `crates/vitalis-sensors/src/windows/{mod,processes,net_processes,thermal}.rs` - row count, zone names
- `native/windows/Vitalis/Panels/{PanelWindow,IPanelContent.h,PanelGeometry.h,PanelCommon,ModulePanelContent,CpuPanelContent,DiskPanelContent,NetworkPanelContent,GpuPanelContent,PanelAccessibility}` and `Host/App.cpp`, `Host/PanelSnapshot.cpp`
- `native/windows/Platform/{PanelSizing,DiskRowsLayout.h,CpuCoresLayout,PanelRules,PanelA11yModel,CoreJson,CoreBridge,GeneralPageModel,ProcessRows}`
- `native/windows/VitalisSettings/{main.cpp,GeneralPage.xaml.cpp,IndicatorsModel.*,IndicatorsPage.xaml.cpp}`
- `native/windows/Strings/{en-US,pt-BR}/{Settings.General,Panels}.resw`
- tests: `panel_details.rs`, `settings_migration.rs`, `core_tick.rs`, `ffi_contract.rs`, and the native tests listed in the plan
- docs and design files of Decision 17

### Component Relationships

`App` reads settings (`process_rows`) and passes it to the content before `Measure`. `PanelWindow` owns the window `ScrollState` and the optional inner bar; `IPanelContent` reports an inner region and takes an inner offset. `PanelA11yModel` translates and clips rectangles using both offsets. The core only supplies data; no scrolling or layout is in the core.

### Data Flow

- US-001: Settings NumberBox → `settings update {process_rows}` → core → engine `set_process_rows` → Windows sampler → `panel details` JSON (up to N rows) → `ModulePanelContent` reserved N rows.
- US-002/003: content Measure H → `PanelViewportHeight` → window height and bar → wheel, keys or bar → `ScrollState.offset` → D2D translate and clip → repaint.
- US-004/005: core JSON (`numbers.temperature`, `total`, ordered zones with `label`) → `CoreJson` → content rows and hero.

## Implementation Approach

### User Story Mapping

**US-001**: `settings.rs`, `panel.rs`, `windows/processes.rs`, `windows/net_processes.rs`, `windows/mod.rs`, `PanelGeometry.h`, `GeneralPageModel`, `GeneralPage.xaml.cpp`, strings. Tests: `settings_migration.rs`, `panel_details.rs`, `core_tick.rs`, sampler unit tests, `general_page_model_tests.cpp`, `panel_layout_tests.cpp`, `panel_rules_tests.cpp`, `process_rows_tests.cpp`, `strings_parity_tests.cpp`. Depends on none.
**US-002**: `ScrollModel`, `PanelSizing`, `PanelWindow`, `PanelA11yModel`, `PanelAccessibility`, `CpuCoresLayout`. Tests: `scroll_model_tests.cpp`, `panel_sizing_tests.cpp`, `panel_a11y_tests.cpp`, `cpu_cores_layout_tests.cpp`. Hands-on: wheel, keys, bar, activation.
**US-003**: `DiskRowsLayout.h`, `DiskPanelContent`, `IPanelContent`, `PanelWindow`. Tests: `disk_rows_layout_tests.cpp`, `panel_scroll_tests.cpp`. Depends on US-002.
**US-004**: `panel.rs`, `thermal.rs`, `CpuPanelContent`, `CoreJson`, `PanelRules`, `PanelCommon`, strings. Tests: `panel_details.rs`, `cpu_subtitle_tests.cpp`, `panel_rules_tests.cpp`, `core_json_panel_fields_tests.cpp`.
**US-005**: `PanelCommon::DrawHero`, `PanelRules`, `NetworkPanelContent`. Tests: `panel_rules_tests.cpp`, `panel_disk_network_tests.cpp`.
**US-006**: `SettingsActivation`, `main.cpp`. Test: `settings_activation_tests.cpp`.
**US-007**: `DiskPreviewUsage`, `IndicatorsModel`, `IndicatorsPage`. Test: `disk_preview_usage_tests.cpp`.
**US-008**: spike, then `disk_health.rs`, core wiring (`DISK_HEALTH`, `DISK_TEMP`, api.md `health` members already exist), `DiskPanelContent` Health row. Gate: spike Pass.

## Integration Points

The C ABI does not change. JSON changes: `numbers.temperature` on Windows CPU, `label` on Windows zones, `value: null` rows on Windows (all already allowed by `api.md`). Settings: `process_rows` already accepted. `include/vitalis_core.h` is untouched, so `header_contract` stays green.

## Technical Constraints

- Lightness first and disabled-means-free: no new timer, thread, request or source; more process rows cost sampling only while a process-listing panel is open; disk health only while the Disk panel is open.
- One thread per core handle; Settings reads volume usage on a worker only for the preview, once on page open.
- Strings in pt-BR and en-US, no emoji, no exclamation marks; comments in en-US; commit messages en-US.
- No measured value is written before a run; macOS items are not marked Pass from this machine.
- Generated files are not edited by hand (`Tokens.h`, `PixelMasterData.h`, `StringIds.h`, design `api/`).

## Risks & Mitigations

| Risk | Impact | Mitigation |
|---|---|---|
| A click on the non-client bar sends `WA_INACTIVE` and closes the panel | Scroll by mouse unusable | Hands-on check Pass (owner run); the fallback `WM_NCACTIVATE` or `WM_MOUSEACTIVATE` is not needed |
| `WS_VSCROLL` changes the client size and the D2D target | Blurry or cropped content | The window widens by the bar width; a sizing test; the target resizes to the client |
| Inner Disk scroll bar steals focus | Keyboard model breaks | `WS_TABSTOP` off; focus stays with the panel, row focus drives the offset |
| `IScrollProvider` on a hand-rolled provider | UIA crash or wrong tree | Add only on the root, unit-test the request path through `PanelA11yRequest` |
| Core default change breaks tests on a macOS runner | CI red | Tests set `process_rows` explicitly where the Os is fixed to Windows |
| PDH instance names empty or duplicated | Missing or odd secondary text | Empty name gives no `label`; duplicates are shown as they are |
| Storage health unavailable without elevation | Row not built | The spike decides; the outcome is recorded in ADR 0017 |
| Pixel and layout results cannot be verified without a screen | False Pass | Layout through pure tests; visual checks Pass (owner run) |

## Open Questions

None. The owner decided on 2026-12-08 to continue without further questions; the choices above are the design's.

## Next Steps

1. Review this architecture.
2. Run `/codeadvisor-dev:plan`.
