# Contracts: Vitalis, a lightweight system monitor for Windows and macOS

Companion to [architecture.md](architecture.md). Everything here is version 1. Additive changes keep the version; anything else bumps it and needs an ADR.

> **Removed on 2026-12-06 by owner decision, nothing renumbered:** functions `vt_weather_request`, `vt_weather_response`, `vt_geocode_request` and `vt_geocode_response`; frame flag bit 1 (`VT_FRAME_WEATHER_DUE`) is reserved; the `vt_create` option `language` was removed. Old `settings.json` and `state.json` files that contain weather keys still load (unknown keys are preserved and ignored).

> **Removed on 2026-12-06 by owner decision, nothing renumbered (battery; Windows and macOS have a native battery indicator):** module `bat`, indicator `bat` (label `BAT`, its inverted thresholds 20 / 10), series `bat.charge`, the `bat` member of `capabilities.json` and of the default capabilities document, the `time_remaining` and `on_battery` panel values, and the battery `SourceSet` flag (bit 9 of the source set, reserved and never reused: the other source flags keep their bits). The reason `no_hardware` stays in use for other modules. Old `settings.json` files with a `bat` entry load and the entry is dropped; old `capabilities.json` files with a `bat` member load and the member is an unknown name; a `history.vtr` that lists `bat.charge` opens unchanged and the key is never written again.

## Data Models

### Metric catalog

Purpose: one stable vocabulary for indicators, series, units and states, shared by the core, both shells, the settings file and the history file.

**Modules** (`module` code): `cpu`, `gpu`, `mem`, `disk`, `net`, `tmp`. The battery module (`bat`) was removed by owner decision on 2026-12-06 (Windows and macOS have a native battery indicator).

**Indicators** (`indicator` id → tray label on Windows):

| Indicator id | Module | Label | Value | Default visible | Default thresholds (warn / crit) |
|---|---|---|---|---|---|
| `cpu` | cpu | `CPU` | total usage % | yes | 70 / 90 |
| `gpu` | gpu | `GPU` or `GPU0`…`GPU3` | usage % (busiest, or per GPU) | yes | 70 / 90 |
| `gtp` | gpu | `GTP` | temperature °C (hottest GPU) | no | 80 / 90 |
| `vram` | gpu | `VRAM` | video memory used % (busiest) | no | 70 / 90 |
| `mem` | mem | `MEM` | used % | yes | 70 / 90 |
| `disk:<slot>` | disk | `SSD` (system volume) or user label, up to 4 characters | occupied % | slot 0 yes | 70 / 90 |
| `net.down` | net | `DN` (the arrow is drawn by the shell) | received rate | yes | none |
| `net.up` | net | `UP` (the arrow is drawn by the shell) | sent rate | yes | none |
| `tmp` | tmp | `TMP` | hottest sensor °C | no | 80 / 95 |

The indicator `bat` was removed on 2026-12-06. A settings file that still lists it loads, and the entry is dropped like any unknown indicator id; the next write has no `bat` entry.

Network labels (Windows, from 2026-12-06): the label is `DN` or `UP` and the direction comes from the indicator id. The shell draws the arrow as a solid vector shape; the core never sends an arrow character. The reading's `unit_letter` (`K`, `M` or `G`, binary: KiB/s, MiB/s, GiB/s) is shown by the shell in the number row, glued to `tray_text` (for example `25K`, `181K`, `2M`). The label never carries the unit letter.

Fixed unit (`unit` of `net.down` and `net.up`, see the `settings.json` table): `auto`, the default, picks the unit from the rate as above. `kib` forces the letter `K` and the number of whole KiB/s; `mib` forces `M` and the number of whole MiB/s. The number is rounded to the nearest integer as in the automatic tray, so a fixed `M` shows `0` below half a MiB/s. When the rounded number is above 999, the tray would need a fourth digit, so that reading uses the automatic unit (its own letter and number) and no digit is cut. `tray_text` never holds more than three digits. The `long_text` and the panel details keep their own units.

> **Note of 2026-12-09 (ADR 0015):** `bit` is also a value of `unit` for `net.down` and `net.up`. It shows bit/s in decimal steps (`kbit/s`, `Mbit/s`, `Gbit/s`, `Tbit/s`). A fresh settings file writes `bit` for both, and an existing file keeps the unit it has. The `unit` row of the Indicator table has the same change. The text above is kept as written.

