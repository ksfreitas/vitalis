Module glyphs for the Windows tray and the Mac menu bar, on a 16 px grid, single ink.

The consumer provides the bar theme (light or dark) and chooses the glyph; the ink comes from `tray-ink`.

- Use one glyph per module: processor, graphics card, memory, disk, network, sensors, battery, fans, power, clock, weather.
- Draw new glyphs on half-pixel coordinates for 1 px strokes and on whole pixels for fills.
- Check each glyph at 16 px over light and dark `taskbar`, and enlarged with its grid.
- Do not stretch bitmaps to 125% or 150%: rasterize from the SVG and retouch the pixels.
- Do not add color, gradient or shadow to the glyph.
