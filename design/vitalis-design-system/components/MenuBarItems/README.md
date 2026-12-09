Mac menu bar items, with no width limit: glyph and value, stacked label with chart, ring, text, and network up and down.

The consumer provides the active modules, the format chosen for each one, the values and the latest samples. The art is drawn by the app in the `tray-ink` color of the menu bar appearance (ADR 0014); macOS does not tint it.

- Formats per module: glyph + value, label + chart, ring + value, text only; the disk draws the mirrored chart of writing (above) and reading (below); the network, when upload and download are both visible, is a single two-line item with a mirrored chart. Every chart has the same width (32 pt) and the same resolution (30 points); in the text style there is no chart and no space reserved for it.
- The stacked label uses 8 px in uppercase and the value 11 px; never use more than two lines.
- State color (`status-warn`, `status-crit`) only on the fill; the value stays as text.
- 14 px of space between items; the usable height is `icon-menubar` (18 px).
- Do not imitate the appearance of the macOS items themselves or of other monitors.
