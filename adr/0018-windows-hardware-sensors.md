# ADR-0018: Read Windows temperatures, fans and power in two tiers, with the read-only PawnIO driver behind the elevated mode

**Status:** Accepted
**Date:** 2026-12-08
**Feature:** windows-temperature-fans-power
**Spec:** [Feature spec](../specs/archived/windows-temperature-fans-power/spec.md) · [Architecture](../specs/archived/windows-temperature-fans-power/architecture.md) · [Contracts](../specs/archived/windows-temperature-fans-power/contracts.md)
**Related:**
- [ADR 0010](0010-optional-elevated-mode.md): the elevated mode this tier depends on.
- [ADR 0017](0017-windows-disk-health.md): the disk temperature source, extended to every disk.
- [ADR 0011](0011-vitalis-system-monitor.md): lightness first.
- Architecture decision Q2 of `specs/archived/vitalis-system-monitor/architecture.md`, amended here.

## Context

Windows has no public, driver-free API for the processor temperature, the motherboard fans or the board temperatures. On the owner's desktop (KSDESK: Ryzen 7 9800X3D, Gigabyte B650M AORUS ELITE AX), the only ACPI thermal zone reads 16.9 °C (seen in a probe on 2026-12-08, no validation record yet) and is not the processor. The `tmp` module has therefore been "Sensor not available" there since the first release.

The owner asked for the macOS thermal picture on Windows: processor temperature, zones, fans and power by component. The owner ruled out reading another running monitor (HWiNFO64, LibreHardwareMonitor). Vitalis must read the hardware itself, at most through a library that ships inside the project.

Research and a probe of KSDESK on 2026-12-08 found:

- **Processor power:** the Windows Energy Meter counters (`\Energy Meter(*)\Energy`, the Energy Metering Interface) answer without elevation. They give the package and each core in picowatt-hours; a probe on 2026-12-08 read about 60.6 W on the package (seen in a probe, no validation record yet).
- **NVIDIA board power:** NVML (`nvml.dll`, part of the NVIDIA display driver) reports it in milliwatts. D3DKMT reports GPU power only as a percentage of an unknown maximum.
- **Disks:** `StorageDeviceTemperatureProperty` answers for NVMe disks without elevation (ADR 0017).
- **What needs ring 0:** the processor temperature (AMD SMN registers, Intel MSRs), the Super I/O chip (board temperatures and fans) and the DDR5 SPD hubs (memory temperature). They need a kernel driver.
- **PawnIO:**
  - It is a signed, open-source driver (GPL-2.0-or-later with an exception for programs that use only its IOCTL interface).
  - It runs small signed modules (LGPL-2.1-or-later), and LibreHardwareMonitor and FanControl use it.
  - Its device opens only for Administrators.
  - PawnIO 2.2.0 was seen installed on KSDESK in a probe on 2026-12-08 (no validation record yet).

## Decision

1. **Two tiers.**
   - Tier A runs for every user, with no driver and no elevation: Energy Meter power, NVML board power, D3DKMT GPU fan, per-disk NVMe temperature, battery discharge rate.
   - Tier B runs only while the elevated mode of ADR 0010 is on: processor temperature, CCD temperatures, ITE Super I/O board temperatures and fans, DDR5 module temperatures, and RAPL MSR power where the Energy Meter lists no channel.
   - An elevated process counts as the elevated mode. The PawnIO driver opens only when the process token is elevated and the plan asks for the reading.

   The full reading-to-source table is in the architecture, Decision 1.
2. **Kernel driver.**
   - Vitalis uses the PawnIO driver for Tier B and no other driver. It never ships a driver of its own.
   - It never widens the PawnIO device ACL.
   - It calls only the module functions listed in `contracts.md`. All of them read, except the index, bank and configuration-key writes that reading requires.
   - Vitalis never writes an MSR, a fan-control, PWM, limit or SMFI/EC register, and never writes to the SMBus beyond the command phase of a read.
