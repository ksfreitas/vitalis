Vitalis is a system monitor for Windows and macOS. The same app appears on two small surfaces — the tray next to the clock and the menu bar — and in panels that open from them. One visual language covers both.

On Windows 11, Vitalis also draws a third surface, the taskbar widget, next to the tray icons and the panels. It is the default mode on new installations on Windows 11 (Settings, General page, Display card, "Taskbar"), and the tray icons are the other choice. It shows the readings in one small window on the taskbar, at the left (before the Start button) or at the right (next to the notification area). It exists on Windows only. Its rules are in [components/TaskbarWidget/README.md](components/TaskbarWidget/README.md).

## Principles

- **Native interface.** The system draws windows, frames, check boxes, lists and scroll bars. On Windows, the tray menu is a WinUI 3 window with the controls and the backdrop of Windows, so Windows draws its rows and Vitalis draws none of the menu. A panel taller than the desktop, and a list with more rows than fit, use the system scroll bar. Vitalis draws only three things: the tray and menu bar icons, the graphic content inside the panels (rings, charts, process bars) and, on Windows only, the taskbar widget.
- **Everything is configurable.** Each module has visibility, display style (label + number, bar or columns on Windows; chart, columns, bars, ring, glyph or text on the Mac), order, alert thresholds and the option to turn off the alert color. No icon exists without a switch in Settings.
- **Original vector art.** Every drawing is an SVG created for Vitalis, single-ink, on a 16 px grid. See "Originality" below before you add any art.
- **Small first.** If a drawing does not read at 16 px on the taskbar, it does not go into the system, however good it looks when large.

## Content and tone

- Default language: Brazilian Portuguese, with all text translatable. Address the user as "you" and write labels as short nouns: "Processor", "Memory", "Network", "Sensors".
- Units are always separated from the number by a space and use the decimal separator of the system language: `14.4 GiB`, `3.82 GHz`, `79°`, `1,513 rpm`, `25 KiB/s`. Size and rate units are binary (KiB, MiB, GiB), with one exception: the network rate in bit/s is decimal (kbit/s, Mbit/s, Gbit/s, Tbit/s; see ADR 0015). Percentage without a space: `53%`.
- States have words: "Normal", "Warning", "Critical". Never convey a state by color alone.
- No emoji, no exclamation marks, no marketing text inside the panel. Example list row: `Code editor — 22.5 GiB`.

## Visual foundations

- **Themes.** Light and Dark, switched by the system theme. On Windows the tray follows the taskbar theme, not the apps' theme.
- **Surfaces.** Panel content on `surface`; cards on `surface-raised`; chart tracks on `surface-sunken`. Text `ink` for values and `ink-muted` for labels; never `ink-muted` below `caption` (11 px).
- **Brand color.** `brand` identifies the app and the active item. Do not paint whole modules in `brand`; data color comes from `series-a` to `series-f`.
- **Data color.** Use the series in order. The same metric keeps the same series in every panel: CPU user `series-a`, CPU system `series-b`, compressed memory `series-c`, network received `series-a` and sent `series-b`. Series that must be told apart differ in lightness, not only in hue.
- **States.** `status-ok`, `status-warn` and `status-crit` color the meter fill. The panel header has no status line: the large value takes the color, `status-ok` keeps `ink`, `status-warn` and `status-crit` paint the value, and the unavailable state is faded. The state word is in the screen reader output and the tray tooltip. No other text takes a state color. Default thresholds: warning from 70%, critical from 90%.
- **Typography.** System font (`sans`: Segoe UI Variable Text on Windows, SF Pro on the Mac). Every number uses `font-variant-numeric: tabular-nums`. Values in columns use `readout` (mono). No font file is distributed.
- **Space and shape.** Steps from `space-1` (4 px) to `space-6`. Cards use `radius-md`; bars and fields drawn by the app, `radius-sm`; rings and dots, `radius-round`. The panel frame and its corners belong to the system.
- **Focus.** The app's own elements use a solid 2 px ring in `focus`. Native controls keep the system focus.
- **Motion.** Values change without animation on the tray icons (each update is a new bitmap). Inside the panel, charts may scroll at the sampling rate; respect the system's "reduce motion" setting. The panel as a whole appears and leaves with a short transition: on macOS, the system popover transition. Its content does not animate, and with "reduce motion" there is no transition. On Windows it is a fade without movement, 150 ms in and 100 ms out, and "reduce motion" there means the system's animation effects are off.

