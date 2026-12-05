# Vitalis

Vitalis is a lightweight system monitor for the Windows notification area and the macOS menu bar. Each enabled indicator shows one live reading: processor, graphics, memory, disk, network, temperature, battery and, optionally, weather. Hovering an indicator opens a panel with the current value, a history chart and the processes that use the resource most.

The core is written in Rust and shared by both platforms. Each platform has a native shell: Win32 with Direct2D and a separate WinUI 3 settings window on Windows, and AppKit with SwiftUI on macOS. Minimum CPU and memory use is the first criterion for every choice, and a feature that is turned off costs nothing.

## Platforms

- Windows 10 22H2 and Windows 11, x64.
- macOS 14 or later on Apple Silicon. The macOS shell is planned for later phases on a Mac.

## Status

Vitalis is under development, and Windows comes first. The shared core and the Windows shell are built and checked on Windows before the macOS shell starts on a Mac. There is no release yet. No CPU, memory, accuracy or hardware result is published until it has been measured and recorded.

The specification and the plan are in [`specs/vitalis-system-monitor/`](specs/vitalis-system-monitor/).

## Build

Planned entry points:

- `cargo test --workspace`: the Rust core and sensor tests.
- `scripts/build-windows.ps1`: the Windows build, native tests and package (Windows phase W6).
- `scripts/build-macos.sh`: the macOS build (macOS phase M2).

## Repository layout

- `crates/vitalis-core/`: the platform-free core: settings, thresholds, formatting, history, optional network logic and the C ABI.
- `crates/vitalis-sensors/`: the sampler trait, the Windows and macOS samplers and a fake sampler for tests.
- `include/`: the hand-written C header `vitalis_core.h`.
- `native/windows/`: the resident Win32 app, the UI-free `Platform/` library and the WinUI 3 settings app.
- `native/macos/`: the Swift and AppKit app (macOS phases).
- `design/vitalis-design-system/`: the design package, which is the visual standard.
- `specs/`: specifications, plans and validation records.
- `adr/`: architecture decision records.
- `docs/`: the user guide (planned).
- `licenses/`, `packaging/`, `scripts/`, `tools/`: licenses, packaging, build scripts and generators.

## Documentation

- [`ARCHITECTURE.md`](ARCHITECTURE.md): architecture summary and project conventions.
- [`api.md`](api.md): the C ABI reference.
- [`docs/user-guide.md`](docs/user-guide.md): how each indicator, panel and setting behaves (planned).
- [`design/vitalis-design-system/`](design/vitalis-design-system/): tokens, icons and component previews.
- [`adr/`](adr/): architecture decision records.
- [`AGENTS.md`](AGENTS.md): rules for contributors and coding agents.
- [`CHANGELOG.md`](CHANGELOG.md): release history.

## License

Vitalis is licensed under the [MIT License](LICENSE). Third-party dependencies and assets keep their own licenses, which are recorded in `licenses/`.