3. **Bundled, not downloaded.**
   - `PawnIO_setup.exe` 2.2.0 and the signed module blobs ship in `native/windows/third_party/pawnio/` and in the app folder `pawnio\`, pinned by SHA-256.
   - The build fails on a hash mismatch. Vitalis checks each module's hash again before loading it.
   - Vitalis talks to `\Device\PawnIO` with `DeviceIoControl` and ships no PawnIO DLL.
4. **Installed by the elevated helper.**
   - Turning the elevated mode on runs a first step, `EnsureSensorDriver`. It installs the bundled package silently when PawnIO is missing or older than 2.2.0. Before it runs, the installer's SHA-256 and Authenticode signature are checked. It marks the install as Vitalis's own in `HKLM\SOFTWARE\Vitalis` only when no PawnIO was installed before the run; an older PawnIO of another tool is upgraded and never removed by Vitalis (ADR 0010, amendment of 2026-12-08).
   - A failed install does not fail the elevated mode.
   - Turning the mode off keeps the driver.
   - Uninstalling Vitalis removes PawnIO only when the marker says Vitalis installed it.
5. **Coexistence.** Each access group takes the shared mutexes that hardware tools use: `Global\Access_PCI`, `Global\Access_ISABUS.HTP.Method` and `Global\Access_SMBUS.HTP.Method`, with a 10 ms wait. A timeout skips the group for that tick.
6. **NVML.** It is loaded at run time from `System32` with `LoadLibraryExW(LOAD_LIBRARY_SEARCH_SYSTEM32)` and never shipped. It is a component of the installed display driver. Like the operating-system APIs, it is a platform facility, recorded in `licenses/` as "loaded, not shipped".
7. **Lightness.** Every source opens on the first tick whose plan has its bit and closes on the first tick without it. A failed open stays unavailable until release. No thread is added. The tray `tmp` alone costs, per tick, one SMN call for Tctl plus one per valid CCD (typically two). The first read scans every CCD slot; later reads read only the slots that were valid. The Super I/O and SMBus are read only while the Temperature or Memory panel is open.
8. **Honest values.** A component with no measured source is absent, never estimated. An AMD family 17h model whose Tctl offset is not known reports no processor temperature, never a value without the offset. "Total" is the sum of measured parts and is labelled so. "System" exists only from Intel PSYS or a laptop battery discharging.
9. **Amendment to architecture decision Q2.**
   - Q2 rejected "LibreHardwareMonitor driver" and allowed "no kernel driver". It now allows the read-only use of PawnIO described here, inside the elevated mode only.
   - The rest of Q2 stands: no WMI for sensors, and Tier A sources first.
   - AGENTS.md states the same exception.

## Alternatives Considered

- **Read HWiNFO64 shared memory or the LibreHardwareMonitor web server.** Rejected by the owner, because it depends on another application running. The web server would also be a network call.
- **Embed LibreHardwareMonitorLib.** It is a .NET library, far too heavy for a resident tray app, and it still needs PawnIO.
- **Load `PawnIOLib.dll`.** It is documented, but it adds a third-party DLL to ship. Raw IOCTLs are what LibreHardwareMonitor itself does.
- **Widen the PawnIO device ACL so that a standard user can read it.** The PawnIO maintainer warns that it grants admin-equivalent access. Rejected.
- **Write our own driver.** It needs kernel signing and carries far more risk. Rejected.
- **Stay driver-free.** Power, GPU and disk readings would ship, and the processor temperature and fans never would on desktops. The owner chose the driver path.
- **AMD ADLX for AMD GPU power.** Its licence is not open source. AMD dGPU power stays absent.

## Consequences

- Every user gains processor power by component, NVIDIA board power and per-disk temperatures.
- Users of the elevated mode gain the processor temperature, CCD, board and memory zones, and fans.
- The release zip grows by the PawnIO installer and modules.
- Some anti-cheat systems (FACEIT) block PawnIO. The user guide says so and explains how to turn the mode off or remove the driver.
- HVCI, the vulnerable-driver blocklist or a missing signature can refuse the driver or a module. Tier B then reports `driver_blocked`, and Tier A is unaffected.
- The register formulas come from the Linux kernel (k10temp, it87, spd5118) and LibreHardwareMonitor. Only constants and formulas are reused, not code. The provenance is in `licenses/README.md`.

## Non-Obvious Constraints

- **Intended:** the readings and gates above. The PawnIO IOCTL codes, the CPU model, the Super I/O IDs and the SPD byte order are confirmed on hardware by the spike in `specs/archived/windows-temperature-fans-power/validation/sensors-spike.md` (plan T006, recorded as Pass).
- **Implemented:** filled in as the phases of the plan land, covered by unit tests with fake executors, fake register maps and fake counters. The unit tests prove the logic, not the hardware behaviour.
- **Verified:** the spike questions of plan T006 are recorded as Pass in `specs/archived/windows-temperature-fans-power/validation/sensors-spike.md`.
  - The Energy Meter unit and access were seen in a probe on KSDESK on 2026-12-08, unelevated, with no validation record yet.
  - Everything else: to be confirmed on hardware until the validation record says otherwise.
