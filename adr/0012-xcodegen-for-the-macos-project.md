# ADR-0012: Generate the macOS Xcode project with XcodeGen, and commit the project and its spec

**Status:** Accepted
**Date:** 2026-12-07
**Feature:** vitalis-system-monitor
**Spec:** [spec](../specs/archived/vitalis-system-monitor/spec.md)
**Tasks:** T127
**Related:** [ADR 0011](0011-vitalis-system-monitor.md) (one thin native shell per platform)

## Context

The macOS shell is a Swift and AppKit app (ADR 0011). Its Xcode project needs an application target with its own `Info.plist` (`LSUIElement`), a bridging header, the localized resources, a unit test target, and a build phase that links `libvitalis_core.a` for `aarch64-apple-darwin` (plan T127). The project grows with every file of the shell, and in phases M2 and M3 several workers added files to it in parallel.

An Xcode project is a generated text file (`project.pbxproj`) of object identifiers. Each file added in Xcode changes that same file, so parallel changes conflict when they are merged.

## Decision

1. `native/macos/project.yml` is the source of the project. XcodeGen 2.49, installed with Homebrew, generates `native/macos/Vitalis.xcodeproj` from it. Both files are committed, so a machine without XcodeGen builds the committed project.
2. The target sources are folders. A new file in a folder is in the project at the next generation. Targets, build settings and build phases change in `project.yml`, and the `.xcodeproj` is not edited by hand.
3. `scripts/build-macos.sh` runs `xcodegen generate` first when XcodeGen is installed. Otherwise it uses the committed project.
4. XcodeGen is needed only to regenerate the project. Building and testing need Xcode and Rust only.

## Alternatives Considered

- **A hand-maintained `.xcodeproj`.** Every file added in Xcode changes `project.pbxproj`, so the changes of several workers conflict on merge, and the file is hard to review. Rejected.
- **Swift Package Manager.** A package produces no application bundle with its own `Info.plist` and localized resources, and the link of the Rust static library would need a build script outside the package. Rejected.

## Consequences

- The `.xcodeproj` is generated text. A hand edit to it is lost at the next generation, so a change is made in `project.yml`, regenerated, and committed together with the project file.
- The generated file depends on the XcodeGen version. The committed project was generated with XcodeGen 2.49.0. A different version can rewrite the file.
- XcodeGen is a build tool. It is not shipped or redistributed, so it is not a dependency of the app. `licenses/README.md` notes it under Build tools.

## Non-Obvious Constraints

- On a machine with XcodeGen, `scripts/build-macos.sh` regenerates the committed project before it builds. After such a build, a diff of `native/macos/Vitalis.xcodeproj` means that `project.yml` changed or that another XcodeGen version wrote the file. Commit the diff together with the `project.yml` change, or revert it.
