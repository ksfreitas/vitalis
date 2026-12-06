//! Frame rate readings from ETW.
//!
//! The frame rate (FR-003b, F3) is the presents per second of the foreground process, read from the
//! `Microsoft-Windows-DxgKrnl` provider in a real-time ETW session named `Vitalis-FPS`. It is an
//! optional reading: the session, its consumer thread and the provider exist only between
//! `set_enabled(true)` and `set_enabled(false)` (FR-029, architecture Decision 4). Nothing is left
//! behind: `set_enabled(false)` and `Drop` stop the session and join the thread.
//!
//! Event used: `Present_Info`, event ID `0x00b8` (version 1), keyword `Present` (bit 27, `0x0800_0000`).
//! DxgKrnl writes one `Present_Info` per present, so one event counts one frame. `Flip_Info` (`0x00a8`),
//! `Blit_Info` (`0x00a6`) and `PresentHistory_Start` and `PresentHistory_Info` (`0x00ab` and `0x00ac`)
//! are not counted, because one frame emits several of them and counting them would double the rate.
//! The IDs come from PresentMon's generated header `PresentData/ETW/Microsoft_Windows_DxgKrnl.h`.
//!
//! Only the process ID in the event header counts, and only for the process that owns the foreground
//! window. The desktop shell (`explorer.exe`) and Vitalis itself are skipped. The target process is
//! chosen on each `latest()` call, once per tick.
//!
//! Clock: the session uses the system time clock (`ClientContext` 2), so the event timestamps are FILETIME
//! units of 100 ns, and `latest()` reads the same clock with `GetSystemTimePreciseAsFileTime`.
//!
//! Threading: the callback runs on the consumer thread and updates a [`PresentWindow`] behind a mutex.
//! The lock is held for a few nanoseconds per event. Separate atomics would race at the window
//! roll-over, which needs the timestamp and the target process together.
//!
//! Errors: without the "Performance Log Users" group the reading reports `NeedsPerfLogUsers` and no
//! session is started. A failed `StartTraceW` with access denied gives the same reason. Other failures
//! to start or enable the session, and a consumer thread that ends early, report `UnsupportedOs`.

use std::ffi::c_void;
use std::iter::once;
use std::mem::size_of;
use std::ptr::{null, null_mut};
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};
use std::thread::JoinHandle;

use windows_sys::core::GUID;
use windows_sys::Win32::Foundation::{CloseHandle, LocalFree, ERROR_ACCESS_DENIED, FILETIME};
use windows_sys::Win32::Security::Authorization::ConvertStringSidToSidW;
use windows_sys::Win32::Security::CheckTokenMembership;
use windows_sys::Win32::System::Diagnostics::Etw::{
    CloseTrace, ControlTraceW, EnableTraceEx2, OpenTraceW, ProcessTrace, StartTraceW,
    CONTROLTRACE_HANDLE, EVENT_CONTROL_CODE_ENABLE_PROVIDER, EVENT_RECORD,
    EVENT_TRACE_CONTROL_STOP, EVENT_TRACE_LOGFILEW, EVENT_TRACE_LOGFILEW_0, EVENT_TRACE_LOGFILEW_1,
    EVENT_TRACE_PROPERTIES, EVENT_TRACE_REAL_TIME_MODE, PROCESSTRACE_HANDLE,
    PROCESS_TRACE_MODE_EVENT_RECORD, PROCESS_TRACE_MODE_REAL_TIME, WNODE_FLAG_TRACED_GUID,
};
use windows_sys::Win32::System::SystemInformation::GetSystemTimePreciseAsFileTime;
use windows_sys::Win32::System::Threading::{
    GetCurrentProcessId, OpenProcess, QueryFullProcessImageNameW, PROCESS_QUERY_LIMITED_INFORMATION,
};
use windows_sys::Win32::UI::WindowsAndMessaging::{GetForegroundWindow, GetWindowThreadProcessId};

use crate::{FpsReading, Reason, Sampled};

/// Name of the real-time session. A session with this name left by an earlier crash is stopped at start.
const SESSION_NAME: &str = "Vitalis-FPS";

/// The `Microsoft-Windows-DxgKrnl` provider, {802EC45A-1E99-4B83-9920-87C98277BA9D}.
const DXGKRNL_PROVIDER: GUID = GUID {
    data1: 0x802E_C45A,
    data2: 0x1E99,
    data3: 0x4B83,
    data4: [0x99, 0x20, 0x87, 0xC9, 0x82, 0x77, 0xBA, 0x9D],
};

