//! C ABI exports consumed by the native shells through `include/vitalis_core.h`.
//!
//! Every export is `extern "C"` and runs inside `guarded`, so that a panic becomes `VT_ERR_PANIC`
//! and never unwinds into the caller. Every handle argument is resolved before it is used. Handles
//! are registered in a process-wide set when `vt_create` makes them and removed by `vt_destroy`: a
//! pointer that is not in the set is reported as `VT_ERR_INVALID_HANDLE` without being read, so a
//! second destroy or a call after destroy is detected, for as long as the address has not been
//! reused by a new handle.
//!
//! Buffers: an output `VtBuffer` is cleared when the call starts. The core writes it only on
//! success, as a Rust-owned boxed slice that `vt_buffer_free` releases exactly once. A failed call
//! therefore leaves an empty buffer behind.
//!
//! Two calls take no time argument in the header: `vt_weather_response` and `vt_history_query`. They
//! use the wall-clock time of the last successful `vt_tick`. `vt_geocode_request` takes no language
//! argument either: the decimal separator selects it, `.` for English and anything else for
//! Portuguese, the fallback of architecture Decision 9.

use std::collections::BTreeSet;
use std::ffi::c_char;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::path::PathBuf;
use std::ptr;
use std::slice;
use std::str;
use std::sync::{Mutex, MutexGuard, PoisonError};

use serde::Deserialize;
use vitalis_sensors::Sampler;

#[cfg(windows)]
use vitalis_sensors::windows::WindowsSampler;

use crate::catalog::Module;
use crate::engine::{Activity, Core, CoreError, CoreOptions, Os, Role};
use crate::frame::VtFrame;
use crate::panel;

/// The ABI version: `VT_CORE_ABI_VERSION` in `include/vitalis_core.h`.
pub const VT_CORE_ABI_VERSION: u32 = 1;

/// `VtStatus` of the header. The header declares an enum; the Rust side uses the integer type that
/// the C enum has, so that an unknown value from the other side is never undefined behavior.
pub type VtStatus = i32;
pub const VT_OK: VtStatus = 0;
pub const VT_ERR_INVALID_ARGUMENT: VtStatus = 1;
pub const VT_ERR_INVALID_HANDLE: VtStatus = 2;
pub const VT_ERR_VALIDATION: VtStatus = 3;
pub const VT_ERR_IO: VtStatus = 4;
pub const VT_ERR_PANIC: VtStatus = 5;
pub const VT_ERR_UNSUPPORTED: VtStatus = 6;

/// `VtActivity` of the header, with the same integer convention as [`VtStatus`].
pub type VtActivity = i32;
pub const VT_ACTIVE: VtActivity = 0;
pub const VT_PAUSED: VtActivity = 1;

/// The handle behind `VtCore*`: the core and what the C ABI keeps between calls.
pub struct VtCore {
    core: Core,
    /// Wall time of the last successful `vt_tick`, used by the calls that take no time.
    last_wall_ms: i64,
    /// Language of the place search, chosen from the decimal separator.
    language: &'static str,
}

/// `VtBuffer` of the header: a byte range. Once the core writes it, the caller owns it until
/// `vt_buffer_free`.
#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct VtBuffer {
    pub data: *const u8,
    pub len: usize,
}

/// Longest options JSON that `vt_create` accepts.
const MAX_OPTIONS_BYTES: usize = 64 * 1024;
/// Longest text argument (patch, series list, place name, separator) that a call reads.
const MAX_TEXT_BYTES: usize = 64 * 1024;
/// Longest HTTP body that a response call accepts.
const MAX_BODY_BYTES: usize = 1024 * 1024;

/// The C string returned by `vt_core_version`: the package version with its terminating NUL.
static VERSION_CSTR: &[u8] = concat!(env!("CARGO_PKG_VERSION"), "\0").as_bytes();

