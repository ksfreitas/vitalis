/*
 * vitalis_core.h: C ABI of vitalis-core, called by the Windows and macOS shells.
 *
 * Hand-written. Source of truth: specs/archived/vitalis-system-monitor/contracts.md, section "C ABI".
 * The Rust structs and this header change together; the header contract test checks them.
 *
 * Conventions for every function below:
 *
 * - Threading: one thread per handle. A shell calls a given handle from one thread only;
 *   calls on the same handle must not overlap across threads.
 * - Unwinding: every function is extern "C" and never lets a panic unwind across the boundary.
 *   A caught panic is reported as VT_ERR_PANIC.
 * - Strings: UTF-8. Input strings are NUL-terminated; byte buffers are passed with an explicit
 *   length.
 * - Handles: vt_create returns a VtCore that the caller owns. vt_destroy releases it and
 *   flushes history and state.
 * - Buffers: a VtBuffer written by the core is owned by the caller and must be released exactly
 *   once with vt_buffer_free. Do not read its data after it is freed. The core overwrites an
 *   output buffer when a call starts, without freeing what it held: pass an empty buffer (data
 *   NULL, len 0) or free the old one first. A failed call leaves the output buffer empty.
 * - Frame validity: the VtFrame returned by vt_tick, and the readings it points to, are owned by
 *   the core. They stay valid until the next vt_tick or vt_destroy on the same handle. Copy what
 *   you need before then.
 * - Static strings: vt_core_version returns a static string; the caller must not free it.
 */

#ifndef VITALIS_CORE_H
#define VITALIS_CORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VT_CORE_ABI_VERSION 1u

typedef struct VtCore VtCore;
typedef struct VtBuffer { const uint8_t* data; size_t len; } VtBuffer;

typedef enum VtStatus {
  VT_OK = 0, VT_ERR_INVALID_ARGUMENT = 1, VT_ERR_INVALID_HANDLE = 2,
  VT_ERR_VALIDATION = 3, VT_ERR_IO = 4, VT_ERR_PANIC = 5, VT_ERR_UNSUPPORTED = 6
} VtStatus;

typedef enum VtActivity { VT_ACTIVE = 0, VT_PAUSED = 1 } VtActivity;

/* Reading state. VT_STATE_NO_THRESHOLDS applies to rates. */
typedef enum VtState {
  VT_STATE_NORMAL = 0, VT_STATE_WARNING = 1, VT_STATE_CRITICAL = 2,
  VT_STATE_UNAVAILABLE = 3, VT_STATE_NO_THRESHOLDS = 4
} VtState;

/* Unit of VtReading.value and of the panel hero value. */
typedef enum VtUnit {
  VT_UNIT_NONE = 0, VT_UNIT_PERCENT = 1, VT_UNIT_BYTES = 2, VT_UNIT_BYTES_PER_S = 3,
  VT_UNIT_CELSIUS = 4, VT_UNIT_HERTZ = 5, VT_UNIT_WATTS = 6, VT_UNIT_RPM = 7,
  VT_UNIT_FPS = 8, VT_UNIT_MILLISECONDS = 9, VT_UNIT_SECONDS = 10
} VtUnit;

/* Unavailable reason, stored in VtReading.reason. VT_REASON_NONE when the reading is available. */
typedef enum VtReason {
  VT_REASON_NONE = 0, VT_REASON_NO_HARDWARE = 1, VT_REASON_NO_SENSOR = 2,
  VT_REASON_NEEDS_PERF_LOG_USERS = 3, VT_REASON_UNSUPPORTED_OS = 4,
  VT_REASON_DISK_DISCONNECTED = 5, VT_REASON_OFFLINE = 6, VT_REASON_NOT_CONFIGURED = 7,
  VT_REASON_DRIVER_MISSING_FIELD = 8, VT_REASON_NEEDS_ELEVATION = 9
} VtReason;

