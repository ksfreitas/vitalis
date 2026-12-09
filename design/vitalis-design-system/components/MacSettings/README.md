Vitalis settings window on macOS 27, in the style of System Settings: an edge-to-edge sidebar with colored icons, a glass search field, a uniform toolbar with back and forward, and rounded form groups.

The consumer provides the native window (SwiftUI `NavigationSplitView` with `Form` in `.grouped` style), the system controls and the saved state. Vitalis draws only the glyphs of the sidebar icons and the menu bar items inside the rows.

**Structure**

- Sidebar: `List` with `Label`, each icon in a colored rounded square (General gray, Menu bar aqua green, Disks blue, Optional orange, About Vitalis gray), with the white Vitalis glyph on top. `.searchable` field at the top of the sidebar.
- Content: section title in the toolbar, beside the back and forward buttons. Form centered, at most 560 px wide (640 px in Menu bar).
- Each group has a bold header, rows of at least 40 px, indented separators and a footer note in secondary text when needed.
- Native controls, always on the right: `Toggle` in small switch style, `Picker` as a menu, `Stepper` with a field, `Button`.

**Sections**

- **General:** Open at login (`SMAppService`), Show in Dock (off by default: the app lives in the menu bar), Update interval, Multiple graphics cards, Space between items.
- **Menu bar:** header with a large icon and one short sentence; preview of the light and dark menu bars with the clock; list of items. Each row has a drag handle, the real menu bar item, name and format, the format menu, the switch and the ⓘ button. The ⓘ opens a sheet (`.sheet`) with thresholds, Color the value on alert and Keep history while hidden (or Unit, for network), and the Restore default and OK buttons.
- **Disks:** list with the item of each disk, volume name, size, usage in a thin bar and a label field, which updates the item as you type. The + and − buttons sit at the bottom of the list, as in macOS. The − button is disabled for the startup disk.
- **Optional:** Frame rate; Measure latency, with Destination and Address (disabled while the destination is the default gateway).
- **About Vitalis:** app icon at 96 px, name, version and license; Check for updates automatically; Licenses… and Open website.

**Narrow window**

- Nothing is cut off: the control drops to the row below, aligned to the right.
- The sidebar never turns into icons only: as in System Settings, it keeps the icon and the name, and the window has a minimum width.
- The menu bar preview scrolls horizontally, as the real menu bar hides items that do not fit.

**Do not**

- Do not paint the window with Vitalis colors: the highlight, the glass and the controls follow macOS.
- Do not reproduce Apple app icons: the sidebar glyphs are Vitalis's own.
- Do not use tables for the settings: use form groups.
