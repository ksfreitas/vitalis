# Contracts: Windows temperature, fans and power

Values marked **S-1** are to be confirmed or corrected on hardware by the spike (plan T006, Not run) before code depends on them.

## Data Models (crate `vitalis-sensors`, `src/lib.rs`)

### ZoneKind (new)

```rust
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ZoneKind { Cpu, CpuDie, Board, Memory, Acpi, Other }
```

### ThermalReading (changed)

```rust
pub struct ThermalReading {
    pub hottest_c: f32,           // unchanged: max over all zones
    pub zones: Vec<f32>,          // unchanged
    pub zone_names: Vec<String>,  // unchanged, raw ids (see Sensor ids)
    pub zone_kinds: Vec<ZoneKind>,// new, same length as zones
    pub cpu_c: Option<f32>,       // new: processor temperature (AMD Tctl, Intel package)
}
```

Invariant: `zones.len() == zone_names.len() == zone_kinds.len()`. The core drops a reading that breaks it and logs once.

### DiskTemp (new) and Sample (changed)

```rust
pub struct DiskTemp { pub physical_disk: u32, pub celsius: f32 }
// Sample gains:
pub disk_temps: Vec<DiskTemp>,    // empty when DISK_TEMP is not wanted
// Sample.disk_temp_c keeps the system-disk value.
```

### EnergyReading (unchanged shape)

`components: Vec<PowerComponent { name, watts }>` and `system_w: Option<f32>`. On Windows, `name` is a sensor id from the table below.

### FanReading (unchanged)

`name` = sensor id (`ite:<chip>:fan<i>`), `rpm`, `min_rpm` = None, `max_rpm` = None.

## Sensor ids (raw names, data not text)

| Id | Kind / use | Source |
|---|---|---|
| `amd:tctl` | zone Cpu; also `cpu_c` | SMN 0x00059800 |
| `amd:ccd<i>` (i from 1) | zone CpuDie | SMN CCD base + (i-1)*4 |
| `intel:package` | zone Cpu; also `cpu_c` | MSR 0x1B1 and 0x1A2 |
| `ite:<chipid hex>:temp<i>` (i from 1) | zone Board | ITE register 0x29+(i-1) |
| `ite:<chipid hex>:fan<i>` | fan | ITE 16-bit tachometer i |
| `spd:<addr hex>` | zone Memory | SPD5118 register 0x31 |
| ACPI PDH instance name, e.g. `\_tz.tz10` | zone Acpi | unchanged |
| `cpu:package` | power | EMI `rapl_package<N>_pkg` or RAPL MSR |
| `cpu:cores` | power | sum of EMI `*_core<M>_core` or MSR 0xC001029A per core |
| `cpu:dram` | power | EMI `*_dram` or Intel MSR 0x619 |
| `gpu:<adapter index>` | power | NVML `nvmlDeviceGetPowerUsage` |
| (system) | `EnergyReading.system_w` | Intel PSYS (EMI `*_psys` or MSR 0x64D), else battery discharge |

## Panel JSON additions (crate `vitalis-core`, `src/panel.rs`)

All additions are new keys or new fields. Existing keys keep their meaning.

### Temperature panel (`module: "tmp"`)

```json
{
  "module": "tmp",
  "hero": { "value": 71.4, "unit": "celsius", "text": "71°", "state": 0, "warn": 80.0, "crit": 95.0 },
  "numbers": [
    { "key": "zone_0", "text": "71°", "label": "amd:tctl", "kind": "cpu" },
    { "key": "zone_1", "text": "68°", "label": "amd:ccd1", "kind": "cpu_die" },
    { "key": "zone_2", "text": "45°", "label": "ite:8689:temp2", "kind": "board" },
    { "key": "zone_3", "text": "41°", "label": "spd:51", "kind": "memory" },
    { "key": "fan_0", "text": "1.204 rpm", "label": "ite:8689:fan1" },
    { "key": "power_0", "text": "212 W", "label": "gpu:1" },
    { "key": "power_1", "text": "60,6 W", "label": "cpu:package" },
    { "key": "power_2", "text": "38,2 W", "label": "cpu:cores" },
    { "key": "power_total", "text": "272,6 W", "sum": true }
  ]
}
```

