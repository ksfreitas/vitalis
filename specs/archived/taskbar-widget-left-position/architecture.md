# Architecture: Taskbar mode as the Windows default, left position and missing Settings icons

**Feature**: taskbar mode default and left position **Date**: 2026-12-27 **Branch**: `taskbar-widget-left-position` **Specs**: [spec.md](spec.md), [contracts.md](contracts.md)

## Summary

The core changes the default of `display_mode` to `taskbar`, keeps `tray` for existing files that lack the member, and gains `taskbar_position`. The Windows shell places the widget in one of two free spans that come from the reading it already makes, plus the Widgets button that this reading already returns. One registry notification on the existing probe thread reports alignment changes, which raise no UI Automation event. Settings gains one card and three icons.

## Technical Context

**Language/Stack**: Rust core, C++/Win32 resident app, C++/WinRT settings app. **Key Dependencies**: none new. **Storage**: `settings.json`, schema 1. **Testing**: `cargo test`, `tests.exe`, `tools/tests` string parity, hands-on on Windows 11. **Platform**: Windows 11 for the mode; macOS only shares the core.

## Technical Decisions

### Decision 1: Three meanings of "no value" for `display_mode`

**What**: `Settings::default()` gives `taskbar`. The field gets its own serde default that gives `tray`, which covers an existing file without the member. `apply_patch` sets the default explicitly when the patch resets the member. `load` sets `tray` when the file is corrupt or unreadable, and writes those settings in place of a corrupt file it moved aside.
**Why**: With one default for all cases, an old file would change mode (against FR-002) or a reset would not reach the new default (against FR-006).
**Alternatives considered**: a schema version 2 with a migration (writes files on load, and an older version would refuse the file); a first-run marker (not needed, D-001 makes the missing file the rule).
**Trade-offs**: the member has two defaults in the code. A comment and one test per case keep them apart.

The default is the same on macOS, which ignores the member. A per-platform default would add a branch with no effect.

### Decision 2: `taskbar_position` stores the choice, the shell decides the side in effect

**What**: new core member with `right` and `left`, read and validated like `display_mode`. A pure function in `TaskbarRules` combines it with the alignment.
**Why**: FR-016 keeps the choice while the alignment makes it invalid.
**Alternatives considered**: writing `right` when the alignment changes (loses the choice); a third `display_mode` value (mixes two questions and breaks older versions).

### Decision 3: The Widgets button comes from the reading that exists

**What**: `Interpret` returns `widgetsRect`. No new UI Automation call: the button is a direct child of the taskbar frame, and those are already read in one call. The free span uses the button where it is: before Start it limits the left span, between the apps and the tray it limits the right span (FR-011, FR-017).
**Why**: the position of the button on a left-aligned taskbar is not known. A rule on geometry is right in either case.
**Also**: with no task button, the app area is now Start alone. Today it is the union with Widgets; with Widgets near the tray that union would swallow the free room.
**Alternatives considered**: reading `TaskbarDa` as the answer (says that it is on, not where it is or how wide); treating every unknown element as an obstacle (an overflow button beside the apps would then empty the right span).

### Decision 4: One registry notification for the alignment

**What**: the probe thread adds one wait handle, `RegNotifyChangeKeyValue` on the `Explorer\Advanced` key. When it fires, the thread compares `TaskbarAl` and `TaskbarDa` with the last values. Only a change starts a reading, through the same path as a UI Automation event: 100 ms of debounce, then settle readings. Each reading carries the alignment.
**Why**: the change raised no `StructureChanged` event in the measurement ([record](validation/taskbar-alignment-2026-12-27.md)), so today's probe would miss it. The taskbar moved for about 0.7 s, and the settle run covers about 1.15 s.
**Alternatives considered**: guessing the alignment from the position of Start (a centered taskbar full of apps also has Start at the far left); reading the value on each tick (a periodic read, against FR-022); a separate thread (against ADR 0022).
**Trade-offs**: one registry key and one event handle while taskbar mode is on. If the key cannot be watched, the alignment is still read with each reading, only later.

### Decision 5: One placer with a side

**What**: `ComputeFreeSpan` takes the side, and `PlacementInput` says from which end the items stack. The host resets the placer when the side in effect changes, so items do not wait for the 1 s restore after a move.
**Why**: dropping, restoring, hit testing and drawing are the same on both sides (FR-014, FR-015). The window rectangle is already computed from the placed items, so drawing does not change.
**Panels and menu**: they open from the rectangle of the item or from the click point and are kept inside the work area, so they need no change (FR-020). They are checked by hand.

