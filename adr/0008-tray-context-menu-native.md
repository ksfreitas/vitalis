# ADR-0008: Tray context menu: native menu with the undocumented dark-mode opt-in

**Status:** Accepted
**Date:** 2026-12-06
**Feature:** vitalis-system-monitor
**Spec:** [spec](../specs/archived/vitalis-system-monitor/spec.md), FR-025

## Context

FR-025 requires that right-clicking an indicator offers Settings, About and Quit. The Windows resident process built that menu with `CreatePopupMenu` and `AppendMenuW`: text only, a separator between About and Quit, and the classic light look, which Windows 11 shows even with the dark app theme.

The owner's reference is the modern Windows 11 flyout: one row per item, an icon on the left (gear, info in a circle, X) and no separator. The design package says that the system draws menus and that Vitalis draws only the tray icons and the content of its panels ([design README](../design/vitalis-design-system/README.md), Principles). The menu must therefore stay a system menu.

The documented Win32 API has no call that opts a process's popup menus into dark mode. The Windows shell apps use two undocumented exports of `uxtheme.dll`, resolved by ordinal: 135, `SetPreferredAppMode` (value 1 is AllowDark, which follows the app theme), and 136, `FlushMenuThemes`.

## Decision

1. The context menu stays a real HMENU, shown with `TrackPopupMenu` and `TPM_RETURNCMD`, `TPM_BOTTOMALIGN` and `TPM_VERNEGANIMATION`. The system draws it, so keyboard, accessibility and screen-reader support come with it. No custom-drawn menu window is built.
2. Dark mode for the process's popup menus is opted in with ordinal 135 (AllowDark). This happens once, before the first menu. `FlushMenuThemes` (ordinal 136) runs at the same time, and again after a system theme or DPI change (`WM_SETTINGCHANGE` and `WM_DPICHANGED`).
3. Both ordinals are resolved at run time with `GetProcAddress`, never linked. If one is missing, the menu still opens in the classic look. The only trace is one Debug log line.
4. The menu has three items in the order Settings, About, Quit, with no separator, as in the reference. Each item has an icon from the system icon font: Settings U+E713, About U+E946, Quit U+E711 in Segoe Fluent Icons, with Segoe MDL2 Assets as the fallback. The icon is rendered at the small icon size of the display (`SM_CXSMICON` at its DPI), in white on the dark app theme and in #1B1B1B on the light one. It is a 32-bit premultiplied bitmap, attached with `MIIM_BITMAP`.
5. The bitmaps and the Direct2D, DirectWrite and WIC objects that draw them are created when the menu opens and released when `TrackPopupMenu` returns. Nothing is created at startup, and nothing stays resident between two openings.
6. No font file is shipped. The icon fonts belong to Windows.

## Alternatives Considered

- **Custom-drawn menu window (Direct2D).** It gives full control of the panel, including its rounded corners. Rejected: it is more code to write and keep, it has no keyboard, accessibility or screen-reader support unless all of that is rebuilt, and the design rule says the system draws menus.
- **WinUI 3 menu window, as in telaviva-oled.** It gives the modern flyout through documented APIs. Rejected: it loads the XAML runtime into the resident process, against the lightness rule in AGENTS.md. WinUI 3 stays in the settings process only.
- **Documented API only (plain HMENU).** Nothing undocumented is used. Rejected: on Windows 11 it keeps the light classic look with text only, which is the state the owner reported.

## Consequences

- The system keeps drawing the menu. The new code is `Vitalis/Host/TrayMenuStyle.{h,cpp}`, and its pure parts (glyph code points, icon edge from DPI, glyph color, app theme value) are in `Platform/TrayMenuModel` with tests.
- Each menu opening creates and releases the icon renderer and three small bitmaps. This costs a little time on a rare action, and no memory stays resident.
- The dark-mode opt-in is set per process. Vitalis draws its panels itself, so the menus are the part expected to change.
- The look is checked and Pass. The owner checked it by eye on Windows 11 (build 26300, dark theme).

## Non-Obvious Constraints

