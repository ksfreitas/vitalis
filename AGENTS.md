# Vitalis

## Purpose and status

Vitalis is a lightweight system monitor for the Windows notification area and the macOS menu bar. The Rust core in `crates/` holds all platform-free logic and the C ABI. The native shells in `native/` draw the surfaces and own the operating-system events.

The feature is specified in `specs/archived/vitalis-system-monitor/` and built in this repository, Windows first. The macOS phases were built on a Mac on 2026-12-07. Their automated checks ran there. The hands-on checks of version 0.1.0, on macOS and on Windows, are done and recorded as Pass in the validation records. The hands-on checks of version 0.1.1 are done on both platforms, as reported by the owner on 2026-12-11. The records in `specs/archived/popup-history-storage/validation/` still list their rows as recorded, some of them Partial or Not run, and no measured value is recorded for the rest. Nothing is verified on hardware until its validation record says so.

The first release, v0.1.0 (2026-12-08), is on GitHub with the macOS zip: Apple Silicon, macOS 14 or later, ad-hoc signed and not notarized. On 2026-12-09 the Windows zip was attached to the same release. It is not code-signed.

Version 0.1.1 is prepared on 2026-12-10: row charts, history of every numeric row also while panels are closed, the Frequency row and the background history interval. The core and the macOS shell were built and checked on a Mac. The Windows shell of 0.1.1 is implemented, includes the experimental taskbar mode, and was built on a Windows PC on 2026-12-10. It built clean at warning level 4. `tests.exe` ran with 19 known failures that also fail on the tree before this work (tray golden pixel differences of the tray font on that machine). The offscreen panel renders were compared. On 2026-12-11, `render-panels.ps1` and `run-panel-check.ps1` both passed, the second for the CPU module only, as `specs/archived/popup-history-storage/validation/windows-2026-12-10.md` records. Its hands-on checks are done, as reported by the owner on 2026-12-11. The records in `specs/archived/popup-history-storage/validation/` still list their rows as recorded, some of them Partial or Not run, and no measured value is recorded for the rest. Nothing is verified on Windows hardware until its validation record says so. The release is not tagged or published yet.

## Project map

- `crates/vitalis-core/`: settings, catalog, planner, thresholds, formatting, history, the update-check logic and the C ABI.
- `crates/vitalis-sensors/`: the `Sampler` trait, the Windows samplers, the fake sampler used by tests and the macOS samplers (built in phase M1).
- `include/`: the hand-written C header, checked against the Rust ABI by a contract test.
- `api.md`: the consumer reference of the C ABI.
- `native/windows/`: the resident Win32 app (`Vitalis/`, which also holds the host of the experimental taskbar widget, `Host/Taskbar*.cpp`), the UI-free `Platform/` library, the WinUI 3 settings app (`VitalisSettings/`), the string files (`Strings/`) and the native tests (`Tests/`).
- `native/macos/`: the Swift and AppKit app, built on a Mac (phases M2 and M3). `project.yml` is the XcodeGen spec of the committed `Vitalis.xcodeproj` (ADR 0012).
- `design/vitalis-design-system/`: the design package, the visual standard. Generated code comes from it through `tools/`, and generated files are not edited by hand.
- `specs/archived/vitalis-system-monitor/`: specification, architecture, contracts, plan and validation records.
- `specs/archived/taskbar-widget/`: specification, architecture, contracts, plan and validation records of the experimental taskbar widget (Windows 11). The widget is not verified on hardware, except for what its spike record shows.
- `adr/`: architecture decision records, named `NNNN-slug.md`.
- `docs/user-guide.md`: the user guide.
- `licenses/`: licenses and provenance of dependencies and assets.
- `packaging/windows/`: `build-app.ps1` (app folder and release zip), `Install-Vitalis.ps1`, `Uninstall-Vitalis.ps1` and `Test-InstallRoundTrip.ps1`.
- `native/windows/third_party/pawnio/`: the PawnIO installer and signed modules, pinned by SHA-256 (ADR 0018). Not edited by hand.
- `packaging/macos/`: `build-app.sh` (the ad-hoc signed release zip and its SHA-256 file) and `smoke-test.sh` (starts the unpacked app once).
- `scripts/build-windows.ps1`: MSBuild of the native solution, the package and `tests.exe`.
- `scripts/build-macos.sh`: the Xcode build of the macOS app, and its unit tests with `--test`.
- `tools/`: the generators `gen-tokens` and `gen-assets` (build-time, not shipped), and `tools/windows/` with the build and validation scripts, including `tools/windows/validate/`.
- `tools/tests/`: the macOS checks, the pt-BR and en-US strings parity test and the menu bar golden test.
- `.github/workflows/`: `windows.yml` and `macos.yml`. `macos.yml` runs on the `macos-15` runner, because GitHub retired `macos-14`.

