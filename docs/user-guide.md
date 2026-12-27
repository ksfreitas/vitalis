# Vitalis user guide

This guide describes the Windows app as it is in this repository. The macOS app is implemented, and the last section of this guide lists what differs or is new on macOS. The hands-on macOS checks of version 0.1.0 are done and recorded as Pass. The hands-on macOS checks of version 0.1.1 are done, as reported by the owner on 2026-12-11. The records in [`specs/archived/popup-history-storage/validation/`](../specs/archived/popup-history-storage/validation/) still list their rows as recorded, some of them Partial or Not run, and no measured value is recorded for the rest. The macOS app is released as v0.1.0 for Apple Silicon and macOS 14 or later. Since 2026-12-09 the Windows zip is attached to the same release. Version 0.1.1 adds the row charts, the history of every numeric row and the Frequency row on both platforms. The Windows install and uninstall steps are in [Install on Windows](#install-on-windows) and [Uninstall on Windows](#uninstall-on-windows), and the macOS steps are in the [macOS section](#macos) at the end of this guide.

**Status.** The Windows app is implemented. The hands-on checks of version 0.1.0 are done and recorded as Pass. The row charts, the Frequency row and the background history interval of version 0.1.1 are built on Windows. The Windows build ran as follows. It built clean at warning level 4. `tests.exe` ran with 19 known failures that also fail on the tree before this work (tray golden pixel differences of the tray font on that machine). The offscreen panel renders were compared. On 2026-12-11, `render-panels.ps1` and `run-panel-check.ps1` both passed, the second for the CPU module only, as [`windows-2026-12-10.md`](../specs/archived/popup-history-storage/validation/windows-2026-12-10.md) records. Their hands-on checks are done on both platforms, as reported by the owner on 2026-12-11. The records in [`specs/archived/popup-history-storage/validation/`](../specs/archived/popup-history-storage/validation/) still list their rows as recorded, some of them Partial or Not run, and no measured value is recorded for the rest. The validation records in [`specs/archived/vitalis-system-monitor/validation/`](../specs/archived/vitalis-system-monitor/validation/) show which checks have run and what they found.

## What Vitalis is

Vitalis is a small system monitor for the Windows taskbar widget (the default on Windows 11), for the Windows notification area next to the clock, and for the macOS menu bar. In tray mode, each enabled indicator is one square icon. It shows one live reading: processor, graphics, memory, disk, network download, network upload or temperature.

Clicking an icon opens a panel. Pressing Enter or Space on a focused icon does the same. Hovering over an icon shows its tooltip. The panel shows the current value and a history chart. For the processor, graphics, memory and disk, it also lists the processes that use the resource most.

Vitalis has no main window. Settings, About and Quit are in the tray menu, which opens with a right-click on an icon or on the widget. On Windows, Quit also closes the Settings app if it is still running, and ends it after 2 seconds if it does not close.

Vitalis is built to be light. It reads only what a visible indicator or an open panel needs. A disabled indicator is not sampled, has no timer, writes no history and makes no network request. This is implemented, and a run with every indicator hidden measured only the CPU. The measured cost is recorded in [`validation/resource-baseline.md`](../specs/archived/vitalis-system-monitor/validation/resource-baseline.md).

## Requirements

- Windows 10 version 22H2 or Windows 11, 64-bit.
- macOS: an Apple Silicon Mac (arm64) with macOS 14 or later.
- No administrator rights by default. The optional elevated mode, which is off by default, runs Vitalis with administrator rights. See [Elevated mode](#elevated-mode-optional). Vitalis installs no service. The elevated mode can install one read-only sensor driver, see [Hardware sensors on Windows](#hardware-sensors-on-windows).

## Install on Windows

Vitalis for Windows is distributed as a zip file and a SHA-256 file. The Windows zip is in the [v0.1.1 release](https://github.com/ksfreitas/vitalis/releases/tag/v0.1.1). It can also be built from the repository (see the README, [Build and test](../README.md#build-and-test)). The macOS app is in the v0.1.0 release, and its steps are in the [macOS section](#macos).

1. Get `Vitalis-<version>-win-x64.zip` and `Vitalis-<version>-win-x64.zip.sha256` from the [v0.1.1 release](https://github.com/ksfreitas/vitalis/releases/tag/v0.1.1), or from your own build.
2. Check the zip. In PowerShell, run `Get-FileHash -Algorithm SHA256 .\Vitalis-<version>-win-x64.zip`. Compare the hash with the first word in the `.sha256` file.
3. Extract the zip to a folder of your choice.
4. In the extracted folder, run the installer:

   ```powershell
   powershell -NoProfile -ExecutionPolicy Bypass -File .\Install-Vitalis.ps1
   ```

   Add `-Start` to start Vitalis when the install finishes.

The installer works for your user account only:

- It copies the app to `%LOCALAPPDATA%\Programs\Vitalis`. `-InstallDir` chooses another folder, which must be inside your user profile.
- It creates a Start menu shortcut named Vitalis. `-NoStartMenuShortcut` skips it.
- It adds the Vitalis value to the `HKCU` Run key, which starts the app at sign-in. `-NoRunValue` skips it.

Running the installer again upgrades the files in place. It keeps the sign-in choice you made in the app.

The zip is not code-signed yet, so Windows may show a warning about an unknown publisher.

### Start at sign-in on Windows

Vitalis starts at sign-in after a first install. To turn that off, open **Settings**, go to the **General** page and clear **Start with Windows**. The app adds or removes its startup entry the next time it starts or reloads its settings.

### Uninstall on Windows

From the install folder (by default `%LOCALAPPDATA%\Programs\Vitalis`), run:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\Uninstall-Vitalis.ps1
```

The uninstaller stops Vitalis and removes the program files, the Start menu shortcut and the sign-in entry. It keeps your settings, history and log in `%LOCALAPPDATA%\Vitalis`. Add `-RemoveUserData` to delete that folder too. If Vitalis installed the sensor driver for the elevated mode, the uninstaller removes it too. A PawnIO that another program installed stays. See [Hardware sensors on Windows](#hardware-sensors-on-windows).

## Show the icons on Windows 11

In tray mode, and on Windows 10, Vitalis shows its indicators as tray icons. Windows 11 can hide new notification area icons. In tray mode, the first time Vitalis has icons to show, it displays a message that says so. To make the icons visible, use either of these:

- Open **Settings > Personalization > Taskbar > Other system tray icons** and turn Vitalis on. This is the path the Vitalis message gives.
- Open the hidden icons menu next to the clock and drag the Vitalis icon to the taskbar.

## Taskbar mode

Taskbar mode draws the indicators on the taskbar instead of in the notification area. It is the default display mode. A new installation starts in this mode, and a user who has never saved a setting moves to it when Vitalis updates. A settings file saved before this default keeps **Tray icons** until you choose **Taskbar**.

### Choose the mode

Open **Settings**, go to the **General** page, and in the **Display** card choose **Taskbar**. Choose **Tray icons** to go back. Your other settings stay as they are when you switch.

The option needs Windows 11. On Windows 10 it is shown disabled, with the reason. The tray icons show, and the stored choice is kept.

### Position on the taskbar

Open **Settings**, go to the **General** page, and in the **Position on the taskbar** card choose **Left** or **Right**. The default is **Right**.

- **Left**: the widget sits before the Start button. When the Windows Widgets button is on, the widget sits after it.
- **Right**: the widget sits next to the notification area. When the Widgets button is there, the widget ends before it.

On a vertical taskbar, **Left** is the top end and **Right** is the bottom end. The card is disabled in tray mode. It is also disabled, with a note, on a Windows taskbar aligned to the left. The choice is kept, and the widget shows at the right until the taskbar is centered again.

### What the widget shows

With taskbar mode on, the indicators you have turned on are drawn in one widget on the taskbar, at the position you choose in [Position on the taskbar](#position-on-the-taskbar). The widget uses the chart styles of the macOS menu bar. On a taskbar at the bottom or the top of the screen, the indicators sit side by side. On a taskbar at the left or the right, they stack. The widget follows the taskbar on each edge. It is drawn on the taskbar of the primary monitor only.

Choose the style of each indicator in **Settings > Indicators**, under **Style**. In taskbar mode the list offers these styles:

- **Label and chart**: the label and a chart of recent values.
- **Ring and value**: a ring that shows the level, with the value.
- **Icon and value**: the icon of the indicator, with the value.
- **Text only**: the label and the value as text, with no chart.
- **Read and write**: a mirrored chart of the read and write rates of a disk.

Each indicator offers only the styles that suit it. Processor, graphics, memory and temperature offer label and chart, ring and value, icon and value, and text only. Disk offers read and write, ring and value, icon and value, and text only. Network offers label and chart and text only.

Download and upload share one item when both are shown. Its chart is mirrored, with upload above and download below.

### When the widget is not shown

If the widget cannot be created, the indicators show as tray icons until Vitalis starts again. The stored mode does not change.

If the widget is unavailable for another reason, if no indicator fits beside the notification area, or if Explorer does not expose the taskbar elements that Vitalis needs, Vitalis shows one Vitalis icon in the notification area instead. In that case the indicators have no tray icons of their own. The Vitalis icon is the only one, and its clicks open the Vitalis menu, so you can open **Settings** or quit. The steps in [Show the icons on Windows 11](#show-the-icons-on-windows-11) apply to this icon.

When there is room for only some indicators, the widget drops the last ones in your order and keeps the first ones. When apps, tray icons or the clock change, the widget moves or drops indicators so that it does not cover them. A dropped indicator comes back when its space stays free for a short moment. When there is room for none, the widget disappears and the Vitalis icon takes its place.

### Full-screen apps and auto-hide

- The widget hides while a full-screen app, a video in full screen, a game in a borderless full-screen window or a presentation runs on its monitor. It shows again when they end. While it is hidden for this reason, it draws nothing. The tray icons of the indicators are shown instead, and they go away when the full-screen app ends. Vitalis has no list of exceptions.
- The widget never takes keyboard focus and does not activate.
- When the taskbar is set to auto-hide, the widget fades out quickly as the taskbar starts to hide. When the taskbar shows again, the widget waits until it is fully visible and stable, then fades in.
- The widget stays above the taskbar, also while the Start menu or Search is open.

### Clicks and limits

- Click an indicator in the widget to open its panel. The panel opens next to the widget.
- Right-click the widget to open the same menu as the tray icons.
- The widget never takes keyboard focus, so it cannot be reached with the keyboard alone. For keyboard use of the panels, switch to tray icons.

## Indicators

In tray mode, each indicator has its own icon. The label is at the top and the reading is below it.

| Indicator | Tray label | Shows | On by default | Warning / critical |
|---|---|---|---|---|
| Processor | `CPU` | total usage | yes | 70% / 90% |
| Graphics | `GPU`, or `GPU0` to `GPU3` | usage of the busiest GPU, or of each GPU | yes | 70% / 90% |
| GPU temperature | `GTP` | hottest GPU temperature | no | 80 °C / 90 °C |
| Video memory | `VRAM` | video memory used, busiest GPU | no | 70% / 90% |
| Memory | `MEM` | used | yes | 70% / 90% |
| Disk | `SSD`, or your own label | occupied space | yes, for the system disk | 70% / 90% |
| Network download | `DN` | received rate | yes | none |
| Network upload | `UP` | sent rate | yes | none |
| Temperature | `TMP` | processor temperature on Windows when it is reported, otherwise the hottest sensor | no | 80 °C / 95 °C |

Vitalis has no battery indicator: the system already has a native one. You can change the thresholds of each indicator in **Settings > Indicators**.

Up to eight disks can be monitored. Disk 0 is the system volume. See [Disks](#disks).

### Icon styles

In tray mode, and on Windows 10, each indicator can use one of three styles, chosen in **Settings > Indicators > Style**:

- **Number**: the label and the number.
- **Bar**: the label and a horizontal bar that shows the level.
- **Columns**: the label and the last five samples as columns.

The network icons show the value with a unit letter glued to the number, in the same size. Byte rates use capital letters: `K` is KiB/s, `M` is MiB/s and `G` is GiB/s. For example, `25K` is 25 KiB/s. Bit rates use lowercase letters: `k` is kbit/s, `m` is Mbit/s, `g` is Gbit/s and `t` is Tbit/s. For example, `12m` is 12 Mbit/s, and `12M` is 12 MiB/s. The arrow in front of `DN` or `UP` is drawn by the app. In **Settings > Indicators** the unit of **DN** and **UP** can be **Automatic**, which picks KiB/s, MiB/s or GiB/s from the rate, or it can be fixed to KiB/s, MiB/s or **bit/s**. A rate whose number would need four digits in a fixed KiB/s or MiB/s is shown in the automatic unit. A fixed **bit/s** stays in bits: 1000 kbit/s reads `1m`. A new installation starts with bit/s. An existing installation keeps the unit it has, and one that never chose a unit stays on **Automatic**.

Byte units are binary (KiB, MiB, GiB). Bit units are decimal, in steps of 1000 (kbit/s, Mbit/s, Gbit/s, Tbit/s), as link speeds are: 1 Mbit/s is 1000 kbit/s. The tooltip of a network indicator reads in bit/s when its unit is bit/s, for example `12.4 Mbit/s` in English or `12,4 Mbit/s` in Brazilian Portuguese. Numbers follow the Windows regional format: the decimal mark and the thousands separator of your region (for example `14.776 KiB/s` in Brazilian Portuguese). The digits inside the tray icon have no thousands separator.

### Colors and state words

- A value at or above the warning threshold takes the warning color. A value at or above the critical threshold takes the critical color.
- Only the number changes color. The label does not.
- The state is also written in words, in the tooltip and for screen readers:
  - **Normal**: below the warning threshold.
  - **Warning**: at or above the warning threshold.
  - **Critical**: at or above the critical threshold.
  - **Unavailable**: the reading cannot be taken. The panel gives the reason.
  - **No alert**: the rates (network) have no thresholds.
- **Color the value on alert** in **Settings > Indicators** turns the color off for one indicator. The state words stay in the tooltip and for screen readers.

## Panels

Click an indicator to open its panel, or press Enter or Space on a focused indicator. Hovering over an indicator shows only its tooltip. The panel closes when you click outside it, press Esc, or click the same indicator again. An open row chart closes first when you press Esc, see [Keyboard](#keyboard). Moving the pointer away from the panel does not close it. A panel taller than the work area of the screen scrolls. Use its scroll bar, the mouse wheel or the keys listed under [Keyboard](#keyboard).

On Windows the panel fades in, in 150 ms, and fades out, in 100 ms, without moving. A click on another indicator replaces the panel, and the new one fades in. With **Animation effects** off (Windows Settings, Accessibility, Visual effects), the panel appears and disappears at once. The hands-on checks of the fade have not run. For macOS, see [What differs on macOS](#what-differs-on-macos).

Every panel has:

- the current value, in the color of its state: the warning or critical color, or the normal text color when it is normal; an unavailable value is dimmed. The panel draws no state line under the value. Screen readers read the state word, and the tray tooltip shows it;
- secondary numbers;
- a history chart with the range buttons **1 hour** (the default), **6 hours**, **12 hours**, **24 hours** and **7 days**. Each start of Vitalis selects 1 hour; a range you choose stays selected while Vitalis runs. Hovering over the chart shows the time and the value of each series at that point;
- **Period peak**, the highest value in the selected range.

The CPU, graphics, memory and disk panels also list the processes that use the resource most. **Listed processes** in **Settings > General** sets how many, from 1 to 50: four by default on Windows, and 10 by default on macOS (see the macOS section). A process whose rate is not known yet is listed last, with a dash. A process list is collected only while its panel is open. When a list has no process to show, its card keeps its height and shows one line that says so, for example **No process using the GPU**.

| Panel | What it shows | Chart |
|---|---|---|
| Processor | Total usage, user and system. **Up time**, the time since Windows started, as days:hours:minutes:seconds (for example 1:22:15:20). The row needs no setting, shows while the panel is open, and is left out when the uptime cannot be read. Efficiency and performance core usage on processors that have both kinds. **Frequency** when available, as one row. On Windows, the processor temperature is a row of the card when the sensor reports it, and the processor power is a **Power** row when Windows reports it. The header shows the processor name. The clock is the **Frequency** row, on Windows and on macOS, and it is not in the header. A ring card shows one ring per logical processor, with efficiency cores in one color and performance cores in another. Process list. | stacked bars |
| Graphics | Up to four GPUs in one panel. Each has its name, its kind (Integrated or Discrete), usage, memory used and total, and temperature, clock, power and fan when the driver reports them. The frame rate row appears when that reading is on. Process list. | one line per GPU |
| Memory | The used percentage, and the numbers **In use**, **Cached**, **Free**, **Committed** and **Page file**. The header shows the installed memory, its type and its configured speed, and the CAS latency is not shown because Windows exposes it only through a driver. Process list. | stacked bars |
| Disk | Occupied space, free space (**available**), **Read** and **Write** rates. Process list. On Windows, three disks are shown at a time and the rest scroll inside the card. Each NVMe disk whose drive reports its health gets a **Health** row, such as `Health 97%`, or **Failing**. Each disk whose drive reports a temperature shows it in its own row, and a RAID array shows none. The reads were checked on the development machine's NVMe disk only. | mirrored bars: read above the axis, write below |
| Network | Download and upload rates, the connection type (Wi-Fi, Ethernet, Cellular or Other connection), the connected state, **Today** received and sent totals, and **Latency** when that reading is on. The processes that use the network are listed when the elevated mode is on. While the panel is open, a **Link speed** row shows the link speed of an Ethernet connection, for example `1 Gbps`, and a **Wireless** row shows the Wi-Fi standard, band and channel, for example `Wi-Fi 6E · 6 GHz · channel 37`. A row is left out when Vitalis has nothing to show for it. | mirrored bars: received above, sent below |
| Temperature | The hero shows the processor temperature when Windows reports it, otherwise the hottest zone. Below it, the zones are listed from the hottest, with up to 14 rows and then a scroll. A **Fans** card lists the fans, fastest first, when they report a speed. A **Power** card lists the power of each measured component and the total, largest first. A card appears only when it has data, and the Power card appears even when no temperature is reported. See [Hardware sensors on Windows](#hardware-sensors-on-windows). | stacked bars |

**Row charts.** When the pointer rests on a value row of a panel, or the row gets keyboard focus, a small chart opens beside the panel with the history of that row. It has the range buttons **1 hour**, **6 hours**, **12 hours**, **24 hours** and **7 days**, starts on the range of the panel until you choose a range in a floating chart and then on the range you chose last, kept until Vitalis restarts (in memory only, never on disk), and shows the **Period peak**, the **Minimum** and the **Average**. The value rows of the Processor, Memory, Disk, Network, Graphics and Temperature panels have a chart when they carry history, including the zone, fan and power rows of the Temperature panel. The Graphics table fields (usage, video memory, temperature, clock, power and fan) and the disk list rows (used space) have a chart too. A highlighted row shows a small chart icon at its right end. Process rows have no chart, and neither have the per-core rings, the up time, the text rows (such as the link and the health rows) and the network **Today** totals. A period without data shows as a gap, never as zero. The chart opens to the left of the panel, or to the right when there is no room, and it does not take focus from the panel. It stays open while the pointer is on the row or on the chart, and closes 200 ms after the pointer leaves both, unless the row has keyboard focus (a focused row keeps its chart open until Esc, another row or the panel closes). The minimum is the lowest of the averages that Vitalis stores for the range, and the average is the mean of those averages. The keys are in [Keyboard](#keyboard). The section [Row charts and history on macOS](#row-charts-and-history-on-macos) describes the chart on macOS, which has the same features.

**History while a panel is closed.** Vitalis stores the history of every numeric row of the modules it monitors, also while their panels are closed, and stores no process data. The readings that only an open panel showed before are taken once per background history interval, set in **Settings > General**. Readings that need the elevated mode, such as power, fans and the hardware sensors, are stored only while that mode is on. Otherwise their rows show the unavailable state and their charts show gaps.

**Frequency.** The processor clock is a **Frequency** row of the Processor panel, with one clock series for each core class that the system reports. The row's chart shows every series, each with its own color and legend entry.

The totals on the network panel start at zero at local midnight. They are kept across restarts.

The network panel lists the processes that use the network, most first, with the rate each one receives and the rate it sends; that card needs the elevated mode, and without it the panel shows the day totals only.

The hero of the Network panel is the sum of the download and upload rates. The rates in the panel (the hero, the download and upload rows, the per-process rates, and the chart peak and readout) follow the network unit of **DN** in **Settings > Indicators**, or of **UP** when DN is hidden and UP is shown. In bit/s they use decimal steps, for example `850 kbit/s`. The day totals stay in bytes.

The disk header shows the free space of all the listed disks, and it reads **at least** before the total when a disk has no known free space.

When Windows does not report the installed memory size, the memory header shows the total memory instead.

Process rates are shown in full, such as 1.023,9 MiB/s, and the labels and values of the numbers and the cores legend share one baseline.

### Keyboard

- Move focus to an indicator and press Enter or Space to open its panel.
- **Tab** moves through the range buttons, the chart, the disk list of the Disk panel, and then each row that has a chart. **Shift+Tab** moves backward.
- **Left** and **Right** move between the range buttons. **Home** and **End** go to the first and the last one.
- **Space** or **Enter** selects the range button that has focus.
- On a row that has a chart, **Left** and **Right** change the range of its chart. A row that has a chart gives screen readers the help text "Shows the history chart".
- **Esc** closes an open row chart first. A second **Esc** closes the panel.
- In the Disk panel, the disk list is a keyboard stop too: Tab enters it at the selected disk, Up and Down move between the disks, Home and End go to the first and the last, and Enter or Space selects the focused disk.
- When the panel is taller than the work area, **Page Up**, **Page Down**, **Home**, **End** and the arrow keys scroll it, unless the focused item uses the key. On a row that has a chart, **Up**, **Down**, **Home** and **End** still scroll the panel. The mouse wheel scrolls it too.

### Hardware sensors on Windows

Vitalis reads the temperatures, fans and power of the hardware itself. It reads nothing from another program. A reading that the machine does not report is left out of its panel. It is never shown as zero or estimated.

**These readings are done and recorded as Pass in the validation records (version 0.1.0).**

Where the readings appear:

- **Temperature panel**: the processor temperature, the motherboard temperatures, the memory module temperatures and the ACPI thermal zones, as zones. The **Fans** card lists the motherboard fans.
- **CPU panel**: the processor temperature and the processor power.
- **Disk panel**: the temperature of each disk that reports one.
- **GPU panel**: the power of an NVIDIA graphics card, and its fan speed when the driver reports it.

Two tiers decide what a reading needs:

- **Without administrator rights**, for every user:
  - the power of the processor package and cores, and the memory power when the Energy Meter lists it;
  - the power of NVIDIA graphics cards, read through NVML. NVML comes with the NVIDIA display driver, and Vitalis does not ship it;
  - the fan speed of a graphics card, when the driver reports it;
  - the temperature of each disk that reports one;
  - the system power of a laptop that runs on its battery, from the battery discharge rate.
- **With the elevated mode** (see [Elevated mode](#elevated-mode-optional)):
  - the processor temperature;
  - the motherboard temperatures and fans;
  - the memory module temperatures;
  - the processor power by RAPL, where the Energy Meter lists no processor channel.

**Power.** The **Power** card of the Temperature panel lists the power of each measured component, largest first: the processor package, the processor cores, the memory and each NVIDIA graphics card. **Total (measured)** adds up the measured package, memory and graphics parts. The processor cores are inside the package, so they are not added again. The total appears only when two or more of those parts are measured. A component that is not measured is left out.

A **System** row appears only when the machine reports power for the whole system: an Intel platform channel, or the battery discharge rate of a laptop that runs on its battery. Most desktops report no whole-system channel, so the **System** row is usually missing on a desktop. The system power is not added to **Total (measured)**.

**The sensor driver.** The elevated mode reads the processor, motherboard and memory sensors with PawnIO, an open-source signed driver with signed modules. Vitalis carries PawnIO 2.2.0 and its modules in a `pawnio` folder inside the app folder. The checksums are checked, and nothing is downloaded. When you turn on the elevated mode and PawnIO is missing or older than 2.2.0, the same administrator approval installs the bundled copy. You install nothing else. Vitalis uses the driver only for reads, plus the index and select writes that reading needs. It does not change a fan speed or any other setting of the hardware.

**Settings > General** shows the state of the sensor driver under the elevated-mode switch. The states are **Hardware sensors active**, **Hardware sensors: requires the elevated mode**, **Hardware sensors: driver not installed**, **Hardware sensors: driver blocked by Windows**, **Hardware sensors: processor or board not supported** and **Hardware sensors: no reading on this machine**.

**Anti-cheat software.** Some anti-cheat software, FACEIT for example, blocks PawnIO, and it can refuse or flag kernel drivers. Turn the elevated mode off before you play such a game. Turning the mode off stops Vitalis from using the driver, but the driver stays installed. To remove it, uninstall Vitalis, which removes PawnIO only when Vitalis installed it, or remove PawnIO from the installed apps in Windows Settings.

## Settings

The UI checks of the Settings pages of version 0.1.0 are done and recorded as Pass (SC-011 in the [Windows checklist](../specs/archived/vitalis-system-monitor/validation/windows-checklist.md)), except the background history interval of version 0.1.1, which is done, as reported by the owner on 2026-12-11. The records in [`specs/archived/popup-history-storage/validation/`](../specs/archived/popup-history-storage/validation/) still list their rows as recorded, some of them Partial or Not run, and no measured value is recorded for the rest.

Open Settings from the tray menu: right-click the Vitalis icon, or the widget in taskbar mode, and choose **Settings**. Settings is a separate window with five pages: **General**, **Indicators**, **Disks**, **Optional** and **About**. The window can be resized. It runs only while it is open. A settings process that outlived its window is closed by Quit in the tray menu.

### General

The page has three sections, **Startup**, **Tray** and **Administrator mode**, and two cards, **Display** and **Position on the taskbar**. **Restore defaults** (next to the Startup section title) resets the update interval, the background history interval, start with Windows, the GPU tray mode, the crisp icon, the listed processes, the display mode, which goes back to **Taskbar**, and the taskbar position, which goes back to **Right**. It does not change administrator mode.

- **Start with Windows**: start at sign-in. See [Install](#install-on-windows).
- **Update interval**: 1 s, 2 s, 3 s, 5 s or 10 s, 1 s by default. The app never samples more often than once per second. A higher interval makes the app lighter, and the tray values refresh at this rate. A value stored by hand outside this list (for example 4 s) stays in the list as an extra choice. While the panel is open, the app updates once per second whatever the setting, and it returns to the setting when the panel closes.
- **Background history interval**: how often Vitalis takes the readings that only an open panel shows, while the panel is closed. The choices are 1, 2, 5, 10, 30 and 60 seconds, and the default is 10 seconds. A shorter interval reads more often and uses more CPU, and a longer interval uses less. Only the modules that are shown, or that keep history while hidden, are read. While a panel is open, its readings follow the update interval. When the background history interval plus the update interval is more than 11 seconds, the last reading is held for each 10-second window between two readings, for up to the background history interval plus 10 seconds. After that the chart shows a gap. For example, the 10-second interval with a 3-second update interval holds the last reading, and the same interval with a 1-second update interval does not. The same rule applies on macOS, see the **Hold** paragraph of [Row charts and history on macOS](#row-charts-and-history-on-macos).
- **Listed processes**: how many processes each detail panel lists, from 1 to 50, 4 by default on Windows. More rows make the panels taller, and a panel taller than the work area scrolls.
- **GPU tray mode** (in **Tray**): **One icon, the busiest** (the default), or **One icon per GPU**. The second option needs two or more GPUs.
- **Crisp icon (100% scale)**: draws the icon numbers with a hand-set pixel font at 100% scale, which is sharper at that size. It applies only at 100% scale. Values with three digits use the vector drawing.
- **Display** (card): **Tray icons** or **Taskbar** (the default). Taskbar mode needs Windows 11. Elsewhere the option is shown disabled, with the reason. See [Taskbar mode](#taskbar-mode).
- **Position on the taskbar** (card, after **Display**): **Left** or **Right** (the default). It is disabled in tray mode and on a left-aligned Windows taskbar. See [Position on the taskbar](#position-on-the-taskbar).
- **Run as administrator** (in **Administrator mode**): turns the optional elevated mode on or off. Windows asks for confirmation once, and the Vitalis icons restart. The switch shows the state of the Task Scheduler task. Under the switch, Settings shows the state of the sensor driver, see [Hardware sensors on Windows](#hardware-sensors-on-windows). While the mode is off, the network process list does not appear. See [Elevated mode](#elevated-mode-optional).

The window opens at 1100 by 800 pixels at 100% scale, smaller on a screen that cannot hold it, and is at least 760 by 560 pixels. Below 780 pixels wide the navigation shows only its icons; each icon's name appears as a tooltip.

### Indicators

- **Preview**: the tray as it looks on a **Light taskbar** and on a **Dark taskbar**, in the order of the list. Side by side when the page is wide enough, one below the other when it is narrow. A disk indicator shows the used share of its volume, read when the page opens.
- **Order and appearance**: one row per indicator. Each row shows its tray icon, its name and a summary such as `Number · warning at 70% · critical at 90%`. The switch in the header is **Show**. Open the row to change its **Style**, its **Thresholds** (**Warning** and **Critical**), **Color the value on alert** and **Keep history while hidden**. A rate (**DN** and **UP**) has a **Unit** instead of thresholds: Automatic, KiB/s, MiB/s or bit/s.
- In taskbar mode the Download and Upload indicators are one row, Network, and its switch, style and unit apply to both.
- **Move an indicator**: drag the handle at the left of its row to a new place, open the row's menu with the right mouse button or the Menu key to choose **Move up**, **Move down**, **Move to the start** or **Move to the end**, or select the row and press Alt+Up or Alt+Down.
- **Restore defaults** (beside the list heading): after a confirmation, the order, visibility, styles and thresholds of all indicators go back to the defaults, and the unit of **DN** and **UP** goes back to bit/s.
- An indicator that this computer cannot provide, such as the GPU temperature on a computer without a sensor, stays in the list dimmed, with **Not available on this computer**, and its controls are disabled.
- **Keep history while hidden**: a hidden indicator is not shown, but its history is still recorded. It is on by default for every indicator, so a hidden indicator is sampled although it is not shown. Turn it off and a hidden indicator costs nothing: Vitalis reads nothing for it and writes no history.

If a value is not accepted, Settings shows the reason and keeps the previous value.

### Disks

- Each monitored disk is one row. The row shows its tray icon with the label, the volume name, the used share of the volume with a thin bar, and **Remove**. Open the row to change its **Tray label** and its **Volume**. Each disk indicator (`disk:0` to `disk:7`) shows that disk on the tray.
- A tray label has 1 to 4 characters. The icon changes while you type. The label is saved when you press Enter or leave the field. An empty label, or one longer than 4 characters, is refused and the previous label comes back.
- Disk 0 is the system volume, with the label `SSD`. It cannot be removed, and its volume cannot be changed on this page.
- **Add disk** adds a volume, up to eight disks in total. It is unavailable when eight disks are listed, when every volume is already monitored, or when no volume can be listed; the tooltip gives the reason. **Remove** takes a disk out of monitoring.
- The used share is read when the page opens and when the list of volumes changes. It is not updated while the page stays open.
- A disk that is disconnected shows as unavailable. It returns with its settings when it is connected again.

### Optional

The optional readings are described in [Optional readings](#optional-readings).

### About

- The version and the MIT license of Vitalis.
- **Keep the indicators visible** (shown in tray mode only): Windows 11 can hide new icons. The card has the steps to pin Vitalis and an **Open taskbar settings** button, which opens the taskbar page of Settings. See [Show the icons on Windows 11](#show-the-icons-on-windows-11). Vitalis reports a newer version and offers the release page. It never downloads or installs anything. See [Privacy and network use](#privacy-and-network-use).
- In a build with no release repository set, About shows **Updates are not configured** and sends no request. The repository is set to `ksfreitas/vitalis`, so a build from this source checks that repository.
- **Third-party licenses**: the MIT license line of Vitalis, and the **Licenses…** button, which opens a window with the text of the third-party licenses and a **Close** button. The text is read from the `licenses` folder next to `VitalisSettings.exe`. If the notices file is not in the build, the window says so.

## Optional readings

Two readings are optional. Both are off by default. Each one costs something, so turn one on only when you need it.

### Frame rate

- **Settings > Optional > Frame rate**: turn on the switch of the card.
- Windows only. It shows the frames per second of the app in the foreground, in the graphics panel.
- It needs your account in the **Performance Log Users** group. Settings shows the one-time command in a row under the card, with a **Copy** button. Run it in an administrator Command Prompt, then sign out of Windows and sign in again. Vitalis itself never asks for administrator rights.
- While it is on, Vitalis runs an event trace session and a worker thread to count the frames. When it is off, neither exists.
- Settings shows the reason when the reading is not available: the group is missing, or the operating system is not supported.

### Latency

- **Settings > Optional > Latency**: open the expander and turn on the switch in its header.
- The **Destination** is the **Default gateway**, the router of your local network, or a **Host**. For a host, type its host name or IP address in **Address**.
- While it is on, Vitalis sends one echo every 10 seconds, with the ICMP protocol. It needs no administrator rights.
- For a host name, Vitalis first asks the DNS servers of your PC for its address. Those servers see the name. See [Privacy and network use](#privacy-and-network-use).
- If the target does not answer, the reading shows a dash. Vitalis then waits longer between probes, up to one minute, until one probe succeeds.

The Optional page of Settings says in its section text that the readings cost something only while they are on. The latency card also says what it costs: it uses the network and a little CPU. The frame rate costs a little CPU while it is on, but its card does not say so. The cost of each reading is checked under SC-004 in the validation checklist.

## Resource use

Vitalis follows one rule: a disabled indicator or optional reading costs nothing. The core planner implements the rule. In practice:

- A hidden indicator is not sampled when **Keep history while hidden** is off. That option is on by default for every indicator.
- The process lists are collected only while a panel that shows them is open.
- The optional readings are off by default and have no timer or session while off.
- The app asks Windows to run it in efficiency mode while no panel is open. The check for the closed-panel state passed on the development PC. The check for the open-panel state is done and recorded as Pass (version 0.1.0).
- While the session is locked, the screens are off or the PC sleeps, Vitalis pauses sampling and drawing, and it resumes without catching up. The pause logic is built and covered by unit tests. The screens-off trigger, and the wakeup count during a lock, are done and recorded as Pass (version 0.1.0).

Vitalis also asks Windows to run it on the integrated (power-saving) GPU, not on a discrete one. Its panels, tray menu and Settings window are small, and a discrete GPU would wake up for them. To use another GPU, open **Settings > System > Display > Graphics**, select `Vitalis.exe` or `VitalisSettings.exe` in the app list, choose **Options** and pick the GPU you want, for example **High performance**. Vitalis keeps that choice and never overwrites it. Windows applies the choice when a Vitalis process starts, so a change takes effect the next time Vitalis starts. A PC with a single GPU is not affected.

The numbers are in the validation records, not in this guide.

## Elevated mode (optional)

Vitalis runs without administrator rights. Two things need them: the per-process network list of the Network panel, because Windows lets only an elevated program read the network events of other programs, and the processor, motherboard and memory sensor readings described in [Hardware sensors on Windows](#hardware-sensors-on-windows). The elevated mode is off by default. Turn it on only if you want one of them.

- **What it does.** When you turn it on, Windows asks for administrator approval once (the UAC prompt). Vitalis then registers a scheduled task named **Vitalis**. The task starts Vitalis at each sign-in with administrator rights, and Vitalis restarts that way right away. The Network panel then shows the list of the processes that use the most network. Without the mode, that list is not shown, and the sensor readings of the elevated mode are not read. The same approval also installs the sensor driver when it is missing or older than 2.2.0, as described in [Hardware sensors on Windows](#hardware-sensors-on-windows).
- **The switch.** The switch in **Settings > General** shows on while the mode is on, also when Vitalis already runs with administrator rights.
- **The task.** Open Task Scheduler and look in the Task Scheduler Library, folder **Vitalis**: the task **Vitalis** is there while the mode is on. Besides the task, the mode installs only the sensor driver. No service and no other program is installed.
- **Start at sign-in.** While the task exists, the task starts Vitalis at sign-in and Vitalis does not add its own sign-in entry. **Start with Windows** in Settings still decides whether that sign-in start runs.
- **The risk.** While the mode is on, Vitalis runs with administrator rights. A program that runs as you could use that to act with the same rights. Turn the mode on only if you accept that. The sensor driver is a kernel driver. It is read only, and some anti-cheat software blocks it; see [Hardware sensors on Windows](#hardware-sensors-on-windows).
- **Turn it off.** Open **Settings > General** and turn the elevated mode off. Turning it off asks for the administrator approval once more, deletes the task and starts Vitalis again without administrator rights. The sensor driver stays installed. The uninstaller deletes the task too, removes the sensor driver if Vitalis installed it, and asks for the approval only when it needs it.

This mode is built and covered by tests with fake Windows services. Its flow on a real machine and the sensor driver install are done and recorded as Pass (version 0.1.0). [ADR 0010](../adr/0010-optional-elevated-mode.md) lists the decision, its alternatives and its consequences.

## Privacy and network use

Vitalis makes network requests in two cases only.

1. **Update check.** When About opens, and when you choose **Check now**. Vitalis asks GitHub for the latest release of `ksfreitas/vitalis`. The request has only a generic `User-Agent` with the app version. It carries no account, token or device identifier. As with any request, GitHub sees your IP address. On macOS the check also runs by itself, at most every 6 hours, until you turn off **Check for updates automatically** in About.
2. **Latency**, only while it is on. The echoes go to the default gateway or to the host you typed. For a host name, your DNS servers resolve the name first, and they see it. An echo to a host outside your network leaves your network.

Vitalis has no other network use. A new one would need a new decision record first. [ADR 0006](../adr/0006-network-uses.md) lists the two uses. A network capture of a full session on version 0.1.0 confirms this (SC-014 in the validation checklist).

### Files on your PC

On Windows, Vitalis keeps its files in `%LOCALAPPDATA%\Vitalis`. On macOS, see [Files on your Mac](#files-on-your-mac):

| File | Contents |
|---|---|
| `settings.json` | Your choices in Settings. |
| `state.json` | The first-run message flag, today's network totals and the result of the last update check. |
| `history.vtr` | The recorded history, for up to 7 days. A fixed-size file. |
| `capabilities.json` | The sensors, GPUs and disks that Vitalis found. |
| `vitalis.log` | The diagnostic log. The previous log is kept as `vitalis.log.1`. Each log is up to 1 MiB. |
| `*.corrupt` | A file that could not be read, moved aside. Vitalis then starts with the defaults, or with a new history. |

On Windows, to remove your data, quit Vitalis and delete the folder, or run the uninstaller with `-RemoveUserData`. On macOS, see [Uninstall on macOS](#uninstall-on-macos). Without the folder, Vitalis starts with the defaults and an empty history.

## Accessibility

- Each panel exposes its content to UI Automation, so a screen reader can read its items. The panel header reads the module name, the value and the state word. The charts state their time window. This is implemented. A panel that scrolls also has the UI Automation scroll pattern, and a screen reader check of it is Not run until a validation record says so.
- The tray tooltip gives each indicator its name, its value and its state word.
- The keyboard use of the panels is described in [Keyboard](#keyboard).
- The Narrator and Accessibility Insights checks of version 0.1.0 are done and recorded as Pass.

## Troubleshooting

**An icon is missing.** In tray mode, check that **Show** is on for it in **Settings > Indicators**. Then check the hidden icons menu next to the clock. See [Show the icons on Windows 11](#show-the-icons-on-windows-11).

**A value shows a dash, or Unavailable.** Open the panel. It gives the reason. The reasons include **Hardware not found**, **Sensor not available**, **Driver does not report this value**, **Disk disconnected**, **Offline**, **Target not configured** and **Operating system not supported**.

**GPU temperature is unavailable.** Vitalis reads the GPU temperature through the Windows graphics driver interface. A driver that does not report a temperature leaves the value unavailable.

**Temperature (TMP) is unavailable.** Windows did not expose a thermal zone that Vitalis accepts. Vitalis accepts only readings from 20 to 125 °C. On Windows, the processor temperature is read only in the elevated mode. While the mode is off, the Temperature panel gives the reason **Requires the elevated mode**.

**A sensor driver state in Settings is not active.** **Settings > General** shows the state under the elevated-mode switch. **Hardware sensors: driver not installed** means the bundled driver could not be installed. The elevated mode still works, without the sensor readings. **Hardware sensors: driver blocked by Windows** means Windows refused the driver. Memory integrity (HVCI) and the Windows vulnerable driver blocklist can do that. **Hardware sensors: processor or board not supported** means Vitalis does not read that processor or board yet. See [Hardware sensors on Windows](#hardware-sensors-on-windows).

**Frame rate is unavailable.** Run the command shown in **Settings > Optional** in an administrator Command Prompt, then sign out of Windows and sign in again.

**Latency shows a dash.** The target does not answer, or the PC is offline. For a host name, check the name in **Settings > Optional**.

**A settings change was not saved.** Settings shows why. The previous value is kept.

**Vitalis does not start at sign-in.** On Windows, check **Start with Windows** in **Settings > General**, then run the installer again from the extracted zip. On macOS, check **Open at login** in **Settings > General**.

**Collecting the log.** On Windows, the log is `%LOCALAPPDATA%\Vitalis\vitalis.log`, and the previous one is `vitalis.log.1`. On macOS, the diagnostics go to the unified log, not to a file. See [Logs on macOS](#logs-on-macos). Check what the file contains before you share it. If a settings or history file was damaged, its `.corrupt` copy is in the same folder.

## macOS

The macOS app is implemented, and the hands-on checks of version 0.1.0 are done and recorded as Pass. The hands-on checks of version 0.1.1 on macOS are done, as reported by the owner on 2026-12-11. The records in [`specs/archived/popup-history-storage/validation/`](../specs/archived/popup-history-storage/validation/) still list their rows as recorded, some of them Partial or Not run, and no measured value is recorded for the rest. It uses the same core and settings as the Windows app. The sections before this one describe Windows only. The subsections below give the install, uninstall, file and log steps for macOS.

### Install on macOS

The macOS app is in the [v0.1.0 release](https://github.com/ksfreitas/vitalis/releases/tag/v0.1.0) as `Vitalis-0.1.0-macos-arm64.zip` with its `Vitalis-0.1.0-macos-arm64.zip.sha256` file. It needs an Apple Silicon Mac with macOS 14 or later. The zip is ad-hoc signed and not notarized.

1. Download both files.
2. Check the zip. In Terminal, in the folder with both files, run `shasum -a 256 -c Vitalis-0.1.0-macos-arm64.zip.sha256`. It must print `OK`.
3. Extract the zip and move `Vitalis.app` to `/Applications`.
4. Open `Vitalis.app`. macOS refuses the first launch. Open System Settings, choose Privacy & Security, click **Open Anyway** next to the message about Vitalis, and confirm with your login password or Touch ID. Do this only for a zip you downloaded from the release page and checked in step 2.

Vitalis then appears in the menu bar. It has no Dock icon unless you turn on **Show in Dock** (**Settings > General > Startup**).

### Uninstall on macOS

1. Open **Settings > General** and turn off **Open at login**, if it is on.
2. Quit Vitalis from its menu bar item.
3. Move `Vitalis.app` from `/Applications` to the Trash.
4. To remove your settings and history too, delete the folder `~/Library/Application Support/Vitalis`.

### Files on your Mac

Vitalis keeps its files in `~/Library/Application Support/Vitalis`: `settings.json`, `state.json`, `history.vtr` and `capabilities.json`. Delete the folder to remove them. Without it, Vitalis starts with the defaults and an empty history.

### Logs on macOS

Vitalis writes its diagnostics to the unified log, under the subsystem `com.vitalis.monitor`, and not to a file. Open Console and search for that subsystem, or run `log show --predicate 'subsystem == "com.vitalis.monitor"' --last 1h` in Terminal.

### Row charts and history on macOS

The row charts, the Frequency row and the background history interval are new in version 0.1.1. This section describes them on macOS. Windows has the same features, see [Panels](#panels) and [General](#general).

**Row charts.** When the pointer rests on a value row of a panel, or the row gets keyboard focus, a small chart opens beside the panel with the history of that row. Its header shows the row name and the current value. Its range buttons are **1 hour**, **6 hours**, **12 hours**, **24 hours** and **7 days**. The chart starts on the range of the panel until you choose a range in a floating chart. After that, every chart opens on the range you chose last, for any row, until Vitalis restarts. Changing the range of a chart does not change the range of the panel. It shows the **Period peak**, the **Minimum** and the **Average** of its range. Hovering over a bar highlights it and shows its time and value.

- The chart opens to the left of the panel, centered on the row, or to the right when there is no room on the left. It does not take focus from the panel.
- It stays open while the pointer is on the row or on the chart, and it closes 200 ms after the pointer leaves both. Only one chart is open at a time.
- The active row is highlighted and shows a small chart icon to the right of its value.
- With the keyboard, **Left** and **Right** change the range of the chart. **Esc** closes the chart first, and a second **Esc** closes the panel.

**No chart.** Process rows have no chart, and Vitalis keeps no process data. The per-core rings, the up time, the text rows (such as the disk health, the link name and speed, and the memory type) and the network **Today** totals have no chart either.

**Gaps.** A period without data shows as a gap, never as zero: a pause, sleep, a module that was not monitored, or a reading that the Mac does not provide.

**Minimum and average.** The **Minimum** is the lowest of the averages that Vitalis stores for the range, not the lowest single reading. The **Average** is the mean of those averages.

**Hold.** Background readings run on a fixed grid at the background history interval. When the background history interval plus the update interval is more than 11 seconds, the last reading is held for each 10-second window between two readings, for up to the background history interval plus 10 seconds. After that the chart shows a gap. For example, the 10-second interval with a 3-second update interval holds the last reading, and the same interval with a 1-second update interval does not.

**Frequency.** On the Mac, the CPU clock is a **Frequency** row of the Processor panel, and the panel header shows the processor model only. The history keeps one clock series for each core class that the Mac reports, such as performance cores and efficiency cores. The row's chart shows every series, each with its own color and legend entry.

**Background history interval.** **Settings > General** sets how often Vitalis takes the readings that only an open panel shows, while the panel is closed. The range is 1 to 60 seconds, and the default is 10 seconds. A shorter interval reads more often and uses more CPU, and a longer interval uses less. Only the modules that are shown, or that keep history while hidden, are read.

**Storage.** The history of every numeric row of the monitored modules goes into `history.vtr`, with the same seven-day depth and a fixed size per series, as described in [Files on your Mac](#files-on-your-mac). Vitalis stores no process data.

### What differs on macOS

The items below are the settings that differ or are new on macOS. Their hands-on checks of version 0.1.0 are recorded as Pass for the update interval, the listed processes, the temperature scale and the Wi-Fi temperature. Show in Dock, the processor rings and Check for updates automatically are Not run until a validation record says so.

- **Update interval**: 3 s by default on macOS, where Windows starts at 1 s. A longer interval keeps the menu bar app lighter. A settings file that already has an interval keeps its value. The range is 1 to 10 s. While a popover is open, the app updates once per second whatever the setting, and it returns to the setting when the popover closes.
- **Show in Dock** (**Settings > General > Startup**): off by default, and the app lives in the menu bar only. When it is on, Vitalis also shows an icon in the Dock; the menu bar item stays either way. The setting applies at once.
- **Listed processes** (**Settings > General > Panels**): how many processes each detail panel lists, from 1 to 50, 10 by default. The list has a fixed height and scrolls to show the rest. Its rows are sorted from the largest value down. The Network panel lists the processes that use the network in the same way, without administrator rights.
- **Processor rings** (Processor panel): one ring per logical processor, colored by core class. The legend has one line for each class the Mac has: **Efficiency cores**, **Performance cores** and **Super cores**. The class names come from the kernel's performance levels, not from the position of the core.
- **Wi-Fi temperature** (Network panel, and as a zone in the Temperature panel): it reads the SMC key `TW0P`, which the community's key tables name as the Wi-Fi module.
- **Temperature scale** (**Settings > Indicators**: open the **Temperature** or **Graphics card temperature** row, with the chart or ring style): the lowest and the highest degree of the scale, 0 to 95 °C by default. The two ends need at least 20 °C between them. Windows uses a fixed scale of 20 to 100 °C.
- **Check for updates automatically** (**Settings > About**): on by default. Vitalis checks for a newer version at most every 6 hours. It only tells you, and it never downloads or installs anything. Each check asks GitHub, which sees your IP address. To stop the checks, turn the switch off. A choice you already made is kept.
- **Settings window**: it opens at 1100 by 800 points, smaller on a screen that cannot hold it, and can be resized down to 760 by 560 points, with no maximum size. When an indicator's options sheet is taller than the sheet allows, the sheet scrolls.
- **Network unit** (the menu bar settings, **Unit** of **Download** or **Upload**): the same units and letters as on Windows, with bit/s as the default for new installations. An existing installation keeps its unit.
- **Popover transition**: the popover opens and closes with the macOS system transition. A click on another item replaces the popover at once. With **Reduce motion** on (System Settings, Accessibility, Display), the popover appears and disappears at once. Its hands-on checks have not run. On Windows the panel has its own fade, see [Panels](#panels).
