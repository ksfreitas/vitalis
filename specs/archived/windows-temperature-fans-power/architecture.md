# Architecture: Windows temperature, fans and power

**Feature**: Windows temperature, fans and power. **Date**: 2026-12-08. **Branch**: `windows-popup-visual-parity`. **Specs**: [spec.md](spec.md), [contracts.md](contracts.md)

## Summary

Vitalis on Windows reads temperatures, fans and power by itself, in two tiers:

- **Without a driver**, for every user:
  - processor power from the Windows Energy Meter counters;
  - NVIDIA board power from NVML, the DLL of the installed display driver;
  - GPU fan speed from D3DKMT;
  - the temperature of each NVMe disk;
  - the battery discharge rate on laptops.
- **With the PawnIO kernel driver**, only while the elevated mode is on:
  - the processor temperature (Tctl and each CCD on AMD; the package on Intel);
  - the motherboard temperatures and fans from the ITE Super I/O chip;
  - the DDR5 module temperatures.

PawnIO and its signed modules ship in the repository and the app folder. The elevated helper installs the driver. Rust talks to it through `DeviceIoControl`, without a third-party DLL. The core gains a few fields. The Windows shell gains the macOS Temperature panel cards (zones, Fans, Power) and the new CPU, Disk and GPU rows. The same package fixes the elevated-mode identity check (BUG-001).

## Technical Context

- **Language/Stack**: Rust 2021 (`vitalis-core`, `vitalis-sensors` with `windows-sys` 0.61), C++20 Win32 shell (`native/windows/Vitalis`), WinUI 3 settings app (`VitalisSettings`), the UI-free `Platform` library.
- **Key Dependencies (new)**:
  - PawnIO 2.2.0, a signed kernel driver (GPL-2.0-or-later with its IOCTL-interface exception), with its installer `PawnIO_setup.exe`. Bundled.
  - The signed PawnIO modules `AMDFamily17.bin`, `IntelMSR.bin`, `LpcIO.bin`, `SmbusPIIX4.bin` and `SmbusI801.bin` (LGPL-2.1-or-later). Bundled.
  - NVML (`nvml.dll`), part of the NVIDIA display driver. Loaded at run time from `System32`, never shipped.
- **Storage**: no new settings field. The driver state is derived at run time. Vitalis remembers that it installed PawnIO in one HKLM value written by the elevated helper.
- **Testing**:
  - Rust unit tests with fake back-ends: a PawnIO executor fake, fake ITE register maps, a fake SMBus, fake PDH samples and a fake NVML.
  - Core panel tests through the fake sampler (`crates/vitalis-core/src/fake.rs`, `tests/panel_details.rs`).
  - Native shell tests in `native/windows/Tests`.
  - Hardware checks in a validation record on KSDESK.
- **Platform**: Windows 10 1809+ and Windows 11 x64. macOS output must not change.

## Technical Decisions

### Decision 1: Two tiers, chosen per reading, never mixed silently

**What**: Each reading has an ordered list of sources:

| Reading | Tier A (no driver, any user) | Tier B (PawnIO, elevated mode) | Fallback |
|---|---|---|---|
| Processor temperature (`tmp`, CPU panel) | none exists | AMD `AMDFamily17` SMN Tctl; Intel `IntelMSR` package | ACPI zones (today), else unavailable `NoSensor` |
| CCD temperatures (zones) | none | AMD SMN CCD registers | absent |
| Board temperatures, fans | none | `LpcIO`, ITE IT87xx | absent |
| Memory module temperatures | none | `SmbusPIIX4` / `SmbusI801`, SPD5118 | absent |
| Processor package and core power | Energy Meter counters (EMI) | AMD RAPL MSRs, Intel RAPL MSRs, when EMI is missing | absent |
| Memory (DRAM) and platform (PSYS) power | EMI channel when listed | Intel RAPL MSRs 0x619 and 0x64D | absent |
| NVIDIA board power | NVML | - | absent |
| GPU fan speed | D3DKMT `FanRPM` | - | absent |
| Disk temperature, each disk | `StorageDeviceTemperatureProperty` | - | absent (RAID, error 1117) |
| System power on battery | `IOCTL_BATTERY_QUERY_STATUS` rate | - | absent |
| Network adapter temperature | none exists | none | absent (FR-006 hook only) |

**Why**: Power and disk values work for everyone. Only what physically needs ring 0 depends on the elevated mode. Every source still answers to the planner bits.

**Alternatives Considered**: Reading another monitor's output was ruled out by the owner. Using PawnIO for everything would make power and disk readings depend on elevation for no reason.

**Trade-offs**: Two code paths for processor power (EMI and MSR). The MSR path is used only where EMI lists no channel.

### Decision 2: Processor power from the Energy Meter PDH counters, English names

