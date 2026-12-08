# Changelog

All notable changes to this project are documented in this file. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses [Semantic Versioning](https://semver.org/).

## Unreleased

### Added

- Project scaffolding: Rust workspace, documentation and architecture decision records.
- Windows tray indicators: one icon per indicator for processor, graphics, memory, disk, network download and upload, temperature, GPU temperature and video memory. Each icon shows a label and a number, a bar or the last five samples, drawn at the pixel size of the display scale and the taskbar theme.
- Network tray icons with the `DN` and `UP` labels, a vector arrow, and the binary unit letter (`K`, `M`, `G`) shown with the number.
- Warning and critical states, with the state words in the tooltip and the panel, and a per-indicator switch for the alert color.
- Panels for each module, opened by a click or from the keyboard, with the current value, secondary numbers, a history chart with a range selector from 1 hour to 7 days, and the processes that use the resource most. One panel covers all GPUs.
- Keyboard use of the panels, with the range buttons and the chart, and the panel open from the keyboard.
- UI Automation names for the panel items, the header and the range buttons.
- Settings app: a separate, resizable window with General, Indicators, Disks, Optional and About pages, and a preview of the tray in light and dark taskbars.
- Disk selection: up to eight monitored disks, each with its own indicator slot and label.
- Crisp icon option for 100% scale, and a GPU tray mode that shows the busiest GPU or one icon per GPU.
- Persistent history in a fixed-size round-robin file, kept across restarts, with a per-indicator option to keep history while hidden.
- Optional readings, off by default: GPU frame rate (Windows, needs the Performance Log Users group) and network latency (ICMP echo to the default gateway or a host).
- Update check on About only, on opening it or on demand. It reports a newer release and never downloads or installs anything.
- Tray context menu, drawn with Direct2D, with Settings, About and Quit.
- A first-run message that explains how to pin icons on Windows 11.
- Packaging: a deterministic zip with a SHA-256 file, and per-user install and uninstall scripts that need no administrator rights.
- Optional elevated mode, off by default. The user turns it on in Settings and confirms the UAC prompt. Vitalis then starts elevated through a logon task with the highest privileges. The mode is needed only for the per-process network list. Not verified on hardware yet.
- Network unit option: automatic, KiB or MiB for the tray numbers of download and upload.
- Network panel: link speed on Ethernet and Wi-Fi standard, band and channel on Wi-Fi.
- CPU model and per-core readings in the CPU panel.
- Up time row in the CPU panel, next to User and System, shown as days:hours:minutes:seconds when the system reports it.
- Numbers and rates follow the decimal mark and digit grouping of the Windows region.
- Restore defaults on the General and Indicators pages.
- Keep history while hidden is on for every indicator by default.

### Changed

- `build-windows.ps1` also writes the app folder and the release zip; `-NoZip` skips the zip.
- Vitalis and its settings window use the integrated GPU by default (Windows per-app GPU preference); a choice made in Windows Graphics settings is kept.

### Fixed

- Settings window: the page content follows the window width instead of stopping at 1000 DIP.
- Elevated mode: Settings opened a Windows Explorer window instead of the settings window.
