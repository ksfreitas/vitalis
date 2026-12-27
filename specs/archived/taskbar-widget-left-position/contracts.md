# Contracts: Taskbar mode as the Windows default and left position

## Data Models

### `settings.json`

| Member | Values | Default | Member absent in an existing file | Unknown value in a file | Unknown value in a patch |
| --- | --- | --- | --- | --- | --- |
| `display_mode` | `"tray"`, `"taskbar"` | `"taskbar"` (was `"tray"`) | `"tray"` | `"tray"` | refused, `invalid_value` |
| `taskbar_position` (new) | `"right"`, `"left"` | `"right"` | `"right"` | `"right"` | refused, `invalid_value` |

- `schema` stays 1. There is no migration, and no file is rewritten on load, except a corrupt `settings.json`, which is replaced as described below.
- No file: the defaults apply, so the mode is `"taskbar"` (D-001).
- Corrupt file: it is moved aside, and the defaults apply with `display_mode` `"tray"`, written to `settings.json` so that later loads also give `"tray"` (FR-005). Unreadable file: the defaults apply, except `display_mode`, which is `"tray"` while the file cannot be read (FR-005).
- A patch with `"display_mode": null` or `"taskbar_position": null` gives the default of the table, not the value of an absent member.
- Both members exist on both systems. macOS accepts and keeps them and does not use them.
- `taskbar_position` keeps the user's choice. The side in effect is a rule of the Windows shell (below) and is never written.

```json
{ "schema": 1, "display_mode": "taskbar", "taskbar_position": "left" }
```

The C ABI structs, functions and layout JSON do not change. The options of `vt_create` gain the optional `taskbar_supported` (default `true`): with `false` on Windows, the layout keeps the tray styles.

### `ProbeSnapshot` (probe thread to UI thread)

New fields; the others keep their meaning except as noted.

| Field | Type | Meaning |
| --- | --- | --- |
| `widgetsRect` | `ProbeRect` | The Widgets button in screen pixels. All zero when it is absent or not drawn (no width or no height) |
| `centered` | `bool` | The taskbar alignment read with this snapshot. True unless `TaskbarAl` is 0 |
| `appAreaRect` | `ProbeRect` | Changed: with no task button, it is the Start button alone. The Widgets button is no longer part of it |

Two snapshots are equal for placement only when these fields are equal too.

## Integration Contracts

### Windows taskbar values (read only)

`HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced`

| Value | Use |
| --- | --- |
| `TaskbarAl` (DWORD) | 0 is left-aligned. 1, any other value or a missing value is centered |
| `TaskbarDa` (DWORD) | Compared only, to notice that the Widgets button was turned on or off |

Vitalis never writes these values.

## Rules

### Side in effect

| Stored position | Alignment | Side in effect |
| --- | --- | --- |
| `right` | any | right |
| `left` | centered | left |
| `left` | left-aligned | right |

### Free span

Main axis: x on a top or bottom taskbar, y on a left or right one. The margin is 8 DIP.

| Side | Begin | End |
| --- | --- | --- |
| left | end of the Widgets button when it is drawn and ends at or before the start of the Start button; otherwise the begin of the taskbar. Plus the margin | begin of the Start button minus the margin |
| right | end of the app area plus the margin | begin of the Widgets button when it is drawn and lies between the app area and the tray start; otherwise the tray start. Minus the margin |

A span whose end would be below its begin is empty. An impossible input (the anchor before the begin of the taskbar, or the app area past the tray) gives an invalid span, as today. Both cases place no item.

### Placement in the span

Items keep the layout order from left to right (top to bottom). On the right side the last shown item ends at the span end. On the left side the first item starts at the span begin. The drop order, the 14 DIP gap and the restore delay of 1 s are the same.

### Position card in Settings

| Taskbar mode shown | Alignment | Card | Note under the card |
| --- | --- | --- | --- |
| no | any | disabled | hidden |
| yes | left-aligned | disabled | shown |
| yes | centered | enabled | hidden |

"Taskbar mode shown" means that the mode is stored and Windows supports it. The box always shows the stored position.

## State Transitions

- [left in effect] --[alignment becomes left]--> [right in effect]; the stored value stays `left`.
- [right in effect, `left` stored] --[alignment becomes centered]--> [left in effect].
- [taskbar mode requested] --[widget cannot be created, 3 retries used]--> [tray icons shown]; the stored mode stays `taskbar`, and the next start of Vitalis tries again.
