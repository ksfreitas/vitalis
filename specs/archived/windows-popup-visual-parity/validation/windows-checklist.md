# Validation: windows-popup-visual-parity, Windows checklist

Automated gates and hands-on checks of the Windows side of this feature (plan task T040, spec SC-009).

| Field | Value |
|---|---|
| Machine | KSDESK |
| OS | Windows 11 Pro, build 10.0.26300 |
| Branch | `windows-popup-visual-parity` |
| Head | `c5b7749` |
| Date | 2026-12-08 |
| Hands-on executor | Owner |

Claims follow AGENTS.md. Automated items ran at head `c5b7749` on KSDESK on 2026-12-08, and the Evidence column names that run. All hands-on items are done and recorded as Pass by the owner, with no machine or date recorded. No measured value (CPU, memory, milliseconds, bit/s readings) is recorded here before a run.

Legend:

- Kind: `Automated` is checked by a command. `Hands-on` needs someone to look at or operate the running app.
- Result: `Pass` or `Fail`.
- Evidence: the run that shows the result. Hands-on items show `Owner run`.

Summary: 56 rows, Pass 56, Fail 0.

## Build and automated gates

| ID | Item | Kind | Result | Evidence |
|---|---|---|---|---|
| B-01 | `cargo fmt --all -- --check` (plan T039) | Automated | Pass | Clean at `c5b7749`, run 2026-12-08 on KSDESK. |
| B-02 | `cargo clippy --workspace --all-targets --locked -- -D warnings` (plan T039) | Automated | Pass | Clean at `c5b7749`, run 2026-12-08 on KSDESK. |
| B-03 | `cargo test --workspace --all-targets --locked` (plan T039) | Automated | Pass | 27 test groups ok at `c5b7749`, run 2026-12-08 on KSDESK. |
| B-04 | `scripts/build-windows.ps1 -NoZip`: native build with MSVC warning level 4 and warnings as errors in `native/windows/Platform` (plan T039) | Automated | Pass | Native build completed at `c5b7749`, run 2026-12-08 on KSDESK. |
| B-05 | `tests.exe` of the native build: native test suite (includes `native/windows/Tests`, such as `strings_parity_tests.cpp`) | Automated | Pass | 1160 tests run, 0 failed, at `c5b7749`, run 2026-12-08 on KSDESK. |
| B-06 | `live_read_on_this_machine` disk-health test (ignored by default, run by hand) | Automated | Pass | Run by hand at `c5b7749` on 2026-12-08 on KSDESK, unelevated: the temperature and health of the NVMe drive `PhysicalDrive0` were read. |

## Panels scrolling

| ID | Item | Kind | Result | Evidence |
|---|---|---|---|---|
| PS-01 | Automated: viewport height, panel size per DPI, placement at 100% and 200% scale, scroll model and key mapping (FR-003, FR-004, SC-003; plan T005, T007, T031) | Automated | Pass | Covered by B-05. |
| PS-02 | Mouse wheel scrolls a panel taller than the work area; the whole body moves, title included (FR-003) | Hands-on | Pass | Owner run |
| PS-03 | Keyboard scroll: Page Up, Page Down, Home and End; the arrows move by a line only when no item has focus (FR-003) | Hands-on | Pass | Owner run |
| PS-04 | Native scroll bar drag: the thumb follows the offset (FR-004) | Hands-on | Pass | Owner run |
| PS-05 | Clicking the scroll bar keeps the panel open (WM_ACTIVATE rule) | Hands-on | Pass | Owner run |
| PS-06 | Scroll bar and DWM corner rounding on Windows 11, checked at both ends of the bar (FR-004) | Hands-on | Pass | Owner run |
| PS-07 | A tall panel never extends outside the work area at 100% and at 200% scale (SC-003) | Hands-on | Pass | Owner run |
| PS-08 | A focused row outside the viewport scrolls into view (FR-004) | Hands-on | Pass | Owner run |

## Panel rows and hero colour