## Development guidance

- **Lightness first.** Minimum CPU and memory use is the first criterion for every choice, before convenience. When two designs meet the requirement, pick the cheaper one and record the trade-off in an ADR.
- **Disabled means free.** A disabled indicator or optional reading causes no sampling, no timer, no history write and no network use. The planner (`crates/vitalis-core/src/planner.rs`) decides what each tick reads. Do not add a source outside that plan.
- **Core returns codes.** The core returns status codes, reason codes and numbers, never display text. Shells own their strings.
- **Strings in both languages.** Every user-visible string exists in pt-BR and en-US, comes from the shell's resource files and is never hard-coded. Unknown system languages fall back to pt-BR. Text follows the tone of the design package: direct, short nouns as labels, no emoji, no exclamation marks and no marketing text.
  - Exception: the tray labels in the `kPolicies` table of `native/windows/VitalisSettings/IndicatorsModel.cpp` (for example `CPU`, `DN` and `UP`) are literals that mirror the icon labels of the core catalog, and the unit symbols of readings (for example W, rpm, fps, ms, Hz, the degree sign and the rate units) are language-neutral literals. They are the accepted exception to this rule.
- **Design package as standard.** `design/vitalis-design-system/` defines the surfaces, tokens, tray rules and tone. Its `README.md` wins over component files, and component files win over comments in the token files. Do not copy art, names, layouts or text from another monitor, and do not ship font files.
- **One thread per core handle.** A shell calls one core handle from one thread. The core starts no thread of its own. The only extra threads are the optional readings, while they are enabled; the taskbar probe thread, while taskbar mode is on (ADR 0022); and the tray menu thread, which starts at the first right click and lasts until the process exits, and never calls the core (ADR 0008, amendment of 2026-12-27). The ETW readings of the Network panel exist only while that panel is open (ADR 0009).
- **The ABI is a contract.** `include/vitalis_core.h` and the Rust structs change together, and the header contract test must pass. Struct sizes and field offsets are part of the ABI. The per-tick path passes binary data only; JSON is for cold calls.
- **Network only with an ADR.** The network uses are the update check and the ICMP latency probe (ADR 0006). Write the ADR before any code that makes a request. No other network call is allowed.
- **Open-source dependencies only.** Every dependency and redistributed asset gets its license and provenance recorded in `licenses/` in the same change. Native operating-system APIs are platform facilities, not dependencies. Named exception: the Windows App SDK runtime, under the Microsoft license terms. The owner accepted it for the settings process (ADR 0001, amendment of 2026-12-07), and the tray menu of the resident process loads the same runtime since ADR 0008, amendment of 2026-12-27, which records the memory cost (`licenses/README.md`). NVML (`nvml.dll`) is loaded at run time from the installed NVIDIA display driver and never shipped; it is treated as a platform facility (ADR 0018).
- **No elevation by default, no drivers, no services.** Vitalis runs without administrator rights. The only elevation is the optional elevated mode (ADR 0010) that the user turns on in Settings: a logon scheduled task with highest privileges that starts Vitalis elevated, needed for the per-process network list (ADR 0009) and for the hardware sensors of ADR 0018. Never a kernel driver of our own and never a service. The one exception is the bundled, signed PawnIO driver, used for reads plus the index and select writes that reading needs, installed by the elevated-mode helper and used only inside the elevated mode (ADR 0018).
- **Private macOS APIs are optional.** IOReport and the HID temperature services are private APIs. Each needs an ADR, and each must report an unavailable state when it fails.
- **Decision changes are amendments.** When a decision changes, add an `## Amendment` section to its ADR. Do not rewrite the original decision.

## Phasing for this feature

This feature replaces the platform-parity rule of telaviva-oled, which requires every feature to ship on both platforms in the same change. For Vitalis the phasing in `specs/archived/vitalis-system-monitor/plan.md` applies:

- Shared phases S1 to S4 (workspace, core, sampler trait and C ABI) run on the Windows development machine. They are checked there and, through CI, on macOS.
- Windows phases W1 to W6 run on the Windows development machine.
- macOS phases M1 to M3 follow the same plan. They were built on a Mac on 2026-12-07, and their automated checks ran there. Each one ends with a macOS checklist that is executed on the Mac. The hands-on macOS checks of version 0.1.0 are done and recorded as Pass in the validation records. The hands-on macOS checks of version 0.1.1 are done, as reported by the owner on 2026-12-11. The records in `specs/archived/popup-history-storage/validation/` still list their rows as recorded, some of them Partial or Not run, and no measured value is recorded for the rest.
- Polish (P) is platform-neutral documentation. It runs after W6 for the Windows release and is refreshed after M3.
- `/codeadvisor-dev:implement` on the Windows machine runs the S and W phases only.

