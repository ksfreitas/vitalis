# Feature Specification: Popup row history and the RowHoverGraph

**Feature Branch**: `popup-history-storage`
**Input**: Owner request of 2026-12-09, with an updated design package (`Vitalis.zip`, written in pt-BR) that adds the `RowHoverGraph` component. The request: bring the package into the repository in English, keep a history of every value row of the popups under the existing retention rule, collect nothing for process rows, move the CPU clock out of the CPU panel header into a stored row, and keep the CPU and disk cost as low as possible.

## Context and Understanding

Today each module panel (Processor, Memory, Disk, Network, Graphics, Temperature) has one history card. That card charts a few core series: `cpu.user`, `cpu.system`, `mem.used`, `mem.cached`, `disk.<id>.read|write`, `net.rx`, `net.tx`, `gpu.<n>.usage` and `tmp.max` (`crates/vitalis-core/src/catalog.rs:111-137`). The other numbers in a panel exist only while the panel is open, and nothing keeps them. Examples are power, per-zone temperatures, fans, the GPU clock and power, disk temperature, swap and latency. The core records a few more series that no shell charts: `mem.app`, `mem.compressed`, `mem.wired`, `mem.commit`, `net.latency`, `gpu.fps`, and GPU video memory and temperature.

The new design package adds `RowHoverGraph`. When the pointer rests on a value row of any panel, or the row gets keyboard focus, a small floating chart opens beside the panel with that row's history. Process rows are excluded. The chart has the same ranges as the panel (1 h, 6 h, 12 h, 24 h, 7 d) and shows the period peak, minimum and average. For this to work, every value row needs a stored history, including rows whose readings are taken today only while the panel is open.

The CPU clock is shown today as part of the CPU panel subtitle ("model · clock"). The core composes it from `frequency_mhz` (`crates/vitalis-core/src/panel.rs:320-329`), and it is read only while the CPU panel is open (`CPU_DETAIL`, `crates/vitalis-sensors/src/lib.rs:75`). The owner wants it out of the header, as a row of its own with stored history.

History storage already exists: `history.vtr`, a fixed-size round-robin file with three tiers (10 s × 360, 1 min × 1440, 10 min × 1008), seven days deep and flushed every 5 minutes (ADR 0005, `crates/vitalis-core/src/history/file.rs:25-28`). Old data is overwritten in place, so the file never grows past a fixed size per series. This is the "rotation" rule this spec reuses (Decision D2).

The repository copy of the design package (`design/vitalis-design-system/`) is in en-US and carries project decisions made after the package was first drawn: bit/s network rates (ADR 0015), the menu bar layer (ADR 0014), panel scrolling (ADR 0016), no state line in the panel header, battery removed (2026-12-06), en-US number formats. The new zip is in pt-BR and does not carry several of these decisions (Decision D1).

## Feature Description

The user rests the pointer on a number in a panel, for example the fan speed or the CPU power, and sees right away how it moved over the last hour, day or week. No window opens and nothing else has to be clicked. The data is there even when the panel was closed during that period, so the chart answers questions like "how hot did the disk get during last night's backup?". The cost has to stay small enough that the history goes unnoticed. Vitalis stays a lightweight monitor: background sampling stays cheap, disk writes stay batched, and the history file keeps a fixed size.

## Requirements *(mandatory)*

### Proposed solution

- **US-001**: As a user, I hover over or focus a value row in any module panel and a floating chart with that row's history opens beside the panel, so I can see the trend without leaving the panel.
- **US-002**: As a user, I change the range of the floating chart (1 h, 6 h, 12 h, 24 h, 7 d) without changing the panel's own range.
- **US-003**: As a user, I see the history of a row for periods when the panel was closed, as long as the module was being monitored.
- **US-004**: As a user, I read the CPU clock as a row of the Processor panel, with its own history, instead of in the panel header.
- **US-005**: As a user, I see process rows without any hover chart, and Vitalis keeps no history of processes.
- **US-006**: As a user, I do not notice any extra CPU, memory or disk activity from the new history.
- **US-007**: As a maintainer, I find the design package in the repository in English, with `RowHoverGraph` documented and the project's earlier decisions intact.

### Functional Requirements

Design package