**What**: A new `windows/energy.rs` opens a PDH query on `\Energy Meter(*)\Energy` through `PdhAddEnglishCounterW`. It reads raw values in picowatt-hours, keeps the previous value and time per instance, and gives watts = ΔpWh × 3600 / 10¹² / Δs. Instances map as follows:

- `rapl_package<N>_pkg` gives "package";
- the `rapl_package<N>_core<M>_core` instances sum to "cores";
- `*_dram` gives "memory";
- `*_psys` gives "platform".

The first sample after open gives no value. A negative delta (counter reset or wrap) drops that tick.

**Why**: It answered without elevation on KSDESK, and a probe on 2026-12-08 read the unit as picowatt-hours (about 60.6 W on the package; seen in a probe, no validation record yet). The thermal sampler already uses PDH (`windows/thermal.rs`), and English names avoid the pt-BR counter names ("Medidor de Energia").

**Alternatives Considered**: EMI IOCTLs through SetupAPI are documented with the unit in metadata, but nobody has verified that a non-admin process can open the device, and they need more code. They stay as a later swap behind the same trait. RAPL MSRs need the driver.

**Trade-offs**: PDH has a small per-query cost. The query is opened only while ENERGY is planned.

### Decision 3: NVIDIA board power from NVML, loaded at run time

**What**: `windows/nvml.rs` loads `nvml.dll` with `LoadLibraryExW(..., LOAD_LIBRARY_SEARCH_SYSTEM32)`, resolves `nvmlInit_v2`, `nvmlDeviceGetCount_v2`, `nvmlDeviceGetHandleByIndex_v2`, `nvmlDeviceGetPciInfo_v3` and `nvmlDeviceGetPowerUsage`, and calls `nvmlShutdown` on release. Each NVML device matches a D3DKMT adapter by PCI bus, device and function (`KMTQAITYPE_ADAPTERADDRESS`). Power = mW / 1000 goes into `GpuInfo.power_w`, and an `EnergyReading` component is named `gpu:<index>`.

**Why**: D3DKMT `ADAPTERPERFDATA.Power` is tenths of a percent of an unknown maximum, not watts (Microsoft Learn). NVML is the only watt source for NVIDIA without a kernel driver of ours. It ships with the display driver, so Vitalis redistributes nothing.

**Alternatives Considered**: NVAPI (MIT headers, undocumented power topology). AMD ADLX (licence not open source; AMD dGPU power stays absent). Estimating watts from the percentage (rejected: never estimate).

**Trade-offs**: `nvmlInit` is slow (tens to hundreds of ms). It runs once when GPU detail or ENERGY is first planned, and its failure is kept until release (back-off). The DLL is a vendor component, recorded in `licenses/` as "loaded from the installed driver, not shipped", under the ADR of Decision 15.

### Decision 4: Disk temperature for each physical disk

**What**: `windows/disk_health.rs` reads `StorageDeviceTemperatureProperty` for every physical disk in the volume table, not only the system disk, with the existing zero-access handle. Results go into a new `Sample.disk_temps: Vec<DiskTemp { physical_disk, celsius }>`. A disk that fails (error 1117, RAID virtual disk) is skipped until the volume table changes, as today. `disk_temp_c` stays, filled with the system disk value, for macOS and old consumers.

**Why**: FR-004 and FR-012 ask for one row per disk. The per-disk failure memory already exists.

**Trade-offs**: One IOCTL per disk per tick, only while the Disk panel is open (DISK_TEMP is planned only there).

### Decision 5: Battery discharge as the system power on laptops

**What**: When ENERGY is planned and a battery exists, `windows/battery_rate.rs` reads `IOCTL_BATTERY_QUERY_STATUS`. When `Rate < 0` and in milliwatts (not relative), `EnergyReading.system_w = -Rate / 1000`. A positive rate (charging) or `BATTERY_UNKNOWN_RATE` gives no system value. Intel PSYS, when present, wins over the battery.

**Why**: It is the only measured whole-system draw on a laptop without a driver. On a desktop there is no honest system source, so "System" is absent.

### Decision 6: PawnIO through raw `DeviceIoControl`, one handle per module

**What**: `windows/pawnio/executor.rs` opens `\\?\GLOBALROOT\Device\PawnIO` (GENERIC_READ|GENERIC_WRITE, shared, OPEN_EXISTING) and loads one signed module per handle (`IOCTL_PIO_LOAD_BINARY`). It calls functions with `IOCTL_PIO_EXECUTE_FN`: a 32-byte NUL-padded name plus ULONG64 inputs, ULONG64 outputs. Module blobs are read from `<app>\pawnio\*.bin`, and their SHA-256 is checked against constants compiled into the binary before loading. A trait `PawnExecutor` hides the device, so the chip logic is tested with fakes.

**Why**: The owner wants nothing third-party to install beyond what Vitalis carries. Raw IOCTLs avoid shipping or loading `PawnIOLib.dll`, and LibreHardwareMonitor does the same (`PawnIo.cs`). One handle per module lets each source open and close by its own plan bit.