/// `Present_Info` of `Microsoft-Windows-DxgKrnl`. See the module documentation.
const PRESENT_INFO_EVENT_ID: u16 = 0x00b8;

/// The `Present` keyword of DxgKrnl (bit 27). Enabling only this bit keeps the session small.
const PRESENT_KEYWORD: u64 = 0x0800_0000;

/// Verbose level, so that every level of the `Present` keyword is delivered.
const TRACE_LEVEL_VERBOSE: u8 = 5;

/// Real-time buffers of 64 KiB, four of them, delivered once a second.
const BUFFER_SIZE_KB: u32 = 64;
const BUFFER_COUNT: u32 = 4;
const FLUSH_TIMER_SECONDS: u32 = 1;

/// Ticks per second of the event timestamps and of [`system_time_now`]: FILETIME units of 100 ns.
const TICKS_PER_SECOND: u64 = 10_000_000;

/// A reading goes to 0 when no window has closed for this many seconds (no presents). The event delivery
/// lag measured on this machine reached about 2 s (the session flushes once a second), so the limit is
/// generous: a window can close late without a false 0.
const STALE_WINDOWS: u64 = 5;

/// Desktop shell images whose windows are never counted. The names are compared without case.
const DESKTOP_SHELL_IMAGES: [&str; 3] = ["explorer.exe", "vitalis.exe", "vitalissettings.exe"];

/// `INVALID_PROCESSTRACE_HANDLE`, returned by `OpenTraceW` on failure.
const INVALID_TRACE_HANDLE: u64 = u64::MAX;

/// Counts the presents of one process in one-second windows, from the event timestamps.
///
/// A window is closed by the first event at or after its end. A window with no events reads 0, and so
/// does a process that is not the target. The reading is the count of the last closed window, and it
/// goes stale to 0 when no window has closed for [`STALE_WINDOWS`] seconds.
#[derive(Debug)]
pub(crate) struct PresentWindow {
    /// Ticks per second of the timestamps (FILETIME units).
    ticks_per_second: u64,
    /// The process whose presents are counted. `None` counts nothing.
    target: Option<u32>,
    /// Start tick of the open window, or `None` before its first event.
    window_start: Option<u64>,
    /// Presents in the open window.
    count: u32,
    /// End tick and presents of the last closed window.
    last_closed: Option<(u64, f32)>,
}

impl PresentWindow {
    /// Creates an empty window that counts nothing until a target is set.
    pub(crate) fn new(ticks_per_second: u64) -> Self {
        PresentWindow {
            ticks_per_second: ticks_per_second.max(1),
            target: None,
            window_start: None,
            count: 0,
            last_closed: None,
        }
    }

    /// Sets the process to count. A different process drops the open window and the last reading.
    pub(crate) fn set_target(&mut self, pid: Option<u32>) {
        if self.target != pid {
            self.target = pid;
            self.window_start = None;
            self.count = 0;
            self.last_closed = None;
        }
    }

    /// Adds one present of `pid` at `ticks`. Events of other processes are ignored.
    pub(crate) fn record(&mut self, pid: u32, ticks: u64) {
        if self.target != Some(pid) {
            return;
        }
        let start = *self.window_start.get_or_insert(ticks);
        if ticks < start {
            // A timestamp before the open window stays in it, so the window never rolls back.
            self.count = self.count.saturating_add(1);
            return;
        }
        let seconds = (ticks - start) / self.ticks_per_second;
        if seconds >= 1 {
            // The window that ends at `closed_end` closed with `count` presents when it is the one
            // right before this event. Any windows before it that had no events read 0.
            let closed_end = start + seconds * self.ticks_per_second;
            let fps = if seconds == 1 { self.count } else { 0 };
            self.last_closed = Some((closed_end, fps as f32));
            self.window_start = Some(closed_end);
            self.count = 0;
        }
        self.count = self.count.saturating_add(1);
    }

    /// The presents of the last closed window, or 0 when no window has closed or the reading is stale.
    pub(crate) fn reading(&self, now: u64) -> f32 {
        match self.last_closed {
            Some((end, fps)) if now < end.saturating_add(STALE_WINDOWS * self.ticks_per_second) => {
                fps
            }
            _ => 0.0,
        }
    }
}

