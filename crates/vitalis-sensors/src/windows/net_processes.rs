//! Per-process network bytes from ETW (ADR 0009, task T149).
//!
//! The Network panel lists the processes that use the network. Windows reports the bytes of every TCP and UDP
//! send and receive as an event of `Microsoft-Windows-Kernel-Network` ({7DD42A49-5329-4832-8DFD-43D979153A88}).
//! The provider refuses an unelevated process (a probe gave access denied, ADR 0009), so the list exists only in
//! the optional elevated mode (ADR 0010). Without elevation the sampler reports `NeedsElevation` and makes no
//! ETW call.
//!
//! The session `Vitalis-NET` is a real-time session that enables the IPv4 keyword (0x10) and the IPv6 keyword
//! (0x20) at level Informational. Its consumer thread exists only while `NET_PROCESSES` is requested, that is
//! while the Network panel is open. [`NetProcessSampler::release`] and `Drop` stop the session and join the
//! thread, so nothing is left behind.
//!
//! Event IDs and properties, from the provider manifest and an elevated probe run on Windows 11 build 26300
//! (2026-12-06): sends 10 (TCPv4), 26 (TCPv6), 42 (UDPv4) and 58 (UDPv6); receives 11, 27, 43 and 59 with the
//! same numbering. The properties are read by name with `TdhGetProperty`: `PID` (the owner), `size` (the bytes),
//! `daddr` and `saddr` (4 bytes for IPv4, 16 for IPv6). The bytes belong to the `PID` property. The event header's
//! process ID is never used: for receives it is often the System process, not the owner. Loopback destinations
//! (127.0.0.0/8, ::1 and the IPv4-mapped 127.x form) are skipped, because they are not network traffic.
//!
//! Rates: the callback adds the bytes to the totals of each process, which grow since the session started. The
//! sampler keeps the totals of the previous reading and divides the difference by the time between the two
//! readings, which is the shell's monotonic clock. The first reading after the start is a gap (an empty list),
//! and so is a reading after the clock went back.
//!
//! Names: the image file name of each process with traffic, read with `OpenProcess` (query limited) and
//! `QueryFullProcessImageNameW`, cached by process ID until the source is released. The system process (ID 4) is
//! `System`, and a process whose image cannot be read is named by its ID as text.
//!
//! Errors: a process that is not elevated reports `NeedsElevation` and starts nothing. Every failure of the session
//! (start, enable, open, or a consumer thread that ended) reports `UnsupportedOs`, including access denied in an
//! elevated process. The Win32 code of the last failed start is kept for the self-check (`net_probe --sampler`).

use std::collections::{BTreeMap, HashMap};
use std::ffi::c_void;
use std::mem::size_of;
use std::net::{IpAddr, Ipv4Addr, Ipv6Addr};
use std::ptr::{null, null_mut};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};
use std::thread::JoinHandle;

use windows_sys::core::GUID;
use windows_sys::Win32::Foundation::{CloseHandle, HANDLE};
use windows_sys::Win32::Security::{
    GetTokenInformation, TokenElevation, TOKEN_ELEVATION, TOKEN_QUERY,
};
use windows_sys::Win32::System::Diagnostics::Etw::{
    CloseTrace, EnableTraceEx2, OpenTraceW, ProcessTrace, StartTraceW, TdhGetProperty,
    TdhGetPropertySize, CONTROLTRACE_HANDLE, EVENT_CONTROL_CODE_ENABLE_PROVIDER, EVENT_RECORD,
    EVENT_TRACE_LOGFILEW, EVENT_TRACE_LOGFILEW_0, EVENT_TRACE_LOGFILEW_1, PROCESSTRACE_HANDLE,
    PROCESS_TRACE_MODE_EVENT_RECORD, PROCESS_TRACE_MODE_REAL_TIME, PROPERTY_DATA_DESCRIPTOR,
};
use windows_sys::Win32::System::Threading::{GetCurrentProcess, OpenProcessToken};

use super::fps_etw::{
    file_name, image_path, stop_by_name, stop_controller, wide_name, SessionProperties,
};
use crate::{net_process_order, NetProcessRow, Reason, Sampled, MAX_PROCESS_ROWS};

/// Name of the real-time session. A session with this name left by an earlier crash is stopped at start.
const SESSION_NAME: &str = "Vitalis-NET";

/// The `Microsoft-Windows-Kernel-Network` provider, {7DD42A49-5329-4832-8DFD-43D979153A88}.
const KERNEL_NETWORK: GUID = GUID {
    data1: 0x7DD4_2A49,
    data2: 0x5329,
    data3: 0x4832,
    data4: [0x8D, 0xFD, 0x43, 0xD9, 0x79, 0x15, 0x3A, 0x88],
};

/// The IPv4 and IPv6 keywords of the provider. The other keywords would add events that are not counted.
const KEYWORD_IPV4: u64 = 0x10;
const KEYWORD_IPV6: u64 = 0x20;
/// Informational level, the level of every send and receive event of the manifest.
const LEVEL_INFORMATIONAL: u8 = 4;

/// Event IDs of a send (TCPv4, TCPv6, UDPv4, UDPv6) and of a receive, verified by the manifest and the probe.
const SEND_IDS: [u16; 4] = [10, 26, 42, 58];
const RECV_IDS: [u16; 4] = [11, 27, 43, 59];

/// Event IDs below this bound are counted one by one for the self-check. The provider uses IDs up to 59.
const EVENT_ID_LIMIT: usize = 128;

/// Rows of the list kept at least: the processes with the most bytes per second, see [`ranked_rows`]. The
/// `process_rows` setting raises the limit above this value, see [`NetProcessSampler::candidate_limit`].
const CANDIDATE_LIMIT: usize = 8;
/// Image names kept by process ID. The cache is cleared when it grows past this, so it stays small.
const NAME_CACHE_LIMIT: usize = 512;

/// The process ID and the name of the system process, which the list shows as `System`.
const SYSTEM_PID: u32 = 4;
const SYSTEM_NAME: &str = "System";

/// UTF-16 units of a property name, with its terminating NUL. The longest name the decoder asks for is 9 units.
const NAME_CAPACITY: usize = 32;
/// The largest property the decoder reads: an IPv6 address, 16 bytes.
const MAX_PROPERTY_BYTES: usize = 16;

/// `INVALID_PROCESSTRACE_HANDLE`, returned by `OpenTraceW` on failure.
const INVALID_TRACE_HANDLE: u64 = u64::MAX;