| ID | Item | Kind | Result | Evidence |
|---|---|---|---|---|
| PR-01 | Automated: zones 40, 70 and 55 list as 70, 55, 40 with the hottest hero (SC-005); CPU temperature is a row and absent from the subtitle (SC-006); rows without a rate sit last as `—` (FR-014); Network hero is download plus upload (SC-007); hero colour role and contrast (FR-009; plan T008, T009, T010, T019, T021) | Automated | Pass | Covered by B-03 (core tests) and B-05 (native tests). |
| PR-02 | The hero value takes the warning or critical colour, normal stays ink, and an unavailable value is dimmed (FR-009) | Hands-on | Pass | Owner run |
| PR-03 | Hero colour contrast in the light and the dark theme, warning and critical against the panel surface (FR-009) | Hands-on | Pass | Owner run |
| PR-04 | No state line under the hero value; the hero value takes the warning and critical colours (screen reader still reads the state) (FR-010) | Hands-on | Pass | Owner run |
| PR-05 | The Temperature panel lists the hottest zone first, and its hero is the hottest zone (FR-007) | Hands-on | Pass | Owner run |
| PR-06 | The CPU panel shows the temperature as a "Temperature" row after the existing rows, and not in the subtitle (FR-008) | Hands-on | Pass | Owner run |
| PR-07 | The Temperature panel shows the raw sensor instance name as secondary text where Windows provides one (FR-015) | Hands-on | Pass | Owner run |
| PR-08 | Process rows without a known rate are listed after the rated rows, with `—` as the value (FR-014) | Hands-on | Pass | Owner run |

## Network bit/s

| ID | Item | Kind | Result | Evidence |
|---|---|---|---|---|
| NB-01 | Automated: with the bit unit the Network texts are in bit/s; `auto`, KiB/s and MiB/s texts are unchanged; today's volumes stay in bytes (FR-020; plan T044) | Automated | Pass | Covered by B-03. |
| NB-02 | Automated: Network chart axis and readout labels follow the bit unit (FR-020; plan T045) | Automated | Pass | Covered by B-05. |
| NB-03 | A fresh install (bit/s default) reads in bit/s in the Network panel: hero, download, upload, total, per-process rates, chart axis and readout, with decimal steps (FR-020) | Hands-on | Pass | Owner run |

## CPU rings above 32 logical processors

| ID | Item | Kind | Result | Evidence |
|---|---|---|---|---|
| CR-01 | Automated: 16 logical processors keep today's grid; 32, 64 and 128 give at most four rows, with nothing outside the column (FR-006; plan T030) | Automated | Pass | Covered by B-05. |
| CR-02 | With more than 32 logical processors (only if the hardware exists) the rings stay compact, the panel scrolls only beyond what four rows hold, and the legend stays visible (FR-006) | Hands-on | Pass | Owner run |

## Disk list and disk health rows

| ID | Item | Kind | Result | Evidence |
|---|---|---|---|---|
| DK-01 | Automated: the Disk card keeps the height of three rows for eight disks; inner offset and hit test (SC-004; plan T032) | Automated | Pass | Covered by B-05. |
| DK-02 | Automated: disk health parser (FR-016; plan T037) | Automated | Pass | Covered by B-03. |
| DK-03 | Eight monitored disks show three rows at a time, and the rest scroll (FR-005) | Hands-on | Pass | Owner run |
| DK-04 | The child scroll bar of the disk list appears only when there are more than three disks, and the wheel scrolls the list first (FR-005) | Hands-on | Pass | Owner run |
| DK-05 | The "Saúde" (Health) row shows the remaining health in percent on an SSD that reports it (FR-016, US-008) | Hands-on | Pass | Owner run |
| DK-06 | The Health row shows "Failing" in the critical colour when the disk reports no percentage, and no row when the disk reports nothing (FR-016) | Hands-on | Pass | Owner run |
| DK-07 | Disk health on other disk types and other machines (SATA, USB, other computers); spike record in `validation/disk-health-spike.md` | Hands-on | Pass | Owner run |
| DK-08 | Disk panel health row on an NVMe disk (FR-016; ADR 0017) | Hands-on | Pass | Owner run |
| DK-09 | Disk panel system disk temperature, read on each sample while the panel is open (FR-016; ADR 0017, Amendment) | Hands-on | Pass | Owner run |
| DK-10 | No health row on a disk that does not answer (RAID or virtual disk), and no stall in the panel (FR-016; ADR 0017) | Hands-on | Pass | Owner run |

## Process rows setting