### Decision 6: A widget that cannot be created gives the tray icons back

**What**: when `TaskbarHost` has used its 3 start retries, `App` releases it and shows the indicator icons. The stored mode does not change.
**Why**: today the user would keep a single Vitalis icon and no reading. That was acceptable for an optional mode, not for the default.

### Decision 7: Hints follow the mode

**What**: the first-run balloon is shown only when the tray icons are in use. In taskbar mode its flag is not consumed. The bar about hidden tray icons on the About page is closed in taskbar mode. The help of "Start with Windows" stops saying that Vitalis opens in the tray.
**Why**: FR-008.

### Decision 8: Settings card

**What**: a card "Position on the taskbar" after Display, with a ComboBox (Left, Right) and one note. The enabling rules are pure functions in `GeneralPageModel`. The page reads the alignment when it loads and when the window is activated, which covers a user who comes back from Windows Settings.
**Texts**:

| Key (`settings.general.`) | pt-BR | en-US |
| --- | --- | --- |
| `display.help` | Escolha onde o Vitalis mostra os indicadores. | Choose where Vitalis shows the indicators. |
| `display.taskbar` | Barra de tarefas | Taskbar |
| `position.name` | Posição na barra de tarefas | Position on the taskbar |
| `position.help` | Lado da barra de tarefas em que os indicadores aparecem. | Side of the taskbar where the indicators appear. |
| `position.left` | Esquerda | Left |
| `position.right` | Direita | Right |
| `position.needs_centered` | A posição à esquerda exige a barra de tarefas centralizada no Windows. | The left position needs a centered taskbar in Windows. |
| `start_at_login.help` | O Vitalis abre quando você entra na sua conta. | Vitalis opens when you sign in. |
| `reset.help` | adds "a posição na barra de tarefas" to the list | adds "the taskbar position" to the list |

### Decision 9: Three original icons in the UI icon set

**What**: `ui.display`, `ui.position` and `ui.list`, drawn on the 16 px grid with a 1 px stroke and single ink. They are added to the symbol sprite of the design preview (`i-display`, `i-position`, `i-list`) and to `tools/gen-assets/data/ui-icons.json`; `gen-assets` writes the Windows files.

| Icon | Idea | Shapes |
| --- | --- | --- |
| `ui.display` | a screen with a taskbar and a block on it | rect 1.5, 2.5, 13 x 11, stroke; path `M1.5 10.5h13`, stroke; rect 9, 11, 4 x 2, fill |
| `ui.position` | a taskbar with a block at the left and a two-way arrow | rect 1.5, 2.5, 13 x 5, stroke; rect 3, 4, 4 x 2, fill; path `M3.5 11.5h9M5.5 9.5l-2 2 2 2M10.5 9.5l2 2-2 2`, stroke |
| `ui.list` | three rows, longest first, as in a list of top processes | rects 2, 1 / 2, 6 / 2, 11, each 3 x 3, fill; path `M7 2.5h7M7 7.5h5M7 12.5h3`, stroke |

**Why**: Settings uses `UiIcon.*` for everything that is not a module, and the generator already checks that its output is current.
**Alternatives considered**: `assets/Icons` (that set is one glyph per module and also produces PNG files that nothing would use).

## Architecture Overview

Before: the probe reads Start, the apps and the tray; the host places the items against the tray. After: the same reading also gives the Widgets button and the alignment; the host picks the side, computes that span and stacks the items from the matching end.

### Component Structure

**New files:** none in the products. Tests go into the existing test files.

**Modified files:**

