# Chore: Optimize the CPU cost of the macOS menu bar

**Status:** Archived 2026-12-08. Decision record: [ADR 0014](../../../adr/0014-macos-menu-bar-layer-presentation.md). Implemented in commit d74d5e7; measured on one Mac (run files in [validation/runs](../vitalis-system-monitor/validation/runs/)), not a Pass record. The hands-on checks of the layer presentation in [macos-checklist.md](../vitalis-system-monitor/validation/macos-checklist.md), section "Menu bar layer presentation (ADR 0014)", are done and recorded as Pass.

## Chore Description

The macOS app uses far more CPU than the Windows tray app while its menu bar items update every second. The Windows tray app stays near 1% (1.42% of one core with six indicators at a 1 s tick, `specs/archived/vitalis-system-monitor/validation/resource-baseline.md`, table 1). The goal is to cut the macOS cost drastically, to 1% of one core or less with seven indicators (the two network ones share one item) at a 1 s interval, without losing what the menu bar shows.

### What was measured (2026-12-08, the owner's Mac: Apple Silicon, macOS 27.2.1, two displays: Dell S3225QC main and the built-in display)

The profile of the running app and the prototype are in `specs/archived/vitalis-system-monitor/validation/runs/menubar-cpu-macos-2026-12-08-prototype.md`, with the method and the results. The before runs of the app are in `specs/archived/vitalis-system-monitor/validation/runs/menubar-cpu-macos-2026-12-08-before.md` and `specs/archived/vitalis-system-monitor/validation/runs/menubar-cpu-macos-2026-12-08-before-2.md`. The largest parts of the busy time are AppKit's template drawing of each changed image, the Core Animation commit and the die temperature read. The prototype puts the layer variant far below a template image, and the owner checked by eye that the seven layer-drawn items update every second on **both** displays. The results are indicative: one Mac, one run per variant.

### Why the cost is there

Every `button.image` assignment on an `NSStatusBarButton` makes AppKit redraw the button cell with the template effects, snapshot the item for the replicant on every display and commit a Core Animation transaction. Chart-style items change on almost every tick (the chart scrolls), so the change detection in `StatusItemController.apply(frame:)` and `MenuBarRenderer.apply(_:on:)` cannot skip them. The code already skips unchanged items well. What costs is the AppKit path of each image that does change.

### Decision (owner, 2026-12-08)

Draw each item into a `CALayer` that is a sublayer of the status button, and set `layer.contents` to a `CGImage` instead of assigning `button.image`. The image is no longer a template image tinted by the system. Every item, normal or alert, is drawn with the `tray-ink` token of the menu bar appearance (the palette the colored items already use). This changes the rule "Cor do ícone: imagem template, tingida pelo sistema" of `design/vitalis-design-system/README.md:80`. The change is recorded in a new ADR 0014 and in that README line, which mirrors the Windows rule ("`tray-ink`, pelo tema da barra de tarefas").

### Secondary reductions in the same chore

- Draw only the one scale the layer shows (one `CGContext` per drawn image instead of two).
- Query the disk-chart history at most once per history bucket (2 s). The saving applies when the tick is shorter than a bar (popover open at 1 s, or a 1 s interval); at the 3 s default every tick asks again.
- Read the die temperature from the three hottest sensor names per tick while no panel lists the zones, with a full pass every 30 s.

### Out of scope

- The popover cost while open (1 s tick, `panelDetails()` every tick). Listed in Notes for a later chore.
- Windows code. Nothing in `native/windows/` changes.
- Fusing all indicators into one item. That is a product change, and the layer approach is already about 9 times cheaper than fusion.

## Relevant Files