/// Addresses of the handles that are alive. `vt_create` adds one and `vt_destroy` removes it.
static LIVE_HANDLES: Mutex<BTreeSet<usize>> = Mutex::new(BTreeSet::new());

fn live_handles() -> MutexGuard<'static, BTreeSet<usize>> {
    LIVE_HANDLES.lock().unwrap_or_else(PoisonError::into_inner)
}

/// Runs the body of an export and turns its outcome into a status. A panic is caught and reported as
/// `VT_ERR_PANIC`.
fn guarded(operation: impl FnOnce() -> Result<(), VtStatus>) -> VtStatus {
    match catch_unwind(AssertUnwindSafe(operation)) {
        Ok(Ok(())) => VT_OK,
        Ok(Err(status)) => status,
        Err(_) => VT_ERR_PANIC,
    }
}

/// The `void` counterpart of [`guarded`]: a panic is caught and dropped.
fn guarded_void(operation: impl FnOnce()) {
    let _ = catch_unwind(AssertUnwindSafe(operation));
}

/// The status of a core error.
fn status_of(error: &CoreError) -> VtStatus {
    match error {
        CoreError::InvalidArgument(_) => VT_ERR_INVALID_ARGUMENT,
        CoreError::Validation(_) => VT_ERR_VALIDATION,
        CoreError::Io(_) => VT_ERR_IO,
        CoreError::Unsupported => VT_ERR_UNSUPPORTED,
    }
}

/// Resolves a handle argument. NULL is an invalid argument; a pointer that is not a live handle is an
/// invalid handle and is not read.
///
/// # Safety
/// A non-null `core` must be a pointer returned by `vt_create`, and no other call may run on that
/// handle at the same time.
unsafe fn resolve<'a>(core: *mut VtCore) -> Result<&'a mut VtCore, VtStatus> {
    if core.is_null() {
        return Err(VT_ERR_INVALID_ARGUMENT);
    }
    if !live_handles().contains(&(core as usize)) {
        return Err(VT_ERR_INVALID_HANDLE);
    }
    Ok(&mut *core)
}

/// Clears an output buffer. NULL is left alone.
///
/// # Safety
/// `out` must be NULL or point to a writable `VtBuffer`.
unsafe fn clear_buffer(out: *mut VtBuffer) {
    if let Some(buffer) = out.as_mut() {
        buffer.data = ptr::null();
        buffer.len = 0;
    }
}

/// Hands `bytes` to the caller as a Rust-owned buffer. NULL is left alone.
///
/// # Safety
/// `out` must be NULL or point to a writable `VtBuffer`.
unsafe fn finish_buffer(out: *mut VtBuffer, bytes: Vec<u8>) {
    if let Some(buffer) = out.as_mut() {
        let boxed = bytes.into_boxed_slice();
        buffer.len = boxed.len();
        buffer.data = Box::into_raw(boxed).cast::<u8>().cast_const();
    }
}

/// Runs a call that writes one buffer. `out` must not be NULL; it is cleared first. `produce` runs
/// only for a live handle, and its bytes are written only when it succeeds.
///
/// # Safety
/// The safety conditions of [`resolve`] and [`clear_buffer`] apply to `core` and `out`.
unsafe fn write_buffer(
    core: *mut VtCore,
    out: *mut VtBuffer,
    produce: impl FnOnce(&mut VtCore) -> Result<Vec<u8>, VtStatus>,
) -> Result<(), VtStatus> {
    if out.is_null() {
        return Err(VT_ERR_INVALID_ARGUMENT);
    }
    clear_buffer(out);
    let handle = resolve(core)?;
    let bytes = produce(handle)?;
    finish_buffer(out, bytes);
    Ok(())
}

