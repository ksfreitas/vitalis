# Contracts: Taskbar widget

## Data Models

### Settings member `display_mode`

Purpose: selects how the Windows shell shows the indicators. macOS ignores it.

Attributes:
- `display_mode`: string, one of `tray` (default) or `taskbar`.
- Load: a missing member or a value outside the list reads as `tray`, and the rest of the file loads normally.
- Patch: a value outside the list fails with `invalid_value` naming `display_mode`; `null` restores `tray`.
- General reset: the reset patch sets `display_mode` to `null`, together with the members it already resets.
- Amendment 2026-12-11: on Windows below build 22000, a stored `taskbar` keeps the tray indicators, and the General page selects the tray item. The stored value is not changed.

Example JSON (fragment of `settings.json`):

```json
{
  "interval_ms": 1000,
  "crisp_icon": false,
  "display_mode": "taskbar"
}
```

### Layout `style` member on Windows

Purpose: tells the shell which style to draw per slot.

Rule: when the OS is macOS, or the OS is Windows and `display_mode` is `taskbar`, `style` is the slot's `style_macos`; otherwise it is `style_windows`. The layout revision changes when `display_mode` changes.

Allowed `style_macos` values per module (from `catalog.rs`, mirrored in `Platform/WidgetStyles.h` and checked by `taskbar_styles_consistency.rs`):

| Module | Allowed | Default |
| --- | --- | --- |
| cpu, gpu | chart, bars, ring, glyph, text | chart |
| mem | chart, ring, glyph, text | chart |
| disk | read_write, ring, glyph, text | read_write |
| net | chart, text | chart |
| tmp | chart, ring, glyph, text | glyph |

Drawing aliases in the Windows widget, as macOS: `bars` and `columns` draw as the area chart; `read_write` draws as the mirrored chart.

Amendment 2026-12-11: on a build below 22000 with a stored `taskbar` value, the tray draws each macOS style name as the number style, because the tray has no chart styles. `bars` stays in the catalog list above. The Indicators list does not offer it, because it draws as the area chart, so the list offers `chart` only.

### `ProbeSnapshot` (shell internal)

Purpose: what the probe thread posts to the UI thread.

Attributes:
- `status`: `ok`, `no_taskbar`, `element_missing`, `timeout`, `com_error`.
  - Amendment 2026-12-11: the probe has no `taskbar_hidden` status. The host decides `taskbar_hidden` from the appbar auto-hide state and the taskbar window rectangle, and ignores probe failures while the taskbar is hidden (ADR 0020, amendment of 2026-12-11).
- `taskbarFrame`: rectangle in screen pixels, or empty.
- `taskList`: rectangle of the app button container, or empty.
  - Amended 2026-12-10: build 26300 exposes no task list container element; the app area is derived from the task buttons, see `## Spike results` in architecture.md.
- `tray`: rectangle of the tray container including the clock, or empty.
- `start`: rectangle of the Start button, or empty.
- `sequence`: increasing number, to drop stale snapshots.
- Amendment 2026-12-11: the snapshot also carries `startRect`, `appAreaRect` and `trayStartRect`, each a full rectangle in screen pixels, so that left and right taskbars work (`native/windows/Platform/TaskbarProbeModel.h`).
  - Amendment 2026-12-11: `tray` is the tray start only, carried as `trayStartRect`: the leftmost element with automation id `SystemTrayIcon`, by smallest x and then smallest y, whatever the tree order. The clock and the tray container are not read.

## Integration Contracts

### Widget drawing (parity with the macOS menu bar)

All sizes in DIP, equal to the macOS points. Height of an item: 18. Parts inside an item: 5 apart, measured on ink. Items: 14 apart. Snap: round(v*scale)/scale.

