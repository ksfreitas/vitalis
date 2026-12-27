Windows settings window in WinUI 3: side navigation with icons, card pages and one row per indicator, each showing its own live tray icon.

The consumer provides the native window (Mica, system title bar), the Windows App SDK controls and the saved state. Vitalis draws only the navigation glyphs and the tray icon inside each row.

**Structure (WinUI 3 + Windows Community Toolkit)**

- `NavigationView` in `PaneDisplayMode="Left"`, with the `IconSourceElement` of each item coming from the Vitalis glyphs (gear, bars, disk, sliders, info). Do not use icons from other apps.
- Each page: title in `TitleLargeTextBlockStyle`, sections in `BodyStrongTextBlockStyle`, content in `SettingsCard` and `SettingsExpander` (CommunityToolkit.WinUI.Controls.SettingsControls), 4 px between cards and 24 px before each section.
- Every card has a `HeaderIcon` (16 px to 20 px glyph), a `Header` and a `Description` in one sentence. The control goes on the right.

**General**

- Startup: Start with Windows (`ToggleSwitch`) and Update interval (`ComboBox` with 0.5 s, 1 s, 2 s and 5 s, instead of a numeric field).
- Display: `ComboBox` with Tray icons and Taskbar.
- Position on the taskbar: `ComboBox` with Left and Right, and a note that the left position needs a centered taskbar in Windows.
- Listed processes: `NumberBox` with a number from 1 to 50.
- Tray: Multiple graphics cards (`ComboBox`, instead of radio buttons) and Crisp icon (100% scale).

**Indicators**

- At the top, the preview on the light and dark bars side by side, at 150%, with the clock.
- One `SettingsExpander` per indicator. The `HeaderIcon` is the real tray icon, drawn at 32 px on a 40 px square in the taskbar color. The description summarizes the style and the thresholds, or says "Hidden".
- In the header: drag handle on the left (`ListView` with `CanReorderItems`), "Show" switch on the right. Dragging replaces the up and down buttons.
- Inside: Style, Thresholds (Warning and Critical in `NumberBox` with the unit), Color the value on alert, Keep history while hidden. Download and upload swap Thresholds for Unit (Automatic, KiB/s, MiB/s, bit/s).
- "Restore defaults" next to the section title.

**Disks**

- "Add disk" as an accent button at the top, next to the title.
- One `SettingsExpander` per disk: tray icon with the chosen label, volume, percentage used with a thin bar, and Remove (disabled, with a tooltip, on the system disk). Inside: Tray label (1 to 4 characters, updates the icon as you type) and Volume.

**Optional**

- Frame rate: `SettingsCard` with a switch.
- Latency: `SettingsExpander` with a switch in the header; inside, Destination (`ComboBox`) and Address, disabled while the destination is the default gateway.

**About**

- Card with the app icon at 40 px, name, version, license and author.
- Informational `InfoBar` "Keep the indicators visible", shown in tray mode only, with a button that opens `ms-settings:taskbar`.
- Updates in a card with a button; Licenses in a `SettingsExpander`.

**Narrow window**

- Nothing is cut off: a card's control drops to the row below, aligned to the right, when it does not fit beside the text (in WinUI, `SettingsCard` does this by itself below 476 px of width). The disk list scrolls inside its own card.
- Warning and Critical wrap as pairs, never separating the label from its field.
- Below 780 px the navigation shows only the icons (`PaneDisplayMode="LeftCompact"`).

**Do not**

- Do not paint the window with Vitalis colors: the accent color, the Mica background and the controls follow Windows.
- Do not use loose text outside cards, nor up and down buttons to sort.