- Ordinals 135 and 136 can change between Windows builds. The failure mode is cosmetic: the menu falls back to the classic look, and no feature stops working.
- The exports are called only on the UI thread, where the menu is shown.
- The glyph code points are in the Basic Multilingual Plane. A code point above U+FFFF would need a surrogate pair, which the renderer does not build.
- The anchor is the cursor from the tray callback. Placement with the taskbar on the top or a side of the screen is not checked yet.

## Amendment 2026-12-06: custom drawn menu

**Why.** The owner compared the menu with the reference, telaviva-oled's flyout, and rejected the HMENU look. The dark HMENU of decision 2 still has tight rows, a small corner radius and no hover pill, and the system menu does not let an app change them. The reference is a rounded card with a border, rows of 36 DIP, and a pill with 8 DIP corners for the hovered or focused row.

**Decision.** This amendment replaces decision 1 (the HMENU), decisions 2 and 3 (the dark-mode opt-in through the uxtheme ordinals), and decisions 4 and 5 (the icon bitmaps). Decision 6 (no font file) still holds. The context menu is now a Direct2D popup window, `Vitalis/Host/TrayMenuWindow`:

1. The window is created when the menu opens and destroyed when it closes. Nothing stays resident: no window, timer or Direct2D or DirectWrite object exists between two openings. `TrayHost::ShowContextMenu` runs it as a modal loop, as `TrackPopupMenu` did, and runs the chosen command after the menu has gone, with the same dispatch as before.
2. The metrics are the values of telaviva-oled's `TrayMenuWindow.xaml`, kept as named constants in `Platform/TrayMenuLayout.h`: rows 36 DIP (`MinHeight`; the owner's brief said about 40), 12 DIP side padding, 16 DIP glyph, 12 DIP between glyph and label, 8 DIP pill corners, 4 DIP card padding, minimum width 220 DIP, and a 4 DIP gap to the taskbar. Font sizes are whole pixels at the DPI.
3. The colors are design tokens of the apps theme (`AppsUseLightTheme`, as the reference reads the app background): card `surface-raised`, frame `border`, pill `surface-sunken`, text and glyphs `ink`, keyboard focus ring 2 px in `focus`. High contrast uses the system menu colors and no transparency.
4. The card corners are the DWM round corners of the window, as in the reference, and the shadow is the window class's drop shadow, as in the hover panels.
5. Keyboard: Up and Down move with wrap, Home and End jump to the ends, Enter and Space run the focused item, Escape closes. Hovering an item focuses it, and the first Down after a hover continues from it. The focus ring is drawn only for keyboard focus.
6. Dismissal: Escape, a press outside the card (the mouse is captured while the menu is open), another window taking the activation once the menu has been active, or a command.

**Alternatives considered.**

- *WinUI 3 `MenuFlyout` window, as in telaviva-oled.* It gives the modern flyout through documented APIs. Rejected: it loads the XAML runtime into the resident process, against the lightness rule in AGENTS.md. WinUI 3 stays in the settings process only.
- *Keep the HMENU.* Rejected by the owner (see Why).

**Consequences.**

- Accessibility is ours. `Vitalis/Host/TrayMenuAccessibility` is a UI Automation provider: a root `Menu` named by the product name, and `MenuItem` children named by their labels, with the Invoke pattern, keyboard focusable, with their bounding rectangles and with focus change events. The system no longer provides it. Nothing is built until a client asks for the root, and focus events are raised only while a client listens.
- The uxtheme ordinals 135 and 136 are no longer used, and `Host/TrayMenuStyle` is deleted. The menu does not follow the system menu animation.
- The menu draws its own glyphs from Segoe Fluent Icons, with Segoe MDL2 Assets as the fallback. No font file is shipped.
- The menu follows the apps theme, as the reference does. The hover panels follow the taskbar theme, so the two surfaces can differ in a mixed setup.
- The design package README (Principles, "Interface nativa") says that the system draws menus. That no longer holds for the tray menu. This amendment does not change `design/`; the owner decides whether the README changes.
- The pill uses `surface-sunken` in both themes. In the dark theme that is darker than the card, while the reference's dark hover is lighter. `border` is lighter, but its usage note limits it to dividers, so it was not used. This is a choice for the owner to review by eye.
- The look is checked and Pass. The owner checked it on Windows 11. The renders that `tests.exe` writes when `VITALIS_MENU_RENDER_DIR` is set were inputs to that check, not validation records.