/// Where the foreground window and its process come from. The Windows implementation calls the
/// Win32 functions; tests use a fake.
pub(crate) trait ForegroundSource {
    /// Process ID of the foreground window's owner, or `None` when there is no foreground window.
    fn foreground_pid(&self) -> Option<u32>;

    /// Full image path of a process, or `None` when it cannot be read.
    fn image_name(&self, pid: u32) -> Option<String>;
}

/// The process to count for the foreground window. `None` when there is no foreground process, when
/// it is Vitalis itself (`own_pid`) or when it is the desktop shell.
pub(crate) fn foreground_target(source: &dyn ForegroundSource, own_pid: u32) -> Option<u32> {
    let pid = source
        .foreground_pid()
        .filter(|&pid| pid != 0 && pid != own_pid)?;
    match source.image_name(pid) {
        Some(path) if is_desktop_shell_image(&path) => None,
        _ => Some(pid),
    }
}

/// True when the image path belongs to the desktop shell or to Vitalis. The name is compared without
/// case and without the directory.
pub(crate) fn is_desktop_shell_image(path: &str) -> bool {
    let name = path.rsplit(['\\', '/']).next().unwrap_or(path);
    DESKTOP_SHELL_IMAGES
        .iter()
        .any(|shell| name.eq_ignore_ascii_case(shell))
}

/// Maps a `StartTraceW` error to the reason of the reading. Access denied means the user is not in
/// Performance Log Users. Other codes mean the provider cannot be used on this system.
pub(crate) fn start_error_reason(code: u32) -> Reason {
    if code == ERROR_ACCESS_DENIED {
        Reason::NeedsPerfLogUsers
    } else {
        Reason::UnsupportedOs
    }
}

/// True for the code that `ControlTraceW` returns when no session has the name.
#[cfg(test)]
pub(crate) fn is_missing_session(code: u32) -> bool {
    code == windows_sys::Win32::Foundation::ERROR_WMI_INSTANCE_NOT_FOUND
}

/// The session name as a NUL-terminated UTF-16 string.
pub(crate) fn session_name_wide() -> Vec<u16> {
    SESSION_NAME.encode_utf16().chain(once(0)).collect()
}

/// `EVENT_TRACE_PROPERTIES` with the session name placed right after it, in one allocation that is
/// aligned for the struct. It is passed to `StartTraceW` and `ControlTraceW`.
pub(crate) struct SessionProperties {
    words: Vec<u64>,
}

impl SessionProperties {
    /// Builds the properties for a session named `name` (NUL-terminated UTF-16).
    pub(crate) fn new(name: &[u16]) -> Self {
        let header_size = size_of::<EVENT_TRACE_PROPERTIES>();
        let total = header_size + name.len() * 2;
        // A Vec of u64 keeps the 8-byte alignment that the struct needs.
        let mut words = vec![0u64; total.div_ceil(8)];
        let mut header = EVENT_TRACE_PROPERTIES::default();
        header.Wnode.BufferSize = total as u32;
        header.Wnode.Flags = WNODE_FLAG_TRACED_GUID;
        // ClientContext 2 selects the system time clock (FILETIME, 100 ns units). On this Windows build
        // the event timestamps are in that unit, which the reading checks against `system_time_now`.
        header.Wnode.ClientContext = 2;
        header.LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
        header.BufferSize = BUFFER_SIZE_KB;
        header.MinimumBuffers = BUFFER_COUNT;
        header.MaximumBuffers = BUFFER_COUNT;
        header.FlushTimer = FLUSH_TIMER_SECONDS;
        header.LoggerNameOffset = header_size as u32;
        // SAFETY: `words` holds `total` bytes and is 8-byte aligned, the alignment of the header. The
        // header is written first, then the name is copied right after it, inside the same allocation.
        unsafe {
            let base = words.as_mut_ptr().cast::<u8>();
            std::ptr::write(base.cast::<EVENT_TRACE_PROPERTIES>(), header);
            std::ptr::copy_nonoverlapping(
                name.as_ptr().cast::<u8>(),
                base.add(header_size),
                name.len() * 2,
            );
        }
        SessionProperties { words }
    }

    /// The pointer that the ETW calls take.
    pub(crate) fn as_mut_ptr(&mut self) -> *mut EVENT_TRACE_PROPERTIES {
        self.words.as_mut_ptr().cast()
    }