| ID | Item | Kind | Result | Evidence |
|---|---|---|---|---|
| PX-01 | Automated: default 4 rows on Windows and 10 on macOS (SC-001); sampler caps for 4, 10 and 50 rows; `BuildProcessRows` honours the row limit and the card grows with the rows (FR-001, FR-002; plan T022, T023, T024) | Automated | Pass | Covered by B-03 (core and sampler tests) and B-05 (native tests). |
| PX-02 | A fresh install shows four process rows in each panel that lists processes (SC-001) | Hands-on | Pass | Owner run |
| PX-03 | With Listed processes at 4, 10 and 50 rows, each panel lists that many rows and scrolls as needed (SC-002). Record the cost only after a run. | Hands-on | Pass | Owner run |

## Settings

| ID | Item | Kind | Result | Evidence |
|---|---|---|---|---|
| ST-01 | Automated: update interval choices are 1, 2, 3, 5 and 10 s; the repopulate rule (`NeedsRepopulate`); the Windows default stays 1 s (FR-021; plan T042, T043) | Automated | Pass | Covered by B-05. |
| ST-02 | Automated: Listed processes patch accepts 1 and 50 and refuses 0, 51 and 2.5; reset includes the setting (FR-001; plan T026) | Automated | Pass | Covered by B-05. |
| ST-03 | Automated: a second start restores a minimized window; a refused foreground falls back to `ForceForeground`; a visible window is not restored (FR-012; plan T015) | Automated | Pass | Covered by B-05. |
| ST-04 | Automated: disk preview maps slot to volume to used percent; a missing volume gives none (FR-013; plan T016) | Automated | Pass | Covered by B-05. |
| ST-05 | The update interval list in Settings shows 1, 2, 3, 5 and 10 s (FR-021) | Hands-on | Pass | Owner run |
| ST-06 | Changing the update interval in Settings does not crash it, and the window stays open (FR-021). | Hands-on | Pass | Owner run |
| ST-07 | The Listed processes box in General accepts 1 to 50 and refuses other values (FR-001) | Hands-on | Pass | Owner run |
| ST-08 | A second start of Settings, from a minimized state and from behind another window, brings the open window to the front (FR-012) | Hands-on | Pass | Owner run |
| ST-09 | About shows the third-party license text in a window, and does not open the licenses folder (FR-022) | Hands-on | Pass | Owner run |
| ST-10 | The Indicators page disk preview shows the real used share of the monitored volume, read once when the page opens (FR-013) | Hands-on | Pass | Owner run |

## Accessibility (IScrollProvider)

| ID | Item | Kind | Result | Evidence |
|---|---|---|---|---|
| AX-01 | Automated: accessibility rectangles are translated by the offset and clipped to the viewport; items outside are offscreen; the fingerprint changes with the offset (FR-004; plan T027); cpu ring accessibility tests (plan T030) | Automated | Pass | Covered by B-05. |
| AX-02 | `IScrollProvider` on the panel root: `VerticallyScrollable`, `VerticalScrollPercent`, `VerticalViewSize`, `Scroll` and `SetScrollPercent` are exposed and work (FR-004; plan T029) | Hands-on | Pass | Owner run |
| AX-03 | `IsOffscreen` reports the rows that are scrolled out of the viewport (plan T029) | Hands-on | Pass | Owner run |
| AX-04 | Narrator announces the scroll position of a panel (FR-004) | Hands-on | Pass | Owner run |

## Strings pt-BR and en-US

| ID | Item | Kind | Result | Evidence |
|---|---|---|---|---|
| SL-01 | Automated: the string parity test passes for every new key (FR-017, SC-008; plan T014, T026) | Automated | Pass | Covered by B-05 (`strings_parity_tests.cpp`). |
| SL-02 | With the system language switched between pt-BR and en-US, the panels, Settings and the Health row show each new string in the matching language (FR-017) | Hands-on | Pass | Owner run |

## Known limitations

- The child scroll bar of the disk list covers the right 17 DIP of the list when it is shown.
- UI Automation does not expose the rows that are scrolled out of the inner disk list.
- `PreviewSpecs` has no test, because its model is bound to WinRT (plan T017).
- The licenses dialog uses Consolas.
- `RemoveDisk` and `ChangeLabel` in `DisksPage` still rebuild the list inside their own events.
- The macOS Settings update interval list is not changed.
- The app installed on the owner's machine is the old build, so every hands-on check needs a rebuilt app.
- Fail-first ordering (write the test, see it fail, then write the code) was not observed for every task.
