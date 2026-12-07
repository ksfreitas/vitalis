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
//! Only the process ID in the event header counts, and only for the processes that share the foreground
//! app's image file name: the owner of the foreground window and its helpers. A browser or an Electron app
//! presents from a GPU helper process, so the owner alone reads 0. The reading is the busiest of those
//! processes, not their sum, because one process presents the frames of all its windows. The desktop shell
//! (`explorer.exe`) and Vitalis itself are skipped. The set of processes is enumerated at most every 5 seconds
//! (see the `APP_SET_REFRESH_MS` constant) and at once when the foreground app's image changes; `latest()` runs
//! it once per tick.
//!
//! Clock: the session uses the system time clock (`ClientContext` 2), so the event timestamps are expected in
//! FILETIME units of 100 ns, and `latest()` reads the same clock with `GetSystemTimePreciseAsFileTime`.
//!
//! Threading: the callback runs on the consumer thread and updates a [`PresentWindow`] behind a mutex.
//! The lock covers only the integer updates of one event. Separate atomics would race at the window
//! roll-over, which needs the timestamp and the process together.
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
use std::time::{Duration, Instant};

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
use windows_sys::Win32::System::ProcessStatus::EnumProcesses;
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

/// A reading goes to 0 when no window has closed for this many seconds (no presents). The session flushes its
/// buffers once a second (`FLUSH_TIMER_SECONDS`), so an event can reach the consumer late. The limit is well
/// above one flush interval, so a window that closes late does not read a false 0.
const STALE_WINDOWS: u64 = 5;

/// The set of processes that share the foreground app's image name is enumerated at most this often, in
/// milliseconds, and at once when the app's image changes. An enumeration reads every process
/// (`EnumProcesses` and one `QueryFullProcessImageNameW` each), so it is kept to one every 5 seconds.
const APP_SET_REFRESH_MS: u64 = 5_000;

/// Desktop shell images whose windows are never counted. The names are compared without case.
const DESKTOP_SHELL_IMAGES: [&str; 3] = ["explorer.exe", "vitalis.exe", "vitalissettings.exe"];

/// `INVALID_PROCESSTRACE_HANDLE`, returned by `OpenTraceW` on failure.
const INVALID_TRACE_HANDLE: u64 = u64::MAX;

/// UTF-16 units of the buffer that reads an image path. A longer path fails the read, which reads as unknown.
const IMAGE_PATH_UNITS: usize = 1024;

/// Counts the presents of one process in one-second windows, from the event timestamps.
///
/// A window is closed by the first event at or after its end. A window with no events reads 0. The
/// reading is the count of the last closed window, and it goes stale to 0 when no window has closed for
/// [`STALE_WINDOWS`] seconds.
#[derive(Debug)]
struct PidWindow {
    /// The process whose presents this window counts.
    pid: u32,
    /// Start tick of the open window, or `None` before its first event.
    window_start: Option<u64>,
    /// Presents in the open window.
    count: u32,
    /// End tick and presents of the last closed window.
    last_closed: Option<(u64, f32)>,
}

impl PidWindow {
    /// A window of `pid` that has no events yet.
    fn new(pid: u32) -> Self {
        PidWindow {
            pid,
            window_start: None,
            count: 0,
            last_closed: None,
        }
    }

    /// Adds one present at `ticks`.
    fn record(&mut self, ticks: u64, ticks_per_second: u64) {
        let start = *self.window_start.get_or_insert(ticks);
        if ticks < start {
            // A timestamp before the open window stays in it, so the window never rolls back.
            self.count = self.count.saturating_add(1);
            return;
        }
        let seconds = (ticks - start) / ticks_per_second;
        if seconds >= 1 {
            // The window that ends at `closed_end` closed with `count` presents when it is the one
            // right before this event. Any windows before it that had no events read 0.
            let closed_end = start + seconds * ticks_per_second;
            let fps = if seconds == 1 { self.count } else { 0 };
            self.last_closed = Some((closed_end, fps as f32));
            self.window_start = Some(closed_end);
            self.count = 0;
        }
        self.count = self.count.saturating_add(1);
    }

