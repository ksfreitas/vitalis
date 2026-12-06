# Vitalis

Vitalis is a lightweight system monitor for the Windows notification area and the macOS menu bar. Each enabled indicator shows one live reading: processor, graphics, memory, disk, network, temperature and battery. Hovering an indicator opens a panel with the current value, a history chart and, for the main resources, the processes that use them most.

The core is written in Rust and shared by both platforms. Each platform has a native shell: Win32 with Direct2D and a separate WinUI 3 settings window on Windows, and AppKit with SwiftUI on macOS. Minimum CPU and memory use is the first criterion for every choice, and a feature that is turned off costs nothing.

## Platforms

- Windows 10 22H2 and Windows 11, x64.
- macOS 14 or later on Apple Silicon. The macOS shell is planned for later phases on a Mac.

## Status

- **Windows**: implemented. The shared core, the tray indicators, the hover panels, the settings window, the history, the optional readings, the update check and the installer are in the repository.
- **macOS**: planned. The shell has not been started, and nothing has been run on a Mac.
- **Verification**: nothing is verified on hardware unless a validation record says so. The records are in [`specs/vitalis-system-monitor/validation/`](specs/vitalis-system-monitor/validation/).
- **Release**: none yet.

The specification and the plan are in [`specs/vitalis-system-monitor/`](specs/vitalis-system-monitor/).

## Install

For end users, the Windows install is a zip file with a SHA-256 file. It installs per user, without administrator rights:

1. Check the zip against its `.sha256` file.
2. Extract the zip, then run `Install-Vitalis.ps1` from the extracted folder.

[`docs/user-guide.md`](docs/user-guide.md) has the steps, the options and the uninstall.

## Build

### Requirements (Windows)

- Windows 11 x64 with Windows PowerShell 5.1.
- Visual Studio 2022, version 17.14 or newer, with these components:
  - Desktop development with C++;
  - the C++ WinUI app development tools (`Microsoft.VisualStudio.ComponentGroup.WindowsAppSDK.Cpp`);
  - the Roslyn compiler.
- Windows 11 SDK, version 10.0.26100.
- Rust 1.80 or newer for the `x86_64-pc-windows-msvc` host.

The scripts never install components. When one is missing, the script names it and the step to take.

### Commands

Run these from the repository root:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-windows.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File packaging\windows\build-app.ps1
```

- `scripts\build-windows.ps1` checks the toolchain, builds `native\windows\Vitalis.sln` for x64, and runs `tests.exe`. The outputs are in `native\windows\build\Release\x64\`: `Vitalis.exe`, `VitalisSettings.exe` and `tests.exe`. The Rust core is built inside the same MSBuild run.
- `packaging\windows\build-app.ps1` packages the last build. It writes `dist\Vitalis\` and `dist\Vitalis-<version>-win-x64.zip`, with a `.sha256` file next to the zip. It does not run MSBuild.

Both scripts accept `-Configuration Debug` and `-VitalisBuildRoot <folder>`. Pass the same values to both.

### Tests and quality gates

These commands are the gates that run before each commit (see [`AGENTS.md`](AGENTS.md)):

```powershell
cargo fmt --all -- --check
cargo clippy --workspace --all-targets --locked -- -D warnings
cargo test --workspace --all-targets --locked
```

The native tests are `tests.exe`, which `scripts\build-windows.ps1` builds and runs. The native code builds at MSVC warning level 4, and `native\windows\Platform` treats warnings as errors.

The header contract test, `crates\vitalis-core\tests\header_contract.rs`, checks [`include/vitalis_core.h`](include/vitalis_core.h) against the Rust exports.

### Continuous integration

- `.github/workflows/windows.yml`: the Rust checks on Windows, the native build and tests, the release package and the install round trip.
- `.github/workflows/macos.yml`: the Rust checks on macOS 14. The native macOS job is added in phase M3.

## Packaging

`packaging\windows\build-app.ps1` produces:

- `dist\Vitalis\`: the app folder, with `Vitalis.exe`, `VitalisSettings.exe`, the runtime files of the settings app and `licenses\`.
- `dist\Vitalis-<version>-win-x64.zip` and its `.sha256` file. The zip is deterministic and holds the same folder at its root, with the installer scripts.

`packaging\windows\Test-InstallRoundTrip.ps1` installs and uninstalls the package in scratch folders and a scratch registry key. It does not write the real sign-in entry or the real settings folder. The packaging details are in [`packaging/windows/README.md`](packaging/windows/README.md).

## Repository layout

- `crates/vitalis-core/`: the platform-free core: settings, catalog, planner, thresholds, formatting, history, optional network logic and the C ABI.
- `crates/vitalis-sensors/`: the sampler trait, the Windows and macOS samplers, and a fake sampler for tests.
- `include/`: the hand-written C header `vitalis_core.h`.
- `native/windows/`: the resident Win32 app (`Vitalis/`), the UI-free `Platform/` library, the WinUI 3 settings app (`VitalisSettings/`), the native strings (`Strings/`) and the native tests (`Tests/`).
- `native/macos/`: the Swift and AppKit app (macOS phases).
- `design/vitalis-design-system/`: the design package, which is the visual standard.
- `specs/`: specifications, plans, contracts and validation records.
- `adr/`: architecture decision records.
- `docs/`: the user guide.
- `licenses/`, `packaging/`, `scripts/`, `tools/`: licenses, packaging, build scripts and generators.

## Documentation

- [`docs/user-guide.md`](docs/user-guide.md): install, the indicators and panels, settings, optional readings, privacy and troubleshooting.
- [`api.md`](api.md): the C ABI reference.
- [`ARCHITECTURE.md`](ARCHITECTURE.md): the architecture summary and the project conventions.
- [`specs/vitalis-system-monitor/`](specs/vitalis-system-monitor/): specification, architecture, contracts, plan and validation records.
- [`design/vitalis-design-system/`](design/vitalis-design-system/): tokens, icons and component previews.
- [`adr/`](adr/): architecture decision records.
- [`AGENTS.md`](AGENTS.md): rules for contributors and coding agents.
- [`CHANGELOG.md`](CHANGELOG.md): the change history.

## License

Vitalis is licensed under the [MIT License](LICENSE). Third-party dependencies and assets keep their own licenses, which are recorded in [`licenses/`](licenses/).