    /// The header of the properties.
    #[cfg(test)]
    pub(crate) fn header(&self) -> &EVENT_TRACE_PROPERTIES {
        // SAFETY: the allocation starts with the header that `new` wrote, and it is 8-byte aligned.
        unsafe { &*self.words.as_ptr().cast::<EVENT_TRACE_PROPERTIES>() }
    }

    /// The `len` UTF-16 units of the session name stored after the header, with its NUL.
    #[cfg(test)]
    pub(crate) fn name_units(&self, len: usize) -> &[u16] {
        let header_size = size_of::<EVENT_TRACE_PROPERTIES>();
        // SAFETY: `new` copied the name after the header, inside this allocation, and `len` is the
        // length of that name, which the caller passes.
        unsafe {
            std::slice::from_raw_parts(
                self.words
                    .as_ptr()
                    .cast::<u8>()
                    .add(header_size)
                    .cast::<u16>(),
                len,
            )
        }
    }
}

/// True when the calling token belongs to Performance Log Users (S-1-5-32-559). A failed check counts
/// as "not a member", so the reading reports that the group is needed.
pub(crate) fn is_performance_log_users_member() -> bool {
    let sid_text: Vec<u16> = "S-1-5-32-559".encode_utf16().chain(once(0)).collect();
    let mut sid: *mut c_void = null_mut();
    // SAFETY: `sid_text` is a NUL-terminated wide string that lives across the call. On success the
    // SID is allocated by LocalAlloc and released below.
    if unsafe { ConvertStringSidToSidW(sid_text.as_ptr(), &mut sid) } == 0 {
        return false;
    }
    let mut member: i32 = 0;
    // SAFETY: a null token asks for the calling thread's effective token, and `sid` is valid until
    // LocalFree below.
    let checked = unsafe { CheckTokenMembership(null_mut(), sid, &mut member) };
    // SAFETY: `sid` was allocated by ConvertStringSidToSidW, which is released with LocalFree.
    unsafe { LocalFree(sid) };
    checked != 0 && member != 0
}

/// The foreground window of the desktop, read with the Win32 functions.
struct Win32Foreground;

impl ForegroundSource for Win32Foreground {
    fn foreground_pid(&self) -> Option<u32> {
        // SAFETY: GetForegroundWindow takes no arguments and returns a window handle or null.
        let window = unsafe { GetForegroundWindow() };
        if window.is_null() {
            return None;
        }
        let mut pid: u32 = 0;
        // SAFETY: `window` came from GetForegroundWindow, and `pid` is a valid out pointer.
        unsafe { GetWindowThreadProcessId(window, &mut pid) };
        (pid != 0).then_some(pid)
    }

    fn image_name(&self, pid: u32) -> Option<String> {
        // SAFETY: OpenProcess with query-limited rights returns a handle or null. The handle is closed below.
        let process = unsafe { OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, pid) };
        if process.is_null() {
            return None;
        }
        let mut buffer = vec![0u16; 1024];
        let mut size = buffer.len() as u32;
        // SAFETY: `process` is open, and `buffer` holds `size` UTF-16 units for the call.
        let ok = unsafe { QueryFullProcessImageNameW(process, 0, buffer.as_mut_ptr(), &mut size) };
        // SAFETY: `process` came from OpenProcess above and is closed once.
        unsafe { CloseHandle(process) };
        if ok == 0 {
            return None;
        }
        Some(String::from_utf16_lossy(&buffer[..size as usize]))
    }
}

/// The current system time in FILETIME units (100 ns), the clock of the session timestamps.
fn system_time_now() -> u64 {
    let mut time = FILETIME {
        dwLowDateTime: 0,
        dwHighDateTime: 0,
    };
    // SAFETY: `time` is a valid out pointer.
    unsafe { GetSystemTimePreciseAsFileTime(&mut time) };
    (u64::from(time.dwHighDateTime) << 32) | u64::from(time.dwLowDateTime)
}

/// The state that the ETW callback updates. The consumer thread is its only writer, and the sampler
/// reads it through the same mutex.
struct Shared {
    window: Mutex<PresentWindow>,
}

impl Shared {
    fn window(&self) -> MutexGuard<'_, PresentWindow> {
        // A poisoned lock still holds a consistent window, because each update is a few integer writes.
        self.window.lock().unwrap_or_else(PoisonError::into_inner)
    }
}

