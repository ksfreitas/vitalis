# Architecture: Popup open and close transition

**Feature**: popup-open-transition **Date**: 2026-12-24 **Branch**: `popup-open-transition` **Specs**: [spec.md](spec.md)

## Summary

On macOS the popup uses the animation that the system popover already has, turned on or off for each opening and closing. On Windows the popup window becomes a layered window whose opacity a short timer changes, with the rules in a pure class. The core, the C ABI, the settings and the strings do not change.

## Technical Context

**Language/Stack**: Swift and AppKit (macOS 14 or later); C++ and Win32 with Direct2D (Windows).
**Key Dependencies**: none new. `NSPopover`, `SetLayeredWindowAttributes` and `SystemParametersInfoW` are platform facilities.
**Storage**: none.
**Testing**: XCTest (`scripts/build-macos.sh --test`); the native test harness (`tests.exe`). The pure Windows classes and their tests use only the standard library, so they also compile and run on the Mac with `c++`. This was checked on 2026-12-24 with `WidgetAnimation` (16 tests, 0 failed).
**Platform**: both. The Windows window code needs the Windows PC to build and to be checked by hand.

## Measurements (macOS)

Made on 2026-12-24 on macOS 27.3.1, one display, Reduce Motion off, with a throwaway program that opened popovers from a status item. The popover area was recorded at 60 frames per second and read frame by frame. The program and the recordings were deleted. These are results on one machine, not limits of the system.

| Question | Result |
|---|---|
| What does the opening look like? | Fade plus growth from the arrow. Nearly full size and opacity after about 150 ms, then a very small settling of about 200 ms |
| What does the closing look like? | Fade plus shrink towards the arrow. Gone after about 100 to 150 ms |
| When do the notices come? | `popoverWillClose` in the same millisecond as `close()`. `popoverDidClose` about 520 ms later; `isShown` is still true right after `close()` returns |
| And with `animates = false`? | One frame. `popoverDidClose` arrives before `close()` returns |
| Can the choice be made in `popoverShouldClose`? | Yes. Setting `animates` there is honored, both to true and to false |
| When is `animates` read on opening? | After `show` returns. A popover shown with false and set to true in the same turn still animated |
| Does a size change with `animates` turned off for that one call stay immediate? | Yes, also in the same turn as `show`, and the opening still animates |
| Can a second popover open while the first one closes? | Yes, with another `NSPopover` object. Both animate correctly |
| Does a second `close()` with `animates = false` shorten a running close? | No. `popoverDidClose` still came at about 520 ms |
| And with the screen locked? | An animated close did not end: no `popoverDidClose` in the seconds observed. With `animates = false` it came before `close()` returned |

## Technical Decisions

### Decision 1: Use the system popover animation on macOS

**What**: set `NSPopover.animates` to true, unless Reduce Motion is on. No duration, curve or layer code.
**Why**: it is exactly what `telaviva-oled` does (SC-001), it runs in the system compositor, and it follows future macOS changes.
**Alternatives considered**: a custom fade of the popover window, which would not match the reference and costs more code.
**Trade-offs**: the look and the duration belong to macOS, and Apple describes `animates` as a hint.

### Decision 2: One `NSPopover` object per opening on macOS

**What**: `PopoverController` creates a popover on each `show`. A popover that is closing moves from `shown` to a `closing` list and stays there, with its content, until its `popoverDidClose`. Then its content is released, and `MemoryRelief.trim()` runs if no popover is shown or closing.
**Why**: the closing now lasts about half a second. With the single object of today, a click in that time would reuse a popover that is still closing. Separate objects remove that case (US-005, FR-007, FR-008). Identity (`notification.object === shown.popover`) also replaces the `pendingOwnCloses` counter.
**Alternatives considered**: keep one object and queue the next opening until `popoverDidClose`, which adds up to 520 ms to a click; keep one object and reopen it during the close, which is not documented.
**Trade-offs**: a small object per opening. The panel's views are already built again on every opening. The memory of a closed panel is returned about half a second later than today.

### Decision 3: The session closes at `popoverWillClose`, not at `popoverDidClose`

