# ADR 0001: Two-process Windows shell with Win32 Direct2D panels

- Status: Accepted
- Date: 2026-12-05
- Feature: [Vitalis system monitor](../specs/archived/vitalis-system-monitor/spec.md)

## Context

Vitalis lives in the Windows notification area and runs all day, so its resident cost matters most. The owner asks for the minimum possible CPU and memory (Q5) and also asks for the WinUI 3 settings window used by TelaViva OLED (Q8). Loading the XAML framework costs tens of MiB that cannot be unloaded from a process, so both requirements conflict if the settings window runs inside the resident process.

The spec asks that the idle state stay free of WinUI 3. The architecture goes further: the resident process never loads XAML or the Windows App SDK, panels included. On macOS a single Swift/AppKit process hosts the menu bar items, popovers and the SwiftUI settings window; this record covers Windows only.

Source: [architecture.md](../specs/archived/vitalis-system-monitor/architecture.md), Technical Decisions 1 and 2.

## Decision

Windows runs as two processes.

- `Vitalis.exe` is the resident process: a Win32 app with a hidden message window, the tray icons, the panels and the core. It never loads XAML or the Windows App SDK.
- `VitalisSettings.exe` is a WinUI 3 app, unpackaged and self-contained as in telaviva-oled. The resident process starts it on "Settings", and it exits when its window closes. Only this process loads XAML.

The IPC between the two processes is architecture Decision 8 and is not repeated here.

Sub-decision: panels are Win32 popups drawn with Direct2D.

- Each panel is a `WS_POPUP` tool window anchored to the tray icon rectangle returned by `Shell_NotifyIconGetRect`.
- On Windows 11 22H2 and later, the panel uses DWM rounded corners and the system transient backdrop (`DWMWA_SYSTEMBACKDROP_TYPE`). On Windows 10 it uses a solid `surface` fill with a 1 px border.
- Panel content (values, charts, process bars, range selector) is drawn with Direct2D and DirectWrite from the design tokens.
- The window is created when the panel opens and destroyed when it closes.

The design package says the system draws only the frame and Vitalis draws the panel content. Direct2D is already loaded for the tray icons, so a panel adds only a window and a render target while it is open (FR-031). Keeping XAML in a short-lived process gives the TelaViva-style settings window, and the resident process loads only Win32, Direct2D and the core.

## Alternatives Considered

- **WinUI 3 in the resident process (the telaviva-oled layout).** Simplest, but the XAML runtime stays resident for the life of the app.
- **Win32 settings window.** Lightest, but it goes against Q8.
- **XAML Islands in a Win32 host.** Same resident cost as WinUI 3 in the resident process.
- **WinUI 3 flyouts for the panels.** Rejected by Decision 1, since they would bring XAML into the resident process.
- **GDI for the panels.** No antialiasing with alpha, and poor text.

## Consequences

- Two executables, and the two processes must keep their shared contract in step. Opening Settings starts a process. That is off the hot path; the architecture expects Settings to open in about a second, and validation measures it.
- The settings live preview needs the tray renderer in a shared static library. The preview shows sample values, not live readings, as the design package mockups do.
- Accessibility is provided by hand. A small UI Automation fragment provider exposes the panel's text items, chart summary, range buttons and process rows (FR-036). The range selector is app-drawn and uses the 2 px `focus` ring. The architecture records an incomplete hand-written provider as a risk, to be checked with an Accessibility Insights checklist before the Windows phases close.
- The idle cost of the resident process is a claim to record only after a measured run (SC-001). This record does not establish it.

## Amendment 2026-12-06: panel frame

The panel does not use the system transient backdrop (`DWMWA_SYSTEMBACKDROP_TYPE`) that the sub-decision above names. Its client area is filled with the `surface` color on every system, and DWM rounds the corners (`DWMWA_WINDOW_CORNER_PREFERENCE`, round) on Windows 11 22H2 and later. The reason is recorded in the code: with an extended frame and a transparent client, the panel's Direct2D content did not show (`native/windows/Vitalis/Panels/PanelWindow.cpp`, `ApplyWindowAttributes`). The original text above is kept unchanged.

## Amendment (2026-12-07): Windows App SDK license exception