## Iconography

**Panel and Mac glyphs.** The glyphs in `assets/Icons` live on a 16 × 16 px grid, with 1 px strokes on half-pixel coordinates (`x.5`) and fills on whole-pixel coordinates. Single ink, black `#000000` (mask): the app applies `ink`, `tray-ink` or the system ink. No gradient, shadow or embedded color.

**Windows tray menu.** The menu is the component of the sibling app telaviva-oled (ADR 0008, amendment of 2026-12-27), and it keeps that component's own line icons (gear, info and power), drawn in code at 16 px with a 1.5 px stroke by `native/windows/Vitalis/Host/LineIcon.cpp`, from paths on a 24 × 24 grid. They are an exception to the glyph rules above.

**Windows tray icon: label on top, number below.** The tray is small and must be read at a glance, so each icon says *what* and *how much* always in the same place:

- Short label in uppercase: `CPU`, `GPU` (with the index `GPU0`, `GPU1`… when there is one per GPU), `MEM`, `SSD`, `TMP`. Network: on the label line, a solid arrow followed by `DN` (download) or `UP` (upload); on the number line, the value with the unit letter attached, at the same size: K, M, G for bytes (`25K`, `181K`, `2M`; K, M, G = KiB/s, MiB/s, GiB/s) and k, m, g, t for bit/s, in decimal steps of 1000 (`850k`, `12m`, `12t`; k, m, g, t = kbit/s, Mbit/s, Gbit/s, Tbit/s; see ADR 0015). Arrow in the vector: 30% of the icon height and 26% of its width, thin shaft (18% of the arrow width, minimum 1 px) and long tip (60% of the height), with the base on the label's baseline. With four characters (`181K`) the number drops to 50% of the icon height. At 16 px on the pixel master: a 5 × 5 arrow (1 px shaft, 5 × 3 tip) plus `DN`/`UP` at 3 × 5; the number in 4 × 7 digits, or 3 × 5 when it has four characters. Never use the arrow character from the font.
- Large number: two digits, or three when needed, always tabular. Percentage without the % sign.
- Same font as the taskbar clock: Segoe UI Variable Text (on Windows 10, Segoe UI). The number uses regular weight (400), like the time and date; the label uses semibold (600) because it is much smaller. The two lines of the icon mirror the two lines of the clock.
- State: only the number changes color, to `status-warn` (≥70) or `status-crit` (≥90), and the tooltip writes the state as a word. The label always stays in `tray-ink`.
- Download and upload are two icons. One icon never shows two values.
- Alternative styles with the same label: `bar` (horizontal level) and `columns` (last five samples). See `LiveMeters`.

## Rendering on Windows

The tray icon size depends on the screen scale. On a 4K screen at 150% or 200% it has 24 or 32 real pixels, not 16. The app **draws the icon again, at the exact pixel size requested, on every change of value, scale or theme**, and never stretches a bitmap (see `WindowsRendering`).

- **100% · 16 px** (`icon-tray-100`): vector with the system font and DirectWrite hinting. The pixel master (3 × 5 font, 4 × 9 digits) is offered as the "Crisp icon (100% scale)" option in Settings.
- **125% · 20 px** (`icon-tray-125`): vector with grayscale antialiasing.
- **150% · 24 px** (`icon-tray-150`): vector with antialiasing.
- **200% · 32 px** (`icon-tray-200`): vector with antialiasing.
- **250% or more · 40, 48 px…**: vector with antialiasing.

