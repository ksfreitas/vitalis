# Bug: Taskbar widget keeps a stale position while taskbar buttons and tray icons appear

## Bug Description

In taskbar mode (Windows 11, experimental widget), right after Windows starts, the startup apps load and their task buttons and notification icons appear on the taskbar one after another. The Vitalis widget stays where it was first placed and is drawn on top of the new buttons and icons. It does not move into the free span that is left.

- Expected: each time the app buttons or the tray area grow or shrink, the widget is placed again in the free span between the app area and the tray start, within the reaction target of the widget (SC-006, 250 ms after the taskbar settles).
- Actual: the widget keeps the placement of an earlier probe reading. It only moves when some later change of the taskbar happens to produce a reading after the layout has settled.

## Problem Statement

The placement of the widget comes from the last UI Automation reading of the taskbar (`TaskbarProbe`). A reading is taken only 100 ms after the last UI Automation event. On Windows 11 the taskbar keeps moving its XAML elements for about 300 ms after its last `StructureChanged` event and raises no event for that motion, so the reading catches an intermediate layout and nothing triggers a later one. The widget is then placed from rectangles that no longer match the taskbar.

## Solution Statement

After every reading that an event or a request caused, the probe thread takes short follow-up readings ("settle readings") until two readings in a row give the same rectangles, with a hard cap. The rule is a small pure class in `Platform/TaskbarProbeModel.h` (`ProbeSettle`), unit tested, and the probe thread's wait loop uses it to compute one extra wait timeout. No timer runs while idle: settle readings exist only right after an event or a request, and stop on their own.

In addition, the host asks for a probe reading every time an auto-hide taskbar is shown again, not only when it has no snapshot yet. While the taskbar is hidden its XAML tree is gone, every reading fails and is ignored, so every change made while hidden (the normal case during startup with auto-hide on) is otherwise invisible until a later event. The request starts a settle run too.

Values: settle interval 150 ms, at most 8 readings per run, the first one included (about 1.15 s after the last event, the 100 ms debounce included). The probe still posts every reading; for a reading whose rectangles equal the last accepted one, the host keeps the placement without computing it again (`SameRects` in `TaskbarHost::OnProbeWake`), so a settled run costs no placement work.

## Steps to Reproduce

