# ADR-0010: Optional elevated mode, a logon task with highest privileges

**Status:** Accepted
**Date:** 2026-12-06
**Feature:** vitalis-system-monitor
**Spec:** [spec](../specs/archived/vitalis-system-monitor/spec.md), FR-032 (amended here), FR-018, FR-024
**Tasks:** T150
**Related:** [ADR 0009](0009-per-process-network-etw.md) (per-process network list, which needs elevation)

## Context

The per-process network list of ADR 0009 needs an elevated process. Windows denies the Kernel-Network ETW session to an unelevated account (probe of 2026-12-06). FR-032 and the AGENTS.md rule "No elevation, drivers or services" were written before that finding, and they keep Vitalis unelevated by default.

The owner decided on 2026-12-06 that Vitalis may offer an optional elevated mode. It is off by default. The user turns it on in Settings; Vitalis then runs elevated, and the per-process list is shown. While it is off, the list is not shown and nothing else changes.

## Decision

1. **State.** The elevated mode is on when the Task Scheduler task `\Vitalis\Vitalis` exists for the current user. No settings field is added. `Platform/ElevatedMode.h` reads the state (`QueryElevationState`): the token of the settings process and the task, read-only, through the Task Scheduler 2.0 service. It runs when the settings page opens and once at the start of the resident. Never on the tick.
2. **The task.** A logon trigger limited to the current user, principal = the current user with logon type `InteractiveToken` and run level `HighestAvailable`. The action is `"<install folder>\Vitalis.exe" --background` with the install folder as working folder. Settings: `MultipleInstancesPolicy` IgnoreNew, the battery options off, `AllowHardTerminate` true, `StartWhenAvailable` true, no execution time limit, priority 7 (the resident sets its own priority). The XML is built by `BuildLogonTaskXml` (`Platform/ElevatedTask.cpp`) and no helper program, service or driver is installed.
3. **Turning it on and off.** Settings starts `Vitalis.exe --elevated-task enable|disable` with the `runas` verb (one UAC prompt, `RequestEnableElevatedMode` and `RequestDisableElevatedMode`). The helper runs before any window and before the single-instance check, creates no tray icon and logs to the same `vitalis.log`. Exit codes (`Platform/ElevatedMode.h`):

   | Code | Meaning |
   |---|---|
   | 0 | done |
   | 3 | the `--elevated-task` argument is not `enable` or `disable` |
   | 10 | the helper is not elevated; nothing changed |
   | 11 | the task could not be registered |
   | 12 | the task or its folder could not be deleted |
   | 13 | the running Vitalis did not quit in 5 s; the change is rolled back or not started |
   | 14 | Vitalis could not be started (the task run, the direct start or the start after disable) |
   | 20 | caller side: the helper file is missing or could not be started |
   | 21 | caller side: the helper did not exit within 60 s |

   The UAC prompt declined (`ERROR_CANCELLED`) is reported as `Cancelled`, not as a failure.
4. **Enable.** Not elevated: 10. Register the task (11). Remove the HKCU Run value `Vitalis` of the invoking user. Quit the running resident (`Vitalis.Quit`, below; 13). Then, if start at login is on, run the task (IRegisteredTask::Run); if it is off, start `Vitalis.exe` directly, elevated, without `--background`, so that the mode has an effect now (14). When 13 or 14 happens the registration is rolled back (task deleted, Run value restored when start at login is on), and on 14 Vitalis is started without elevation.
5. **Disable.** Not elevated: 10. Quit the running resident (13; nothing changed when it does not quit). Delete the task and its folder if empty (12). Restore the Run value when start at login is on. Start `Vitalis.exe` without elevation and without `--background`, through explorer.exe (14). The tray comes back in both cases.
6. **Start at login with the task (table C, `PlanStart`).** Without the task nothing changes: the Run value follows the setting and `--background` is accepted and ignored. With the task the Run value stays absent (`LoginItem::ApplyForTask`), and a start with `--background` runs only when it is elevated and the setting is on. Any other start runs. So the toggle in Settings keeps working without elevation: with the setting off, the task's logon start exits at once. A non-elevated `--background` start while the task exists exits too, so that the logon start never leaves a second, unelevated copy.
7. **The resident when elevated (UIPI and single instance).**
   - The message window allows `Vitalis.SettingsChanged`, `Vitalis.OpenSettings` and `Vitalis.Quit` from lower integrity levels (`ChangeWindowMessageFilterEx`, `MSGFLT_ALLOW`), only when the process is elevated.
   - The single-instance mutex `Local\Vitalis.Resident` is created with the SDDL `D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGX;;;IU)`: interactive users get read and execute only. A non-elevated second start is therefore refused with `ERROR_ACCESS_DENIED`, which `FirstInstanceFromMutex` reads as "an instance already runs". The second start then posts `Vitalis.OpenSettings` as before.
   - `Vitalis.Quit` makes the resident post `WM_QUIT` through the normal message loop, so `Shutdown` runs as on any quit.
   - The settings window is started through explorer.exe (`ExplorerProcessLauncher`) when the resident is elevated, and directly otherwise (`SettingsRouteFor`). The page argument stays on the command line. The settings window therefore runs without the administrator token.