/// The direction of a counted event: a receive adds to `down`, a send adds to `up`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) enum Direction {
    Down,
    Up,
}

/// The direction of an event ID, or `None` for an ID that is not a send or a receive.
pub(crate) fn direction_of(id: u16) -> Option<Direction> {
    if SEND_IDS.contains(&id) {
        Some(Direction::Up)
    } else if RECV_IDS.contains(&id) {
        Some(Direction::Down)
    } else {
        None
    }
}

/// The fields of one event, read by property name. The Windows implementation calls TDH; tests use a fake.
pub(crate) trait PropertyReader {
    /// The process ID in the event header. It is reported for the self-check only: the bytes belong to the
    /// `PID` property, because the header names the wrong process for many receives.
    fn header_process_id(&self) -> u32;

    /// The unsigned integer property `name`, of 1, 2, 4 or 8 bytes, little-endian. `None` when the event has no
    /// such property or it has another size.
    fn unsigned(&self, name: &str) -> Option<u64>;

    /// The address property `name`: 4 bytes for IPv4, 16 for IPv6. `None` when the event has no such property.
    fn address(&self, name: &str) -> Option<IpAddr>;
}

/// What one send or receive event contributes.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) enum Outcome {
    /// Bytes of a process, in one direction.
    Counted {
        pid: u32,
        direction: Direction,
        bytes: u64,
    },
    /// The destination is loopback, which is not network traffic.
    Loopback,
    /// The event lacks its process ID or its size, so its bytes cannot be attributed.
    Unreadable,
}

/// Decodes one event of a send or receive ID. `None` for any other ID, which is not counted.
pub(crate) fn decode(id: u16, event: &dyn PropertyReader) -> Option<Outcome> {
    let direction = direction_of(id)?;
    let (Some(pid), Some(bytes)) = (pid_property(event), size_property(event)) else {
        return Some(Outcome::Unreadable);
    };
    // The destination is `daddr`. Without it (the probe saw events without a destination), `saddr` is used.
    let destination = event.address("daddr").or_else(|| event.address("saddr"));
    if destination.is_some_and(is_loopback) {
        return Some(Outcome::Loopback);
    }
    Some(Outcome::Counted {
        pid,
        direction,
        bytes,
    })
}

/// The owner of the bytes: the `PID` property, or `ProcessId` when the event names it so.
fn pid_property(event: &dyn PropertyReader) -> Option<u32> {
    event
        .unsigned("PID")
        .or_else(|| event.unsigned("ProcessId"))
        .and_then(|pid| u32::try_from(pid).ok())
}

/// The bytes of the event: the `size` property, or `NumBytes` when the event names it so.
fn size_property(event: &dyn PropertyReader) -> Option<u64> {
    event
        .unsigned("size")
        .or_else(|| event.unsigned("NumBytes"))
}

/// True for an address that stays on this machine: 127.0.0.0/8, ::1 and the IPv4-mapped 127.x form.
pub(crate) fn is_loopback(address: IpAddr) -> bool {
    address.to_canonical().is_loopback()
}

/// An address from the bytes of a property: four bytes are IPv4, sixteen are IPv6, in network order.
pub(crate) fn address_of(bytes: &[u8]) -> Option<IpAddr> {
    if let Ok(octets) = <[u8; 4]>::try_from(bytes) {
        return Some(IpAddr::V4(Ipv4Addr::from(octets)));
    }
    <[u8; 16]>::try_from(bytes)
        .ok()
        .map(|octets| IpAddr::V6(Ipv6Addr::from(octets)))
}

/// The cumulative bytes of one process since the session started.
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub(crate) struct Counters {
    pub(crate) down: u64,
    pub(crate) up: u64,
}

/// Adds the bytes of one counted event to the totals of its process.
pub(crate) fn add(totals: &mut HashMap<u32, Counters>, pid: u32, direction: Direction, bytes: u64) {
    let entry = totals.entry(pid).or_default();
    match direction {
        Direction::Down => entry.down = entry.down.saturating_add(bytes),
        Direction::Up => entry.up = entry.up.saturating_add(bytes),
    }
}

/// The rate of one process between two readings, in bytes per second.
#[derive(Debug, Clone, Copy, PartialEq)]
pub(crate) struct Rate {
    pub(crate) pid: u32,
    pub(crate) down: f64,
    pub(crate) up: f64,
}

/// Turns the cumulative totals of two readings into rates. It keeps the totals of the last reading.
#[derive(Debug, Default)]
pub(crate) struct RateMeter {
    /// The time and the totals of the last reading, `None` before the first one.
    previous: Option<(u64, HashMap<u32, Counters>)>,
}

impl RateMeter {
    /// A meter with no reading yet.
    pub(crate) fn new() -> Self {
        Self::default()
    }

    /// Takes the live totals read at `now_ms` and returns the rates since the last reading, the processes with a
    /// nonzero rate only. `None` is a gap: the first reading, or a time that is not after the last one (the
    /// clock went back, or no time passed). The totals of this reading become the reference for the next one.
    /// After a rate is computed, the processes that did not move are removed from `totals`: an idle process has no
    /// rate, and it starts again from zero when it sends. The map therefore holds only the processes with traffic
    /// since the previous reading.
    pub(crate) fn observe(
        &mut self,
        now_ms: u64,
        totals: &mut HashMap<u32, Counters>,
    ) -> Option<Vec<Rate>> {
        let (rates, mut reference) = match self.previous.take() {
            Some((before_ms, mut before)) => {
                let rates = if now_ms > before_ms {
                    let seconds = (now_ms - before_ms) as f64 / 1000.0;
                    let rates = rates_between(&before, totals, seconds);
                    totals.retain(|pid, counters| {
                        before.get(pid).copied().unwrap_or_default() != *counters
                    });
                    Some(rates)
                } else {
                    None
                };
                // The buffer of the old reference is reused, so a tick allocates nothing once it has grown.
                before.clear();
                (rates, before)
            }
            None => (None, HashMap::new()),
        };
        reference.extend(totals.iter().map(|(&pid, &counters)| (pid, counters)));
        self.previous = Some((now_ms, reference));
        rates
    }
}

/// The rates of every process of `now` over `seconds`. A process new in `now` starts from zero.
fn rates_between(
    before: &HashMap<u32, Counters>,
    now: &HashMap<u32, Counters>,
    seconds: f64,
) -> Vec<Rate> {
    now.iter()
        .filter_map(|(&pid, counters)| {
            let previous = before.get(&pid).copied().unwrap_or_default();
            let down = counters.down.saturating_sub(previous.down) as f64 / seconds;
            let up = counters.up.saturating_sub(previous.up) as f64 / seconds;
            (down > 0.0 || up > 0.0).then_some(Rate { pid, down, up })
        })
        .collect()
}

