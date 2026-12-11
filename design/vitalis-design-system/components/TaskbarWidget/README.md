The taskbar widget is an optional mode of Windows 11 in which the indicators are drawn in one small window on the primary taskbar, next to the notification area. It is the third surface of Vitalis, after the tray icons and the panels, and it exists on Windows only. The macOS menu bar keeps its own items.

The mode is off by default. It is chosen in Settings, General page, Display card, with the option "Taskbar (experimental)". In tray mode, the default, the notification area icons stay as described in `WindowsTray`. Switching to tray mode releases the widget, its hooks, its appbar and its probe thread.

**Sizes.** All sizes are in DIP, equal to the macOS points. Every edge is snapped to the device pixel: round(v × scale) / scale. The values are the `taskbar-widget-*` tokens of `tokens.json`.

- Item height: 18.
- Area and mirrored chart: box 32 by 16, at y 1 from the top of the item. The area chart has corner radius 2.
- Ring: box 16, center at x + 8 and y 9, radius 6, stroke 2, butt caps.
- Glyph: 16 by 16 at y 1, stroke 1, butt caps, miter joins.
- Parts inside one item: 5 apart, measured on ink.
- Items: 14 apart.
- Tray margin: 8, between the widget and the app buttons and between the widget and the notification area.
- Vertical inset: 4, on a vertical taskbar (see Compact form).

**Text.** Segoe UI Variable Text, with tabular digits, and Segoe UI when it is not installed. Value text comes from the core.

- Label: 8, bold, tracking 0.6, upper case (from the core).
- Value of the text stack: 11, semibold.
- Value of the glyph item: 13, medium, centered vertically and right-aligned.
- Value of a fused network row: 10, semibold.
- Text stack: the label and the value are right-aligned on ink, in one column. The column is as wide as the widest of the label and of the reference values "100%", "100°", "999K/M/G" and "999k/m/g/t". A value wider than its column scales down to 70%, then clips.

**Styles.** The widget draws the macOS styles. The names in quotes are the Settings names.

| Module | Allowed styles | Default |
| --- | --- | --- |
| cpu, gpu | chart, bars, ring, glyph, text | chart |
| mem | chart, ring, glyph, text | chart |
| disk | read_write, ring, glyph, text | read_write |
| net | chart, text | chart |
| tmp | chart, ring, glyph, text | glyph |

- `chart` ("Label and chart"): the area chart.
- `ring` ("Ring and value"): the ring.
- `glyph` ("Icon and value"): the glyph of the module (cpu, gpu, memory, disk, network, sensors for tmp), with its value.
- `text` ("Text only"): the text stack.
- `read_write` ("Read and write"): the mirrored chart.
- Aliases: `bars` and `columns` draw as the area chart.

**Drawing.**

- Area chart: a track fill in the track color over the box. Thirty points, x_i = snap(x0 + 32 × i / 29), with x0 the left edge of the box, and height_i = max(1, snap(q_i / 64 × 14)). The area is closed to the bottom, filled in accent at full alpha and clipped to the box.
- Mirrored chart: same box. An axis 1 DIP thick at y 9 in dim. Half height 7: bar_i = max(1 / scale, snap(q_i / 64 × 7)). A zero value draws nothing. Series 1 is drawn above in ink and series 2 below in dim. Disk: series 1 is write and series 2 is read. Network: series 1 is upload and series 2 is download.
- Ring: a track circle in the track color. The arc starts at 12 o'clock and runs clockwise, with a sweep of 2π × q / 64, in accent. The value stays ink.

**Samples.** q = round(v × 64), limited to 0 to 64. NaN and infinity give 0. Missing samples count as leading zeros. Each drawn item keeps 30 samples, one per tick.

- Network scale: the fused item uses max(upload max, download max, 8192 B/s). A single network item uses max(series max, 8192 B/s).
- Disk, mirrored chart only, while shown: the read and write series come from the core history, `disk.<vol>.read` and `disk.<vol>.write`, over 60 s in 30 bars, with one query per 2 s. Common scale: max(largest finite value, 1 MiB/s). Values are normalized and limited to 0 to 1. NaN gives 0; an error gives no data.

**Fused network item.** When both `net.up` and `net.down` are visible, one item takes the position of the first of them. It has two rows: upload above, with an up arrow and a value of 10, semibold; download below, with a down arrow. Then comes the mirrored chart, unless the style is `text`. A side with no reading shows the en dash in the color of the worse of the two sides, and its series is zero. The labels of the fused item come from the shell's string files.

