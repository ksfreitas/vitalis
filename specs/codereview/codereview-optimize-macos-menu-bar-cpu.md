# Tasks: Code review — optimize-macos-menu-bar-cpu

**Branch**: vitalis-macos-app (working tree) **Context**: specs/optimize-macos-menu-bar-cpu.md **Target**: working tree changes, 20 files **Base**: main **Head**: d14d871 plus uncommitted work **Reviewed**: 2026-12-08 **Status**: Fixed ✅ (2026-12-08)

## Summary

Verdict: ship after fixes. The change does what the plan asks: each item is drawn into a `CALayer` with the `tray-ink` palette, the disk history and the die temperature reads are slowed down, and the docs follow. The Swift target does not compile (T001), the disk-bucket saving does not exist at the 3 s default (T002), a failed hottest HID read hides a sensor for up to 30 s (T003), the measurement script leaves the app running on Ctrl-C and accepts empty options (T004, T005), and several measured figures sit in the ADR and plan with no validation record (T006). Rust gates pass (fmt, clippy, 1108 tests). The Swift tests (441 run, 2 skipped old Settings-window tests) pass, the goldens were regenerated and reviewed, and the after run is recorded in validation/runs/. Twenty-five files under `native/windows/`, `crates/vitalis-core/`, `include/` and `tools/gen-assets/` and an untracked ADR 0015 belong to another unit and are not part of this review. All findings were fixed on 2026-12-08; the Swift tests (441), the Rust gates and the golden check pass; hands-on macOS items stay Not run.

| Severity | Count |
|---|---|
| Critical | 1 |
| High | 2 |
| Medium | 11 |
| Low | 24 |
| Info | 6 |

Requirement fit:

| Criterion | Status | file:line |
|---|---|---|
| 1. Layer per item, no `button.image` on the tick path | Met | native/macos/Vitalis/MenuBarRenderer.swift:266-277 |
| 2. `tray-ink` palette, every item observes appearance | Met | native/macos/Vitalis/MenuBarRenderer.swift:218-226 |
| 3. One image at the backing scale, key has scale | Met (see T012) | native/macos/Vitalis/MenuBarRenderer.swift:178, 234 |
| 4. No implicit animation, layout, length set once | Met | native/macos/Vitalis/StatusItems.swift:416-436 |
| 5. Disk history once per bar | Partial (T002) | native/macos/Vitalis/DiskIOProvider.swift:76-86 |
| 6. Three hottest die sensors per tick | Met (T003, T009) | crates/vitalis-sensors/src/macos/hid_temps.rs:336-377 |
| 7. `image(for:dark:)` preview helper | Met | native/macos/Vitalis/MenuBarRenderer.swift:157-159 |
| 8. ADR, design rule, CHANGELOG, checklist | Met, with doc fixes | adr/0014-macos-menu-bar-layer-presentation.md |
| 9. Measurement script | Partial (T004, T005, T014) | tools/tests/measure-menubar-cpu.sh |
| 10. No Windows change | Met for this diff | changed-files.txt |