/// Reads a NUL-terminated UTF-8 string of at most `limit` bytes. NULL, a longer string and invalid
/// UTF-8 are invalid arguments.
///
/// # Safety
/// `text` must be NULL or point to a NUL-terminated string that stays valid during the call. The scan
/// reads no byte past index `limit`.
unsafe fn read_text<'a>(text: *const c_char, limit: usize) -> Result<&'a str, VtStatus> {
    if text.is_null() {
        return Err(VT_ERR_INVALID_ARGUMENT);
    }
    let bytes = text.cast::<u8>();
    let mut length = 0;
    while *bytes.add(length) != 0 {
        length += 1;
        if length > limit {
            return Err(VT_ERR_INVALID_ARGUMENT);
        }
    }
    let content = slice::from_raw_parts(bytes, length);
    str::from_utf8(content).map_err(|_| VT_ERR_INVALID_ARGUMENT)
}

/// Reads a decimal or group separator: a non-empty text.
///
/// # Safety
/// The safety conditions of [`read_text`] apply to `text`.
unsafe fn read_separator<'a>(text: *const c_char) -> Result<&'a str, VtStatus> {
    let value = read_text(text, MAX_TEXT_BYTES)?;
    if value.is_empty() {
        Err(VT_ERR_INVALID_ARGUMENT)
    } else {
        Ok(value)
    }
}

/// Reads an HTTP body of `len` bytes. An empty body may be NULL.
///
/// # Safety
/// `body` must be NULL only when `len` is 0, and otherwise point to `len` readable bytes.
unsafe fn read_body<'a>(body: *const u8, len: usize) -> Result<&'a [u8], VtStatus> {
    if len == 0 {
        return Ok(&[]);
    }
    if body.is_null() || len > MAX_BODY_BYTES {
        return Err(VT_ERR_INVALID_ARGUMENT);
    }
    Ok(slice::from_raw_parts(body, len))
}

/// The options of `vt_create`. Every key is required and unknown keys are refused.
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct OptionsWire {
    data_dir: String,
    role: RoleWire,
    decimal_sep: String,
    group_sep: String,
    os: OsWire,
}

#[derive(Deserialize)]
#[serde(rename_all = "lowercase")]
enum RoleWire {
    Resident,
    Settings,
}

#[derive(Deserialize)]
#[serde(rename_all = "lowercase")]
enum OsWire {
    Windows,
    Macos,
}

/// Parses the options of `vt_create`, with the language of the place search.
fn parse_options(text: &str) -> Result<(CoreOptions, &'static str), VtStatus> {
    if text.len() > MAX_OPTIONS_BYTES {
        return Err(VT_ERR_INVALID_ARGUMENT);
    }
    let wire: OptionsWire = serde_json::from_str(text).map_err(|_| VT_ERR_INVALID_ARGUMENT)?;
    if wire.data_dir.is_empty() || wire.decimal_sep.is_empty() || wire.group_sep.is_empty() {
        return Err(VT_ERR_INVALID_ARGUMENT);
    }
    let language = language_for(&wire.decimal_sep);
    let role = match wire.role {
        RoleWire::Resident => Role::Resident,
        RoleWire::Settings => Role::Settings,
    };
    let os = match wire.os {
        OsWire::Windows => Os::Windows,
        OsWire::Macos => Os::Macos,
    };
    let options = CoreOptions {
        data_dir: PathBuf::from(wire.data_dir),
        role,
        decimal_sep: wire.decimal_sep,
        group_sep: wire.group_sep,
        os,
    };
    Ok((options, language))
}

/// The language of the place search. The header has no language argument, so the decimal separator
/// decides: `.` is English (en-US), and any other separator falls back to Portuguese (pt-BR).
fn language_for(decimal_sep: &str) -> &'static str {
    if decimal_sep.starts_with('.') {
        "en"
    } else {
        "pt"
    }
}

/// The sampler of the resident role on this platform. The settings role takes none.
#[cfg(windows)]
fn platform_sampler(role: Role) -> Result<Option<Box<dyn Sampler>>, VtStatus> {
    match role {
        Role::Settings => Ok(None),
        Role::Resident => Ok(Some(Box::new(WindowsSampler::new()))),
    }
}