8. **Files.** `%LOCALAPPDATA%\Vitalis` is the same folder for the elevated and the unelevated copy, because both run as the same user. Files that the elevated copy creates there may carry the administrators group as owner; the permissions inherited from the profile are expected to keep them writable by the user. This is not observed yet. Nothing else changes.
9. **Uninstall and install.** `Uninstall-Vitalis.ps1` deletes the task when it exists (`schtasks /Delete`); when the account may not, and the script runs interactively, one elevated `schtasks` run is started with the UAC prompt. `Install-Vitalis.ps1` does not write the Run value while the task exists.

## Alternatives Considered

- **A helper service, or an elevated child process started on demand.** A service runs all the time and needs an installer with administrator rights; the owner rejected it for its complexity. An elevated child process would keep an administrator token alive beside the resident. Rejected.
- **A UAC prompt at each launch.** The user would confirm each start, and the list would still need the elevated copy to be the resident. Rejected.
- **`requireAdministrator` in the manifest.** Every start would need elevation, for everyone, including users who never open the network list. Rejected: it forces the mode on everyone.
- **Only the Run value, elevated.** A Run value cannot start an elevated process without a prompt. Rejected.

## Consequences

- The default is unchanged: no elevation, no task, the Run value as before. The mode is visible in Task Scheduler as `\Vitalis\Vitalis`.
- The task survives updates until the mode is turned off or the app is uninstalled. An install does not remove it; the elevated copy that runs after an update is the new copy, because the task's action is the install folder's `Vitalis.exe`.
- The elevated resident has a larger attack surface than the default one: it runs with the administrator token of the user, it accepts messages from lower integrity levels on its window (the filter above), and a malicious local process of the same user could post them. It still runs at the same below-normal priority and EcoQoS as the default copy (`EfficiencyController`).
- The settings window is never elevated. An elevated resident reaches it through explorer.exe.
- The mutex DACL lets the same user's non-elevated processes see the instance (a denied open). It does not stop an elevated process of the same user.
- Turning the mode on or off shows one UAC prompt. The prompt names `Vitalis.exe` with the `--elevated-task` argument.
- The rollback of a failed enable leaves the state as it was before the attempt, but the failure of the rollback itself is only logged.

## Amendment: FR-032 and the AGENTS.md rule

The decision "No elevation, drivers or services" (FR-032, and the AGENTS.md rule of the same name) is amended, and the original text is kept in spec.md and in the history of AGENTS.md:

- The default stays: Vitalis runs without administrator rights. The only elevation is the optional elevated mode of this ADR, which the user turns on in Settings.
- The elevated mode is a logon scheduled task with highest privileges that starts Vitalis elevated. It needs no service and no driver, and no helper program keeps running. The helper `Vitalis.exe --elevated-task` runs once per change and exits.
- Still forbidden: a kernel driver, and a service.

## Non-Obvious Constraints

- **Partly verified on hardware.** The UAC prompt and the PawnIO install (items 3a.1 to 3a.5) and the logon task at start (item 6.3) are recorded as Pass in `specs/archived/windows-temperature-fans-power/validation/windows-checklist.md`. The tray after enable and disable, the UIPI filter (a second start reaches the elevated copy), the mutex ACL and the settings window started through explorer.exe with its page argument are Pass.
- **Task Scheduler constants.** `CLSID_TaskScheduler` is defined in `taskschd.lib`, which the platform library links with a pragma. It is not in `uuid.lib`.
- **The XML is registered as text** (`ITaskFolder::RegisterTask`, logon type `TASK_LOGON_INTERACTIVE_TOKEN`, empty security descriptor). The round-trip test registers a least-privilege copy of the same shape to check the schema with the real service; the highest-privilege registration is verified by the owner only.
- **The explorer.exe route** passes the settings command line as the parameters of explorer.exe. That the page argument reaches the settings process has not been observed.
- **Unelevated start after disable** uses explorer.exe as well. The child of explorer runs with the shell's token. This is the usual way to start a program without the administrator token from an elevated process; it is not observed on this machine.
- **Same user assumed.** The helper takes the user name of its own elevated token for the task, the Run value and the quit. The UAC prompt must be accepted for the logged-on user. An administrator account other than the logged-on user would get the task for itself. No guard against that exists in this increment; the Request functions pass no user name.
- **Names and messages in the log** never hold a command line or a user name, as before.

