# Feature Specification: Taskbar widget

**Feature Branch**: `taskbar-widget`
**Input**: Owner request in this session (2026-12-10), plus a feasibility study done the same day by read-only agents. The study is a set of reports, not verified on hardware. The request is an experimental display mode that draws the indicators on the Windows 11 taskbar instead of in the notification area.

## Context and Understanding

Today the Windows shell shows each indicator as one tray icon created with `Shell_NotifyIcon`. Each icon is a small image drawn at run time. The tray supports three styles per indicator: number, bar and five columns. It has no line, area or ring style, and it does not read the history. The macOS menu bar shows richer items: stacked text, glyph with value, a ring, an area chart of the last 30 samples and a mirrored two-series chart. The macOS shell owns that drawing; the core only gives a level from 0 to 1 and five normalized columns per reading.

The owner wants an optional, experimental mode for Windows 11 in which Vitalis draws its indicators directly on the taskbar, with the same chart variety as macOS. The notification area stays the default. Reasons seen in the request: the tray is crowded and often collapsed into the overflow flyout, and its icons are only 16 px at 100% scale, which limits what a chart can show.

Nothing like this exists in the repository: no taskbar mode, no setting, no ADR, no design component. The design package says Vitalis draws two things only, the tray and menu bar icons and the content of the panels, so a taskbar widget is a third surface and needs a design package amendment. The archived spec `windows-popup-visual-parity` left tray and taskbar items out of its own scope; it did not forbid them.

Claim status: everything below about how Windows 11 behaves is intended or reported by community sources. None of it is implemented or verified on hardware. See the Notes section.

## Feature Description

An optional display mode, chosen in Settings, with two values: tray icon (default) and taskbar (experimental).

In taskbar mode a small borderless window is placed on the taskbar, next to the notification area, and shows the user's enabled indicators using the same drawing vocabulary as macOS. The widget follows the taskbar wherever it is: bottom, top, left or right (the movable taskbar of Windows 11 26H2), with auto-hide on or off, on the monitor of the primary taskbar. It adapts its colors to the taskbar: light or dark theme, accent color and transparency. When something sits where it is drawn (app icons, tray icons, clock), it repositions, then drops indicators from the right end, and when nothing fits it disappears and a single Vitalis icon returns to the notification area. It slides and fades together with the taskbar when the taskbar hides or shows. It never covers a full-screen game, a video or a borderless full-screen window.

In tray mode nothing of this runs: no window, no thread, no timer and no listener of the taskbar (disabled means free).

## Requirements *(mandatory)*

### Proposed solution

- **US-001**: As a user, I choose in Settings whether Vitalis shows its indicators as tray icons (default) or on the taskbar (experimental), and I can go back at any time without losing my other settings.
- **US-002**: As a user with the taskbar on the bottom, top, left or right, I see the widget next to the notification area, laid out horizontally on the bottom and top and vertically on the sides.
- **US-003**: As a user with the taskbar set to auto-hide, I see the widget appear and disappear together with the taskbar, moving with it.
- **US-004**: As a user, I see the same chart styles as on the macOS menu bar (text, glyph with value, ring, area chart, mirrored chart) and I pick the style per indicator.
- **US-005**: As a user of dark or light mode, with any accent color and with transparency effects on or off, I read the widget clearly against the taskbar.
- **US-006**: As a user, when an app icon, a tray icon or the clock would be under the widget, the widget repositions, then drops indicators from the right end, and when nothing fits it disappears and leaves a single Vitalis icon in the notification area, so that I never lose access to them or to Vitalis.
- **US-007**: As a gamer or a video viewer, I do not see the widget over a full-screen app, a borderless full-screen window or a presentation, and it never takes focus or input from them.
- **US-008**: As a user, I click the widget to open the same panel that a tray icon opens, and I right-click it for the same menu.
- **US-009**: As an owner, I can turn the mode off, or Windows can lack the needed support, and Vitalis falls back to tray icons with no data loss.

### Functional Requirements

