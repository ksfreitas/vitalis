# ADR-0021: Show the indicators on the Windows 11 taskbar in one layered window, as an experimental mode

**Status:** Proposed
**Date:** 2026-12-10
**Feature:** taskbar-widget
**Spec:** [Feature spec](../specs/archived/taskbar-widget/spec.md) · [Architecture](../specs/archived/taskbar-widget/architecture.md) · [Contracts](../specs/archived/taskbar-widget/contracts.md) · [Spike record](../specs/archived/taskbar-widget/validation/spike-record.md)
**Related:**
- [ADR 0022](0022-taskbar-probe-thread.md): the UI Automation probe thread that reports the space of the tray, the clock and the app buttons in this mode.
- [ADR 0001](0001-two-process-windows-shell.md): the two-process shell, amended for the widget window and the probe thread.
- [ADR 0011](0011-vitalis-system-monitor.md): lightness first and the thread rule, amended for the probe thread.
- [ADR 0010](0010-optional-elevated-mode.md): the elevated mode. Taskbar mode is still to be tested in it.

## Context

The Windows shell shows each indicator as one tray icon created with `Shell_NotifyIcon`. The icons are 16 px at 100% scale. The tray offers three styles per indicator (number, bar and five columns), with no line, area or ring style, and it does not read the history. The tray is also often collapsed into the overflow flyout (spec, Context and Understanding).

The owner asked for an optional, experimental display mode for Windows 11. In that mode Vitalis draws its indicators on the taskbar, next to the notification area, with the chart styles of the macOS menu bar (spec, Feature Description; FR-007). The tray stays the default (FR-001).

Nothing like this exists in the repository. The mode adds a resident window, a thread and COM use to the resident process. ADR 0008 says no window, timer or drawing object exists between two openings of the tray menu, and ADR 0011 allows extra threads only for optional readings while they are enabled. The widget window and the probe thread therefore need this ADR and the amendments of ADR 0001 and ADR 0011 (spec, Notes; FR-018).