- The settings process, `VitalisSettings` (WinUI 3, unpackaged and self-contained), redistributes the Microsoft.WindowsAppSDK runtime in the Windows zip. The license of that runtime is the Microsoft Software License Terms, which are not an open-source license.
- The owner accepts those terms as a named exception to the open-source-only rule of `AGENTS.md`. This is option (a) of telaviva-oled ADR 0025.
- The exception covers only the files binplaced by the Microsoft.WindowsAppSDK packages in the Windows zip. `Vitalis.exe`, the resident process, never loads them.
- Alternatives considered and not chosen:
  - Replace the settings shell framework with one that redistributes no Microsoft-licensed runtime.
  - Build the Windows App SDK runtime from its MIT-licensed source.
  - Both are much more work than the exception.

## Amendment (2026-12-07): power-saving GPU preference

- Why: lightness is the first criterion (`AGENTS.md`). The panels, the tray menu and the settings window are small surfaces, drawn with Direct2D on the default render target. Before this amendment they ran on the discrete GPU of the PC, which wakes for a small panel.
- Decision, made by the owner on 2026-12-07: Vitalis uses the integrated (power-saving) GPU by default. Each executable asks Windows for it through the per-app GPU preference. The value name under `HKCU\Software\Microsoft\DirectX\UserGpuPreferences` is the full path of the exe, and its data is `GpuPreference=1;` (power saving).
  - The installer writes the value for `Vitalis.exe` and `VitalisSettings.exe`, and each exe writes its own entry when it starts.
  - An existing entry is never overwritten, so a choice made in Windows Settings > System > Display > Graphics (for example High performance) is kept.
  - The uninstaller removes the two values. A PC with a single GPU is not affected.
  - Windows applies the preference when the process starts.
- Alternatives considered and not chosen:
  - A software render target for the panels.
  - A DXGI device created on the minimum-power adapter.
  - Both are a bigger change than a preference value.
- Status: done.

## Amendment (2026-12-10): taskbar widget

- **Scope.** In taskbar mode (`display_mode` set to `taskbar`, ADR 0021), `Vitalis.exe` also owns one layered widget window (`TaskbarWidgetWindow`) and one UI Automation probe thread (`TaskbarProbe`, ADR 0022). Both exist only while taskbar mode is on. In tray mode there is neither.
- **What does not change.** `Vitalis.exe` still never loads XAML or the Windows App SDK. The widget draws with Win32, Direct2D and DirectWrite, as the panels do. The probe adds the UI Automation client (`UIAutomationCore`) and COM on its own thread.
- **COM in the resident process.** The Decision section says that the resident process loads only Win32, Direct2D and the core. That was not exact for COM. `native/windows/Vitalis/Host/CoreBridge.cpp` already starts a multithreaded apartment (MTA) on the calling thread, in `EnsureApartment`, before it parses JSON with `Windows.Data.Json`. The core calls run on the UI thread (architecture, Overview), so the UI thread takes an MTA at its first JSON parse. The probe thread initializes its own MTA.
- The original text above is kept unchanged.

## Amendment (2026-12-27): the tray menu loads XAML in Vitalis.exe

- The Context, the Decision and the amendments of 2026-12-07 and 2026-12-10 say that `Vitalis.exe` never loads XAML or the Windows App SDK. That no longer holds. The tray context menu is a WinUI 3 window of `Vitalis.exe`, the same component as telaviva-oled (ADR 0008, amendment of 2026-12-27). Its first right click loads the XAML framework and the self-contained Windows App SDK 2.5.1 runtime into the resident process, which keeps them until it exits. Before the first right click, nothing XAML exists, except in the diagnostic start with `--debug-open-menu`.
- The settings process is unchanged. It is still the only process that hosts the settings window, and it still exits when that window closes.
- Panels, the tray icons, the taskbar widget (ADR 0021) and its probe (ADR 0022) are unchanged. They stay Win32, Direct2D and UI Automation.
- The exception of the amendment of 2026-12-07 covers the runtime files for both processes. Its sentence that `Vitalis.exe` never loads them no longer holds.
- The cost of the XAML runtime in the resident process is measured in ADR 0008.
- The original text above is kept unchanged.