1. On Windows 11 (build 26300, the owner's PC), set Vitalis to taskbar mode and enable start at logon (elevated-mode logon task or normal start). Auto-hide may be on or off; the owner's taskbar has auto-hide on.
2. Have several apps that start at logon and add task buttons or notification icons (the owner's PC has more than seven tray icons at logon).
3. Restart Windows and log on. Watch the taskbar while the startup apps load (with auto-hide on, show the taskbar by moving the pointer to it).
4. The widget stays at its first position, drawn over the task buttons or tray icons that appeared after it was placed.

A shorter repro without a restart, with the taskbar visible: open and close an app with a task button (for example Notepad) a few times in a row. With a centered taskbar the app area moves on each change; the widget may keep a position taken mid-animation.

## Root Cause Analysis

Measured on 2026-12-21 on the owner's PC (build 26300, bottom edge, centered, auto-hide temporarily turned off with `ABM_SETSTATE` and restored), with a UI Automation client subscribed to the same events as `TaskbarProbe`:

| Change | `StructureChanged` (root, subtree) | `BoundingRectangle` of TaskbarFrame, StartButton, first SystemTrayIcon |
| --- | --- | --- |
| Auto-hide taskbar shown again | 4 | 0 |
| Notepad opened (19th task button) | 20 | 0, although StartButton moved from x 1397 to x 1369 |
| Notepad closed | 1 | 0, although StartButton moved back to x 1397 |
| New notification icon (went to the overflow, no visible change) | 0 | 0 |

Timing of one Notepad open, in ms after the launch: the `StructureChanged` events came at 253 to 268 ms. The task buttons, polled every 15 ms, were at `[1426, 2416]` at 261 ms, `[1426, 2471]` at 292 ms, then the left edge slid 1452, 1451, 1436, 1429, 1427 and reached its final 1426 only at 556 ms. With the 100 ms debounce, the probe reads at about 368 ms, inside that slide, and no later event arrives.

So:

1. **The `BoundingRectangle` watches never fire.** `ProbeWorker::UpdateWatch` (native/windows/Vitalis/Host/TaskbarProbe.cpp, lines 709-724) registers property-changed handlers on the frame, the Start button and the tray start, but the Windows 11 XAML taskbar raises no `BoundingRectangle` property-changed event when its elements move by layout. ADR 0022 item 6 and architecture Decision 7 assumed these events would report moves; the spike did not measure events (ADR 0022, "UI Automation events ... The spike did not measure events").
2. **`StructureChanged` comes before the layout settles.** It fires when an element is added or removed, and the XAML layout and its animation keep moving the elements for about 300 ms after the last event. `RunProbe` (TaskbarProbe.cpp, lines 735-776) takes exactly one reading 100 ms after the last event and then waits with `INFINITE` until the next event. The reading is a snapshot of an intermediate layout, and it is the last one.
3. **While an auto-hide taskbar is hidden, every reading fails and is ignored.** The XAML tree is not in the UI Automation tree while hidden (observed on 2026-12-21, `specs/archived/taskbar-widget/validation/probe-events-2026-12-21.md`; only `TrayNotifyWnd`, `ReBarWindow32` and `MSTaskSwWClass` remain), so `Resolve` finds no `TaskbarFrame` and the reading is `element_missing`, which `ProbeEffectOf(newer, status, taskbarHidden=true)` ignores. On show, `TaskbarHost::UpdateAutoHide` (TaskbarHost.cpp, lines 1328-1332) asks for a reading only when `!hasSnapshot_`, so with an earlier snapshot the host places the widget from the rectangles of before the hide. The 4 `StructureChanged` events on show usually trigger a reading, but that reading has the same timing problem as item 2.

During startup the taskbar changes many times in bursts (task buttons, notification icons, and Vitalis's own per-indicator tray icons shown and hidden by the fullscreen rule while a startup overlay is in the foreground, as the log of 2026-12-20 14:42:46 shows). Each burst ends with one early reading and no correction, so the widget keeps an old position and covers the new elements.

The core and the placement math (`ComputeFreeSpan`, `WidgetPlacer`) are not at fault: they place correctly from the rectangles they are given.

## Relevant Files

- `native/windows/Platform/TaskbarProbeModel.h` and `native/windows/Platform/TaskbarProbeModel.cpp`: the pure probe model. The new `ProbeSettle` rule and its two constants go here, next to `SnapshotGate`, so the rule is unit tested without UI Automation.
- `native/windows/Vitalis/Host/TaskbarProbe.cpp`: the probe thread. `ProbeWorker::Snapshot` must return the reading it posted, and `RunProbe` must wait for the next settle reading when the rule asks for one.
- `native/windows/Vitalis/Host/TaskbarProbe.h`: the contract comment at the top ("Reads run on events only ... No timer runs while idle") must describe the settle readings.
- `native/windows/Vitalis/Host/TaskbarHost.cpp`: `UpdateAutoHide`, show branch: ask for a reading on every show.
- `native/windows/Tests/taskbar_probe_model_tests.cpp`: unit tests of `ProbeSettle`.
- `adr/0022-taskbar-probe-thread.md`: an `## Amendment` (dated 2026-12-21) to items 6 and 10: `BoundingRectangle` events are not raised by the Windows 11 taskbar for layout moves (measured), and bounded settle readings follow each event-driven or requested reading. Not a fixed timer: nothing runs while idle (FR-011 still holds).
- `CHANGELOG.md`: one line under `## Unreleased` (Windows, taskbar mode: the widget follows task buttons and tray icons that appear or leave while the taskbar animates, including at startup and after an auto-hide taskbar is shown).
- `specs/archived/taskbar-widget/validation/hands-on.md`: one new row for this bug, status Not verified until the owner runs it.

## Step by Step Tasks

### [x] 1. Write the failing tests of the settle rule

In `native/windows/Tests/taskbar_probe_model_tests.cpp`, add test cases for `vitalis::ProbeSettle` (with the harness of `TestHarness.h`, as the other cases of that file). Build a `ProbeResultModel` helper with status ok and given `startRect`, `appAreaRect` and `trayStartRect`. Cases:

- After `Begin()`, the first ok reading asks for one more (`After` returns true), even with no earlier reading.
- A second reading with the same three rectangles stops the run (`After` returns false).
- Readings that keep changing ask for more until `kProbeSettleMaxReads` readings were taken in the run; the reading that reaches the cap returns false.
- A reading whose status is not ok stops the run (returns false), and the next `Begin()` starts a fresh run (its first ok reading returns true again).
- `After` without a `Begin()` since the run ended returns false (a stray reading does not restart settling).
- `kProbeSettleIntervalMs` is 150 and `kProbeSettleMaxReads` is 8.

Build and run `tests.exe`; the new cases must fail to compile or fail (the class does not exist yet), as AGENTS.md requires.

### [x] 2. Add the pure settle rule

In `native/windows/Platform/TaskbarProbeModel.h`, after `SnapshotGate`, add:

```cpp
// The pause between two settle readings, in ms, and the most settle readings one run may take. The Windows 11 taskbar keeps
// moving its elements for about 300 ms after its last StructureChanged event and raises no BoundingRectangle event for that
// motion (measured on build 26300, 2026-12-21; ADR 0022, amendment of 2026-12-21).
inline constexpr std::uint32_t kProbeSettleIntervalMs = 150;
inline constexpr std::uint32_t kProbeSettleMaxReads = 8;

// Decides whether the probe takes one more reading after a reading that an event or a request caused: readings follow while
// two in a row differ in their Start, app area or tray start rectangle, at most kProbeSettleMaxReads in one run. A reading
// whose status is not ok ends the run. Pure: the probe thread owns the clock and the wait.
class ProbeSettle {
public:
    // Starts a run: the next reading is the first of the run.
    void Begin();
    // Takes one reading of the run. Returns true when another reading should follow after kProbeSettleIntervalMs, and false
    // when the run ends (two equal readings, a status that is not ok, the cap, or no run started).
    bool After(const ProbeResultModel& model);

private:
    bool active_ = false;
    bool hasPrevious_ = false;
    ProbeResultModel previous_;
    std::uint32_t reads_ = 0;
};
```

In `native/windows/Platform/TaskbarProbeModel.cpp`, implement it after `SnapshotGate::Accept`: `Begin` sets `active_ = true`, `hasPrevious_ = false`, `reads_ = 0`. `After` returns false when `!active_`; when the status is not ok it ends the run (`active_ = false`) and returns false; otherwise it increments `reads_`, compares the three rectangles with `previous_` when `hasPrevious_` (equal: end the run, return false), stores the model as `previous_`, sets `hasPrevious_`, and returns false and ends the run when `reads_ >= kProbeSettleMaxReads`, true otherwise. Add a file-local `SameRect` helper (x, y, width, height). Comments in en-US, in the tone of the file.

Run the tests of step 1: they pass.

### [x] 3. Take the settle readings in the probe thread

In `native/windows/Vitalis/Host/TaskbarProbe.cpp`:

- Change `ProbeWorker::Snapshot()` to return the `vitalis::ProbeResultModel` it posted (`const auto model = Read(); Post(model); return model;`), and update its declaration comment.
- In `RunProbe`, keep a `vitalis::ProbeSettle settle;` and a `ULONGLONG settleDueMs = 0;` (0: no settle reading pending). The first reading after `worker.Create()` starts a run too: `settle.Begin(); settleDueMs = settle.After(worker.Snapshot()) ? GetTickCount64() + vitalis::kProbeSettleIntervalMs : 0;`.
- The wait timeout is the earliest of the debounce due time (as today, when `pending`) and `settleDueMs` (when not 0); `INFINITE` when neither is set, so the idle thread still sleeps until an event, a request or Stop.
- After the wait: when `requested || debounced`, clear `pending` as today, call `settle.Begin()`, take the reading and set `settleDueMs` from `settle.After(...)`. Otherwise, when `settleDueMs != 0` and `GetTickCount64() >= settleDueMs`, take the reading and set `settleDueMs` from `settle.After(...)` again (no `Begin`). Otherwise `continue`.
- The stop handle keeps priority, as today.

Update the comment at the top of `TaskbarProbe.h` ("Reads run on events only: ...") to say that each event-driven or requested reading is followed by settle readings every 150 ms until two in a row are equal, at most 8, because the taskbar raises no event while its layout settles; and that no timer runs while idle. Keep the `BoundingRectangle` watches unchanged (removing them is out of scope; see Notes).

### [x] 4. Ask for a reading on every auto-hide show

In `native/windows/Vitalis/Host/TaskbarHost.cpp`, `TaskbarHost::UpdateAutoHide`, show branch: replace `if (!hasSnapshot_ && probe_) { probe_->RequestProbe(); }` with `if (probe_) { probe_->RequestProbe(); }`, and rewrite its comment: while the taskbar is hidden its XAML tree is gone, every reading fails and is ignored, so the last snapshot is from before the hide; a fresh reading (with its settle readings) is asked for on every show, also when no snapshot exists yet. It stays before the `WantsShown` check.

### [x] 5. Record the decision and the change

- `adr/0022-taskbar-probe-thread.md`: append to the existing `## Amendment` section a dated entry `2026-12-21` (or a second `## Amendment` section if the file's convention is one section per amendment; follow the file): the measurement of the Root Cause Analysis table (no `BoundingRectangle` events for layout moves; `StructureChanged` before the layout settles, about 300 ms), the settle readings (150 ms, at most 8, only after an event-driven or requested reading), and that FR-011 still holds because nothing reads while idle. Do not rewrite items 6 or 10.
- `CHANGELOG.md`: one line under `## Unreleased`, in the style of the existing lines.
- `specs/archived/taskbar-widget/validation/hands-on.md`: a row "Widget moves when task buttons or tray icons appear at startup and after an auto-hide show" with status Not verified and the date 2026-12-21.

### [x] 6. Run the Validation Commands

Run every command below. All gates pass; `tests.exe` shows no new failure beyond the 19 known tray golden pixel failures of this machine.

## Validation Commands

Run from the repository root in Windows PowerShell 5.1.

- `cargo fmt --all -- --check`
- `cargo clippy --workspace --all-targets --locked -- -D warnings`
- `cargo test --workspace --all-targets --locked`
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-windows.ps1 -SkipTests -NoZip`: MSVC builds clean at warning level 4 (warnings as errors in `native\windows\Platform`).
- `& native\windows\build\Release\x64\tests.exe`: before step 2 the new `ProbeSettle` cases fail (they do not build); after it they pass. The last line reports no failure other than the 19 known tray golden pixel failures of this machine.
- Reproduce before and after (hands-on, owner's PC, needs the desktop free; not run by an agent while the owner is using the machine):
  1. Before the fix: in taskbar mode with the taskbar visible, open and close an app with a task button several times in a row, and restart Windows with the usual startup apps. The widget keeps an old position and covers buttons or icons.
  2. After the fix (new build installed): the same steps. After each change the widget moves into the free span within about 1 s and never stays over a task button or tray icon. With auto-hide on, hide and show the taskbar after opening an app while it was hidden: the widget appears in the right place.
  3. Record the result as a row of `specs/archived/taskbar-widget/validation/hands-on.md` (Pass or Fail, machine, build, date).

## Notes

- Measurement method (2026-12-21): a .NET UI Automation client in Windows PowerShell subscribed to `StructureChanged` (Shell_TrayWnd root, subtree) and to `BoundingRectangle` of TaskbarFrame, StartButton and the first SystemTrayIcon, the same subscriptions as `ProbeWorker`. Auto-hide was turned off with `ABM_SETSTATE` for the run and restored to its original state (1, auto-hide) afterwards. A native client may differ in detail, but the absence of `BoundingRectangle` events is a provider-side behavior of the XAML taskbar. The record is `specs/archived/taskbar-widget/validation/probe-events-2026-12-21.md`.
- Lightness: a settle run costs at most 7 readings beyond the one the event caused (one cached `FindAllBuildCache` of the frame's children and one bounding-rectangle call each) and only after a taskbar change. A taskbar at rest costs nothing, as before. The settle timeout lives in the probe thread's existing wait; no new thread, timer object or window timer.
- Out of scope, flagged for a later change: the three `BoundingRectangle` watches never fire on build 26300 and could be removed; the tray start is resolved with `FindFirstBuildCache` (tree order) and kept until the next `StructureChanged`, while contracts.md (amendment of 2026-12-11) and `Interpret` define it as the leftmost `SystemTrayIcon`. In the measurement both gave the same element (x 3003, `SystemTray.NormalButton`), so it is not the cause of this bug.
- No new dependency. No change to the core, the C ABI or the strings.
- Claims: the fix is Implemented after the tasks; it is Verified on hardware only after the owner's hands-on row is recorded as Pass.

## Implementation Notes

Implemented on 2026-12-21, as planned, with no change of approach.

- Step 1: the six `ProbeSettle` test cases were written first; the Release build failed on them (`'ProbeSettle': is not a member of 'vitalis'`), as required.
- Steps 2 to 5: `ProbeSettle` and its two constants in `Platform/TaskbarProbeModel.h/.cpp`; the settle wait in `RunProbe` and `Snapshot` returning its reading in `Host/TaskbarProbe.cpp`, with the contract comment of `TaskbarProbe.h`; a probe request on every auto-hide show in `Host/TaskbarHost.cpp`; the ADR 0022 amendment of 2026-12-21, a `### Fixed` line in `CHANGELOG.md` and a Not verified row in the hands-on record.
- Step 6: `cargo fmt --check`, `cargo clippy -D warnings` and `cargo test` pass. `scripts\build-windows.ps1 -SkipTests -NoZip` builds with no warning or error. `tests.exe`: 1810 tests run, 0 failed (the 6 `TaskbarProbeSettle` cases included; the 19 tray golden failures recorded on 2026-12-10 are gone since commit 5d1930c regenerated the tray renderer goldens).
- Not done: the hands-on reproduction before and after on the real taskbar. It needs the owner's desktop and stays Not verified.
- Code review of 2026-12-21 (`specs/codereview/codereview-main.md`): more `ProbeSettle` cases (Start only, tray only, width or y only, `Begin` in a run), the wait timeout extracted into the pure, tested `ProbeWaitMs`, the measurement recorded in `specs/archived/taskbar-widget/validation/probe-events-2026-12-21.md` and cited, and the reading count corrected to 8 readings per run counting the first.