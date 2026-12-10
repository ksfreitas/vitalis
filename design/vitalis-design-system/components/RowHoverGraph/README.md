Floating sub-graph: when the pointer hovers over a row, or the row gets keyboard focus, the row's history opens beside the panel. It applies to every numeric row in any panel (Processor, Memory, Disk, Network, Graphics card, Temperature). It does not apply to the process rows, the per-core rings of the cores card, the text rows (the disk health, the link name and speed, and the memory type and size), the up time or the network "Today" totals. These rows have no chart. The GPU subtitle may still show the GPU clock: moving the clock out of the header applies to the CPU only. The panel itself does not change: it is what is already implemented.

The consumer supplies, for each row, the name, the optional subtitle, the current value with its unit and the samples for each range. The sub-graph window is a system window: on Windows, a borderless window that is always on top; on the Mac, an `NSPanel` that does not take focus.

**Sub-graph**

- Same look as the History card of the panel, at a smaller size: a header with the row name and the current value in bold, range buttons (1 hour, 6 hours, 12 hours, 24 hours, 7 days), a legend with the series color, bars, an axis "… ago / now", and "Period peak" in mono, plus Minimum and Average.
- Starts on the range selected in the panel until a range is picked in a sub-graph. After that, every sub-graph starts on the range picked last, until the app restarts. Changing the range in the sub-graph does not change the range of the panel.
- The bar color is the row's series color (for example User `series-a`, System `series-b`, Fans `series-a`, Power `series-c`); rows without a series use the panel color.
- Hovering over a bar highlights its column and replaces the peak text with the time and value of that bar.

**Behavior**

- Opens to the left of the panel, centered on the row, always on screen (if there is no room on the left, it opens on the right).
- The active row is highlighted and shows a small chart icon to the right of its value, which shows that there is history.
- Stays open while the pointer is on the row or on the sub-graph; closes 200 ms after the pointer leaves both. Only one sub-graph at a time.
- Process rows have no sub-graph: they are not highlighted, show no icon and do not take focus for it.