/// A running session: the controller handle, the consumer handle, the consumer thread and the state
/// it writes. Dropping it stops the session and joins the thread, so nothing is left behind.
struct Session {
    controller: CONTROLTRACE_HANDLE,
    trace: PROCESSTRACE_HANDLE,
    consumer: Option<JoinHandle<()>>,
    shared: Arc<Shared>,
}

impl Drop for Session {
    fn drop(&mut self) {
        // Stopping the session ends ProcessTrace, so the thread returns and is joined before the
        // shared state that the callback points to is released.
        stop_controller(self.controller);
        if let Some(consumer) = self.consumer.take() {
            let _ = consumer.join();
        }
        if self.trace.Value != INVALID_TRACE_HANDLE {
            // SAFETY: `trace` came from OpenTraceW, and the consumer thread has returned.
            unsafe { CloseTrace(self.trace) };
        }
    }
}

/// Stops the session that `controller` controls. A failure is ignored: the session may already be gone.
fn stop_controller(controller: CONTROLTRACE_HANDLE) {
    let mut properties = SessionProperties::new(&session_name_wide());
    // SAFETY: `properties` is a valid EVENT_TRACE_PROPERTIES for the call, and `controller` came from StartTraceW.
    unsafe {
        ControlTraceW(
            controller,
            null(),
            properties.as_mut_ptr(),
            EVENT_TRACE_CONTROL_STOP,
        )
    };
}

/// The ETW event callback. It runs on the consumer thread and only updates the present window.
///
/// # Safety
///
/// ETW calls it with a valid record, or null, for the duration of the call.
unsafe extern "system" fn on_event_record(record: *mut EVENT_RECORD) {
    // SAFETY: ETW passes a valid record for the duration of the call, or null.
    let Some(record) = (unsafe { record.as_ref() }) else {
        return;
    };
    if record.EventHeader.EventDescriptor.Id != PRESENT_INFO_EVENT_ID {
        return;
    }
    // SAFETY: UserContext is the `Shared` pointer that start_session set. It stays alive until the
    // consumer thread is joined, which happens before the Session releases it.
    let Some(shared) = (unsafe { (record.UserContext as *const Shared).as_ref() }) else {
        return;
    };
    shared.window().record(
        record.EventHeader.ProcessId,
        record.EventHeader.TimeStamp as u64,
    );
}

/// Starts the session, enables the provider and starts the consumer thread. A failure stops whatever
/// was started, so that no session or thread remains.
fn start_session() -> Result<Session, Reason> {
    let name = session_name_wide();

    // A session left by an earlier crash has the same name. Stopping it lets StartTraceW succeed. The
    // result is ignored: when no such session exists, StartTraceW reports the real state.
    let mut stale = SessionProperties::new(&name);
    // SAFETY: the name is NUL-terminated and the properties are valid for the call.
    unsafe {
        ControlTraceW(
            CONTROLTRACE_HANDLE::default(),
            name.as_ptr(),
            stale.as_mut_ptr(),
            EVENT_TRACE_CONTROL_STOP,
        )
    };

    let mut properties = SessionProperties::new(&name);
    let mut controller = CONTROLTRACE_HANDLE::default();
    // SAFETY: `controller` receives the handle, and the name and properties are valid for the call.
    let code = unsafe { StartTraceW(&mut controller, name.as_ptr(), properties.as_mut_ptr()) };
    if code != 0 {
        return Err(start_error_reason(code));
    }

    // SAFETY: the provider GUID is a static, and a null parameter pointer means no extra parameters.
    let code = unsafe {
        EnableTraceEx2(
            controller,
            &DXGKRNL_PROVIDER,
            EVENT_CONTROL_CODE_ENABLE_PROVIDER,
            TRACE_LEVEL_VERBOSE,
            PRESENT_KEYWORD,
            0,
            0,
            null(),
        )
    };
    if code != 0 {
        stop_controller(controller);
        return Err(Reason::UnsupportedOs);
    }

    let shared = Arc::new(Shared {
        window: Mutex::new(PresentWindow::new(TICKS_PER_SECOND)),
    });
    let mut logfile = EVENT_TRACE_LOGFILEW {
        LoggerName: name.as_ptr().cast_mut(),
        Anonymous1: EVENT_TRACE_LOGFILEW_0 {
            ProcessTraceMode: PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD,
        },
        Anonymous2: EVENT_TRACE_LOGFILEW_1 {
            EventRecordCallback: Some(on_event_record),
        },
        Context: Arc::as_ptr(&shared) as *mut c_void,
        ..Default::default()
    };
    // SAFETY: `logfile` is initialized above. The name is alive during the call, and the context is
    // alive until the consumer thread is joined.
    let trace = unsafe { OpenTraceW(&mut logfile) };
    if trace.Value == INVALID_TRACE_HANDLE {
        stop_controller(controller);
        return Err(Reason::UnsupportedOs);
    }

    let spawned = std::thread::Builder::new()
        .name("vitalis-fps".to_owned())
        .spawn(move || {
            let handles = [trace];
            // SAFETY: `handles` holds one open trace handle for the call. ProcessTrace returns after
            // the session stops.
            unsafe { ProcessTrace(handles.as_ptr(), 1, null(), null()) };
        });
    match spawned {
        Ok(consumer) => Ok(Session {
            controller,
            trace,
            consumer: Some(consumer),
            shared,
        }),
        Err(_) => {
            stop_controller(controller);
            // SAFETY: `trace` came from OpenTraceW and no thread uses it.
            unsafe { CloseTrace(trace) };
            Err(Reason::UnsupportedOs)
        }
    }
}