## Claims

Keep three kinds of claim apart:

- **Intended:** what the specification, the architecture or the plan says the product will do.
- **Implemented:** what the code does. Unit tests with fake samplers prove the logic, not the hardware behavior.
- **Verified:** what a validation record shows after a run, on a named machine, with Pass or Fail per item.

The hands-on checks of macOS and Windows for version 0.1.0 are done and recorded as Pass in the validation records. The hands-on checks of version 0.1.1 are done on both platforms, as reported by the owner on 2026-12-11. The records in `specs/archived/popup-history-storage/validation/` still list their rows as recorded, some of them Partial or Not run, and no measured value is recorded for the rest. Hardware, accuracy and resource results (CPU, memory, wakeups, efficiency mode and network traffic) are recorded in `specs/archived/vitalis-system-monitor/validation/` only after a run. Do not write a measured value into docs, comments or commit messages before it exists.

## Commits and branches

- Commit messages are en-US, with the subject `type(scope): Sentence-case imperative subject`. The types are `feat`, `bug`, `hotfix` and `chore`. Example: `feat(sensors): Add Windows memory sampler`.
- Branches are plain kebab-case slugs, for example `vitalis-system-monitor`.
- Documentation and code comments are en-US.

## Quality gates

Run these before each commit. A failure blocks the commit.

- `cargo fmt --all -- --check`
- `cargo clippy --workspace --all-targets --locked -- -D warnings`
- `cargo test --workspace --all-targets --locked`
- Native code: MSVC warning level 4, with warnings treated as errors in `native/windows/Platform`.

Write each test before the code it checks and see it fail first, as the plan requires.

## Version

- The version has one source: the `version` field in `[workspace.package]` of the root `Cargo.toml`, which `crates/vitalis-core` inherits (`version.workspace = true`).
- Its copies are checked by `crates/vitalis-core/tests/version_consistency.rs`: `native/windows/Vitalis/app.manifest` (written as `X.Y.Z.0`), `native/macos/Vitalis/Info.plist`, `native/windows/Vitalis/Resources/Vitalis.rc`, `native/windows/VitalisSettings/VitalisSettings.rc` and `native/windows/VitalisSettings/app.manifest`. The `.rc` files write the numeric version fields as `X,Y,Z,0` and the text fields as `X.Y.Z.0`. The test skips files that do not exist yet.
- Cargo updates `Cargo.lock`. Do not edit it by hand.
- On a release, rename `## Unreleased` in `CHANGELOG.md` to the version heading and open a new empty `## Unreleased` section.

## Release procedure

1. Check the bundled third-party binaries for newer releases and update them when there is one. Today that is PawnIO in `native/windows/third_party/pawnio/`: compare `PawnIO_setup.exe` (releases of `namazso/PawnIO.Setup`) and the signed modules (releases of `namazso/PawnIO.Modules`) with the versions in that folder's `README.md`. When a newer release exists, follow the "Updating" bullet of that README (files, table, `SHA256SUMS`, the hash constants of `crates/vitalis-sensors/src/windows/pawnio/modules.rs`, the records in `licenses/`), read the release notes for module changes that affect the calls Vitalis makes, and run the checks. A new module version needs the sensor spike repeated on hardware before its sensor results count as verified. When there is no newer release, say so in the release notes of the work. A newer release is never taken without its signature and hash recorded.
2. Set the version in every copy listed above, and rename the `Unreleased` heading in `CHANGELOG.md` as the last bullet of the Version section says. Run `cargo test -p vitalis-core --test version_consistency --locked` and the quality gates.
3. Commit the change as `chore(release): Prepare version X.Y.Z`, then create an annotated tag `vX.Y.Z` on that commit.
4. On an Apple Silicon Mac, run `packaging/macos/build-app.sh` and `packaging/macos/smoke-test.sh`. Take the SHA-256 from the machine that built the zip.
5. Publish a GitHub Release for the tag `vX.Y.Z` in `ksfreitas/vitalis`, with `Vitalis-X.Y.Z-macos-arm64.zip` and its `.sha256` file attached. It must be neither a draft nor a pre-release. Attach `Vitalis-X.Y.Z-win-x64.zip` and its `.sha256` file too. Build both zips from the tagged commit, with `scripts/build-windows.ps1` and `packaging/windows/build-app.ps1`, so that both zips match the tag.
6. The in-app update check reads `releases/latest` of `ksfreitas/vitalis` (`UPDATE_REPOSITORY` in `crates/vitalis-core/src/net/update.rs`). GitHub's `releases/latest` ignores drafts and pre-releases, so publish the release as neither.