/// The rows of the list: the rows with traffic, in the order of [`net_process_order`], at most `limit`. A row with no
/// traffic, or with a rate that is not a number, is left out. `limit` is at least 1.
pub(crate) fn ranked_rows(rows: Vec<NetProcessRow>, limit: usize) -> Vec<NetProcessRow> {
    let mut rows: Vec<NetProcessRow> = rows
        .into_iter()
        .filter(|row| {
            let total = row.total_bytes_per_s();
            total.is_finite() && total > 0.0
        })
        .collect();
    rows.sort_by(net_process_order);
    rows.truncate(limit);
    rows
}

/// The rows of the list for `rates`, at most `limit`. The processes that can make the list are named by `name`, and
/// then ranked by [`ranked_rows`]. A process outside the candidates is never named.
pub(crate) fn list_rows(
    rates: Vec<Rate>,
    limit: usize,
    mut name: impl FnMut(u32) -> String,
) -> Vec<NetProcessRow> {
    let rows = top_rates(rates, limit)
        .into_iter()
        .map(|rate| NetProcessRow {
            pid: rate.pid,
            name: name(rate.pid),
            down_bytes_per_s: rate.down,
            up_bytes_per_s: rate.up,
        })
        .collect();
    ranked_rows(rows, limit)
}

/// The candidates of [`ranked_rows`]: the busiest `limit` rates and every rate equal to the last of them. A tie at
/// the cutoff stays in, so the name decides it in the ranking, as it would with every row. `limit` is at least 1.
fn top_rates(mut rates: Vec<Rate>, limit: usize) -> Vec<Rate> {
    if rates.len() > limit {
        let total = |rate: &Rate| rate.down + rate.up;
        rates.select_nth_unstable_by(limit - 1, |a, b| total(b).total_cmp(&total(a)));
        let cutoff = total(&rates[limit - 1]);
        rates.retain(|rate| total(rate) >= cutoff);
    }
    rates
}

/// The name of a process in the list: `System` for the system process, the file name of its image, or the process
/// ID as text when the image cannot be read.
pub(crate) fn display_name(pid: u32, image: Option<&str>) -> String {
    if pid == SYSTEM_PID {
        return SYSTEM_NAME.to_owned();
    }
    image
        .map(file_name)
        .filter(|name| !name.is_empty())
        .map_or_else(|| pid.to_string(), str::to_owned)
}

/// True when the calling process is elevated: its token has `TokenIsElevated` set. A failed query counts as not
/// elevated, so the list then reports `NeedsElevation`.
pub(crate) fn is_elevated() -> bool {
    let mut token: HANDLE = null_mut();
    // SAFETY: GetCurrentProcess returns a pseudo handle that needs no closing. `token` receives a handle that is
    // closed below when the call succeeds.
    if unsafe { OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mut token) } == 0 {
        return false;
    }
    let mut elevation = TOKEN_ELEVATION { TokenIsElevated: 0 };
    let mut returned: u32 = 0;
    // SAFETY: `elevation` is a TOKEN_ELEVATION of the size given, and `returned` is a valid out pointer.
    let ok = unsafe {
        GetTokenInformation(
            token,
            TokenElevation,
            (&mut elevation as *mut TOKEN_ELEVATION).cast::<c_void>(),
            size_of::<TOKEN_ELEVATION>() as u32,
            &mut returned,
        )
    };
    // SAFETY: `token` came from OpenProcessToken above and is closed once.
    unsafe { CloseHandle(token) };
    ok != 0 && elevation.TokenIsElevated != 0
}

/// Stops a `Vitalis-NET` session that an earlier crash left running, so that no provider stays enabled. The
/// resident app calls it once at its start. An unelevated process makes no ETW call (see the module
/// documentation), so without elevation this does nothing.
pub fn stop_stale_session() {
    if is_elevated() {
        stop_by_name(&wide_name(SESSION_NAME));
    }
}

/// The event as TDH reads it. The properties are looked up by name, so no offset of the event depends on the
/// layout of the other properties.
struct EtwEvent<'a> {
    record: &'a EVENT_RECORD,
}

impl EtwEvent<'_> {
    /// The bytes of the property `name` and their count, when the property exists and is at most 16 bytes long.
    fn property(&self, name: &str) -> Option<([u8; MAX_PROPERTY_BYTES], usize)> {
        // The last unit stays zero, so the name is always NUL-terminated.
        if name.encode_utf16().count() >= NAME_CAPACITY {
            return None;
        }
        let mut units = [0u16; NAME_CAPACITY];
        for (slot, unit) in units.iter_mut().zip(name.encode_utf16()) {
            *slot = unit;
        }
        let descriptor = PROPERTY_DATA_DESCRIPTOR {
            PropertyName: units.as_ptr() as u64,
            ArrayIndex: u32::MAX,
            Reserved: 0,
        };
        let mut size: u32 = 0;
        // SAFETY: the record is valid for the callback, `descriptor` names `units`, which lives across the call,
        // and `size` is a valid out pointer. A null context means the event's own manifest.
        let code = unsafe { TdhGetPropertySize(self.record, 0, null(), 1, &descriptor, &mut size) };
        if code != 0 || size == 0 || size as usize > MAX_PROPERTY_BYTES {
            return None;
        }
        let mut buffer = [0u8; MAX_PROPERTY_BYTES];
        // SAFETY: `buffer` holds 16 bytes and `size` is at most 16, so TDH writes inside it.
        let code = unsafe {
            TdhGetProperty(
                self.record,
                0,
                null(),
                1,
                &descriptor,
                size,
                buffer.as_mut_ptr(),
            )
        };
        (code == 0).then_some((buffer, size as usize))
    }
}

impl PropertyReader for EtwEvent<'_> {
    fn header_process_id(&self) -> u32 {
        self.record.EventHeader.ProcessId
    }

    fn unsigned(&self, name: &str) -> Option<u64> {
        let (bytes, len) = self.property(name)?;
        match len {
            1 | 2 | 4 | 8 => {
                let mut word = [0u8; 8];
                word[..len].copy_from_slice(&bytes[..len]);
                Some(u64::from_le_bytes(word))
            }
            _ => None,
        }
    }

    fn address(&self, name: &str) -> Option<IpAddr> {
        let (bytes, len) = self.property(name)?;
        address_of(&bytes[..len])
    }
}