Rules:

- **Hero**: hero value = `cpu_c` when present, else hottest zone.
- **Zones**: zones hottest first. `kind` ∈ `cpu`, `cpu_die`, `board`, `memory`, `acpi`, `other` (macOS emits `cpu`, `cpu_die` or `other`).
- **Fans**: fans fastest first.
- **Power**: power entries largest first.
- **`power_total`**: present when two or more of `cpu:package`, `cpu:dram` and `gpu:*` exist. It is their sum, with `"sum": true`. Cores are not added (they are inside the package). On macOS the existing rule stays (present with CPU Energy), and `sum` is omitted.
- **`power_system`**: present when `system_w` exists.
- **Unavailable hero**: the unavailable hero keeps `{ "value": null, "reason": <code> }`. The Power and Fans entries are still emitted when present.

### CPU panel

`numbers` gains `{ "key": "power", "text": "60,6 W" }` on Windows from `cpu:package`. The macOS key and its source are unchanged. The `temperature` number is `cpu_c` when present.

### Disk panel

Each `disks[]` entry's `temp_text` is filled from `disk_temps` by `physical_disk` for every disk, not only the system volume. It is absent when there is no reading.

### GPU panel

`power_text` is filled from `GpuInfo.power_w` (NVML) and `fan_text` from D3DKMT `FanRPM`. Missing values keep the em dash (existing rule).

## Capabilities (`capabilities.json`, `src/capabilities.rs`)

New top-level object:

```json
"sensors": {
  "cpu_temperature": "ok",
  "board": "unsupported",
  "memory_temperature": "ok"
}
```

Codes:

| Code | Meaning |
|---|---|
| `ok` | The source works |
| `needs_elevation` | Tier B source and the process is not elevated |
| `driver_missing` | Elevated, but the PawnIO device does not open |
| `driver_blocked` | Device present, module load refused (HVCI, blocklist, signature) |
| `unsupported` | CPU family or model, Super I/O chip or SMBus controller not supported |
| `no_sensor` | Supported path, no reading on this machine |

The members are `cpu_temperature` (the processor temperature), `board` (the Super I/O board temperatures and fans) and `memory_temperature` (the memory modules). The PawnIO driver state is visible through these three members: `driver_missing` and `driver_blocked` appear on `cpu_temperature`, `board` or `memory_temperature`. The schema also has `power` and `gpu_power`, which Windows does not write: the Tier A power readings are shown in the panels, and this object holds only the Tier B statuses. A member is left out when its source has no status, and the object is left out when no source has one. The object is probed at start and rewritten when a status changes, for example when the elevated mode starts and the driver opens. The shells map codes to their own strings.

## Integration Contracts

### PawnIO device (S-1)

- **Path**: `\\?\GLOBALROOT\Device\PawnIO`, `CreateFileW(GENERIC_READ|GENERIC_WRITE, FILE_SHARE_READ|FILE_SHARE_WRITE, OPEN_EXISTING)`.
- **`IOCTL_PIO_LOAD_BINARY`** = `CTL_CODE(0xA1B2, 0x821, METHOD_BUFFERED, FILE_ANY_ACCESS)` = `0xA1B22084`. Input: the module blob. No output.
- **`IOCTL_PIO_EXECUTE_FN`** = `CTL_CODE(0xA1B2, 0x841, METHOD_BUFFERED, FILE_ANY_ACCESS)` = `0xA1B22104`. Input: 32-byte NUL-padded ASCII function name, then N × u64. Output: M × u64. Bytes returned / 8 = values written.
- **Errors**:
  - access denied gives `needs_elevation`;
  - file not found gives `driver_missing`;
  - load failure gives `driver_blocked`;
  - a failed execute gives an unavailable reading for that source until release.

### Allowed module functions (the only ones Vitalis calls)

