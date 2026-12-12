# Rendering parity: taskbar widget against the macOS goldens

- Machine: KSDESK
- Windows build: 10.0.26300
- Date: 2026-12-11
- Tester: the implementing session (visual comparison of the rendered PNGs; no hardware capture of the widget on the taskbar)

What was compared: the 70 widget goldens of `native/windows/Tests/golden/widget/` (rendered offscreen by `WidgetRenderer` with Direct2D and DirectWrite, Segoe UI Variable Text) against the macOS goldens `native/macos/Tests/golden/normal-dark@2x.png` and `chart-items-dark@2x.png`. The Windows goldens were enlarged 4 times with nearest-neighbor scaling on a taskbar-like background (light 243, dark 32) and viewed side by side with the macOS images.

This record covers the drawing only. It says nothing about the widget on the real taskbar. The placement, z-order, auto-hide and fullscreen checks are not recorded yet (T069, T073, T077, T078; Not verified).

| Item | Result | Notes |
|------|--------|-------|
| Text stack (label above value, right-aligned in one column) | Pass | Same structure as the macOS `CPU 53%` item. |
| Glyph item (value, then 16x16 glyph) | Pass | The six glyph paths are the same vector paths as the macOS file; the cpu glyph was checked by eye. |
| Ring (track, arc from 12 o'clock, clockwise) | Pass | Same geometry; the sweep follows the last sample of the series in the fixture, not the printed value. |
| Area chart (rounded track, filled area) | Pass | Same look as `chart-items`: filled area on a rounded track. |
| Mirrored disk chart (read above, write below, center line) | Pass | Same look as the macOS `SSD` item. |
| Fused network item (up and down rows, arrows, mirrored chart) | Pass | Arrows are drawn at the left and the values right-aligned, as on macOS. |
| Single network item (`DN` with the area chart) | Pass | Matches the macOS `DWN` item apart from the label text. |
| Unavailable state (en dash, dim label, track only) | Pass | Charts show only the track and the mirrored chart shows no axis, as the contract says. |
| Warning and critical colors | Pass | The value and the chart take the warning or critical color; the palette differs from the macOS one on purpose (taskbar ink, WCAG choice). |
| Light and dark theme | Pass | Dark ink on the light theme, white ink on the dark theme. |
| 150% scale | Pass | One set (every style, normal state, both themes) is rendered; the image size equals the measure times the scale. |
| Font metrics | Fail | Accepted. Segoe UI Variable Text has other digit widths and a taller x-height than SF Pro, so the column widths and the baselines differ by a pixel or two. This is the expected font difference, not a drawing error. |
| Pixel-exact match with the macOS PNGs | Not verified | Not a goal: the fonts differ. The Windows goldens are the Windows reference, accepted on this machine. |

Open point: with the accent color on the taskbar and a light accent such as #FFB900, the warning color on the dark token set has about 2.8 to 1 contrast against the accent (hand computed in the palette work). The contrast design decision is recorded in `hands-on.md` under SC-004, as Not verified.

The goldens were accepted on 2026-12-11 with `tests.exe --update-golden widget_renderer_golden`, and `tests.exe widget_renderer` then passes (74 tests).
