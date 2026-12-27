<p align="center">
  <img src="docs/assets/vitalis-app.svg" alt="Vitalis icon" width="128">
</p>

<h1 align="center">Vitalis</h1>

<p align="center">
  A lightweight system monitor for the Windows taskbar and the macOS menu bar.
</p>

<p align="center">
  <a href="https://github.com/ksfreitas/vitalis/actions/workflows/macos.yml"><img alt="macOS checks" src="https://github.com/ksfreitas/vitalis/actions/workflows/macos.yml/badge.svg"></a>
  <a href="https://github.com/ksfreitas/vitalis/actions/workflows/windows.yml"><img alt="Windows checks" src="https://github.com/ksfreitas/vitalis/actions/workflows/windows.yml/badge.svg"></a>
  <a href="LICENSE"><img alt="License: MIT" src="https://img.shields.io/badge/license-MIT-blue.svg"></a>
  <img alt="Platforms: Windows 10/11, macOS implemented" src="https://img.shields.io/badge/platforms-Windows%2010%2F11%20%7C%20macOS%20implemented-lightgrey.svg">
</p>

<p align="center">
  Rust core and native UI.
</p>

## What it does

Vitalis has no main window. On Windows 11, by default the enabled indicators are drawn in one widget on the taskbar. In tray mode, and on Windows 10, each enabled indicator is one small icon in the notification area. On macOS, it is one item in the menu bar. Each shows one live reading.

- **Indicators.** Processor (`CPU`), graphics (`GPU`, or one icon per GPU), memory (`MEM`), the system disk (`SSD`, with up to eight disks in total), network download and upload (`DN` and `UP`) are on by default. Temperature (`TMP`), graphics temperature (`GTP`) and video memory (`VRAM`) are off by default. Each indicator shows its number, a bar, or the last five samples as columns.
- **Panels.** Click an indicator, or press Enter or Space on it, to open its panel. Hovering shows only the tooltip. A panel shows the current value and its state, the secondary numbers, and a history chart with ranges from 1 hour to 7 days. The processor, graphics, memory and disk panels also list the processes that use each resource most: `process_rows` of them (1 to 50), set by **Listed processes** in Settings. The default is 4 on Windows and 10 on macOS.
- **States.** Most indicators have a warning and a critical threshold that you can change in Settings; the network rates have none. The state is also written in words, so it never depends on color alone.
- **History.** A fixed-size file keeps up to seven days of history. A hidden indicator keeps recording history unless you turn off **Keep history while hidden**, which is on by default.
- **Settings.** A separate window with the pages General, Indicators, Disks, Optional and About. It runs only while it is open.
- **Optional readings.** Off by default: frame rate for the graphics panel (Windows only, with a one-time administrator command that Settings shows) and latency (an ICMP echo to the default gateway or to a host you type).
- **Elevated mode.** Off by default. It is needed for the per-process list of the Network panel, and for the processor, motherboard and memory temperatures and the motherboard fans, which need the PawnIO sensor driver. You turn it on in Settings, a UAC prompt confirms it, and Vitalis then starts elevated through a logon task with the highest privileges. Otherwise Vitalis runs without administrator rights.
- **Disabled means free.** The design rule is that a disabled indicator or optional reading is not sampled, has no timer, writes no history and makes no network request. Hidden indicators are still sampled while **Keep history while hidden** is on.

Screenshots: not added yet.

## Status

The Windows requirements are Windows 10 version 22H2 or Windows 11, 64-bit. The validation records so far come from Windows 11, and from one Mac running macOS 27.2.1 for the macOS automated checks. macOS 14 or later on Apple Silicon is implemented. The hands-on macOS checks are done and recorded as Pass.