- Colors: ink and track from `tray-ink` and `tray-track` of the chosen token set; label = ink at 0.65; dim = ink at 0.5; label dim = ink at 0.35; accent = ink, or `status-warn` and `status-crit` for warning and critical when the indicator's alert color is on.
- Text stack: label 8 bold, tracking 0.6, upper case from the core; value 11 semibold, tabular digits; both right-aligned on ink in one column; column width = max(label, widest of 100%, 100°, 999K/M/G, 999k/m/g/t); a value wider than its column scales down to 70%, then clips. Value in accent for warning and critical.
- Glyph: value 13 medium, centered vertically, right-aligned, accent for warning and critical; glyph 16x16 at y 1 (from the top: 1), stroke 1, butt caps, miter joins, ink (dim when unavailable). Module to glyph: cpu, gpu, memory, disk, network, sensors (tmp).
- Ring: box 16, center (x+8, 9), radius 6, stroke 2, butt; track circle in track color; arc from 12 o'clock clockwise, sweep 2*pi*q/64, accent; value stays ink.
- Area chart: box 32x16 at y 1, corner radius 2; track fill; 30 points, x_i = snap(x0 + 32*i/29), height_i = max(1, snap(q_i/64*14)); closed to the bottom; fill accent at full alpha, clipped to the box.
- Mirrored chart: same box; axis 1 thick at y 9 in dim; half height 7; bar_i = max(1/scale, snap(q_i/64*7)), zero draws nothing; series 1 above in ink, series 2 below in dim. Disk: 1 = write, 2 = read. Network: 1 = upload, 2 = download.
- Fused network: when both `net.up` and `net.down` are visible, one item takes the position of the first of them; two rows: upload above with an up arrow 6 and value 10 semibold, download below with a down arrow; then the mirrored chart unless the style is `text`. A side with no reading shows the en dash in the color of the worse of the two sides, and its series is zero.
- No reading or unavailable: value text is the en dash (U+2013); value dim; label label-dim; arrow and glyph dim; ring, area and mirrored show only the track; mirrored shows no axis.
- Quantization: q = round(v*64) limited to 0..64; NaN and infinity give 0.
- Network scale: fused = max(upload max, download max, 8192 B/s); single = max(series max, 8192 B/s).
- Disk mirrored data: core history `disk.<vol>.read` and `disk.<vol>.write`, range 60 s, 30 bars, one query per 2 s bucket; common scale = max(largest finite value, 1 MiB/s); normalized and limited to 0..1; NaN gives 0; error gives no data.

### Single application icon

- One tray icon with a fixed GUID distinct from the indicator GUIDs, image `IDI_APP`, tooltip "Vitalis".
- Left click and right click open the existing tray context menu.
- Shown only in taskbar mode, while the widget is unavailable or while zero items fit; never while the widget is hidden for fullscreen.
- Amendment 2026-12-11: the icon also shows in the `starting` phase, which the code does on purpose. Below build 22000 the tray indicators stay in place (see the `display_mode` amendment).

## State Transitions

Mode:

```
tray --[settings display_mode=taskbar, build >= 22000]--> taskbar.starting
tray --[settings display_mode=taskbar, build < 22000]--> tray (Settings shows the option disabled)
taskbar.* --[settings display_mode=tray]--> tray (widget, hooks, appbar and probe thread released)
```

Widget, inside taskbar mode:

```
starting --[taskbar rect read and probe ok]--> shown
starting --[probe not ok for 3 s, or no taskbar rect]--> unavailable (application icon)
shown --[span fits fewer items]--> shown (items dropped from the end of the layout order)
shown --[span fits zero items]--> empty (application icon)
empty --[span fits one item for 1 s]--> shown
shown --[fullscreen on the widget's monitor]--> fullscreen_hidden (no drawing, no icon)
fullscreen_hidden --[fullscreen ends]--> shown
shown --[auto-hide hides the taskbar]--> taskbar_hidden (Path A: follows; Path B: slide and fade out)
taskbar_hidden --[taskbar shows]--> shown
any --[TaskbarCreated]--> starting
unavailable --[probe ok again]--> shown
```