typedef struct VtReading {
  uint16_t slot;          /* index into the layout from vt_layout */
  uint8_t  state;         /* VtState */
  uint8_t  unit;          /* VtUnit */
  uint8_t  changed;       /* 1 if the tray text, long text, state, unit letter or columns changed since the previous frame */
  uint8_t  unit_letter;   /* 'K','M','G' for network byte rates, 'k','m','g','t' for network bit/s rates, shown with the number; 0 otherwise */
  uint8_t  reason;        /* unavailable reason code, 0 if available */
  uint8_t  reserved;
  float    value;         /* NaN when unavailable */
  float    level;         /* 0..1 for the bar style */
  float    columns[5];    /* last five samples, 0..1, oldest first */
  char     tray_text[8];  /* NUL-terminated, e.g. "53", "100", "25" */
  char     long_text[20]; /* NUL-terminated, 19 bytes at most (cut at a character boundary), e.g. "14,4 GiB", "25 KiB/s" */
} VtReading;               /* 64 bytes, checked by the header contract test */
#ifdef __cplusplus
static_assert(sizeof(VtReading) == 64, "VtReading must be 64 bytes");
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(VtReading) == 64, "VtReading must be 64 bytes");
#else
/* MSVC without /std:c11 has no _Static_assert: a negative array size fails the build instead. */
typedef char vt_reading_size_check[(sizeof(VtReading) == 64) ? 1 : -1];
#endif

/* VtFrame.flags */
/* bit 1 is reserved (it was the removed weather flag) */
#define VT_FRAME_CAPABILITIES_CHANGED 2u
#define VT_FRAME_STATE_DIRTY          4u

typedef struct VtFrame {
  uint32_t revision;
  uint32_t layout_revision; /* changes when vt_layout must be read again */
  uint32_t flags;           /* VT_FRAME_CAPABILITIES_CHANGED = 2, VT_FRAME_STATE_DIRTY = 4; bit 1 reserved */
  uint32_t count;
  const VtReading* readings; /* valid until the next vt_tick or vt_destroy */
} VtFrame;

/* Returns the ABI version implemented by this core (VT_CORE_ABI_VERSION). */
uint32_t  vt_abi_version(void);

/* Returns the core version as a static UTF-8 string. Do not free it. */
const char* vt_core_version(void);

/*
 * Creates a handle into *out. options_json is UTF-8 JSON, with these keys:
 *
 *   {"data_dir": "C:\\Users\\me\\AppData\\Local\\Vitalis", "role": "resident",
 *    "decimal_sep": ",", "group_sep": ".", "os": "windows"}
 *
 * data_dir is where history.vtr, settings.json and state.json live.
 * role "resident" samples and owns history and state.
 * role "settings" reads settings and capabilities only; vt_tick returns
 * VT_ERR_UNSUPPORTED on this role.
 * os is the platform the handle runs on: "windows" or "macos". Any other value is
 * VT_ERR_INVALID_ARGUMENT.
 * taskbar_supported is optional, true or false, true when absent. It says whether the system has
 * the Windows taskbar mode. With false on "windows", the layout keeps the tray chart styles
 * whatever display_mode says.
 */
VtStatus  vt_create(const char* options_json, VtCore** out);

/* Releases the handle and flushes history and state. */
void      vt_destroy(VtCore* core);

/*
 * Samples once and writes the frame to *out. The frame and its readings are owned by the core
 * and stay valid until the next vt_tick or vt_destroy (see the header comment).
 * While the activity is VT_PAUSED the call returns VT_OK with the previous frame and takes no
 * sample. Before the first frame, *out has readings NULL and count 0.
 * The settings role returns VT_ERR_UNSUPPORTED.
 */
VtStatus  vt_tick(VtCore* core, uint64_t mono_ms, int64_t wall_ms, int32_t utc_offset_min, const VtFrame** out);

/* Sets the activity. VT_PAUSED flushes history and records a gap. */
VtStatus  vt_set_activity(VtCore* core, VtActivity activity);

/* Sets the open panel to a module code, or NULL for none. */
VtStatus  vt_set_panel(VtCore* core, const char* module_or_null);

/* Sets the decimal and group separators used by the formatted text. */
VtStatus  vt_set_locale(VtCore* core, const char* decimal_sep, const char* group_sep);

