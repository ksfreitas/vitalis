# Public API

## Purpose

This page is the consumer reference for the C ABI of `vitalis-core`, which the Windows shell calls and the macOS shell calls through `CoreBridge` (`native/macos/Vitalis/CoreBridge.swift`). The header is [`include/vitalis_core.h`](include/vitalis_core.h). The header is the source of truth: this page describes it, and where the header is silent it says what the Rust code does. The contract behind the ABI is in [`specs/archived/vitalis-system-monitor/contracts.md`](specs/archived/vitalis-system-monitor/contracts.md), and the JSON formats are defined there, not here.

The header contract test, [`crates/vitalis-core/tests/header_contract.rs`](crates/vitalis-core/tests/header_contract.rs), checks the names, prototypes, constants, struct layouts and status values of the header against the Rust exports. Any change to the header or to `ffi.rs` must keep that test passing.

## ABI version

- `VT_CORE_ABI_VERSION` is `1` in the header. `vt_abi_version()` returns the same value from the library.
- A shell compares the two at start-up, before it uses any other call.
- Additive changes keep version 1. Any other change bumps the version and needs an ADR (see `contracts.md`).
- `vt_core_version()` returns the crate version as a static string. It is for diagnostics only; use the ABI version to check compatibility.

## Status codes

Every function that returns `VtStatus` returns one of these values. `ffi.rs` maps each core error to one code.

| Code | Value | When it is returned |
|---|---|---|
| `VT_OK` | 0 | The call succeeded. |
| `VT_ERR_INVALID_ARGUMENT` | 1 | A required pointer is NULL. A text is not UTF-8, is longer than its limit or is empty where it must not be. A module code or an activity value is unknown. A series list is empty or names more than 64 series. `range_s` is 0. The options object is malformed, misses a key or has an unknown key. The running version of an update answer cannot be parsed, or its body is longer than 1 MiB. |
| `VT_ERR_INVALID_HANDLE` | 2 | The pointer is not a live handle from `vt_create`. The pointer is not read. |
| `VT_ERR_VALIDATION` | 3 | `vt_settings_update` rejected the patch. The error object is in `out_error_or_null` when that pointer is not NULL. |
| `VT_ERR_IO` | 4 | A file the call needs cannot be written, or `settings.json` cannot be read (`vt_settings_update`, which then writes nothing until `vt_settings_reload` reads the file). `vt_history_query` returns it when the history file is not open or cannot be read. On the settings role, `vt_capabilities` returns it when `capabilities.json` is missing, unreadable or invalid. |
| `VT_ERR_PANIC` | 5 | A panic was caught inside the core. It did not unwind into the caller. |
| `VT_ERR_UNSUPPORTED` | 6 | `vt_tick` and `vt_history_query` on the settings role. `vt_create` for the resident role on a target that has no sampler. Windows and macOS have one; the other targets return this code for the resident role. |

Limits enforced by `ffi.rs`:

| Input | Limit |
|---|---|
| Options JSON of `vt_create` | 64 KiB |
| Text arguments: patch, series list, module code, separators | 64 KiB each |
| HTTP body of `vt_update_evaluate` | 1 MiB |
| Series names in one `vt_history_query` | 64 names |
| `settings.json` after a patch | 256 KiB. A larger result is `VT_ERR_VALIDATION` (`too_long`, field `settings`) and nothing is written. |

A text longer than its limit is `VT_ERR_INVALID_ARGUMENT`. The scan of a text never reads past its limit.

## Reason codes

`VtReading.reason` holds one of these values. It is `VT_REASON_NONE` (0) when the reading is available. The shells map the codes to their own words. The English strings in the Windows app are shown for reference.

| Code | Value | English string of the Windows app |
|---|---|---|
| `VT_REASON_NONE` | 0 | (available) |
| `VT_REASON_NO_HARDWARE` | 1 | Hardware not found |
| `VT_REASON_NO_SENSOR` | 2 | Sensor not available |
| `VT_REASON_NEEDS_PERF_LOG_USERS` | 3 | Requires the Performance Log Users group |
| `VT_REASON_UNSUPPORTED_OS` | 4 | Operating system not supported |
| `VT_REASON_DISK_DISCONNECTED` | 5 | Disk disconnected |
| `VT_REASON_OFFLINE` | 6 | Offline |
| `VT_REASON_NOT_CONFIGURED` | 7 | Target not configured |
| `VT_REASON_DRIVER_MISSING_FIELD` | 8 | Driver does not report this value |
| `VT_REASON_NEEDS_ELEVATION` | 9 | The Windows app shows **Requires the elevated mode**. The Temperature panel uses it for the processor temperature when the elevated mode is needed (see `vt_panel_details`). The network panel uses it in `processes_reason` (see `vt_panel_details`) and hides its process card. |

## Enumerations

`VtActivity`:

| Name | Value | Meaning |
|---|---|---|
| `VT_ACTIVE` | 0 | Sampling runs. |
| `VT_PAUSED` | 1 | Sampling stops, history is flushed and a gap is recorded. |

`VtState` (`VtReading.state`):

| Name | Value | Meaning |
|---|---|---|
| `VT_STATE_NORMAL` | 0 | Below the warning threshold. |
| `VT_STATE_WARNING` | 1 | At or above the warning threshold. |
| `VT_STATE_CRITICAL` | 2 | At or above the critical threshold. |
| `VT_STATE_UNAVAILABLE` | 3 | The reading is not available; `reason` says why. |
| `VT_STATE_NO_THRESHOLDS` | 4 | The indicator has no thresholds. Used for the network rates. |

`VtUnit` (`VtReading.unit`, and the unit of the panel hero value):

| Name | Value | Name | Value |
|---|---|---|---|
| `VT_UNIT_NONE` | 0 | `VT_UNIT_RPM` | 7 |
| `VT_UNIT_PERCENT` | 1 | `VT_UNIT_FPS` | 8 |
| `VT_UNIT_BYTES` | 2 | `VT_UNIT_MILLISECONDS` | 9 |
| `VT_UNIT_BYTES_PER_S` | 3 | `VT_UNIT_SECONDS` | 10 |
| `VT_UNIT_CELSIUS` | 4 | | |
| `VT_UNIT_HERTZ` | 5 | | |
| `VT_UNIT_WATTS` | 6 | | |

## Structs

### `VtCore`

An opaque handle. The caller receives a pointer from `vt_create` and releases it with `vt_destroy`. The header declares it as an incomplete type.

### `VtBuffer`

```c
typedef struct VtBuffer { const uint8_t* data; size_t len; } VtBuffer;
```