- **FR-001**: System MUST offer a setting with the values tray (default) and taskbar, shown in Settings with the label "experimental" for taskbar, with strings in pt-BR and en-US.
- **FR-002**: System MUST keep tray mode behavior unchanged and MUST NOT create the widget window, any extra thread, any timer or any listener of the taskbar while tray mode is active.
- **FR-003**: System MUST, in taskbar mode, remove the tray icons of the indicators it shows on the taskbar, and MUST show a single Vitalis application icon in the notification area whenever the widget is completely hidden because nothing fits (FR-010) or because taskbar mode is unavailable, so that the user can still close Vitalis or open Settings. When the user returns to tray mode, the per-indicator tray icons return.
- **FR-004**: System MUST place the widget on the taskbar edge in use (bottom, top, left or right), laid out horizontally or vertically, on the monitor of the primary taskbar. Taskbars of other monitors are out of scope in version 1.
- **FR-005**: System MUST follow a change of taskbar edge, size, alignment, auto-hide state, monitor layout, DPI and Explorer restart without a restart of Vitalis.
- **FR-006**: System MUST, with auto-hide on, move the widget together with the taskbar during its hide and show animation, or, when that cannot be done at low cost, fade it in step with the taskbar while moving it toward the taskbar edge (slide plus fade). How the taskbar moves during its animation is not known and must be measured on hardware first.
- **FR-007**: System MUST support the chart vocabulary of the macOS menu bar: text stack, glyph with value, ring, area chart and mirrored chart, with the same data per indicator as macOS.
- **FR-008**: System MUST let the user choose the style per indicator for the taskbar mode, restricted to the styles allowed for each indicator, and MUST persist the choice with the other settings. Taskbar mode reuses the per-indicator macOS style field of the core (`style_macos`) and its allowed list per indicator; the Windows tray keeps its own `style_windows`.
- **FR-009**: System MUST draw the widget in light and dark themes and adapt to the accent color and the transparency setting of the taskbar, with enough contrast for the text and the charts to stay readable. The colors come from the system theme, accent color and transparency settings, never from sampling the pixels under the widget.
- **FR-010**: System MUST detect what occupies the area where the widget is drawn (the tray icons, the clock and, when feasible, the app icons) quickly and cheaply, and MUST react in this order: reposition the widget next to the notification area; if it does not fit, hide the indicators from the right end, keeping the leftmost indicators (the first in the user's layout order) as the last to go; if not even one fits, hide the widget completely and show the application icon (FR-003).
- **FR-011**: System MUST NOT poll the taskbar on a fixed short timer; changes are learned from events, and any reading is rate limited and stops while the widget is hidden.
- **FR-012**: System MUST hide the widget over full-screen exclusive apps, borderless windows that cover a whole monitor, and presentation mode, and MUST show it again when they end. While hidden for that reason it MUST do no drawing. It hides only on the monitor that holds the full-screen app; version 1 has no exception list.
- **FR-013**: System MUST NOT take focus, steal input, install global input hooks or appear in Alt+Tab or in the taskbar buttons.
- **FR-014**: System MUST keep the widget above the taskbar after the taskbar takes focus, by re-applying its position on the relevant system events and not on a fast timer.
- **FR-015**: System MUST open the panel of the clicked indicator, anchored to the widget, and MUST open the same context menu as the tray icons on right click. Keyboard and screen reader access MUST be as complete as for the tray icons.
- **FR-016**: System MUST offer the mode only on Windows versions that have the needed taskbar behavior and MUST show it disabled, with a reason, otherwise. Version 1 supports Windows 11 only.
- **FR-017**: System MUST NOT require administrator rights, a driver, a service, a hook in `explorer.exe` or code signing for taskbar mode. The taskbar may cover the widget for an instant after it takes focus; the widget re-applies its position on system events.
- **FR-018**: System MUST record the decisions that change the resident process rules (a resident window, any extra thread for the taskbar reading, COM use) in ADRs before the code that needs them.
- **FR-019**: System MUST add the design of the widget (sizes, spacing, per-edge layouts, colors by theme and by taskbar appearance, hide behavior) to the design package, and generated tokens MUST come from it.
- **FR-020**: System MUST keep the CPU, memory and wakeup cost of taskbar mode at or below that of tray mode with the same indicators, and MUST record the measured values in a validation record only after a run on hardware.

## Success Criteria *(mandatory)*

### Measurable Outcomes

- **SC-001**: A user can switch between tray and taskbar modes in Settings and see the change within one tick, with no restart.
- **SC-002**: On a machine with Windows 11 26H2, the widget is correctly placed and readable with the taskbar on each of the four edges, with auto-hide on and off. Each of the 8 combinations is recorded as Pass or Fail in a validation record.
- **SC-003**: With auto-hide on, no frame shows the widget detached from the taskbar during the hide and show animation. If the taskbar cannot be followed frame by frame, the slide plus fade of FR-006 must still end with the widget attached to the taskbar.
- **SC-004**: In dark and light themes, with at least three accent colors and with transparency on and off, the text and the charts stay readable. A contrast target is set in design.
- **SC-005**: The widget never appears over a full-screen exclusive game, a borderless full-screen window or a full-screen video in the cases listed in the validation record, and it never takes keyboard focus.
- **SC-006**: When the taskbar content changes (apps opened or closed, tray icons added, clock format changed), the widget adapts within a delay the user does not perceive as lag; the proposed target is 250 ms, to be confirmed on hardware.
- **SC-007**: The five chart styles of macOS are available in taskbar mode, and for the same inputs a reviewer sees the same chart as on the macOS menu bar, apart from platform fonts and the taskbar colors.
- **SC-008**: In tray mode, with the feature present, the process shows no additional thread, timer or window compared with the current release.
- **SC-009**: Taskbar mode costs no more CPU, memory and wakeups than tray mode with the same indicators, measured on a named machine.

## Decisions

Decided by the owner on 2026-12-10, answering the clarification questions of the first pass.

- **D-001**: The display mode (tray or taskbar) is a new field in the core settings, like `crisp_icon`, with strings in pt-BR and en-US.
- **D-002**: Taskbar mode reuses the existing per-indicator macOS style field (`style_macos`) and its allowed list per module. The Windows tray keeps `style_windows`.
- **D-003**: The area and mirrored charts draw from a buffer of recent samples kept in the shell, as the macOS shell does. They do not query the core history.
- **D-004**: Colors come from the system theme, accent color and transparency settings. The widget never samples the pixels under it.
- **D-005**: When something is under the widget, it first repositions next to the notification area. If it still does not fit, it hides the indicators from the right end, and the leftmost indicators are the last to go. If not even one fits, it disappears completely and the Vitalis application icon appears in the notification area so the user can close Vitalis or open Settings. Target reaction time: 250 ms.
- **D-006**: Taskbar mode removes the per-indicator tray icons, and a single application icon takes over whenever the widget is completely hidden because nothing fits or taskbar mode is unavailable.
- **D-007**: Full-screen apps, borderless full-screen windows and presentations hide the widget on the monitor that holds them only. No exception list in version 1.
- **D-008**: If the taskbar animation cannot be followed frame by frame at low cost, the widget fades while moving in the direction of the taskbar edge (slide plus fade).
- **D-009**: Only the taskbar of the primary monitor gets a widget in version 1.
- **D-010**: No signing, shell band or hook in `explorer.exe`. The taskbar may cover the widget for an instant after it takes focus, and the widget re-applies its position on system events.
- **D-011**: Windows 11 only. On older versions the option is visible but disabled, with the reason.
- **D-012**: The owner's own PC is the machine for the hardware checks, which come first in the plan, before any UI. Whether that PC has the movable taskbar of 26H2 is to be confirmed at the start of those checks. If a taskbar edge cannot be tested on it, that edge stays recorded as not verified.

## Clarification Needed

Remaining points, to settle in `/codeadvisor-dev:design`:

1. What the application icon looks like and does when the widget is completely hidden: recommended default is one static Vitalis icon that opens the same context menu as the tray icons.
2. How to avoid flicker when the space under the widget changes often: recommended default is a hysteresis (hide fast, show again only after the space has been free for a short time).
3. How the Windows Settings page presents the macOS style names (text, glyph, ring, area, mirrored) and which indicators allow which, given that the list comes from the core catalog.
4. Whether the shell buffer of samples (D-003) is shared with the macOS code in a common definition or reimplemented for Windows.

## Notes

- **Study status.** The study is based on read-only agent reports, not verified on hardware. Documented by Microsoft: the topmost and no-activate window styles, `ABM_GETTASKBARPOS`, `ABN_POSCHANGED`, UI Automation threading and event rules. Reported by communities and not confirmed: the z-order bands of the taskbar, the UI Automation names of the tray and the clock (they change by build), the behavior in 24H2, 25H2 and 26H2, the movable taskbar of 26H2, the auto-hide animation.
- **Cheapest detection found.** The taskbar rectangle, edge and auto-hide state come from a single shell call plus events. The tray and clock rectangle come from UI Automation of one element, in a dedicated MTA thread, with cached requests and events and a short timeout. App buttons are never enumerated. UI Automation can block up to several seconds when the shell is hung, so it must never run on the UI thread. No measured cost exists. A conservative fixed margin with no UI Automation is a possible fallback and should be tested.
- **Out unless the owner decides.** The shell band (`SetWindowBand`), hooks in `explorer.exe`, `uiAccess` with a signed binary, and `SetParent` into the taskbar window. The last one follows the taskbar for free but depends on an undocumented tree and dies with an Explorer restart.
- **Project rules touched.** `AGENTS.md`: lightness first, disabled means free, core returns codes (the widget shows no text from the core), strings in both languages, one thread per core handle, ADR for each decision, ABI changes with the header and the contract test. The ADRs set no numeric limit on threads or windows, but ADR 0001 says the panel window exists only while the panel is open, ADR 0008 says no window, timer or drawing object exists between two openings of the tray menu, and ADR 0011 allows extra threads only for optional readings while enabled. A resident widget window and a UI Automation thread therefore need ADRs or amendments. The resident process already starts MTA on the UI thread in `CoreBridge.cpp`, which contradicts the premise of ADR 0017 and ADR 0001 that it loads no COM; this should be recorded.
- **macOS chart facts.** The styles are drawn in `MenuBarRendererDrawing.swift`: stacked text, glyph with value, a 16 pt ring, a 32x16 pt area chart and a mirrored chart, at 18 pt height with 30 samples. `bars`, `columns` and `read_write` are aliases of the chart style, even though the design README mentions columns and bars for macOS. The allowed styles per module are in `catalog.rs`, and the shell repeats the list in `SettingsCatalog.swift`. The drawing taxonomy and the 30-sample buffer exist only in the shell, so Windows needs its own implementation of them or a shared definition. The disk uses the core history query every 2 s; the network uses a shell buffer with a common scale.
- **Windows facts.** The tray draws number, bar and five columns from the frame level and columns, with no history. Only the panels use the history query; `vt_history_query` is the only history function of the ABI. Settings has one style per indicator for Windows (`style_windows`) and no display mode setting. Settings persist as `settings.json` in `%LOCALAPPDATA%\Vitalis` through merge patches sent to the core; the resident reloads on the `Vitalis.SettingsChanged` message.
- **Elevated mode.** Messages such as `TaskbarCreated` may not reach an elevated resident process because of UIPI, and the existing filter is in `App.cpp`. How taskbar mode behaves in elevated mode must be tested.
- **Fonts and tone.** No font files are shipped. Strings follow the design tone: direct, short nouns, no emoji.
- **Out of scope.** Moving the taskbar for the user, changing taskbar settings, showing the widget on a taskbar of another user session, and any network use.
