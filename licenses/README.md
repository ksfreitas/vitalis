# Third-party licenses and provenance

This folder records the license and provenance of every dependency and redistributed asset of Vitalis. Its format follows the telaviva-oled record (`../../telaviva-oled/licenses/`).

## Rule

- Vitalis uses open-source dependencies only (`AGENTS.md`). Each dependency and each redistributed asset has its license and provenance recorded here, in the same change that adds it.
- Native operating-system APIs (Win32, WinHTTP, IP Helper, the macOS frameworks) are platform facilities, not dependencies, and are not listed.
- This folder does not choose a license for Vitalis. The project is MIT-licensed (`../LICENSE`). Third-party licenses and notices keep their own terms.
- An entry marked **to be filled when added** is an open item. It is not a claim that the item complies.

## Rust crates (Cargo.lock)

Generated from `cargo metadata --format-version 1 --locked` on 2026-12-05, for the committed `Cargo.lock` (55 packages). Regenerate this table when `Cargo.lock` changes.

- **License**: the declared `license` expression of each crate, as Cargo reports it from the crate's `Cargo.toml`.
- **Source**: `crates.io` for registry crates; their checksums are recorded in `Cargo.lock`. `workspace path` for the workspace members.
- **Used by**: the workspace members whose dependency graph includes the crate. `itself` for a workspace member.
- **Ships in app**: `Yes` when the crate is linked into the app (`vitalis-core` as a static library, and `vitalis-sensors`), with the platform(s) where it is linked. `No` for `tools/gen-assets` and `tools/gen-tokens`, which are build-time tools and not shipped; for the crates only those tools use; and for procedural macros (`serde_derive` and the crates only it uses), which run inside the compiler and are not linked into the app.
- **Notices**: the copyright notices and the full license texts of the crates marked `Ships in app: Yes` are in `THIRD-PARTY-NOTICES.md`. The Windows release zip ships this folder under `licenses\`. The macOS app bundle ships `THIRD-PARTY-NOTICES.md` as `Contents/Resources/THIRD-PARTY-NOTICES.md`, and not this folder.

| Crate | Version | License | Source | Used by | Ships in app |
|---|---|---|---|---|---|
| adler2 | 2.0.1 | 0BSD OR MIT OR Apache-2.0 | crates.io | gen-assets | No, build-time tool only |
| arrayref | 0.3.9 | BSD-2-Clause | crates.io | gen-assets | No, build-time tool only |
| arrayvec | 0.7.9 | MIT OR Apache-2.0 | crates.io | gen-assets | No, build-time tool only |
| autocfg | 1.5.1 | Apache-2.0 OR MIT | crates.io | gen-assets | No, build-time tool only |
| base64 | 0.22.1 | MIT OR Apache-2.0 | crates.io | gen-assets | No, build-time tool only |
| bitflags | 1.3.2 | MIT/Apache-2.0 | crates.io | gen-assets | No, build-time tool only |
| bytemuck | 1.25.2 | Zlib OR Apache-2.0 OR MIT | crates.io | gen-assets | No, build-time tool only |
| cfg-if | 1.0.5 | MIT OR Apache-2.0 | crates.io | gen-assets | No, build-time tool only |
| crc32fast | 1.5.6 | MIT OR Apache-2.0 | crates.io | gen-assets | No, build-time tool only |
| data-url | 0.3.2 | MIT OR Apache-2.0 | crates.io | gen-assets | No, build-time tool only |
| euclid | 0.22.14 | MIT OR Apache-2.0 | crates.io | gen-assets | No, build-time tool only |
| fdeflate | 0.3.7 | MIT OR Apache-2.0 | crates.io | gen-assets | No, build-time tool only |
| flate2 | 1.1.11 | MIT OR Apache-2.0 | crates.io | gen-assets | No, build-time tool only |
| float-cmp | 0.9.0 | MIT | crates.io | gen-assets | No, build-time tool only |
| gen-assets | 0.1.0 | MIT | workspace path | itself | No, build-time tool (not shipped) |
| gen-tokens | 0.1.0 | MIT | workspace path | itself | No, build-time tool (not shipped) |
| imagesize | 0.13.0 | MIT | crates.io | gen-assets | No, build-time tool only |
| itoa | 1.0.19 | MIT OR Apache-2.0 | crates.io | gen-assets, vitalis-core | Yes, Windows and macOS |
| kurbo | 0.11.3 | Apache-2.0 OR MIT | crates.io | gen-assets | No, build-time tool only |
| libc | 0.2.191 | MIT OR Apache-2.0 | crates.io | vitalis-core, vitalis-sensors | Yes, macOS only |
| log | 0.4.35 | MIT OR Apache-2.0 | crates.io | gen-assets | No, build-time tool only |
| mach2 | 0.4.3 | BSD-2-Clause OR MIT OR Apache-2.0 | crates.io | vitalis-core, vitalis-sensors | Yes, macOS only |
| memchr | 2.8.3 | Unlicense OR MIT | crates.io | gen-assets, vitalis-core | Yes, Windows and macOS |
| miniz_oxide | 0.8.9 | MIT OR Zlib OR Apache-2.0 | crates.io | gen-assets | No, build-time tool only |
| miniz_oxide | 0.9.1 | MIT OR Zlib OR Apache-2.0 | crates.io | gen-assets | No, build-time tool only |
| num-traits | 0.2.19 | MIT OR Apache-2.0 | crates.io | gen-assets | No, build-time tool only |
| pico-args | 0.5.0 | MIT | crates.io | gen-assets | No, build-time tool only |
| png | 0.17.16 | MIT OR Apache-2.0 | crates.io | gen-assets | No, build-time tool only |
| proc-macro2 | 1.0.107 | MIT OR Apache-2.0 | crates.io | gen-assets, vitalis-core | No, procedural macro (compile time) |
| quote | 1.0.47 | MIT OR Apache-2.0 | crates.io | gen-assets, vitalis-core | No, procedural macro (compile time) |
| resvg | 0.45.1 | Apache-2.0 OR MIT | crates.io | gen-assets | No, build-time tool only |
| rgb | 0.8.53 | MIT | crates.io | gen-assets | No, build-time tool only |
| roxmltree | 0.20.0 | MIT OR Apache-2.0 | crates.io | gen-assets | No, build-time tool only |
| serde | 1.0.229 | MIT OR Apache-2.0 | crates.io | gen-assets, vitalis-core | Yes, Windows and macOS |
| serde_core | 1.0.229 | MIT OR Apache-2.0 | crates.io | gen-assets, vitalis-core | Yes, Windows and macOS |
| serde_derive | 1.0.229 | MIT OR Apache-2.0 | crates.io | gen-assets, vitalis-core | No, procedural macro (compile time) |
| serde_json | 1.0.154 | MIT OR Apache-2.0 | crates.io | gen-assets, vitalis-core | Yes, Windows and macOS |
| simd-adler32 | 0.3.10 | MIT | crates.io | gen-assets | No, build-time tool only |
| simplecss | 0.2.2 | Apache-2.0 OR MIT | crates.io | gen-assets | No, build-time tool only |
| siphasher | 1.0.4 | MIT OR Apache-2.0 | crates.io | gen-assets | No, build-time tool only |
| smallvec | 1.16.6 | MIT OR Apache-2.0 | crates.io | gen-assets | No, build-time tool only |
| strict-num | 0.1.1 | MIT | crates.io | gen-assets | No, build-time tool only |
| svgtypes | 0.15.3 | Apache-2.0 OR MIT | crates.io | gen-assets | No, build-time tool only |
| syn | 3.0.10 | MIT OR Apache-2.0 | crates.io | gen-assets, vitalis-core | No, procedural macro (compile time) |
| tiny-skia | 0.11.4 | BSD-3-Clause | crates.io | gen-assets | No, build-time tool only |
| tiny-skia-path | 0.11.4 | BSD-3-Clause | crates.io | gen-assets | No, build-time tool only |
| unicode-ident | 1.0.27 | (MIT OR Apache-2.0) AND Unicode-3.0 | crates.io | gen-assets, vitalis-core | No, procedural macro (compile time) |
| usvg | 0.45.1 | Apache-2.0 OR MIT | crates.io | gen-assets | No, build-time tool only |
| vitalis-core | 0.1.0 | MIT | workspace path | itself | Yes, app |
| vitalis-sensors | 0.1.0 | MIT | workspace path | itself, vitalis-core | Yes, app |
| windows-link | 0.2.1 | MIT OR Apache-2.0 | crates.io | vitalis-core, vitalis-sensors | Yes, Windows only |
| windows-sys | 0.61.2 | MIT OR Apache-2.0 | crates.io | vitalis-core, vitalis-sensors | Yes, Windows only |
| xmlwriter | 0.1.0 | MIT | crates.io | gen-assets | No, build-time tool only |
| zlib-rs | 0.6.9 | Zlib | crates.io | gen-assets | No, build-time tool only |
| zmij | 1.0.23 | MIT | crates.io | gen-assets, vitalis-core | Yes, Windows and macOS |

## Design package assets (`design/vitalis-design-system/`)

- **Provenance**: delivered by the project owner as the Vitalis design package (`Vitalis.zip`).
- **Ownership and license**: owned by the project owner, Cássio de Freitas e Silva (the copyright holder named in `../LICENSE`), and used under the project's MIT license. It is not a third-party asset.
- **Fonts**: no font file is shipped (FR-037). The package names system fonts only (Segoe UI Variable on Windows, SF Pro on macOS). It contains no `.ttf`, `.otf`, `.woff`, `.woff2` or `.eot` file.
- **Third-party notices**: no copyright or license notice in its text files (checked 2026-12-05).

Contents, kept as delivered:

- `README.md` (principles, tone, visual and Windows tray rules), `manifest.json`, `tokens.json` and `tokens.css`. `tokens.json` is the input of `tools/gen-tokens`.
- `api/`: Markdown reference for tokens and components.
- `assets/Icons/`: 11 SVG icons (battery, clock, cpu, disk, fan, gpu, memory, network, power, sensors, weather) and `README.md`.
- `assets/Logo/`: `vitalis-app.svg`, `vitalis-app-small.svg`, `vitalis-app-macos.svg`, `vitalis-mark.svg`, `vitalis-app-1024.png` and `README.md`.
- `assets/Tray/`: `digits-3x5.json` (tray digit data, input of `tools/gen-assets`) and `README.md`.
- `components/`: 13 component folders (specifications and previews) and `bundle.js`.

## Tray glyph data derived from the design package and drawn for bit/s (`tools/gen-assets/data/net-glyphs.json`)

- **Provenance**: the glyph shapes of the network tray icon (3 x 5 letters D N U P K M G, 4 x 7 digits and the units K M G, and the 5 x 5 down and up arrows) come from the reference implementation in the design package, `components/bundle.js`: lines 19 and 23 to 25, with the letter N from line 27 (the package defines N there as 110/101/101/101/101). The lowercase k, m, g and t (3 x 5 and 4 x 7, for the bit/s unit) are not in the design package: they were drawn in this repository on 2026-12-08, from no third-party source.
- **Ownership and license**: the same design package as above, owned by the project owner and used under the project's MIT license. It is not a third-party asset. The lowercase k, m, g and t are drawn in this repository and fall under the same MIT license.
- **Changes made**: the letter N is 101/111/111/111/101 instead of the shipped 110/101/101/101/101, which has no diagonal and reads as a broken D. The provenance note of the file records this change. `components/bundle.js` is not edited. The other glyphs keep the design package shapes; the lowercase k, m, g and t are added on top of them, as described in Provenance.
- **Use**: input of `tools/gen-assets`, which writes the net tables into `native/windows/Platform/PixelMasterData.h`. The generated tables are compiled into the app.

## Module icon geometry derived from the design package (`native/windows/Platform/ModuleIconData.h`, `native/windows/VitalisSettings/ModuleIcons.xaml`)

- **Provenance**: the path geometry of the nine module icons (cpu, gpu, memory, disk, network, sensors, fan, power and clock) from the design package `assets/Icons/*.svg`. The battery icon is not used: the battery indicator was removed on 2026-12-06, and it is left out of both files, as the weather icon is. `tools/gen-assets/src/icon_paths.rs` reads the SVGs through the usvg tree that the tool already uses (no new dependency) and writes them as absolute path commands. The weather icon is not used: weather was removed from the product, and it is left out of both files.
- **Ownership and license**: the same design package as above, owned by the project owner and used under the project's MIT license. It is not a third-party asset.
- **Changes made**: the shapes are the owner's. The generator applies the group and path transforms, writes rectangles and circles as paths, converts quadratic and arc segments to cubic curves, and rounds numbers to three decimals. The ink colour is not carried over: the shell paints each icon with its own colour. The owner's design package itself is not edited.
- **Use**: input of `tools/gen-assets`. The C++ header is included by the native tests only, so it is not part of a shipped binary. The XAML dictionary is merged by `VitalisSettings/App.xaml`, so it is part of the settings binary.

## UI icon geometry derived from the design package (`tools/gen-assets/data/ui-icons.json`, `native/windows/Platform/UiIconData.h`, `native/windows/VitalisSettings/UiIcons.xaml`)

The seventeen icons of the settings window (gear, bars, disk, sliders, info, drag handle, chevron, plus, pin, refresh, license, ping, frames, pixel, display, position and list) are copied from the SVG symbol sprite on line 75 of the owner's design package, `design/vitalis-design-system/components/WindowsSettings/preview.html`. They are the owner's design, used under the project's MIT license, and not a third-party asset; no icon from another application is used. The generator, `cargo run -p gen-assets`, turns them into fill-only geometry: the strokes are outlined with the tiny-skia stroker, and the knob fills of the sliders icon, which the sprite paints in the background colour, are applied as knockouts that cut the bars. The coordinates are rounded to three decimals. The owner's design package itself is not edited. The C++ header and the XAML dictionary are regenerated with the other gen-assets outputs. The XAML dictionary is merged by `VitalisSettings/App.xaml`, so it is part of the settings binary. The C++ header is included by the native tests only, so it is not part of a shipped binary.

## Settings window glyphs and app icon drawn in code (`native/macos/Vitalis/Settings/VitalisGlyphs.swift`)

- **Provenance**: the sidebar glyphs of the macOS Settings window (gear, menu bar, disk, sliders, info and drag handle) are drawn in SwiftUI `Canvas` code from the 16 px glyphs of the owner's design package, `design/vitalis-design-system/components/MacSettings/preview.html`. The About page draws the app icon (dark rounded plate, gradient ring and pulse line) from `design/vitalis-design-system/assets/Logo/vitalis-app-macos.svg`, on its 1024 grid.
- **Ownership and license**: the same design package as above, owned by the project owner and used under the project's MIT license. It is not a third-party asset; no icon from another application is used.
- **Use**: code only. No image file, asset catalog entry or font file is added for these glyphs.

## Build property file from Microsoft (`native/windows/HybridCRT.props`)

- **Provenance**: `native/windows/HybridCRT.props`, imported by `native/windows/Directory.Build.props:23`. Its header reads "Copyright (c) Microsoft Corporation. All rights reserved. Licensed under the MIT License."
- **License**: MIT, as the file header states. The file is a build input and is not copied into the app.
- **Effect on the binaries**: for Debug and Release it links the runtime and the STL statically and the C runtime dynamically (the Universal CRT import library). So code of the Microsoft Visual C++ runtime and STL is in the built executables. That code is Distributable Code under the Microsoft Software License Terms of Visual Studio.

## Icon derived from the design package (`native/windows/Vitalis/Resources/Vitalis.ico`)

- **Provenance**: generated by `tools/gen-assets` (`tools/gen-assets/src/main.rs:28-29` and `:38`) from the design package logo files `vitalis-app.svg` and `vitalis-app-small.svg`, at 16 to 256 px. Both executables carry it: `native/windows/Vitalis/Resources/Vitalis.rc:8` (`IDI_APP`) and `native/windows/VitalisSettings/VitalisSettings.rc:3`.
- **Ownership and license**: the same design package as above, owned by the project owner and used under the project's MIT license. It is not a third-party asset.

## macOS app icon set derived from the design package (`native/macos/Vitalis/Assets.xcassets/`)

- **Provenance**: generated by `tools/gen-assets` (`tools/gen-assets/src/macos_icon.rs`, with the resvg rasterizer that the tool already uses; no new dependency) from the design package logo files `vitalis-app-macos.svg` (128 px and up, the dark rounded plate on the 1024 px grid) and `vitalis-app-small.svg` (up to 32 px). The files are `Assets.xcassets/Contents.json`, `AppIcon.appiconset/Contents.json` and the ten PNGs of a macOS icon (16, 32, 128, 256 and 512 pt at 1x and 2x). The Vitalis app target compiles the catalog into `AppIcon.icns` and `Assets.car` (`native/macos/project.yml`). `tools/tests/test-app-icon.sh` checks the files and the built app.
- **Ownership and license**: the same design package as above, owned by the project owner and used under the project's MIT license. It is not a third-party asset, and the generated files are not edited by hand.

## Documentation images (`docs/assets/`)

- **Provenance**: `docs/assets/vitalis-app-1024.png` and `docs/assets/vitalis-app.svg` are copies of `design/vitalis-design-system/assets/Logo/vitalis-app-1024.png` and `vitalis-app.svg`. The SHA-256 values of each pair are equal (checked 2026-12-07).
- **Ownership and license**: the same design package as above. It is not a third-party asset.

## Tray context menu and line icons from telaviva-oled (`native/windows/Vitalis/TrayMenuWindow.xaml`, `TrayMenuWindow.xaml.cpp`, `Host/LineIcon.cpp`)

- **Provenance**: the owner's repository telaviva-oled, `native/windows/TelaViva/TrayMenuWindow.xaml`, `TrayMenuWindow.xaml.cpp` and `Host/LineIcon.cpp`. The Vitalis menu copies its markup and code, and three of its line icons (gear, info and power), with the changes the Vitalis menu needs: its own string table, the placement of `Platform/TrayMenuPlacement`, and the DPI of the monitor under the icon. The copied files keep the template header "Copyright (c) Microsoft Corporation. Licensed under the MIT License."
- **Ownership and license**: MIT, `Copyright (c) 2026 Cássio de Freitas e Silva`, from the `LICENSE` file of telaviva-oled. The code is used under the project's MIT license.
- **Use**: code only. No image file or font file is added.

## Microsoft packages and files

### Windows App SDK 2.5.1 (settings process and tray menu)

**Status: accepted exception (owner decision, 2026-12-07).** The license is not an open-source license; the owner accepts the Microsoft terms as a named exception to the open-source-only rule (ADR 0001, amendment of 2026-12-07). That decision was taken for the settings process; the tray menu of `Vitalis.exe` loads the same runtime since 2026-12-27. The facts are recorded below.

- **Package**: `Microsoft.WindowsAppSDK` 2.5.1, referenced by `native/windows/VitalisSettings/VitalisSettings.vcxproj:48` and `native/windows/Vitalis/Vitalis.vcxproj:16`. Its nuspec depends on `Microsoft.WindowsAppSDK.Runtime` 2.5.1 and on the other `Microsoft.WindowsAppSDK.*` packages it lists (Base, Foundation, InteractiveExperiences, WinUI, DWrite, Widgets, AI, ML and Search). Checked in the NuGet cache on 2026-12-07.
- **Source**: NuGet, `https://api.nuget.org/v3/index.json` (from the package's `.nupkg.metadata`). Project: https://github.com/microsoft/windowsappsdk (nuspec `projectUrl`).
- **Use**: `VitalisSettings` (WinUI 3, unpackaged, self-contained: `VitalisSettings.vcxproj:37` and `:40`), and `Vitalis.exe`, whose tray context menu is a WinUI 3 window that loads this runtime on the first open of the menu (`native/windows/Vitalis/Vitalis.vcxproj:16` and `:50`, the same settings). ADR 0001 covers the settings process; the tray menu decision is recorded in ADR 0008.
- **Files shipped**: `packaging/windows/build-app.ps1` copies the `VitalisSettings` build output, which holds the runtime files, into the app folder (lines 160 to 173). It then removes the names in `$unusedComponents` (lines 201 to 219: DirectML.dll, onnxruntime.dll and the AI, vision, semantic search, workload, imaging and image creation files). The files that remain depend on the build output, which this entry does not list.
- **License**: Microsoft Software License Terms, the `license.txt` of the package, copied unchanged to `licenses/WINDOWSAPPSDK-LICENSE.txt` (12,637 bytes, SHA-256 `5B11E634...`). The same file is in the `Microsoft.WindowsAppSDK` and `Microsoft.WindowsAppSDK.Runtime` packages. These terms are not an open-source license. Section 3(a)(i) says that files binplaced by the NuGet package are permitted to be redistributed. Section 3(b) lists conditions for "any code you distribute", and the owner accepts them for the binplaced files (ADR 0001 amendment). Section 4(e) bars distribution of the software except distributable code.
- **Notices**: the package's `NOTICE.txt` (340,893 bytes) lists third-party components that the runtime includes, for example Newtonsoft.Json 13.0.1 under the MIT license. It is copied unchanged to `licenses/WINDOWSAPPSDK-NOTICE.txt` (SHA-256 `572B43D41DEA717DAE7DC5DE69ACB20A74DF025E8F5A3C0AA6F7BCA02615E23C`). The `NOTICE.txt` of the WinUI package `Microsoft.WindowsAppSDK.WinUI` 2.3.9 (2,061 bytes) is copied unchanged to `licenses/WINUI-NOTICE.txt` (SHA-256 `E25393C0D340A1821827B093FA4DBBFCCCD8FEB7BF769E7FA773E3955CD5314B`).
- **Redistribution**: self-contained deployment, so the runtime ships in the Windows zip (plan T114, `specs/archived/vitalis-system-monitor/plan.md:220`).
- **Decision**: the owner chose option (a) of telaviva-oled ADR 0025 for Vitalis: the Microsoft terms are accepted as a named exception to the open-source-only rule. The decision is recorded in the ADR 0001 amendment of 2026-12-07.

### Microsoft.Windows.CppWinRT 3.0.260818.1 (native projects, build time)

**Status: recorded** from the package in the NuGet cache, checked 2026-12-07.

- **Use**: the C++/WinRT build tool (`bin\cppwinrt.exe`) and the build targets of the package. Referenced by `native/windows/VitalisSettings/VitalisSettings.vcxproj:49`, `native/windows/Vitalis/Vitalis.vcxproj:17`, `native/windows/Platform/Platform.vcxproj:14` and `native/windows/Tests/Tests.vcxproj:14`. Its files are not copied into the zip.
- **Generated headers**: the headers that the tool generates under `Generated Files\winrt\` are compiled into `Vitalis.exe` and `VitalisSettings.exe`, so C++/WinRT is part of the shipped binaries. C++/WinRT is MIT licensed, `Copyright (c) Microsoft Corporation`, source https://github.com/Microsoft/cppwinrt. Its notice is in `THIRD-PARTY-NOTICES.md`, section `## C++/WinRT`.
- **License**: MIT, `Copyright (c) Microsoft Corporation.`, from the package's `LICENSE` file (1,141 bytes).
- **Source**: https://github.com/Microsoft/cppwinrt (nuspec `projectUrl`).
- **License file**: not copied to this folder. The MIT notice is in `THIRD-PARTY-NOTICES.md`, section `## C++/WinRT`.

## PawnIO driver installer (`native/windows/third_party/pawnio/PawnIO_setup.exe`)

- **Provenance**: https://github.com/namazso/PawnIO.Setup/releases/tag/2.2.0 (asset `PawnIO_setup.exe`), version 2.2.0, released 2026-03-15. SHA-256 `1f519a22e47187f70a1379a48ca604981c4fcf694f4e65b734aaa74a9fba3032`, as listed in `native/windows/third_party/pawnio/SHA256SUMS`.
- **Signature**: valid Authenticode signature, signer `CN=namazso.eu, O=namazso, L=Debrecen, C=HU`, issuer `GLOBALTRUST 2015 CODESIGNING 1`, with a Microsoft timestamp (`native/windows/third_party/pawnio/README.md`).
- **License**: GPL-2.0-or-later, with an exception for programs that use only the driver's IOCTL interface. The exception is stated in the license notice of the PawnIO README, copied unchanged to `native/windows/third_party/pawnio/licenses/PawnIO-README-license-notice.txt` (SHA-256 `80ff9b48b780c0d4d116c93707974e960a577d5b71a76a17cafe05b0b2f143c8`, fetched 2026-12-08). It lets a program combine with PawnIO when it communicates with it solely through the device IO control interface, which is the only way Vitalis uses it. `native/windows/third_party/pawnio/licenses/PawnIO-COPYING.txt` holds the plain GPL-2.0 text. Source: https://github.com/namazso/PawnIO.
- **Use**: installed silently by the elevated helper, step `EnsureSensorDriver` (ADR 0010 amendment of 2026-12-08, ADR 0018), when PawnIO is missing or older than 2.2.0. Vitalis talks to `\Device\PawnIO` with `DeviceIoControl`, links no PawnIO code and ships no PawnIO DLL.
- **Changes made**: none. The installer is redistributed unchanged.
- **Status**: shipped under `pawnio\` in the Windows app folder. `packaging/windows/build-app.ps1` copies the installer there after its SHA-256 check against `SHA256SUMS` (its PawnIO step, checked 2026-12-08), and the Windows zip carries that folder.

## PawnIO modules (`native/windows/third_party/pawnio/modules/`)

- **Provenance**: https://github.com/namazso/PawnIO.Modules/releases/tag/0.2.12 (asset `release_0_2_12.zip`, SHA-256 `09698897CE19B92F1043A2E322CFCF0B1FE823E0B576971B178A65244FB0AF9D`), version 0.2.12, released 2026-11-17. The five files, with the SHA-256 of each from `native/windows/third_party/pawnio/SHA256SUMS`:
  - `AMDFamily17.bin`: `dae74615761b78bdf064dfb3e136252ddcc6fc727d88f14738d0e5800d427a91`
  - `IntelMSR.bin`: `30a5a302283de1e080dfee99e686eca91d7e53e911095cb91a320fb961f1ce12`
  - `LpcIO.bin`: `b3896a1cab0d808fca31fe2ebcae045d59dac690da87b17c858bb8da357eb45e`
  - `SmbusPIIX4.bin`: `91f9b4b1c39e3d399ce48477a89d8f6bd3e58a2241064a4daec3a1513dff56e5`
  - `SmbusI801.bin`: `a0f7d066e7efda28c0e754c1f52dbd8dc280d388ba8575b514a80cb67490530c`
- **License**: LGPL-2.1-or-later. The copied license file, `native/windows/third_party/pawnio/licenses/PawnIO.Modules-COPYING.txt`, holds the LGPL-2.1 text. Source: https://github.com/namazso/PawnIO.Modules (COPYING from master at download time; the binaries come from release 0.2.12 above).
- **Use**: loaded into the PawnIO driver by the Tier B sensor tier (ADR 0018), only while the elevated mode (ADR 0010) is on. Vitalis checks each module's SHA-256 again before it loads the module.
- **Changes made**: none. The binaries are redistributed unchanged.
- **Redistribution**: under LGPL-2.1-or-later, the route is to ship the license text and to point to the source release. The text is in the repository, and `build-app.ps1` copies it to `pawnio\licenses\` in the app folder (checked 2026-12-08).
- **Status**: shipped under `pawnio\modules\` in the Windows app folder; the Windows zip carries it (see Redistribution).

## NVML (nvml.dll of the NVIDIA display driver)

- **Provenance**: `nvml.dll` is a component of the NVIDIA display driver, installed on the user's machine by the driver package. Vitalis does not ship it, and the repository holds no copy.
- **License**: not applicable to Vitalis. The file is not redistributed, so its terms are those of the NVIDIA display driver installed on the user's machine.
- **Use**: loaded at run time from `System32` with `LoadLibraryExW(LOAD_LIBRARY_SEARCH_SYSTEM32)`, for the NVIDIA board power in milliwatts (ADR 0018, Tier A).
- **Changes made**: none. The file is not copied.
- **Status**: loaded, not shipped. Like the operating-system APIs, it is a platform facility and not a dependency, so it is not in the Rust crates table (ADR 0018, AGENTS.md).

## Register knowledge for the Windows sensors

- **Provenance**: formulas and register constants only, taken as facts, from these sources:
  - LibreHardwareMonitor (MPL-2.0), https://github.com/LibreHardwareMonitor/LibreHardwareMonitor: `Amd17Cpu.cs`, `IT87XX.cs`, `LpcIO.cs` and `PawnIo.cs`.
  - The Linux kernel hwmon drivers k10temp, it87 and spd5118 (GPL-2.0), https://github.com/torvalds/linux/tree/master/drivers/hwmon.
  - Microsoft documentation of the Energy Meter Interface and of D3DKMT.
- **License**: no license text is reused. Only facts are taken (register addresses, bit fields, constants and conversion formulas). No code is copied from these sources, and none is linked.
- **Use**: the Windows sensor code in `crates/vitalis-sensors/src/windows/` uses those register addresses, bit fields, constants and formulas (ADR 0018).
- **Changes made**: the formulas are written again in Rust. No file of the sources is copied, linked or redistributed.
- **Status**: documentation reuse of facts, with no linked or copied code. Each Rust module that applies a formula must name its source in a comment.

## Build tools (not shipped)

- XcodeGen 2.49.0 (Homebrew) regenerates `native/macos/Vitalis.xcodeproj` from `native/macos/project.yml` (ADR 0012). It is a build tool that is not shipped or redistributed, so the rule above, which covers shipped dependencies and assets, does not need an entry for it.
