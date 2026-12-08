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
- **Use**: input of `tools/gen-assets`. The C++ header is for the native shells, as code that draws the icons includes it; the XAML dictionary is for `VitalisSettings` only. Until a shell includes them, neither file is part of a shipped binary.

## UI icon geometry derived from the design package (`tools/gen-assets/data/ui-icons.json`, `native/windows/Platform/UiIconData.h`, `native/windows/VitalisSettings/UiIcons.xaml`)

The fourteen icons of the settings window (gear, bars, disk, sliders, info, drag handle, chevron, plus, pin, refresh, license, ping, frames and pixel) are copied from the SVG symbol sprite on line 75 of the owner's design package, `design/vitalis-design-system/components/WindowsSettings/preview.html`. They are the owner's design, used under the project's MIT license, and not a third-party asset; no icon from another application is used. The generator, `cargo run -p gen-assets`, turns them into fill-only geometry: the strokes are outlined with the tiny-skia stroker, and the knob fills of the sliders icon, which the sprite paints in the background colour, are applied as knockouts that cut the bars. The coordinates are rounded to three decimals. The owner's design package itself is not edited. The C++ header and the XAML dictionary are regenerated with the other gen-assets outputs and are not part of a shipped binary until a shell includes them.

## Settings window glyphs and app icon drawn in code (`native/macos/Vitalis/Settings/VitalisGlyphs.swift`)

- **Provenance**: the sidebar glyphs of the macOS Settings window (gear, menu bar, disk, sliders, info and drag handle) are drawn in SwiftUI `Canvas` code from the 16 px glyphs of the owner's design package, `design/vitalis-design-system/components/MacSettings/preview.html`. The About page draws the app icon (dark rounded plate, gradient ring and pulse line) from `design/vitalis-design-system/assets/Logo/vitalis-app-macos.svg`, on its 1024 grid.
- **Ownership and license**: the same design package as above, owned by the project owner and used under the project's MIT license. It is not a third-party asset; no icon from another application is used.
- **Use**: code only. No image file, asset catalog entry or font file is added for these glyphs.

## Build property file from Microsoft (`native/windows/HybridCRT.props`)

- **Provenance**: `native/windows/HybridCRT.props`, imported by `native/windows/Directory.Build.props:23`. Its header reads "Copyright (c) Microsoft Corporation. All rights reserved. Licensed under the MIT License."
- **License**: MIT, as the file header states. The file is a build input and is not copied into the app.
- **Effect on the binaries**: for Debug and Release it links the runtime and the STL statically and the C runtime dynamically (the Universal CRT import library). So code of the Microsoft Visual C++ runtime and STL is in the built executables. This file does not record the terms of that code. The owner decides whether an entry is needed.

## Icon derived from the design package (`native/windows/Vitalis/Resources/Vitalis.ico`)

- **Provenance**: generated by `tools/gen-assets` (`tools/gen-assets/src/main.rs:28-29` and `:38`) from the design package logo files `vitalis-app.svg` and `vitalis-app-small.svg`, at 16 to 256 px. Both executables carry it: `native/windows/Vitalis/Resources/Vitalis.rc:8` (`IDI_APP`) and `native/windows/VitalisSettings/VitalisSettings.rc:3`.
- **Ownership and license**: the same design package as above, owned by the project owner and used under the project's MIT license. It is not a third-party asset.

## macOS app icon set derived from the design package (`native/macos/Vitalis/Assets.xcassets/`)

- **Provenance**: generated by `tools/gen-assets` (`tools/gen-assets/src/macos_icon.rs`, with the resvg rasterizer that the tool already uses; no new dependency) from the design package logo files `vitalis-app-macos.svg` (128 px and up, the dark rounded plate on the 1024 px grid) and `vitalis-app-small.svg` (up to 32 px). The files are `Assets.xcassets/Contents.json`, `AppIcon.appiconset/Contents.json` and the ten PNGs of a macOS icon (16, 32, 128, 256 and 512 pt at 1x and 2x). The Vitalis app target compiles the catalog into `AppIcon.icns` and `Assets.car` (`native/macos/project.yml`). `tools/tests/test-app-icon.sh` checks the files and the built app.
- **Ownership and license**: the same design package as above, owned by the project owner and used under the project's MIT license. It is not a third-party asset, and the generated files are not edited by hand.

## Documentation images (`docs/assets/`)

- **Provenance**: `docs/assets/vitalis-app-1024.png` and `docs/assets/vitalis-app.svg` are copies of `design/vitalis-design-system/assets/Logo/vitalis-app-1024.png` and `vitalis-app.svg`. The SHA-256 values of each pair are equal (checked 2026-12-07).
- **Ownership and license**: the same design package as above. It is not a third-party asset.

