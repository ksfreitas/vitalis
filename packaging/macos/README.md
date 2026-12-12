# macOS packaging

This folder builds the macOS release zip of Vitalis (Apple Silicon, macOS 14 or later) and checks it.

- `build-app.sh` builds the app with `scripts/build-macos.sh`, ad-hoc signs it and writes the zip and its SHA-256 file.
- `smoke-test.sh` unpacks the zip into a temporary folder and starts the app once against a temporary data folder.

## Build and test

Run both from the repository root, on an Apple Silicon Mac with Xcode and Rust (rustup) installed:

```sh
packaging/macos/build-app.sh
packaging/macos/smoke-test.sh
```

`build-app.sh` writes, under `dist/`:

- `Vitalis-<version>-macos-arm64.zip`: the app folder `Vitalis.app` at the root of the zip.
- `Vitalis-<version>-macos-arm64.zip.sha256`: `<sha256>  <zip file name>`, in lower case, as `shasum -a 256` writes it.

`<version>` is the `version` in `[workspace.package]` of the root `Cargo.toml`. `dist/` is ignored by git.

## What build-app.sh does

1. Checks macOS on arm64 and the Xcode folder (`DEVELOPER_DIR`, else `/Applications/Xcode.app`).
2. Reads the version from the root `Cargo.toml`.
3. Runs `scripts/build-macos.sh`, which this folder does not change. When XcodeGen is installed, that script
   regenerates `native/macos/Vitalis.xcodeproj` from `native/macos/project.yml` first.
4. Checks that the built `Info.plist` has the same `CFBundleShortVersionString`.
5. Signs the bundle ad-hoc (`codesign --force --deep --sign -`) and verifies it (`codesign --verify --deep --strict`).
6. Sets the file times in the bundle to a fixed time: `SOURCE_DATE_EPOCH` when it is set, else the time of the last commit.
7. Writes the zip with `ditto -c -k --norsrc --keepParent`, and the SHA-256 file with `shasum -a 256`. `--norsrc` leaves out the AppleDouble (`._`) entries that `ditto` would otherwise write for the bundle's attributes, so the zip holds no extra files.

## Reproducibility

What is fixed by the packaging step:

- The file times in the bundle, so the zip does not depend on the build day.
- The zip layout: the same `Vitalis.app` root and the same file names.
- The zip name and the checksum file name.
- The same bundle packed twice on the same machine gives the same zip bytes.

What is not fixed:

- The compiled binaries. Two builds of the app from the same commit are not compared byte for byte, so the zip
  of one build does not have to match the zip of another.
- The zip bytes across machines, for the same binaries. `ditto` writes the zip's DOS date and time fields in the time
  zone that the `TZ` variable names, and `build-app.sh` sets `TZ=UTC`, so those fields do not depend on the time zone of
  the packing machine. Another `TZ` value gives other bytes. Checked on one Mac with a small bundle: `ditto -c -k
  --norsrc --keepParent` gave different SHA-256 values with `TZ=UTC` and with `TZ=America/Sao_Paulo`, and the same value
  on repeated runs with the same `TZ`. The UT extra field, which holds the UTC time, was the same in both.
  Publish the checksum from the machine that built the zip.
- The signature. It is ad-hoc and is made from the bundle contents at signing time.

The zip holds no `._` entries (AppleDouble), because `build-app.sh` passes `--norsrc` to `ditto`. Earlier builds did hold
them. They carried the attributes that macOS adds to the bundle's files, and other unzip tools showed them as extra files.

## Signing and distribution

The app is signed ad-hoc (identity `-`). It is not signed with a Developer ID certificate and it is not notarized.
The zip is distributed as a GitHub Release asset with its SHA-256 file. It is not distributed through the Mac App
Store, because the app uses private macOS APIs (see below).

Because the app is not notarized, macOS blocks its first launch when the zip was downloaded. To open it:

1. Try to open `Vitalis.app` once. macOS refuses it.
2. Open System Settings, then Privacy & Security, and choose Open Anyway next to the message about Vitalis.
3. Confirm the launch with the Mac's login password or Touch ID.

### Publishing a version

Publish the macOS zip of a version after its Windows zip is attached to the same release. Use an Apple Silicon Mac.