/// The resident role has no sampler on this platform yet; the macOS sampler is a later phase.
#[cfg(not(windows))]
fn platform_sampler(role: Role) -> Result<Option<Box<dyn Sampler>>, VtStatus> {
    match role {
        Role::Settings => Ok(None),
        Role::Resident => Err(VT_ERR_UNSUPPORTED),
    }
}

/// Makes a handle from `options_json`, with the sampler that `make_sampler` gives for its role, and
/// registers it as alive.
fn create_handle(
    options_json: &str,
    make_sampler: impl FnOnce(Role) -> Result<Option<Box<dyn Sampler>>, VtStatus>,
) -> Result<*mut VtCore, VtStatus> {
    let (options, language) = parse_options(options_json)?;
    let sampler = make_sampler(options.role)?;
    let core = Core::new(options, sampler).map_err(|error| status_of(&error))?;
    let handle = Box::into_raw(Box::new(VtCore {
        core,
        last_wall_ms: 0,
        language,
    }));
    live_handles().insert(handle as usize);
    Ok(handle)
}

/// Makes a handle with `sampler` as its sampler, for the Rust tests, which use a fake sampler. The C
/// ABI has no such argument. The settings role ignores the sampler.
#[doc(hidden)]
pub fn create_with_sampler(
    options_json: &str,
    sampler: Box<dyn Sampler>,
) -> Result<*mut VtCore, VtStatus> {
    create_handle(options_json, |_| Ok(Some(sampler)))
}

/// Returns the ABI version implemented by this library.
#[no_mangle]
pub extern "C" fn vt_abi_version() -> u32 {
    VT_CORE_ABI_VERSION
}

/// Returns the core version as a static NUL-terminated string. The caller must not free it.
#[no_mangle]
pub extern "C" fn vt_core_version() -> *const c_char {
    VERSION_CSTR.as_ptr().cast()
}

/// Creates a handle for the options in `options_json` (UTF-8 JSON, at most 64 KiB) and writes it to
/// `*out`. On failure `*out` stays NULL.
///
/// # Safety
/// `options_json` must be NULL or a NUL-terminated string that stays valid during the call, and `out`
/// must point to a writable pointer.
#[no_mangle]
pub unsafe extern "C" fn vt_create(options_json: *const c_char, out: *mut *mut VtCore) -> VtStatus {
    guarded(|| {
        if out.is_null() {
            return Err(VT_ERR_INVALID_ARGUMENT);
        }
        *out = ptr::null_mut();
        let text = read_text(options_json, MAX_OPTIONS_BYTES)?;
        *out = create_handle(text, platform_sampler)?;
        Ok(())
    })
}

/// Releases a handle and flushes its history and state. NULL and a handle that is not alive are
/// ignored.
///
/// # Safety
/// `core` must be NULL or a pointer returned by `vt_create`, and no other call may run on it.
#[no_mangle]
pub unsafe extern "C" fn vt_destroy(core: *mut VtCore) {
    guarded_void(|| {
        if !live_handles().remove(&(core as usize)) {
            return;
        }
        let mut handle = Box::from_raw(core);
        handle.core.close();
    });
}

/// Samples once and writes the frame to `*out`. The frame and its readings stay valid until the next
/// `vt_tick` or `vt_destroy` on the same handle.
///
/// # Safety
/// `core` must be a live handle and `out` a writable pointer.
#[no_mangle]
pub unsafe extern "C" fn vt_tick(
    core: *mut VtCore,
    mono_ms: u64,
    wall_ms: i64,
    utc_offset_min: i32,
    out: *mut *const VtFrame,
) -> VtStatus {
    guarded(|| {
        if out.is_null() {
            return Err(VT_ERR_INVALID_ARGUMENT);
        }
        *out = ptr::null();
        let handle = resolve(core)?;
        let frame = handle
            .core
            .tick(mono_ms, wall_ms, utc_offset_min)
            .map_err(|error| status_of(&error))?;
        handle.last_wall_ms = wall_ms;
        *out = frame as *const VtFrame;
        Ok(())
    })
}