## Amendment 2026-12-07: panels open by click, and the superseded lines

- The module panels open by click, not by hover. Entering an indicator with the pointer opens nothing (`native/windows/Vitalis/Host/TrayHost.h:27`). A click or tap on an indicator, or Enter or Space on a focused one, opens the panel (`native/windows/Vitalis/Host/App.cpp:821-823`).
- In the 2026-12-06 amendment, the words "hover panels" at its lines 54, 68 and 76 mean the module panels, which open by click. Read them that way. Those lines are kept unchanged.
- The 2026-12-06 amendment replaces decisions 1 to 5, and its own Consequences say that the ordinals are no longer used and `Host/TrayMenuStyle` is deleted. It does not mark the original Consequences and Constraints as superseded. So this amendment does. Consequences lines 33 to 35 and Non-Obvious Constraints lines 40 and 41 describe the HMENU, `Host/TrayMenuStyle` and the uxtheme ordinals 135 and 136, which are gone or unused. Line 36 ("the look is checked and Pass") still holds.
- Constraints line 42 (the basic-plane rule for glyph code points) belonged to the icon renderer of decision 4. Only that rule may still apply to the glyphs drawn by `Platform/TrayMenuDraw`. This amendment does not check it.
- Constraints line 43 (the anchor at the cursor of the tray callback, and placement at the taskbar) describes the HMENU. The 2026-12-06 amendment, Constraints, says that the menu computes its own placement, so line 43 no longer describes it.
- The original text above is kept unchanged.

**Constraints.**

- The layout, the keyboard model and the placement are pure (`Platform/TrayMenuLayout`, no Win32), and the drawing takes an `ID2D1RenderTarget` at 96 DPI (`Platform/TrayMenuDraw`), so the tests draw into a WIC bitmap without a window.
- The placement is computed in the menu's own code rather than through `PlacePanel`: the hover panels' placement is changing separately, and the menu must not follow that change.
- `--debug-open-menu` opens the menu at start for a diagnostic run.

## Amendment (2026-12-27): WinUI 3 tray menu, as in telaviva-oled

**Why.** On 2026-12-26 the owner asked that the right-click menu of Vitalis use the same component as the menu of the sibling app telaviva-oled, because the two menus differed.

**Decision.** This amendment replaces the Direct2D window of the 2026-12-06 amendment: decision 1 of that amendment, its Consequences on the UI Automation provider and on the window lifetime, and the modal loop that `TrayHost::ShowContextMenu` ran for it. It accepts the WinUI 3 menu window that the 2026-12-06 amendment rejected under Alternatives. The context menu is the WinUI 3 window of telaviva-oled, `native/windows/Vitalis/TrayMenuWindow.xaml` and `TrayMenuWindow.xaml.cpp`, in `Vitalis.exe`. `MenuApp.xaml.cpp` runs its application on the menu thread, and `Host/TrayMenuHost.cpp` is the side on the main thread. The menu serves the tray icons and the right click of the taskbar widget (ADR 0021).

