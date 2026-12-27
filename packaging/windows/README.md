# Windows packaging

This folder builds the Windows app folder and the release zip from the native build output.

- `build-app.ps1` writes `dist\Vitalis\` and `dist\Vitalis-<version>-win-x64.zip`, with its `.sha256` file. `-NoZip` writes the app folder only. `scripts\build-windows.ps1` runs it after MSBuild.
- `Install-Vitalis.ps1` and `Uninstall-Vitalis.ps1` go to the zip root when they exist in this folder.

## Build

Run from the repository root:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-windows.ps1
```

`build-windows.ps1` checks the toolchain, builds `native\windows\Vitalis.sln`, packages the app with `build-app.ps1`
and runs `tests.exe`. `dist\` and the zip are kept when a test fails. `build-app.ps1` can still be run alone: it does
not run MSBuild, and it packages the output of the last build.

Both scripts accept `-VitalisBuildRoot <folder>` for a build output other than `native\windows\build`,
`-Configuration Release|Debug` and `-NoZip`, which writes the app folder only. Pass the same values to both.

Prerequisites:

- Windows 11 x64 and Windows PowerShell 5.1.
- Visual Studio 2022, version 17.14 or newer, with the Desktop development with C++ workload, the
  C++ WinUI app development tools (`Microsoft.VisualStudio.ComponentGroup.WindowsAppSDK.Cpp`), the Roslyn
  compiler and the Windows 11 SDK 10.0.26100.
- Rust 1.80 or newer for the `x86_64-pc-windows-msvc` host.

The scripts never install components. Missing items are reported with the step to take.

## Output

- `dist\Vitalis\`: `Vitalis.exe` (resident app, Win32, with its WinUI 3 tray menu on the self-contained Windows App SDK
  runtime, which it loads at the first right click), `VitalisSettings.exe` (settings app, WinUI 3 on the same runtime),
  `Vitalis.pri` and `VitalisSettings.pri` (resource indexes), the runtime files that the two apps load, `LICENSE`,
  `licenses\` and `pawnio\`. The `pawnio\` folder holds the PawnIO installer `PawnIO_setup.exe`, its `modules\`, `licenses\`, `README.md` and `SHA256SUMS` (ADR 0018).
- The zip holds the same folder at its root, plus the installer scripts when they exist. It holds no marker file
  (`.vitalis-dist` or `.vitalis-installed`) and no font file.
- `build-app.ps1` fails when the app folder holds a font file (`.ttf`, `.otf`, `.ttc`, `.woff`, `.woff2`, `.eot`,
  `.fon`) and names the files. AGENTS.md: font files are not shipped.
- The zip is deterministic: entries are sorted ordinally, with fixed timestamps (2000-01-01 00:00:00) and no
  extra metadata, so the same folder always gives the same bytes.

The version comes from `crates\vitalis-core\Cargo.toml`. That crate inherits the version from `[workspace.package]`
in the root `Cargo.toml`.

## Install

The installer scripts are in the zip root only, not in `dist\Vitalis\`. Extract the zip to a folder, then run the
installer from that folder:

```powershell
Expand-Archive <zip> -DestinationPath <folder>
powershell -NoProfile -ExecutionPolicy Bypass -File .\Install-Vitalis.ps1
```

The second command runs from `<folder>`.

## Runtime pruning

`build-app.ps1` removes the Windows App SDK files that Vitalis never loads: the AI, vision, imaging, search and
workload components, `DirectML.dll` and `onnxruntime.dll`. The list is explicit, in `$unusedComponents`; a runtime
file that is not on it stays in the package. `-KeepAllComponents` skips the step, for diagnosis.

## Install folder rules

`Install-Vitalis.ps1` and `Uninstall-Vitalis.ps1` act only on a folder that they can identify as an install of Vitalis.
The installer writes the marker file `.vitalis-installed` into the install folder after each copy. The marker is not
in the package.

- **Install.** The install folder is used when it is missing or empty. An existing non-empty folder is replaced
  only when it is an earlier install: it holds the marker, or it holds `Vitalis.exe` and the launch-at-login value
  or the Start menu shortcut of the current user points at that `Vitalis.exe` (an install made before the marker
  existed). Any other non-empty folder is refused with exit code 1, and nothing in it is changed. A reinstall replaces
  the folder as a whole, so other files do not belong in an install folder.
- **Uninstall.** The install folder is removed only when it holds the marker. A folder without the marker is refused
  before any step runs, and the refusal names the folder. Without `-InstallDir`, the uninstaller uses the folder it
  runs from only when that folder holds `Vitalis.exe`; when that folder has no marker, the refusal asks for
  `-InstallDir`. An extracted zip folder is therefore never deleted.
- **An install from before the marker.** Run `Install-Vitalis.ps1` from the package once. It upgrades the folder when
  the launch-at-login value or the shortcut points at it; otherwise move the folder aside and install again. The
  upgrade adds the marker, and the uninstaller can then remove the install.

## Install round trip

`Test-InstallRoundTrip.ps1` installs and uninstalls Vitalis in scratch folders and a scratch registry key. It prints one
PASS or FAIL line per check, a SKIP line for a skipped task check, and a `Result` line with the passed, failed and
skipped counts. It exits 1 when a check fails.

- Without a parameter, it builds a fake package in `%TEMP%`. A copy of `ping.exe` stands in for `Vitalis.exe`.
- With `-PackageDir dist\Vitalis`, it installs and uninstalls a copy of that folder, made in `%TEMP%` without the
  `.vitalis-dist` marker. `dist\Vitalis` holds no installer scripts, so the test takes `Install-Vitalis.ps1` and
  `Uninstall-Vitalis.ps1` from this folder, the files `build-app.ps1` adds to the zip. The installed `Vitalis.exe` is
  never started: a copy of `ping.exe` under the install folder stands in for it.
- The checks cover the marker (the first install writes it), the refusals (a folder with no marker is refused by both
  scripts, the refusal text is read from stderr, and the files stay), the refusal of an uninstall run from a package
  folder without `-InstallDir`, and the stop of a running copy from the install folder before the uninstall removes it.
- `-RequireTaskChecks` turns a skipped elevated mode task check into a failed check. The checks use a scratch task
  that a least-privilege account can register; when it cannot, the checks are skipped. The CI workflow passes the switch.

The package folder must hold `Vitalis.exe`, `VitalisSettings.exe`, `Vitalis.pri`, `licenses\` and `pawnio\`. A relative path resolves from the
current folder. The test never writes the real HKCU Run key and never creates `%LOCALAPPDATA%\Vitalis` or
`%LOCALAPPDATA%\Programs\Vitalis`.

## Continuous integration

The native job in `.github/workflows/windows.yml` runs `build-windows.ps1` (build, package and tests). Then it checks the release
zip: the required entries (`LICENSE`, `licenses/`, `Vitalis.exe`, `VitalisSettings.exe`, `Vitalis.pri` and the two installer scripts),
no marker, `.sha256` or font entry, and the SHA-256 of the zip against its `.sha256` file. Then
`Test-InstallRoundTrip.ps1 -RequireTaskChecks` runs twice: without a parameter, and with `-PackageDir dist\Vitalis`.
After that it uploads the zip and its `.sha256`. The round trips run on the folder, not on the zip; the zip check covers the zip.
