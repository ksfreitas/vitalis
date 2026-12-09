How the tray icon is drawn at each Windows scale: the pixel master at 16 px and the smoothed vector from 20 px up, each one at the exact pixel size; and the error to avoid (stretched bitmap).

The consumer provides the DPI of the taskbar's monitor and redraws when it or the theme changes.

- Ask the system for the real size of the small icon for the DPI and draw exactly at it.
- Text in shades of gray, whole sizes and baselines, tabular numbers.
- Never reuse the bitmap of one scale at another.