1. Check out the tag `vX.Y.Z`, then run `packaging/macos/build-app.sh` and `packaging/macos/smoke-test.sh` (see [Build and test](#build-and-test)).
2. Publish the SHA-256 from the Mac that built the zip, as [Reproducibility](#reproducibility) says. The `.sha256` file that `build-app.sh` writes is the one to attach.
3. From the `dist/` folder, attach both files to the release of the tag:

   ```sh
   gh release upload vX.Y.Z Vitalis-X.Y.Z-macos-arm64.zip Vitalis-X.Y.Z-macos-arm64.zip.sha256
   ```

4. Remove the line that starts with `Note: ` from the release body. Read the body with `gh release view vX.Y.Z --json body -q .body`, save the edited text to a file, and run `gh release edit vX.Y.Z --notes-file <file>`.
5. Change the macOS download text in `README.md` and `docs/user-guide.md` from the previous version to `X.Y.Z`: the zip name, the `shasum` line and the release links.

## Private APIs

The app uses four private macOS interfaces. [ADR 0007](../../adr/0007-macos-private-sensor-apis.md) records the decision
and its consequences. That ADR is still Proposed: the owner has to accept the exception. A reading that is "panel only"
is read only while its panel is open, and it costs nothing while the panel is closed.

- **IOReport** (energy and clock counters). The CPU frequency is read in the CPU panel only. The GPU clock and power are
  read in the GPU panel only. The component power is read in the CPU and Temperature panels only.
- **HID temperature services** (`IOHIDEventSystemClient`). The processor temperatures are read for the Temperature
  indicator and for the CPU and Temperature panels. The NAND (disk) temperature is read in the Disk panel only.
- **SMC** (the `AppleSMC` user client, with private keys and structure). The fan speeds are read in the Temperature
  panel only, the memory temperature in the Memory panel only, the Wi-Fi module temperature (`TW0P`) in the Network and
  Temperature panels only, and the system power (`PSTR`) in the CPU and Temperature panels only. The GPU temperature
  falls back to the SMC when the HID services have no GPU sensor. That fallback is read for the GPU panel and for the
  GPU temperature indicator, which is off by default.
- **NetworkStatistics** (the per-process network list). Read in the Network panel only.

Each private reading reports an unavailable state with a reason when its interface fails, for example after a macOS
update. The rest of the app is unaffected. The SSD health (ADR 0013) uses the public NVMe SMART plug-in of IOKit, so it
is not in this list; it is read only while the Disk panel is open. This folder does not check the readings; the hardware
checks are in `specs/archived/vitalis-system-monitor/validation/`.

## Smoke test

`smoke-test.sh [zip]` does the following, and stops at the first failed check:

1. Compares the zip with its `.sha256` file.
2. Unpacks the zip into a new folder under `$TMPDIR`. The repository is not written to.
3. Checks `CFBundleIdentifier` (`com.vitalis.monitor`), the version and the signature.
4. Runs `Vitalis.app/Contents/MacOS/Vitalis --exit-after 4` with `VITALIS_DATA_DIR` set to an empty temporary folder.
   The app must exit with status 0, and `capabilities.json`, `history.vtr` and `state.json` must be written there.
5. Checks that `~/Library/Application Support/Vitalis` has the same entries, sizes and modification times as before
   the run. If the folder did not exist before, it must still not exist.
6. Removes the temporary folder.

The test refuses to start while another Vitalis process is running, because step 5 would see that process's files.
It is a start-up test. It does not check sensor values, the menu bar or the settings; those are in the macOS checklist.

## Not done

- Notarization is not done. There is no `notarytool` step, no stapling and no Developer ID signing.
- No Mac App Store build.
- No release upload by CI. The CI job uploads the zip as a workflow artifact only. The v0.1.0 zip was attached to its GitHub Release outside CI.

## Continuous integration

The `native` job in `.github/workflows/macos.yml` runs on `macos-15`, because GitHub retired `macos-14`. It runs the tests of `tools/tests/`, the
unit tests of the app, `build-app.sh` and `smoke-test.sh`, and uploads the zip and its SHA-256 file for seven days.
The job does not sign or notarize.