1. **Rows.** Settings, About, a divider and Quit. The divider is new. Each row has a 16 px line icon: gear, info and power. The window has a desktop acrylic backdrop, or the system page brush in high contrast, and the Windows theme brushes for its fills and its divider.
2. **Lazy load.** Nothing XAML is loaded until the first right click, or until the diagnostic start with `--debug-open-menu`, which opens the menu at once. That click starts a thread of its own, in a single-threaded apartment, which runs the XAML application. The XAML runtime (`Microsoft.WindowsAppRuntime.dll`) is loaded by that menu thread, because the auto-initializer of the Windows App SDK, which would load it at process start, is turned off in `Vitalis.vcxproj` (`WindowsAppSdkUndockedRegFreeWinRTInitialize=false`). The window is then kept, hidden, until the process exits. A command returns to the main thread as a message posted to the hidden window `Vitalis.TrayMenuHost`.
3. **Adaptations over telaviva-oled.** The DPI is that of the monitor under the icon. The placement is the Vitalis rule of `Platform/TrayMenuPlacement`, which `tests.exe` checks. The frame color and the backdrop are read again on each show. Alt+F4 hides the window and does not close it. While the menu is visible, a foreground-change hook dismisses it, for the case where no deactivation arrives, as when the foreground is forced. Each show raises the window to the top of the topmost windows. There is no "Esc" tooltip. The first keyboard open focuses the first row once the tree has loaded.
4. **Fallback.** When the runtime, the thread or the window of the menu cannot start, or one show fails, the main thread shows a system popup menu with Settings, About and Quit, so the three commands stay reachable.
5. **Keyboard.** A request from the keyboard focuses the first row; Up, Down, Home and End move between the rows. A mouse open leaves no row focused, so Enter runs nothing. A request counts as from the keyboard when the cursor is outside the rectangle of the icon. When the shell gives no rectangle, as it did for the single application icon on the development PC, the request counts as a mouse request.

**Trade-off against lightness.** AGENTS.md puts lightness first and asks that the trade-off of a costlier design be recorded in an ADR. The XAML runtime stays in the resident process from the first right click until the process exits, which the Direct2D window did not need. The owner asked for the same component, so the menu is accepted at this cost. Measured on 2026-12-27 on the development PC (Windows 11 build 26300, display scale 125%), private memory was 30.7 to 39.8 MB before the first right click and 88.1 to 93.4 MB with the menu open or 10 s after it closed, against 38.9 to 39.4 MB for the previous Direct2D menu. The values and their method are in the [validation record](../specs/archived/vitalis-system-monitor/validation/windows-tray-menu-2026-12-27.md).

The CPU cost of the XAML menu compared with the Direct2D menu is not measured.

**Consequences.**

- Before the first right click (or the diagnostic `--debug-open-menu` start) nothing XAML exists, so the idle state before it is free of WinUI 3, as the spec asks. After it, the resident process holds the XAML runtime until it exits.
- `Vitalis.exe` references Microsoft.WindowsAppSDK 2.5.1, self-contained, as `VitalisSettings.exe` does (`Vitalis.vcxproj`). The runtime files are already in the package for the settings process, so the zip gains no second copy. `Vitalis.pri` is new. It is the resource index of the menu's XAML.
- The resident process has a second UI thread, the menu thread. It never calls the core, so each core handle still has one calling thread (ADR 0003, ADR 0011). On exit the main thread asks the menu thread to leave and waits up to 2 s before it detaches the thread (`Host/TrayMenuHost.cpp`).
- The Direct2D window, its layout and drawing code (`Platform/TrayMenuLayout`, `Platform/TrayMenuDraw`), its UI Automation provider (`Host/TrayMenuAccessibility`) and their tests are removed. The placement rule is kept in `Platform/TrayMenuPlacement`. Accessibility is XAML's own, and the names of the rows are set from the string table of the process on each show. The 2026-12-06 consequence "Accessibility is ours" no longer holds.
- The window is hidden, not destroyed, between two openings. The 2026-12-06 statement that no window exists between openings no longer holds. The foreground hook exists only while the menu is visible.
- The labels are applied on each show, and the backdrop and the border color are read again on each show. A language, theme or contrast change applies at the next opening, without a restart.

**Verified and not verified.** The checks of this change are recorded in the [validation record](../specs/archived/vitalis-system-monitor/validation/windows-tray-menu-2026-12-27.md). Not run: raising the window to the top over another topmost window, the light theme, high contrast, the elevated mode, a second monitor with another scale, Windows 10, a screen reader and the CPU cost compared with the Direct2D menu. Fail: the keyboard request on the single application icon in taskbar mode, which counted as a mouse request because the shell gave no rectangle for that icon.
