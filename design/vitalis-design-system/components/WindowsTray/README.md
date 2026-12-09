The indicator strip beside the Windows clock: one square icon per module, with the component label on top and a large number below, from 100% to 200%.

The consumer provides the taskbar theme, the screen scale, the active modules with their value, and the tooltip text of each icon. The system draws the taskbar, the clock and its own icons.

- Default order: CPU, GPU, MEM, SSD, ↓DN, ↑UP, TMP. The user reorders them and turns them off in Settings.
- Download and upload are separate icons.
- The icon is drawn at the real pixel size of the scale (16, 20, 24, 32, 48), never stretched.
- The tooltip carries the component name, the value with the unit (binary; the network rate in bit/s is decimal, see ADR 0015) and the state as a word.
- On Windows 11 the icon can go to the hidden icons menu: tell the user to pin it.