- **FR-001**: The repository design package MUST gain `RowHoverGraph` (component README, preview and API page) and the related root README paragraph, translated to en-US. Its number and date formats MUST be en-US, as the rest of the package already is.
- **FR-002**: Every other content change in the zip MUST be carried over in en-US, except the ones that undo a project decision (Decision D1). These stay as the repository has them: bit/s network rates (ADR 0015), no battery indicator, the layer-drawn menu bar item (ADR 0014), panel scrolling and the three-volume disk list (ADR 0016), the state colour on the large panel value, opening the panel on click, the "listed processes" setting, the CPU temperature as a row rather than in the subtitle on Windows (Decision D7), zones ordered hottest first, and the menu bar chart width rule. Pure translation differences MUST NOT change the English text.
- **FR-002a**: The English package MUST show the CPU clock as a "Frequency" row of the Processor panel and not in the panel header (FR-030), even though the zip preview still shows "3,82 GHz · 79°" as the CPU subtitle. The owner's request wins over the preview.
- **FR-003**: No pt-BR file from the zip is copied in as it is. Generated code that comes from the package (`tools/gen-tokens`, `tools/gen-assets`) MUST be regenerated when tokens or assets change, and generated files are not edited by hand.

Floating row chart (RowHoverGraph)

- **FR-010**: Every row of the `numbers` lists, and every numeric card field, in the Processor, Memory, Disk, Network, Graphics and Temperature panels that shows a numeric value MUST open a floating chart on pointer enter or on keyboard focus, on Windows and on macOS. That includes the per-zone temperatures, every fan, every power reading, each disk's read, write, used space and temperature, each GPU's usage, video memory, temperature, clock, power and fan, frame rate, latency, Wi-Fi temperature, and the memory rows (app, cached, free, commit, swap, pressure), on the platforms that show them (Decision D4). The hero value of a card, such as CPU usage or memory in use, is excluded (Decision D8). Wi-Fi signal is not listed: no signal reading exists (Decision D9).
- **FR-010a**: These rows have no floating chart and no history: process rows, the per-core rings of the cores card, text rows (disk health, link name and speed, memory type), the up time and the network "Today" totals.
- **FR-011**: Process rows MUST NOT open the chart. They are not highlighted, show no chart icon and take no focus for it.
- **FR-012**: The chart MUST follow the package: row name and current value in the header; the five range buttons; a legend in the row's series colour (the panel colour when the row has none); bars; the "… ago / now" axis; the period peak in mono; minimum and average. Hovering a bar highlights the column and shows its time and value instead of the peak.
- **FR-013**: The chart MUST start on the range selected in the panel until the user picks a range in a floating chart. After a pick, every chart that opens starts on the range picked last, until the app restarts (Decision D10). Changing its range MUST NOT change the panel's range.
- **FR-014**: Only one chart is open at a time. It MUST stay open while the pointer is on the row or on the chart, and close 200 ms after the pointer leaves both. It MUST open on the left of the panel, centred on the row and kept on screen, and on the right when the left has no room.
- **FR-015**: The active row MUST be highlighted and show a small chart icon right of its value.
- **FR-016**: The chart window MUST be a system window that does not take focus from the panel: a borderless topmost window on Windows and a non-activating `NSPanel` on macOS.
- **FR-017**: Periods without data (pause, sleep, a module that was not monitored, a reading the platform does not provide) MUST show as gaps, never as zero.
- **FR-018**: All chart text MUST come from the shell string files, in pt-BR and en-US.

Storage

- **FR-020**: Every row of FR-010 MUST have a stored history series in the existing history store, with the same tiers, the same seven-day depth and the same fixed size per series (ADR 0005). No new file, no new retention rule, no growth beyond the fixed per-series size.
- **FR-021**: Process data MUST NOT be stored. Process lists stay panel-only, as today (`planner.rs:51-54`, `147-177`).
- **FR-022**: Readings that are panel-only today MUST be sampled for history while the panel is closed, only for modules that are monitored (indicator visible or `keep_history_hidden` on). A module that is neither visible nor kept MUST cause no sampling, no timer and no history write ("Disabled means free").
- **FR-022a**: While the panel is closed, those readings MUST be taken once per background history interval. While the panel is open they follow the normal tick, as today (Decision D3).
- **FR-022b**: The background history interval MUST be a user setting in Settings on both platforms, in whole seconds, defaulting to 10 s. Its range is set in `/codeadvisor-dev:design`. A slower interval MUST NOT draw gaps between samples taken on schedule; gaps stay reserved for FR-017.
- **FR-022c**: Readings that the tray or menu bar indicators already sample on every tick keep their current cadence. The background interval applies only to the readings that are panel-only today.
- **FR-023**: Disk writes MUST stay batched as today: completed buckets are written on the existing 5-minute flush, on pause and on exit. No per-tick disk write.
- **FR-024**: Readings that need elevated mode on Windows (power, fans and the PawnIO sensors of ADR 0018) MUST be stored only while that mode is active. Otherwise their rows show the unavailable state and their charts show gaps.
- **FR-025**: The chart MUST read its data through the core history query (`vt_history_query`). The shells keep no history of their own.
- **FR-026**: A history file written by the current version MUST open in the new version without losing the series it already holds. A file that cannot be read MUST be handled as today (moved aside as `.corrupt`, new file started).

