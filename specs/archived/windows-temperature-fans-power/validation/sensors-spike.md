# Sensors spike (T006)

**Task**: T006 in [plan.md](../plan.md), Phase 1. It answers Open Questions 1 to 7 of [architecture.md](../architecture.md).
**Date**: started 2026-12-08. The UAC prompt was cancelled.
**Machine**: KSDESK, the owner's desktop (target). Not run.
**Claim level**: Intended. Nothing is measured. Every row of the results table is `Not run`.

## Status

The spike was started on 2026-12-08 and the UAC prompt was cancelled. No command ran, so nothing has been measured and no value below is confirmed. The plan's Dependencies section makes Phase 7 (IOCTL codes, CPUID) and Phase 9 (LpcIO, SPD5118 byte order) depend on these answers. T016 needs the IOCTL codes confirmed here before the DeviceIoControl back end is written.

## Purpose

Confirm, on the owner's machine with PawnIO 2.2.0 installed, the facts that the Tier B code depends on:

1. the IOCTL codes and the device path;
2. the CPUID family and model of the processor;
3. the LpcIO functions, including port I/O to the environment controller, and the ITE chip ids at 0x2E and 0x4E;
4. the signed modules release that holds all five modules, and its hashes;
5. the installer's silent flags and exit codes;
6. the SPD5118 word byte order and the module addresses;
7. what `IPrincipal::get_UserId` returns for the task, for BUG-001.

Each answer goes into the results table. A value that differs from contracts.md is recorded here, and contracts.md is corrected. If LpcIO has no port I/O to the environment controller base (question 3), the board tasks T057 to T059 are dropped and the owner is told (plan T006).

## How to run

The owner runs it, because UAC needs the owner's consent.

1. Open PowerShell as administrator on the target machine.
2. From the repository root, run `powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\validate\Run-SensorSpike.ps1`.
3. The script stops unless the shell is elevated. It builds `crates\vitalis-sensors\examples\sensors_spike.rs` in Release, and runs the commands of `tools\windows\validate\Sensors-Spike.txt` with the modules in `native\windows\third_party\pawnio\modules`.
4. The output is appended to `specs\archived\windows-temperature-fans-power\validation\sensors-spike-output.txt`. The `-OutFile` parameter sets another path.
5. Paste the output under "Run output" below, and fill in the Result column of the results table.

PawnIO 2.2.0 must be installed and running, because the spike opens its device.

## What it reads

The spike sends read functions, the ITE entry and exit keys, and the index and select writes that contracts.md allows. Its source header says that nothing else goes to the driver. The commands of `Sensors-Spike.txt` are:

- **Processor**: `cpuid` and `elevated`. The `AMDFamily17` module reads SMN 0x00059800 (Tctl), 0x00059B08 and 0x00059B0C (CCD registers; CCD2 should be invalid on a one-CCD part), and the RAPL MSRs 0xC0010299, 0xC001029A and 0xC001029B.
- **Super I/O**: the `LpcIO` module in slot 0 (0x2E) and slot 1 (0x4E). It sends the ITE entry keys, reads the chip id (register 0x20), runs `ioctl_find_bars`, selects logical device 0x04 (register 0x07), reads the environment controller base (register 0x60), and sends the exit key (register 0x02 = 0x02).
- **SMBus**: the `SmbusPIIX4` module reads the controller identity, sets the port select to -1 (keep), reads word register 0x00 (device type) at 0x50 and 0x51, and reads word register 0x31 (temperature) at 0x50, 0x51, 0x52 and 0x53.
- **Task owner**: `taskuser` prints the `UserId` lines of `\Vitalis\Vitalis`.

Not covered by the script:

- No port I/O read at the environment controller base (`ioctl_pio_inb`). Question 3 stops at the base address.
- No installer run. Question 5 is not answered.
- SMBus addresses 0x54 to 0x57 are not probed, while contracts.md probes 0x50 to 0x57 at open.
- The `IntelMSR` and `SmbusI801` modules are not loaded, so the Intel path is not tested. Question 4 is answered only in part, by the vendored release (plan T005) and the three modules loaded here.

## Results table

Every row is `Not run`. The Result column stays empty until the run.

| Question | Check | Expected in the design | Result | Status |
|---|---|---|---|---|
| 1 | Device opens at `\\?\GLOBALROOT\Device\PawnIO` | Read and write access, shared, OPEN_EXISTING (contracts.md) | - | Not run |
| 1 | Load IOCTL `0xA1B22084` accepts a module | `IOCTL_PIO_LOAD_BINARY`, CTL_CODE(0xA1B2, 0x821) | - | Not run |
| 1 | Execute IOCTL `0xA1B22104` returns values | `IOCTL_PIO_EXECUTE_FN`, CTL_CODE(0xA1B2, 0x841) | - | Not run |
| 2 | CPUID family and model | Family 1Ah expected (architecture Decision 8); model to read | - | Not run |
| 3 | Chip id at slot 0x2E, register 0x20 | 0x8689 (IT8689E) and 0x8695 (IT87952E) are supported; others report unsupported | - | Not run |
| 3 | Chip id at slot 0x4E, register 0x20 | As for slot 0x2E | - | Not run |
| 3 | Environment controller base, logical device 0x04, register 0x60 | A port base, read after the device select | - | Not run |
| 3 | Port I/O read at the base (`ioctl_pio_inb`, not in the script) | Sensor registers readable through the base (architecture Decision 9) | - | Not run |
| 4 | Signed modules release holds all five modules, with SHA-256 | AMDFamily17, IntelMSR, LpcIO, SmbusPIIX4 and SmbusI801, with hashes in `SHA256SUMS` | - | Not run |
| 5 | Installer silent flags `-install -silent` and exit codes (not in the script) | Exit 0 or 3010 is success; 60 s timeout (contracts.md) | - | Not run |
| 6 | SPD5118 word byte order, register 0x31 | Byte order to confirm; the contracts.md formula applies after it | - | Not run |
| 6 | SPD5118 module addresses | 0x50 to 0x57 probed at open (contracts.md); the script covers 0x50 to 0x53 | - | Not run |
| 7 | `IPrincipal::get_UserId` for `\Vitalis\Vitalis` | Open: the task may report a bare user name (spec.md, BUG-001) | - | Not run |

## Run output

None. The spike has not run.

## After the run

- Correct contracts.md where a value differs (plan T006).
- If question 3 finds no port I/O at the environment base, drop T057 to T059 and tell the owner.
- Before T051 (installer) and T057 to T061 (board and memory), close the gaps listed under "Not covered by the script", with a second script or a change to the spike.