    /// The presents of the last closed window, or 0 when no window has closed or the reading is stale.
    fn reading(&self, now: u64, ticks_per_second: u64) -> f32 {
        match self.last_closed {
            Some((end, fps)) if now < end.saturating_add(STALE_WINDOWS * ticks_per_second) => fps,
            _ => 0.0,
        }
    }
}

/// The frame rate of the foreground app, counted per process. The app's set is the processes that share
/// the image file name of the foreground process (see [`pids_with_image`]). A browser or an Electron app
/// presents from a helper process, so the set holds the helpers too, and the reading is the busiest
/// process of the set (see [`rate_of_set`]).
///
/// The set is replaced by [`PresentWindow::set_app`], which the sampler calls when
/// [`PresentWindow::needs_refresh`] says so. A process outside the set is ignored by
/// [`PresentWindow::record`].
#[derive(Debug)]
pub(crate) struct PresentWindow {
    /// Ticks per second of the timestamps (FILETIME units).
    ticks_per_second: u64,
    /// File name of the app's image at the last refresh, or `None` when there was no app.
    image: Option<String>,
    /// When the set was last enumerated, or `None` before the first refresh.
    refreshed: Option<Instant>,
    /// The process IDs of the app at the last refresh.
    set: Vec<u32>,
    /// One window per process of `set`. A process without a window is not counted.
    windows: Vec<PidWindow>,
}

impl PresentWindow {
    /// Creates an empty window that counts nothing until an app is set.
    pub(crate) fn new(ticks_per_second: u64) -> Self {
        PresentWindow {
            ticks_per_second: ticks_per_second.max(1),
            image: None,
            refreshed: None,
            set: Vec::new(),
            windows: Vec::new(),
        }
    }

    /// True when the set must be enumerated again: it was never enumerated, the app's image file name
    /// changed, or the last enumeration is at least [`APP_SET_REFRESH_MS`] milliseconds old.
    pub(crate) fn needs_refresh(&self, image: Option<&str>, now: Instant) -> bool {
        let Some(refreshed) = self.refreshed else {
            return true;
        };
        !same_image(self.image.as_deref(), image)
            || now.saturating_duration_since(refreshed) >= Duration::from_millis(APP_SET_REFRESH_MS)
    }

    /// Replaces the set with `pids`, the processes that share the image file name `image` (`None` when
    /// there is no app). A change of image drops every counter of the old set. Otherwise the counters of
    /// the processes that stay in the set are kept, and a new process starts with an empty window.
    pub(crate) fn set_app(&mut self, image: Option<&str>, pids: &[u32], now: Instant) {
        if !same_image(self.image.as_deref(), image) {
            self.windows.clear();
            self.image = image.map(str::to_owned);
        }
        self.windows.retain(|window| pids.contains(&window.pid));
        for &pid in pids {
            if !self.windows.iter().any(|window| window.pid == pid) {
                self.windows.push(PidWindow::new(pid));
            }
        }
        self.set.clear();
        self.set.extend_from_slice(pids);
        self.refreshed = Some(now);
    }

    /// Adds one present of `pid` at `ticks`. A process outside the set is ignored.
    pub(crate) fn record(&mut self, pid: u32, ticks: u64) {
        let ticks_per_second = self.ticks_per_second;
        if let Some(window) = self.windows.iter_mut().find(|window| window.pid == pid) {
            window.record(ticks, ticks_per_second);
        }
    }

    /// The reading of the app: the busiest process of the set, see [`rate_of_set`].
    pub(crate) fn reading(&self, now: u64) -> f32 {
        let ticks_per_second = self.ticks_per_second;
        rate_of_set(
            self.windows
                .iter()
                .map(|window| (window.pid, window.reading(now, ticks_per_second))),
            &self.set,
        )
    }
}

/// True when two image file names are the same, compared without case. Two missing names are the same.
fn same_image(known: Option<&str>, image: Option<&str>) -> bool {
    match (known, image) {
        (Some(known), Some(image)) => known.eq_ignore_ascii_case(image),
        (None, None) => true,
        _ => false,
    }
}