/// The frame rate of the foreground process (FR-003b). See the module documentation.
///
/// The reading is off until `set_enabled(true)`. Dropping the sampler stops the session.
pub struct FpsSampler {
    /// The running session. It exists only while the reading is enabled and has started.
    session: Option<Session>,
    /// Why the last start failed, or `Ok` when no start has failed.
    status: Sampled<()>,
    /// Process ID of Vitalis, which is never counted.
    own_pid: u32,
}

impl Default for FpsSampler {
    fn default() -> Self {
        Self::new()
    }
}

impl FpsSampler {
    /// Creates the sampler with the reading off. Nothing is opened until `set_enabled(true)`.
    pub fn new() -> Self {
        // SAFETY: GetCurrentProcessId has no preconditions.
        let own_pid = unsafe { GetCurrentProcessId() };
        FpsSampler {
            session: None,
            status: Ok(()),
            own_pid,
        }
    }

    /// Starts the session when `enabled` is true and stops it when false. After a failed start, calling
    /// it again with `true` retries the start.
    pub fn set_enabled(&mut self, enabled: bool) {
        if !enabled {
            // Dropping the session stops it and joins the thread.
            self.session = None;
            self.status = Ok(());
            return;
        }
        if self.session.is_some() {
            return;
        }
        if !is_performance_log_users_member() {
            self.status = Err(Reason::NeedsPerfLogUsers);
            return;
        }
        match start_session() {
            Ok(session) => {
                self.session = Some(session);
                self.status = Ok(());
            }
            Err(reason) => self.status = Err(reason),
        }
    }

    /// True while the session and its consumer thread exist, which is between a successful start and the stop.
    pub fn is_running(&self) -> bool {
        self.session.is_some()
    }

    /// The frame rate of the foreground process, in frames per second. Call it once per tick.
    ///
    /// Returns `NotConfigured` while the reading is off, the reason of a failed start, or `UnsupportedOs`
    /// when the consumer thread has ended. The value is 0 until the first window has closed, when there
    /// are no presents, and when the target process is not the foreground app.
    pub fn latest(&self) -> Sampled<FpsReading> {
        let Some(session) = self.session.as_ref() else {
            return Err(self.status.err().unwrap_or(Reason::NotConfigured));
        };
        if let Some(consumer) = session.consumer.as_ref() {
            if consumer.is_finished() {
                return Err(Reason::UnsupportedOs);
            }
        }
        let target = foreground_target(&Win32Foreground, self.own_pid);
        let now = system_time_now();
        let mut window = session.shared.window();
        window.set_target(target);
        Ok(FpsReading {
            fps: window.reading(now),
        })
    }

    /// Whether the user belongs to Performance Log Users, which the reading needs. It starts no session.
    pub fn permission(&self) -> Sampled<()> {
        if is_performance_log_users_member() {
            Ok(())
        } else {
            Err(Reason::NeedsPerfLogUsers)
        }
    }
}

#[cfg(test)]
mod tests {
    use std::time::Duration;

