# Changelog

All notable changes to this project are documented in this file. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses [Semantic Versioning](https://semver.org/).

## Unreleased

## 0.1.2 - 2026-12-27

### Added

- Windows: in taskbar mode, the widget can sit at the left of the taskbar, before the Start button and beside the Widgets button when it is on. Choose **Left** or **Right** in **Settings > General > Position on the taskbar** (`taskbar_position`). The left position needs a centered taskbar.
- Windows: icons for the Display, Position on the taskbar and Listed processes cards of the General page.

### Changed

- macOS: the popover opens and closes with the system transition, except with Reduce Motion on. A click on another item still replaces the popover at once.
- Windows: the panel fades in (150 ms) and out (100 ms), except with animation effects turned off in Windows. A click on another indicator replaces the panel, and the new one fades in.
- Windows and macOS: the settings window has the same size on both. It opens at 1100 x 800, smaller on a screen that cannot hold it, and its minimum is 760 x 560. On macOS it no longer has a maximum size.
- Windows: the right-click menu of the tray icons and of the taskbar widget is the WinUI 3 menu of telaviva-oled, with Settings, About, a divider before Quit, line icons and the system backdrop. The Direct2D menu is gone. On Windows 11 build 26300 at 125% scale, the menu opened with its rows, Escape and a click outside closed it, About opened the settings page and Quit exited.
- Windows: the first right click loads the WinUI 3 runtime into `Vitalis.exe`, and that memory stays until the app exits. Measured on 2026-12-27 on Windows 11 build 26300, private memory was 30.7 to 39.8 MB before the first right click and 88.1 to 93.4 MB after it, against 38.9 to 39.4 MB with the previous Direct2D menu.
- Windows: in the tray menu, Home and End move to the first and last row.
- Windows: if the tray menu cannot start, a system menu with the same three items appears.
- Windows: taskbar mode is no longer experimental and is the default on new installations on Windows 11. A user who never saved a setting moves to taskbar mode on update. An existing settings file keeps its choice, and one without a choice keeps the tray icons.
- Windows: at the right, the widget also keeps clear of the Widgets button.
- Windows: if the widget cannot be created, the tray icons of the indicators are shown.
- Windows: the first-run hint and the About page notice about tray icons appear only in tray mode.
- Windows: the toggle on the Indicators page is **Show**.

### Fixed

- Windows: in taskbar mode, the widget follows task buttons and tray icons that appear or leave while the taskbar is still moving them, at startup and after an auto-hide taskbar is shown, instead of staying over them.
- macOS (zip republished on 2026-12-28): the right-click menu of a menu bar item no longer closes as soon as the mouse button is released on macOS 27. It now opens when the button is released.
- macOS (zip republished on 2026-12-28): the window of Settings and About no longer opens behind the windows of other apps when macOS refuses to activate Vitalis. It stays above them until another app is activated.

## 0.1.1 - 2026-12-11

### Added

- Row charts: when the pointer rests on a value row of a panel, or the row gets keyboard focus, a floating chart opens with the history of that row. It has its own ranges, from 1 hour to 7 days, and shows the period peak, the minimum and the average. Process rows have no chart. On Windows and macOS.
- History for every numeric row of the monitored modules, also while their panels are closed. No process data is stored. On Windows, the readings that need the elevated mode are stored only while that mode is on.
- Background history interval setting, from 1 to 60 seconds and 10 seconds by default, in Settings, General, on Windows and macOS.
- Frequency row in the Processor panel on Windows and macOS, with one clock series for each core class that the platform reports.
- The history query reply gives the period minimum and average of each series.
- Design package: the `RowHoverGraph` component, with its README and preview, in en-US.
- Windows: experimental taskbar mode for Windows 11, chosen with the new `display_mode` setting (`tray`, the default, or `taskbar`) in **Settings > General**. In taskbar mode the indicators are drawn as one widget on the taskbar, with the macOS chart styles, and a single Vitalis icon stays in the notification area when the widget cannot show. The mode is off by default.

### Changed

- Processor panel: the CPU clock left the panel header on Windows and macOS. The header shows the processor name on Windows and the processor model on macOS.
- History file: the index is rewritten once per flush, and contiguous records are written as one run. The file format and the fixed size per series do not change (ADR 0005, amendment of 2026-12-09).
- Row charts: a floating chart opens on the range you chose last in a floating chart, kept until the app restarts, instead of going back to the panel's range. On Windows and macOS.
- Windows: the Power card of the Temperature panel lists its rows in the order the core sends them, largest first, so the total leads its components, as on macOS. It was listed last.
- Windows: choosing Quit in the tray menu also closes the settings process when it is still running, even without a visible window. It is asked to close first and ended after 2 seconds if it does not.
- Windows and macOS: the hands-on checks of version 0.1.1 are done, as reported by the owner on 2026-12-11.
- Windows: in taskbar mode the two network indicators are one row, Network, on the Indicators page of Settings, as on macOS. The row applies to both indicators, and moving it moves both. The settings file still keeps both entries.
- Windows: in taskbar mode, while a full-screen app or a borderless full-screen window hides the widget, the tray icons of the indicators are shown instead, and the taskbar widget comes back when it ends. The stored display mode does not change.

### Fixed

- Windows: without administrator rights the Network panel no longer reserves the room of the process list. The window opened tall because the first data of a panel has no process reason yet, and the height never shrinks while a panel is open.

## 0.1.0 - 2026-12-08

The macOS zip was published on 2026-12-08. The Windows zip was attached to the same release on 2026-12-09.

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
- Optional elevated mode, off by default. The user turns it on in Settings and confirms the UAC prompt. Vitalis then starts elevated through a logon task with the highest privileges. The mode is needed for the per-process network list and for the hardware sensors (temperatures, fans and power).
- Network unit option: automatic, KiB, MiB or bit/s for the tray numbers of download and upload. Bit/s uses decimal steps up to Tbit/s, with the lowercase letters `k`, `m`, `g` and `t`.
- Bit/s is the default network unit of new installations; existing installations keep their unit.
- Windows: the Network panel (hero, rates, total, per-process rates, chart peak and readout) follows the network unit. The day totals stay in bytes.
- Network panel: link speed on Ethernet and Wi-Fi standard, band and channel on Wi-Fi.
- CPU model and per-core readings in the CPU panel.
- Up time row in the CPU panel, next to User and System, shown as days:hours:minutes:seconds when the system reports it.
- Numbers and rates follow the decimal mark and digit grouping of the Windows region.
- macOS: the fan speeds are in the Temperature panel, below the zones, read from the System Management Controller while the panel is open. A Mac without fans shows no card.
- macOS: the Memory panel shows the memory pressure, as the state word (Normal, Warning or Critical) and the pressure in percent, from two public `sysctl` values read only while the panel is open.
- macOS: the CPU panel shows the processor power, and the Temperature panel has a Power card with the power of each component and of the whole system, from the IOReport Energy Model and the SMC key `PSTR`. A reading that is not available is left out, never shown as zero. Both sources are read only while their panel is open (ADR 0007).
- macOS: the GPU temperature falls back to the SMC `Tg` keys when the HID services have no GPU sensor.
- macOS: the Disk panel shows the temperature of the internal volume (NAND sensors), and the Memory panel shows the memory temperature from the SMC `Tm` keys. Each is read only while its panel is open.
- macOS: the CPU panel names the core classes by the kernel's level names, Super, Performance and Efficiency, with one legend line per class the Mac has.
- Restore defaults on the General and Indicators pages.
- Keep history while hidden is on for every indicator by default.
- macOS samplers behind the sampler trait: processor usage, clusters and frequency, memory, disk, network, graphics usage, memory in use, clock and power, temperatures, processes and latency. The graphics clock and power and the temperatures use private macOS interfaces, and each reading reports an unavailable state when its interface fails.
- macOS menu bar app in Swift and AppKit: one status item per indicator, popovers with the history and the range selector opened by a click, and an item menu with Settings, About and Quit.
- macOS Settings window with General, Indicators, Disks, Optional and About pages. It starts at login through `SMAppService`, and its update check asks the `ksfreitas/vitalis` releases.
- macOS Network panel: the list of the processes that use the network, from the private NetworkStatistics framework (ADR 0007), without administrator rights. It exists only while the panel is open, and the card stays hidden when the framework is not available.
- macOS packaging: `scripts/build-macos.sh`, `packaging/macos/build-app.sh` (an ad-hoc signed zip with a SHA-256 file, not notarized) and `packaging/macos/smoke-test.sh`.
- macOS Disk panel: the health of the solid-state disk when it reports one, as the health that remains in percent (for example `Health 97%`), and the word Failing in the critical color for a failing disk that reports no percentage. It uses the public NVMe SMART plug-in of IOKit (ADR 0013), reads once when the panel opens and then at most every ten minutes, and shows no row when the disk reports nothing.
- macOS menu bar charts: an item offers the chart ("Label and chart"), drawn at one width (32 pt) and one resolution (30 points per series). A stored bar, column or read/write style is drawn as the chart. The SSD draws a mirrored write (above) and read (below) chart. Upload and download are one item, with one Settings row, when both are visible; the text style draws the two lines without a chart.
- macOS menu bar styles: the SSD offers the ring, the memory offers the chart and the ring, and the temperature offers the chart and the ring; the temperature keeps the glyph as its default.
- macOS temperature and GPU temperature chart and ring: the scale is 0 to 95 °C by default, and each item's options set its own minimum (-20 to 100 °C) and maximum (20 to 150 °C), at least 20 °C apart. Windows keeps 20 to 100 °C.
- macOS Temperature panel: readable names for the processor sensors in pt-BR and en-US, with the raw sensor name kept as secondary text, and the Wi-Fi module temperature (SMC key `TW0P`) as one more zone when the Mac reports it.
- macOS Network panel: the Wi-Fi module temperature (SMC key `TW0P`, community-documented) as the tail of the Wi-Fi line, read only while the panel is open and only on a Wi-Fi link (ADR 0007).
- macOS detail panels: the `process_rows` setting (Settings, General, Panels; from 1 to 50, default 10) sets how many processes each panel lists, and the list scrolls past the visible rows.
- macOS Settings: **Show in Dock** (Settings, General, Startup; off by default) adds a Dock icon to the menu bar app, and the menu bar item stays.
- Update check repository: the build constant is `ksfreitas/vitalis`, so About and, on macOS, the automatic check ask the releases of this repository.
- Windows setting **Listed processes** in Settings, General: how many processes each detail panel lists, from 1 to 50, 4 by default.
- Windows panels scroll with the system scroll bar when they are taller than the work area. The mouse wheel, the Page Up, Page Down, Home, End and arrow keys, and the UI Automation scroll pattern move them.
- CPU temperature as a row in the CPU panel on Windows.
- Process rows without a rate yet are listed last, with a dash, on Windows.
- The Network panel hero shows the sum of download and upload on Windows.
- The About page of Settings shows the third-party license text in a window, instead of opening the licenses folder.
- The update interval list offers 3 s on Windows.
- Disk panel on Windows shows three disks at a time and scrolls the rest; the card keeps one height for up to eight disks.
- Disk panel on Windows: the health that remains of an NVMe SSD, as `Health 97%`, and the temperature of the system disk, read through the storage interface without administrator rights (ADR 0017); the word Failing in the critical color for a failing disk with no percentage; no row when the disk reports nothing. Verified only on the development machine's NVMe disk; a RAID virtual disk reports nothing.
- Windows Temperature panel: the processor die, motherboard and memory module temperatures and the motherboard fans, read with the elevated mode, in cards laid out as on macOS.
- Windows power by component in the Temperature and CPU panels, read from the Windows Energy Meter and NVML: the processor package, the processor cores, the memory and the NVIDIA graphics cards. The GPU panel shows the power of its NVIDIA graphics card from NVML. A "Total (measured)" line adds only the measured parts, and a System line appears only where the machine reports one.
- Windows per-disk temperature: the Disk panel shows the temperature of each disk whose drive reports one, not only the system disk.
- Windows Settings shows the state of the sensor driver under the elevated-mode switch.
- Bundled PawnIO 2.2.0 driver and its signed modules, used for reads plus the index and select writes that reading needs, with their licence and provenance records and ADR 0018.

### Changed

- macOS: the default refresh interval is 3 seconds (Windows keeps 1 second, and an interval already stored is kept).
- macOS: while a popover is open, the app samples and redraws once per second, whatever the refresh interval. When the last popover closes, it returns to the configured interval, and a fresh sample is taken right after a popover opens.
- Windows: while the panel is open, the app samples and redraws once per second, whatever the update interval. When the panel closes, it returns to the configured interval.
- `build-windows.ps1` also writes the app folder and the release zip; `-NoZip` skips the zip.
- Vitalis and its settings window use the integrated GPU by default (Windows per-app GPU preference); a choice made in Windows Graphics settings is kept.
- macOS panels: the state line is no longer drawn (the state is still spoken), the subtitle sits under the title, the hero takes its state color, and the Network panel is one item with the sum of download and upload as its hero.
- macOS Temperature panel: the Power card is ordered from the largest to the smallest power, the total and the system power included.
- macOS Settings window: the content column stays at most 560 pt wide (640 pt on Barra de menus), as the design sets it, and the window resizes between 820 x 520 and 956 x 1200 pt, so it no longer grows far past its content.
- macOS: memory is returned to the system after the Settings window or a popover closes.
- macOS item options sheet: the sheet scrolls when its content is taller than the window allows, and the header and the footer stay in view.
- macOS detail panels: the process lists are sorted largest first, and rows whose rate is not known yet come last; the Temperature panel lists the zones from the hottest and the fans from the fastest. Windows keeps its four-row lists.
- macOS Settings window: choosing Settings from the menu brings an open window to the front on the first click, also when it is minimized, behind other windows or while the menu is still closing.
- macOS panels: the Disk panel lists three volumes and scrolls the rest, and a panel taller than the popover scrolls instead of cutting its bottom.
- macOS panels: the processor and Wi-Fi temperatures are shown as a row in the details card, like memory and disk, instead of in the subtitle.
- macOS menu bar: each item has the fixed width of its image, an item whose content did not change is not drawn again, chart images are no longer kept in the cache, only a colored item watches the appearance, an image with the same pixels as the one shown is not assigned again, and the tooltip and the label are written only when their text changes.
- macOS: the latency probe stops while the app is paused (display off, session lock or sleep) and starts again on the first tick after the resume.
- macOS: the automatic update check is on by default. It only checks and tells you; it does not install. Turn it off in About.
- macOS: the menu bar items are drawn into a layer with the `tray-ink` color of the menu bar, the disk chart asks its history once per bar and the die temperature reads only the hottest sensors while no panel lists them, to lower the CPU cost of each update (ADR 0014).
- Windows: the Temperature panel lists the zones from the hottest, instead of in sensor order.
- Windows: the hero value of a panel takes the warning or critical color when its state is one of them.
- Windows panels no longer draw the state line under the value, as on macOS. The value takes the state color, and the state is still read by screen readers and shown in the tray tooltip.
- Windows: a second start of Settings brings the open window to the front, also when it is minimized.
- Windows: the disk preview in **Settings > Indicators** shows the real used share of each monitored volume, read when the page opens, instead of a fixed sample.
- Windows: the CPU panel draws compact core rings above 32 logical processors, in about four rows.
- Windows: turning on the elevated mode installs the bundled sensor driver when it is missing or older than 2.2.0. The installer copies the driver files, and the uninstaller removes the driver only when Vitalis installed it.
- Windows: the Temperature panel shows "Requires the elevated mode" when the processor temperature needs the elevated mode.
- Windows: the Temperature panel rows no longer show the sensor id.

### Fixed

- Settings window: the page content follows the window width instead of stopping at 1000 DIP.
- Elevated mode: Settings opened a Windows Explorer window instead of the settings window.
- macOS menu bar: the disk chart redraws on every tick, not only when its text changes.
- macOS: a pause releases the panel-only and process readers as well as the latency probe, and they open again on the first tick after the resume.
- macOS Settings: the Disks page shows the real size of each volume, and a volume unplugged during the session shows as disconnected.
- macOS Settings: the disk preview shows the real used share of the monitored volume instead of a fixed sample of 88%.
- Windows: Settings closed when the update interval was changed. The interval list was rebuilt inside its own selection event. It is now rebuilt after the event, and the Disks and Optional pages defer their updates the same way.
- Windows: the GPU panel process list follows the **Listed processes** setting.
- Windows: a panel starts at the top when you switch to another panel while one is open, instead of keeping the scroll position of the previous panel.
- Windows: the license window shows a license file only up to 1 MiB; a larger file shows the missing-file text, so the Settings window cannot freeze on it.
- Windows: a zone with an empty sensor name no longer gets an empty label in the Temperature panel.
- Windows: Settings showed the elevated mode switch off while Vitalis ran elevated.
- Windows: the Temperature indicator is available on machines without ACPI thermal zones when the elevated mode is on, the processor is supported and the sensor driver files are present. Without elevation the Settings row says that the elevated mode is required. A processor power read error no longer discards a valid processor temperature read in the same tick.