On a 64-bit build the struct is 16 bytes: `data` at offset 0 and `len` at offset 8. A call that writes a buffer clears it first. On failure the buffer stays empty (`data` NULL, `len` 0). Release every buffer the core wrote with `vt_buffer_free`; see [Buffers](#buffers).

### `VtReading`

```c
typedef struct VtReading { ... } VtReading;   /* 64 bytes */
```

One reading of the layout. The header asserts that it is 64 bytes, and the contract test checks each offset.

| Offset | Size | Field | Type | Meaning |
|---|---|---|---|---|
| 0 | 2 | `slot` | `uint16_t` | Index into the layout from `vt_layout`. |
| 2 | 1 | `state` | `uint8_t` | `VtState`. |
| 3 | 1 | `unit` | `uint8_t` | `VtUnit`. |
| 4 | 1 | `changed` | `uint8_t` | 1 when the text, the state or the columns changed since the previous frame. |
| 5 | 1 | `unit_letter` | `uint8_t` | `K`, `M` or `G` for the network rates in bytes, `k`, `m`, `g` or `t` for the network rates in bit/s, shown with the number. 0 otherwise. |
| 6 | 1 | `reason` | `uint8_t` | `VtReason`. 0 when the reading is available. |
| 7 | 1 | `reserved` | `uint8_t` | 0. |
| 8 | 4 | `value` | `float` | The value in `unit`. NaN when unavailable. |
| 12 | 4 | `level` | `float` | 0 to 1, for the bar style. |
| 16 | 20 | `columns` | `float[5]` | The last five samples, 0 to 1, oldest first. |
| 36 | 8 | `tray_text` | `char[8]` | NUL-terminated number without the unit letter, for example `53`. |
| 44 | 20 | `long_text` | `char[20]` | NUL-terminated text with the unit, for example `14,4 GiB`. 19 bytes at most: a longer text is cut at a character boundary, so a multi-byte character is never split (`crates/vitalis-core/src/format.rs`, `copy_to_fixed`). |

The number format follows `vt_set_locale`.

### `VtFrame`

```c
typedef struct VtFrame {
  uint32_t revision;
  uint32_t layout_revision;
  uint32_t flags;
  uint32_t count;
  const VtReading* readings;
} VtFrame;
```

| Offset | Field | Meaning |
|---|---|---|
| 0 | `revision` | Increases with each tick. |
| 4 | `layout_revision` | Changes when the layout must be read again with `vt_layout`. |
| 8 | `flags` | Bits, listed below. |
| 12 | `count` | Number of readings in `readings`. |
| 16 | `readings` | Pointer to `count` readings. Valid until the next `vt_tick` or `vt_destroy` on the same handle. |

The struct is 24 bytes on a 64-bit build and 20 bytes on a 32-bit build. The `readings` pointer is at offset 16 on both.

`flags`:

| Value | Name | Meaning |
|---|---|---|
| 1 (0x01) | (reserved) | Reserved, and the core never sets it: `flags` keeps only the values 2 and 4. The header calls it "bit 1"; it was the flag of the removed weather reading. |
| 2 | `VT_FRAME_CAPABILITIES_CHANGED` | `capabilities.json` was rewritten. Read `vt_capabilities`. |
| 4 | `VT_FRAME_STATE_DIRTY` | The state has changes that are not written yet. |

## Conventions

### Threading

- One thread per handle. A shell calls a given handle from one thread only. Calls on the same handle never overlap across threads. This includes `vt_destroy`.
- Handles are not shared between threads. A shell may create handles on several threads, because the registry of live handles is protected by a mutex.
- The core records the thread that created a handle. Debug builds assert, in the core's methods, that calls run on that thread, and a failed assertion is reported as `VT_ERR_PANIC`. Release builds do not check it, so the rule is the shell's responsibility.
- The core starts no thread of its own. The optional readings, latency and frame rate, each run a worker thread only while they are enabled. The per-process network list runs its ETW consumer thread only while the Network panel is open and the process is elevated (ADR 0009; `crates/vitalis-sensors/src/windows/net_processes.rs:644-646`). On macOS the same list reads the private NetworkStatistics framework through a dispatch queue that exists only while the Network panel is open and needs no elevation (ADR 0007, amendment of 2026-12-07); it reports `VT_REASON_UNSUPPORTED_OS` in `processes_reason` when the framework is not available.

### Unwinding

Every export is `extern "C"` and runs inside a panic guard. A panic is reported as `VT_ERR_PANIC`. It never unwinds into the caller.

### Strings

- All strings are UTF-8.
- Input strings are NUL-terminated. A NULL pointer is `VT_ERR_INVALID_ARGUMENT`, except for `vt_set_panel`, where NULL closes the panel.
- Byte buffers passed in (`vt_update_evaluate`) carry an explicit length.
- `vt_core_version()` returns a static string. Do not free it.

### Handles

- `vt_create` returns a handle that the caller owns. `vt_destroy` releases it and flushes history and state.
- A pointer that is not a live handle is `VT_ERR_INVALID_HANDLE`, and the pointer is not read. A second `vt_destroy` on the same pointer does nothing, as long as the address has not been reused by a new handle.
- After `vt_destroy`, the handle, every frame from it and every pointer into its frames are invalid.

### Frames

- `vt_tick` writes a pointer to a frame in `*out`. The frame and its readings are owned by the core.
- They stay valid until the next `vt_tick` or `vt_destroy` on the same handle. Copy what you need before then.

### Buffers

- A `VtBuffer` written by the core is owned by the caller. Release it exactly once with `vt_buffer_free`. Do not read its data after it is freed.
- Call `vt_buffer_free` on every buffer a successful call wrote, including a buffer with `len` 0. A buffer that a failed call left empty is safe to pass to `vt_buffer_free` as well; the call does nothing.
- `vt_buffer_free` clears the struct, so a second call on the same struct does nothing.

### Output parameters

The output buffers, and the output pointers of `vt_create` and `vt_tick`, are cleared when the call starts. A call that fails leaves them empty or NULL. The byte written by `vt_take_first_run_hint` is set only on success.

## Versioning

- The ABI version is `VT_CORE_ABI_VERSION`, currently 1, and `vt_abi_version()` returns it.
- The JSON documents carry their own `schema` field in `settings.json` and `state.json`. The schema is 1.
- Additive changes keep version 1. Any other change, such as a changed struct, status value or function signature, bumps the version and needs an ADR (see `contracts.md`).

## Lifecycle

A shell uses the handle in this order:

1. Check `vt_abi_version()` against the header.
2. Call `vt_create` with the options JSON. The resident role samples and owns history and state. The settings role reads settings and capabilities only.
3. Call `vt_layout` and keep the layout. Read it again when `layout_revision` changes.
4. On a timer, call `vt_tick` with the monotonic clock, the wall clock and the UTC offset in minutes. Read the frame.
5. Call `vt_set_panel` when a panel opens or closes, and `vt_set_activity` when the session locks, the display turns off or the system sleeps.
6. Call `vt_destroy` on the same thread when the shell exits. It flushes history and state.

A settings process uses steps 1, 2, 6 and the settings calls. It does not call `vt_tick`.

`VT_FRAME_CAPABILITIES_CHANGED` and `VT_FRAME_STATE_DIRTY` are described in the `VtFrame` flags above.

## Functions

The header declares 20 exported functions. They are listed here in the order of the header, grouped by use.

### `vt_abi_version`

```c
uint32_t vt_abi_version(void);
```

Returns the ABI version of the library (1). It never fails and needs no handle.

### `vt_core_version`

```c
const char* vt_core_version(void);
```

Returns the crate version as a static NUL-terminated UTF-8 string. Do not free it.

### `vt_create`

```c
VtStatus vt_create(const char* options_json, VtCore** out);
```

Creates a handle and writes it to `*out`. `*out` is NULL until the call succeeds. The options are a JSON object with five required keys and one optional key. Unknown keys are refused:

```json
{"data_dir": "C:\\Users\\me\\AppData\\Local\\Vitalis", "role": "resident",
 "decimal_sep": ",", "group_sep": ".", "os": "windows"}
```

The Windows shell sends `"os": "windows"` and also `taskbar_supported`, `false` below build 22000. The macOS shell sends the five required keys with `"os": "macos"` and a `data_dir` under `~/Library/Application Support/Vitalis`.

| Key | Values | Meaning |
|---|---|---|
| `data_dir` | an absolute folder path | Where `settings.json`, `state.json`, `history.vtr`, `capabilities.json` and the log are kept. Must not be empty. |
| `role` | `resident`, `settings` | `resident` samples, owns history and state, and needs a sampler. `settings` reads settings and capabilities only. |
| `decimal_sep` | non-empty text | Decimal separator of the formatted numbers. |
| `group_sep` | non-empty text | Group separator of the formatted numbers. |
| `os` | `windows`, `macos` | Platform the shell runs on. |
| `taskbar_supported` | `true`, `false` (optional, default `true`) | Whether the system has the Windows taskbar mode. With `false` on `windows`, the layout keeps the tray chart styles. |

Returns `VT_ERR_INVALID_ARGUMENT` for a NULL pointer, an options object that does not parse, a missing required or unknown key, or an empty `data_dir` or separator. Returns `VT_ERR_UNSUPPORTED` for the resident role in a build without a sampler for its platform. The sampler is chosen by the build, not by `os`.

### `vt_destroy`

```c
void vt_destroy(VtCore* core);
```

Releases the handle and flushes history and state. NULL and a pointer that is not live are ignored. Call it on the owner thread.

### `vt_tick`

```c
VtStatus vt_tick(VtCore* core, uint64_t mono_ms, int64_t wall_ms, int32_t utc_offset_min, const VtFrame** out);
```

Samples once and writes the frame to `*out`. `*out` is NULL until the call succeeds.

- `mono_ms`: the shell's monotonic clock in milliseconds. Calls must come in clock order. A clock that goes back is treated as a reset.
- `wall_ms`: Unix time in milliseconds.
- `utc_offset_min`: the local UTC offset in minutes, used for "today" and the day totals.

The planner samples only what the visible indicators, the open panel and the enabled optional readings need. Hidden indicators are not sampled unless their history is kept. Returns `VT_ERR_UNSUPPORTED` on the settings role. The frame stays valid until the next tick or `vt_destroy` (see [Frames](#frames)).

While `VT_PAUSED` (see `vt_set_activity`), the call returns `VT_OK` with the last frame and samples nothing. Before the first frame, `readings` is NULL and `count` is 0. A paused tick before the first frame returns that empty frame; a paused tick after a frame returns the last frame, with its readings.

### `vt_set_activity`

```c
VtStatus vt_set_activity(VtCore* core, VtActivity activity);
```

Sets `VT_ACTIVE` or `VT_PAUSED`. Any other value is `VT_ERR_INVALID_ARGUMENT`. `VT_PAUSED` flushes history and records a gap, so the paused time is shown as a gap and not interpolated. Returning to `VT_ACTIVE` does not replay the missed time; the next tick samples the present.

### `vt_set_panel`

```c
VtStatus vt_set_panel(VtCore* core, const char* module_or_null);
```

Sets the open panel to a module code: `cpu`, `gpu`, `mem`, `disk`, `net` or `tmp`. NULL closes the panel. An unknown code is `VT_ERR_INVALID_ARGUMENT`, and the open panel does not change. While a panel is open, its own sources and its process list are sampled. The open CPU panel adds the uptime source, which is read once per refresh and kept in no history. The open Network panel adds the link source, which is read only while that panel is open.

### `vt_set_locale`

```c
VtStatus vt_set_locale(VtCore* core, const char* decimal_sep, const char* group_sep);
```

Sets the decimal and group separators used by the formatted text (`long_text` and the JSON texts). Both must be non-empty. The initial values come from `vt_create`.

### `vt_layout`

```c
VtStatus vt_layout(VtCore* core, VtBuffer* out);
```

Writes the tray layout as JSON to `*out`. Free it with `vt_buffer_free`. The shape is in `contracts.md` ("`vt_layout` response"). Each slot names an indicator, its label, its style and its module. `slot` in `VtReading` indexes this list.

A disk slot also has the optional member `disk_id`, the id of the volume that it shows. The history series of that volume are `disk.<disk_id>.used`, `disk.<disk_id>.read` and `disk.<disk_id>.write`. The id is the probe's id of the volume that the disk setting names (the system volume for an empty setting id), or the setting's own id when the probe does not list that volume. Only disk slots have `disk_id`. The ABI structs do not change, because the layout is JSON.

The `style` of a slot depends on the OS and on `display_mode`. On macOS it is always the slot's `style_macos`. On Windows with `display_mode` `"taskbar"` it is also `style_macos`, and with `"tray"` it is `style_windows`. On macOS and in taskbar mode the values are `chart`, `bars`, `ring`, `glyph`, `text` or `read_write`. In tray mode on Windows they are `number`, `bar` or `columns`. Changing `display_mode` changes the layout and raises `layout_revision`, so the shell reads the layout again. The layout stays JSON. The ABI does not change: no struct, size or field offset moves, and the ABI version stays 1.

### `vt_panel_details`

```c
VtStatus vt_panel_details(VtCore* core, VtBuffer* out);
```

Writes the JSON of the open panel to `*out`. Free it with `vt_buffer_free`. With no panel open the JSON is `{"module": null}`.

The envelope has the keys `module`, `hero`, `subtitle`, `numbers` and `processes`. `hero` has `value`, `unit`, `text` and `state`, and `warn` and `crit` when its indicator has thresholds and the value is a number. The disk panel has `free_total_bytes` and the memory panel has `total_bytes`, and each entry of its `disks` list may have `health` (1 verified, 2 failing) and `health_pct_used` (0 to 100), the SMART health and the endurance used of the disk behind the volume. They are absent when the disk reports none and when the source cannot be read. On macOS they come from the NVMe SMART plug-in (ADR 0013); on Windows from the storage IOCTL of the physical disk, for NVMe disks (ADR 0017). A shell shows no row then. `numbers` is a list of `{key, text}` entries. The temperature panel's `zone_<n>` entries may also have a `label` member: the platform's own name of that sensor (for example `PMU tdie3` on macOS), passed through as a code and never translated. On Windows it is the sensor id of the zone (for example `amd:tctl`, `amd:ccd1`, `ite:8689:temp2` or `spd:51`), or the name of the PDH thermal zone instance for an ACPI zone. It is absent when every zone name is empty, and absent for a zone whose own name is empty or only whitespace. Each `zone_<n>` entry also has a `kind`: `cpu` (the processor), `cpu_die` (a CCD), `board`, `memory`, `acpi` or `other`. macOS uses `cpu`, `cpu_die` or `other`. When the temperature hero is unavailable and the probe says that the processor temperature needs an elevated process, its `reason` is 9 (`VT_REASON_NEEDS_ELEVATION`) instead of 2 (`VT_REASON_NO_SENSOR`). On Windows the zones are listed hottest first, and `zone_<n>` follows that order: `zone_0` is the hottest, and the numbers have no gaps. A shell ignores `label` when it does not know it. On macOS the Wi-Fi module temperature is one more `zone_<n>` entry, after the processor zones, with the label `TW0P`; it is left out unless the SMC gives a value above zero and below 150 degrees Celsius. On macOS the temperature panel's `numbers` also lists the fans, after the zones: one `fan_<n>` entry per fan, with `text` the speed from `format_rpm` (for example `2.150 rpm` or `2,150 rpm` by the locale separators) and an optional `label`, the fan's own name when the SMC gives one (many Macs give none), passed through as a code. There is no `fan_<n>` entry when the machine has no fan or when the fans cannot be read, and a fan whose reading is not a number is left out, never shown as zero. On Windows the fans are the motherboard fans that the Super I/O chip reports in the elevated mode, with the sensor id `ite:<chip>:fan<i>` as `label` when present, and they have no `kind`. The fans do not depend on the zones: they are listed even when the zones are unavailable. On macOS the temperature panel also lists the power of the components after the fans, from the IOReport `Energy Model` group and the SMC key `PSTR`: one `power_<n>` entry per component, with `text` from `format_watts` and `label` the component's raw name (for example `GPU Energy`), passed through as a code that the shell maps to its own text; a `power_total` entry, only when the processor component is present; and a `power_system` entry, the whole-system power from the SMC. All the power entries are ordered by value, largest first, the total and the system power included, and the `power_<n>` numbers follow that order, so `power_0` is the largest component. A component with no reading is left out, never shown as zero, and there are no power entries when no energy reading is available. On Windows the components are labelled with their sensor ids: `cpu:package`, `cpu:cores`, `cpu:dram` and `gpu:<adapter index>`. `power_system` comes from Intel PSYS or from the battery discharge rate of a laptop on battery. On Windows `power_total` carries `"sum": true`. It is sent only when two or more of `cpu:package`, `cpu:dram` and `gpu:*` are measured, and the cores are not added, because they are inside the package. The processor panel has a `power` entry, from the same source (`CPU Energy` on macOS, `cpu:package` on Windows), left out when the processor energy cannot be read. The memory panel has a `temperature` entry (the SMC memory sensors, macOS only) after `swap` and before `pressure`, and the disk panel has a `temperature` entry for the internal volume (the NAND sensors on macOS, the temperature property of the system disk on Windows, ADR 0017); each `disks[i]` entry may also have `temp_text`, the text of the temperature of that volume, absent when the disk has no reading. On Windows every disk takes `temp_text` from the reading of its own physical disk, and the system disk falls back to the system-disk reading when that reading is not listed per disk. Each is left out when the machine gives no reading. The history and the hero are not affected. Each module uses its own keys, for example `user`, `system`, `uptime`, `efficiency_cores` and `performance_cores` for the processor, `app`, `cached`, `free`, `commit` and `swap` for memory, and `down`, `up`, `today_down`, `today_up` and `latency` for the network. The network's `total` entry is the download and the upload together as a rate text (the sum of `down` and `up`), the hero of the Network panel on macOS; it is left out when neither rate is known. On macOS the network's `wifi_temp` entry is the Wi-Fi module temperature as a Celsius text (the same format as the zones), left out when the link is known to be Ethernet or to be neither, and when the SMC gives no value above zero and below 150 degrees Celsius. On macOS the memory panel's `numbers` also has a `pressure` entry, the last one: `text` is the pressure in percent from `format_percent` (for example `37%`, or an empty text when the platform gives the level only) and `state` is a number with the `VT_STATE_*` value of the pressure level (0 normal, 1 warning, 2 critical). The entry is left out when the pressure cannot be read and on Windows. The shell owns the words. The processor's `uptime` entry is the system uptime as `days:hours:minutes:seconds` (for example `1:22:15:20`), and it is left out when the uptime cannot be read. `processes` holds at most `process_rows` entries on Windows and on macOS (1 to 50, see `process_rows` below), for the processor, graphics, memory, disk and network panels. The network panel leaves `processes` out when the list needs elevation, and then `processes_reason` holds the reason code as a number (9 = `VT_REASON_NEEDS_ELEVATION`), so the shell hides that card. The processor's `cores` list has one `{usage, class}` entry per logical processor, with `class` `efficiency`, `performance` or, on macOS only, `super`, and `core_groups` has the mean usage of each class that has cores. The full shape and an example are in `contracts.md`. On Windows a process row without a rate is listed last with a `null` value and the text `—`, the processor panel's `numbers` end with `temperature` (macOS shows that temperature in `subtitle` instead), and the Network panel's rates (the hero, `down`, `up`, `total` and each process rate) follow the network unit, bit/s when it is `bit` and the binary byte rate otherwise, while `today_down` and `today_up` stay in bytes.

Every numeric row of `numbers`, and every numeric field of the card instances (`gpus[]`, `disks[]`), may carry a `history` member that names the stored series behind it, so that a shell opens a floating chart on that row. A row without the member has no chart.

```json
{
  "key": "frequency",
  "text": "3.20 GHz",
  "history": {
    "unit": 5,
    "series": [
      { "key": "cpu.freq.p", "role": 1 },
      { "key": "cpu.freq.e", "role": 2 }
    ]
  }
}
```

- `unit` is the `VtUnit` code of the stored values (0 none, 1 percent, 2 bytes, 3 bytes per second, 4 Celsius, 5 hertz, 6 watts, 7 rpm, 8 frames per second, 9 milliseconds, 10 seconds). The shell formats the axis, the readout and the statistics with it. The memory rows use 1 (a percentage of the total) although their text is in bytes, and a clock is stored in hertz.
- `series` has one to four entries. `key` is a history series key (`contracts.md`, "Series keys"), the same key that `vt_history_query` takes. `role` is optional and names the legend entry: 1 performance cores, 2 efficiency cores, 3 download, 4 upload. It is absent on a row with one series, and then the legend uses the row's own label.
- A series is listed only while the history keeps it for the current settings: its module has a visible indicator, or one that keeps its history while hidden. When none of a row's series is kept, the row has no `history`. The `total` row of the network has the member only when both `net.rx` (role 3) and `net.tx` (role 4) are kept; with one of them kept, it has none.
- The member is built with the panel details, so it is sent on each core tick while a panel is open (ADR 0004, amendment of 2026-12-07).

The keys, by row. The processor: `user` is `cpu.user`, `system` is `cpu.system`, `frequency` is `cpu.freq.p` (role 1) and `cpu.freq.e` (role 2) when the platform reports two clock classes and `cpu.freq` otherwise (the row is always listed, and it carries `history` only while its clock series exist), `efficiency_cores` and `performance_cores` are `cpu.class.e` and `cpu.class.p`, `power` is the processor rail `pwr.<label>` of the Temperature panel, and `temperature` is `tmp.max`. Memory: `app`, `cached`, `free`, `commit`, `swap`, `temperature` and `pressure` are `mem.used`, `mem.cached`, `mem.free`, `mem.commit`, `mem.swap`, `mem.temp` and `mem.pressure`; the `pressure` row has none when the platform gives the level only. Disk: `read`, `write` and `temperature` of the first disk are `disk.<id>.read`, `disk.<id>.write` and `disk.<id>.temp`, with `<id>` the `volume_id` of the disk. Network: `down` is `net.rx`, `up` is `net.tx`, `total` is both, `latency` is `net.latency` (only while its measurement has a value) and `wifi_temp` is `net.wifi_temp`. Graphics: `fps` is `gpu.fps`. The Temperature panel: each `zone_<n>` is `tmp.zone.<label>` (the Wi-Fi zone is `net.wifi_temp`), each `fan_<n>` is `fan.<label>`, each `power_<n>` is `pwr.<label>`, `power_total` is `pwr.total` and `power_system` is `pwr.system`. The `<label>` of a zone, a fan or a rail is the sensor's name as the history sanitizes it (`,` and control characters become `_`, at most 48 bytes, a repeated name gets `#2`, `#3` in reading order, and a sensor without a name is `Zone <n>`, `Fan <n>` or `Power <n>` by its position in the reading), so it is not the sorted position of the row.

The card instances carry the member per field, as `history_<field>`. A GPU card has `history_usage` (`gpu.<slot>.usage`), `history_vram` (`gpu.<slot>.vram`, a percentage), `history_temperature` (`gpu.<slot>.temp`), `history_clock` (`gpu.<slot>.clock`), `history_power` (`gpu.<slot>.power`) and `history_fan` (`gpu.<slot>.fan`), each present only when the card has that field. A disk card has `history_used` (`disk.<id>.used`), `history_read`, `history_write` and `history_temp` (`disk.<id>.read`, `.write` and `.temp`), each present only when the card has the matching value (`used_pct`, `read_text`, `write_text`, `temp_text`).

These rows never have a `history` member: the process rows, the text rows (disk health, link name and speed, memory type and size), the up time (`uptime`), the day totals (`today_down`, `today_up`), the per-core rings, and any row without a value.

The Network panel also has the `link` key, the link of the active interface, when a reading exists. An Ethernet link is `{"kind":"ethernet","speed_text":"1 Gbps"}`. `speed_text` uses the separators set by `vt_set_locale` and is left out when the speed is unknown or not above zero. A Wi-Fi link is `{"kind":"wifi","standard":"wifi6e","band":"6","channel":37}`, where each of `standard`, `band` and `channel` is left out when it is unknown. The codes are: `standard`, one of `legacy` (older than 802.11n), `wifi4` (802.11n), `wifi5` (802.11ac), `wifi6` (802.11ax), `wifi6e` (802.11ax on 6 GHz) or `wifi7` (802.11be); `band`, the text `2.4`, `5` or `6` (GHz); `channel`, a number. The key is absent for other interface kinds, when there is no reading, and when the reading cannot be read.

### `vt_history_query`

```c
VtStatus vt_history_query(VtCore* core, const char* series_csv, uint32_t range_s, uint32_t bars, VtBuffer* out);
```

Writes a binary history response to `*out`. Free it with `vt_buffer_free`.

- `series_csv`: a comma-separated list of series keys, for example `cpu.user,cpu.system`. The keys are listed in `contracts.md` ("Series"). An unknown key reads as a gap. At most 64 names are accepted; a longer list is `VT_ERR_INVALID_ARGUMENT`.
- `range_s`: the length of the range in seconds, ending at the wall-clock time of the last successful `vt_tick`. Before the first successful tick that time is Unix time 0, so call this only after a tick. 0 is `VT_ERR_INVALID_ARGUMENT`. Ranges longer than 7 days use the 7-day tier.
- `bars`: the number of bars, clamped to 1 to 2000.

The core picks the smallest tier that covers the range: 10-second buckets up to 1 hour, 1-minute buckets up to 24 hours and 10-minute buckets up to 7 days.

The response is little-endian and has this layout:

| Part | Layout |
|---|---|
| Header, 24 bytes | `u32 bars`, `u32 series`, `i64 start_wall_ms`, `u32 step_ms`, `u32 flags` |
| Series blocks | For each series in request order: `bars` pairs of `f32 avg`, `f32 max`. NaN marks a gap. |
| Period peaks | One `f32 period_peak` per series, in request order. |
| Period minimums | One `f32 period_min` per series, in request order: the lowest finite source-bucket average in the window. NaN when the window has none. |
| Period averages | One `f32 period_avg` per series, in request order: the mean of the finite source-bucket averages in the window. NaN when the window has none. |

`flags` was a reserved field that was always 0. Bit 0 (value 1) means the period minimum and average arrays are present. The core always sets it, and a reader rejects a reply without it. The reply size is `24 + series * (bars * 8 + 12)` bytes, so a reader can check it exactly. The minimum and the average are taken over the source buckets of the chosen tier that fall in the window (before the bars are downsampled), and each source bucket weighs the same.

The settings role returns `VT_ERR_UNSUPPORTED`. If the history file is not open, or cannot be read, the call returns `VT_ERR_IO`.

### `vt_capabilities`

```c
VtStatus vt_capabilities(VtCore* core, VtBuffer* out);
```

Writes the capabilities as JSON to `*out`, in the same shape as `capabilities.json`. Free it with `vt_buffer_free`. The shape is in `contracts.md`. Each entry of `volumes` has `id`, `mount`, `name`, `system` and `total_bytes`, and `connected` (boolean, an additive member): `false` while the volume's disk is disconnected, for example an external disk that is unplugged, and `true` otherwise. On macOS a volume whose disk disconnects stays in the list, marked `connected: false`. On the settings role it returns `VT_ERR_IO` with an empty buffer while no valid `capabilities.json` exists, and a resident handle answers from its own probe instead.

The `sensors` object holds the status of each hardware sensor source that has one. Its codes are `ok`; `needs_elevation`, when the source needs the elevated mode; `driver_missing`, when the PawnIO device does not open; `driver_blocked`, when the driver or a module is refused, for example by HVCI or the vulnerable-driver blocklist; `unsupported`, when the processor family or model, the Super I/O chip or the SMBus controller is not supported; and `no_sensor`, when the path is supported and gives no reading on this machine. Its members are `cpu_temperature`, `board` (the Super I/O board temperatures and fans), `memory_temperature`, `power` and `gpu_power`. On Windows the power members are not written: the Energy Meter and NVML readings have no status in this object and show in the panels. A member is left out when its source has no status, and the whole object is left out when no source has one. The object is rewritten in `capabilities.json` when a status changes, for example when the elevated mode starts and the driver opens.

### `vt_settings_get`

```c
VtStatus vt_settings_get(VtCore* core, VtBuffer* out);
```

Writes the current settings as JSON to `*out`. Free it with `vt_buffer_free`. The field names are the ones in `settings.json` in `contracts.md`. The core keeps keys it does not know and writes them back unchanged.

The global member `process_rows` is the number of processes that each detail panel lists, on Windows and on macOS. It is an integer from 1 to 50, and its default is 4 on Windows and 10 on macOS. It is not per indicator. The list keeps its height, and the rows beyond the visible ones scroll. The list is sorted by the module's own metric, largest first (CPU share, memory, GPU share, disk rate, network rate). A row whose rate is not known yet comes after the rows with a number, with a null `value` and the text `—`. The value applies on both systems. On load, a value out of 1 to 50 or a value that is not an integer reads as the default of the system (4 on Windows, 10 on macOS), and the file still loads. On update, a value out of 1 to 50 is refused with `out_of_range` (`min` 1, `max` 50), and a fraction or a text is refused with `invalid_value`.

### `vt_settings_update`

```c
VtStatus vt_settings_update(VtCore* core, const char* patch_json, VtBuffer* out_error_or_null);
```

Applies a JSON patch to the settings.

- The patch is an RFC 7386 JSON merge patch. An object merges key by key. Any other value, including an array, replaces the value it targets. So a patch of `indicators` replaces the whole list. Send the whole array.
- A `null` removes the member, so it takes its default. A section is reset this way, for example `{"indicators": null}`; the reset patches are in `contracts.md` ("Reset a section").
- The result is validated. On success the core writes `settings.json` atomically (a temporary file and a rename) and takes the new settings.
- On `VT_ERR_VALIDATION`, a non-NULL `out_error_or_null` receives the error object. Free it with `vt_buffer_free`.
- `out_error_or_null` is cleared on every call. The patch is refused with `VT_ERR_INVALID_ARGUMENT` when it is NULL, is not UTF-8 or is longer than 64 KiB.
- A UTF-8 byte order mark at the start of the patch is accepted.
- `VT_ERR_IO` means the settings file could not be written, or it cannot be read. The previous settings stay in force. While `settings.json` cannot be read, the call writes nothing and fails with `VT_ERR_IO` until `vt_settings_reload` reads the file again.
- A fraction in `update_interval_s`, `history_interval_s`, `process_rows` or a disk `slot` is refused with `invalid_value`. Nothing is truncated.

The error object:

```json
{"field": "indicators[2].warn", "code": "out_of_range", "min": 0, "max": 100}
```

`field` is the path of the field that failed. `code` is one of these values:

| Code | Meaning |
|---|---|
| `out_of_range` | A number is outside its range. `min` and `max` are present. |
| `invalid_value` | A value has the wrong type or is not allowed by the rules of its field. A fraction in `update_interval_s`, `history_interval_s`, `process_rows` or a disk `slot` is `invalid_value`. |
| `duplicate` | A disk slot or a disk id appears twice. |
| `unknown_indicator` | An indicator id is not in the catalog. |
| `invalid_json` | The patch is not one JSON object, or it has repeated keys or trailing data. |
| `too_long` | A list or text is longer than its limit: more than eight disks, a disk label of more than 4 characters (`disks[i].label`), a disk id of more than 128 characters (`disks[i].id`), or a `settings.json` that would be larger than 256 KiB (field `settings`). |
| `not_supported` | A member is set on an indicator that has no such member, for example `unit` on any indicator other than `net.down` and `net.up`, or `scale_min_c` and `scale_max_c` on any indicator other than `tmp` and `gtp`. |

The default of `update_interval_s` is 3 s on macOS and 1 s on Windows, and a `null` resets it to that default. On load the stored value is clamped to 1 to 10, and a file that holds a text for it is corrupt, so the defaults apply.

The global member `history_interval_s` is the interval, in whole seconds, at which the core reads the history sources of the monitored modules while their panels are closed (the background history read). It is an integer from 1 to 60, and its default is 10 on both platforms. A `null` resets it to that default. A fraction is refused with `invalid_value` and a number outside 1 to 60 with `out_of_range`; on load the stored value is clamped to 1 to 60.

The ranges and the defaults are in `contracts.md` ("settings.json").

The network unit, the `unit` member of `net.down` and `net.up`, is `"bit"` (bit/s with decimal steps: `kbit/s`, `Mbit/s`, `Gbit/s`, `Tbit/s`), `"kib"` (KiB/s) or `"mib"` (MiB/s). `"auto"` is the absent member: a patch that sets `"auto"` is stored as absent, and the rate of an absent member is shown in KiB/s, MiB/s or GiB/s by its size. A fresh settings file (no `settings.json` yet, or a reset) has `"bit"` on both `net.down` and `net.up`. An existing file that has no `unit` member keeps it absent, so its network rates stay automatic. A bit/s reading has the lowercase unit letter `k`, `m`, `g` or `t` in `unit_letter`, and its long text is in bit/s. The unit of any other indicator is `not_supported`.

The temperature scale of the `tmp` (temperature) and `gtp` (GPU temperature) indicators is two optional whole numbers in degrees Celsius, `scale_min_c` (-20 to 100) and `scale_max_c` (20 to 150), with at least 20 degrees between them. The macOS tray chart and ring show the reading as `(value - scale_min_c) / (scale_max_c - scale_min_c)`, clamped to 0 to 1; an absent bound is its default, 0 and 95. An explicit `scale_max_c` of 100 is kept. On load, a bound out of its range or not a whole number takes its default, and a pair narrower than 20 degrees takes the defaults for both, so the file still loads. A patch with such a value is refused: `out_of_range`, `invalid_value` for a fraction or a span below 20 degrees. On Windows the scale is always 20 to 100 degrees and the two members do not change the frame.

The display mode, the `display_mode` member, is `"taskbar"` or `"tray"`. `"taskbar"`, the default, draws the indicators as a widget on the taskbar (Windows 11). `"tray"` shows them in the notification area. macOS reads the member and ignores it. With no settings file, the default applies. In an existing file, a missing member, a `null` or any value other than the two names reads as `"tray"`, and the rest of the file loads normally; a corrupt file is moved aside and replaced by settings with `"tray"`, and an unreadable file gives `"tray"` while it cannot be read. On update, any value other than the two names is refused with `invalid_value` for `display_mode`. A `null` restores `"taskbar"`. A General reset sends `"display_mode": null`, so it restores `"taskbar"` too. Changing the mode changes the layout (see `vt_layout`). The ABI does not change.

The `taskbar_position` member is `"right"`, the default, or `"left"`: the side of the taskbar for the widget. macOS reads the member and ignores it. On load, a missing member or any other value reads as `"right"`. On update, any other value is refused with `invalid_value` for `taskbar_position`. A `null` restores `"right"`, and so does a General reset.

### `vt_settings_reload`

```c
VtStatus vt_settings_reload(VtCore* core);
```

Reloads `settings.json` from disk, for example after the settings process wrote it. Stored values are clamped to their ranges, as on the first load. A file that is not valid JSON is moved to `settings.json.corrupt`, and the defaults are used, except `display_mode`, which is `tray`; settings with `tray` are written to `settings.json` in its place, so later loads also give `tray`. The layout is rebuilt, and its revision goes up, only when the content changed.

A file that exists but cannot be read (for example a sharing violation, access denied, or a directory in its place) is left alone. The handle keeps the settings it has, records the diagnostic `settings_unreadable`, and blocks writes until a reload reads the file. A missing file gives the defaults and creates nothing. At `vt_create`, an unreadable file gives the defaults in memory, with the same block.

A UTF-8 byte order mark at the start of `settings.json` is accepted.

### `vt_update_request`

```c
VtStatus vt_update_request(VtCore* core, VtBuffer* out_url);
```

Writes the URL of the release check to `out_url`. Free it with `vt_buffer_free`.

The URL is `https://api.github.com/repos/<owner>/<repo>/releases/latest`. The repository is a build constant, `UPDATE_REPOSITORY` in `crates/vitalis-core/src/net/update.rs`. The constant is `ksfreitas/vitalis`. When it is empty, the buffer is empty, the status is `VT_OK`, and the shell makes no request and shows "not configured". See [ADR 0006](adr/0006-network-uses.md) for when the request is made.

### `vt_update_evaluate`

```c
VtStatus vt_update_evaluate(VtCore* core, uint16_t http_status, const uint8_t* body, size_t len, int64_t now_ms, VtBuffer* out_json);
```

Passes the HTTP answer of the release check back to the core and writes the outcome as JSON to `out_json`. Free it with `vt_buffer_free`.

- `http_status`: the HTTP status of the answer.
- `body`: the response body. It may be NULL only when `len` is 0.
- `len`: the body length. A body longer than 1 MiB is `VT_ERR_INVALID_ARGUMENT`.
- `now_ms`: Unix time in milliseconds, used for the cache.

The outcome JSON has four keys:

| Key | Meaning |
|---|---|
| `status` | `update_available`, `up_to_date`, `not_configured`, `rate_limited` (HTTP 403 or 429), `not_found` (HTTP 404, or a draft or pre-release), or `error` (any other status, or a body that is not a usable release). |
| `latest` | The latest version without the `v` prefix, for `update_available` and `up_to_date`. Otherwise null. |
| `release_url` | The release page, built by the core from the validated tag. Set for `update_available` only. |
| `cache` | The `update_cache` object for `state.json`, or null when no request was evaluated. The resident role stores it. |

The shell never downloads or installs anything. See [ADR 0006](adr/0006-network-uses.md).

### `vt_take_first_run_hint`

```c
VtStatus vt_take_first_run_hint(VtCore* core, uint8_t* out_show);
```

Writes 1 to `*out_show` once per install, then 0. The flag is stored in `state.json`. A shell calls it only when it can show the hint, because the call records that the hint was taken. A NULL `out_show` is `VT_ERR_INVALID_ARGUMENT`.

### `vt_diagnostics_drain`

```c
VtStatus vt_diagnostics_drain(VtCore* core, VtBuffer* out);
```

Writes the pending diagnostic events to `*out` as JSON lines, oldest first, and empties the list. Free it with `vt_buffer_free`. Each line is one JSON object with `seq` (a counter that keeps counting across drains), `wall_ms`, `level` (`info`, `warn` or `error`), `code` and `message`. The list keeps at most 256 events; when it is full, the oldest event is dropped.

The codes recorded when a file is read at start-up or on reload:

| Code | Level | Meaning |
|---|---|---|
| `settings_corrupt` | warn | `settings.json` was invalid and was moved to `settings.json.corrupt`; the defaults are in use. |
| `settings_corrupt_not_moved` | warn | `settings.json` was invalid and could not be moved aside; the defaults are in use. |
| `settings_unreadable` | error | `settings.json` could not be read; settings are not written until a read succeeds. |
| `state_corrupt_not_moved` | warn | `state.json` was invalid and could not be moved aside; the next write replaces it. |
| `state_unreadable` | error | `state.json` could not be read; it is not written until a read succeeds. |
| `state_unknown_schema` | warn | `state.json` has a schema this version does not know; it is kept and not written. |
| `history_corrupt` | warn | `history.vtr` was damaged and was moved to `history.vtr.corrupt`; a new file was started. |
| `history_unavailable` | error | `history.vtr` could not be opened; the resident handle runs without a history file. |

### `vt_buffer_free`

```c
void vt_buffer_free(VtBuffer* buffer);
```

Releases a buffer the core wrote and clears its fields. A NULL pointer is ignored. A buffer with `len` 0 is released without freeing any bytes. Call it once for each buffer written. Do not pass a buffer the caller allocated.

## Output buffers by function

Every function with an output `VtBuffer` writes the bytes into a buffer the core allocates. The caller frees the buffer with `vt_buffer_free`. The rules are in [Buffers](#buffers) under Conventions.

| Function | Output | Format |
|---|---|---|
| `vt_layout` | tray layout | JSON |
| `vt_panel_details` | open panel | JSON |
| `vt_history_query` | history | binary (see above) |
| `vt_capabilities` | hardware and permissions | JSON |
| `vt_settings_get` | settings | JSON |
| `vt_settings_update` | error object, on validation failure | JSON |
| `vt_update_request` | release check URL | text |
| `vt_update_evaluate` | outcome | JSON |
| `vt_diagnostics_drain` | events | JSON lines |

## Cold-path JSON

The per-tick path passes binary data only. JSON is used by the calls above that are not on the tick. The documents themselves are defined in [`specs/archived/vitalis-system-monitor/contracts.md`](specs/archived/vitalis-system-monitor/contracts.md):

- `vt_layout`: the layout document, with `layout_revision`, `slots`, and each slot's `indicator`, `label`, `style`, `module` and `alert_color`.
- `vt_panel_details`: the panel envelope and the keys of each module.
- `vt_settings_get` and `settings.json`: the settings and their ranges.
- `vt_capabilities` and `capabilities.json`: modules, GPUs, volumes, the frame-rate reading and the `sensors` statuses.
- `vt_history_query`: the binary history layout, the series keys and the file format of `history.vtr`.
- `state.json`: the first-run flag, today's network totals and the update cache.

The shapes of the update outcome and the diagnostic lines are in the function sections above, because `contracts.md` does not define them.

## Threading rules in short

1. One thread per handle, from `vt_create` to `vt_destroy`.
2. Calls on one handle never overlap across threads.
3. A frame and its readings are valid until the next tick or `vt_destroy`.
4. Buffers are valid until `vt_buffer_free`.

Shutdown order: stop the tick timer, call `vt_destroy` on the owner thread, then release any buffers still held. Buffers are independent of the handle, so they can be freed after `vt_destroy`.

## vitalis-system-monitor

The public interface of this feature is the C ABI documented above, at ABI version 1.

- `VT_CORE_ABI_VERSION` is `1` in the header, and `vt_abi_version()` returns the same value.
- Additive changes keep version 1. Any other change bumps the version and needs an ADR.
- The JSON documents carry their own `schema` field, which is 1 for `settings.json` and `state.json`.
- The full contract is [`specs/archived/vitalis-system-monitor/contracts.md`](specs/archived/vitalis-system-monitor/contracts.md). It holds the window messages between the resident process and the settings process, and the file formats of `settings.json`, `state.json`, `capabilities.json` and `history.vtr`.

## popup-history-storage

All changes are additive to the C ABI at version 1, except the reply of `vt_history_query`, which gains a flags field (see below and ADR 0004, amendment of 2026-12-09).

- Panel details JSON: every numeric row in `numbers`, and every numeric field of the card instances (`gpus[]`, `disks[]`, as `history_<field>`), may carry a `history` member with `unit` (the `VtUnit` code of the stored values) and `series` (one to four entries with `key` and an optional `role`: 1 performance cores, 2 efficiency cores, 3 download, 4 upload). A key appears only while its module is monitored.
- Series keys: the list, with units and the indicator that monitors each key, is in section 2 of the archived contract. Keys of processes, per-core rings, up time, disk health, link data, memory type and the network "Today" totals do not exist.
- History reply: the 24-byte header has a `flags` field in place of the reserved one. Bit 0 means the statistics are present, and the core always sets it. After `period_peak` the reply holds `period_min` and `period_avg` per series. Size: `24 + series × (bars × 8 + 12)`. A shell rejects a reply without bit 0.
- Settings: `history_interval_s`, whole seconds from 1 to 60, default 10 (see the settings section above).
- The full contract is [`specs/archived/popup-history-storage/contracts.md`](specs/archived/popup-history-storage/contracts.md).

## taskbar-widget

The public interface of this feature is the settings members `display_mode` and `taskbar_position`, and the layout `style` rule. The C ABI structs do not change.

- `display_mode`: `taskbar` (default) or `tray`. With no settings file, the default applies. A settings file without the member, a corrupt file (moved aside and replaced by settings with `tray`, so later loads also read `tray`), an unreadable file (while it cannot be read) and an unknown value on load read as `tray`. An unknown value in an update fails with `invalid_value`, and `null` restores `taskbar`. The general reset sets it to `null`. macOS ignores it.
- `taskbar_position`: `right` (default) or `left`. A missing member or an unknown value on load reads as `right`. An unknown value in an update fails with `invalid_value`, and `null` restores `right`. The general reset sets it to `null`. On macOS the member is accepted, kept and ignored, with either value.
- Layout `style`: on macOS, and on Windows with `display_mode` `taskbar` and `taskbar_supported` not `false`, `style` is the slot's `style_macos`; otherwise it is `style_windows`. The layout revision changes when `display_mode` changes. The styles allowed per module are in the archived contract.
- The full contract is [`specs/archived/taskbar-widget/contracts.md`](specs/archived/taskbar-widget/contracts.md).

## taskbar-widget-left-position

- New: the settings member `taskbar_position` and the optional `vt_create` option `taskbar_supported`.
- Changed: the default of `display_mode` is `taskbar`, and a corrupt `settings.json` is replaced by settings with `tray`.
- The rules are under [`vt_create`](#vt_create) and [`taskbar-widget`](#taskbar-widget). The full contract is [`specs/archived/taskbar-widget-left-position/contracts.md`](specs/archived/taskbar-widget-left-position/contracts.md).