Claim status: everything below about how Windows 11 behaves is intended or reported by community sources. The spike of 2026-12-10 verified only the rows marked Pass under [Spike results](#spike-results). Everything else is Not verified.

## Decision

1. **Display mode.** `display_mode` is a core setting with the values `tray` (default) and `taskbar`, a snake_case enum next to `crisp_icon` (contracts.md; D-001). Taskbar mode is offered on Windows 11 (build 22000 or later) only. Elsewhere the option is shown disabled, with the reason (FR-016, D-011). In taskbar mode the core selects the macOS style of each slot for the Windows shell (`style_macos`, architecture Decision 3). The layout stays JSON, and the binary ABI does not change.

2. **One layered window.** `TaskbarWidgetWindow` is one `WS_POPUP` window with `WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE`. It is created topmost, with no owner. It draws into a 32-bit premultiplied DIB section through a software `ID2D1DCRenderTarget` and presents with `UpdateLayeredWindow`. The fade uses the constant alpha of that call, and the slide moves the window in the same call, so an animation never redraws the content. The background is filled with alpha 1/255, so the whole rectangle takes the mouse and the taskbar shows through (architecture Decision 4). The surface is estimated at about 400 by 48 pixels.

   The styles are chosen for FR-013, which forbids taking focus or input, and appearing in Alt+Tab or in the taskbar buttons.

3. **Geometry from the appbar API and WinEvent hooks.** `TaskbarWatcher` runs on the UI thread, and only in taskbar mode (architecture Decision 5):
   - It registers a callback-only appbar with `ABM_NEW`. It never sends `ABM_SETPOS`, so no space is reserved. It sends `ABM_REMOVE` on exit. The appbar receives `ABN_POSCHANGED`, `ABN_STATECHANGE` and `ABN_FULLSCREENAPP`. It reads `ABM_GETTASKBARPOS` (rectangle and edge) and `ABM_GETSTATE` (auto-hide).
   - An out-of-context `SetWinEventHook` for `EVENT_OBJECT_LOCATIONCHANGE` and `EVENT_OBJECT_REORDER`, scoped to the Explorer process and filtered to `Shell_TrayWnd`.
   - A second hook for `EVENT_SYSTEM_FOREGROUND`, and a third for the location of the foreground window, which the fullscreen rule of item 7 uses.

   The hooks listen to window events only. They are not input hooks, which FR-013 forbids. The watcher runs again on `TaskbarCreated`, `WM_DISPLAYCHANGE`, `WM_DPICHANGED` and `WM_SETTINGCHANGE`. Nothing polls the taskbar (FR-011). The location hook of `Shell_TrayWnd` reacts only when the rectangle differs from the last one (architecture, Spike results).

   Trade-off: if the callback-only appbar has a side effect (space reserved, flicker), the watcher drops it and relies on the hooks and on `WM_SETTINGCHANGE` with `SPI_SETWORKAREA` (architecture Decision 5). The spike saw no side effect on the bottom edge.

4. **Auto-hide: slide and fade by default.** Path B is the default. When the taskbar hides or shows, the widget runs a 167 ms ease-out slide of its own thickness toward the taskbar edge, with a fade from 255 to 0 alpha, and the reverse on show. The animation timer exists only during the animation (architecture Decision 6; D-008, FR-006). The hide is detected from the taskbar frame location in the probe snapshot, or from the location hook of the taskbar's child bridge window. The spike did not confirm the second route.

   Path A, which follows the taskbar's own movement, is taken only if a later record shows that `Shell_TrayWnd` moves during its animation. Path A is a change only in `TaskbarHost` (architecture Decision 6). Path B can lag the taskbar by one event. It ends with the widget attached whether or not the taskbar moves, and SC-003 accepts the lag if the widget ends attached.

5. **Placement and drop order.** `WidgetLayout` (pure) places the widget next to the notification area. On a horizontal taskbar, items run left to right, right-aligned to the tray side, 14 DIP apart, centered on the taskbar thickness. On a vertical taskbar, they stack top to bottom, bottom-aligned to the tray side. An item wider than the thickness minus 2 x 4 DIP is drawn in its compact form, and if it is still too wide, it does not fit. The free span runs from the end of the app area plus 8 DIP to the tray start minus 8 DIP. When the span is short, items drop from the end of the user's layout order (the right end on a horizontal taskbar, the bottom end on a vertical one). The first items are the last to go (D-005, FR-010). Dropping happens at once. Restoring an item waits until the span has had room for it for 1 s (architecture Decision 8).

6. **Fallback and the single application icon.** The widget is unavailable when the OS build is below 22000, when the probe reports a status other than `ok` for 3 s, or when the taskbar rectangle cannot be read (architecture Decision 9). While it is unavailable, or while zero items fit, `TrayHost` shows one static application icon: `IDI_APP`, with a new fixed GUID and the tooltip "Vitalis". Its left and right clicks open the existing tray context menu. Per-indicator tray icons never show in taskbar mode (D-006). The icon does not show while the widget is hidden for fullscreen (contracts.md). When the user returns to tray mode, the per-indicator icons come back (FR-003).

7. **Fullscreen rule (default, not verified).** `FullscreenRule` (pure) hides the widget only on the monitor that holds the full-screen app (D-007, FR-012). It hides the widget when any of these holds:
   - the foreground window is on the widget's monitor, covers the whole monitor rectangle, and is not the desktop or the shell (`Progman`, `WorkerW`, `Shell_TrayWnd`, `Shell_SecondaryTrayWnd`);
   - `ABN_FULLSCREENAPP` reports a full-screen app on that monitor;
   - `SHQueryUserNotificationState` returns `QUNS_RUNNING_D3D_FULL_SCREEN`, `QUNS_BUSY` or `QUNS_PRESENTATION_MODE` while the foreground window is on that monitor.

   The inputs refresh on `EVENT_SYSTEM_FOREGROUND`, on `ABN_FULLSCREENAPP`, and on location changes of the foreground window (item 3). While hidden, nothing is drawn. The tick keeps the sample buffers current, so the charts are right when the widget returns (architecture Decision 10). A borderless window that leaves a 1 px gap is not treated as full-screen. Version 1 has no exception list (D-007).

   **Not verified.** This is the default design. The spike ran no fullscreen case, so none of the three sources is confirmed. Task T077 confirms them.

8. **Colors from the system settings.** `TaskbarPalette` (pure) takes `SystemUsesLightTheme`, `ColorPrevalence`, the accent color (`AccentColorMenu` under the `Explorer\Accent` key of `HKCU`) and `EnableTransparency`. The base is the accent color when `ColorPrevalence` is 1, and the `taskbar` token of the theme otherwise. The ink is the light or the dark `tray-ink` token, whichever has the higher WCAG contrast against the base. Track, label, dim and status colors come from the same token set, with the macOS alpha rules: label 0.65, dim 0.5 and label dim 0.35. The palette is read again on `WM_SETTINGCHANGE` (`ImmersiveColorSet`) and on `WM_DWMCOLORIZATIONCOLORCHANGED`. The widget never samples the pixels under it (D-004, FR-009).

   SC-004 asks for a contrast target, which the design package sets. This ADR sets no number. With transparency on, a bright wallpaper can lower the contrast, and the validation record checks it (architecture Decision 11).

9. **Drawing and series.** `WidgetRenderer` (in `Platform`, with no Win32 window code) draws the five macOS styles (text stack, glyph with value, ring, area chart and mirrored chart) and the fused network item. Sizes are DIPs equal to the macOS points: item height 18, chart 32 by 16, ring 16, 5 inside an item and 14 between items. Text uses Segoe UI Variable with tabular digits. No font file is shipped (spec, Notes). Golden PNGs lock the output (architecture Decision 12).

   `WidgetSeries` keeps, in the shell, a ring of 30 samples per drawn item (architecture Decision 13). The disk mirrored chart reads the core history (`disk.<vol>.read` and `disk.<vol>.write`, 60 s, 30 bars) once per 2 s, only while a disk item in that style is shown. This departs from D-003, which says the charts do not query the history. Owner confirmation is open (see Consequences).

10. **Input and accessibility.** A left click on an item opens that indicator's panel through `App::OpenPanel(module, itemRect)`. A right click opens the existing tray context menu at the cursor. The window exposes a UI Automation fragment root with one list item per indicator, and `Invoke` opens the panel. Events are raised only while UI Automation clients listen (architecture Decision 14). The widget never takes keyboard focus, so keyboard-only navigation is not offered in this mode. Keyboard-only users reach the readings through a screen reader or through tray mode. This departs from the letter of FR-015 and is open for the owner.

11. **Settings.** The General page gets a "Display" card with a ComboBox: "Tray icons" and "Taskbar (experimental)". The option is disabled, with a reason, below build 22000. The Indicators page lists, in taskbar mode, the macOS styles allowed for each indicator and writes `style_macos` (architecture Decision 15).

12. **Accepted z-order limit.** The taskbar may cover the widget for an instant after it takes focus. The owner accepts this (D-010). The widget re-applies topmost on `EVENT_SYSTEM_FOREGROUND` and on any `EVENT_OBJECT_REORDER` or location change of `Shell_TrayWnd`, never on a timer (FR-014, architecture Decision 4). Whether the widget stays above the taskbar after clicks on Start, the taskbar and the clock is Not verified.

## Exclusions

These four techniques are out. Each row gives the reason.

- **`SetWindowBand` (a shell band).** D-010 rules out a shell band. The spec lists it as out unless the owner decides (spec, Notes), and the architecture lists it as a constraint (FR-017, D-010).
- **Hooks injected in `explorer.exe`.** FR-017 and D-010 rule them out. The design uses out-of-context hooks only (item 3), so no hook is injected into Explorer.
- **`uiAccess`.** It needs a signed binary (spec, Notes). D-010 rules out signing, and FR-017 says taskbar mode needs no code signing.
- **`SetParent` into the taskbar window.** It would follow the taskbar for free, but it depends on an undocumented tree and dies with an Explorer restart (spec, Notes). It also brings cross-process input queues (architecture Decision 4).

## Alternatives Considered

- **A window owned by `Shell_TrayWnd`**, to stay above the taskbar. The cross-process owner attaches the input queues, and a hung Explorer would hang Vitalis (architecture Decision 4).
- **DirectComposition with a premultiplied swap chain.** It needs Direct3D and costs more when idle (architecture Decision 4).
- **Polling the taskbar during auto-hide.** FR-011 forbids a fixed short timer (architecture Decision 6).
- **A global location hook on all processes.** Too noisy (architecture Decision 5).
- **Hiding the widget on every monitor.** D-007 rejects it. Only the primary taskbar gets a widget (D-009).
- **Sampling the pixels under the widget.** D-004 rejects it.
- **Falling back to the per-indicator tray icons.** D-006 rejects it.
- **Reusing the tray renderer.** It has no ring, area or mirrored style (architecture Decision 12).
- **A global hotkey for keyboard access.** The spec does not ask for it, and it adds an input surface (architecture Decision 14).

## Lightness

- **Disabled means free.** In tray mode there is no widget window, no hook, no appbar registration, no probe thread and no animation timer (FR-002, SC-008).
- **Drawing.** The widget draws with software Direct2D on a small DIB, so no Direct3D device or swap chain is needed (architecture Decision 4). It redraws at most once per tick, and only the items that changed (architecture Decision 4).
- **Timers and polling.** The widget adds no polling timer. Its animation timer exists only during an auto-hide animation (architecture Decision 6). The taskbar is followed by events, not by polling (FR-011).
- **Trade-offs that remain.** One probe thread and COM while the mode is on (ADR 0022). A disk history query every 2 s while a disk item in that style is shown (item 9).
- **Not measured.** The CPU, memory and wakeup cost of the mode is not measured yet (FR-020, SC-009).

## Consequences

- In taskbar mode the resident process gains one layered window, three WinEvent hooks, one appbar registration and one probe thread with COM (ADR 0022). In tray mode it gains none of them (FR-002, SC-008).
- Two decisions depart from the spec and wait for the owner (architecture, Open Questions): the disk mirrored chart reads the core history every 2 s (against D-003), and keyboard-only navigation is not offered (against the letter of FR-015).
- Elevated mode: the appbar callback message must be added to the UIPI allow list in `App.cpp`. The architecture states that hooks and UI Automation from an elevated process to Explorer are allowed by the UIPI design, because higher reads lower. That is checked on hardware later and is Not verified (architecture, Integration Points; spec, Notes).
- The cost of taskbar mode is not measured. FR-020 and SC-009 require a measured run on a named machine before any value is written (spec, Notes).
- The Not verified rows stay open for T007 and T008 (spike record). The fullscreen rule stays open for T077.

## Non-Obvious Constraints

- **Intended:** the decisions above.
- **Implemented:** none at the date of this ADR. The spec says none of this is implemented or verified on hardware (spec, Context).
- **Verified:** only the Pass rows under Spike results, on one machine (KSDESK, build 10.0.26300, bottom edge). The widget's behavior on hardware is not verified.

## Spike results

**Date**: 2026-12-10, on KSDESK, build 10.0.26300, bottom edge, dark theme, with the session locked. Record: [validation/spike-record.md](../specs/archived/taskbar-widget/validation/spike-record.md). Only the rows the record marks Pass are quoted here.

Pass:

- **Method.** Four JSON runs with script version 2026-12-10.3, process DPI aware.
- **Basics, auto-hide on.** `ABM_GETTASKBARPOS` reports the bottom edge with the rectangle 0,2100,3840,2160 (60 px) at DPI 120 on a 3840x2160 screen. `ABM_GETSTATE` reports auto-hide on.
- **Callback-only appbar, bottom edge.** The appbar registers. During a programmatic auto-hide toggle, `ABN_POSCHANGED` arrived 9 times, with no `ABN_STATECHANGE` and no callback errors. `workAreaChanged` is false: the work area was 0,0,3840,2160 before registration, after `ABM_REMOVE` and at the end. Item 3 holds for the bottom edge.

Not verified. These items stay open for T007 and T008. The record's values for them are not used here.

- Taskbar at the top, left and right edges. Not run.
- Left and center alignment. Only center was read, and the alignment was not changed.
- Light theme, other accent colors, and transparency off. Only the dark theme and transparency on were run.
- `Shell_TrayWnd` movement during the auto-hide animation. A real hide animation was not exercised.
- Z-order of the topmost layered window after clicks on Start, the taskbar and the clock.
- Fullscreen sources (exclusive game, borderless game, F11 browser, video player, PowerPoint). Not run (T077).
- Visual capture of the taskbar.

Defaults that the record does not settle:

- Path B (item 4): the default. The record does not settle the path.
- The fullscreen rule (item 7): the default, not verified.

## Amendment

Dated 2026-12-11. This amends items 3, 4, 6, 7, 8 and 9, the Lightness section and the Consequences. The original text stays as written.

- **Four WinEvent hooks (item 3, Consequences).** The watcher installs four WinEvent hooks, not three: `EVENT_OBJECT_LOCATIONCHANGE` and `EVENT_OBJECT_REORDER` on `Shell_TrayWnd`, `EVENT_SYSTEM_FOREGROUND`, and the location of the foreground window. The first two are scoped to the Explorer process. The foreground hook is not scoped to a process. The location hook of the foreground window is scoped to that window's process.
- **Process-scoped hooks (item 3).** The hooks of Explorer are process-scoped, so they receive the events of every Explorer window, and the watcher filters them to `Shell_TrayWnd`. This is an accepted trade-off. The event volume has not been measured.
- **Display and DPI messages (item 3).** `WM_DISPLAYCHANGE` and `WM_DPICHANGED` do not re-arm the watcher. A fresh read of the taskbar rectangle and state is enough for them. The other messages of item 3 are unchanged.
- **Auto-hide route (item 4).** The taskbar hide and show are detected from the appbar auto-hide state (`ABM_GETSTATE`) and the taskbar rectangle (`ABM_GETTASKBARPOS`). The route named in item 4, through the probe's frame location or the child bridge window, is not used. Path B stays the default.
- **Application icon (item 6).** The icon also shows in the `Starting` phase, which the code does on purpose. On Windows below build 22000, a stored `taskbar` value keeps the tray indicators, and the General page selects Tray icons without changing the stored value. The rule that per-indicator icons never show in taskbar mode applies on build 22000 or later.
- **Fullscreen notification (item 7).** `ABN_FULLSCREENAPP` is not known to be per monitor. The rule applies it to the widget's monitor. This is an accepted limitation, and it is Not verified: whether Windows sends the notification per monitor is checked by T077.
- **Forged notifications (item 3).** Accepted risk: a process that runs as the same user can send a forged appbar notification to the widget's message window.
- **Colors (item 8).** The palette does not read `EnableTransparency`. It depends on the theme and the accent only: the accent color, and whether it shows on the taskbar (`ColorPrevalence`). The accent color is read from `HKCU\Software\Microsoft\Windows\DWM\AccentColor`, not from `AccentColorMenu`.
- **Font (item 9).** The text family is `Segoe UI Variable Text`, with `Segoe UI` as the fallback when it is not installed.
- **Redraw (item 9 and Lightness).** On any change the whole DIB is redrawn, all items in one pass. The design accepts this as cheap at this size, so the Lightness statement that only the changed items are redrawn does not hold. A chart item is dirty only when its quantized levels change, so a flat chart causes no redraw. One `ID2D1Factory`, created by the host, serves the renderer and the window's render target, because Direct2D rejects resources of another factory.
- **Missing value symbol (item 9).** The en dash (U+2013) that stands for a missing value is a symbol that the renderer draws. It is not a user string, so it is not in the string files.
- **Accent source (item 8).** With accent prevalence on, the taskbar color is the `StartColorMenu` value of `HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Accent`, not the DWM accent. The DWM `AccentColor` (`HKCU\Software\Microsoft\Windows\DWM`) is the fallback when `StartColorMenu` is missing or not a DWORD. This changes the accent source named in the Colors bullet above. The choice was found in a visual test on the owner's PC on 2026-12-11, with the dark accent only. Changing the accent through the real Windows path with a light accent is Not verified.

Hide detection leads the taskbar. The first rule counted the taskbar as hidden only when less than half of it lay on the monitor, so the widget began to leave when the taskbar was already well past half hidden and the hide looked late. The rule now uses the direction of travel (`IsTaskbarHidden` takes the previous visible thickness): a taskbar that is leaving counts as hidden once less than 90% of its thickness is on the monitor; one that is arriving counts as shown again at half. The direction removes any flicker between 50% and 90%.

Window ownership. The widget window is owned by the taskbar window (`SetWindowLongPtr` with `GWLP_HWNDPARENT`, set when the host starts and again on TaskbarCreated). While the Start menu, Search or a similar flyout is open, Windows 11 moves the taskbar window (`Shell_TrayWnd`) to a higher z-order band (band 6, read with GetWindowBand on the development machine; the widget's own band is the default band 1), and a top-level window of the default band is drawn under it even when it is topmost. An owned window is drawn above its owner, so the widget stays visible. A spike with a test window on the development machine showed that a window owned across processes survives the destruction of its owner, so after an Explorer restart the host only sets the new owner; the restart check on the real app is recorded in the validation record.

Two costs of the ownership were found and removed. `ReassertTopmost` became a blocking call (tens of milliseconds each) while Explorer animates the taskbar, so it is no longer called on every move of the taskbar: the ownership already keeps the widget above it. And, during an auto-hide slide, the cached appbar results are no longer dropped on each move, because each `SHAppBarMessage` read waited on Explorer's animation; a real change of the edge, rectangle or auto-hide flag still comes with ABN_POSCHANGED or ABN_STATECHANGE, which invalidate the cache. Each move of the taskbar during a hide also draws one frame of the run, because the 16 ms timer alone was delivered only about every 100 ms during the slide.

Fullscreen rule and maximized windows. Source 1 of the fullscreen rule (the foreground window covers its monitor) hid the widget while a maximized window was in front: with the taskbar on auto-hide a maximized window extends past the monitor (about 9 px on each side with the owner's settings), so it contains the whole monitor. The widget stayed hidden even when the taskbar was shown, until another window took the foreground. A window that has the WS_CAPTION style now never counts for source 1, because Windows does not count a maximized window as full screen either, while a game, an F11 browser or a slideshow window is borderless. The notification state and ABN_FULLSCREENAPP sources are not affected.

Hide without animation. The owner decided that the widget leaves at once when the taskbar starts to hide, and that only the show is animated, because the hide animation did not keep pace with the taskbar and looked wrong. The widget is hidden as soon as the taskbar has moved a tenth of its thickness (the direction rule above). The show keeps the slide and the fade of 167 ms with ease-out. This replaces the statements above about the hide run and about drawing one frame of it on each taskbar move.

Raise and menu. `ReassertTopmost` is removed: the window is owned by the taskbar, which keeps it above the taskbar, and the call that ran when the foreground changed put the widget over the context menu. The context menu window (`TrayMenuWindow`) now has the taskbar window as its owner, so that it is drawn above the widget and above the Start menu, which is in a higher z-order band than a window without an owner. This replaces the re-apply of topmost on `EVENT_SYSTEM_FOREGROUND` in item 12. The result above the Start menu is not verified on hardware yet (see the validation record).

Fade-only animations and the full-visibility rule. Measurements with a mouse and window monitor on the owner's PC showed the taskbar starting to hide and turning back before it left, and the widget staying drawn over an empty strip. The rule is now stateless: the taskbar counts as hidden as soon as any part of it is off its monitor and as shown only when its whole thickness is on the monitor. The animations no longer follow the slide of the taskbar: hide is a fade-out of 100 ms in place; show waits until the taskbar is fully visible and stable for 150 ms and then fades in over 300 ms; both are linear in opacity and nothing moves. This replaces the direction rule, the hide-at-once decision and the show slide of the paragraphs above.

Shell windows and the fullscreen rule. The XAML hosts and flyout windows of the shell (`XamlExplorerHostIslandWindow`, `ForegroundStaging`, `Windows.UI.Core.CoreWindow`, `Shell_InputSwitchTopLevelWindow`, `TopLevelWindowForOverflowXamlIsland`) cover the monitor without a caption, and the foreground was one of them for short moments while the taskbar was used, which hid the widget. They are now in the exact-match list of windows that never count as full screen.

Show pace. At the owner's request the fade-in of the show is 200 ms instead of 300 ms; the settle wait of 150 ms and the fade-out of 100 ms are unchanged.

Show pace, second change. At the owner's request the fade-in of the show is 100 ms, the same as the fade-out; the settle wait of 150 ms is unchanged.

Watch timer. On the owner's PC the widget stayed drawn while the taskbar slid away after the Start menu closed or after a click on the taskbar. Windows delivered the taskbar's location events, and in one case the foreground event, only after Explorer finished its animation, 430 to 680 ms late, while the UI thread of Vitalis was idle (stack samples show it waiting in GetMessage). Events alone cannot meet the rule that the widget leaves whenever the taskbar starts to leave. The widget window therefore has a watch timer of 32 ms that reads the taskbar's window rectangle. It exists only while the widget is on screen and the taskbar is shown under auto-hide; it does not exist with auto-hide off, while the taskbar is hidden or while the widget is hidden. This amends the decision that nothing is polled (item 12 and architecture Decision 5): the cost is about 31 wake-ups per second, each one a GetWindowRect, for the time the auto-hide taskbar is on screen. The 1 s tick also reads the hidden state again as a safety net.

Hide moves with the taskbar. During the 100 ms fade-out each frame is drawn at the taskbar's current offset from its shown position, so the widget moves with the taskbar instead of along a curve of its own. The show stays a fade in place after the taskbar has been fully visible for 150 ms; a taskbar that comes back while the widget is fading out does not turn the fade around.

## Amendment 2026-12-11: tray icons while the widget is hidden for full screen

Dated 2026-12-11. This amends item 6, the statement that no icon shows while the widget is hidden for full screen, and the decision D-006 that taskbar mode removes the per-indicator tray icons. The original text stays as written.

- **Tray icons while hidden for full screen.** While the widget is hidden for full screen or for a borderless full-screen window, the per-indicator tray icons are shown as in tray mode. The condition is the one of item 7, which is unchanged. When the condition ends, the icons are removed and the previous state returns: the application icon only, or no icon, as the widget state asks for it.
- **Stored mode.** The stored `display_mode` does not change. The tray icons are a runtime state of the resident process only.
- **Verification.** Hands-on checks with a real full-screen app are Not run.

## Amendment 2026-12-27: the tray menu is the WinUI 3 window

Dated 2026-12-27. This amends the Context statement that no window, timer or drawing object exists between two openings of the tray menu, the 2026-12-10 amendment of ADR 0001 ("`Vitalis.exe` still never loads XAML"), and the "Raise and menu" paragraph of the 2026-12-11 amendment. The original text stays as written.

- **No window between openings.** ADR 0008 is amended on 2026-12-27: the tray menu is a WinUI 3 window, created at the first right click and kept hidden until the process exits. Taskbar mode does not change this. The widget, its hooks, its appbar, its probe thread and its animation timer are as the Decision and the Lightness section state. In tray mode they still do not exist.
- **Owner of the menu window.** The 2026-12-11 paragraph says that the context menu window has the taskbar window as its owner. The WinUI 3 menu sets no owner. It is always on top, and each show raises it to the top of the topmost windows instead. Whether that keeps it above the Start menu and the taskbar is not verified on screen. The last change was not seen, because the session was locked.
- **Right click on the widget.** Item 10 is unchanged: a right click on the widget opens the tray menu at the cursor. It is not verified on hardware.
- The original text stays as written.

