# Contracts: Vitalis, a lightweight system monitor for Windows and macOS

Companion to [architecture.md](architecture.md). Everything here is version 1. Additive changes keep the version; anything else bumps it and needs an ADR.

## Data Models

### Metric catalog

Purpose: one stable vocabulary for indicators, series, units and states, shared by the core, both shells, the settings file and the history file.

**Modules** (`module` code): `cpu`, `gpu`, `mem`, `disk`, `net`, `tmp`, `bat`, `weather`.

**Indicators** (`indicator` id → tray label on Windows):

| Indicator id | Module | Label | Value | Default visible | Default thresholds (warn / crit) |
|---|---|---|---|---|---|
| `cpu` | cpu | `CPU` | total usage % | yes | 70 / 90 |
| `gpu` | gpu | `GPU` or `GPU0`…`GPU3` | usage % (busiest, or per GPU) | yes | 70 / 90 |
| `gtp` | gpu | `GTP` | temperature °C (hottest GPU) | no | 80 / 90 |
| `vram` | gpu | `VRAM` | video memory used % (busiest) | no | 70 / 90 |
| `mem` | mem | `MEM` | used % | yes | 70 / 90 |
| `disk:<slot>` | disk | `SSD` (system volume) or user label, up to 4 characters | occupied % | slot 0 yes | 70 / 90 |
| `net.down` | net | `↓` + `K`/`M`/`G` | received rate | yes | none |
| `net.up` | net | `↑` + `K`/`M`/`G` | sent rate | yes | none |
| `tmp` | tmp | `TMP` | hottest sensor °C | no | 80 / 95 |
| `bat` | bat | `BAT` | charge % (inverted) | yes when a battery exists | 20 / 10 (at or below) |
| `weather` | weather | `EXT` | outside temperature °C | no | none |

**Series** (history keys; one history ring per key): `cpu.user`, `cpu.system`, `gpu.<n>.usage`, `gpu.<n>.vram`, `gpu.<n>.temp`, `gpu.fps`, `mem.used`, `mem.app`, `mem.compressed` (macOS) or `mem.cached` (Windows), `mem.wired` (macOS) or `mem.commit` (Windows), `disk.<id>.used`, `disk.<id>.read`, `disk.<id>.write`, `net.rx`, `net.tx`, `net.latency`, `tmp.max`, `bat.charge`, `weather.temp`. `<n>` is the GPU slot 0 to 3; `<id>` is the stable disk id.

**Units** (`VtUnit`): `0 none`, `1 percent`, `2 bytes`, `3 bytes_per_s`, `4 celsius`, `5 hertz`, `6 watts`, `7 rpm`, `8 fps`, `9 milliseconds`, `10 seconds`.

**States** (`VtState`): `0 normal`, `1 warning`, `2 critical`, `3 unavailable`, `4 no_thresholds` (rates and weather).

**Unavailable reasons** (`reason` code, mapped to strings by each shell): `no_hardware`, `no_sensor`, `needs_perf_log_users`, `unsupported_os`, `disk_disconnected`, `offline`, `not_configured` (weather without a city), `driver_missing_field`.

### settings.json

Purpose: every user choice. Owned and written only by the core; on Windows only `VitalisSettings.exe` calls the write path.

| Field | Type | Range / values | Default |
|---|---|---|---|
| `schema` | int | 1 | 1 |
| `update_interval_s` | int | 1 to 10 | 1 |
| `start_at_login` | bool | | true |
| `crisp_icon` | bool | Windows only | false |
| `gpu_tray_mode` | string | `busiest`, `per_gpu` | `busiest` |
| `indicators` | array of Indicator | order = display order | catalog defaults |
| `disks` | array of Disk | 0 to 8 entries | system volume in slot 0 |
| `latency` | object | `enabled` bool (false), `target` (`gateway` or a host name or IP, max 253 chars) | disabled, `gateway` |
| `weather` | object | `enabled` bool (false), `place` (`name`, `country`, `latitude` −90..90, `longitude` −180..180) or null | disabled, null |
| `fps` | object | `enabled` bool (false) | disabled |
| `first_run_hint_shown` | — | lives in `state.json`, not here | |

Indicator:

| Field | Type | Range / values |
|---|---|---|
| `id` | string | catalog id (`disk:0`…`disk:7`) |
| `visible` | bool | |
| `style_windows` | string | `number`, `bar`, `columns` |
| `style_macos` | string | `chart`, `read_write`, `columns`, `bars`, `ring`, `glyph`, `text` (subset allowed per module, validated) |
| `warn` | number or null | 0 to 100 (or °C for temperatures, 0 to 120); null for modules without thresholds |
| `crit` | number or null | same; `crit >= warn` (or `crit <= warn` for battery) |
| `alert_color` | bool | default true |
| `keep_history_hidden` | bool | default false |