CPU clock

- **FR-030**: The CPU clock MUST be removed from the Processor panel header on both platforms. The header keeps the processor model.
- **FR-031**: The CPU clock MUST appear as one row of the Processor panel numbers, labelled "Frequency" / "Frequência", formatted as today (`format.rs:224-238`), on both platforms (Decision D5).
- **FR-031a**: The history MUST keep one clock series per core class the platform reports (for example performance cores and efficiency cores on Apple Silicon or a hybrid Intel processor), or a single series when the platform reports one clock. The floating chart of the "Frequency" row MUST show every stored clock series, each with its own legend entry and series colour.
- **FR-032**: When the platform gives no clock reading, the row MUST show the unavailable state and its chart MUST show gaps.

## Success Criteria *(mandatory)*

### Measurable Outcomes

- **SC-001**: Every row of FR-010 opens its floating chart on hover and on keyboard focus on both platforms, and no process row does. Checked on each platform's hands-on checklist.
- **SC-002**: The floating chart shows its first data no later than 100 ms after the pointer rests on a row, on the reference machines of the validation records.
- **SC-003**: With every panel closed and the default indicators, the resident process's average CPU use over a 10-minute idle run rises by no more than 0.1 percentage point (Decision D6), compared with the same run on the current version, on the same machine.
- **SC-004**: With every panel closed, the number of disk writes to the history file per hour is unchanged from the current version (one batched flush every 5 minutes).
- **SC-005**: The history file grows by exactly the fixed per-series size (33,696 bytes) for each new series, never with time. Its total size on the reference machines is recorded in the validation record.
- **SC-006**: After the panel has been closed for an hour with the module monitored, the floating chart of a formerly panel-only row (for example the CPU clock or a fan) shows data for that hour.
- **SC-007**: No history series exists for process data, checked by a core test on the series keys.
- **SC-008**: The repository design package contains no pt-BR text outside the pt-BR string examples it documents on purpose, and the pt-BR/en-US strings parity test passes with the new chart strings.
- **SC-009**: With the background history interval at its default of 10 s and the panel closed, a panel-only reading is taken once every 10 s, checked by a core test with the fake sampler. Changing the setting changes that cadence without a restart.
- **SC-010**: On a machine with performance and efficiency cores, the "Frequency" row's floating chart shows one series per core class, and on a machine that reports one clock it shows one series.

## Decisions

Answered by the owner on 2026-12-09. Nothing is left open for `/codeadvisor-dev:design` at the requirement level.