**Alternatives Considered**: Loading `PawnIOLib.dll` (documented header, present on KSDESK) adds an LGPL DLL. Embedding LibreHardwareMonitorLib (.NET) is far too heavy.

**Trade-offs**: The IOCTL codes (`0xA1B22084` load, `0xA1B22104` execute) are computed from the LibreHardwareMonitor constants. The spike S-1 checks them against the installed driver before any other Tier B work.

### Decision 7: Shared hardware mutexes for coexistence

**What**: Before each access group, Vitalis takes the de-facto shared mutexes used by hardware tools:

- `Global\Access_PCI` for SMN;
- `Global\Access_ISABUS.HTP.Method` for the Super I/O;
- `Global\Access_SMBUS.HTP.Method` for SMBus.

It waits at most 10 ms. On a timeout it skips the group for that tick and keeps the previous value for up to 3 ticks, then reports it unavailable.

**Why**: GIGABYTE Control Center, RGB tools and other monitors touch the same index/data ports. Interleaved accesses return garbage or break their transfers.

**Trade-offs**: An unlucky tick can show a slightly old value. The names are a convention, not an API; the spike confirms them against LibreHardwareMonitor.

### Decision 8: Processor temperature on AMD and Intel

**What**:

- **AMD** (families 17h to 1Ah, `AMDFamily17`, `ioctl_read_smn`):
  - **Tctl** = `(reg(0x00059800) >> 21) × 0.125`, minus 49 when bit 19 is set or bits 17:16 equal 0b11, minus the family 17h Tctl offsets of the k10temp table (1600X, 1700X, 1800X, 2700X, Threadripper). A family 17h model with no known offset reports no Tctl.
  - **CCDs** come from the k10temp model table. For 1Ah models 0x40 to 0x4F the base is `0x00059800 + 0x308` and there are 8 CCDs; each register is valid when bit 11 is set, and its value is `(reg & 0x7FF) × 0.125 − 49`. Each CCD becomes a zone.
  - **tmp** = Tctl, which equals Tdie on 1Ah.
- **Intel** (`IntelMSR`): package = TjMax(`0x1A2` bits 23:16) − `0x1B1` bits 22:16. Per-core temperatures need thread affinity per core, which the single core thread must not do. They are out of scope.

**Why**: These are the kernel's k10temp and LibreHardwareMonitor formulas. Tctl is what AMD's own tools show. The owner's 9800X3D is expected to be family 1Ah, model 0x44 (to be confirmed on hardware, plan T006, Not run).

**Trade-offs**: An unknown model gives Tctl only, with no CCD zones.

### Decision 9: Board temperatures and fans from ITE Super I/O, read only

**What**: `windows/pawnio/superio_ite.rs` works through `LpcIO`:

- It selects slot 0x2E, then 0x4E. It enters the ITE configuration mode with the standard key sequence and reads the chip ID (register 0x20, 16-bit).
- It supports IT8689E (`0x8689`) and IT87952E (`0x8695`, to be confirmed on hardware, plan T006, Not run), with the register maps of LibreHardwareMonitor `IT87XX.cs`. Temperatures are signed bytes at `0x29 + i`, valid when 0 < v < 127. Fans use the 16-bit tachometers (low `0x0D/0x0E/0x0F/0x80/0x82/0x4C`, high `0x18/0x19/0x1A/0x81/0x83/0x4D`), RPM = 1.35e6 / (count × 2) when 0x3F < count < 0xFFFF.
- It reads the environment controller base (LDN 0x04, register 0x60) once at open, then reads sensor registers through the base's address and data ports.
- "Read only" means Vitalis writes only the configuration-entry and exit keys and the index and bank registers that reading requires. It never writes a fan-control, PWM, limit or SMFI/EC register. The Gigabyte EC controller toggle of LibreHardwareMonitor is used only for writes and is never touched.
- **Names**: board zones are `ite:<chip>:temp<i>`, fans `ite:<chip>:fan<i>`. The shell shows "Placa-mãe, sensor n" or "Ventoinha n", with the raw name as secondary text, as macOS does.
- A fan header is listed once it has reported more than 0 rpm since the source opened, so empty headers stay hidden and a fan in zero-RPM mode stays listed.

**Why**: The owner's board uses ITE chips. LibreHardwareMonitor has no friendly labels for this board, so raw names plus a secondary line follow the macOS zone style.

**Alternatives Considered**: Nuvoton and Fintek chips. The design keeps a `SuperIoChip` trait so they can be added later, but each needs hardware to verify. Until then they report `Unsupported`.

**Trade-offs**: Whether `LpcIO` exposes port I/O to the environment controller base, and not only config-space access, is unverified. S-1 checks it. If it does not, board sensors wait for a module that does, and the feature ships without them.