Disk:

| Field | Type | Notes |
|---|---|---|
| `slot` | int | 0 to 7, matches indicator `disk:<slot>` |
| `id` | string | Windows: volume GUID path (`\\?\Volume{…}\`); macOS: volume UUID |
| `label` | string | 1 to 4 characters shown on the tray; default `SSD` for the system volume, drive letter with colon otherwise |

Validation rules: unknown fields are ignored on read and preserved on write (forward compatibility, unlike telaviva-oled which treats them as corruption); out-of-range values are clamped on load; invalid JSON moves the file to `settings.json.corrupt` and loads defaults; a write is rejected with a typed error and leaves the file unchanged.

Example:

```json
{
  "schema": 1,
  "update_interval_s": 1,
  "start_at_login": true,
  "crisp_icon": false,
  "gpu_tray_mode": "busiest",
  "indicators": [
    {"id": "cpu", "visible": true, "style_windows": "number", "style_macos": "chart", "warn": 70, "crit": 90, "alert_color": true, "keep_history_hidden": false},
    {"id": "disk:0", "visible": true, "style_windows": "bar", "style_macos": "read_write", "warn": 70, "crit": 90, "alert_color": true, "keep_history_hidden": false}
  ],
  "disks": [{"slot": 0, "id": "\\\\?\\Volume{0b1c…}\\", "label": "SSD"}],
  "latency": {"enabled": false, "target": "gateway"},
  "weather": {"enabled": false, "place": null},
  "fps": {"enabled": false}
}
```

### state.json

Purpose: small machine state that is not a user choice. Written only by the resident process, atomically, at most every 5 minutes and on pause and exit.

```json
{
  "schema": 1,
  "first_run_hint_shown": true,
  "net_today": {"local_date": "2026-12-05", "rx_bytes": 2576980377, "tx_bytes": 325058560},
  "weather_cache": {"fetched_at_ms": 1796475900000, "temperature_c": 23.1, "weather_code": 3},
  "update_cache": {"checked_at_ms": 1796475900000, "latest": "0.1.0", "ok": true}
}
```

### capabilities.json (Windows)

Purpose: what the hardware offers, for the settings process. Written by the resident process at start and on GPU, disk, battery or permission change.

```json
{
  "schema": 1,
  "written_at_ms": 1796475900000,
  "modules": {
    "cpu": {"available": true},
    "tmp": {"available": false, "reason": "no_sensor"},
    "bat": {"available": false, "reason": "no_hardware"}
  },
  "gpus": [
    {"slot": 0, "name": "AMD Radeon(TM) Graphics", "kind": "integrated", "fields": ["usage", "vram", "temp"]},
    {"slot": 1, "name": "NVIDIA GeForce RTX 4080 SUPER", "kind": "discrete", "fields": ["usage", "vram", "temp", "clock", "power", "fan"]}
  ],
  "volumes": [
    {"id": "\\\\?\\Volume{0b1c…}\\", "mount": "C:\\", "name": "Windows", "system": true, "total_bytes": 2000381014016}
  ],
  "fps": {"available": false, "reason": "needs_perf_log_users"}
}
```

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
  uint8_t  unit_letter;   /* 'K','M','G' for network tray labels, 0 otherwise */
  uint8_t  reason;        /* unavailable reason code, 0 if available */
  uint8_t  reserved;
  float    value;         /* NaN when unavailable */
  float    level;         /* 0..1 for the bar style */
  float    columns[5];    /* last five samples, 0..1, oldest first */
  char     tray_text[8];  /* NUL-terminated, e.g. "53", "100", "25" */
  char     long_text[20]; /* NUL-terminated, e.g. "14,4 GiB", "25 KiB/s" */
} VtReading;               /* 64 bytes, checked by the header contract test */

typedef struct VtFrame {
  uint32_t revision;
  uint32_t layout_revision; /* changes when vt_layout must be read again */
  uint32_t flags;           /* VT_FRAME_WEATHER_DUE = 1, VT_FRAME_CAPABILITIES_CHANGED = 2, VT_FRAME_STATE_DIRTY = 4 */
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

VtStatus  vt_weather_request(VtCore* core, VtBuffer* out_url);
VtStatus  vt_weather_response(VtCore* core, uint16_t http_status, const uint8_t* body, size_t len);
VtStatus  vt_geocode_request(VtCore* core, const char* query, VtBuffer* out_url);
VtStatus  vt_geocode_response(VtCore* core, uint16_t http_status, const uint8_t* body, size_t len, VtBuffer* out_places_json);
VtStatus  vt_update_evaluate(VtCore* core, uint16_t http_status, const uint8_t* body, size_t len, int64_t now_ms, VtBuffer* out_json);

VtStatus  vt_take_first_run_hint(VtCore* core, uint8_t* out_show); /* 1 once per install, then 0; persisted in state.json */
VtStatus  vt_diagnostics_drain(VtCore* core, VtBuffer* out);   /* JSON lines */
void      vt_buffer_free(VtBuffer* buffer);
```

`vt_create` options:

```json
{"data_dir": "C:\\Users\\me\\AppData\\Local\\Vitalis", "role": "resident", "decimal_sep": ",", "group_sep": ".", "os": "windows"}
```

`role` is `resident` (samples, owns history and state) or `settings` (settings, capabilities reading and geocoding only; `vt_tick` returns `VT_ERR_UNSUPPORTED`).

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

### Open-Meteo forecast (weather)

- Request: `GET https://api.open-meteo.com/v1/forecast?latitude=<lat>&longitude=<lon>&current=temperature_2m,weather_code,relative_humidity_2m,wind_speed_10m&timezone=auto` (coordinates with 4 decimals).
- Success: HTTP 200, JSON with `current.temperature_2m` (°C), `current.weather_code` (WMO code), `current.relative_humidity_2m`, `current.wind_speed_10m`; the core maps the WMO code to a condition code that the shells translate.
- Error: any other status, a timeout (15 s, set by the shell) or JSON without `current` → reading "—" with reason `offline`, retry after 5 min, then 15 min, then the normal 30 min.

### Open-Meteo geocoding (weather place)

- Request: `GET https://geocoding-api.open-meteo.com/v1/search?name=<urlencoded>&count=5&language=<pt|en>&format=json`, sent only when the user searches in Settings.
- Success: `results[]` with `name`, `country`, `admin1`, `latitude`, `longitude`; returned to Settings as a list to choose from. No `results` → empty list.

### GitHub releases (update check)

- Request: `GET https://api.github.com/repos/<owner>/<repo>/releases/latest` with a generic `User-Agent: Vitalis/<version>`, only when About opens or on "Check now". `<owner>/<repo>` is a build constant; until it is set, About shows "not configured" and no request is made.
- Success: `tag_name` `vX.Y.Z` or `vX.Y.Z.W` compared with the running version; cached 6 h on success, 30 s on failure (telaviva-oled behavior).

### ICMP latency

- Windows `IcmpSendEcho2` (no administrator rights), macOS `socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP)`; 32-byte payload, 1 s timeout, one probe every 10 s while enabled. Target `gateway` resolves to the next hop of the default route on each change of network.
- Result: milliseconds, or "—" with reason `offline` after 3 consecutive timeouts.

## State Transitions

**Process activity**

```
ACTIVE --session lock | display off | suspend--> PAUSED   (timer stopped, history and state flushed, gap recorded)
PAUSED --unlock and display on | resume--> ACTIVE          (timer restarted, no catch-up)
ACTIVE --quit--> STOPPED                                    (flush, icons removed)
```

**Panel**

```
CLOSED --NIN_POPUPOPEN | NIN_KEYSELECT--> OPEN    (vt_set_panel(module), EcoQoS off, panel sources on)
OPEN --pointer outside indicator and panel for 200 ms | Esc--> CLOSED (window destroyed, vt_set_panel(NULL), EcoQoS on)
OPEN --hover another indicator--> OPEN(other module)
```

**Module availability**

```
UNKNOWN --first probe ok--> AVAILABLE
UNKNOWN --probe fails--> UNAVAILABLE(reason)
AVAILABLE --device removed (GPU, disk, battery)--> UNAVAILABLE(no_hardware | disk_disconnected)
UNAVAILABLE --device arrives | permission granted--> AVAILABLE   (capabilities.json rewritten)
```

**Optional reading (frame rate, latency, weather)**

```
OFF --enabled in Settings--> STARTING --resources acquired--> RUNNING
STARTING --permission missing | no city--> UNAVAILABLE(reason)
RUNNING --3 failures--> DEGRADED("—", backoff) --success--> RUNNING
any --disabled in Settings--> OFF   (thread, ETW session or timer released; no residue)
```

**Indicator state**

```
NORMAL --value >= warn--> WARNING --value >= crit--> CRITICAL   (battery: value <= warn, value <= crit)
any --source unavailable--> UNAVAILABLE
```