- Read the real size requested by the system (`GetSystemMetricsForDpi(SM_CXSMICON, dpi)`) and the DPI of the taskbar's monitor. Redraw on `WM_DPICHANGED` and when the taskbar theme changes.
- Draw into a 32-bit ARGB bitmap with premultiplied alpha and a transparent background; the system composites it over the taskbar.
- Text: system font in bold with tabular numbers and grayscale antialiasing (not ClearType, which produces colored fringes over a transparent background). Sizes and baselines always in whole pixels.
- Proportions in the vector: label at 34% of the icon height (semibold), number at 64% (56% with three digits, regular weight), number baseline at 6% from the bottom edge.
- Cache the bitmap by (value, scale, theme) and update at most once per second.

**Rules.**

- Do not redraw a glyph or label for a single module.
- Units are always binary: KiB, MiB, GiB, KiB/s, MiB/s. Never KB, MB or GB. The only exception: the network rate in bit/s is decimal, in steps of 1000 (kbit/s, Mbit/s, Gbit/s, Tbit/s), also in the detail panels; see ADR 0015.
- Before approving new tray art: check it at 16, 20, 24, 32 and 48 px, on light and dark `taskbar`, enlarged with a pixel grid.

## Platforms

**Windows**

- Surface: notification area icons next to the clock, always 16 logical px per icon (`WindowsTray`).
- Detail window: native flyout anchored to the icon.
- Icon color: `tray-ink`, set by the taskbar theme.
- Formats: label + number, bar or columns.
- Multiple GPUs: one icon showing the highest usage, or one per GPU; always a single popup (`GpuPanel`).
- Hidden icons: Windows 11 can hide new icons; guide the user to pin it.
- Settings: WinUI 3 window with `NavigationView` and cards (`WindowsSettings`).

**macOS**

- Surface: items in the menu bar, with free width (`MenuBarItems`).
- Detail window: native popover anchored to the item.
- Icon color: `tray-ink`, set by the menu bar appearance; the app draws the item in a layer (ADR 0014).
- Formats: chart, columns, bars, ring, glyph + value or text only, per module.
- Multiple GPUs: one item showing the highest usage; same popup.
- Hidden items: items that do not fit in the bar are hidden by the system.
- Settings: SwiftUI window in the style of System Settings in macOS 27 (`MacSettings`).

## Detail on click or by keyboard

Every indicator, on Windows and on the Mac, opens the module's panel with a click or from the keyboard (see `HoverDetail`); hovering shows only the tooltip. The panel shows the current value, a history with a range selector (1 hour, 6 hours, 12 hours, 24 hours, 7 days), secondary numbers and the processes that use the resource the most. There is a panel for CPU, memory, disk and network (see `ModuleDetails`) and a single popup for all GPUs (see `GpuPanel`). CPU, GPU and memory charts use stacked bars; disk and network use mirrored bars. Each series has a legend with its name, and the value at the moment appears as text when the mouse hovers over the chart.

Every numeric row, in any panel and on both systems, has a floating sub-graph, except the process rows, the per-core rings of the cores card, the text rows (disk health, link name and speed, memory type), the up time and the network "Today" totals. When the pointer hovers over the row, or the row gets keyboard focus, the row's history opens beside the panel, in the same look as the history card (range buttons, bars, "Period peak", Minimum and Average). The panels themselves do not change. The sub-graph closes 200 ms after the pointer leaves both the row and the sub-graph (see `RowHoverGraph`).

## Originality

This design system must not look like, or reproduce, another system monitor on the market. For each new piece of art:

- Draw from scratch (16 px grid or tray pixel master); do not trace, do not copy, and do not export art from other applications or from operating system symbol libraries.
- Do not use the name, glyph, color combination, panel layout or interface text of another system monitor. Vitalis glyphs come from simple geometric shapes (square, circle, arrow) and are distinct from one another.
- Use only system fonts, without copying font files into the product.
- Save each new SVG in `assets/Icons` or `assets/Logo` with a usage note and the creation date in the file's history.