/// Sets the activity. `VT_PAUSED` flushes the history and records a gap.
///
/// # Safety
/// `core` must be a live handle.
#[no_mangle]
pub unsafe extern "C" fn vt_set_activity(core: *mut VtCore, activity: VtActivity) -> VtStatus {
    guarded(|| {
        let handle = resolve(core)?;
        let activity = match activity {
            VT_ACTIVE => Activity::Active,
            VT_PAUSED => Activity::Paused,
            _ => return Err(VT_ERR_INVALID_ARGUMENT),
        };
        handle.core.set_activity(activity);
        Ok(())
    })
}

/// Sets the open panel to a module code, or NULL for none. An unknown code is an invalid argument.
///
/// # Safety
/// `core` must be a live handle; `module_or_null` must be NULL or a NUL-terminated string.
#[no_mangle]
pub unsafe extern "C" fn vt_set_panel(
    core: *mut VtCore,
    module_or_null: *const c_char,
) -> VtStatus {
    guarded(|| {
        let handle = resolve(core)?;
        let module = if module_or_null.is_null() {
            None
        } else {
            let code = read_text(module_or_null, MAX_TEXT_BYTES)?;
            Some(Module::from_str(code).ok_or(VT_ERR_INVALID_ARGUMENT)?)
        };
        handle.core.set_panel(module);
        Ok(())
    })
}

/// Sets the decimal and group separators used by the formatted text. Both must be non-empty.
///
/// # Safety
/// `core` must be a live handle; both separators must be NUL-terminated strings.
#[no_mangle]
pub unsafe extern "C" fn vt_set_locale(
    core: *mut VtCore,
    decimal_sep: *const c_char,
    group_sep: *const c_char,
) -> VtStatus {
    guarded(|| {
        let handle = resolve(core)?;
        let decimal = read_separator(decimal_sep)?;
        let group = read_separator(group_sep)?;
        handle.core.set_locale(decimal, group);
        handle.language = language_for(decimal);
        Ok(())
    })
}

/// Writes the tray layout as JSON to `*out`. Free it with `vt_buffer_free`.
///
/// # Safety
/// `core` must be a live handle and `out` a writable buffer.
#[no_mangle]
pub unsafe extern "C" fn vt_layout(core: *mut VtCore, out: *mut VtBuffer) -> VtStatus {
    guarded(|| {
        write_buffer(core, out, |handle| {
            Ok(handle.core.layout_json().into_bytes())
        })
    })
}

/// Writes the JSON of the open panel to `*out`. Free it with `vt_buffer_free`.
///
/// # Safety
/// `core` must be a live handle and `out` a writable buffer.
#[no_mangle]
pub unsafe extern "C" fn vt_panel_details(core: *mut VtCore, out: *mut VtBuffer) -> VtStatus {
    guarded(|| {
        write_buffer(core, out, |handle| {
            Ok(panel::details_json(&handle.core).into_bytes())
        })
    })
}

/// Writes the binary history response of contracts.md to `*out`. The range ends at the time of the
/// last tick. Free it with `vt_buffer_free`.
///
/// # Safety
/// `core` must be a live handle; `series_csv` must be a NUL-terminated string; `out` a writable buffer.
#[no_mangle]
pub unsafe extern "C" fn vt_history_query(
    core: *mut VtCore,
    series_csv: *const c_char,
    range_s: u32,
    bars: u32,
    out: *mut VtBuffer,
) -> VtStatus {
    guarded(|| {
        write_buffer(core, out, |handle| {
            let series = read_text(series_csv, MAX_TEXT_BYTES)?;
            handle
                .core
                .history_query(series, range_s, bars, handle.last_wall_ms)
                .map_err(|error| status_of(&error))
        })
    })
}

