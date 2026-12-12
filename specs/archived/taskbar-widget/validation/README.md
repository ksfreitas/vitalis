# Validation records: Taskbar widget

This folder holds the hardware validation records of the taskbar widget feature. Nothing is claimed as verified until a record here says so, with Pass or Fail per item.

## Records

| File | What it records | Plan task |
|------|-----------------|-----------|
| `spike-record.md` | Hardware spike of Phase 1, with the JSON files in `spike/` | Phase 1 (hardware spike) |
| `rendering-parity.md` | Side-by-side comparison with the macOS goldens | T047 |
| `hands-on.md` | Placement, auto-hide, fullscreen and the display matrix | T069, T073, T077, T078 |
| `resources.md` | CPU, memory, wakeups, threads and windows in tray mode versus taskbar mode | T079 |

## Format

Every record starts with a header that names:

- the machine name
- the Windows build
- the date
- the tester

After the header, each record has a table with one row per item and these columns:

| Item | Result | Notes |
|------|--------|-------|

The result is `Pass`, `Fail` or `Not verified`. An item that the build or the machine cannot exercise is recorded as `Not verified`, with the reason in the notes. Measured values are written only after a run.