    use windows_sys::Win32::Foundation::{
        ERROR_INVALID_PARAMETER, ERROR_SUCCESS, ERROR_WMI_INSTANCE_NOT_FOUND,
    };
    use windows_sys::Win32::System::Diagnostics::Etw::EVENT_TRACE_CONTROL_QUERY;

    use super::*;

    /// Ticks per second used by the window tests.
    const TPS: u64 = 1_000;

    fn window() -> PresentWindow {
        let mut window = PresentWindow::new(TPS);
        window.set_target(Some(7));
        window
    }

    #[test]
    fn counts_the_presents_of_one_second_window() {
        let mut window = window();
        for ticks in [0, 250, 500, 999] {
            window.record(7, ticks);
        }
        assert_eq!(window.reading(999), 0.0, "the window is still open");
        window.record(7, 1_000);
        assert_eq!(window.reading(1_000), 4.0);
    }

    #[test]
    fn reading_is_zero_until_the_first_window_closes() {
        let mut window = window();
        window.record(7, 0);
        window.record(7, 500);
        assert_eq!(window.reading(900), 0.0);
    }

    #[test]
    fn empty_seconds_between_presents_read_zero() {
        let mut window = window();
        window.record(7, 0);
        window.record(7, 500);
        window.record(7, 2_500);
        assert_eq!(window.reading(2_500), 0.0, "[1000, 2000) had no presents");
        window.record(7, 3_000);
        assert_eq!(window.reading(3_000), 1.0, "[2000, 3000) had one present");
    }

    #[test]
    fn timestamps_going_backwards_stay_in_the_open_window() {
        let mut window = window();
        window.record(7, 1_000);
        window.record(7, 1_500);
        window.record(7, 900);
        assert_eq!(window.reading(1_500), 0.0);
        window.record(7, 2_000);
        assert_eq!(window.reading(2_000), 3.0);
    }

    #[test]
    fn a_pid_switch_starts_a_new_window() {
        let mut window = window();
        window.record(7, 0);
        window.record(7, 100);
        window.set_target(Some(9));
        assert_eq!(window.reading(100), 0.0, "the old reading is dropped");
        window.record(7, 1_200);
        window.record(9, 1_300);
        window.record(9, 2_300);
        assert_eq!(window.reading(2_300), 1.0);
    }

    #[test]
    fn presents_of_other_processes_are_ignored() {
        let mut window = window();
        window.record(8, 0);
        window.record(7, 100);
        window.record(7, 1_100);
        assert_eq!(window.reading(1_100), 1.0);
    }

    #[test]
    fn no_target_reads_zero() {
        let mut window = PresentWindow::new(TPS);
        window.set_target(None);
        window.record(7, 0);
        window.record(7, 1_000);
        assert_eq!(window.reading(1_000), 0.0);
    }

    #[test]
    fn a_reading_goes_stale_after_five_seconds_without_a_closed_window() {
        let mut window = window();
        for ticks in 0..30 {
            window.record(7, ticks);
        }
        window.record(7, 1_000);
        assert_eq!(window.reading(5_999), 30.0);
        assert_eq!(window.reading(6_000), 0.0);
    }

    #[test]
    fn zero_ticks_per_second_does_not_divide_by_zero() {
        let mut window = PresentWindow::new(0);
        window.set_target(Some(7));
        window.record(7, 5);
        window.record(7, 9);
        assert_eq!(window.reading(9), 0.0);
    }

    /// A fake foreground source with a fixed window owner and image path.
    struct FakeForeground {
        pid: Option<u32>,
        image: Option<&'static str>,
    }

    impl ForegroundSource for FakeForeground {
        fn foreground_pid(&self) -> Option<u32> {
            self.pid
        }

        fn image_name(&self, _pid: u32) -> Option<String> {
            self.image.map(str::to_owned)
        }
    }

    #[test]
    fn the_foreground_process_is_the_target() {
        let source = FakeForeground {
            pid: Some(42),
            image: Some(r"C:\Games\game.exe"),
        };
        assert_eq!(foreground_target(&source, 100), Some(42));
    }

    #[test]
    fn the_desktop_shell_is_not_a_target() {
        let source = FakeForeground {
            pid: Some(42),
            image: Some(r"C:\Windows\explorer.exe"),
        };
        assert_eq!(foreground_target(&source, 100), None);
    }