**What**: for a close that the system starts (a click outside), the controller sends `.clickOutside` from `popoverWillClose`. The floating chart is closed there too. `popoverDidClose` only releases.
**Why**: `popoverDidClose` is now late. Reacting at the start keeps the extra readings from running on (FR-011) and keeps the 0.3 s rule against reopening measured from the same instant as today (FR-008).
**Alternatives considered**: a longer guard. It would block deliberate second clicks.

### Decision 4: The reason decides whether a close is animated

One rule on both platforms:

| Reason | Transition |
|---|---|
| Click outside, Esc, second click on the same indicator | Yes |
| Click on another indicator | Old popup: no. New popup: yes |
| Pause, sleep, session inactive, layout change, quit | No |
| Any reason, with less motion requested | No |

**What, macOS**: `PopoverEffect.hide` gets an `animated` flag set by the state machine. For a system close, `popoverShouldClose` looks at where the pointer is: over the button of another indicator the close is immediate. The rule is a pure function, `PopoverMotion`.
**What, Windows**: a tray click on another icon first deactivates the panel, so the old panel starts to fade; the click then arrives and `OpenPanel` destroys the fading window before it creates the new one. A widget click arrives while the panel is open and uses `SwitchPanel`: the window turns invisible, takes the new content and place, and fades in.
**Trade-offs**: on Windows the old panel may show a few frames of fade between the press and the release of the mouse button. The shell sends the selection only on release, and Vitalis cannot know the target earlier without watching the tray.

### Decision 5: Fade the Windows panel with window opacity

**What**: the panel window is created with `WS_EX_LAYERED`. `SetLayeredWindowAttributes` with `LWA_ALPHA` sets its opacity. A 16 ms window timer runs only during a fade: 150 ms in, 100 ms out, linear in opacity, no movement. Progress comes from the clock, so late timer messages skip steps and do not make the fade longer.
**Why**: the system blends the window, and the Direct2D painting stays as it is. It is the approach of the taskbar widget (ADR 0021), and the durations are the visible part of the macOS effect.
**Alternatives considered**:
- `AnimateWindow`: blocks the UI thread and does not suit a window painted with Direct2D.
- Growth plus fade, as on macOS: needs per-pixel transparency around a scaled picture, so either a DirectComposition painting path or a second window that shows a snapshot. More code and memory, for 150 ms of effect.
- Windows 11 flyout movement: not chosen by the owner.

**Trade-offs**: the Windows effect is a fade only and does not grow from the icon. The layered style stays on for the life of the window, so there is one code path, also with less motion (opacity 255 from the start).
**Not verified**: no source confirms that this window's `ID2D1HwndRenderTarget`, its DWM rounded corners and its class shadow (`CS_DROPSHADOW`) follow the window opacity. Microsoft only excludes rounding for *per-pixel* layered windows and window regions. A gate checks it on the PC first (Risk R1).

### Decision 6: A closing Windows panel is a picture only

**What**: `FadeOut` sets `closing_`, closes the row chart, adds `WS_EX_TRANSPARENT` so that clicks reach what is under the panel, and starts the timer. While `closing_` is true the window procedure drops mouse, wheel, key, scroll, activation and DPI messages and serves no accessibility request. At the end the window calls its own `Destroy()`, which is already safe inside the procedure. `App::ClosePanel` does everything else at once: `panelOpen_`, `SetPanel(nullopt)`, efficiency mode and tick pace.
**Why**: FR-006, FR-007 and FR-011. If the timer cannot start, the window is destroyed at once.
**Trade-offs**: after Esc the panel keeps the keyboard for up to 100 ms more, and keys typed in that time are lost.

### Decision 7: Read the system motion setting at each use

**What**: macOS reads `accessibilityDisplayShouldReduceMotion` (through the existing `PanelMotion`). Windows reads `SPI_GETCLIENTAREAANIMATION` through a new `ClientAreaAnimationEnabled()`; if the read fails, there is no transition. Both are read when a popup opens and when it closes.
**Why**: FR-004, with no observer and no cost while nothing opens. macOS does not document whether the popover follows Reduce Motion by itself, so the app decides.

### Decision 8: The Settings window takes the size of `telaviva-oled`

**What**: it opens at 1100 x 800 and its minimum is 760 x 560, in points on macOS and in DIP on Windows. No maximum. On macOS `SettingsLayout.openingSize(visible:)` cuts the opening size to the visible area of the screen. On Windows `SettingsDefaultSize` and `SettingsMinimumSize` already cut both sizes to the work area, so only the constants change.