## Amendment 2026-12-07: TaskbarCreated through the UIPI filter

Decision 7 (line 39) lists three messages that the elevated resident allows from lower integrity levels. The code allows four. `TaskbarCreated` is added (`native/windows/Vitalis/Host/App.cpp:294`; the other three are at `:291-293`). The code comment says why (`App.cpp:289-290`): explorer.exe is not elevated, and it sends `TaskbarCreated` when it restarts. Without the filter, the elevated resident would not receive it, and its tray icons would not be added again (`native/windows/Vitalis/Host/TrayHost.cpp:392`). The filter is set only when the process is elevated (`App.cpp:288`), and the result is logged (`App.cpp:295-298`). This change has not been run on hardware. The original text above is kept unchanged.

## Amendment 2026-12-07: accepted risk, the task runs the install-folder copy

The logon task and the UAC helper register the copy of `Vitalis.exe` that sits beside the helper. They do not use a copy in a protected location:

- The task action is `ResidentPath()`, which is `ResidentPathBeside` of the helper's own module (`native/windows/Platform/ElevatedTask.cpp:84`, `native/windows/Vitalis/Host/ElevatedTaskCli.cpp:81`, `native/windows/Platform/ElevatedMode.cpp:281-288`). The XML registers the logon type `InteractiveToken` and the run level `HighestAvailable` (`ElevatedTask.cpp:197-198`), and it runs that path as the `Command` of the action (`ElevatedTask.cpp:213-214`).
- The installer's default install folder is per-user: `%LOCALAPPDATA%\Programs\Vitalis` (`packaging/windows/Install-Vitalis.ps1:51`). The installer requires a folder inside the user profile (`Install-Vitalis.ps1:25`). It sets no ACL on that folder, so the file keeps the permissions of the profile.

The risk: any process of the same user that can write to that folder can replace `Vitalis.exe`. The next logon then runs the replacement elevated, with the elevated token that the mode gives the user.

Status: accepted risk, recorded on 2026-12-07. The mode is optional and off by default (decision 1 and Consequences). This amendment changes no code. The ways to close the gap later are:

- install under Program Files, which needs an administrator to write. The installer does not support that path today (`Install-Vitalis.ps1:25`);
- check the DACL of the install folder in the enable command (`RunEnable`, `native/windows/Platform/ElevatedTask.cpp:82`), and refuse when non-administrators can write to it.

The original text above is kept unchanged.

## Amendment 2026-12-07: direct start when start at login is off

Decision 4 says that when start at login is off, the helper starts `Vitalis.exe` elevated and directly. The code does that. `native/windows/Platform/ElevatedTask.cpp:103-115` reads the setting, quits the running copy (`:105`), and then starts the copy with `StartElevatedDirect` (`:114-115`). `native/windows/Vitalis/Host/ElevatedTaskCli.cpp:130-134` starts the executable without `--background`. The helper exits after the start. The header comment of `native/windows/Platform/ElevatedMode.h:2-6` describes this path.

The rejected option in Alternatives Considered (an elevated child process started on demand) is not reintroduced. That option would keep an administrator child running beside the resident. Here the unelevated copy has quit first, so the elevated copy is the only resident. The helper creates no window and no tray icon (`native/windows/Vitalis/Main.cpp:131-132`), and it exits after the start. The original text above is kept unchanged.

## Amendment (2026-12-07): settings start through the shell token

Decision 5 (unelevated start after disable) and decision 7 (the settings window of an elevated resident) say that the start goes through explorer.exe. That does not work: explorer.exe cannot pass command line arguments to a program. It treats the text as a location and opens a folder window, so the settings window never appeared and the page argument was lost.