| Area | State |
| --- | --- |
| Windows | Implemented. The shared core, the tray indicators, the panels, the settings window, the history, the optional readings and the installer are in the repository. Automated tests pass on the last run. The hands-on checks on Windows are done and recorded as Pass. |
| Taskbar mode | Implemented on Windows 11 as the default display mode, with a left or right position on the taskbar. On Windows 10 the tray icons show. |
| Hardware checks | Done. The hands-on checks on macOS and Windows are recorded as Pass in [`specs/archived/vitalis-system-monitor/validation/`](specs/archived/vitalis-system-monitor/validation/). |
| macOS | Implemented, and its automated checks pass on one Mac. The hands-on checks are done and recorded as Pass, see [`specs/archived/vitalis-system-monitor/validation/macos-checklist.md`](specs/archived/vitalis-system-monitor/validation/macos-checklist.md). |
| Update check | Configured for `ksfreitas/vitalis`. It tells you about a newer release and never downloads or installs anything. |
| Release | [v0.1.1](https://github.com/ksfreitas/vitalis/releases/tag/v0.1.1), with the Windows zip (x64, not code-signed). The macOS zip of this version is attached after it is built on a Mac; [v0.1.0](https://github.com/ksfreitas/vitalis/releases/tag/v0.1.0) has the macOS zip and the Windows zip of the first release. |

Resource use is measured in the validation records, not in this README.

## Install

The first release, [v0.1.0](https://github.com/ksfreitas/vitalis/releases/tag/v0.1.0), has the macOS zip and the Windows zip.

### macOS

This needs an Apple Silicon Mac with macOS 14 or later. The zip is ad-hoc signed and not notarized, so macOS blocks its first launch.

1. Download `Vitalis-0.1.0-macos-arm64.zip` and `Vitalis-0.1.0-macos-arm64.zip.sha256` from the [v0.1.0 release](https://github.com/ksfreitas/vitalis/releases/tag/v0.1.0).
2. In Terminal, in the folder with both files, run `shasum -a 256 -c Vitalis-0.1.0-macos-arm64.zip.sha256`. It must print `OK`.
3. Extract the zip and move `Vitalis.app` to `/Applications`.
4. Open `Vitalis.app`. macOS refuses it. Open System Settings, choose Privacy & Security, click **Open Anyway** next to the message about Vitalis, and confirm with your login password or Touch ID.

Vitalis runs in the menu bar and has no Dock icon unless you turn on **Show in Dock**. Its files are in `~/Library/Application Support/Vitalis`. To uninstall, turn off **Open at login** in Settings > General, quit Vitalis from its menu bar item, and move `Vitalis.app` to the Trash. Delete `~/Library/Application Support/Vitalis` too to remove your settings and history. The [user guide](docs/user-guide.md#install-on-macos) has the details.

### Windows

Download `Vitalis-0.1.1-win-x64.zip` and `Vitalis-0.1.1-win-x64.zip.sha256` from the [v0.1.1 release](https://github.com/ksfreitas/vitalis/releases/tag/v0.1.1). A zip you build yourself is at `dist\Vitalis-<version>-win-x64.zip` (see [Build and test](#build-and-test)).

1. Check the zip against its `.sha256` file. In PowerShell, run `Get-FileHash -Algorithm SHA256 .\Vitalis-0.1.1-win-x64.zip` and compare the hash with the first word in the `.sha256` file.
2. Extract the zip, then run the installer from the extracted folder:

   ```powershell
   powershell -NoProfile -ExecutionPolicy Bypass -File .\Install-Vitalis.ps1
   ```

The installer works for your user account only, and needs no administrator rights. Vitalis runs without administrator rights too, except in the optional elevated mode, which is off by default and which you turn on in Settings. It copies the app to `%LOCALAPPDATA%\Programs\Vitalis`, adds a Start menu shortcut, and adds a sign-in entry for your user. Vitalis installs no service. The elevated mode can install one sensor driver, PawnIO, which Vitalis uses only for its sensor readings. To uninstall, run `Uninstall-Vitalis.ps1` from the install folder. Your settings stay in `%LOCALAPPDATA%\Vitalis` unless you add `-RemoveUserData`.

The zip is not code-signed yet, so Windows may show an unknown publisher warning. [`docs/user-guide.md`](docs/user-guide.md) has the steps and the options, and [`packaging/windows/README.md`](packaging/windows/README.md) describes the package.

## Build and test

### Requirements (Windows)

- Windows 11 x64 with Windows PowerShell 5.1.
- Visual Studio 2022, version 17.14 or newer, with the Desktop development with C++ workload, the C++ WinUI app development tools (`Microsoft.VisualStudio.ComponentGroup.WindowsAppSDK.Cpp`) and the Roslyn compiler.
- Windows 11 SDK, version 10.0.26100.
- Rust 1.80 or newer for the `x86_64-pc-windows-msvc` host.

The scripts never install components. When one is missing, the script names it and the step to take.

### Commands

Run this from the repository root:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-windows.ps1
```

- `scripts\build-windows.ps1` builds `native\windows\Vitalis.sln` for x64, packages the app and runs the native tests (`tests.exe`). The outputs are in `native\windows\build\<Configuration>\x64\`: `Vitalis.exe`, `VitalisSettings.exe` and `tests.exe`. The Rust core is built in the same MSBuild run. After MSBuild the script runs `packaging\windows\build-app.ps1`, which writes `dist\Vitalis\` and `dist\Vitalis-<version>-win-x64.zip`, with a `.sha256` file next to the zip. `dist\` and the zip are kept when a test fails.
- `packaging\windows\build-app.ps1` packages the last build on its own. It does not run MSBuild.

Both scripts accept `-Configuration`, `-VitalisBuildRoot <folder>` and `-NoZip`, which writes the app folder only, without the zip and its `.sha256` file. Pass the same values to both.

### Requirements (macOS)

- An Apple Silicon Mac (arm64), with macOS 14 or later as the deployment target.
- Xcode in `/Applications/Xcode.app`, or in the folder that `DEVELOPER_DIR` names. The command line tools alone do not build the app.
- Rust 1.80 or newer from rustup. The build script adds the `aarch64-apple-darwin` target.
- XcodeGen is needed only to regenerate `native/macos/Vitalis.xcodeproj` from `native/macos/project.yml` (`brew install xcodegen`). The generated project is committed, so the build works without XcodeGen.

### Commands (macOS)

Run these from the repository root:

```sh
scripts/build-macos.sh
scripts/build-macos.sh --test
packaging/macos/build-app.sh
packaging/macos/smoke-test.sh
```

- `scripts/build-macos.sh` builds the Rust core and the Swift app, and writes `build/macos/Vitalis.app`.
- `scripts/build-macos.sh --test` runs the unit tests of the app. The variable `VITALIS_TEST_ONLY` limits the run to the tests it names.
- `packaging/macos/build-app.sh` builds the app, signs it ad-hoc and writes `dist/Vitalis-<version>-macos-arm64.zip` with its `.sha256` file. The zip is not notarized.
- `packaging/macos/smoke-test.sh` unpacks the zip into a temporary folder and starts the app once against a temporary data folder. [`packaging/macos/README.md`](packaging/macos/README.md) lists the steps.

The shell checks in `tools/tests/` (`test-strings-parity.sh` and `test-menubar-renderer.sh`) run from the repository root too.

### Tests and quality gates

These are the gates that run before each commit (see [`AGENTS.md`](AGENTS.md)):

```powershell
cargo fmt --all -- --check
cargo clippy --workspace --all-targets --locked -- -D warnings
cargo test --workspace --all-targets --locked
```

The native code builds at MSVC warning level 4, and `native\windows\Platform` treats warnings as errors. The header contract test, `crates\vitalis-core\tests\header_contract.rs`, checks [`include/vitalis_core.h`](include/vitalis_core.h) against the Rust exports.

### Continuous integration

- `.github/workflows/windows.yml` (workflow "Windows checks") has two jobs. `rust` runs the format, lint and test gates. `native` builds the solution, runs the native tests, builds the package and zip, and runs the install round trip twice: on a fake package and on the packaged folder. The job uploads the zip and its `.sha256` file. CI runs no hardware checks.
- `.github/workflows/macos.yml` runs on the `macos-15` runner with two jobs. `rust` runs the Rust gates, and `native` builds the Swift app, runs its tests and runs the smoke test of the release zip. GitHub retired the `macos-14` runner image, so the workflow uses `macos-15`.

## Repository layout

| Path | Contents |
| --- | --- |
| `crates/vitalis-core/` | The platform-free core: settings, catalog, planner, thresholds, formatting, history, optional network logic and the C ABI. |
| `crates/vitalis-sensors/` | The sampler trait, the Windows samplers, the macOS samplers (implemented, hands-on checks done and recorded as Pass), and a fake sampler for tests. |
| `include/` | The hand-written C header `vitalis_core.h`. |
| `native/windows/` | The resident Win32 app, the UI-free `Platform/` library, the WinUI 3 settings app, the native strings and the native tests. |
| `native/macos/` | The Swift and AppKit app (macOS phases). |
| `design/vitalis-design-system/` | The design package, which is the visual standard. |
| `specs/`, `adr/`, `docs/` | Specifications and validation records, architecture decision records, and the user guide. |
| `licenses/`, `packaging/`, `scripts/`, `tools/` | Third-party licenses, packaging, build scripts and generators. |

## Documentation

- [`docs/user-guide.md`](docs/user-guide.md): install, indicators, panels, settings, optional readings, privacy and troubleshooting.
- [`api.md`](api.md): the C ABI reference.
- [`ARCHITECTURE.md`](ARCHITECTURE.md): the architecture summary and the project conventions.
- [`specs/archived/vitalis-system-monitor/`](specs/archived/vitalis-system-monitor/): the specification, architecture, contracts, plan and validation records.
- [`adr/`](adr/): architecture decision records.
- [`design/vitalis-design-system/`](design/vitalis-design-system/): tokens, icons and component previews.
- [`CHANGELOG.md`](CHANGELOG.md): the change history.
- [`AGENTS.md`](AGENTS.md): rules for contributors and coding agents.

## Design

Vitalis follows the design package in [`design/vitalis-design-system/`](design/vitalis-design-system/). It defines the surfaces, the light and dark tokens, the tray icon rules at each display scale, and the tone of the text. Its README wins over the component files. It also forbids copying art, names, layouts or text from other monitors. The app icon in [`docs/assets/`](docs/assets/) is a copy of the package logo.

## Privacy

Vitalis makes network requests in two cases only.

- **Update check.** It runs when About opens, or when you press **Check now**. Vitalis asks the GitHub releases API for the latest release of `ksfreitas/vitalis`. The request has a generic `User-Agent` with the app version, and no account, token or device identifier. It downloads nothing. On macOS it also runs by itself at most every 6 hours, until you turn it off in About.
- **Latency**, only while it is turned on (off by default). The echoes go to the default gateway or to the host you type. For a host name, the DNS servers of your PC resolve the name first, and they see it.

Vitalis keeps its files in `%LOCALAPPDATA%\Vitalis` on Windows and in `~/Library/Application Support/Vitalis` on macOS: your settings, its history (up to seven days) and small state files, including the sensors it found and the result of the last update check. On Windows it also keeps a diagnostic log there. On macOS the diagnostics go to the unified log, and nothing is written to a file. The [user guide](docs/user-guide.md#files-on-your-pc) lists them.

## Contributing

Read [`AGENTS.md`](AGENTS.md) and [`ARCHITECTURE.md`](ARCHITECTURE.md) before you change the code. Two rules from them:

- Commit messages are in en-US, with the subject `type(scope): Sentence-case imperative subject`. The types are `feat`, `bug`, `hotfix` and `chore`.
- Before each commit, run the three cargo gates in [Tests and quality gates](#tests-and-quality-gates). A failure blocks the commit.

## License

Vitalis is licensed under the [MIT License](LICENSE). Third-party dependencies and assets keep their own licenses, which are recorded in [`licenses/`](licenses/README.md).