- **D1. The zip versus project decisions.** Keep the project decisions and take only `RowHoverGraph` and the changes that do not conflict (FR-002). The zip undoes decisions the project already made and built, and those stay as the repository has them: bit/s network rates (ADR 0015); no battery indicator (removed by owner decision on 2026-12-06, `catalog.rs:450-457`); the layer-drawn menu bar item instead of a template image (ADR 0014); panel scrolling and the three-volume disk list (ADR 0016); the state colour on the large panel value instead of a status dot; opening the panel on click instead of on hover; the "listed processes" setting (`process_rows`); the CPU temperature as a row; zones ordered hottest first; the menu bar chart width rule. Tokens, assets and the `bundle.js` logic are unchanged in the zip; only their text is translated.
- **D2. The rotation rule.** The history store's own rule applies: a fixed size per series, the oldest data overwritten in place, seven days deep (ADR 0005). The 1 MiB rotation of the Windows text log does not apply.
- **D3. Background sampling.** Panel-only readings of monitored modules are taken once per background history interval while the panel is closed, and at the normal tick while it is open. The interval is a user setting, 10 s by default (FR-022a to FR-022c).
- **D4. Rows with history.** Every numeric row, with the exclusions of FR-010a. On macOS the temperature card can list dozens of zones, each a fixed series of 33,696 bytes; that cost is accepted.
- **D5. CPU clock.** One "Frequency" row in the panel on both platforms. The history keeps the clock of each core class the platform reports, and the row's floating chart shows all of them (FR-031, FR-031a).
- **D6. CPU budget.** With every panel closed, the idle CPU use rises by at most 0.1 percentage point over the current version on the same machine (SC-003).
- **D7. macOS CPU temperature (recorded 2026-12-09).** On macOS the CPU temperature stays in the Processor subtitle, as the design package shows it. The subtitle is not a row, so it has no floating chart (FR-010). The row rule of FR-002 and Decision D1 applies to Windows only.
- **D8. Hero values (recorded 2026-12-09).** FR-010 covers the `numbers` rows and the numeric card fields of each panel. The hero value of a card (CPU usage, memory in use and the like) carries no `history` member and has no floating chart.
- **D9. Wi-Fi signal (recorded 2026-12-09).** FR-010 does not list Wi-Fi signal, because no signal reading or series exists (`crates/vitalis-sensors/src/lib.rs:417-421`). Wi-Fi temperature stays listed. The RowHoverGraph preview no longer shows a Wi-Fi signal sample.

- **D10. Range of the floating chart (recorded 2026-12-10).** The floating charts share one in-memory "last picked range", not one per row. Until the user picks a range (buttons or Left and Right) in a floating chart, a new chart starts on the panel's range. After a pick, every chart that opens, on any row, starts on that range. It is kept until the app restarts and is never written to disk. It is separate from the panels' own memory: a pick in a floating chart never changes a panel's range or `PanelRangeMemory`. This refines FR-013, which asked only for the panel's range. macOS implements it with `RowGraphRangeMemory`; the Windows shell is intended to do the same when it is built.

## Notes

- The planner has no input for "panel closed but keep history". Background sampling of panel-only readings changes the sampling policy and needs an ADR (amendment of ADR 0005 or a new one), since a reading would then run outside the open panel. That belongs to `/codeadvisor-dev:design`.
- The history query takes at most 64 series per call, and each floating chart asks for one row. The query cadence of the panel card is every 10 s (`PanelModel.swift:31`, `ModulePanelContent.cpp:345-356`); the floating chart needs its first answer at once (SC-002).
- The `history.vtr` index grows with the number of series. Moving from about 20 to perhaps 100 series multiplies the file size accordingly (about 34 KB each), which is still a fixed size.
- No measured value is written here. CPU, memory and disk results go into the validation records after a run.
- The `RowHoverGraph` API page in the zip is an auto-generated stub that points to the README. The preview shows 48 bars per window with synthetic data, and the README gives no bar count; the panel charts use 60 bars today.
- The Windows text log, `vitalis.log`, is outside this feature.
- The zip leaves "Download" and "Upload" in English inside pt-BR previews; the English package is not affected.
- The `RowHoverGraph` preview shows a "Frequency" row on the Sensors side (0.47 GHz) and per-core-class clock rows on the CPU side; these are sample values, not readings.
- The sensors report one clock today (`CpuReading.frequency_mhz`, `crates/vitalis-sensors/src/lib.rs:198-201`). Clocks per core class (D5) need a sensor change on both platforms. The Windows clock comes from the PDH "% Processor Performance" counter (`windows/cpu.rs:283-322`), which is open only while the panel is; the macOS clock comes from IOReport (`ioreport.rs:1061`). How each platform splits it by core class is a design question.
- Background sampling keeps readings alive while the panel is closed (D3). On Windows that holds the PDH clock query open; in elevated mode the power and fan readings keep running too. Today these are released as soon as the panel closes (`windows/mod.rs:470-486`, `macos/mod.rs:349-361`).
- The history tiers have 10 s as their finest bucket. A background interval above 10 s leaves 10 s buckets empty, so FR-022b asks design to keep those from showing as gaps.
- The background interval is a new settings field. It needs a settings migration with the 10 s default, the strings in pt-BR and en-US, and a control in the Settings app of each platform.