Not covered: the packaged-app smoke test (the owner's Vitalis was running), hands-on AppKit behavior (see macos-checklist.md) and the diagnostics sources, which do not cover Swift, Rust or shell files.

## Phase 1: Critical and High ✅

- [x] T001 [Critical] native/macos/Vitalis/MenuBarRenderer.swift:310: replace `contents as! CGImage` with `contents as? CGImage`.
  - Why: the compiler rejects the forced cast in an optional return (warnings are errors), so the macOS app and its tests do not build.
  - Verify: `scripts/build-macos.sh`.
- [x] T002 [High] native/macos/Vitalis/DiskIOProvider.swift:36, 76-86: at the 3 s default every tick lands in another 2 s bar, so the history is queried every tick; the saving exists only below 2 s. Decision (coordinator, within the plan's goal at 1 s): keep the 2 s bar, correct the comments, ADR and plan to say the saving applies when the tick is shorter than a bar; also correct the comment that says the answer "can only change when a new bar starts" (the core merges the open partial bucket and the 60 s range uses 10 s source buckets, `crates/vitalis-core/src/history/query.rs:44-50, 276-288`).
  - Verify: a test with 3000 ms steps expects one query per tick, and one with 1000 ms steps expects one per 2 ticks.
- [x] T003 [Medium] crates/vitalis-sensors/src/macos/hid_temps.rs:329: a chosen name whose read fails gets `last = None` and is excluded from the hottest candidates until the next full pass (up to 30 s).
  - Fix: keep the previous `last` value (ranking only) for a Chosen name whose read fails; clear it only when the name is rejected. In hottest mode rediscover (`should_rediscover`) only when every chosen read of the pass failed; the full pass keeps the majority rule (also closes the 2-of-3 rediscovery loop).
  - Verify: unit test: the top candidate fails on tick N and is read again on tick N+1.

## Phase 2: Medium ✅

- [x] T004 [Medium] tools/tests/measure-menubar-cpu.sh:62-63: the script never stops the app it starts. Add a cleanup on EXIT that kills and waits for `$PID` when set, then removes `$DATA`; add a timeout on `wait` (window plus 30 s) that kills the app and fails; after the second read check that the process is alive (`ps -o stat= -p`, not zombie `Z`).
- [x] T005 [Medium] tools/tests/measure-menubar-cpu.sh:41-42: an empty value for `--max-percent` or `--output` silently disables the check or the file. Reject empty values in the option loop. Add `--help` with a `usage()` like `scripts/build-macos.sh`.
- [x] T006 [Medium] adr/0014-macos-menu-bar-layer-presentation.md:15-19, 36-61 and specs/optimize-macos-menu-bar-cpu.md:5-26, 178, 242: measured figures (profile, prototype table, 3.25%) have no validation record (AGENTS.md "Claims"). Write `specs/archived/vitalis-system-monitor/validation/runs/menubar-cpu-macos-2026-12-08-prototype.md` with the procedure, the spike variants and the numbers, and the profile summary; cite it from the ADR and the plan. Record the second "before" run in its own file, by re-running the script on the saved before build, and cite both files with the values they hold.
- [x] T007 [Medium] CHANGELOG.md:71: the line states an effect no run has verified. Say what changed and add "Not run on the Mac yet." like line 70.
- [x] T008 [Medium] specs/archived/vitalis-system-monitor/spec.md:114 (FR-012 "template image"): the design rule was replaced with no amendment. Keep the original sentence and add an amendment note that points to ADR 0014.
- [x] T009 [Medium] crates/vitalis-sensors/src/macos/mod.rs:304 and thermal.rs:62-64: the full-versus-hottest choice is inline and untested. Extract `fn thermal_read_full(wanted: SourceSet) -> bool` and test `{THERMAL, FANS}`, `{THERMAL, CPU_DETAIL}` and `{THERMAL}`; add a test that `thermal.close()` runs when THERMAL is not wanted.
- [x] T010 [Medium] crates/vitalis-sensors/src/macos/hid_temps.rs:357-358: no test of a `Hottest(3)` pass with an Unchecked name or a Rejected name whose retry is due. Add both (15 reads each; the rejected name becomes Chosen). Add a boundary test at 29.9 s and 30 s at read level.
- [x] T011 [Medium] native/macos/Tests/MenuBarRendererTests.swift:1029-1057: the appearance tests call `redrawAll()` by hand, so the KVO callback is never exercised. Put the button in a window, change `appearance`, pump the run loop and expect the new ink without `redrawAll()`; if KVO does not fire headless, say so in the test and keep the manual checklist item.
- [x] T012 [Medium] native/macos/Tests/MenuBarRendererTests.swift:1133-1139 and native/macos/Vitalis/MenuBarRenderer.swift:230-234: only scale 2 is tested and no test covers a backing-scale change. Add a scale-1 size test and a test that posts `NSWindow.didChangeBackingPropertiesNotification` and expects a redraw. When `button.window` is nil, do not keep the fallback scale as final: observe `button.window` and apply again when it attaches.
- [x] T013 [Medium] native/macos/Vitalis/DiskIOProvider.swift:77-80 and AppDelegate.swift:348-357: after sleep the first tick can reuse an answer loaded before it. Add `invalidate()` to the provider (clears answers and bucket) and call it in `activityEnded` before the tick; test it.
- [x] T014 [Medium] tools/tests/measure-menubar-cpu.sh:10-12, 125-129, 131-132: the header says nothing is written outside the data folder, but the app writes UserDefaults (`lastUpdateAttempt`); the seed check covers only `update_interval_s` and the comment says the seed "was rejected"; the average divides by the nominal window. Fix the header and the comment, and divide by the real elapsed seconds (`date +%s` at both reads); state the 10 ms resolution in the header.

## Phase 3: Low and conventions ✅

- [x] T015 [Low] hid_temps.rs:373-375 and doc :336-341: when no chosen name has a reading `hottest_chosen` returns `None` (full pass). Fix the doc to say so and add a test.
- [x] T016 [Low] native/macos/Vitalis/StatusItems.swift:335 and MenuBarRenderer.swift:177-178: comments about the disk chart drawing "on every tick" are stale. Update them (the key guard returns before drawing).
- [x] T017 [Low] native/macos/Vitalis/MenuBarRenderer.swift:204 (doc says "the inset on the left", code uses `inset / 2`) and :281 (`queue: nil` where neighbours use `.main`) and :54 (`var inset` never mutated, make it `let`).
- [x] T018 [Low] native/macos/Tests/MenuBarRendererTests.swift:1122-1132 (test the effect with `layer.action(forKey:)`), :168 area (add a test that `image(for:dark:)` returns a new image and keeps `cachedImageCount` at 0), native/macos/Tests/DiskIOProviderTests.swift (test a layout change inside a bar queries again), :1133 and :1155 (move the two image tests under "Properties of the images").
- [x] T019 [Low] crates/vitalis-sensors/src/macos/hid_temps.rs:31, 36: "43 of the 78 services" and "three calls instead of fourteen" are one Mac's counts. Say "one call per die sensor" and cite `validation/macos-sources-spike.md`. Tests: avoid `checked_sub(...).expect(...)` panics near boot (use a fallback).
- [x] T020 [Low] tools/tests/measure-menubar-cpu.sh:3 and adr/0014-macos-menu-bar-layer-presentation.md:11: "seven visible items" are seven indicators (network is one fused item). Reword.
- [x] T021 [Low] adr/0014-macos-menu-bar-layer-presentation.md: add a `## Non-Obvious Constraints` section (ADRs 0006 to 0013 have one), and note the one-tick transient of the Temperature panel (the first `panelDetails` after opening reads the previous hottest-only sample, `crates/vitalis-core/src/panel.rs:1231`) and that `--interval 3` is the default interval in the plan, not the script default (plan line 237).
- [x] T022 [Low] design/vitalis-design-system/tokens.json:337 (and generated tokens.css:63, api/tokens.md:207): "imagem template 1x" contradicts README:80. Fix the source text and regenerate with `tools/gen-tokens`; do not edit the generated files by hand. Check README.md:31 ("a tinta do sistema") and align it.

## Info (no task)

- AppDelegate.swift:313 reads `systemUptime` a second time for `tickBegan` (same clock as the core).
- Allocation per tick of `SampleRing.values` and `normalized()`, the hash of each new image (about 17 KB) and the lowercase of 33 sensor names per tick are far below the budget.
- Area-chart items redraw their text with the chart on every tick: measure first (step 10 of the plan).
- The 25 files outside this unit (network rates in bits, ADR 0015, a Windows row model) belong to another change. Keep them out of this unit's commit.
- Diagnostics sources do not cover Swift, Rust or shell files; the compile error was found by the build, not by a source.
- No ADR number collision is reported by rule.

Done 2026-12-08: **Checkpoint**: ✋ Run `scripts/build-macos.sh --test`, `cargo fmt --all -- --check`, `cargo clippy --workspace --all-targets --locked -- -D warnings`, `cargo test --workspace --all-targets --locked`, regenerate and review the goldens, then run the measurement script. Never rebuild before the last edit.

## Fix notes

- (a) T002: kept the 2 s bar and corrected the claims, so at the 3 s default every tick still queries.
- (b) T012: the backing-scale change itself cannot be driven headless; it is covered by the checklist (`macos-checklist.md`, ADR 0014 section).
- (c) T001: `as?` is rejected for CoreFoundation types, so the hook checks the type id and bit-casts.
- (d) T022: `tokens.json` edited; `tokens.css` and `api/tokens.md` edited by hand and confirmed by `gen-tokens --check`.
- (e) The 25 files of the network-bits change and ADR 0015 are another unit's and were left alone.
- (f) The smoke test was not run (the owner's Vitalis was running).