/// Writes the capabilities as JSON to `*out`. Free it with `vt_buffer_free`.
///
/// # Safety
/// `core` must be a live handle and `out` a writable buffer.
#[no_mangle]
pub unsafe extern "C" fn vt_capabilities(core: *mut VtCore, out: *mut VtBuffer) -> VtStatus {
    guarded(|| {
        write_buffer(core, out, |handle| {
            Ok(handle.core.capabilities_json().into_bytes())
        })
    })
}

/// Writes the current settings as JSON to `*out`. Free it with `vt_buffer_free`.
///
/// # Safety
/// `core` must be a live handle and `out` a writable buffer.
#[no_mangle]
pub unsafe extern "C" fn vt_settings_get(core: *mut VtCore, out: *mut VtBuffer) -> VtStatus {
    guarded(|| {
        write_buffer(core, out, |handle| {
            Ok(handle.core.settings_json().into_bytes())
        })
    })
}

/// Applies a JSON patch to the settings. On `VT_ERR_VALIDATION`, a non-NULL `out_error_or_null`
/// receives the error object (free it with `vt_buffer_free`); it is cleared on every call.
///
/// # Safety
/// `core` must be a live handle; `patch_json` a NUL-terminated string; `out_error_or_null` NULL or a
/// writable buffer.
#[no_mangle]
pub unsafe extern "C" fn vt_settings_update(
    core: *mut VtCore,
    patch_json: *const c_char,
    out_error_or_null: *mut VtBuffer,
) -> VtStatus {
    guarded(|| {
        clear_buffer(out_error_or_null);
        let handle = resolve(core)?;
        let patch = read_text(patch_json, MAX_TEXT_BYTES)?;
        match handle.core.settings_update(patch) {
            Ok(()) => Ok(()),
            Err(CoreError::Validation(error)) => {
                finish_buffer(out_error_or_null, error.to_json().into_bytes());
                Err(VT_ERR_VALIDATION)
            }
            Err(other) => Err(status_of(&other)),
        }
    })
}

/// Reloads the settings from disk.
///
/// # Safety
/// `core` must be a live handle.
#[no_mangle]
pub unsafe extern "C" fn vt_settings_reload(core: *mut VtCore) -> VtStatus {
    guarded(|| {
        let handle = resolve(core)?;
        handle.core.settings_reload();
        Ok(())
    })
}

/// Writes the weather request URL to `out_url`. With no place chosen, or with weather off, the
/// buffer is empty and the status is `VT_OK`: no request is needed. Call it after a frame with
/// `VT_FRAME_WEATHER_DUE`. Free it with `vt_buffer_free`.
///
/// # Safety
/// `core` must be a live handle and `out_url` a writable buffer.
#[no_mangle]
pub unsafe extern "C" fn vt_weather_request(core: *mut VtCore, out_url: *mut VtBuffer) -> VtStatus {
    guarded(|| {
        write_buffer(core, out_url, |handle| {
            Ok(handle
                .core
                .weather_request_url()
                .unwrap_or_default()
                .into_bytes())
        })
    })
}

/// Passes the HTTP answer of the weather request back to the core.
///
/// # Safety
/// `core` must be a live handle; `body` must be NULL only when `len` is 0, else `len` readable bytes.
#[no_mangle]
pub unsafe extern "C" fn vt_weather_response(
    core: *mut VtCore,
    http_status: u16,
    body: *const u8,
    len: usize,
) -> VtStatus {
    guarded(|| {
        let handle = resolve(core)?;
        let body = read_body(body, len)?;
        handle
            .core
            .weather_response(http_status, body, handle.last_wall_ms);
        Ok(())
    })
}