**Why**: FR-015. `telaviva-oled` uses these numbers on both platforms (`native/macos/TelaViva/SettingsWindowLayout.swift`, `native/windows/TelaViva/SettingsWindow.xaml.cpp`, read on 2026-12-26).

**Alternatives Considered**: keep the macOS maximum of 956 x 1200, which does not allow the width of 1100; copy also the sidebar and navigation widths of `telaviva-oled`, which was not asked for (its ADR 0056 keeps them per platform).

**Trade-offs**: on macOS the form column is narrower at the new minimum (500 pt, was 560 pt), and the item names of the Menu bar page wrap onto more lines. On Windows the navigation shows only icons at the minimum width. On macOS the margins beside the column grow with the window.

## Architecture Overview

Before: a click ends in `show` or `ShowWindow`, and a dismissal ends in `close` or `DestroyWindow`, each in one frame. After: the same calls and the same order, with two differences. The popup's picture may outlive the popup's state by a fraction of a second, and only the picture does: for the core, the timers and the click rules the popup is closed as soon as it is dismissed.

### Component Structure

**New files**

- `native/macos/Vitalis/PopoverMotion.swift`: the pure rule for a system close.
- `native/macos/Tests/PopoverMotionTests.swift`
- `native/windows/Platform/PanelFade.h`, `PanelFade.cpp`: pure fade model: opacity over time, in and out, a fade out that starts from the current opacity.
- `native/windows/Tests/panel_fade_tests.cpp`
- `native/windows/Platform/SystemMotion.h`, `SystemMotion.cpp`: `ClientAreaAnimationEnabled()`.
- `adr/0023-popup-open-close-transition.md`

The Windows projects compile `*.cpp` by wildcard, so they need no change. The Xcode project is generated from `project.yml` with XcodeGen and is committed.

**Modified files**

- `native/macos/Vitalis/PopoverController.swift`: Decisions 1 to 4.
- `native/macos/Vitalis/StatusItems.swift`: `indicator(atScreenPoint:)`.
- `native/macos/Tests/PopoverControllerTests.swift`: the `animated` flag in the expected effects.
- `native/macos/Vitalis/PopoverPanels/PanelComponents.swift`: comments only.
- `native/windows/Vitalis/Panels/PanelWindow.h`, `PanelWindow.cpp`: Decisions 5 and 6.
- `native/windows/Vitalis/Host/App.h`, `App.cpp`: animated and immediate close, fade in after the first refresh, transition log line.
- `design/vitalis-design-system/README.md`, `docs/user-guide.md`, `ARCHITECTURE.md`, `CHANGELOG.md`.

`PanelController` (Windows) does not change: its `Close` commands come only from Esc, the toggle and deactivation, which are all animated. Immediate closes call `ClosePanel` directly.

### Interfaces

```swift
enum PopoverEffect { case hide(returnFocus: Bool, animated: Bool) /* the other cases are unchanged */ }

enum PopoverMotion {
    /// A close started by the system. `clicked` is the indicator under the pointer, nil for none.
    static func animatesDismissal(clicked: String?, open: String, reduceMotion: Bool) -> Bool
}
```

```cpp
class PanelFade {                                       // Platform, pure
public:
    static constexpr std::int64_t kInMs = 150;
    static constexpr std::int64_t kOutMs = 100;
    void StartIn(std::int64_t nowMs);                   // from 0 to 255
    void StartOut(std::int64_t nowMs);                  // from the current opacity to 0, time in proportion
    std::uint8_t Alpha(std::int64_t nowMs);             // clears Active() at the end
    bool Active() const;
};

// PanelWindow
PanelWindow(delegate, content, anchor, bool animate);   // animate: starts at opacity 0
void ArmFadeIn(bool animate);                           // opacity 0, or 255 without motion
void StartFadeIn();                                     // paints, then runs the fade; nothing when not armed
void FadeOut();                                         // picture only, destroys itself at the end
// IPanelWindowDelegate
virtual void OnPanelFadeFinished(bool opening, std::int64_t elapsedMs, int steps) {}

// App
void ClosePanel(bool animate = false);
```

### Data Flow

**Open on Windows**: `OpenPanel` destroys a window that is still fading, sets the core panel, creates the window at opacity 0 (the constructor paints it and logs the opening time as today), fills it with `RefreshPanel`, then calls `StartFadeIn`. The user never sees the frame without data.