/// The totals and the diagnostics that the callback writes. The lock is held for a few integer writes per
/// counted event, and for the text of the first event of each ID.
#[derive(Default)]
struct State {
    /// Cumulative bytes of each process.
    totals: HashMap<u32, Counters>,
    /// The first counted event of each ID, as text, for the self-check.
    samples: BTreeMap<u16, String>,
    /// Events whose destination is loopback.
    loopback: u64,
    /// Send and receive events without a process ID or a size.
    unreadable: u64,
}

/// What the consumer thread and the sampler share. Event counts are atomics, so the callback counts every
/// event without taking the lock.
struct Shared {
    /// Events of the provider by ID, for the IDs below [`EVENT_ID_LIMIT`].
    by_id: [AtomicU64; EVENT_ID_LIMIT],
    /// Events with an ID of [`EVENT_ID_LIMIT`] or more.
    other: AtomicU64,
    state: Mutex<State>,
}

impl Shared {
    fn new() -> Self {
        Shared {
            by_id: std::array::from_fn(|_| AtomicU64::new(0)),
            other: AtomicU64::new(0),
            state: Mutex::new(State::default()),
        }
    }

    /// Counts one event of the provider, whatever its ID.
    fn count_event(&self, id: u16) {
        match self.by_id.get(usize::from(id)) {
            Some(counter) => counter.fetch_add(1, Ordering::Relaxed),
            None => self.other.fetch_add(1, Ordering::Relaxed),
        };
    }

    /// Decodes one send or receive event and adds its bytes to the totals of its process.
    fn record(&self, id: u16, event: &dyn PropertyReader) {
        let outcome = decode(id, event);
        let mut state = self.lock();
        match outcome {
            Some(Outcome::Counted {
                pid,
                direction,
                bytes,
            }) => {
                add(&mut state.totals, pid, direction, bytes);
                state.samples.entry(id).or_insert_with(|| describe(event));
            }
            Some(Outcome::Loopback) => state.loopback += 1,
            Some(Outcome::Unreadable) | None => state.unreadable += 1,
        }
    }

    fn lock(&self) -> MutexGuard<'_, State> {
        // A poisoned lock still holds consistent counters, because each update is a few integer writes.
        self.state.lock().unwrap_or_else(PoisonError::into_inner)
    }

    /// The events counted per ID, ascending, for the IDs that had any.
    fn events_by_id(&self) -> Vec<(u16, u64)> {
        self.by_id
            .iter()
            .enumerate()
            .filter_map(|(id, counter)| {
                let count = counter.load(Ordering::Relaxed);
                (count > 0).then_some((id as u16, count))
            })
            .collect()
    }
}

/// The fields of an event as text, for the self-check: the header process ID next to the owner in the `PID`
/// property, and the bytes and the addresses that the decoder reads.
fn describe(event: &dyn PropertyReader) -> String {
    format!(
        "header pid {}, PID {:?}, size {:?}, daddr {:?}, saddr {:?}",
        event.header_process_id(),
        pid_property(event),
        size_property(event),
        event.address("daddr"),
        event.address("saddr"),
    )
}

/// The ETW event callback. It runs on the consumer thread and only updates the shared state.
///
/// # Safety
///
/// ETW calls it with a valid record or null. UserContext is the `Shared` pointer that `start_session` set.
unsafe extern "system" fn on_event_record(record: *mut EVENT_RECORD) {
    // SAFETY: ETW passes a valid record for the duration of the call, or null.
    let Some(record) = (unsafe { record.as_ref() }) else {
        return;
    };
    // SAFETY: UserContext is the `Shared` pointer of `start_session`. It stays alive until the consumer thread
    // is joined, which happens before the `Session` releases it.
    let Some(shared) = (unsafe { (record.UserContext as *const Shared).as_ref() }) else {
        return;
    };
    let id = record.EventHeader.EventDescriptor.Id;
    shared.count_event(id);
    if direction_of(id).is_none() {
        return;
    }
    shared.record(id, &EtwEvent { record });
}

/// A running session: the controller, the trace, the consumer thread and the state it writes. Dropping it stops
/// the session and joins the thread, so nothing is left behind.
struct Session {
    controller: CONTROLTRACE_HANDLE,
    trace: PROCESSTRACE_HANDLE,
    consumer: Option<JoinHandle<()>>,
    shared: Arc<Shared>,
    /// The session name, NUL-terminated, which the stop call needs.
    name: Vec<u16>,
}