| Module | Function | In | Out |
|---|---|---|---|
| AMDFamily17 | `ioctl_read_smn` | [smn address] | [u32 value] |
| AMDFamily17 | `ioctl_read_msr` | [0xC0010299 / 0xC001029A / 0xC001029B] | [u64] |
| IntelMSR | `ioctl_read_msr` | [0x1A2 / 0x1B1 / 0x606 / 0x611 / 0x619 / 0x639 / 0x64D] | [u64] |
| LpcIO | `ioctl_select_slot` | [0 = 0x2E, 1 = 0x4E] | [] |
| LpcIO | `ioctl_superio_inb`, `ioctl_superio_inw` | [reg] | [value] |
| LpcIO | `ioctl_superio_outb` | [reg, value]: only the config entry/exit keys and LDN select (reg 0x07) | [] |
| LpcIO | `ioctl_find_bars` | [] | []: after config mode is entered, lets the module allow the ports of the chip's base addresses |
| LpcIO | `ioctl_pio_inb` | [port] | [value]: the index/data pair and ports whose `port & 0xFFF8` is a found base (module source, release 0.2.12) |
| LpcIO | `ioctl_pio_outb` | [port, value]: only the ITE entry key bytes at the index port, and the index write to the environment controller's address port (base+5) | [] |

ITE read sequence (from the module source and the chip logic of LibreHardwareMonitor): `ioctl_select_slot(slot)`, entry key to the index port (`0x87, 0x01, 0x55, 0x55` for 0x2E; `0x87, 0x01, 0x55, 0xAA` for 0x4E), `ioctl_superio_inw(0x20)` for the chip id, `ioctl_find_bars`, `ioctl_superio_outb(0x07, 0x04)` then `ioctl_superio_inw(0x60)` for the environment controller base, `ioctl_superio_outb(0x02, 0x02)` to leave configuration mode, then `ioctl_pio_outb(base+5, register)` and `ioctl_pio_inb(base+6)` for each sensor register. The module requires the `Access_ISABUS.HTP.Method` mutant held around the whole sequence.
| SmbusPIIX4 / SmbusI801 | `ioctl_piix4_port_sel` | [-1 keep, or saved port] | [previous] |
| SmbusPIIX4 / SmbusI801 | `ioctl_smbus_xfer` | [addr, 1 = read, reg, 3 = WORD_DATA] with reg 0x00 (device type probe at open) or 0x31 (temperature) | [word]: a WORD_DATA read returns the 16-bit value in out[0] (module source, SmbusPIIX4.p), not length plus bytes |

Vitalis never calls `ioctl_write_msr`, and never calls `ioctl_smbus_xfer` with read = 0 except the protocol's own command phase. It never writes an ITE register other than the index/bank selects.

### Shared mutexes

`Global\Access_PCI` (SMN), `Global\Access_ISABUS.HTP.Method` (Super I/O), `Global\Access_SMBUS.HTP.Method` (SMBus). They are opened or created with `MUTEX_ALL_ACCESS`, with a 10 ms wait. A timeout skips the group for the tick and keeps the last value for 3 ticks.

### Register formulas

- **AMD Tctl**: `t = (r >> 21) * 0.125; if (r & 0x80000) != 0 || (r & 0x30000) == 0x30000 { t -= 49.0 }`. Then subtract the family 17h offsets (k10temp table: 1600X/1700X/1800X −20, 2700X −10, Threadripper 19xx/29xx −27).
- **AMD Tctl offset**: a family 17h model with no known offset reports no processor temperature (Tctl unavailable), never a value without the offset.
- **AMD CCD**: valid if `r & 0x800`. `t = (r & 0x7FF) * 0.125 - 49.0`. Base per (family, model) from the k10temp table; 1Ah 0x40-0x4F gives `0x59B08`, 8 CCDs.
- **Intel package**: `tj = (msr_1A2 >> 16) & 0xFF; t = tj - ((msr_1B1 >> 16) & 0x7F)`.
- **RAPL energy**: `esu = (unit >> 8) & 0x1F`, joules per count `0.5^esu`. Wrap at 2³², `W = ΔJ / Δs`.
- **EMI PDH**: `W = ΔpWh * 3600 / 1e12 / Δs` (seen in a probe on KSDESK on 2026-12-08, no validation record yet).
- **ITE temperature**: `v = (i8) reg(0x29 + i)`, valid 0 < v < 127.
- **ITE fan**: `count = low | (high << 8)`, `rpm = 1.35e6 / (count * 2)` when `0x3F < count < 0xFFFF`, else 0.
- **SPD5118**: `raw = word(0x31)` (byte order S-1), `t = sign_extend((raw >> 2) & 0x7FF, 11) * 0.25`.
- **NVML**: `W = mW / 1000`. Adapter match by PCI bus, device and function.
- **Battery**: `Rate < 0` and in mW gives `system_w = -Rate / 1000`.