## Microsoft packages and files

### Windows App SDK 2.5.1 (settings process)

**Status: accepted exception (owner decision, 2026-12-07).** The license is not an open-source license; the owner accepts the Microsoft terms as a named exception to the open-source-only rule (ADR 0001, amendment of 2026-12-07). The facts are recorded below.

- **Package**: `Microsoft.WindowsAppSDK` 2.5.1, referenced by `native/windows/VitalisSettings/VitalisSettings.vcxproj:48`. Its nuspec depends on `Microsoft.WindowsAppSDK.Runtime` 2.5.1 and on the other `Microsoft.WindowsAppSDK.*` packages it lists (Base, Foundation, InteractiveExperiences, WinUI, DWrite, Widgets, AI, ML and Search). Checked in the NuGet cache on 2026-12-07.
- **Source**: NuGet, `https://api.nuget.org/v3/index.json` (from the package's `.nupkg.metadata`). Project: https://github.com/microsoft/windowsappsdk (nuspec `projectUrl`).
- **Use**: `VitalisSettings` only (WinUI 3, unpackaged, self-contained: `VitalisSettings.vcxproj:37` and `:40`). `Vitalis.exe` never loads it (ADR 0001).
- **Files shipped**: `packaging/windows/build-app.ps1` copies the `VitalisSettings` build output, which holds the runtime files, into the app folder (lines 160 to 173). It then removes the names in `$unusedComponents` (lines 201 to 219: DirectML.dll, onnxruntime.dll and the AI, vision, semantic search, workload, imaging and image creation files). The files that remain depend on the build output, which this entry does not list.
- **License**: Microsoft Software License Terms, the `license.txt` of the package, copied unchanged to `licenses/WINDOWSAPPSDK-LICENSE.txt` (12,637 bytes, SHA-256 `5B11E634...`). The same file is in the `Microsoft.WindowsAppSDK` and `Microsoft.WindowsAppSDK.Runtime` packages. These terms are not an open-source license. Section 3(a)(i) says that files binplaced by the NuGet package are permitted to be redistributed. Section 3(b) lists conditions for "any code you distribute", and the owner accepts them for the binplaced files (ADR 0001 amendment). Section 4(e) bars distribution of the software except distributable code.
- **Notices**: the package's `NOTICE.txt` (340,893 bytes) lists third-party components that the runtime includes, for example Newtonsoft.Json 13.0.1 under the MIT license. It is not in `licenses/`. The owner decides whether to add it.
- **Redistribution**: self-contained deployment, so the runtime ships in the Windows zip (plan T114, `specs/archived/vitalis-system-monitor/plan.md:220`).
- **Decision**: the owner chose option (a) of telaviva-oled ADR 0025 for Vitalis: the Microsoft terms are accepted as a named exception to the open-source-only rule. The decision is recorded in the ADR 0001 amendment of 2026-12-07. The package `NOTICE.txt` (third-party components of the runtime) is not in `licenses/`, and the owner decides whether to add it before distributing the zip to others.

### Microsoft.Windows.CppWinRT 3.0.260818.1 (native projects, build time)

**Status: recorded** from the package in the NuGet cache, checked 2026-12-07.

- **Use**: the C++/WinRT build tool (`bin\cppwinrt.exe`) and the build targets of the package. Referenced by `native/windows/VitalisSettings/VitalisSettings.vcxproj:49`, `native/windows/Vitalis/Vitalis.vcxproj:14`, `native/windows/Platform/Platform.vcxproj:14` and `native/windows/Tests/Tests.vcxproj:14`. Its files are not copied into the zip.
- **License**: MIT, `Copyright (c) Microsoft Corporation.`, from the package's `LICENSE` file (1,141 bytes).
- **Source**: https://github.com/Microsoft/cppwinrt (nuspec `projectUrl`).
- **License file**: not copied, because the package files are not redistributed as such.
- **Open point**: `native/windows/Platform/Platform.vcxproj:12` and `native/windows/Vitalis/Vitalis.vcxproj:12` say the package supplies the `winrt/*.h` headers that `CoreJson` uses. The package has only `bin` and `build` folders and no `winrt` headers, so the headers may come from another source. Whether code from this package reaches `Vitalis.exe` or `VitalisSettings.exe` is not settled. The owner confirms whether its MIT notice must ship in the zip.

## Build tools (not shipped)

- XcodeGen 2.49.0 (Homebrew) regenerates `native/macos/Vitalis.xcodeproj` from `native/macos/project.yml` (ADR 0012). It is a build tool that is not shipped or redistributed, so the rule above, which covers shipped dependencies and assets, does not need an entry for it.