impl Drop for Session {
    fn drop(&mut self) {
        // Stopping the session ends ProcessTrace, so the thread returns and is joined before the shared
        // state that the callback points to is released.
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

/// The Win32 error of the calling thread, as a code.
fn last_error() -> u32 {
    std::io::Error::last_os_error().raw_os_error().unwrap_or(0) as u32
}

/// Starts the session `name` (NUL-terminated), enables the provider and starts the consumer thread. On failure it
/// returns the step that failed and its Win32 code, and whatever was started is stopped again.
fn start_session(name: &[u16]) -> Result<Session, (&'static str, u32)> {
    // A session left by an earlier crash has the same name. Stopping it lets StartTraceW succeed. The result is
    // ignored: when no such session exists, StartTraceW reports the real state.
    stop_by_name(name);

    let mut properties = SessionProperties::new(name);
    let mut controller = CONTROLTRACE_HANDLE::default();
    // SAFETY: `controller` receives the handle, and the name and the properties are valid for the call.
    let code = unsafe { StartTraceW(&mut controller, name.as_ptr(), properties.as_mut_ptr()) };
    if code != 0 {
        return Err(("StartTraceW", code));
    }

    // SAFETY: the provider GUID is a static, and a null parameter pointer means no extra parameters.
    let code = unsafe {
        EnableTraceEx2(
            controller,
            &KERNEL_NETWORK,
            EVENT_CONTROL_CODE_ENABLE_PROVIDER,
            LEVEL_INFORMATIONAL,
            KEYWORD_IPV4 | KEYWORD_IPV6,
            0,
            0,
            null(),
        )
    };
    if code != 0 {
        stop_controller(controller, name);
        return Err(("EnableTraceEx2", code));
    }

    let shared = Arc::new(Shared::new());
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
    // SAFETY: `logfile` is initialized above. The name is alive during the call, and the context is alive until
    // the consumer thread is joined.
    let trace = unsafe { OpenTraceW(&mut logfile) };
    if trace.Value == INVALID_TRACE_HANDLE {
        let code = last_error();
        stop_controller(controller, name);
        return Err(("OpenTraceW", code));
    }

    let spawned = std::thread::Builder::new()
        .name("vitalis-net".to_owned())
        .spawn(move || {
            let handles = [trace];
            // SAFETY: `handles` holds one open trace handle for the call. ProcessTrace returns after the session
            // stops.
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
        Err(error) => {
            stop_controller(controller, name);
            // SAFETY: `trace` came from OpenTraceW and no thread uses it.
            unsafe { CloseTrace(trace) };
            Err(("thread", error.raw_os_error().unwrap_or(0) as u32))
        }
    }
}

/// What the self-check shows: the state of the sampler and the counts of the session. See `net_probe --sampler`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct NetProcessDiagnostics {
    /// True when the process is elevated.
    pub elevated: bool,
    /// True while the session and its consumer thread exist.
    pub running: bool,
    /// The step and the Win32 code of the last failed start, if any.
    pub last_failure: Option<(&'static str, u32)>,
    /// Events of the provider by ID, ascending, for the IDs that had any.
    pub events_by_id: Vec<(u16, u64)>,
    /// Events with an ID of 128 or more.
    pub other_events: u64,
    /// Send and receive events whose destination is loopback.
    pub loopback_events: u64,
    /// Send and receive events without a process ID or a size.
    pub unreadable_events: u64,
    /// The first counted event of each ID, as text.
    pub decoded: Vec<String>,
}

/// The per-process network list (`NET_PROCESSES`). See the module documentation.
///
/// Nothing is started until a reading is requested in an elevated process. Releasing the sampler, or dropping it,
/// stops the session and joins its thread.
pub struct NetProcessSampler {
    /// The running session. It exists only while the reading is requested and the process is elevated.
    session: Option<Session>,
    /// `Ok` while the session may run, else the reason it cannot. Kept until release, so that a failed start is
    /// not retried on every tick.
    status: Sampled<()>,
    /// The step and Win32 code of the last failed start, for the self-check.
    last_failure: Option<(&'static str, u32)>,
    /// The session name, NUL-terminated. `Vitalis-NET` unless a test or the self-check replaces it.
    session_name: Vec<u16>,
    /// Whether the process is elevated. The default checks the token; tests replace it.
    elevation_check: fn() -> bool,
    /// Turns the totals of two readings into rates.
    meter: RateMeter,
    /// Image names by process ID, until release.
    names: HashMap<u32, String>,
    /// Rows the list keeps: the `process_rows` setting, between 1 and [`MAX_PROCESS_ROWS`]. It starts at the Windows
    /// default and is changed by [`NetProcessSampler::set_rows`].
    rows: usize,
}

impl Default for NetProcessSampler {
    fn default() -> Self {
        Self::new()
    }
}

impl NetProcessSampler {
    /// Creates the sampler with nothing running. The session is `Vitalis-NET`.
    pub fn new() -> Self {
        Self::with_session_name(SESSION_NAME)
    }

    /// Creates the sampler with the session named `name`. The application uses [`NetProcessSampler::new`]; a
    /// test or the self-check uses another name, because starting a session stops any session with the same name.
    pub fn with_session_name(name: &str) -> Self {
        Self::with_elevation_check(name, is_elevated)
    }

    /// Creates the sampler with the session named `name` and `elevation_check` in place of the token check.
    /// Tests use a check that answers "not elevated", so that no ETW call is made on any machine.
    pub(crate) fn with_elevation_check(name: &str, elevation_check: fn() -> bool) -> Self {
        NetProcessSampler {
            session: None,
            status: Ok(()),
            last_failure: None,
            session_name: super::fps_etw::wide_name(name),
            elevation_check,
            meter: RateMeter::new(),
            names: HashMap::new(),
            rows: super::DEFAULT_ROWS,
        }
    }

    /// True while the session and its consumer thread exist.
    pub fn is_running(&self) -> bool {
        self.session.is_some()
    }

    /// The list for the tick at `now_ms`, the shell's monotonic clock in milliseconds: the processes with traffic
    /// since the previous reading, most first. The first reading after the start is an empty list (a gap).
    ///
    /// Returns `Err(NeedsElevation)` when the process is not elevated, without any ETW call, and `Err(UnsupportedOs)`
    /// when the session cannot start or its consumer thread has ended. Both reasons stay until [`Self::release`].
    pub fn sample(&mut self, now_ms: u64) -> Sampled<Vec<NetProcessRow>> {
        if self.session.is_none() {
            self.status?;
            if !(self.elevation_check)() {
                self.status = Err(Reason::NeedsElevation);
                return Err(Reason::NeedsElevation);
            }
            match start_session(&self.session_name) {
                Ok(session) => {
                    self.session = Some(session);
                    self.last_failure = None;
                }
                Err(failure) => {
                    self.last_failure = Some(failure);
                    self.status = Err(Reason::UnsupportedOs);
                    return Err(Reason::UnsupportedOs);
                }
            }
        }

        let ended = self
            .session
            .as_ref()
            .and_then(|session| session.consumer.as_ref())
            .is_some_and(JoinHandle::is_finished);
        if ended {
            // The thread stopped on its own: the session is released now and the reason waits for a new request.
            self.session = None;
            self.status = Err(Reason::UnsupportedOs);
            return Err(Reason::UnsupportedOs);
        }

        // The rates are computed under the callback lock from the live totals, which are not copied. Only the
        // rows that can be kept are named, see `list_rows`.
        let rates = match self.session.as_ref() {
            Some(session) => {
                let mut state = session.shared.lock();
                self.meter.observe(now_ms, &mut state.totals)
            }
            None => return Err(Reason::UnsupportedOs),
        };
        match rates {
            None => Ok(Vec::new()),
            Some(rates) => Ok(list_rows(rates, self.candidate_limit(), |pid| {
                self.name_of(pid)
            })),
        }
    }

    /// The image name of a process, read once and kept in the cache.
    fn name_of(&mut self, pid: u32) -> String {
        if let Some(name) = self.names.get(&pid) {
            return name.clone();
        }
        if self.names.len() >= NAME_CACHE_LIMIT {
            self.names.clear();
        }
        let image = if pid == SYSTEM_PID {
            None
        } else {
            image_path(pid)
        };
        let name = display_name(pid, image.as_deref());
        self.names.insert(pid, name.clone());
        name
    }

    /// Stops the session and joins its thread, and forgets the rates, the names and the failure. The next
    /// request starts from a gap. The row setting is kept.
    pub fn release(&mut self) {
        self.session = None;
        self.status = Ok(());
        self.last_failure = None;
        self.meter = RateMeter::new();
        self.names.clear();
    }

    /// Sets how many rows the list keeps, between 1 and [`MAX_PROCESS_ROWS`]. It survives
    /// [`NetProcessSampler::release`].
    pub fn set_rows(&mut self, rows: usize) {
        self.rows = rows.clamp(1, MAX_PROCESS_ROWS);
    }

    /// How many rows the list keeps at most: the setting, and never fewer than [`CANDIDATE_LIMIT`].
    pub(crate) fn candidate_limit(&self) -> usize {
        self.rows.max(CANDIDATE_LIMIT)
    }

    /// What the self-check shows: the elevation, whether the session runs, the last failed start and the event
    /// counts of the running session. Nothing is started by this call.
    pub fn diagnostics(&self) -> NetProcessDiagnostics {
        let mut diagnostics = NetProcessDiagnostics {
            elevated: (self.elevation_check)(),
            running: self.session.is_some(),
            last_failure: self.last_failure,
            events_by_id: Vec::new(),
            other_events: 0,
            loopback_events: 0,
            unreadable_events: 0,
            decoded: Vec::new(),
        };
        if let Some(session) = self.session.as_ref() {
            let state = session.shared.lock();
            diagnostics.events_by_id = session.shared.events_by_id();
            diagnostics.other_events = session.shared.other.load(Ordering::Relaxed);
            diagnostics.loopback_events = state.loopback;
            diagnostics.unreadable_events = state.unreadable;
            diagnostics.decoded = state
                .samples
                .iter()
                .map(|(id, text)| format!("id {id}: {text}"))
                .collect();
        }
        diagnostics
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// An event with the given fields. The header process ID is set apart from the `PID` property on purpose.
    #[derive(Default)]
    struct FakeEvent {
        header: u32,
        numbers: Vec<(&'static str, u64)>,
        addresses: Vec<(&'static str, IpAddr)>,
    }

    impl FakeEvent {
        /// A send or receive with a `PID`, a `size` and a destination `daddr`, and the header named as `header`.
        fn traffic(header: u32, pid: u64, size: u64, daddr: &str) -> Self {
            FakeEvent {
                header,
                numbers: vec![("PID", pid), ("size", size)],
                addresses: vec![("daddr", ip(daddr))],
            }
        }

        fn without(mut self, name: &str) -> Self {
            self.numbers.retain(|(field, _)| *field != name);
            self.addresses.retain(|(field, _)| *field != name);
            self
        }

        fn with_address(mut self, name: &'static str, address: &str) -> Self {
            self.addresses.retain(|(field, _)| *field != name);
            self.addresses.push((name, ip(address)));
            self
        }
    }

    impl PropertyReader for FakeEvent {
        fn header_process_id(&self) -> u32 {
            self.header
        }

        fn unsigned(&self, name: &str) -> Option<u64> {
            self.numbers
                .iter()
                .find(|(field, _)| *field == name)
                .map(|(_, value)| *value)
        }

        fn address(&self, name: &str) -> Option<IpAddr> {
            self.addresses
                .iter()
                .find(|(field, _)| *field == name)
                .map(|(_, address)| *address)
        }
    }

    fn ip(text: &str) -> IpAddr {
        text.parse().expect("a test address")
    }

    fn row(pid: u32, name: &str, down: f64, up: f64) -> NetProcessRow {
        NetProcessRow {
            pid,
            name: name.to_owned(),
            down_bytes_per_s: down,
            up_bytes_per_s: up,
        }
    }

    fn counted(pid: u32, direction: Direction, bytes: u64) -> Outcome {
        Outcome::Counted {
            pid,
            direction,
            bytes,
        }
    }

    #[test]
    fn direction_follows_the_manifest_event_ids() {
        for id in [10, 26, 42, 58] {
            assert_eq!(direction_of(id), Some(Direction::Up), "send {id}");
        }
        for id in [11, 27, 43, 59] {
            assert_eq!(direction_of(id), Some(Direction::Down), "receive {id}");
        }
        // Connect, accept, disconnect, retransmit and failure events are not counted.
        for id in [12, 13, 17, 18, 28, 29, 32, 34, 49] {
            assert_eq!(direction_of(id), None, "event {id}");
        }
    }

    #[test]
    fn the_pid_property_names_the_owner_not_the_header_process() {
        // The header names System (4) for this receive, as the probe saw it for many receives. The bytes go to
        // the owner in the PID property.
        let event = FakeEvent::traffic(4, 27_500, 1_500, "10.0.0.5");
        assert_eq!(
            decode(11, &event),
            Some(counted(27_500, Direction::Down, 1_500))
        );
    }

    #[test]
    fn a_process_id_property_named_processid_is_read_when_pid_is_absent() {
        let mut event = FakeEvent::traffic(4, 0, 700, "10.0.0.5").without("PID");
        event.numbers.push(("ProcessId", 812));
        assert_eq!(decode(42, &event), Some(counted(812, Direction::Up, 700)));
    }

    #[test]
    fn size_falls_back_to_numbytes() {
        let mut event = FakeEvent::traffic(4, 9, 0, "10.0.0.5").without("size");
        event.numbers.push(("NumBytes", 640));
        assert_eq!(decode(43, &event), Some(counted(9, Direction::Down, 640)));
    }

    #[test]
    fn an_event_without_a_pid_or_a_size_is_unreadable_and_never_charged_to_the_header() {
        let no_pid = FakeEvent::traffic(4, 9, 100, "10.0.0.5").without("PID");
        assert_eq!(decode(10, &no_pid), Some(Outcome::Unreadable));
        let no_size = FakeEvent::traffic(4, 9, 100, "10.0.0.5").without("size");
        assert_eq!(decode(10, &no_size), Some(Outcome::Unreadable));
    }

    #[test]
    fn loopback_destinations_are_skipped() {
        for destination in ["127.0.0.1", "127.5.5.5", "::1", "::ffff:127.0.0.1"] {
            let event = FakeEvent::traffic(4, 9, 100, destination);
            assert_eq!(decode(10, &event), Some(Outcome::Loopback), "{destination}");
        }
        // Without a destination, the source decides.
        let source_only = FakeEvent::traffic(4, 9, 100, "10.0.0.5")
            .without("daddr")
            .with_address("saddr", "127.0.0.1");
        assert_eq!(decode(11, &source_only), Some(Outcome::Loopback));
    }

    #[test]
    fn other_addresses_are_counted_including_ipv6_and_link_local() {
        for destination in ["192.168.1.5", "8.8.8.8", "2001:4860:4860::8888", "fe80::1"] {
            let event = FakeEvent::traffic(4, 9, 100, destination);
            assert_eq!(
                decode(26, &event),
                Some(counted(9, Direction::Up, 100)),
                "{destination}"
            );
        }
    }

    #[test]
    fn is_loopback_covers_ipv4_ipv6_and_the_mapped_form_only() {
        for loopback in ["127.0.0.1", "127.5.5.5", "::1", "::ffff:127.0.0.1"] {
            assert!(is_loopback(ip(loopback)), "{loopback}");
        }
        for other in [
            "192.168.1.5",
            "8.8.8.8",
            "2001:4860:4860::8888",
            "fe80::1",
            "::ffff:10.0.0.1",
        ] {
            assert!(!is_loopback(ip(other)), "{other}");
        }
    }

    #[test]
    fn an_address_is_ipv4_from_four_bytes_and_ipv6_from_sixteen() {
        assert_eq!(address_of(&[10, 0, 0, 5]), Some(ip("10.0.0.5")));
        let mut v6 = [0u8; 16];
        v6[0] = 0x20;
        v6[1] = 0x01;
        v6[15] = 0x88;
        assert_eq!(address_of(&v6), Some(ip("2001::88")));
        assert_eq!(address_of(&[1, 2, 3, 4, 5, 6, 7, 8]), None);
        assert_eq!(address_of(&[]), None);
    }

    #[test]
    fn the_rate_is_the_difference_over_the_elapsed_time() {
        let mut meter = RateMeter::new();
        let mut first = HashMap::new();
        add(&mut first, 7, Direction::Down, 1_000);
        assert_eq!(
            meter.observe(0, &mut first),
            None,
            "the first reading is a gap"
        );

        let mut second = HashMap::new();
        add(&mut second, 7, Direction::Down, 3_000);
        add(&mut second, 7, Direction::Up, 500);
        assert_eq!(
            meter.observe(2_000, &mut second),
            Some(vec![Rate {
                pid: 7,
                down: 1_000.0,
                up: 250.0,
            }])
        );
    }

    #[test]
    fn a_process_that_appears_later_starts_from_zero() {
        let mut meter = RateMeter::new();
        meter.observe(0, &mut HashMap::new());
        let mut totals = HashMap::new();
        add(&mut totals, 9, Direction::Up, 4_000);
        assert_eq!(
            meter.observe(1_000, &mut totals),
            Some(vec![Rate {
                pid: 9,
                down: 0.0,
                up: 4_000.0,
            }])
        );
    }

    #[test]
    fn a_clock_that_goes_back_or_stands_still_is_a_gap() {
        let mut meter = RateMeter::new();
        let mut totals = HashMap::new();
        add(&mut totals, 1, Direction::Down, 100);
        meter.observe(5_000, &mut totals.clone());
        assert_eq!(
            meter.observe(4_000, &mut totals.clone()),
            None,
            "clock went back"
        );
        assert_eq!(meter.observe(4_000, &mut totals), None, "no time passed");
    }

    #[test]
    fn an_idle_process_is_dropped_and_starts_again_from_zero() {
        let mut meter = RateMeter::new();
        let mut totals = HashMap::new();
        add(&mut totals, 7, Direction::Down, 1_000);
        meter.observe(0, &mut totals);
        assert_eq!(
            meter.observe(1_000, &mut totals),
            Some(Vec::new()),
            "no traffic in the second interval"
        );
        assert!(totals.is_empty(), "the idle process leaves the live map");

        add(&mut totals, 7, Direction::Down, 300);
        assert_eq!(
            meter.observe(2_000, &mut totals),
            Some(vec![Rate {
                pid: 7,
                down: 300.0,
                up: 0.0,
            }]),
            "the new bytes are the whole rate"
        );
    }

    #[test]
    fn only_the_rows_that_are_kept_are_named() {
        let rates: Vec<Rate> = (1..=12)
            .map(|pid| Rate {
                pid,
                down: f64::from(pid),
                up: 0.0,
            })
            .collect();
        let mut named = Vec::new();
        let rows = list_rows(rates, CANDIDATE_LIMIT, |pid| {
            named.push(pid);
            format!("p{pid}.exe")
        });
        assert_eq!(
            rows.iter().map(|row| row.pid).collect::<Vec<_>>(),
            vec![12, 11, 10, 9, 8, 7, 6, 5]
        );
        named.sort_unstable();
        assert_eq!(
            named,
            vec![5, 6, 7, 8, 9, 10, 11, 12],
            "only the processes that are kept are named"
        );
    }

    #[test]
    fn a_tie_at_the_cutoff_is_settled_by_the_name() {
        // Nine processes share one total, so the names decide which of them are listed.
        let mut rates = vec![Rate {
            pid: 20,
            down: 50.0,
            up: 0.0,
        }];
        rates.extend((1..=7).map(|pid| Rate {
            pid,
            down: 40.0,
            up: 0.0,
        }));
        rates.push(Rate {
            pid: 30,
            down: 40.0,
            up: 0.0,
        });
        rates.push(Rate {
            pid: 31,
            down: 40.0,
            up: 0.0,
        });
        let rows = list_rows(rates, CANDIDATE_LIMIT, |pid| match pid {
            30 => "a.exe".to_owned(),
            31 => "z.exe".to_owned(),
            _ => "m.exe".to_owned(),
        });
        assert_eq!(
            rows.iter().map(|row| row.pid).collect::<Vec<_>>(),
            vec![20, 30, 1, 2, 3, 4, 5, 6]
        );
    }

    #[test]
    fn rows_without_traffic_are_dropped() {
        let rows = ranked_rows(
            vec![
                row(1, "idle.exe", 0.0, 0.0),
                row(2, "busy.exe", 10.0, 0.0),
                row(3, "bad.exe", f64::NAN, 0.0),
            ],
            CANDIDATE_LIMIT,
        );
        assert_eq!(rows.iter().map(|r| r.pid).collect::<Vec<_>>(), vec![2]);
    }

    #[test]
    fn rows_are_ranked_by_total_then_name_without_case_then_pid() {
        let rows = ranked_rows(
            vec![
                row(2, "b.exe", 50.0, 50.0),
                row(3, "z.exe", 200.0, 100.0),
                row(7, "A.exe", 50.0, 50.0),
                row(5, "a.exe", 50.0, 50.0),
            ],
            CANDIDATE_LIMIT,
        );
        assert_eq!(
            rows.iter().map(|r| r.pid).collect::<Vec<_>>(),
            vec![3, 5, 7, 2],
            "the total first, then the name without case, then the pid"
        );
    }

    #[test]
    fn at_most_eight_candidates_are_kept() {
        let rows = ranked_rows(
            (1..=10)
                .map(|pid| row(pid, "p.exe", pid as f64, 0.0))
                .collect(),
            CANDIDATE_LIMIT,
        );
        assert_eq!(rows.len(), CANDIDATE_LIMIT);
        assert_eq!(rows[0].pid, 10, "the busiest first");
    }

    #[test]
    fn ranked_rows_keeps_the_limit_it_is_given() {
        let rows = ranked_rows(
            (1..=12)
                .map(|pid| row(pid, "p.exe", pid as f64, 0.0))
                .collect(),
            10,
        );
        assert_eq!(rows.len(), 10);
        assert_eq!(rows[9].pid, 3, "the tenth busiest is the last kept");
    }

    #[test]
    fn list_rows_at_ten_keeps_ten_candidates_and_the_rest_is_not_named() {
        let rates: Vec<Rate> = (1..=12)
            .map(|pid| Rate {
                pid,
                down: f64::from(pid),
                up: 0.0,
            })
            .collect();
        let mut named = Vec::new();
        let rows = list_rows(rates, 10, |pid| {
            named.push(pid);
            format!("p{pid}.exe")
        });
        assert_eq!(
            rows.iter().map(|row| row.pid).collect::<Vec<_>>(),
            vec![12, 11, 10, 9, 8, 7, 6, 5, 4, 3]
        );
        assert_eq!(named.len(), 10, "only the rows that are kept are named");
    }

    /// The list keeps the setting of the rows, and never fewer than eight; the setting is clamped to 1 to 50.
    #[test]
    fn candidate_limit_is_eight_at_the_default_and_follows_the_rows_above_it() {
        let mut sampler = NetProcessSampler::new();
        assert_eq!(
            sampler.candidate_limit(),
            CANDIDATE_LIMIT,
            "the default of four gives eight"
        );
        sampler.set_rows(4);
        assert_eq!(sampler.candidate_limit(), 8);
        sampler.set_rows(10);
        assert_eq!(sampler.candidate_limit(), 10);
        sampler.set_rows(0);
        assert_eq!(
            sampler.candidate_limit(),
            8,
            "clamped to one, then the floor of eight"
        );
        sampler.set_rows(500);
        assert_eq!(sampler.candidate_limit(), MAX_PROCESS_ROWS);
    }

    /// The row setting is kept by `release`, which stops the session and forgets the rates and the names.
    #[test]
    fn set_rows_survives_release() {
        let mut sampler = NetProcessSampler::new();
        sampler.set_rows(20);
        sampler.release();
        assert_eq!(sampler.candidate_limit(), 20);
    }

    #[test]
    fn names_are_system_for_pid_4_the_file_name_of_the_image_or_the_pid_as_text() {
        assert_eq!(display_name(4, None), "System");
        assert_eq!(
            display_name(1_234, Some(r"C:\Program Files\app\claude.exe")),
            "claude.exe"
        );
        assert_eq!(display_name(1_234, None), "1234");
        assert_eq!(display_name(1_234, Some(r"C:\folder\")), "1234");
    }

    #[test]
    fn the_callback_counts_every_event_id_and_adds_the_owner_bytes() {
        let shared = Shared::new();
        shared.count_event(10);
        shared.count_event(10);
        shared.count_event(12);
        shared.count_event(200);
        assert_eq!(shared.events_by_id(), vec![(10, 2), (12, 1)]);
        assert_eq!(shared.other.load(Ordering::Relaxed), 1);

        shared.record(11, &FakeEvent::traffic(4, 27_500, 1_500, "10.0.0.5"));
        shared.record(11, &FakeEvent::traffic(4, 27_500, 500, "10.0.0.5"));
        shared.record(10, &FakeEvent::traffic(4, 9, 300, "127.0.0.1"));
        shared.record(10, &FakeEvent::traffic(4, 9, 0, "10.0.0.5").without("PID"));
        let state = shared.lock();
        assert_eq!(
            state.totals.get(&27_500),
            Some(&Counters { down: 2_000, up: 0 })
        );
        assert_eq!(
            state.totals.get(&9),
            None,
            "loopback and unreadable add nothing"
        );
        assert_eq!(state.loopback, 1);
        assert_eq!(state.unreadable, 1);
        assert!(
            state.samples.contains_key(&11),
            "the first counted ID is described"
        );
    }

    #[test]
    fn a_sampler_that_is_not_elevated_starts_nothing_and_reports_needs_elevation() {
        fn never() -> bool {
            false
        }
        let mut sampler = NetProcessSampler::with_elevation_check("Vitalis-NET-unit", never);
        assert_eq!(sampler.sample(0), Err(Reason::NeedsElevation));
        assert!(!sampler.is_running(), "no session without elevation");
        assert_eq!(sampler.sample(1_000), Err(Reason::NeedsElevation));
        sampler.release();
        assert_eq!(sampler.sample(2_000), Err(Reason::NeedsElevation));
        assert!(!sampler.is_running());
        assert!(!sampler.diagnostics().running);
    }

    /// Starts the real session `Vitalis-NET` under a name of its own and reads it twice. It needs an elevated
    /// process, and it prints a skip note when the process is not elevated. Run it with
    /// `cargo test -p vitalis-sensors -- --ignored net_processes --test-threads=1`.
    #[test]
    #[ignore = "starts a real ETW session; needs an elevated process; run with --test-threads=1"]
    fn live_session_runs_only_while_requested() {
        if !is_elevated() {
            eprintln!("skipped: the process is not elevated");
            return;
        }
        let tick = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map_or(0, |elapsed| elapsed.as_nanos());
        let name = format!("Vitalis-NET-test-{}-{tick}", std::process::id());
        let mut sampler = NetProcessSampler::with_session_name(&name);
        assert_eq!(
            sampler.sample(0),
            Ok(Vec::new()),
            "the first reading is a gap"
        );
        assert!(sampler.is_running(), "the session runs while requested");
        std::thread::sleep(std::time::Duration::from_millis(1_200));
        assert!(sampler.sample(1_200).is_ok());
        sampler.release();
        assert!(!sampler.is_running(), "released: no session and no thread");
    }
}