**Series** (history keys; one history ring per key): `cpu.user`, `cpu.system`, `gpu.<n>.usage`, `gpu.<n>.vram`, `gpu.<n>.temp`, `gpu.fps`, `mem.used`, `mem.app`, `mem.compressed` (macOS) or `mem.cached` (Windows), `mem.wired` (macOS) or `mem.commit` (Windows), `disk.<id>.used`, `disk.<id>.read`, `disk.<id>.write`, `net.rx`, `net.tx`, `net.latency`, `tmp.max`. The series `bat.charge` of the removed battery is no longer written; a `history.vtr` that still lists it keeps that key unused. `<n>` is the GPU slot 0 to 3; `<id>` is the stable volume id, the `volume_id` of the panel details.

> **Note of 2026-12-09:** the series list above covers the system monitor feature only. Section 2 of `specs/popup-history-storage/contracts.md` adds the keys of the popup row history, such as the clock keys, `mem.free`, `disk.<id>.temp` and `gpu.<n>.clock`. The text above is kept as written.

**Units** (`VtUnit`): `0 none`, `1 percent`, `2 bytes`, `3 bytes_per_s`, `4 celsius`, `5 hertz`, `6 watts`, `7 rpm`, `8 fps`, `9 milliseconds`, `10 seconds`.

**States** (`VtState`): `0 normal`, `1 warning`, `2 critical`, `3 unavailable`, `4 no_thresholds` (rates).

**Unavailable reasons** (`reason` code, mapped to strings by each shell): `no_hardware`, `no_sensor`, `needs_perf_log_users`, `unsupported_os`, `disk_disconnected`, `offline`, `not_configured` (update check without a repository), `driver_missing_field`, `needs_elevation` (code 9, the per-process network list without elevation; added 2026-12-06 as an additive value, ADR 0009). The C header declares the same codes as `VT_REASON_*`, and the header contract test checks them with the Rust values.

### settings.json

Purpose: every user choice. Owned and written only by the core; on Windows only `VitalisSettings.exe` calls the write path.

| Field | Type | Range / values | Default |
|---|---|---|---|
| `schema` | int | 1 | 1 |
| `update_interval_s` | int | 1 to 10 | 1 on Windows, 3 on macOS |
| `process_rows` | int | 1 to 50. Set in the macOS Settings window only. Windows ignores the stored value and lists four rows | 10 on every platform |
| `start_at_login` | bool | | true |
| `crisp_icon` | bool | Windows only | false |
| `gpu_tray_mode` | string | `busiest`, `per_gpu` | `busiest` |
| `indicators` | array of Indicator | order = display order | catalog defaults |
| `disks` | array of Disk | 0 to 8 entries | system volume in slot 0 |
| `latency` | object | `enabled` bool (false), `target` (`gateway` or a host name or IP, max 253 chars) | disabled, `gateway` |
| `fps` | object | `enabled` bool (false) | disabled |
| `first_run_hint_shown` | — | lives in `state.json`, not here | |

> **Note of 2026-12-09:** the `process_rows` default is per platform: 4 on Windows and 10 on macOS, as the code defines it (`DEFAULT_PROCESS_ROWS` in `settings.rs`). The default column above is kept as written. Its statement that Windows ignores the stored value does not match the Windows **Listed processes** setting (CHANGELOG 0.1.0) or the code, and it is kept as written too.

> **Note of 2026-12-09:** the `history_interval_s` member (background history interval of the popup row history) is not in the table above. Its range is 1 to 60 s, its default is 10 s, a value outside the range is clamped on load, and a `null` in an update resets it to the default. `specs/popup-history-storage/contracts.md`, section 5, has the details.

Indicator:

| Field | Type | Range / values |
|---|---|---|
| `id` | string | catalog id (`disk:0`…`disk:7`) |
| `visible` | bool | |
| `style_windows` | string | `number`, `bar`, `columns` |
| `style_macos` | string | `chart`, `read_write`, `columns`, `bars`, `ring`, `glyph`, `text` (subset allowed per module, validated) |
| `warn` | number or null | 0 to 100 (or °C for temperatures, 0 to 120); null for modules without thresholds |
| `crit` | number or null | same; `crit >= warn` |
| `alert_color` | bool | default true |
| `keep_history_hidden` | bool | default true for every indicator (owner decision, 2026-12-06): a hidden indicator keeps its history and is sampled for it; false makes a hidden indicator free |
| `unit` | string, optional | `auto` (the same as absent), `kib` or `mib`; only `net.down` and `net.up`. Absent means `auto`, and `auto` is never written. Any value on another indicator is refused with `not_supported`. Rules in "Network labels" |
| `scale_min_c` | int, optional | -20 to 100 (°C). Only `tmp` and `gtp` have it; any other indicator refuses it with `not_supported`. Absent means 0. The macOS shell sets it; on Windows the scale is fixed at 20 to 100 °C. Absent means 0. |
| `scale_max_c` | int, optional | 20 to 150 (°C). Only `tmp` and `gtp`. At least 20 °C above `scale_min_c`, with an absent bound counted as its default. Absent means 95. On Windows the scale is fixed at 20 to 100 °C. |

