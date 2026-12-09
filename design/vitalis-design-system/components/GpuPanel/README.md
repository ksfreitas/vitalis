Single popup for all the system's GPUs (integrated, dedicated, external): common history, side-by-side comparison and processes with the GPU of each one.

The consumer provides the GPU list (short name, kind, usage, video memory, temperature, clock, power, fan), the series per interval and the processes with the GPU index. The window is native.

- Always a single popup, with 1 to 4 GPUs. Never one popup per GPU.
- Each GPU has a fixed series color (`series-d`, `series-a`, `series-c`, `series-f`) and the name `GPU 0`, `GPU 1`… with the kind below it; the color is never the only cue.
- The header shows the highest usage among the GPUs and which GPU it is.
- On the Windows tray, the default is a `GPU` icon with the highest usage; the "One icon per GPU" option shows `GPU0`, `GPU1`… Either of them opens the same popup.
- History as overlapping lines with a light fill, a 0 to 100% axis and a guide line at 50%; each GPU's value at that moment appears as text on hover.
- A missing value (integrated GPU without a fan) appears as `—`.