- `native/macos/Vitalis/MenuBarRenderer.swift`: the presenter. `image(for:dark:)` (lines 105-125, the LRU cache keyed by `CacheKey(spec, dark: spec.isColored ? dark : nil)`), `apply(_:on:)` (138-151, key check, `button.title`, `imagePosition`), `show(_:in:on:)` (155-164, the `button.image` assignment and the pixel signature), `observeAppearance` (168-181, colored items only), `isDark` (183-185), `signature(of:)` (187-201), the scale observer and `redrawAll()` (around lines 70-80 and 218-224), and the `drawCount` / `assignmentCount` test counters. This is where the layer replaces `button.image`.
- `native/macos/Vitalis/MenuBarRendererDrawing.swift`: `makeImage(spec:dark:)` (98-109, 1x and 2x `NSBitmapImageRep`, `isTemplate = !spec.isColored`), `makeRepresentation` (111-134), `scales = [1, 2]` (33), `Palette.template()` (61-71) and `Palette.colored(look:dark:)` (73-87). Here a single-scale `CGImage` path is added and every item uses the token palette.
- `native/macos/Vitalis/MenuBarRendererModel.swift`: `MenuBarItemSpec` (`isColored`, `hasHistory`, `look`, the fields of the key, lines 75-103 and 220-239). Read only, unless `isColored` stops being needed for the cache key.
- `native/macos/Vitalis/StatusItems.swift`: `StatusItemController.apply(frame:)` (314-345, the dirty gate and the forced redraw of disk and area charts), `makeEntry` (349-355), `render(_:)` (384-412) and `updateLength(of:)` (420-440, which reads `button.image` and `button.fittingSize`). The item length must come from the width the renderer shows, because `button.image` stays nil.
- `native/macos/Vitalis/DiskIOProvider.swift`: `tickBegan()` (69-71) clears the answer on every tick, so `load()` runs `historyQuery` (range 60 s, 30 bars, lines 33-35 and 86-104) on every tick while a disk chart is on the bar.
- `native/macos/Vitalis/AppDelegate.swift`: `tick()` (304-323) calls `diskIO.tickBegan()` (313) and `statusItems.apply(frame:)` (314). The call to `tickBegan` gains the monotonic time.
- `native/macos/Vitalis/CoreBridge.swift`: `tick(now:timeZone:)` (689-694), where the monotonic milliseconds of the tick come from. Read only.
- `crates/vitalis-sensors/src/macos/hid_temps.rs`: `Client::read` (231-273) reads every chosen name, and `read_where` (315-339) is the entry point. The per-tick read of only the hottest names goes here.
- `crates/vitalis-sensors/src/macos/thermal.rs`: `ThermalSampler::sample` (56-59), `is_cpu_die_sensor` (120-123), the zone merge and hottest (102-116, 143-155). It decides between a full pass and a hottest-only pass.
- `crates/vitalis-sensors/src/macos/mod.rs`: `MacSampler::sample` (THERMAL at 301-305; the panel flags in `wanted`). It tells the thermal sampler whether a panel that lists the zones is open (`SourceSet::FANS` for the Temperature panel, `SourceSet::CPU_DETAIL` for the CPU panel).
- `native/macos/Tests/MenuBarRendererTests.swift`: the tests that read `button.image` (lines 830, 978-990, 1007-1012, 1019-1041, 1063-1066, 1375-1377) and the draw and assignment counters (929-985). They move to the layer hook.
- `native/macos/Tests/StatusItemsTests.swift`: line 92 reads `button.image`.
- `native/macos/Tests/DiskIOProviderTests.swift`: the `queryCount` test (around line 173) gains the bucket cadence.
- `native/macos/Tests/golden/` and `tools/tests/test-menubar-renderer.sh`: the golden images of the renderer. The images that were templates (black) are now drawn with `tray-ink` for light and dark, so their goldens are regenerated with `UPDATE_GOLDEN=1` and reviewed by eye.
- `design/vitalis-design-system/README.md`: line 80, the macOS icon color rule (pt-BR text, the design package's language).
- `design/vitalis-design-system/` component files for `MenuBarItems`: search them for "template" and align any line that repeats the old rule.
- `specs/archived/vitalis-system-monitor/validation/resource-baseline.md`: the `### macOS` section (line 23, "Not measured yet") gets the before and after runs of this chore.
- `specs/archived/vitalis-system-monitor/validation/macos-checklist.md`: new hands-on items for the layer presentation, recorded as Pass.
- `CHANGELOG.md`: an entry under `## Unreleased`.
- `ARCHITECTURE.md`: only if it describes the menu bar image path. Search for `button.image`, "template" and "NSStatusItem", and align what it says.

### New Files

- `adr/0014-macos-menu-bar-layer-presentation.md`: the decision, the measurements of this chore (the prototype table and the profile), the trade-offs and the rejected options (template images with fewer updates, a single fused item).
- `tools/tests/measure-menubar-cpu.sh`: a short, repeatable CPU measurement of the built app with a fixed seven-item configuration (10 s warm-up, 20 s window).
- `specs/archived/vitalis-system-monitor/validation/runs/menubar-cpu-macos-2026-12-08-before.md` and `...-after.md`: the outputs of the measurement script. Use the date of the actual run in the file name.

## Step by Step Tasks

The owner's standing rules apply. Coding agents edit; the coordinator reviews every diff. While the owner is still sending requests, suites are not run, and the gates run once at the end (step 10). Each new test is written before the code it checks and is seen failing first (AGENTS.md); while suites are deferred, confirm the failure with a single filtered test run (`VITALIS_TEST_ONLY=...` or `cargo test <name>`), not the whole suite. Do not touch `native/macos/Vitalis/Settings/MenuBarPage.swift`: another session has uncommitted work there. Code comments and docs are en-US, except the design package, which is pt-BR. Export the toolchain first: `export PATH=/opt/homebrew/opt/rustup/bin:$PATH` and `export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer`.

### 1. Add the measurement script and record the "before" run

- Write `tools/tests/measure-menubar-cpu.sh` (POSIX `sh`, `set -eu`, in the style of `tools/tests/test-menubar-renderer.sh`). Usage: `tools/tests/measure-menubar-cpu.sh [--app <path to Vitalis.app>] [--interval <1-10>] [--warmup <s>] [--window <s>] [--max-percent <n>] [--output <file.md>]`. Defaults: `build/macos/Vitalis.app`, interval 1, warm-up 10, window 20, no limit, no file.
- It fails with a clear message when the app is missing ("run scripts/build-macos.sh first").
- It makes a temporary data folder (`mktemp -d`) and writes `settings.json` there with `schema` 1, `update_interval_s` set from `--interval`, `process_rows` 10, `start_at_login` false, `crisp_icon` false, `gpu_tray_mode` "busiest", `latency.enabled` false, `latency.target` "gateway", `fps.enabled` false, `disks` `[{"slot":0,"id":"","label":"SSD"}]`, and nine indicators in this order. Each one has `style_windows` "number" (`disk:0` "bar"), `alert_color` true and `keep_history_hidden` true:

  | id | visible | style_macos | warn | crit |
  |---|---|---|---|---|
  | `cpu` | true | `chart` | 70 | 90 |
  | `gpu` | true | `bars` | 70 | 90 |
  | `gtp` | false | `chart` | 80 | 90 |
  | `vram` | false | `chart` | 70 | 90 |
  | `mem` | true | `ring` | 70 | 90 |
  | `disk:0` | true | `ring` | 70 | 90 |
  | `net.down` | true | `chart` | null | null |
  | `net.up` | true | `chart` | null | null |
  | `tmp` | true | `text` | 80 | 95 |

  This is the owner's running configuration (seven visible indicators), with latency off and a 1 s interval.
- It starts the app with `VITALIS_DATA_DIR=<tmp>` and `VITALIS_NO_LOGIN_ITEM=1`, so the run never changes the owner's login item, and with `--exit-after <warmup + window + 5>`. It reads `ps -o time= -p <pid>` after the warm-up and again after the window. It handles both `M:SS.cc` and `H:MM:SS.cc` (10 ms resolution), waits for the exit and checks exit status 0.
- After the run it checks with `plutil -extract update_interval_s raw -o - <tmp>/settings.json` that the core kept the seeded interval. A reset to defaults would mean the seeded file was rejected, and then the script fails.
- It prints a Markdown block: date, `sysctl -n hw.model`, `sysctl -n machdep.cpu.brand_string`, `sw_vers -productVersion`, the number of online displays (`system_profiler SPDisplaysDataType | grep -c 'Online: Yes'`), the app path and its `CFBundleShortVersionString`, the settings used, the CPU ms in the window and the average % of one core (`cpu_ms / (window * 1000) * 100`, two decimals). It writes the block to `--output` when given. With `--max-percent` it exits 1 when the average is above the limit.
- It removes the temporary folder on exit (`trap`).
- Note in the script header that a running Vitalis instance does not disturb the measured process (the PID is the child's), but the owner may quit it for a cleaner run.
- Build the current code (`scripts/build-macos.sh`) and run the script once, before any other change: `tools/tests/measure-menubar-cpu.sh --output specs/archived/vitalis-system-monitor/validation/runs/menubar-cpu-macos-<date>-before.md`. The two before runs are in `validation/runs/menubar-cpu-macos-2026-12-08-before.md` and `validation/runs/menubar-cpu-macos-2026-12-08-before-2.md` (the second one re-runs the script on the saved before build). This is a measurement, not a test suite.

### 2. Single-scale `CGImage` drawing with the token palette (tests first)

In `MenuBarRendererDrawing.swift`:

- Add `static func makeCGImage(spec: MenuBarItemSpec, dark: Bool, scale: CGFloat) -> CGImage?`. It uses the same `measure(spec)` width and `draw(spec:palette:in:scale:)` as today, into one `CGContext` of `width * scale` by `height * scale`, sRGB, premultiplied last. Factor `makeRepresentation` so both paths share the context setup: anti-aliasing on, font smoothing off, `NSGraphicsContext` current.
- The palette for every item is `Palette.colored(look: spec.look, dark: dark)`, the `tray-ink` palette of the tokens, which keeps the alpha shares (`labelShare`, `labelDimAlpha`, `dim`). `Palette.template()` is removed when nothing uses it any more.
- Keep `makeImage(spec:dark:)` for the golden tests, built from `makeCGImage` at scales 1 and 2. It now always uses the token palette and sets `isTemplate = false`.
- Add the static `width(of spec:) -> CGFloat` (`max(1, ceil(measure(spec)))`) that the renderer uses for the item length.
- Tests first, in `MenuBarRendererTests.swift`:
  - `makeCGImage` at scale 2 has pixel size `width * 2` by `height * 2`;
  - a normal-look spec drawn with `dark: true` has light ink pixels and with `dark: false` dark ink pixels: compare the ink pixel with `VitalisTokens.dark.trayInk` and `VitalisTokens.light.trayInk`;
  - `makeImage(...).isTemplate == false`.
- Regenerate the goldens with `UPDATE_GOLDEN=1 tools/tests/test-menubar-renderer.sh` only after the renderer tests of step 3 are written. Open every changed golden PNG and check that only the ink color of the formerly-template images changed (no shape, width or alignment change). List the changed golden files in the final report.

### 3. Present each item through a layer (tests first)

In `MenuBarRenderer.swift`:

- The `Shown` record of a button gains `contentLayer: CALayer`. It is made at the first presentation: `button.wantsLayer = true`; a new `CALayer` with `contentsGravity = .resize`, `actions` set to `NSNull()` for `contents`, `bounds`, `position`, `frame` and `contentsScale` (no implicit animation), added with `button.layer?.addSublayer(contentLayer)`. `button.image` stays nil, `button.title` is set to `""` and `imagePosition` to `.imageOnly`, each only when it differs (as today).
- Scale: `let scale = button.window?.backingScaleFactor ?? NSScreen.main?.backingScaleFactor ?? 2`. The layer's `contentsScale = scale`.
- `image(for:dark:)` becomes `cgImage(for spec:, dark:, scale:) -> CGImage?`, with the same LRU cache (`cacheLimit` 64). `CacheKey` gains `scale` and always carries `dark`, because every image now depends on the appearance. Images with history stay uncached (`hasHistory`).
- `apply(_:on:)`: `dark = isDark(button.effectiveAppearance)` for every item. The key is `CacheKey(spec, dark, scale)`, and `guard key != entry.key` as today. Then `show`.
- `show`: compute the signature of the single `CGImage` (size and bytes, as `signature(of:)` does now for each representation). When it equals the shown signature, keep the layer as it is. Otherwise wrap the update in `CATransaction.begin()` / `setDisableActions(true)` / `commit()` and set `contentLayer.contents = cgImage` and `contentLayer.frame = CGRect(x: inset / 2, y: ((button.bounds.height - MenuBarDrawing.height) / 2).rounded(), width: width, height: MenuBarDrawing.height)`, where `inset` is the button chrome described below. Increment `assignmentCount` (it now counts content assignments) and keep `entry.shownWidth = width`.
- Layout: set `button.postsFrameChangedNotifications = true` and observe `NSView.frameDidChangeNotification` for the button in the `Shown` record. On a change, set the layer frame again (no redraw). Remove the observer with the record.
- Appearance: `observeAppearance` observes every item, not only colored ones, because every image now carries the ink of its appearance. The callback re-applies when the dark value differs from `entry.key?.dark`.
- Scale: the existing `NSWindow.didChangeBackingPropertiesNotification` observer still calls `redrawAll()`, which is now required: the key includes the scale, so the item is drawn again at the new scale. Fix the comment at that observer, which says every image carries 1x and 2x.
- Expose `func shownWidth(of button: NSStatusBarButton) -> CGFloat?` and, for tests, `func shownContents(of button: NSStatusBarButton) -> CGImage?` and `func contentLayer(of button: NSStatusBarButton) -> CALayer?`.
- Tests first: adapt every test that reads `button.image` (`MenuBarRendererTests.swift` lines listed in Relevant Files) to `shownContents(of:)`, `contentLayer(of:)` and `shownWidth(of:)`, keeping each test's intent. Add tests for these cases:
  - after `present`, `button.image == nil`, the layer is a sublayer of `button.layer` and its `contents` is set;
  - an unchanged spec assigns nothing (`assignmentCount` unchanged);
  - a chart whose pixels did not change assigns nothing;
  - a normal (formerly template) item is drawn again after an appearance change from aqua to darkAqua (`observesAppearance(of:)` is true for every item);
  - the layer frame is vertically centered in the button and as wide as `shownWidth`;
  - the layer's `actions["contents"]` is `NSNull`.

In `StatusItems.swift`:

- `updateLength(of:)` reads the width from the presenter (`MenuBarRenderer.shownWidth(of:)`, through the `StatusItemPresenter` protocol, with a default `nil` for the title presenter) instead of `button.image`.
- The chrome inset is measured once per entry, right after `makeEntry` creates the item and before any content: assign a transparent `NSImage(size: NSSize(width: 10, height: MenuBarDrawing.height))` to `button.image`, read `inset = max(0, button.fittingSize.width - 10)`, then set `button.image = nil`. This is the padding AppKit gives an image-only button, the value `chromeInset` measures today. The renderer gets the inset for the layer x offset (pass it through `present`, or let the controller set the layer x after `present`; pick one and keep it in one place).
- An item without a width (the title presenter) keeps `variableLength`, as today.
- Adapt `StatusItemsTests.swift:92`. Add a test that the item length equals the shown width plus the measured inset, and that the length is not set again when the width is unchanged.

### 4. Query the disk-chart history once per bucket (tests first)

- `DiskIOProvider.tickBegan()` becomes `tickBegan(monotonicMs: UInt64)`. The bucket length is `UInt64(rangeSeconds) * 1000 / UInt64(bars)` (2000 ms). The answer is cleared only when `monotonicMs / bucketMs` differs from the bucket of the last clear, and always after `settingsChanged()` or a layout change, as today.
- `AppDelegate.tick()` passes the monotonic milliseconds of the frame, the same clock `CoreBridge.tick(now:timeZone:)` passes to the core. Read the value from where `CoreBridge` reads it (`ProcessInfo.processInfo.systemUptime`) and avoid a second clock source.
- The forced redraw of disk charts in `StatusItemController.apply(frame:)` (lines 332-336) stays: with an unchanged answer the spec key is unchanged, so `apply(_:on:)` returns before drawing.
- Tests first in `DiskIOProviderTests.swift`:
  - two `tickBegan` calls inside one 2 s bucket give `queryCount == 1`;
  - a call in the next bucket gives 2;
  - `settingsChanged()` forces a new query.

### 5. Read only the hottest die sensors per tick while no panel lists the zones (tests first)

- `hid_temps.rs`: add a read mode. A full pass keeps today's behavior. A hottest pass reads only the `HOT_NAMES_PER_TICK` (3) chosen names with the highest last plausible value, in descending order. The client keeps the last value of each chosen name. A full pass runs on the first read after open, whenever more than `FULL_PASS_EVERY` (30 s, `Instant`-based like `RETRY_AFTER`) has passed since the last full pass, and whenever the caller asks for one. Rediscovery (`should_rediscover`) keeps its rule over the names actually read.
- `thermal.rs`: `ThermalSampler::sample` takes `full: bool`. In a hottest pass, the zones returned are the freshly read ones only, so `hottest` is the maximum of fresh readings and never of stale values.
- `mod.rs`: pass `full = wanted.intersects(SourceSet::FANS | SourceSet::CPU_DETAIL)`, that is, the Temperature panel (which lists the zones, `TemperaturePanelView.swift`) or the CPU panel is open. Before coding, confirm in `native/macos/Vitalis/PopoverPanels/` that no other panel shows per-zone temperatures. If another one does, add its panel flag. `DISK_TEMP` and the GPU temperature are unchanged.
- Tests first (Rust, in the existing test module of `hid_temps.rs` and `thermal.rs`, with the fake HID api they use; if there is none, add a fake `read_raw` closure as `Client::read` already takes one): a hottest pass reads exactly 3 services; a pass after 30 s reads all chosen names; `full = true` reads all; the hottest of a hottest pass equals the max of the three fresh values.
- Record in ADR 0014 the trade-off: a zone outside the three hottest that heats up is seen within 30 s at most, or at once when the Temperature or CPU panel is open.

### 6. Write ADR 0014

`adr/0014-macos-menu-bar-layer-presentation.md`, in the format of the other ADRs (read `adr/0011-vitalis-system-monitor.md` and `adr/0013-ssd-health-source.md` for the structure). It covers:

- **Context:** the measured cost and the profile in this plan.
- **Decision:** layer contents, `tray-ink` for every item, one scale per image, the disk bucket cadence and the hottest-sensor read.
- **Measurements:** the prototype table and the before run of step 1. The after values are filled in at step 10, from the run file only.
- **Consequences:**
  - AppKit's template effects are no longer applied: the dimming of an inactive display's menu bar and any system tinting of templates;
  - the replicant on a second display shows the ink chosen from the source button's appearance, so two displays with menu bars of different appearance (one light, one dark wallpaper) can show one of them with the other's ink. The colored items already behave this way today;
  - the hands-on checks that verify this.
- **Rejected options:** template images with fewer assignments (the chart styles change every tick, so the template rows of the prototype table in `validation/runs/menubar-cpu-macos-2026-12-08-prototype.md` remain the cost); a single fused item (the prototype measures it higher than the layer, and it changes the product); `needsDisplay` with layer contents (the prototype measures it higher than the layer alone).
- It cites the design rule it changes.

### 7. Amend the design rule

- `design/vitalis-design-system/README.md:80`: replace "Cor do ícone: imagem template, tingida pelo sistema." with "Cor do ícone: `tray-ink`, pela aparência da barra de menus; o app desenha o item numa camada (ADR 0014)." Search the `MenuBarItems` component files of the package for "template" and align any line that states the old rule, in pt-BR.
- Do not edit generated token files.

### 8. Update the docs and records

- `CHANGELOG.md`, under `## Unreleased`: one line, for example "macOS: the menu bar items are drawn into a layer with the `tray-ink` color of the menu bar, which cuts the CPU cost of each update (ADR 0014)." No measured number in the changelog.
- `ARCHITECTURE.md`: align any statement about template images or `button.image`, if present.
- `specs/archived/vitalis-system-monitor/validation/macos-checklist.md`: add these items, each recorded as Pass after the owner's check by eye:
  1. every item updates on both displays;
  2. ink contrast on a light and on a dark menu bar;
  3. two displays with different wallpapers;
  4. the item highlight while its popover is open;
  5. a crisp item after moving between displays of different scale;
  6. alignment and width equal to the previous release (no clipping, no extra gap);
  7. VoiceOver still reads each item's label.

### 9. Review

The coordinator reviews the full diff. Check these points:

- `button.image` is never assigned on the tick path; the only remaining assignments are the one-time inset probe and the title presenter.
- No per-tick allocation was added on the tick path, beyond the drawn image itself.
- Implicit animations are disabled on the content layer.
- The cache key includes `dark` and `scale`.
- `MenuBarPage.swift` is untouched.
- The comments are en-US, and the design README stays pt-BR.

### 10. Run the Validation Commands and record the after run

Run every command in Validation Commands once, after the owner stops sending requests. Then run the measurement script on the new build with `--max-percent 1.0 --output .../menubar-cpu-macos-<date>-after.md`.

Fill in the `### macOS` section of `resource-baseline.md` with:

- the machine;
- the display setup;
- the method (the script, its seeded configuration, the 10 s warm-up and the 20 s window);
- the before and after averages, copied from the two run files.

State in that section that these runs are not SC-001 (that one is a 10-minute idle run). Fill in the after values in ADR 0014 from the run file.

If the after run is above 1.0%, profile it with `sample <pid> 10` during a run of the script with `--window 30`, and report what the main thread spends before changing anything else.

## Validation Commands

Run from the repository root with the toolchain exported: `export PATH=/opt/homebrew/opt/rustup/bin:$PATH` and `export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer`.

- `cargo fmt --all -- --check`
- `cargo clippy --workspace --all-targets --locked -- -D warnings`
- `cargo test --workspace --all-targets --locked`: the new `hid_temps` and `thermal` tests pass.
- `scripts/build-macos.sh --test`: every Swift test passes, including the adapted and new `MenuBarRendererTests`, `StatusItemsTests` and `DiskIOProviderTests`.
- `sh tools/tests/test-menubar-renderer.sh`: the goldens match after the reviewed regeneration.
- `sh tools/tests/test-strings-parity.sh`: no string was added, so it passes unchanged.
- `packaging/macos/smoke-test.sh` after `packaging/macos/build-app.sh`: the packaged app still starts and exits 0.
- `tools/tests/measure-menubar-cpu.sh --max-percent 1.0 --output specs/archived/vitalis-system-monitor/validation/runs/menubar-cpu-macos-<date>-after.md`: exit 0, with the average at or below 1.0% of one core at a 1 s interval with seven indicators. Compare it with the before file of step 1.
- `tools/tests/measure-menubar-cpu.sh --interval 3`: for the record, not the script default (1). No limit.
- `git diff --stat -- native/windows native/macos/Vitalis/Settings/MenuBarPage.swift`: empty (no Windows change, and the other session's file is untouched).

## Notes

- **Target and claims.** The target is 1% of one core or less at 1 s with seven indicators. The prototype record gives the layer variant as the AppKit part of the cost (prototype table in `validation/runs/menubar-cpu-macos-2026-12-08-prototype.md`). The rest of each tick is in the profile section of that record. Per AGENTS.md "Claims", no measured value goes into docs, comments or commit messages before the run file exists. The prototype numbers may be quoted in the ADR, with that record as the citation.
- **The owner's checks.** The owner confirmed by eye on 2026-12-08 that layer-drawn items update on both displays, using the prototype in `/tmp/vitalis-spike`, not the app. The owner checked the real app, and the checklist items of step 8 are recorded as Pass. Screen capture is not available on this Mac, so these checks are by eye only.
- **Default interval.** The macOS default is 3 s (`crates/vitalis-core/src/settings.rs:45`), and the owner's settings also use 3 s. Updates are three times as frequent at 1 s as at 3 s, and the popover forces 1 s while it is open (`Activity.swift:27`, commit `1e6602d`). The fix lowers the cost of every update, so it helps every cadence.
- **Later chore, not in scope.** The popover costs more per tick: `panelDetails()` every tick with a double JSON decode (`CoreBridge.swift:392-396`), `chartSeries` recomputed per body evaluation (`PanelModel.swift:123-132`), and process sampling on every tick of the CPU, GPU, Memory and Disk panels (`processes.rs`). Worth a separate chore if the open-popover cost matters.
- **Smaller per-tick items left out on purpose** (none measured on its own):
  - the `[Reading]` copy per tick (`CoreBridge.swift:674-678`);
  - the `NET_RT_IFLIST2` and `NET_RT_FLAGS` sysctl dumps per tick (`network.rs:175-232`);
  - the `IOBlockStorageDriver` walk per tick (`disk.rs:189-191`);
  - the localized tooltip strings built per dirty render (`StatusItems.swift:394`, `Localization.swift:66-67`).

  Each one can be its own chore if a later profile shows it.
- **Hidden temperature indicators.** `keep_history_hidden` defaults to true, so hidden `tmp` and `gtp` are sampled every tick (`settings.rs:776-780`). That is an owner decision recorded in the code. This chore does not change it, and step 5 reduces its cost.
- **Parallel session.** Another session is editing `native/macos/Vitalis/Settings/MenuBarPage.swift` (settings drag and drop). This chore never touches that file. Merge conflicts are not expected.
- **The prototype folder.** `/tmp/vitalis-spike` (the prototype, its samples and `out.txt`) can be deleted after the ADR is written. Nothing in the repository depends on it.
