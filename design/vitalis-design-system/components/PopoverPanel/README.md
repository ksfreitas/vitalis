Graphic content of a module panel: header, rings, history chart and process list, over `surface`.

The consumer provides the frame (flyout on Windows, popover on Mac), the data and the theme. The panel draws only the content.

- Cards in `surface-raised` with `radius-md` and `space-3` padding; `space-2` between cards.
- Values in `metric-hero` or `metric-value`; labels in `caption`; tabular numbers.
- The `metric-hero` value uses the state color: `ink` when normal, `status-warn` at warning, `status-crit` at critical; unavailable is faded. There is no state line under the value: the state word goes in the screen reader output (the header name) and in the tray tooltip.
- Series in the order of `series-a`; same metric, same series in every panel.
- Charts have an `aria-label` describing the time window.
- Do not draw a title bar, window buttons or a shadow: these belong to the system.
- The panel body scrolls with the system scroll bar when it is taller than the available area.
- The disk panel shows three volumes at a time and scrolls through the rest.