The elevated resident now starts `VitalisSettings.exe` with the duplicated primary token of the shell process (explorer.exe): `ShellTokenProcessLauncher` in `native/windows/Platform/SettingsLauncher.cpp` calls `CreateProcessWithTokenW`. The shell token is unelevated, so the settings window runs without the administrator token, and the command line with the page argument reaches the process. The same launcher starts `Vitalis.exe` without elevation after disable (`StartUnelevated`, `native/windows/Vitalis/Host/ElevatedTaskCli.cpp`). The route rule of decision 7 is unchanged: `SettingsRoute::ViaShellToken` (`SettingsRouteFor`) when the resident is elevated, `Direct` otherwise.

The call needs SeImpersonatePrivilege, which an elevated administrator token has. The unelevated resident never takes this route. This change has not been run on hardware. The original text above is kept unchanged.

## Amendment 2026-12-08: sensor driver step and identity check

**Sensor driver step.** ADR 0018 adds a second use of the elevated mode: the hardware sensors of Tier B (processor, board and memory temperatures, fans), read through the PawnIO driver. `RunEnable` gains a first step, `EnsureSensorDriver`, that runs before the task is registered:

- If `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\PawnIO` has a `DisplayVersion` of 2.2.0 or later, nothing runs. The log line is `sensor driver: present <version>`.
- Otherwise the helper runs the bundled `<app>\pawnio\PawnIO_setup.exe` silently and waits at most 60 s. Exit 0 or 3010 is success (3010 is logged as "reboot required"). On success it writes `HKLM\SOFTWARE\Vitalis` value `PawnIOInstalledByVitalis` = 1, and the log line is `sensor driver: installed <version>`.
- A failure or a timeout logs `sensor driver: install failed <code>` and does not change the exit code. The elevated mode turns on, and the sensors report `driver_missing`.
- `RunDisable` does not remove the driver. An idle PawnIO with manual start costs nothing, and another tool may use it. `Uninstall-Vitalis.ps1` removes PawnIO only when the marker is present.

The "Still forbidden" scope line above is amended: a kernel driver of Vitalis's own and a service stay forbidden. The read-only PawnIO driver of ADR 0018 is the one exception, and only inside this mode.

**Identity check.** The state rule "the task exists for the current user" compared the task principal with the SAM name (`DOMAIN\user`) or the SID string. On KSDESK the task service reports the bare user name, so the check failed. The Settings switch showed off, and the elevated resident logged "elevated mode: off" right after the task started it (BUG-001 of the feature spec). The owner is now resolved to a SID with `LookupAccountNameW` and compared by SID. When resolution fails, the name compare stays, and it also accepts a bare name equal to the user part of the SAM name. The original text above is kept unchanged.

## Amendment 2026-12-08: installer verification

**Installer check before launch.** The sensor driver step (above) checks `<app>\pawnio\PawnIO_setup.exe` immediately before it starts the installer elevated:

- Its SHA-256 is compared with the pin compiled into the helper. The pin is the value of the installer's line in `native/windows/third_party/pawnio/SHA256SUMS`, and a test keeps the two in step.
- Its Authenticode signature is verified with `WinVerifyTrust`.
- The installer starts with `%SystemRoot%\System32` as its current directory.
- If a check fails, the helper refuses the install with one log line and runs nothing, and writes no marker. Like any failed install, the refusal does not change the exit code.

The gap between the check and the launch remains. A process of the same user that can write to the install folder can replace the file in that window. This is the accepted risk of the amendment of 2026-12-07, and the check does not close it.

**Marker rule.** The marker `HKLM\SOFTWARE\Vitalis`, value `PawnIOInstalledByVitalis` = 1, is written only when no PawnIO was installed before Vitalis ran its installer, and the installed version reads back afterwards. The log line `sensor driver: installed <version>` follows the same read-back. A PawnIO that was already installed is upgraded when it is older than 2.2.0, and Vitalis never removes it: the uninstaller leaves a PawnIO without the marker alone. This changes the sentence about the marker in the sensor driver step (above). The original text is kept unchanged.

**Consequences line.** The original text "It needs no service and no driver, and no helper program keeps running" (the amendment of FR-032, above) and "no helper program, service or driver is installed" (decision 2) describe the logon task. They no longer describe the elevated mode as a whole: the mode may install the bundled PawnIO driver of ADR 0018, through the sensor driver step. A kernel driver of Vitalis's own and a service stay forbidden. The original text is kept unchanged.

## Amendment 2026-12-11: tray Quit and the helper quit

The tray menu Quit also stops the settings process: it is asked to close, and it is ended if it is still running 2 seconds later. This includes a settings process that has no visible window. The quit that the elevated mode helper asks for does not stop it, because the settings window itself starts the helper and must stay open. The original decision above is kept unchanged.
