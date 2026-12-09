The dynamic icons of the Windows tray: component label on top and value below, in the number, bar and columns styles.

The consumer provides the component, the value (percentage, or rate with the unit letter for network), the bar theme, the real size in pixels and, for `columns`, the last five samples. Each update generates a new bitmap; do not animate.

- Labels: `CPU`, `GPU`, `MEM`, `SSD`, `TMP`; network `↓DN`/`↑UP` with the value and the unit together (`25K`).
- At a real 16 px use the pixel master; above that, the vector with smoothing (see `WindowsRendering`).
- State color only on the number or the fill: `status-warn` from 70, `status-crit` from 90; the adjustment can be turned off.
- Do not put two values in one icon.