- `crates/vitalis-core/src/settings.rs` - Decisions 1 and 2.
- `crates/vitalis-core/tests/settings_migration.rs`, `settings_restore.rs` - the default, absent, corrupt, reset and position cases.
- `native/windows/Platform/TaskbarProbeModel.h/.cpp` - `widgetsRect`, `centered`, the app area rule, settle comparison.
- `native/windows/Platform/TaskbarGeometry.h/.cpp` - the side and the two spans.
- `native/windows/Platform/WidgetLayout.h/.cpp` - stacking from the begin of the span.
- `native/windows/Platform/TaskbarRules.h/.cpp` - position text rule and side in effect.
- `native/windows/Platform/TaskbarSupport.h/.cpp` - reads the alignment (shared by both processes).
- `native/windows/Platform/GeneralPageModel.h/.cpp` - position patch, index and enabling rules, reset patch.
- `native/windows/Vitalis/Host/TaskbarProbe.h/.cpp` - snapshot fields and the registry notification.
- `native/windows/Vitalis/Host/TaskbarHost.h/.cpp` - position, side in effect, start failure.
- `native/windows/Vitalis/Host/CoreBridge.h/.cpp`, `App.h/.cpp` - the setting, the tray fallback, the first-run hint.
- `native/windows/VitalisSettings/GeneralPage.xaml.h/.cpp`, `AboutPage.xaml.h/.cpp`, `IRefreshablePage.h`, `SettingsWindow.xaml.h/.cpp` - card, icons, hint, window activation.
- `native/windows/Strings/{pt-BR,en-US}/Settings.General.resw`.
- `tools/gen-assets/data/ui-icons.json`, `src/ui_icons.rs`, and the generated `UiIcons.xaml` and `UiIconData.h`.
- `native/windows/Tests/*` for each changed rule.
- `design/vitalis-design-system/` (sprite, WindowsSettings, TaskbarWidget, README), `docs/user-guide.md`, `README.md`, `ARCHITECTURE.md`, `AGENTS.md`, `api.md`, `CHANGELOG.md`, `licenses/README.md`, amendments to ADR 0021 and ADR 0022.

### Component Relationships

`App` reads both settings through `CoreBridge` and gives the position to `TaskbarHost`. `TaskbarProbe` posts snapshots with the alignment. `TaskbarHost` asks `TaskbarRules` for the side, `TaskbarGeometry` for the span and `WidgetPlacer` for the items. The settings process shares only the pure rules and the alignment read.

### Data Flow

- **Position changed in Settings**: patch, core validates and stores, settings broadcast, `App::OnSettingsChanged`, `TaskbarHost::SetPosition`, new placement from the last snapshot.
- **Alignment changed in Windows**: registry notification, debounce, settle readings, snapshots with `centered`, side in effect, new placement.

## Implementation Approach

### User Story Mapping

**US-001 and US-002: default mode** - `settings.rs`, `App.cpp`. Testing: core tests for each row of the contract table; hands-on for a start with no data.

**US-003: left position** - `TaskbarGeometry`, `WidgetLayout`, `TaskbarRules`, `TaskbarHost`, `CoreBridge`, `App`. Depends on the core member. Testing: span and placer tests on both sides and on vertical taskbars; hands-on.

**US-004: Widgets button** - `TaskbarProbeModel`, `TaskbarProbe`, `TaskbarGeometry`. Testing: recorded layout of 2026-12-10 (Widgets at x 8), measured layouts of 2026-12-27, synthetic layout with Widgets near the tray; hands-on with the button on.

**US-005: icons and card** - `ui-icons.json`, `GeneralPage`, `GeneralPageModel`, strings. Testing: generator checks, page model tests, string parity, page renders in both themes.

## Integration Points

- Core settings JSON, through the existing `vt_settings_get` and `vt_settings_update`. No ABI change.
- Two Explorer registry values, read only.
- The existing settings broadcast between the two processes.

## Technical Constraints

- No new thread, no timer, no periodic read; nothing exists in tray mode (FR-022, ADR 0022).
- The probe thread never touches UI objects and never calls the core.
- `native/windows/Platform` holds no window code, and warnings are errors there.
- Every string exists in pt-BR and en-US. Generated files are written by `gen-assets` only.
- Tests come before the code they check.

## Risks & Mitigations

| Risk | Impact | Mitigation |
| --- | --- | --- |
| Widgets near the tray is not a direct child of the frame | The right position could still cover it | Hands-on check with a left-aligned taskbar and the button on. A failure changes only where the probe looks |
| Another element appears before Start | The left position could cover it | Hands-on check; the element table is the one place to extend |
| Existing users with no settings file change mode on update | Surprise | Accepted by the owner (D-001); stated in the changelog |
| Element names differ on other Windows 11 builds | Widget unavailable, single Vitalis icon | Existing behavior; documented as not verified |
| The first readings after an alignment change show a moving taskbar | Widget moves more than once within about 1 s | Same behavior as when app buttons move today |

## Open Questions

None for the owner. Two facts are checked during the hands-on phase: where the Widgets button is on a left-aligned taskbar, and that turning it on or off is noticed. The owner has to turn the button on in Windows Settings for that.

## Next Steps

1. Review this architecture.
2. Run `/codeadvisor-dev:plan`.