### Decision 10: DDR5 module temperatures from SPD5118 hubs

**What**: `windows/pawnio/spd5118.rs` uses `SmbusPIIX4` on AMD (`SmbusI801` on Intel), under the SMBus mutex. It saves the selected port with `ioctl_piix4_port_sel(-1)`, probes the addresses 0x50 to 0x57 once at open, and reads word register 0x31 each tick. Temperature = `sign_extend(reg >> 2, 11 bits) × 0.25 °C`, with the byte order to be checked in S-1 (plan T006, Not run). The previous port is always restored. Each module becomes a zone `spd:<addr>`, and `Sample.memory_temp_c` = the hottest module.

**Why**: macOS shows memory temperature. DDR5 hubs expose it, and the owner's G.Skill modules are DDR5.

**Trade-offs**: SMBus transfers take milliseconds and can disturb RGB software. MEM_TEMP is planned only while the Memory or Temperature panel is open, never for the tray.

### Decision 11: Data model changes in `vitalis-sensors`

**What** (field list in contracts.md):

- `ThermalReading` gains `zone_kinds: Vec<ZoneKind>`, parallel to `zones` (kinds Cpu, CpuDie, Board, Memory, Acpi, Other), and `cpu_c: Option<f32>`.
- `Sample` gains `disk_temps: Vec<DiskTemp>`.
- `EnergyReading` component names on Windows use the stable ids of contracts.md.
- `FanReading` is unchanged.
- macOS fills `zone_kinds` with Cpu/CpuDie/Other and leaves `cpu_c` as None, so its output is unchanged.

**Why**: The core must know which zone is the processor (FR-009) without parsing names. Parallel vectors follow the existing `zone_names` pattern.

**Trade-offs**: The parallel vectors need a length invariant, checked in the core.

### Decision 12: Core semantics

**What**:

- **`tmp`** (tray, hero and the `tmp.max` series) = `cpu_c` when present, else `hottest_c` (today).
- **Temperature panel zones** list every zone hottest first, with a `kind` field added to each entry.
- **Power entries**: `power_<n>` uses the Windows ids. `power_total` is the sum of package and GPU boards, plus memory when listed. It is emitted whenever two or more measured parts exist, and carries `"sum": true` so the shell can label it "Total (measured)". `power_system` = `system_w`.
- **CPU panel**: a `power` number with package watts on Windows too. Its current lookup by "CPU Energy" gains the Windows id `cpu:package`.
- **Disk panel**: `disk_entry.temp_text` for each disk, matched by `physical_disk` against `disk_temps`. `disk_temperature_text` stays for the system disk.
- **GPU panel**: `power_text` and `fan_text` filled from `GpuInfo`.
- **Capabilities**: `capabilities.json` gains a `sensors` object with status codes (contracts.md).
- **`probe.thermal`** succeeds when the Tier B processor temperature works, so the Settings `tmp` row is no longer dimmed (FR-016).

**Why**: Codes and numbers only (AGENTS.md). Existing keys keep their meaning, and the new keys are additive, so the macOS panels are unaffected.

### Decision 13: Windows shell draws dynamic cards

**What**:

- `ModulePanelContent` gains a dynamic-number path. A spec entry can name a key prefix (`zone_`, `fan_`, `power_`) and a row cap, and rows come from the JSON in order.
- `TemperaturePanelContent` becomes, as on macOS: hero, history card, zone card (14 rows then scroll, ADR 0016), "Fans" card (4 rows), "Power" card (8 rows). The Fans and Power cards appear only when they have rows, and Power shows even when temperature is unavailable (FR-010).
- New `Platform/SensorNames.*` maps raw ids to string keys: `ite:*:temp<i>` to "Placa-mãe, sensor {0}", `amd:ccd<i>` to "Processador, CCD {0}", `spd:<addr>` to "Memória, módulo {0}", `cpu:package` to "Processador", `gpu:<i>` to "GPU {name}", and so on.
- New strings in `Strings/pt-BR` and `Strings/en-US` (`Panels.Misc.resw`, `Panels.Cpu.resw`, `Panels.resw`), with UI Automation names. The `panel.tmp.zone_1..8` keys are removed.
- The CPU panel adds the `power` row. The Disk panel shows `temp_text` per disk. The GPU panel rows already exist.

**Why**: The rows are data-driven like on macOS, and the current static spec list cannot draw a variable number of zones.

### Decision 14: Install and bundle

**What**:

- `native/windows/third_party/pawnio/` holds `PawnIO_setup.exe` (2.2.0), the five module `.bin` files of one signed `PawnIO.Modules` release (chosen by S-1 so that it includes `LpcIO`), `SHA256SUMS` and the licence texts.
- `packaging/windows/build-app.ps1` copies them to `<app>\pawnio\` and verifies every hash.
- `Install-Vitalis.ps1` lists them as required files.
- The elevated helper's `RunEnable` gets a new first step, `EnsureSensorDriver`. If `HKLM\...\Uninstall\PawnIO` `DisplayVersion` is missing or older than 2.2.0, it runs `<app>\pawnio\PawnIO_setup.exe -install -silent`, flags to be confirmed in S-1. It waits at most 60 s, logs the exit code, and on success writes `HKLM\SOFTWARE\Vitalis\PawnIOInstalledByVitalis=1` only when no PawnIO was installed before the run (ADR 0010, amendment of 2026-12-08).
- An install failure is logged and does not fail the enable: exit code stays 0, the elevated mode works, and capabilities report `driver_missing`.
- Turning the elevated mode off keeps PawnIO; an idle driver with manual start costs nothing.
- `Uninstall-Vitalis.ps1` runs `C:\Program Files\PawnIO\uninstall.exe -uninstall -silent` only when the marker exists, after Vitalis has quit. It never removes a PawnIO that another tool installed, as on KSDESK.

**Why**: The owner installs nothing by hand, and the helper already runs elevated with one UAC consent. Not uninstalling on disable avoids a second risky driver operation and leaves other users of PawnIO alone.

**Alternatives Considered**: Installing the INF through `pnputil` directly would skip the official installer's edition and upgrade logic. Downloading at run time would need a network ADR and is rejected.

**Trade-offs**: The release zip grows by the installer size. Binaries in git are pinned by hash.

### Decision 15: Policy records before code

**What**:

- **ADR 0018 "Windows hardware sensors"**:
  - allows the read-only PawnIO driver behind the elevated mode;
  - lists the allowed modules and functions, the shared mutexes, NVML loaded from the display driver, and the Energy Meter counters;
  - amends architecture decision Q2 (by reference) and AGENTS.md ("Never a kernel driver" becomes "Never a kernel driver of our own; the read-only PawnIO driver of ADR 0018 only").
- **ADR 0010 amendment**: the helper step `EnsureSensorDriver`, its log lines and the HKLM marker.
- **`licenses/` entries**: PawnIO driver and installer (GPL-2.0-or-later with exception, version, SHA-256, source link), PawnIO.Modules (LGPL-2.1-or-later), NVML (not shipped), and the register knowledge taken from LibreHardwareMonitor (MPL-2.0) and Linux k10temp, spd5118 and it87 (GPL-2.0). Only constants and formulas are reused, no copied code; the provenance is recorded.

**Why**: AGENTS.md requires an ADR for decision changes and `licenses/` entries in the same change.

### Decision 16: BUG-001, compare the task owner by SID

**What**: `QueryElevationState` resolves the task principal's `UserId` to a SID with `LookupAccountNameW` (local call) and compares SIDs. If resolution fails, it falls back to today's name compare, and also accepts a bare name equal to the user part of the SAM name. The resolver is injected (`IAccountResolver`), so `elevated_request_tests.cpp` covers a bare owner name, a SAM name, a SID and an unresolvable owner.

**Why**: On KSDESK the task service reports `cassio` while the code compares `KSDESK\cassio` or the SID, so both the Settings switch and the resident read "off". The resident then also writes the Run value it must not write (ADR 0010, decision 6). Comparing SIDs is the identity rule Windows itself uses.

### Decision 17: Lightness and lifecycle

**What**: Every new source follows the existing pattern:

- opened lazily on the first tick whose plan has its bit;
- released on the first tick without it, and in `suspend_optional`;
- after a failed open, unavailable until release, so there is no retry every tick.

The plan bits that open each source:

| Source | Plan bits |
|---|---|
| Energy Meter (PDH) | ENERGY |
| NVML | ENERGY or GPU_DETAIL |
| AMD SMN | THERMAL |
| Super I/O | THERMAL with FANS, or FANS |
| SPD5118 | MEM_TEMP |
| Battery | ENERGY |

The tray `tmp` alone opens only SMN: one call for Tctl and one per valid CCD per tick (typically two), after a first read that scans every CCD slot. The Super I/O and SMBus open only with the Temperature or Memory panel. All calls stay on the core's thread, and no thread is added.

**Why**: "Disabled means free" and "lightness first" (AGENTS.md).

**Trade-offs**: With the Temperature panel open there are a few dozen port and SMBus operations per tick, which is acceptable while a panel is visible. The cost goes into the validation record (SC-005).

### Decision 18: Planner changes

**What**:

- The Memory panel already adds MEM_TEMP.
- The Temperature panel adds MEM_TEMP, so module zones appear in its list.
- The GPU panel asks for GPU_DETAIL, which reads NVML power into `GpuInfo.power_w`. It does not add ENERGY.
- `tmp` keeps THERMAL only.
- On macOS, MEM_TEMP with the Temperature panel reads its SMC key, which is already cheap.

These changes are pinned in `planner_matrix.rs`.

## Architecture Overview

**Before**:

- `tmp` = hottest ACPI zone, usually unavailable on desktops.
- No fans, no power.
- GPU power is always None.
- One disk temperature, for the system disk.
- The Temperature panel draws `zone_0..7` only.
- The elevated switch is wrong.

**After**: the Windows sampler composes the new sub-samplers next to the existing ones. Tier A sub-samplers run as the user. Tier B sub-samplers exist only when the process token is elevated and the PawnIO device opens; otherwise they report a status code once and stay closed. The core turns the richer sample into the same panel JSON shapes macOS uses, plus additive keys, and the Windows shell draws the cards.

### Component Structure

**New Files/Modules:**

- `crates/vitalis-sensors/src/windows/energy.rs`: Energy Meter PDH sampler (Decision 2).
- `crates/vitalis-sensors/src/windows/nvml.rs`: NVML loader and power per adapter (Decision 3).
- `crates/vitalis-sensors/src/windows/battery_rate.rs`: battery discharge rate (Decision 5).
- `crates/vitalis-sensors/src/windows/pawnio/mod.rs`: Tier B gate (token elevation, device open, module hash check) and status codes.
- `crates/vitalis-sensors/src/windows/pawnio/executor.rs`: `PawnExecutor` trait, `DeviceIoControl` implementation, fake for tests.
- `crates/vitalis-sensors/src/windows/pawnio/hwmutex.rs`: the shared global mutexes with a timeout.
- `crates/vitalis-sensors/src/windows/pawnio/amd_cpu.rs`: AMD Tctl and CCD temperatures, RAPL fallback.
- `crates/vitalis-sensors/src/windows/pawnio/intel_cpu.rs`: Intel package temperature, RAPL fallback, DRAM and PSYS.
- `crates/vitalis-sensors/src/windows/pawnio/superio_ite.rs`: ITE detection, temperatures and fans, behind a `SuperIoChip` trait.
- `crates/vitalis-sensors/src/windows/pawnio/spd5118.rs`: DDR5 module temperatures.
- `native/windows/third_party/pawnio/`: installer, modules, `SHA256SUMS`, licence texts.
- `native/windows/Platform/SensorNames.h/.cpp`: raw sensor id to string key and number.
- `native/windows/Platform/SensorDriverInstall.h/.cpp`: registry check, installer run and marker for the helper.
- `adr/0018-windows-hardware-sensors.md`.
- `specs/archived/windows-temperature-fans-power/validation/sensors-spike.md` (S-1) and `validation/windows-checklist.md`.

**Modified Files:**

- `crates/vitalis-sensors/src/lib.rs`: `ZoneKind`, `ThermalReading.zone_kinds` and `cpu_c`, `DiskTemp`, `Sample.disk_temps`.
- `crates/vitalis-sensors/src/windows/mod.rs`: compose the new sub-samplers; branches for FANS, ENERGY and MEM_TEMP; release paths.
- `crates/vitalis-sensors/src/windows/thermal.rs`: merge the Tier B zones with the ACPI zones; set `cpu_c`.
- `crates/vitalis-sensors/src/windows/disk_health.rs`: per-disk temperature.
- `crates/vitalis-sensors/src/windows/gpu.rs`: PCI address per adapter; `power_w` from NVML.
- `crates/vitalis-sensors/src/fake.rs`: script zone kinds, `cpu_c`, `disk_temps`.
- `crates/vitalis-sensors/src/macos/*`: fill `zone_kinds` (no behaviour change).
- `crates/vitalis-core/src/frame.rs`: `tmp` from `cpu_c`.
- `crates/vitalis-core/src/panel.rs`: zone `kind`, Windows power ids, `power_total` rule, CPU `power`, per-disk `temp_text`.
- `crates/vitalis-core/src/planner.rs`: Decision 18.
- `crates/vitalis-core/src/capabilities.rs`: `sensors` object.
- `native/windows/Platform/ElevatedMode.cpp/.h`: BUG-001 (resolver, SID compare).
- `native/windows/Platform/ElevatedTask.cpp`: `EnsureSensorDriver` step.
- `native/windows/Platform/CoreJson.*`, `PanelRules.*`, `PanelWording.*`: dynamic rows, zone kind, sum flag.
- `native/windows/Vitalis/Panels/ModulePanelContent.*`, `TemperaturePanelContent.cpp`, `CpuPanelContent.cpp`, `DiskPanelContent.cpp`: cards and rows.
- `native/windows/VitalisSettings/GeneralPage.xaml.cpp`: sensor-driver state line; elevated text.
- `native/windows/Strings/{pt-BR,en-US}/*.resw`: new labels; elevated-mode description mentions the sensor driver.
- `native/windows/Tests/*`: new and updated tests.
- `packaging/windows/build-app.ps1`, `Install-Vitalis.ps1`, `Uninstall-Vitalis.ps1`: bundle, verify, remove-if-ours.
- `adr/0010-optional-elevated-mode.md` (amendment), `AGENTS.md`, `licenses/README.md`, `THIRD-PARTY-NOTICES.md`, `docs/user-guide.md`, `CHANGELOG.md`.
- `design/vitalis-design-system/`: not edited (owner's package). Contradictions go into the report.

### Component Relationships

```
Shell tick ──> core (planner: SourceSet) ──> WindowsSampler.sample(wanted)
                                              ├─ thermal.rs ── ACPI PDH zones
                                              │     └─ pawnio::amd_cpu / intel_cpu (Tier B) ─┐
                                              ├─ energy.rs (PDH EMI) ─ battery_rate.rs        │
                                              ├─ gpu.rs (D3DKMT) ─ nvml.rs                     ├─ pawnio::executor ─ \Device\PawnIO
                                              ├─ disk_health.rs (per-disk temp)                │      (hwmutex around each group)
                                              ├─ pawnio::superio_ite (FANS + board zones) ─────┤
                                              └─ pawnio::spd5118 (MEM_TEMP + module zones) ────┘
core: frame.rs (tmp = cpu_c) · panel.rs (JSON) · capabilities.rs (sensors codes)
shell: CoreJson ─> PanelRules/SensorNames ─> Temperature/CPU/Disk/GPU panel content
Settings: capabilities.sensors ─> General page line; ElevatedMode (SID compare) ─> switch
Elevated helper: EnsureSensorDriver ─> bundled PawnIO_setup.exe ─> HKLM marker
```

### Data Flow

- **Tray `tmp` (US-001)**: the planner wants THERMAL. `thermal.rs` reads the ACPI zones and, when Tier B is open, `amd_cpu` reads SMN 0x59800 under `Access_PCI`, giving `cpu_c` = Tctl and the CCD zones. `frame.rs` publishes `tmp` = `cpu_c` and the `tmp.max` series. Thresholds and colours work as today.
- **Temperature panel (US-002)**: the panel open adds THERMAL, FANS, ENERGY and MEM_TEMP, so ITE (board zones and fans), SPD5118 (module zones), PDH energy (package, cores, DRAM, PSYS), NVML (GPU boards) and the battery rate are read. `panel.rs` emits zones hottest first with `kind`, then `fan_<n>`, `power_<n>`, `power_total` (sum) and `power_system`. The shell draws the four cards.
- **Disk panel (US-003)**: DISK_TEMP gives `disk_temps` for each disk. `disk_entry.temp_text` per disk; RAID has no row.
- **Power (US-004)**: the CPU panel adds ENERGY, so the `power` row shows the package watts. The GPU panel asks for GPU_DETAIL, so `power_text` comes from `GpuInfo.power_w` (NVML).
- **Unavailable (US-005)**: with Tier B closed (not elevated, driver missing, unsupported CPU), `capabilities.sensors.cpu_temperature` holds a reason code. The Temperature panel's reason card maps it to a short line, for example "Requires elevated mode" or "Processor not supported".
- **Elevated switch (US-006)**: Settings opens, `QueryElevationState` reads the task, resolves the owner to a SID and compares, so the switch shows on.

## Implementation Approach

### User Story Mapping

**US-001: Processor temperature in tray and CPU panel**
- Files: `pawnio/{mod,executor,hwmutex,amd_cpu,intel_cpu}.rs`, `thermal.rs`, `lib.rs`, `frame.rs`, `panel.rs`, `capabilities.rs`, `CpuPanelContent.cpp`.
- Dependencies: S-1 (IOCTL codes, CPUID model), ADR 0018, bundle and install (US-005 infra).
- Tests: a fake executor returning SMN words (known Tctl and CCD vectors, the bit 19 case, the family 17h offsets); a core test that `tmp` prefers `cpu_c`; planner matrix.

**US-002: Temperature panel like macOS**
- Files: `superio_ite.rs`, `spd5118.rs`, `energy.rs`, `nvml.rs`, `battery_rate.rs`, `panel.rs`, `ModulePanelContent.*`, `TemperaturePanelContent.cpp`, `SensorNames.*`, strings.
- Dependencies: S-1 (LpcIO port I/O, ITE IDs, SPD byte order), Decision 13.
- Tests: an ITE register-map fake (temperatures, 16-bit fans, empty headers hidden); SPD decode vectors; PDH delta math (reset, first sample); panel JSON order and caps; shell row and card tests; offscreen render `Vitalis.exe --render-panel tmp` checked by eye.

**US-003: Disk and network temperature rows**
- Files: `disk_health.rs`, `lib.rs`, `panel.rs`, `DiskPanelContent.cpp`.
- Tests: `FakeDisks` per-disk temperatures, error 1117, RAID; `panel_details.rs` disk entries. Network: no source, so no change beyond a test that no row appears.

**US-004: Power by component and system**
- Files: `energy.rs`, `nvml.rs`, `battery_rate.rs`, `intel_cpu.rs` (DRAM, PSYS), `panel.rs`, `CpuPanelContent.cpp`, `GpuPanelContent.cpp`, strings.
- Tests: power ordering, the `power_total` sum flag, `power_system` from battery versus PSYS; NVML fake matched by PCI address.

**US-005: Short reasons, Settings state, driver install**
- Files: `capabilities.rs`, `GeneralPage.xaml.cpp`, `SensorDriverInstall.*`, `ElevatedTask.cpp`, packaging scripts, `third_party/pawnio/`, ADR 0018, ADR 0010 amendment, `licenses/`, user guide.
- Tests: helper step with a fake runner (already installed, installed now, failure is not fatal, marker written); `build-app.ps1` hash check; `Test-InstallRoundTrip.ps1` with the marker logic.

**US-006: Elevated switch (BUG-001)**
- Files: `ElevatedMode.cpp/.h`, `elevated_request_tests.cpp`.
- Tests: resolver fake cases. Then a hands-on check on KSDESK (switch on, log "logon task present").

## Integration Points

- PawnIO kernel device `\Device\PawnIO` and its signed modules. The installer is run by the elevated helper.
- NVML from the NVIDIA display driver (`System32\nvml.dll`).
- PDH Energy Meter and Thermal Zone counters; D3DKMT; storage and battery IOCTLs.
- Shared global mutexes with other hardware tools.
- Task Scheduler (BUG-001).
- The core panel JSON consumed by both shells (additive keys only) and `capabilities.json` consumed by Settings.

## Technical Constraints

- No elevation for Tier A. Tier B only inside the elevated mode, and Vitalis never widens the PawnIO device ACL.
- Never write a device control register. Allowed module functions are listed in ADR 0018 and contracts.md.
- One thread per core handle; no new thread.
- ABI: the per-tick structs do not change. New data travels in panel and capabilities JSON (cold path). The header contract test stays green.
- Strings in pt-BR and en-US, no hard-coded text, tone rules; the design package is not edited.
- No measured CPU or memory value is written before the validation run.
- The owner commits; no auto commit.

## Risks & Mitigations

| Risk | Impact | Mitigation |
|---|---|---|
| IOCTL codes or the device path differ from the computed ones | All of Tier B fails | Spike S-1 against the installed PawnIO 2.2.0 before any Tier B code |
| `LpcIO` has no port I/O for the environment base | No board temperatures or fans | S-1 checks; if missing, ship without board sensors and record it |
| The chosen modules release lacks `LpcIO` | Same | S-1 picks the release with all five modules; pin by hash |
| PawnIO silent flags or reboot behaviour differ | Install fails or hangs | S-1 on a VM or this machine; 60 s timeout; failure is not fatal |
| Concurrent access with GIGABYTE Control Center or RGB tools | Garbage values or broken RGB transfers | Shared mutexes, 10 ms timeout, skip tick; MEM_TEMP and Super I/O only with panels open |
| FACEIT or another anti-cheat blocks PawnIO | User cannot play | User guide section; turning the elevated mode off stops all use; uninstall removes it if ours |
| HVCI or the vulnerable-driver blocklist blocks PawnIO on other machines | Tier B unavailable | Status code `driver_blocked` and reason line; Tier A unaffected |
| `nvmlInit` slow or crashes in a broken driver install | Panel freeze | Init once per release cycle, failure kept until release; a delay guard is logged |
| Wrong Super I/O labels confuse users | Misread board sensors | Generic labels plus the raw name; no guessed "VRM" or "Chipset" |
| macOS output changes by accident | Regression on the shipped release | macOS fills only `zone_kinds`; the existing macOS panel tests must pass unchanged in CI |
| Owner's machine is the only hardware sample | Intel and Nuvoton paths unverified | Intel code limited to the package and RAPL, marked "Not run"; unsupported chips report a code |

## Open Questions

None that block the plan. The spike S-1 (first phase of the plan, run elevated on KSDESK with the installed PawnIO 2.2.0) must confirm:

1. the IOCTL codes and the device path;
2. CPUID family and model of the 9800X3D;
3. the `LpcIO` function list, including port I/O, and the ITE chip IDs at 0x2E and 0x4E;
4. the modules release that contains all five modules, and its hashes;
5. the installer's silent flags and exit codes;
6. the SPD5118 word byte order and the module addresses;
7. what `IPrincipal::get_UserId` returns for the task, for BUG-001.

Every answer is recorded in `validation/sensors-spike.md`. A "no" on item 3 or 4 removes board sensors from this delivery and is reported to the owner.

## Next Steps

1. Review this architecture.
2. Run `/codeadvisor-dev:plan`. The first phase is the spike S-1 plus ADR 0018 and the licence records. BUG-001 can be its own early phase.