/// The reading of an app: the largest count among the processes of `set`. Counts of other processes are
/// ignored, and an empty set reads 0. The counts are not summed: one process presents the frames of all
/// the windows of its app, so adding a helper's count to the owner's would count the same frames twice.
pub(crate) fn rate_of_set(counts: impl Iterator<Item = (u32, f32)>, set: &[u32]) -> f32 {
    counts
        .filter(|(pid, _)| set.contains(pid))
        .map(|(_, fps)| fps)
        .fold(0.0, f32::max)
}

/// Where the foreground window and its process come from. The Windows implementation calls the
/// Win32 functions; tests use a fake.
pub(crate) trait ForegroundSource {
    /// Process ID of the foreground window's owner, or `None` when there is no foreground window.
    fn foreground_pid(&self) -> Option<u32>;

    /// Full image path of a process, or `None` when it cannot be read.
    fn image_name(&self, pid: u32) -> Option<String>;
}

/// The foreground process of the last tick, with its image path (`None` when the path cannot be read). The
/// path is read only when the foreground window belongs to another process than the cached one, so a tick
/// with the same process makes no Win32 image call.
#[derive(Debug, Default)]
pub(crate) struct ForegroundCache {
    /// The process ID and the image path of the last foreground process.
    last: Option<(u32, Option<String>)>,
}

impl ForegroundCache {
    /// The foreground app: the process that owns the foreground window, with its image path. `None` when there
    /// is no foreground process, when it is Vitalis itself (`own_pid`) or when it is the desktop shell.
    pub(crate) fn app(
        &mut self,
        source: &dyn ForegroundSource,
        own_pid: u32,
    ) -> Option<&(u32, Option<String>)> {
        let pid = source
            .foreground_pid()
            .filter(|&pid| pid != 0 && pid != own_pid)?;
        if !matches!(&self.last, Some((cached, _)) if *cached == pid) {
            self.last = Some((pid, source.image_name(pid)));
        }
        let entry = self.last.as_ref()?;
        match entry.1.as_deref() {
            Some(path) if is_desktop_shell_image(path) => None,
            _ => Some(entry),
        }
    }
}

/// True when the image path belongs to the desktop shell or to Vitalis. The name is compared without
/// case and without the directory.
pub(crate) fn is_desktop_shell_image(path: &str) -> bool {
    let name = file_name(path);
    DESKTOP_SHELL_IMAGES
        .iter()
        .any(|shell| name.eq_ignore_ascii_case(shell))
}

/// The file name of an image path: the part after the last `\` or `/`.
pub(crate) fn file_name(path: &str) -> &str {
    path.rsplit(['\\', '/']).next().unwrap_or(path)
}

/// The process IDs among `entries` (process ID and image file name) whose image has the file name of
/// `image`, compared without case. The directory of `image` is ignored. An excluded image (see
/// [`DESKTOP_SHELL_IMAGES`]) has no set, so the result is empty.
pub(crate) fn pids_with_image(entries: &[(u32, String)], image: &str) -> Vec<u32> {
    let name = file_name(image);
    if is_desktop_shell_image(name) {
        return Vec::new();
    }
    entries
        .iter()
        .filter(|(_, entry)| entry.eq_ignore_ascii_case(name))
        .map(|&(pid, _)| pid)
        .collect()
}

/// The process IDs that share the image file name of `image` (a path or a file name), read now with
/// [`enumerate_processes`]. The sampler calls it at most every 5 seconds, and the probe calls it once.
pub fn same_image_pids(image: &str) -> Vec<u32> {
    pids_with_image(&enumerate_processes(), image)
}