**Dismiss on Windows**: `WM_ACTIVATE`, Esc or toggle, then `PanelController` returns `Close`, then `ClosePanel(true)` updates the state and the core, then `FadeOut`, then the timer, then `Destroy`.

**Dismiss on macOS by a click outside**: `popoverShouldClose` (keep open if the click is in the chart; otherwise choose `animates`), then `popoverWillClose` (close the chart, move the popover to `closing`, send `.clickOutside`), then the system transition, then `popoverDidClose` (release).

**Dismiss on macOS by the app**: `hide(returnFocus:animated:)` closes the chart, moves the popover to `closing` before calling `close()`, so that its own `popoverWillClose` is not taken for a click outside.

## Implementation Approach

### User Story Mapping

**US-001: macOS opening.** Files: `PopoverController.swift`. Depends on nothing. Test: hands-on, side by side with `telaviva-oled`.

**US-002: Windows opening.** Files: `PanelFade`, `PanelWindow`, `App`. Depends on gate R1. Test: `panel_fade_tests.cpp`; hands-on from the tray, the widget and the keyboard.

**US-003: closing.** Files: the same, plus `PopoverEffect`. Test: state machine tests and hands-on.

**US-004: less motion.** Files: `PopoverMotion`, `PanelMotion`, `SystemMotion`. Test: rule tests; hands-on with the system setting changed while the app runs.

**US-005: fast clicks.** Files: `PopoverController`, `StatusItems`, `App::OpenPanel`, `App::SwitchPanel`. Test: session tests, fade out during a fade in, hands-on series of 20 clicks.

**US-006: Settings window size.** Files: `SettingsComponents.swift`, `SettingsWindowController.swift`, `WindowSizing.h`, `RenderPageOptions.h`. Depends on nothing, not on gate R1. Test: sizing tests on both platforms; hands-on on each.

## Integration Points

- **Core**: none changed. `vt_set_panel` is called at the same moments as today.
- **App Nap and efficiency mode**: they follow the popup's state, not its picture.
- **Row chart (ADR 0020)**: closes at once when the popup starts to close. The rule that a click in the chart keeps the popup open stays first in `popoverShouldClose`.
- **UI Automation**: an open panel is unchanged. A closing panel answers no request and disconnects in `WM_DESTROY`, as today.
- **Scripts**: the log line with the opening time, which `run-panel-check.ps1` refers to, does not change. `render-panels.ps1` draws without a window and is not affected.

## Technical Constraints

- The first frame within 150 ms of the click (SC-009 of `vitalis-system-monitor`). On Windows the first *visible* frame is the first fade step after that paint.
- No timer, thread or window outlives a transition (FR-012).
- MSVC warning level 4 with warnings as errors in `Platform`.
- No new string, setting or ABI change.

## Risks & Mitigations

| Risk | Impact | Mitigation |
|---|---|---|
| R1: the Direct2D picture, the round corners or the shadow do not follow the window opacity on Windows | The Windows effect cannot ship as designed | Gate at the start of the Windows phase, with a minimal change on the PC. If the picture fails: stop and bring the owner the choice between a snapshot window (`UpdateLayeredWindow`, as the widget does) and no effect on Windows. If only the shadow fails: test without `CS_DROPSHADOW` on Windows 11, where DWM may draw its own |
| R2: timer messages come late on Windows, as ADR 0021 saw during the taskbar slide | Few steps in a fade | Progress follows the clock. The log line gives the duration and the number of steps |
| R3: `popoverWillClose` or `popoverShouldClose` behaves differently on older macOS versions | Late or missing close | The measured order is on macOS 27.3.1. `popoverDidClose` sends `.clickOutside` as a fallback when the popover is still `shown` |
| R4: the pointer position does not match the clicked item | An animated close where an immediate one was wanted | Harmless: the new popup still opens, with a short overlap |
| R5: a panel stays invisible if `StartFadeIn` is not called or the timer fails | The user sees nothing | `OpenPanel` and `SwitchPanel` are the only callers that arm a fade, and both start it. A failed timer sets full opacity |

## Open Questions

None that block the plan. R1 is a gate with a defined way out.

## Next Steps

1. Review this architecture.
2. Run `/codeadvisor-dev:plan`.
