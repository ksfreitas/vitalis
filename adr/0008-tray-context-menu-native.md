# ADR-0008: Tray context menu: native menu with the undocumented dark-mode opt-in

**Status:** Accepted
**Date:** 2026-12-06
**Feature:** vitalis-system-monitor
**Spec:** [spec](../specs/vitalis-system-monitor/spec.md), FR-025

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
- The look is not verified yet. The owner checks it by eye on Windows 11 (build 26300, dark theme). A result is recorded under `specs/vitalis-system-monitor/validation/` only after that run.

## Non-Obvious Constraints

- Ordinals 135 and 136 can change between Windows builds. The failure mode is cosmetic: the menu falls back to the classic look, and no feature stops working.
- The exports are called only on the UI thread, where the menu is shown.
- The glyph code points are in the Basic Multilingual Plane. A code point above U+FFFF would need a surrogate pair, which the renderer does not build.
- The anchor is the cursor from the tray callback. Placement with the taskbar on the top or a side of the screen is not checked yet.