**No reading or unavailable.** The value shows the en dash (U+2013) in dim, the label in label dim, and the arrow and glyph in dim. Ring, area and mirrored charts show only the track. The mirrored chart shows no axis.

**Layout.** The widget sits in the free span of the taskbar, along its long axis: from the end of the app buttons plus 8 DIP to the start of the notification area minus 8 DIP.

- Horizontal taskbar (top or bottom edge): items run from left to right, right-aligned to the notification area, 14 apart, centered on the thickness of the taskbar.
- Vertical taskbar (left or right edge): items stack from top to bottom, bottom-aligned to the notification area, 14 apart.

**Compact form (vertical taskbar).** An item wider than the taskbar thickness minus 2 × 4 DIP is drawn in its compact form: the stack above the chart (18 DIP + 16 DIP high). If it is still too wide, it counts as not fitting.

**Drop order.** When the span is too short, items are dropped from the end of the layout order chosen by the user: the right end on a horizontal taskbar, the bottom end on a vertical one. The first items are the last to go.

- Dropping happens at once.
- An item comes back only after the span has had room for it for 1 s.
- When the span fits no item, the widget is empty and the application icon shows.
- When the span fits one item for 1 s, the widget shows again.

**Colors.** The palette follows the taskbar theme and the accent color. The accent color is the `StartColorMenu` value of `HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Accent`, the color the taskbar paints with accent prevalence. When that value is missing or not a DWORD, the DWM accent `HKCU\Software\Microsoft\Windows\DWM\AccentColor` is the fallback. It is read again when the system theme or the accent changes.

- Base: the accent color when the accent is shown on the taskbar; otherwise the `taskbar` token of the current theme.
- Ink: the `tray-ink` token of the light set or of the dark set, whichever has the higher WCAG contrast against the base.
- Track: `tray-track` of the chosen set.
- Label: ink at 0.65. Dim: ink at 0.5. Label dim: ink at 0.35.
- Accent: ink. For a warning or a critical state, `status-warn` or `status-crit`, when the alert color of that indicator is on. The value takes the accent for warning and critical.
- The status colors come from the same set as the chosen ink.
- The palette does not read the transparency setting. With transparency on, a bright wallpaper can lower the contrast. The hands-on validation record checks this case.

**Hide and fade.**

- Auto-hide, default (own slide and fade): when the taskbar hides, the widget slides toward the taskbar edge by its own thickness and fades from full opacity to transparent in 167 ms, with ease-out. When the taskbar shows again, the reverse runs. The widget may lag the taskbar by one event, but it ends attached to it. The animation timer runs only during the animation. This is the default because the widget ends attached whether or not the taskbar window moves during its animation.
- Auto-hide, alternative: if a validation record shows that the taskbar window moves during auto-hide, the widget follows it instead. It keeps its offset from the taskbar rectangle and is clipped to the monitor. Nothing else animates.
- Full screen: when a full-screen app runs on the widget's monitor, the widget hides at once (transparent, no drawing), and the application icon does not show. It returns when the full-screen state ends. The state applies when the foreground window is on that monitor and covers all of it, unless it is the desktop or the shell; or when the shell reports a full-screen app on that monitor; or when the system reports a full-screen, busy or presentation state while the foreground window is on that monitor. The shell's full-screen report is taken to apply to the widget's monitor. Whether Windows sends it per monitor is not verified.
- The widget starts to leave as soon as the taskbar has moved a tenth of its thickness, and comes back when half of it is on screen.

**Availability and fallback.**

- The option is disabled in Settings, with the reason, when the Windows build is below 22000. A stored taskbar choice on such a build keeps the tray icons, and Settings selects Tray icons without changing the stored value.
- The widget is not drawn until the taskbar rectangle is read and the probe reports OK.
- The widget is unavailable when the probe reports a status other than OK for 3 s, or when the taskbar rectangle cannot be read. It returns when the probe reports OK again.
- Taskbar mode never shows the per-indicator tray icons.

**Application icon.** While the widget is unavailable or empty, one tray icon stands in for it.

- It has its own fixed identifier, distinct from the indicator icons. Image: the application icon. Tooltip: "Vitalis".
- It is shown only in taskbar mode, while the widget starts, while it is unavailable or while zero items fit. It is never shown while the widget is hidden for full screen.
- A left or right click opens the existing tray menu, with Settings and quit.

**Input.** A left click on an item opens that indicator's panel, next to the item. A right click opens the tray menu at the cursor. The widget never takes keyboard focus. Screen readers get one list item per indicator, with its name, value and state, and can invoke it to open the panel. Keyboard-only users reach the readings through a screen reader or through tray mode.
