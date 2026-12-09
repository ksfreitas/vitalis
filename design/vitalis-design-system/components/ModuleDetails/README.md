Detail panels for CPU, memory, disk and network: header with value, history with an interval selector, secondary numbers and the processes that use the resource the most.

The consumer provides the series per interval, the current values and the process list; the window is native.

- Intervals: 1 hour, 6 hours, 12 hours (default), 24 hours and 7 days, in a native selector.
- CPU and memory use stacked bars; disk and network use mirrored bars (read and received above the line, write and sent below it).
- Hovering over the chart shows the moment and the value of each series as text; outside it, the peak of the period appears.
- Each series has a legend with its name; the color is never the only cue.
- Do not use more than three series per chart.
- The number of listed processes is a setting (on Windows, default 4, from 1 to 50). Rows without a known rate go to the end of the list and show a dash (—) in place of the rate.
- In the CPU panel, the temperature is a row of the numbers card, not part of the subtitle.
- In the temperature panel, the zones are listed from hottest to coolest; when the system reports it, the raw sensor name appears as secondary text.
- The main value of the Network panel is the sum of download and upload, in the unit of the network indicator (decimal bit/s by default).