/// Every process of the machine with the file name of its image, read with `EnumProcesses` and
/// `QueryFullProcessImageNameW`. A process whose image cannot be read, such as a protected one, is left
/// out. It reads each process once, so it is called at most every 5 seconds.
pub fn enumerate_processes() -> Vec<(u32, String)> {
    let mut pids = vec![0u32; 1024];
    loop {
        let bytes = (pids.len() * size_of::<u32>()) as u32;
        let mut needed: u32 = 0;
        // SAFETY: `pids` holds `bytes` bytes of writable memory, and `needed` is a valid out pointer.
        if unsafe { EnumProcesses(pids.as_mut_ptr(), bytes, &mut needed) } == 0 {
            return Vec::new();
        }
        if needed < bytes {
            pids.truncate(needed as usize / size_of::<u32>());
            break;
        }
        // A full buffer may have cut the list short, so it grows and the call runs again.
        pids.resize(pids.len() * 2, 0);
    }
    pids.into_iter()
        .filter(|&pid| pid != 0)
        .filter_map(|pid| image_path(pid).map(|path| (pid, file_name(&path).to_owned())))
        .collect()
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

/// The default session name as a NUL-terminated UTF-16 string.
#[cfg(test)]
pub(crate) fn session_name_wide() -> Vec<u16> {
    wide_name(SESSION_NAME)
}

/// A session name for one run of a live test: `Vitalis-FPS-test-<pid>-<tick>`, unique per run. A live test
/// never uses the default name, because starting a session stops any session with the same name, and the
/// owner's running Vitalis holds `Vitalis-FPS`.
#[cfg(test)]
pub(crate) fn live_test_session_name() -> String {
    let tick = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map_or(0, |elapsed| elapsed.as_nanos());
    format!("Vitalis-FPS-test-{}-{tick}", std::process::id())
}

/// The guard of the live tests. It runs `logman query -ets` (a query only) and prints a note when a session
/// named `Vitalis-FPS` is listed. The live tests go on with their own names, so that session is not touched.
#[cfg(test)]
pub(crate) fn note_if_default_session_is_listed() {
    let Ok(output) = std::process::Command::new("logman")
        .args(["query", "-ets"])
        .output()
    else {
        return;
    };
    let listed = String::from_utf8_lossy(&output.stdout)
        .lines()
        .any(|line| line.split_whitespace().next() == Some(SESSION_NAME));
    if listed {
        eprintln!(
            "note: a session named {SESSION_NAME} is listed by logman. The live test uses its own session name, \
             so that session is not touched."
        );
    }
}

/// `name` as a NUL-terminated UTF-16 string.
pub(crate) fn wide_name(name: &str) -> Vec<u16> {
    name.encode_utf16().chain(once(0)).collect()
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
        // ClientContext 2 selects the system time clock. The event timestamps are read as FILETIME units
        // (100 ns). No start-up check verifies that unit: a different unit would read 0 without an
        // unavailable state, because the reading only ages the windows against `system_time_now`.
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
        image_path(pid)
    }
}

/// The full image path of a process, or `None` when it cannot be read.
pub(crate) fn image_path(pid: u32) -> Option<String> {
    // SAFETY: OpenProcess with query-limited rights returns a handle or null. The handle is closed below.
    let process = unsafe { OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, pid) };
    if process.is_null() {
        return None;
    }
    // A stack buffer: each call reads one path, so no heap allocation is needed.
    let mut buffer = [0u16; IMAGE_PATH_UNITS];
    let mut size = IMAGE_PATH_UNITS as u32;
    // SAFETY: `process` is open, and `buffer` holds `size` UTF-16 units for the call.
    let ok = unsafe { QueryFullProcessImageNameW(process, 0, buffer.as_mut_ptr(), &mut size) };
    // SAFETY: `process` came from OpenProcess above and is closed once.
    unsafe { CloseHandle(process) };
    if ok == 0 {
        return None;
    }
    Some(String::from_utf16_lossy(&buffer[..size as usize]))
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

/// The state that the ETW callback updates. The consumer thread records the presents, and the tick thread
/// (`latest()`) replaces the process set and reads the reading, all through the same mutex.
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
    /// The session name, NUL-terminated, which the stop call needs.
    name: Vec<u16>,
}

impl Session {
    /// True once the consumer thread has returned, which happens when the session stopped on its own.
    fn consumer_ended(&self) -> bool {
        self.consumer.as_ref().is_some_and(JoinHandle::is_finished)
    }
}