/// Writes the place search URL for `query` to `out_url`. An empty or too long name is an invalid
/// argument. Free it with `vt_buffer_free`.
///
/// # Safety
/// `core` must be a live handle; `query` a NUL-terminated string; `out_url` a writable buffer.
#[no_mangle]
pub unsafe extern "C" fn vt_geocode_request(
    core: *mut VtCore,
    query: *const c_char,
    out_url: *mut VtBuffer,
) -> VtStatus {
    guarded(|| {
        write_buffer(core, out_url, |handle| {
            let name = read_text(query, MAX_TEXT_BYTES)?;
            handle
                .core
                .geocode_request_url(name, handle.language)
                .map(String::into_bytes)
                .map_err(|error| status_of(&error))
        })
    })
}

/// Passes the HTTP answer of the place search back and writes the places as JSON to
/// `out_places_json`. A status other than 200 is an invalid argument. Free it with `vt_buffer_free`.
///
/// # Safety
/// `core` must be a live handle; `body` must be NULL only when `len` is 0; `out_places_json` must be
/// a writable buffer.
#[no_mangle]
pub unsafe extern "C" fn vt_geocode_response(
    core: *mut VtCore,
    http_status: u16,
    body: *const u8,
    len: usize,
    out_places_json: *mut VtBuffer,
) -> VtStatus {
    guarded(|| {
        write_buffer(core, out_places_json, |handle| {
            let body = read_body(body, len)?;
            handle
                .core
                .geocode_response(http_status, body)
                .map(String::into_bytes)
                .map_err(|error| status_of(&error))
        })
    })
}

/// Passes the HTTP answer of the release check back and writes the outcome as JSON to `out_json`.
/// Free it with `vt_buffer_free`.
///
/// # Safety
/// `core` must be a live handle; `body` must be NULL only when `len` is 0; `out_json` must be a
/// writable buffer.
#[no_mangle]
pub unsafe extern "C" fn vt_update_evaluate(
    core: *mut VtCore,
    http_status: u16,
    body: *const u8,
    len: usize,
    now_ms: i64,
    out_json: *mut VtBuffer,
) -> VtStatus {
    guarded(|| {
        write_buffer(core, out_json, |handle| {
            let body = read_body(body, len)?;
            handle
                .core
                .update_evaluate(http_status, body, now_ms)
                .map(String::into_bytes)
                .map_err(|error| status_of(&error))
        })
    })
}

/// Writes 1 to `*out_show` once per install, then 0.
///
/// # Safety
/// `core` must be a live handle and `out_show` a writable byte.
#[no_mangle]
pub unsafe extern "C" fn vt_take_first_run_hint(core: *mut VtCore, out_show: *mut u8) -> VtStatus {
    guarded(|| {
        if out_show.is_null() {
            return Err(VT_ERR_INVALID_ARGUMENT);
        }
        let handle = resolve(core)?;
        *out_show = u8::from(handle.core.take_first_run_hint());
        Ok(())
    })
}

/// Writes the pending diagnostic lines to `*out` as JSON lines. Free it with `vt_buffer_free`.
///
/// # Safety
/// `core` must be a live handle and `out` a writable buffer.
#[no_mangle]
pub unsafe extern "C" fn vt_diagnostics_drain(core: *mut VtCore, out: *mut VtBuffer) -> VtStatus {
    guarded(|| write_buffer(core, out, |handle| Ok(handle.core.diagnostics_drain())))
}

/// Releases a buffer written by the core and clears its fields, so a second call does nothing. A
/// NULL pointer or an empty buffer is ignored.
///
/// # Safety
/// `buffer` must be NULL or point to a `VtBuffer` that the core wrote and that is not freed yet.
#[no_mangle]
pub unsafe extern "C" fn vt_buffer_free(buffer: *mut VtBuffer) {
    guarded_void(|| {
        let Some(slot) = buffer.as_mut() else {
            return;
        };
        if !slot.data.is_null() {
            let owned = ptr::slice_from_raw_parts_mut(slot.data.cast_mut(), slot.len);
            drop(Box::from_raw(owned));
        }
        slot.data = ptr::null();
        slot.len = 0;
    });
}