    #[test]
    fn vitalis_is_not_a_target_by_pid_or_by_name() {
        let itself = FakeForeground {
            pid: Some(100),
            image: Some(r"C:\Program Files\Vitalis\Vitalis.exe"),
        };
        assert_eq!(foreground_target(&itself, 100), None);
        let settings = FakeForeground {
            pid: Some(55),
            image: Some(r"C:\Program Files\Vitalis\VitalisSettings.exe"),
        };
        assert_eq!(foreground_target(&settings, 100), None);
    }

    #[test]
    fn no_foreground_window_and_pid_zero_are_no_target() {
        let none = FakeForeground {
            pid: None,
            image: None,
        };
        assert_eq!(foreground_target(&none, 100), None);
        let zero = FakeForeground {
            pid: Some(0),
            image: Some(r"C:\Games\game.exe"),
        };
        assert_eq!(foreground_target(&zero, 100), None);
    }

    #[test]
    fn an_unreadable_image_name_still_counts() {
        let source = FakeForeground {
            pid: Some(42),
            image: None,
        };
        assert_eq!(foreground_target(&source, 100), Some(42));
    }

    #[test]
    fn the_shell_check_ignores_case_and_directories() {
        assert!(is_desktop_shell_image(r"C:\WINDOWS\Explorer.EXE"));
        assert!(!is_desktop_shell_image(r"C:\Games\explorer2.exe"));
    }

    #[test]
    fn access_denied_needs_performance_log_users() {
        assert_eq!(
            start_error_reason(ERROR_ACCESS_DENIED),
            Reason::NeedsPerfLogUsers
        );
    }

    #[test]
    fn other_start_failures_mean_the_provider_is_unsupported() {
        assert_eq!(
            start_error_reason(ERROR_INVALID_PARAMETER),
            Reason::UnsupportedOs
        );
    }

    #[test]
    fn a_missing_session_has_its_own_code() {
        assert!(is_missing_session(ERROR_WMI_INSTANCE_NOT_FOUND));
        assert!(!is_missing_session(ERROR_SUCCESS));
        assert!(!is_missing_session(ERROR_ACCESS_DENIED));
    }

    #[test]
    fn the_session_name_is_vitalis_fps_with_a_nul() {
        let name = session_name_wide();
        assert_eq!(name.last(), Some(&0));
        assert_eq!(
            String::from_utf16_lossy(&name[..name.len() - 1]),
            "Vitalis-FPS"
        );
    }

    #[test]
    fn the_name_sits_right_after_the_properties_header() {
        let name = session_name_wide();
        let props = SessionProperties::new(&name);
        let header_size = size_of::<EVENT_TRACE_PROPERTIES>();
        assert_eq!(props.header().LoggerNameOffset as usize, header_size);
        assert_eq!(props.name_units(name.len()), name.as_slice());
        assert_eq!(
            props.header().Wnode.BufferSize as usize,
            header_size + name.len() * 2
        );
        assert_eq!(props.header().LogFileMode, EVENT_TRACE_REAL_TIME_MODE);
        assert_eq!(props.header().Wnode.ClientContext, 2, "system time clock");
    }

    /// True when a session named `Vitalis-FPS` is registered. Only queries; nothing is changed.
    fn session_registered() -> bool {
        let name = session_name_wide();
        let mut properties = SessionProperties::new(&name);
        // SAFETY: the name is NUL-terminated and the properties are valid for the call.
        let code = unsafe {
            ControlTraceW(
                CONTROLTRACE_HANDLE::default(),
                name.as_ptr(),
                properties.as_mut_ptr(),
                EVENT_TRACE_CONTROL_QUERY,
            )
        };
        code == ERROR_SUCCESS
    }

    /// Needs membership of Performance Log Users and starts a real ETW session for about 3 seconds.
    #[test]
    #[ignore = "starts a real ETW session; needs Performance Log Users; run with --test-threads=1"]
    fn live_session_reads_and_leaves_no_residue() {
        let mut sampler = FpsSampler::new();
        sampler.set_enabled(true);
        assert!(
            session_registered(),
            "the session should run after set_enabled(true)"
        );
        std::thread::sleep(Duration::from_secs(3));
        let reading = sampler.latest();
        assert!(reading.is_ok(), "latest after 3 s: {reading:?}");
        sampler.set_enabled(false);
        assert!(
            !session_registered(),
            "no session may remain after set_enabled(false)"
        );
        assert_eq!(sampler.latest(), Err(Reason::NotConfigured));
    }
}