/*
 * Writes the tray layout as JSON to *out (buffer owned by the caller; free with vt_buffer_free).
 * Shape: {"layout_revision": 7, "slots": [{"slot": 0, "indicator": "cpu", "label": "CPU",
 * "style": "number", "module": "cpu", "alert_color": true}, ...]}
 */
VtStatus  vt_layout(VtCore* core, VtBuffer* out);

/*
 * Writes the JSON for the open panel to *out (free with vt_buffer_free). The envelope is
 * {"module", "hero", "subtitle", "numbers", "processes"}; each module fills its own "numbers" keys.
 */
VtStatus  vt_panel_details(VtCore* core, VtBuffer* out);

/*
 * Writes a binary history response to *out (free with vt_buffer_free).
 * series_csv is a comma-separated list of series keys; range_s is the time range in seconds;
 * bars is the number of bars requested.
 *
 * Response layout (byte order as in history.vtr: little-endian):
 *   u32 bars, u32 series, i64 start_wall_ms, u32 step_ms, u32 flags (24 bytes),
 *   then for each series, bars pairs of f32 avg and f32 max (NaN = gap),
 *   then f32 period_peak per series,
 *   then f32 period_min per series (lowest finite source-bucket average in the window),
 *   then f32 period_avg per series (mean of the finite source-bucket averages in the window).
 * period_min and period_avg are NaN when the window has no valid source bucket.
 * flags bit 0 (value 1) means the period_min and period_avg arrays are present. The core always
 * sets it; a reader rejects a reply without it.
 * Size: 24 + series * (bars * 8 + 12) bytes.
 */
VtStatus  vt_history_query(VtCore* core, const char* series_csv, uint32_t range_s, uint32_t bars, VtBuffer* out);

/* Writes the capabilities as JSON to *out, same shape as capabilities.json (free with vt_buffer_free). VT_ERR_IO when the settings role has no readable, valid capabilities.json yet; *out stays empty. */
VtStatus  vt_capabilities(VtCore* core, VtBuffer* out);

/* Writes the current settings as JSON to *out (free with vt_buffer_free). */
VtStatus  vt_settings_get(VtCore* core, VtBuffer* out);

/*
 * Applies a JSON patch to the settings. A rejected patch returns VT_ERR_VALIDATION and, when
 * out_error_or_null is not NULL, writes an error object to it (free with vt_buffer_free), e.g.
 * {"field": "indicators[2].warn", "code": "out_of_range", "min": 0, "max": 100}. out_error_or_null
 * is overwritten on every call. A settings.json that cannot be read or written returns VT_ERR_IO and
 * leaves the settings in memory unchanged. A NULL or non-UTF-8 patch, or one longer than 64 KiB,
 * returns VT_ERR_INVALID_ARGUMENT.
 */
VtStatus  vt_settings_update(VtCore* core, const char* patch_json, VtBuffer* out_error_or_null);

/* Reloads settings from disk. */
VtStatus  vt_settings_reload(VtCore* core);

/* Writes the update check URL to out_url (free with vt_buffer_free). Empty while the build has no repository: "not configured", no request. */
VtStatus  vt_update_request(VtCore* core, VtBuffer* out_url);

/*
 * Passes the HTTP answer for the update check back and writes the UpdateOutcome JSON to out_json.
 * VT_ERR_INVALID_ARGUMENT when body is NULL with len above 0, when len is above 1 MiB, or when the
 * running version cannot be evaluated (not a strict version, or longer than 64 bytes).
 */
VtStatus  vt_update_evaluate(VtCore* core, uint16_t http_status, const uint8_t* body, size_t len, int64_t now_ms, VtBuffer* out_json);

/* Writes 1 to *out_show once per install, then 0. The flag is persisted in state.json. */
VtStatus  vt_take_first_run_hint(VtCore* core, uint8_t* out_show);

/* Writes the pending diagnostic lines to *out as JSON lines (free with vt_buffer_free). */
VtStatus  vt_diagnostics_drain(VtCore* core, VtBuffer* out);

/* Releases a buffer written by the core. Call it once for each written buffer. */
void      vt_buffer_free(VtBuffer* buffer);

#ifdef __cplusplus
}
#endif

#endif /* VITALIS_CORE_H */
