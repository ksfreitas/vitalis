# PawnIO (bundled, not edited)

These files are third-party binaries, copied unchanged from the official releases and pinned by SHA-256 in `SHA256SUMS`. They are used by the Windows sensor tier of ADR 0018 and are never edited by hand. `packaging/windows/build-app.ps1` copies them to the `pawnio\` folder of the app and fails on a hash mismatch. Vitalis checks each module's hash again before it loads the module.

| File | Source | Version |
|---|---|---|
| `PawnIO_setup.exe` | https://github.com/namazso/PawnIO.Setup/releases/tag/2.2.0 (asset `PawnIO_setup.exe`) | 2.2.0, released 2026-03-15 |
| `modules/AMDFamily17.bin`, `IntelMSR.bin`, `LpcIO.bin`, `SmbusPIIX4.bin`, `SmbusI801.bin` | https://github.com/namazso/PawnIO.Modules/releases/tag/0.2.12 (asset `release_0_2_12.zip`, SHA-256 `09698897CE19B92F1043A2E322CFCF0B1FE823E0B576971B178A65244FB0AF9D`) | 0.2.12, released 2026-11-17 |
| `licenses/PawnIO-COPYING.txt` | https://github.com/namazso/PawnIO (COPYING) | master at download time |
| `licenses/PawnIO.Modules-COPYING.txt` | https://github.com/namazso/PawnIO.Modules (COPYING) | master at download time |
| `licenses/PawnIO-README-license-notice.txt` | https://github.com/namazso/PawnIO (the license notice of the README, with the exception text) | fetched 2026-12-08, SHA-256 in `SHA256SUMS` |

- **Installer signature.** `PawnIO_setup.exe` has a valid Authenticode signature: signer `CN=namazso.eu, O=namazso, L=Debrecen, C=HU`, issuer `GLOBALTRUST 2015 CODESIGNING 1`, with a Microsoft timestamp.
- **Licences.** The PawnIO driver is GPL-2.0-or-later with an exception for programs that use only its IOCTL interface. The modules are LGPL-2.1-or-later. The full records are in `licenses/README.md`.
- **Updating.** To move to a newer release, replace the files, update the table above and `SHA256SUMS`, update the hash constants in `crates/vitalis-sensors/src/windows/pawnio/`, and re-run the sensor spike (`specs/archived/windows-temperature-fans-power/validation/sensors-spike.md`).
