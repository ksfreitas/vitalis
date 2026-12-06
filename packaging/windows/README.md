# Windows packaging

This folder builds the Windows app folder and the release zip from the native build output.

- `build-app.ps1` writes `dist\Vitalis\` and `dist\Vitalis-<version>-win-x64.zip`, with its `.sha256` file.
- `Install-Vitalis.ps1` and `Uninstall-Vitalis.ps1` go to the zip root when they exist in this folder.

## Build

Run from the repository root, in this order:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-windows.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File packaging\windows\build-app.ps1
```

`build-windows.ps1` checks the toolchain, builds `native\windows\Vitalis.sln` and runs `tests.exe`. It does
not package anything. `build-app.ps1` does not run MSBuild: it packages the output of the last build.

Both scripts accept `-VitalisBuildRoot <folder>` for a build output other than `native\windows\build`, and
`-Configuration Release|Debug`. Pass the same values to both.

Prerequisites:

- Windows 11 x64 and Windows PowerShell 5.1.
- Visual Studio 2022, version 17.14 or newer, with the Desktop development with C++ workload, the
  C++ WinUI app development tools (`Microsoft.VisualStudio.ComponentGroup.WindowsAppSDK.Cpp`), the Roslyn
  compiler and the Windows 11 SDK 10.0.26100.
- Rust 1.80 or newer for the `x86_64-pc-windows-msvc` host.

The scripts never install components. Missing items are reported with the step to take.

## Output

- `dist\Vitalis\`: `Vitalis.exe` (resident app, plain Win32), `VitalisSettings.exe` (settings app, WinUI 3 on the
  self-contained Windows App SDK runtime), the runtime files that the settings app loads, `LICENSE` and `licenses\`.
- The zip holds the same folder at its root, plus the installer scripts when they exist.
- The zip is deterministic: entries are sorted ordinally, with fixed timestamps (2000-01-01 00:00:00) and no
  extra metadata, so the same folder always gives the same bytes.

The version comes from `crates\vitalis-core\Cargo.toml`. That crate inherits the version from `[workspace.package]`
in the root `Cargo.toml`.

## Runtime pruning

`build-app.ps1` removes the Windows App SDK files that Vitalis never loads: the AI, vision, imaging, search and
workload components, `DirectML.dll` and `onnxruntime.dll`. The list is explicit, in `$unusedComponents`; a runtime
file that is not on it stays in the package. `-KeepAllComponents` skips the step, for diagnosis.

## Install round trip

`Test-InstallRoundTrip.ps1` installs and uninstalls Vitalis in scratch folders and a scratch registry key. It prints one
PASS or FAIL line per check and exits 1 when a check fails.

- Without a parameter, it builds a fake package in `%TEMP%`. A copy of `ping.exe` stands in for `Vitalis.exe`.
- With `-PackageDir dist\Vitalis`, it installs and uninstalls a copy of that folder, made in `%TEMP%` without the
  `.vitalis-dist` marker. `dist\Vitalis` holds no installer scripts, so the test takes `Install-Vitalis.ps1` and
  `Uninstall-Vitalis.ps1` from this folder, the files `build-app.ps1` adds to the zip. The installed `Vitalis.exe` is
  never started: a copy of `ping.exe` under the install folder stands in for it.

The package folder must hold `Vitalis.exe`, `VitalisSettings.exe` and `licenses\`. A relative path resolves from the
current folder. The test never writes the real HKCU Run key and never creates `%LOCALAPPDATA%\Vitalis` or
`%LOCALAPPDATA%\Programs\Vitalis`.

## Continuous integration

The native job in `.github/workflows/windows.yml` runs `build-windows.ps1`, `build-app.ps1`, then
`Test-InstallRoundTrip.ps1` twice: without a parameter, and with `-PackageDir dist\Vitalis`. After that it uploads the
zip and its `.sha256`. The zip holds the same files as `dist\Vitalis`, without the marker, plus the two installer scripts. CI does not
extract the zip; it runs the round trip on the folder.
