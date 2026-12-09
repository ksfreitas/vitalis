# ADR-0014: Draw the macOS menu bar items into a layer

**Status:** Accepted
**Date:** 2026-12-08
**Feature:** vitalis-system-monitor
**Spec:** [Archived spec](../specs/archived/vitalis-system-monitor/spec.md)
**Spec:** [Archived plan](../specs/archived/optimize-macos-menu-bar-cpu/plan.md)
**Related:** [ADR 0011](0011-vitalis-system-monitor.md) (lightness first), [ADR 0007](0007-macos-private-sensor-apis.md) (the HID temperature services that the die temperature reads; this decision adds none)

## Context

The owner reported that the macOS app uses far more CPU than the Windows tray app while its menu bar items update every second. The Windows tray app stays near 1%: 1.42% of one core with six indicators at a 1 s tick (`specs/archived/vitalis-system-monitor/validation/resource-baseline.md`, table 1). The owner's rule is lightness first: minimum CPU and memory come before convenience (ADR 0011). The goal is 1% of one core or less with seven indicators (the two network ones share one item) at a 1 s interval, without losing anything the menu bar shows. The working plan is `specs/archived/optimize-macos-menu-bar-cpu/plan.md`.

**What was measured** (2026-12-08, the owner's Mac, Apple Silicon, macOS 27.2.1, two displays). The figures are in the validation records, not repeated here:

- The profile of the running app, the owner's build with seven indicators: `specs/archived/vitalis-system-monitor/validation/runs/menubar-cpu-macos-2026-12-08-prototype.md`, section "Profile of the running app". It shows where each tick goes: AppKit's template drawing and replicant snapshot of each changed image, the Core Animation commit, and the die temperature read (`hid_temps::read_where`).
- A throwaway prototype of the ways to draw an item: the same file, section "Prototype".
- The before runs of the app: `specs/archived/vitalis-system-monitor/validation/runs/menubar-cpu-macos-2026-12-08-before.md` and `specs/archived/vitalis-system-monitor/validation/runs/menubar-cpu-macos-2026-12-08-before-2.md`.

**Why the cost is there.** Every `button.image` assignment on an `NSStatusBarButton` makes AppKit redraw the button cell with the template effects, snapshot the item for the replicant on every display and commit a Core Animation transaction. Chart-style items change on almost every tick, because the chart scrolls, so the change detection in `StatusItemController.apply(frame:)` and `MenuBarRenderer.apply(_:on:)` cannot skip them. The code already skips unchanged items well. The cost is the AppKit path of each image that does change.

## Decision

The owner decided this on 2026-12-08.

1. **Layer, not image.** Each menu bar item is drawn into a `CALayer` that is a sublayer of its `NSStatusBarButton`, and the layer's `contents` is a `CGImage`. `button.image` is never assigned on the tick path. The one exception is a one-time probe with a transparent 10 pt image, which measures the padding AppKit gives an image-only button. Implicit animations are off for the content layer.
2. **Ink from the menu bar.** Every item, normal or alert, is drawn with the `tray-ink` palette of its button's effective appearance, the palette that the colored items already use. With the alert color option on, the warning and critical states keep their state colors. No item is a template image.
3. **One scale.** Each item is drawn once, at the backing scale of its button. When that scale changes, for example when the item moves to a display with another scale, the item is drawn again.
4. **Disk history cadence.** The disk chart's history is queried at most once per 2 s bar of the chart (a 60 s range with 30 bars). The saving applies when the tick is shorter than a bar: with the popover open (it forces 1 s) or with a 1 s interval. At the 3 s default every tick falls in a new bar, so every tick asks again.
5. **Die temperature cadence.** While neither the Temperature panel nor the CPU panel is open, the die temperature reads only the three hottest sensor names per tick. A full pass over all chosen names runs at least every 30 s after each name's last visit. It also runs at once when a name is unchecked or a rejected name is due for a retry. While either panel is open, every tick is a full pass.

This changes the macOS rule in `design/vitalis-design-system/README.md`, "Cor do ícone: imagem template, tingida pelo sistema." (icon color: template image, tinted by the system). The rule now reads "Cor do ícone: `tray-ink`, pela aparência da barra de menus; o app desenha o item numa camada (ADR 0014)." The component file `design/vitalis-design-system/components/MenuBarItems/` states the same rule. Windows is unchanged.

## Measurements

Prototype (record: `specs/archived/vitalis-system-monitor/validation/runs/menubar-cpu-macos-2026-12-08-prototype.md`, section "Prototype"). Seven items, one update per second, app CPU per 30 s. One Mac, one run per variant (two for the template variant):

| Variant | App CPU per 30 s | % of one core |
|---|---|---|
| idle (images set once) | 40 ms | 0.13% |
| `button.image`, template, 1x + 2x bitmaps (what the app does now) | 1260 ms / 1500 ms (two runs) | 4.2 to 5.0% |
| `button.image`, not template | 1290 ms | 4.3% |
| `CALayer.contents` on a sublayer of the button | **50 ms** | **0.17%** |
| `CALayer.contents` plus `button.needsDisplay = true` | 980 ms | 3.3% |
| one fused item with all seven charts | 440 ms | 1.5% |

With `CALayer.contents`, AppKit makes no replicant snapshot and draws no button cell.

The owner checked by eye that the seven layer-drawn items update every second on both displays. That check used the prototype in `/tmp/vitalis-spike`, not the app. The checks of the app are in `specs/archived/vitalis-system-monitor/validation/macos-checklist.md`, and they are Not run.

Before, the app of this repository at commit d2a44cb plus uncommitted work, measured with `tools/tests/measure-menubar-cpu.sh` at a 1 s interval with seven indicators (Mac17,12, Apple M5 Pro, macOS 27.2.1, two displays):

- `specs/archived/vitalis-system-monitor/validation/runs/menubar-cpu-macos-2026-12-08-before.md`: 2.85% of one core.
- `specs/archived/vitalis-system-monitor/validation/runs/menubar-cpu-macos-2026-12-08-before-2.md`: 3.05% of one core.

After, the layer presentation with seven indicators (the two network ones share one item):

- At 1 s: 0.62% of one core, down from 2.85% and 3.05% in the before runs above (130 ms of CPU time in the measured window; `specs/archived/vitalis-system-monitor/validation/runs/menubar-cpu-macos-2026-12-08-after.md`).
- At the 3 s default: 0.25% of one core (50 ms of CPU time in the measured window; `specs/archived/vitalis-system-monitor/validation/runs/menubar-cpu-macos-2026-12-08-after-3s.md`). No before run exists at 3 s, so no comparison is made.
- Method: `tools/tests/measure-menubar-cpu.sh` and the seeded configuration, one run each, on one Mac, with a 10 s warm-up and a 20 s measured window. The `ps` TIME has a 10 ms resolution, so each result carries about 0.1 percentage point of error. The before runs divided the CPU time by the nominal 20 s window; the after runs divide by the elapsed seconds the script prints (21 s for the 1 s run: 0.65% over the nominal 20 s, 0.62% over 21 s). The difference is inside the stated error. The owner's own Vitalis instance was running during the runs, as the script header allows.
- The goal in Context (at most 1% of one core at a 1 s interval, with seven indicators) is met by this run (one run, one Mac).
- The golden images were regenerated and reviewed by eye. Only the ink color changed: white on the dark menu bar, black on the light one.

## Alternatives Considered

- **Template images with fewer assignments.** Not chosen. The charts change on almost every tick, so fewer assignments still leave about 4% of one core. The template rows of the table above are 4.2 to 5.0%.
- **One fused item.** Not chosen. It costs 1.5% of one core in the prototype, against 0.17% for the layer. It also changes the product, because the seven items become one.
- **`CALayer.contents` with `button.needsDisplay`.** Not chosen. It costs 3.3% of one core in the prototype.

## Consequences

- **Template effects are gone.** AppKit no longer applies its template effects to the items. They no longer follow the system's dimming of an inactive display's menu bar, and no system tinting applies to them. They keep the `tray-ink` color of their menu bar.
- **A second display can show the other menu bar's ink.** The replicant on a second display shows the ink chosen from the source button's appearance. With two displays whose menu bars differ in appearance (one light, one dark wallpaper), one display can show an item with the other display's ink. Colored items already behaved this way before this decision.
- **Temperature reads are narrower.** While no panel lists the zones, the temperature item follows the hottest of the three names read on that tick. A zone outside the three hottest that heats up is seen within 30 s at most, or at once while the Temperature or CPU panel is open.
- **Disk history on failure.** A failed disk history query leaves the chart empty until the next query: the next bar, or the next tick when the tick is longer than a bar.
- **Hands-on checks.** The layer presentation is not verified on hardware yet. The nine checks of the section "Menu bar layer presentation (ADR 0014)" in `specs/archived/vitalis-system-monitor/validation/macos-checklist.md` are Not run, and they stay so until the owner runs them on the Mac.
- **Windows is unchanged.** Its tray icons already use `tray-ink`, chosen by the taskbar theme.

## Non-Obvious Constraints

- **The probe image.** The one-time 10 pt transparent image that measures the padding of an image-only button is the only image ever assigned to a button. It is cleared (`button.image = nil`) at once, right after the inset is read.
- **The sublayer.** The content layer is a sublayer of the button, so AppKit never snapshots the item for the replicant and never draws the button cell. Setting `button.needsDisplay` on top of the layer is not needed and costs more (prototype record).
- **The item length.** The status item's length is the shown width plus the chrome inset measured by the probe. The width comes from the renderer, because `button.image` stays nil.
- **The cache key.** The key of a drawn image includes the backing scale and the appearance (`dark`) of the button. A change of either draws the item again. A change of the backing scale calls `redrawAll()`.
- **The first Temperature refresh.** The first Temperature panel refresh after the panel opens lists only the hottest zones, because the sample it reads is the previous tick's, which was hottest-only. The next tick gives the full list (`crates/vitalis-core/src/panel.rs`).
- **A failed hottest read.** A failed read of a hottest name keeps its previous reading only to rank the names for the next pass. The hottest value is the maximum of the fresh readings of that pass, never of a stale value.
- **The measurement interval.** `tools/tests/measure-menubar-cpu.sh` defaults to a 1 s interval, while the app's default is 3 s (`crates/vitalis-core/src/settings.rs`). A run at 3 s is kept for the record, not as the script default.

## Amendment 2026-12-08: the copy on another display

- **Finding.** With two displays that have a separate menu bar each, the items on the menu bar of the display without focus stopped updating. AppKit keeps a copy of each item there and refreshes it only when the button is displayed again, which a change of the layer contents does not do. The owner reported it on the Mac with the Dell display and the built-in display.
- **Decision.** When more than one display is attached and the displays have separate spaces (`NSScreen.screensHaveSeparateSpaces`), the renderer marks the button as needing display after the contents of its layer changed (`button.needsDisplay = true`). With a single display, or displays that span, nothing changes: the layer alone is cheaper (no copy exists).
- **Cost.** The prototype measured 3.3% of one core for `CALayer.contents` plus `needsDisplay` with seven items changing every second, against 0.17% for the layer alone. Only an item whose pixels changed requests the display. With the app on the two displays of the owner's Mac (the display request on), `tools/tests/measure-menubar-cpu.sh` measured 2.15% of one core at a 1 s interval ([run](../specs/archived/vitalis-system-monitor/validation/runs/menubar-cpu-macos-2026-12-08-after-replica.md)) and 0.75% at the 3 s default ([run](../specs/archived/vitalis-system-monitor/validation/runs/menubar-cpu-macos-2026-12-08-after-replica-3s.md)), against 0.62% and 0.25% without the display request (the "After" runs above). One run each, an error of about 0.1 percentage point. The 3 s default stays under 1%.
- **Superseded text.** The alternative "`CALayer.contents` with `button.needsDisplay`" above and the constraint "The sublayer" are valid for one display only. On two displays with separate menu bars the display is requested.

## Amendment (2026-12-09): design package README and components removed

The design package README and the component file `components/MenuBarItems/`, which the paragraph after the Decision list cites, were removed from `design/vitalis-design-system/` on 2026-12-09 (see the amendment of ADR 0011). They remain readable in the git history. The decision here is unchanged.