> **Note of 2026-12-09 (ADR 0015):** the `unit` row above also takes `bit` (bit/s), as the note under the Fixed unit paragraph of the Metric catalog says. The table is kept as written.

Disk:

| Field | Type | Notes |
|---|---|---|
| `slot` | int | 0 to 7, matches indicator `disk:<slot>` |
| `id` | string | Windows: volume GUID path (`\\?\Volume{…}\`), empty for the system volume (resolved at runtime); macOS: volume UUID |
| `label` | string | 1 to 4 characters shown on the tray; default `SSD` for the system volume, drive letter with colon otherwise |

Validation rules: unknown fields are ignored on read and preserved on write (forward compatibility, unlike telaviva-oled which treats them as corruption); out-of-range values are clamped on load; invalid JSON moves the file to `settings.json.corrupt` and loads defaults; a write is rejected with a typed error and leaves the file unchanged. A `unit` other than `auto`, `kib` or `mib` on a network indicator is refused with `invalid_value`; on load, an unknown or misplaced `unit` is dropped and the rate is automatic.

Reset a section: patch the member with `null`. A merge patch that sets a member to `null` removes it, so the member takes its default; the other members do not change. The settings window restores a section with one `vt_settings_update` call:

| Section | Patch | Result |
|---|---|---|
| Indicators | `{"indicators": null}` | the catalog list: default order, visibility, styles, thresholds, `keep_history_hidden` true |
| General | `{"update_interval_s": null, "start_at_login": null, "crisp_icon": null, "gpu_tray_mode": null}` | the four general members at their defaults |
| Disks | `{"disks": null}` | the system volume in slot 0 |
| Optional | `{"latency": null, "fps": null}` | both readings disabled, latency target `gateway` |
| About | none | About has no settings; the macOS automatic check switch is a shell preference and Restore defaults does not touch it |

A reset of `indicators` or `disks` also drops the `disk:<slot>` indicators whose disk is no longer listed (the default list has `disk:0`, which needs slot 0). No other patch drops anything. Unknown top-level members stay, and a `null` on an unknown member removes that member. Entries of the indicators list are replaced whole, so unknown members inside an indicator entry go with the list.

Example:

```json
{
  "schema": 1,
  "update_interval_s": 1,
  "start_at_login": true,
  "crisp_icon": false,
  "gpu_tray_mode": "busiest",
  "indicators": [
    {"id": "cpu", "visible": true, "style_windows": "number", "style_macos": "chart", "warn": 70, "crit": 90, "alert_color": true, "keep_history_hidden": true},
    {"id": "disk:0", "visible": true, "style_windows": "bar", "style_macos": "read_write", "warn": 70, "crit": 90, "alert_color": true, "keep_history_hidden": true}
  ],
  "disks": [{"slot": 0, "id": "", "label": "SSD"}],
  "latency": {"enabled": false, "target": "gateway"},  "fps": {"enabled": false}
}
```

### state.json

Purpose: small machine state that is not a user choice. Written only by the resident process, atomically, at most every 5 minutes and on pause and exit.

```json
{
  "schema": 1,
  "first_run_hint_shown": true,
  "net_today": {"local_date": "2026-12-05", "rx_bytes": 2576980377, "tx_bytes": 325058560},  "update_cache": {"checked_at_ms": 1796475900000, "latest": "0.1.0", "ok": true}
}
```

### capabilities.json (Windows)

Purpose: what the hardware offers, for the settings process. Written by the resident process at start and on GPU, disk or permission change.

```json
{
  "schema": 1,
  "written_at_ms": 1796475900000,
  "modules": {
    "cpu": {"available": true},
    "tmp": {"available": false, "reason": "no_sensor"}
  },
  "gpus": [
    {"slot": 0, "name": "AMD Radeon(TM) Graphics", "kind": "integrated", "fields": ["usage", "vram", "temp"]},
    {"slot": 1, "name": "NVIDIA GeForce RTX 4080 SUPER", "kind": "discrete", "fields": ["usage", "vram", "temp", "clock", "power", "fan"]}
  ],
  "volumes": [
    {"id": "\\\\?\\Volume{0b1c…}\\", "mount": "C:\\", "name": "Windows", "system": true, "total_bytes": 2000381014016, "connected": true}
  ],
  "fps": {"available": false, "reason": "needs_perf_log_users"}
}
```

On the settings role, `vt_capabilities` returns `VT_ERR_IO` with an empty buffer when no capabilities document exists yet, or when the file cannot be read or does not parse: callers treat that as unknown, never as unavailable.

### history.vtr

Purpose: persistent history, bounded size (architecture Decision 5). Little-endian.

| Part | Layout |
|---|---|
| Header (64 B) | magic `VTRH`, `u16 version = 1`, `u16 tier_count = 3`, `u32 series_count`, `u64 created_unix_s`, tier table: per tier `u32 step_s` (10, 60, 600), `u32 slots` (360, 1440, 1008), padding; `u32 crc32` of the header |
| Index | per series: `u16 key_len`, UTF-8 key, `u64 offset` of its block; followed by `u32 crc32`. Rewritten atomically (temp file + replace) only when a series is added |
| Series block | per tier, `slots` records of 12 B: `u32 stamp` (bucket start in Unix seconds / step, low 32 bits), `f32 avg`, `f32 max` |

Rules: slot index = `(bucket_start_s / step_s) % slots`; a record is valid only if `stamp` equals the expected value for that slot, so stale, torn or never-written records read as gaps; NaN `avg` marks an explicit gap (pause). A header with an unknown version or bad CRC moves the file to `history.vtr.corrupt` and starts a new one. Series not seen for 7 days are dropped when the index is next rewritten.

## API Contracts

### C ABI (`include/vitalis_core.h`)

All functions are `extern "C"`, never unwind across the boundary, and must be called from one thread per handle. Strings are UTF-8. Buffers returned by the core are released with `vt_buffer_free`.

```c
#define VT_CORE_ABI_VERSION 1u

typedef struct VtCore VtCore;
typedef struct VtBuffer { const uint8_t* data; size_t len; } VtBuffer;

typedef enum VtStatus {
  VT_OK = 0, VT_ERR_INVALID_ARGUMENT = 1, VT_ERR_INVALID_HANDLE = 2,
  VT_ERR_VALIDATION = 3, VT_ERR_IO = 4, VT_ERR_PANIC = 5, VT_ERR_UNSUPPORTED = 6
} VtStatus;

typedef enum VtActivity { VT_ACTIVE = 0, VT_PAUSED = 1 } VtActivity;

typedef struct VtReading {
  uint16_t slot;          /* index into the layout from vt_layout */
  uint8_t  state;         /* VtState */
  uint8_t  unit;          /* VtUnit */
  uint8_t  changed;       /* 1 if text, state or columns changed since the previous frame */
  uint8_t  unit_letter;   /* 'K','M','G' for network readings, shown with the number; 0 otherwise */
  uint8_t  reason;        /* unavailable reason code, 0 if available */
  uint8_t  reserved;
  float    value;         /* NaN when unavailable */
  float    level;         /* 0..1 for the bar style */
  float    columns[5];    /* last five samples, 0..1, oldest first */
  char     tray_text[8];  /* NUL-terminated number without the unit letter, e.g. "53", "100", "25" */
  char     long_text[20]; /* NUL-terminated, e.g. "14,4 GiB", "25 KiB/s" */
} VtReading;               /* 64 bytes, checked by the header contract test */

typedef struct VtFrame {
  uint32_t revision;
  uint32_t layout_revision; /* changes when vt_layout must be read again */
  uint32_t flags;           /* VT_FRAME_CAPABILITIES_CHANGED = 2, VT_FRAME_STATE_DIRTY = 4; bit 1 is reserved */
  uint32_t count;
  const VtReading* readings; /* valid until the next vt_tick or vt_destroy */
} VtFrame;

uint32_t  vt_abi_version(void);
const char* vt_core_version(void);                     /* static string */
VtStatus  vt_create(const char* options_json, VtCore** out);
void      vt_destroy(VtCore* core);                     /* flushes history and state */

VtStatus  vt_tick(VtCore* core, uint64_t mono_ms, int64_t wall_ms, int32_t utc_offset_min, const VtFrame** out);
VtStatus  vt_set_activity(VtCore* core, VtActivity activity);  /* PAUSED flushes and records a gap */
VtStatus  vt_set_panel(VtCore* core, const char* module_or_null);
VtStatus  vt_set_locale(VtCore* core, const char* decimal_sep, const char* group_sep);

VtStatus  vt_layout(VtCore* core, VtBuffer* out);              /* JSON */
VtStatus  vt_panel_details(VtCore* core, VtBuffer* out);       /* JSON for the open panel */
VtStatus  vt_history_query(VtCore* core, const char* series_csv, uint32_t range_s, uint32_t bars, VtBuffer* out); /* binary */
VtStatus  vt_capabilities(VtCore* core, VtBuffer* out);        /* JSON, same shape as capabilities.json */

VtStatus  vt_settings_get(VtCore* core, VtBuffer* out);        /* JSON */
VtStatus  vt_settings_update(VtCore* core, const char* patch_json, VtBuffer* out_error_or_null);
VtStatus  vt_settings_reload(VtCore* core);

VtStatus  vt_update_request(VtCore* core, VtBuffer* out_url); /* release check URL; empty while the build has no repository ("not configured") */
VtStatus  vt_update_evaluate(VtCore* core, uint16_t http_status, const uint8_t* body, size_t len, int64_t now_ms, VtBuffer* out_json);

VtStatus  vt_take_first_run_hint(VtCore* core, uint8_t* out_show); /* 1 once per install, then 0; persisted in state.json */
VtStatus  vt_diagnostics_drain(VtCore* core, VtBuffer* out);   /* JSON lines */
void      vt_buffer_free(VtBuffer* buffer);
```

`vt_create` options:

```json
{"data_dir": "C:\\Users\\me\\AppData\\Local\\Vitalis", "role": "resident", "decimal_sep": ",", "group_sep": ".", "os": "windows"}
```

`role` is `resident` (samples, owns history and state) or `settings` (settings and capabilities reading only; `vt_tick` returns `VT_ERR_UNSUPPORTED`).

`vt_layout` response:

```json
{"layout_revision": 7, "slots": [
  {"slot": 0, "indicator": "cpu", "label": "CPU", "style": "number", "module": "cpu", "alert_color": true},
  {"slot": 1, "indicator": "gpu", "label": "GPU", "style": "number", "module": "gpu", "gpu_slot": 1, "alert_color": true}
]}
```

`vt_panel_details` response (CPU example; other modules use the same envelope with their own `numbers` keys):

```json
{"module": "cpu", "hero": {"value": 53, "unit": 1, "text": "53%", "state": 0},
 "subtitle": [{"key": "frequency", "text": "3,82 GHz"}, {"key": "temperature", "text": "79°"}],
 "numbers": [{"key": "user", "text": "16%"}, {"key": "system", "text": "37%"}, {"key": "efficiency_cores", "text": "58%"}, {"key": "performance_cores", "text": "51%"}],
 "processes": [{"name": "Navegador", "value": 17.7, "text": "17,7%"}]}
```

Additive fields of version 1 (no other key changes):

- Every module panel, `hero`: `warn` and `crit` are the warning and critical thresholds of the hero's indicator, in the unit of `hero.value` (percent for the usage modules, degrees Celsius for the temperature). They are the thresholds that give `hero.state`: the entry of the indicator in settings, or the catalog defaults when the settings hold none. They are present only while `hero.value` is a number and the indicator has thresholds, so the network rate heroes and unavailable heroes have neither key. Example: `{"value": 53, "unit": 1, "text": "53%", "state": 1, "warn": 50, "crit": 60}`.
- Disk panel, top level: `free_total_bytes` is the sum of the free bytes of the listed disks whose volume is connected and reports its free space. It is left out when no listed disk has a known free space, and when the disk list is not sent. `free_total_partial` is `true` when a listed disk has no known free space and so is not in the sum; it is absent otherwise. Example: `"free_total_bytes": 64424509440, "free_total_partial": true`.
- Disk panel, each entry of `disks`: `volume_id` is the id of the history series of that disk (`disk.<volume_id>.used`, `.read` and `.write`). For the system disk, whose `id` in settings is the empty string, it is the real volume id. The key is omitted when no volume matches the setting.
- Disk panel, each entry of `disks`: `health` is the health code of the disk the volume lives on, `1` verified or `2` failing, and `health_pct_used` is the percentage of the rated endurance the disk reports as used, an integer from 0 to 100. Both come from the `DISK_HEALTH` source, which the planner requests only while the Disk panel is open (macOS only, ADR 0013). `health` is left out when the disk reports none (an external drive without the NVMe SMART plug-in, a network volume, a disk image, Windows), when the volume is disconnected or has no known physical disk, and when the source cannot be read. Code `0` (unknown) is never sent. `health_pct_used` is left out when the disk reports no percentage, never sent as zero.
- GPU panel, top level: `fps_reason` is the reason code as an integer from 1 to 8 (1 `no_hardware`, 2 `no_sensor`, 3 `needs_perf_log_users`, 4 `unsupported_os`, 5 `disk_disconnected`, 6 `offline`, 7 `not_configured`, 8 `driver_missing_field`). It is present only while the frame-rate option is on and the latest frame-rate reading is unavailable; then `numbers` has no `fps` entry.
- CPU panel, top level: `cores` lists one ring per logical processor in processor-number order, each as `{"usage": <percent from 0 to 100, one decimal>, "class": "super" | "performance" | "efficiency"}`. `core_groups` holds the mean usage of each class that has cores, as `{"super": <percent>, "performance": <percent>, "efficiency": <percent>}`; a class without cores has no key, so a processor with one class has only that key (`performance` on Windows). Both come from the `CPU_CORES` source, which the planner requests only while the CPU panel is open. Until the first tick with the panel open has run, both keys are absent. The first reading after the panel opens is a gap: `cores` is an empty list and `core_groups` is `{}`. When the per-processor reading is unavailable, `cores` and `core_groups` are absent and `cores_reason` is the reason code as an integer from 1 to 8, as in `fps_reason`. On Windows the class of a processor comes from the efficiency class of its core: the highest class value of the machine is `performance` and every lower value is `efficiency`; a machine with one class has only `performance`. Windows never sends `super`. On macOS the class comes from the kernel's name of the performance level of the processor (`hw.perflevelN.name`: `Super`, `Performance` or `Efficiency`), never from its position.
- CPU panel, top level: `model` is the processor name, for example `AMD Ryzen 7 9800X3D`. It is hardware data, not localized text, and the core does not truncate it. The sensor removes the trademark marks (`(R)`, `(TM)`), the trailing core count and words (`8-Core`, `Processor`, `CPU`) and an Intel-style ` @ 3.60GHz` suffix, then trims the name. It is read once, the first time the CPU panel asks, and kept for the life of the sampler. It is absent while the CPU panel is closed, and absent when the name is unreadable or empty (no placeholder text).
- macOS (built in phase M1; the Activity Monitor comparison is Pass): the equivalent of `CPU_CORES` is `host_processor_info` per CPU plus the `hw.perflevelN.name` and `hw.perflevelN.logicalcpu` sysctls. The class of each level is the kernel's name for it: `Super` gives `super`, `Performance` gives `performance` and `Efficiency` gives `efficiency`. The processors of the lowest level come first in the index order, then the next level up. Expected level names by chip, not checked on each chip: M1 to M4 `Performance` and `Efficiency`; M5 base `Super` and `Efficiency`; M5 Pro, Max and Ultra `Super` and `Performance`; M6 `Super`, `Performance` and `Efficiency`. The index order was checked with `ioreg` on an M5 Pro only, which has two levels; for three levels, as on M6, it is an assumption.
- Memory panel, top level: `hardware` describes the installed memory from the SMBIOS table (`GetSystemFirmwareTable('RSMB')`, which needs no elevation and no driver). The source `MEMORY_INFO` is requested only while the Memory panel is open, and the table is read once, the first time it is requested, and kept for the life of the sampler. `hardware` holds `modules`, the number of installed modules. It also holds, when known: `installed_bytes`, the sum of the module sizes in bytes (omitted when no module reports its size; the shell then shows the total memory it already has); `type`, the memory type as `DDR2`, `DDR3`, `DDR4`, `DDR5`, `LPDDR2`, `LPDDR3`, `LPDDR4` or `LPDDR5` (omitted for any other SMBIOS type); and `speed_mts`, an integer in mega-transfers per second. `speed_mts` is the configured speed (SMBIOS Configured Memory Speed) when a module reports one, the most common value among the modules with ties going to the lower speed; without any configured speed it is the nominal speed. When the table cannot be read or lists no installed module, `hardware` is absent and `hardware_reason` holds the reason code as an integer from 1 to 8, as in `fps_reason`. CAS latency (CL) is not reported: it is stored in the module's SPD, and reading the SPD needs a kernel driver, which Vitalis never installs (FR-032). A value the platform does not give is left out, never guessed.
- Memory panel, top level: `total_bytes` is the physical memory total of the memory reading of this tick, the same reading as the hero, as a number of bytes (for example `17179869184`). It is left out while the memory reading is unavailable or reports zero.
- Network panel, top level: `processes` is the list of the processes that use the network, at most four on Windows and at most `process_rows` (1 to 50, default 10) on macOS, most first. Each entry has the row shape of the other panels (`name`, `value` = download plus upload bytes per second, `text` = that total) and `down_text` and `up_text` for the two directions. The list comes from the `NET_PROCESSES` source, which the planner requests only while the Network panel is open, and which on Windows reads only in an elevated process (ADR 0009 and ADR 0010); on macOS it reads without elevation (ADR 0007). The first reading after the panel opens is a gap: `processes` is `[]`. Ties are ordered by total, then by name without case, then by process ID. Without elevation the source reports `needs_elevation` (reason code 9): the `processes` key is then absent, `processes_reason` holds the code as an integer, and the shell hides the list. Any other unavailable reason is sent in the same way. Example row: `{"name": "Navegador", "value": 3145728.0, "text": "3 MiB/s", "down_text": "2 MiB/s", "up_text": "1 MiB/s"}`.

`vt_history_query` binary response, little-endian. Fixed header: `u32 bars`, `u32 series`, `i64 start_wall_ms`, `u32 step_ms`, `u32 reserved`. Then all series blocks, one after another, in series order: each series block is `bars` pairs of `f32 avg`, `f32 max` (NaN = gap). Then one `f32 period_peak` per series, in series order, after the last series block.

Errors: `vt_settings_update` returns `VT_ERR_VALIDATION` and, when `out_error_or_null` is given, `{"field": "indicators[2].warn", "code": "out_of_range", "min": 0, "max": 100}`.

## Integration Contracts

### Resident ↔ settings process (Windows)

| Signal | Sender → receiver | Meaning |
|---|---|---|
| `RegisterWindowMessage(L"Vitalis.SettingsChanged")` | settings → resident message window (class `Vitalis.Resident`) | settings.json was written; reload |
| `RegisterWindowMessage(L"Vitalis.CapabilitiesChanged")` | resident → `PostMessage(HWND_BROADCAST)`, handled by the settings window's subclass procedure (a WinUI 3 window has no class name to target) | capabilities.json was rewritten; sent only on hardware or permission change |
| `RegisterWindowMessage(L"Vitalis.OpenSettings")` | second `Vitalis.exe` start → resident | open or focus Settings (optional `wParam` page index) |
| Named mutex `Local\Vitalis.Resident`, `Local\Vitalis.Settings` | both | single instance |

Command line: `VitalisSettings.exe [--page general|indicators|disks|optional|about]`.

### GitHub releases (update check)

- Request: `GET https://api.github.com/repos/<owner>/<repo>/releases/latest` with a generic `User-Agent: Vitalis/<version>`, only when About opens or on "Check now". `<owner>/<repo>` is a build constant; until it is set, About shows "not configured" and no request is made. On macOS it also runs automatically, at most every 6 hours (ADR 0006 amendment, 2026-12-08).
- Success: `tag_name` `vX.Y.Z` or `vX.Y.Z.W` compared with the running version.
- Cache (dated note 2026-12-07, owner decision): the update check is user-initiated and the core keeps no cache window; every check the user starts is sent (`crates/vitalis-core/src/net/update.rs`). The outcome is stored as `update_cache` in `state.json` for display only. The earlier rule of a 6 h cache on success and a 30 s cache on failure (telaviva-oled behavior) no longer applies. Dated note 2026-12-08, owner decision: on macOS the automatic check is on by default and can be turned off in About; it never installs.

### ICMP latency

- Windows `IcmpSendEcho2` (no administrator rights), macOS `socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP)`; 32-byte payload, 1 s timeout, one probe every 10 s while enabled (the backoff below applies while probes fail). Target `gateway` resolves to the next hop of the default route on each change of network.
- Result: milliseconds, or "—" with reason `offline` after 3 consecutive timeouts.
- Backoff: after one or two failed probes in a row, the next probe follows 10 s later. From the third failed probe on, that wait doubles with each further failure: 20 s after the third, 40 s after the fourth, and 60 s (the cap) from the fifth on. One successful probe returns the wait to 10 s. A failed host-name lookup counts as a failed probe.
- Host names (ADR 0006, amendment of 2026-12-06): a host name is resolved with `GetAddrInfoW` using an IPv4-only hint. The address is kept for 5 minutes (`DNS_TTL`), and a failed lookup is not kept. The gateway and an IPv4 literal are not looked up.
- IPv6 (outcome as built, 2026-12-07): the settings check accepts a latency target with colons (`crates/vitalis-core/src/settings.rs`, `is_valid_target`), and the Platform settings page accepts an IPv6 literal (`native/windows/Platform/OptionalPageModel.cpp`). The probe is IPv4 only: it rejects an IPv6 literal and reads `not_configured` (`crates/vitalis-sensors/src/windows/latency.rs`). Whether settings should reject IPv6 literals is an open owner decision.

## State Transitions

**Process activity**

```
ACTIVE --session lock | display off | suspend--> PAUSED   (timer stopped, history and state flushed, gap recorded)
PAUSED --unlock and display on | resume--> ACTIVE          (timer restarted, no catch-up)
ACTIVE --quit--> STOPPED                                    (flush, icons removed)
```

**Panel**

```
CLOSED --NIN_SELECT | NIN_KEYSELECT (click, tap, Enter or Space)--> OPEN(slot)   (window activated, vt_set_panel(module), EcoQoS off, panel sources on)
OPEN --NIN_SELECT | NIN_KEYSELECT on another indicator--> OPEN(other slot)   (window switched and activated, vt_set_panel(other module))
OPEN --window deactivated (click outside) | Esc | NIN_SELECT on the same indicator--> CLOSED   (window destroyed, vt_set_panel(NULL), EcoQoS on)
CLOSED --NIN_SELECT on the indicator that a deactivation closed, within 300 ms--> CLOSED   (the click that closed the panel; no reopen)
```

Hover (NIN_POPUPOPEN, NIN_POPUPCLOSE) changes no state: the system tooltip shows the value (NIF_SHOWTIP). The panel never closes on a timer or on the pointer's movement. In practice a click on another indicator first deactivates the open panel (CLOSED), and then opens the panel of the other indicator.

**Module availability**

```
UNKNOWN --first probe ok--> AVAILABLE
UNKNOWN --probe fails--> UNAVAILABLE(reason)
AVAILABLE --device removed (GPU, disk)--> UNAVAILABLE(no_hardware | disk_disconnected)
UNAVAILABLE --device arrives | permission granted--> AVAILABLE   (capabilities.json rewritten)
```

**Optional reading (frame rate, latency)**

```
OFF --enabled in Settings--> STARTING --resources acquired--> RUNNING
STARTING --permission missing--> UNAVAILABLE(reason)
RUNNING --3 failures--> DEGRADED("—", backoff) --success--> RUNNING
any --disabled in Settings, or no longer requested by the tick plan--> OFF
```

Release on OFF. Latency: the worker is released shortly after the probe is disabled. It ends by itself after at most one echo or one DNS lookup in flight, and the tick thread never waits for it. Frame rate: the ETW session is stopped and its consumer thread is joined before the disable call returns, and while it runs the value is the busiest process that shares the foreground app's image file name (helper processes included), refreshed at most once a second and never a sum of processes.

**Per-process network list (`NET_PROCESSES`, ADR 0009).** The ETW session `Vitalis-NET` (provider `Microsoft-Windows-Kernel-Network`, keywords IPv4 `0x10` and IPv6 `0x20`, level Informational) and its consumer thread exist only while the Network panel is open in an elevated process. Closing the panel stops the session and joins the thread, as the frame-rate session does. Without elevation nothing starts and the reason is `needs_elevation`. Observed, not yet a validation record: an elevated probe run by the owner on 2026-12-06, Windows 11 build 26300, showed that the send and receive events (IDs 10, 26, 42, 58 and 11, 27, 43, 59) carry the `PID`, `size`, `daddr` and `saddr` properties, and that `PID` is the owner, not the event header process. Not yet run: the whole sampler in an elevated process. The owner's self-check, after `cargo build -p vitalis-sensors --example net_probe --locked`, in an elevated PowerShell: `target\debug\examples\net_probe.exe --sampler --seconds 8`. It prints the list each second, the event counts by ID and the decoded fields, and it stops only its own session.

**Indicator state**

```
NORMAL --value >= warn--> WARNING --value >= crit--> CRITICAL
any --source unavailable--> UNAVAILABLE
```
