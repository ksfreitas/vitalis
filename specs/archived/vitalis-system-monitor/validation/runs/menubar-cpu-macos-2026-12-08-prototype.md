# Menu bar CPU: profile and prototype, 2026-12-08

- Machine: Mac17,12, Apple M5 Pro, macOS 27.2.1
- Displays: two, Dell S3225QC (main) and the built-in display
- Scope: the macOS menu bar items. The results are indicative: one Mac, one run per variant (two for the template variant).

## Profile of the running app

The app was the owner's running build, `build/macos/Vitalis.app`, with these settings:

- `update_interval_s` 3;
- seven visible items: `cpu` chart, `gpu` bars, `mem` ring, `disk:0` ring, `net.down` and `net.up` chart (one fused item), `tmp` text;
- latency on.

Method: `top -l 12 -s 1`, `ps -o time=` over 31 s, and `sample <pid> 10`.

Results:

- `top` showed bursts of 3.4 to 4.9% on each tick and about 0 between ticks.
- `ps` showed 490 ms of CPU time over 31 s, about 40 to 50 ms per tick.
- The `sample` of 10 s (about 200 ms busy on the main thread):
  - about 90 ms in AppKit: `-[NSStatusItem _updateReplicants]` -> `_redrawReplicantSnapshot:sourceView:` -> `NSStatusBarButtonCell drawWithFrame:` -> `NSAppearanceContentStyle drawStylizedImage:` / `CGContextClipToMask` (the template tinting of each image, for the source view and for the replicant on each display);
  - about 80 ms in `CA::Transaction::commit` and `NSStatusItemScene updateSettings:`;
  - 42 ms in `AppDelegate.tick()`, of which 31 ms in `hid_temps::read_where` (14 `IOHIDServiceClientCopyEvent` calls per tick);
  - image drawing (`MenuBarDrawing.makeImage`) in a few samples.

## Prototype

A throwaway AppKit program, not kept in the repository. It has seven status items, 30-sample area charts and one update per second. For each variant it runs a 12 s warm-up, then reads the app CPU time over 30 s with `ps -o time=`. Each variant ran once; the `template` variant ran twice.

App CPU per 30 s:

| Variant | App CPU per 30 s | % of one core |
|---|---|---|
| idle (images set once) | 40 ms | 0.13% |
| `button.image`, template, 1x + 2x bitmaps | 1260 ms and 1500 ms (two runs) | 4.2% and 5.0% |
| `button.image`, not template | 1290 ms | 4.3% |
| `CALayer.contents` on a sublayer of the button | 50 ms | 0.17% |
| `CALayer.contents` plus `button.needsDisplay = true` | 980 ms | 3.3% |
| one fused item with the seven charts | 440 ms | 1.5% |

WindowServer CPU in the same windows, per 30 s: idle 6000 ms; template 7050 ms; not template 5830 ms; layer 5880 ms; layer plus `needsDisplay` 11510 ms; fused 13840 ms. These include the whole system's activity. No conclusion is drawn from them.

Owner's observation: with the layer variant running, the seven items updated every second on both displays (by eye, 2026-12-08).

## Before runs of the app

Both runs use `tools/tests/measure-menubar-cpu.sh` with the same settings: 1 s interval, seven indicators, latency off, 10 s warm-up and 20 s window.

- [menubar-cpu-macos-2026-12-08-before.md](menubar-cpu-macos-2026-12-08-before.md): 2.85% of one core.
- [menubar-cpu-macos-2026-12-08-before-2.md](menubar-cpu-macos-2026-12-08-before-2.md): 3.05% of one core.

## Notes

- The profile (`update_interval_s` 3, latency on) and the before runs (1 s, latency off) differ in settings, so their values are not comparable.
- These are measurements on one Mac. They do not verify the layer presentation on hardware. That check is in `macos-checklist.md` and is Not run.