impl Drop for Session {
    fn drop(&mut self) {
        // Stopping the session ends ProcessTrace, so the thread returns and is joined before the
        // shared state that the callback points to is released.
        stop_controller(self.controller, &self.name);
        if let Some(consumer) = self.consumer.take() {
            let _ = consumer.join();
        }
        if self.trace.Value != INVALID_TRACE_HANDLE {
            // SAFETY: `trace` came from OpenTraceW, and the consumer thread has returned.
            unsafe { CloseTrace(self.trace) };
        }
    }
}

/// Stops the session named `name` (NUL-terminated) when one runs. The result is ignored: when no such session
/// exists, `ControlTraceW` only reports that.
pub(crate) fn stop_by_name(name: &[u16]) {
    let mut stale = SessionProperties::new(name);
    // SAFETY: the name is NUL-terminated and the properties are valid for the call.
    unsafe {
        ControlTraceW(
            CONTROLTRACE_HANDLE::default(),
            name.as_ptr(),
            stale.as_mut_ptr(),
            EVENT_TRACE_CONTROL_STOP,
        )
    };
}

/// Stops a `Vitalis-FPS` session that an earlier crash left running, so that no provider stays enabled. The
/// resident app calls it once at its start. Without such a session it costs one `ControlTraceW` call.
pub fn stop_stale_session() {
    stop_by_name(&wide_name(SESSION_NAME));
}

/// Stops the session that `controller` controls. A failure is ignored: the session may already be gone.
pub(crate) fn stop_controller(controller: CONTROLTRACE_HANDLE, name: &[u16]) {
    let mut properties = SessionProperties::new(name);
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

/// Starts the session `name` (NUL-terminated), enables the provider and starts the consumer thread. A
/// failure stops whatever was started, so that no session or thread remains.
fn start_session(name: &[u16]) -> Result<Session, Reason> {
    // A session left by an earlier crash has the same name. Stopping it lets StartTraceW succeed. The
    // result is ignored: when no such session exists, StartTraceW reports the real state.
    stop_by_name(name);

    let mut properties = SessionProperties::new(name);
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
        stop_controller(controller, name);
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
        stop_controller(controller, name);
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
            name: name.to_vec(),
        }),
        Err(_) => {
            stop_controller(controller, name);
            // SAFETY: `trace` came from OpenTraceW and no thread uses it.
            unsafe { CloseTrace(trace) };
            Err(Reason::UnsupportedOs)
        }
    }
}

/// The frame rate of the foreground app (FR-003b). See the module documentation.
///
/// The reading is off until `set_enabled(true)`. Dropping the sampler stops the session.
pub struct FpsSampler {
    /// The running session. It exists only while the reading is enabled and has started.
    session: Option<Session>,
    /// Why the last start failed, or `Ok` when no start has failed.
    status: Sampled<()>,
    /// Process ID of Vitalis, which is never counted.
    own_pid: u32,
    /// The session name, NUL-terminated. `Vitalis-FPS` unless a probe replaces it.
    session_name: Vec<u16>,
    /// The foreground process of the last tick. The lock only lets `latest` keep its `&self` receiver.
    foreground: Mutex<ForegroundCache>,
}

impl Default for FpsSampler {
    fn default() -> Self {
        Self::new()
    }
}

impl FpsSampler {
    /// Creates the sampler with the reading off. Nothing is opened until `set_enabled(true)`.
    pub fn new() -> Self {
        Self::with_session_name(SESSION_NAME)
    }