### Elevated helper (ADR 0010 amendment)

- `RunEnable` gets a new first step, `EnsureSensorDriver`. Its outcomes are logged as `sensor driver: present <ver>`, `sensor driver: installed <ver>` or `sensor driver: install failed <code>`.
- An install failure does not change the exit code. Exit codes stay as in ADR 0010.
- Marker: `HKLM\SOFTWARE\Vitalis` value `PawnIOInstalledByVitalis` (REG_DWORD 1), written only when no PawnIO was installed before Vitalis ran its installer, and the installed version reads back. A PawnIO that was installed before is upgraded when it is older than 2.2.0, and Vitalis never removes it (ADR 0010, amendment of 2026-12-08).
- Before the launch, the installer is checked: its SHA-256 must equal the compiled pin, and its Authenticode signature must verify with `WinVerifyTrust`. It starts with `%SystemRoot%\System32` as its current directory. A failed check refuses the install with one line `sensor driver: installer refused, <reason>`: nothing runs and no marker is written. The window between the check and the launch is the same-user replacement risk of ADR 0010 (amendment of 2026-12-07).
- Installer: `<app>\pawnio\PawnIO_setup.exe -install -silent` (flags S-1), timeout 60 s. Exit 0 or 3010 counts as success; 3010 is logged as "reboot required".

### BUG-001: identity check

`QueryElevationState(tasks, processElevated, userName, userSid, resolver)`:

- `taskInstalled` = the owner resolves to a SID equal to `userSid`;
- or, if resolution fails: owner equals `userName`, or owner equals `userSid`, or owner equals the part of `userName` after the last `\`. All compares ignore case.

Log lines of the sensor driver step (`SensorDriverInstall.cpp`, and the refusal of this amendment):

| Log line | When |
|---|---|
| `sensor driver: present <ver>` | The installed PawnIO is 2.2.0 or later. Nothing runs. |
| `sensor driver: installed <ver>` | The installer exited 0 or 3010, and the installed version reads back. |
| `sensor driver: reboot required` | The installer exited 3010. |
| `sensor driver: install failed <code>` | The installer exited with another code. The exit code of the helper does not change. |
| `sensor driver: install failed, unexpected error` | An unexpected error in the step. |
| `sensor driver: the install marker could not be written` | The installer succeeded and the marker write failed. |
| `sensor driver: installer refused, <reason>` | The SHA-256 or the signature check failed. Nothing runs and no marker is written. |

## State Transitions

Tier B source (per module handle):

```
Closed --plan bit on, token elevated, device opens, hash ok, load ok--> Open
Closed --plan bit on, any failure--> Unavailable(code)
Open --execute fails--> Unavailable(code)
Open|Unavailable --plan bit off or suspend_optional--> Closed (handle closed)
```

Elevated mode and driver:

```
Mode off --enable, PawnIO missing--> install --ok--> Mode on + driver present (+ marker when no PawnIO was installed before)
                                             --fail--> Mode on + driver_missing
Mode on --disable--> Mode off (driver kept; idle, manual start)
Vitalis uninstall --marker present--> PawnIO uninstalled
                  --no marker------> PawnIO kept
```