    /// Creates the sampler with the reading off and the session named `name`. The application uses
    /// [`FpsSampler::new`]. A diagnostic probe uses another name while another `Vitalis-FPS` session
    /// runs, because starting a session stops any session with the same name.
    pub fn with_session_name(name: &str) -> Self {
        // SAFETY: GetCurrentProcessId has no preconditions.
        let own_pid = unsafe { GetCurrentProcessId() };
        FpsSampler {
            session: None,
            status: Ok(()),
            own_pid,
            session_name: wide_name(name),
            foreground: Mutex::new(ForegroundCache::default()),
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
        if self
            .session
            .as_ref()
            .is_some_and(|session| !session.consumer_ended())
        {
            return;
        }
        // A session whose consumer thread ended is released here, so that the start below replaces it.
        self.session = None;
        if !is_performance_log_users_member() {
            self.status = Err(Reason::NeedsPerfLogUsers);
            return;
        }
        match start_session(&self.session_name) {
            Ok(session) => {
                self.session = Some(session);
                self.status = Ok(());
            }
            Err(reason) => self.status = Err(reason),
        }
    }

    /// True while the session and its consumer thread run: from a successful start to the stop, and not after the
    /// consumer thread ended on its own. A request for `true` then starts the session again.
    pub fn is_running(&self) -> bool {
        self.session
            .as_ref()
            .is_some_and(|session| !session.consumer_ended())
    }

    /// The frame rate of the foreground app, in frames per second: the busiest process that shares the
    /// app's image name. Call it once per tick.
    ///
    /// Returns `NotConfigured` while the reading is off, the reason of a failed start, or `UnsupportedOs`
    /// when the consumer thread has ended. The value is 0 until the first window has closed, when there
    /// are no presents, and when there is no app to count. The set of processes is enumerated here, on the
    /// calling thread, and only when it is due (see `PresentWindow::needs_refresh`).
    pub fn latest(&self) -> Sampled<FpsReading> {
        let Some(session) = self.session.as_ref() else {
            return Err(self.status.err().unwrap_or(Reason::NotConfigured));
        };
        if session.consumer_ended() {
            return Err(Reason::UnsupportedOs);
        }
        let mut foreground = self
            .foreground
            .lock()
            .unwrap_or_else(PoisonError::into_inner);
        let app = foreground.app(&Win32Foreground, self.own_pid);
        let image = app.and_then(|(_, path)| path.as_deref()).map(file_name);
        let now = Instant::now();
        if session.shared.window().needs_refresh(image, now) {
            // The enumeration runs without the window lock, so the callback never waits for it.
            let pids = match (app, image) {
                (Some((pid, _)), None) => vec![*pid],
                (Some(_), Some(image)) => same_image_pids(image),
                (None, _) => Vec::new(),
            };
            session.shared.window().set_app(image, &pids, now);
        }
        let fps = session.shared.window().reading(system_time_now());
        Ok(FpsReading { fps })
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
    use std::cell::Cell;
    use std::time::{Duration, Instant};

    use windows_sys::Win32::Foundation::{
        ERROR_INVALID_PARAMETER, ERROR_SUCCESS, ERROR_WMI_INSTANCE_NOT_FOUND,
    };
    use windows_sys::Win32::System::Diagnostics::Etw::EVENT_TRACE_CONTROL_QUERY;

    use super::*;

    /// Ticks per second used by the window tests.
    const TPS: u64 = 1_000;

    /// A window that counts process 7 of the app `game.exe`.
    fn window() -> PresentWindow {
        let mut window = PresentWindow::new(TPS);
        window.set_app(Some("game.exe"), &[7], Instant::now());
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
    fn a_foreground_change_drops_the_old_counters() {
        let mut window = PresentWindow::new(TPS);
        window.set_app(Some("chrome.exe"), &[10], Instant::now());
        for ticks in 0..30 {
            window.record(10, ticks);
        }
        window.record(10, 1_000);
        assert_eq!(window.reading(1_000), 30.0);

        window.set_app(Some("notepad.exe"), &[20], Instant::now());
        assert_eq!(
            window.reading(1_000),
            0.0,
            "the old app's reading is dropped"
        );
        window.record(10, 1_100);
        window.record(20, 1_100);
        window.record(20, 1_200);
        window.record(20, 2_100);
        assert_eq!(window.reading(2_100), 2.0, "only the new app counts");
    }

    #[test]
    fn the_reading_is_the_busiest_process_of_the_app_not_the_sum() {
        let mut window = PresentWindow::new(TPS);
        window.set_app(Some("chrome.exe"), &[10, 11], Instant::now());
        for ticks in 0..30 {
            window.record(10, ticks);
        }
        for ticks in [0, 300, 600, 900] {
            window.record(11, ticks);
        }
        window.record(10, 1_000);
        window.record(11, 1_000);
        assert_eq!(window.reading(1_000), 30.0, "the GPU process, not 34");
    }

    #[test]
    fn a_refresh_of_the_same_app_keeps_the_counters_of_the_processes_that_stay() {
        let mut window = PresentWindow::new(TPS);
        window.set_app(Some("chrome.exe"), &[10, 11], Instant::now());
        for ticks in 0..20 {
            window.record(10, ticks);
        }
        window.set_app(Some("CHROME.EXE"), &[10, 12], Instant::now());
        window.record(11, 500);
        for ticks in 20..30 {
            window.record(10, ticks);
        }
        window.record(10, 1_000);
        window.record(12, 1_000);
        assert_eq!(
            window.reading(1_000),
            30.0,
            "pid 10 kept its window, pid 11 left"
        );
    }

    #[test]
    fn the_set_is_refreshed_when_the_app_changes_or_five_seconds_passed() {
        let start = Instant::now();
        let mut window = PresentWindow::new(TPS);
        assert!(
            window.needs_refresh(Some("chrome.exe"), start),
            "never refreshed"
        );
        window.set_app(Some("chrome.exe"), &[10], start);
        assert!(!window.needs_refresh(Some("chrome.exe"), start + Duration::from_millis(999)));
        assert!(
            !window.needs_refresh(Some("chrome.exe"), start + Duration::from_millis(4_999)),
            "four seconds and 999 ms have passed, the set is still current"
        );
        assert!(
            window.needs_refresh(Some("chrome.exe"), start + Duration::from_secs(5)),
            "five seconds have passed"
        );
        assert!(
            window.needs_refresh(Some("notepad.exe"), start + Duration::from_millis(10)),
            "the app changed"
        );
        assert!(
            !window.needs_refresh(Some("Chrome.EXE"), start + Duration::from_millis(10)),
            "the image name is compared without case"
        );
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
    fn no_app_reads_zero() {
        let mut window = PresentWindow::new(TPS);
        window.set_app(None, &[], Instant::now());
        window.record(7, 0);
        window.record(7, 1_000);
        assert_eq!(window.reading(1_000), 0.0);
    }

    #[test]
    fn rate_of_set_is_the_largest_count_of_the_set() {
        let counts = [(1, 30.0), (2, 133.0), (3, 60.0)];
        assert_eq!(
            rate_of_set(counts.into_iter(), &[1, 3]),
            60.0,
            "pid 2 is outside the set"
        );
        assert_eq!(
            rate_of_set(counts.into_iter(), &[]),
            0.0,
            "an empty set reads 0"
        );
        assert_eq!(
            rate_of_set(counts.into_iter(), &[9]),
            0.0,
            "a pid without a count reads 0"
        );
    }

    #[test]
    fn the_app_set_is_the_processes_with_the_same_image_file_name() {
        let entries: [(u32, String); 3] = [
            (10, "chrome.exe".to_owned()),
            (11, "notepad.exe".to_owned()),
            (12, "CHROME.EXE".to_owned()),
        ];
        assert_eq!(pids_with_image(&entries, "chrome.exe"), vec![10, 12]);
        assert_eq!(
            pids_with_image(
                &entries,
                r"C:\Program Files\Google\Chrome\Application\Chrome.exe"
            ),
            vec![10, 12],
            "the directory is ignored"
        );
        assert!(pids_with_image(&entries, "code.exe").is_empty());
    }

    #[test]
    fn an_excluded_image_has_an_empty_set() {
        let entries: [(u32, String); 3] = [
            (1, "explorer.exe".to_owned()),
            (2, "Vitalis.exe".to_owned()),
            (3, "VitalisSettings.exe".to_owned()),
        ];
        assert!(pids_with_image(&entries, r"C:\Windows\explorer.exe").is_empty());
        assert!(pids_with_image(&entries, "vitalis.exe").is_empty());
        assert!(pids_with_image(&entries, "VITALISSETTINGS.EXE").is_empty());
    }

    #[test]
    fn the_file_name_is_the_part_after_the_last_separator() {
        assert_eq!(file_name(r"C:\Program Files\App\app.exe"), "app.exe");
        assert_eq!(file_name("C:/tools/app.exe"), "app.exe");
        assert_eq!(file_name("app.exe"), "app.exe");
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
        window.set_app(Some("game.exe"), &[7], Instant::now());
        window.record(7, 5);
        window.record(7, 9);
        assert_eq!(window.reading(9), 0.0);
    }

    /// The process ID of the foreground app, or `None` when there is no app to count.
    fn foreground_target(source: &dyn ForegroundSource, own_pid: u32) -> Option<u32> {
        ForegroundCache::default()
            .app(source, own_pid)
            .map(|(pid, _)| *pid)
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
        let mut cache = ForegroundCache::default();
        assert_eq!(cache.app(&source, 100), Some(&(42, None)));
    }

    /// A fake foreground source that counts the image reads. Its window belongs to `pid`.
    struct CountingForeground {
        pid: Cell<Option<u32>>,
        reads: Cell<u32>,
    }

    impl ForegroundSource for CountingForeground {
        fn foreground_pid(&self) -> Option<u32> {
            self.pid.get()
        }

        fn image_name(&self, _pid: u32) -> Option<String> {
            self.reads.set(self.reads.get() + 1);
            Some(r"C:\Games\game.exe".to_owned())
        }
    }

    #[test]
    fn the_image_path_is_read_once_per_foreground_process() {
        let source = CountingForeground {
            pid: Cell::new(Some(42)),
            reads: Cell::new(0),
        };
        let mut cache = ForegroundCache::default();
        assert!(cache.app(&source, 100).is_some());
        assert!(cache.app(&source, 100).is_some());
        assert_eq!(
            source.reads.get(),
            1,
            "two ticks with the same process read the path once"
        );
        source.pid.set(Some(43));
        assert!(cache.app(&source, 100).is_some());
        assert_eq!(
            source.reads.get(),
            2,
            "a new foreground process is read again"
        );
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
    fn a_probe_can_replace_the_session_name_and_the_default_stays() {
        let default = FpsSampler::new();
        assert_eq!(default.session_name, session_name_wide());
        let probe = FpsSampler::with_session_name("Vitalis-FPS-probe");
        assert_eq!(probe.session_name, wide_name("Vitalis-FPS-probe"));
        assert_ne!(probe.session_name, session_name_wide());
    }

    #[test]
    fn the_production_sampler_uses_the_vitalis_fps_session() {
        assert_eq!(FpsSampler::new().session_name, wide_name("Vitalis-FPS"));
        assert_eq!(FpsSampler::default().session_name, wide_name("Vitalis-FPS"));
    }

    #[test]
    fn the_live_test_session_names_are_never_the_default() {
        let first = live_test_session_name();
        assert!(first.starts_with("Vitalis-FPS-test-"), "{first}");
        assert_ne!(first, SESSION_NAME);
        assert!(
            first.chars().all(|c| c.is_ascii_alphanumeric() || c == '-'),
            "a session name uses ASCII letters, digits and '-': {first}"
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

    /// True when a session named `name` (NUL-terminated) is registered. Only queries; nothing is changed.
    fn session_registered(name: &[u16]) -> bool {
        let mut properties = SessionProperties::new(name);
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

    /// Needs membership of Performance Log Users and starts a real ETW session for about 3 seconds. The session
    /// has its own name (see `live_test_session_name`), so the owner's `Vitalis-FPS` session is not touched.
    #[test]
    #[ignore = "starts a real ETW session; needs Performance Log Users; run with --test-threads=1"]
    fn live_session_reads_and_leaves_no_residue() {
        note_if_default_session_is_listed();
        let mut sampler = FpsSampler::with_session_name(&live_test_session_name());
        assert_ne!(
            sampler.session_name,
            session_name_wide(),
            "the live test must not use the default session name"
        );
        sampler.set_enabled(true);
        assert!(
            session_registered(&sampler.session_name),
            "the session should run after set_enabled(true)"
        );
        std::thread::sleep(Duration::from_secs(3));
        let reading = sampler.latest();
        assert!(reading.is_ok(), "latest after 3 s: {reading:?}");
        sampler.set_enabled(false);
        assert!(
            !session_registered(&sampler.session_name),
            "no session may remain after set_enabled(false)"
        );
        assert_eq!(sampler.latest(), Err(Reason::NotConfigured));
    }
}
