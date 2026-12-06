//! Network latency probes for Windows (FR-006a, F2, ADR 0006, architecture Decision 4).
//!
//! [`LatencySampler`] owns one worker thread that exists only while the probe is enabled. While it runs,
//! it sends one ICMP echo every 10 s with a 32-byte payload and a 1 s timeout, through `IcmpSendEcho2`,
//! which needs no administrator rights. The target is `gateway`, the next hop of the route the stack uses
//! (`GetBestRoute2`, a table lookup that sends nothing, re-read before every probe), an IPv4 literal, or a
//! host name (`GetAddrInfoW`, IPv4 only, kept until the target changes; a failed lookup is retried at the
//! next probe).
//!
//! The reading is `Ok(LatencyReading { ms })` after a reply. Three probes in a row without a reply give
//! `Err(Reason::Offline)`, and a later reply restores the reading. The worker sleeps on a `Condvar`, so
//! disabling wakes it at once and joins it: no thread, ICMP handle or timer remains afterwards.

use std::iter::once;
use std::mem::size_of;
use std::net::Ipv4Addr;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::ptr::{null, null_mut};
use std::sync::{Arc, Condvar, Mutex, MutexGuard, Once, PoisonError};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use windows_sys::Win32::Foundation::{HANDLE, INVALID_HANDLE_VALUE};
use windows_sys::Win32::NetworkManagement::IpHelper::{
    GetBestRoute2, IcmpCloseHandle, IcmpCreateFile, IcmpSendEcho2, ICMP_ECHO_REPLY, IP_SUCCESS,
    MIB_IPFORWARD_ROW2,
};
use windows_sys::Win32::Networking::WinSock::{
    FreeAddrInfoW, GetAddrInfoW, WSAStartup, ADDRINFOW, AF_INET, SOCKADDR_IN, SOCKADDR_INET,
    SOCK_STREAM, WSADATA,
};

use crate::{LatencyReading, Reason, Sampled};

/// Interval between two echoes while enabled (contracts.md, "ICMP latency").
const PROBE_INTERVAL: Duration = Duration::from_secs(10);

/// Reply timeout of one echo, in milliseconds.
const PROBE_TIMEOUT_MS: u32 = 1_000;

/// Payload of one echo, 32 bytes as ADR 0006 fixes it.
const PAYLOAD: [u8; 32] = [0x61; 32];

/// Consecutive failed probes after which the reading is `offline` (contracts.md, "ICMP latency").
const OFFLINE_AFTER: u32 = 3;

/// The longest host name accepted, in characters (the DNS limit).
const MAX_TARGET_LEN: usize = 253;

/// The target that means the default gateway.
const GATEWAY: &str = "gateway";

/// Destination of the route lookup. `GetBestRoute2` answers with the route the stack would use for it, which
/// is the default route for a public address. No packet is sent.
const ROUTE_LOOKUP_DESTINATION: Ipv4Addr = Ipv4Addr::new(8, 8, 8, 8);

/// The state of the probe after the probes so far: the last successful round trip and the number of
/// failed probes in a row. It holds no handles, so its rules are tested without the network.
#[derive(Debug, Clone, Copy, PartialEq)]
struct LatencyState {
    consecutive_failures: u32,
    last_ms: Option<f32>,
}

impl LatencyState {
    /// Nothing measured yet.
    const fn new() -> Self {
        LatencyState {
            consecutive_failures: 0,
            last_ms: None,
        }
    }

    /// Records one probe: `Some(ms)` for a reply, `None` for a timeout or an error.
    fn on_result(&mut self, result: Option<f32>) {
        match result {
            Some(ms) => {
                self.consecutive_failures = 0;
                self.last_ms = Some(ms);
            }
            None => self.consecutive_failures = self.consecutive_failures.saturating_add(1),
        }
    }

    /// The reading: the last reply until [`OFFLINE_AFTER`] failures in a row, then `Offline`. Before
    /// any reply it is `NoSensor`, which means "not measured yet" and is not a failure.
    fn reading(&self) -> Sampled<LatencyReading> {
        if self.consecutive_failures >= OFFLINE_AFTER {
            return Err(Reason::Offline);
        }
        match self.last_ms {
            Some(ms) => Ok(LatencyReading { ms }),
            None => Err(Reason::NoSensor),
        }
    }
}

/// True when `target` is `gateway`, an IPv4 address or a host name. A host name has labels of letters,
/// digits and hyphens, of 1 to 63 characters, without a leading or trailing hyphen. IPv6 literals are
/// not accepted, because the probe is IPv4 only.
fn is_valid_target(target: &str) -> bool {
    if target.eq_ignore_ascii_case(GATEWAY) || target.parse::<Ipv4Addr>().is_ok() {
        return true;
    }
    target.len() <= MAX_TARGET_LEN && target.split('.').all(is_valid_label)
}

/// One label of a host name, as described in [`is_valid_target`].
fn is_valid_label(label: &str) -> bool {
    !label.is_empty()
        && label.len() <= 63
        && label
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || byte == b'-')
        && !label.starts_with('-')
        && !label.ends_with('-')
}

/// A destination of one echo: an IPv4 address.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct ResolvedTarget {
    address: Ipv4Addr,
}

/// Sends one echo and reports its round-trip time in milliseconds, or `None` when there was no reply in
/// time or the reply carried an error status. The worker thread owns its pinger; tests substitute a fake.
trait Pinger {
    fn ping(&mut self, target: &ResolvedTarget, timeout_ms: u32) -> Option<f32>;
}

/// Creates the pinger inside the worker thread. The pinger holds a raw handle, which cannot cross threads.
type MakePinger = Arc<dyn Fn() -> Box<dyn Pinger> + Send + Sync>;

/// The ICMP echo of `IcmpSendEcho2`. One handle lives as long as the worker thread and is closed when the
/// thread ends. A handle that failed to open makes every echo fail, which the reading shows as offline.
struct IcmpPinger {
    handle: HANDLE,
}

impl IcmpPinger {
    fn open() -> IcmpPinger {
        // SAFETY: IcmpCreateFile takes no arguments. The handle is closed in Drop.
        let handle = unsafe { IcmpCreateFile() };
        IcmpPinger { handle }
    }

    fn is_open(&self) -> bool {
        !self.handle.is_null() && self.handle != INVALID_HANDLE_VALUE
    }
}

impl Pinger for IcmpPinger {
    fn ping(&mut self, target: &ResolvedTarget, timeout_ms: u32) -> Option<f32> {
        if !self.is_open() {
            return None;
        }
        // One ICMP_ECHO_REPLY, the echoed payload and the 8 bytes of error data that the API asks for fit in
        // 512 bytes. The u64 array gives the reply structure its 8-byte alignment.
        let mut reply = [0u64; 64];
        let reply_bytes = (reply.len() * size_of::<u64>()) as u32;
        // SAFETY: the call is synchronous (null event, no APC routine). The payload and the reply buffer are
        // passed with their sizes. The address is an IPv4 address in network byte order.
        let replies = unsafe {
            IcmpSendEcho2(
                self.handle,
                null_mut(),
                None,
                null(),
                u32::from_ne_bytes(target.address.octets()),
                PAYLOAD.as_ptr().cast(),
                PAYLOAD.len() as u16,
                null(),
                reply.as_mut_ptr().cast(),
                reply_bytes,
                timeout_ms,
            )
        };
        if replies == 0 {
            return None;
        }
        // SAFETY: at least one reply was written at the start of the buffer, which is 8-byte aligned.
        let echo = unsafe { reply.as_ptr().cast::<ICMP_ECHO_REPLY>().read_unaligned() };
        (echo.Status == IP_SUCCESS).then_some(echo.RoundTripTime as f32)
    }
}

impl Drop for IcmpPinger {
    fn drop(&mut self) {
        if self.is_open() {
            // SAFETY: the handle came from IcmpCreateFile and is closed only here.
            unsafe { IcmpCloseHandle(self.handle) };
        }
    }
}

/// The next hop of the route the stack uses for [`ROUTE_LOOKUP_DESTINATION`]. `None` when there is no route
/// or the route is on-link, which has no gateway to ping.
fn resolve_gateway() -> Option<Ipv4Addr> {
    // SAFETY: SOCKADDR_INET and MIB_IPFORWARD_ROW2 are plain C structures of integers, byte arrays and unions
    // of them, for which the all-zero bit pattern is a valid value.
    let mut destination: SOCKADDR_INET = unsafe { std::mem::zeroed() };
    destination.Ipv4.sin_family = AF_INET;
    destination.Ipv4.sin_addr.S_un.S_addr = u32::from_ne_bytes(ROUTE_LOOKUP_DESTINATION.octets());
    // SAFETY: as above.
    let mut route: MIB_IPFORWARD_ROW2 = unsafe { std::mem::zeroed() };
    // SAFETY: as above.
    let mut source: SOCKADDR_INET = unsafe { std::mem::zeroed() };
    // SAFETY: the destination and the out-parameters are valid for the call. Null interface and source
    // arguments mean "any". GetBestRoute2 only reads the routing table.
    let status =
        unsafe { GetBestRoute2(null(), 0, null(), &destination, 0, &mut route, &mut source) };
    if status != 0 {
        return None;
    }
    // SAFETY: the family is read from the first member, which every member of the union starts with.
    let family = unsafe { route.NextHop.si_family };
    if family != AF_INET {
        return None;
    }
    // SAFETY: the family check above selects the IPv4 member of the union.
    let raw = unsafe { route.NextHop.Ipv4.sin_addr.S_un.S_addr };
    if raw == 0 {
        None
    } else {
        Some(Ipv4Addr::from(raw.to_ne_bytes()))
    }
}

/// Starts Winsock once for the process, which `GetAddrInfoW` needs (version 2.2). The process keeps Winsock
/// for its lifetime, as the standard library does. A failed start makes the lookup fail, and the probe then
/// reports offline.
fn winsock_started() {
    static STARTED: Once = Once::new();
    STARTED.call_once(|| {
        let mut data = WSADATA::default();
        // SAFETY: `data` is a WSADATA that the call fills in.
        unsafe { WSAStartup(0x0202, &mut data) };
    });
}

/// The first IPv4 address of `host`, from `GetAddrInfoW` with an IPv4-only hint. `None` when the name does
/// not resolve or has no IPv4 address.
fn lookup_ipv4(host: &str) -> Option<Ipv4Addr> {
    winsock_started();
    let node: Vec<u16> = host.encode_utf16().chain(once(0)).collect();
    let hints = ADDRINFOW {
        ai_family: AF_INET as i32,
        ai_socktype: SOCK_STREAM,
        ..ADDRINFOW::default()
    };
    let mut results: *mut ADDRINFOW = null_mut();
    // SAFETY: `node` is a NUL-terminated wide string that lives across the call. The service name is null and
    // the hints are valid for the call. On success `results` is released with FreeAddrInfoW below.
    let status = unsafe { GetAddrInfoW(node.as_ptr(), null(), &hints, &mut results) };
    if status != 0 {
        return None;
    }
    let mut address = None;
    let mut entry = results;
    while !entry.is_null() {
        // SAFETY: the list stays valid until FreeAddrInfoW, and each entry is read only before that.
        let info = unsafe { &*entry };
        if info.ai_family == AF_INET as i32
            && !info.ai_addr.is_null()
            && info.ai_addrlen >= size_of::<SOCKADDR_IN>()
        {
            // SAFETY: the address is an IPv4 sockaddr whose length was checked above.
            let sockaddr = unsafe { info.ai_addr.cast::<SOCKADDR_IN>().read_unaligned() };
            // SAFETY: the sockaddr is an IPv4 address, so its address member is the one that is set.
            let raw = unsafe { sockaddr.sin_addr.S_un.S_addr };
            address = Some(Ipv4Addr::from(raw.to_ne_bytes()));
            break;
        }
        entry = info.ai_next;
    }
    // SAFETY: `results` came from a successful GetAddrInfoW and is freed exactly once.
    unsafe { FreeAddrInfoW(results) };
    address
}

/// The address a target means for one probe. `gateway` is looked up on every call. A host name is looked up
/// again only when it differs from the name in `cache`, so the name service is not asked every 10 s. A failed
/// lookup is retried on the next probe.
fn resolve(target: &str, cache: &mut Option<(String, Ipv4Addr)>) -> Option<ResolvedTarget> {
    if target.eq_ignore_ascii_case(GATEWAY) {
        return resolve_gateway().map(|address| ResolvedTarget { address });
    }
    if let Ok(address) = target.parse::<Ipv4Addr>() {
        return Some(ResolvedTarget { address });
    }
    if let Some((name, address)) = cache.as_ref() {
        if name == target {
            return Some(ResolvedTarget { address: *address });
        }
    }
    let address = lookup_ipv4(target)?;
    *cache = Some((target.to_owned(), address));
    Some(ResolvedTarget { address })
}

/// One probe: resolve the target, then send one echo. `None` when the target does not resolve or the echo
/// gets no reply.
fn probe_once(
    target: &str,
    cache: &mut Option<(String, Ipv4Addr)>,
    pinger: &mut dyn Pinger,
) -> Option<f32> {
    let resolved = resolve(target, cache)?;
    pinger.ping(&resolved, PROBE_TIMEOUT_MS)
}

/// Creates the ICMP pinger of the running platform.
fn icmp_pinger() -> Box<dyn Pinger> {
    Box::new(IcmpPinger::open())
}

/// Locks `mutex`, keeping the data when another thread panicked while it held the lock.
fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    mutex.lock().unwrap_or_else(PoisonError::into_inner)
}

/// The settings and the result that the shell and the worker share. One mutex guards them all. The worker
/// releases it before every echo, so the shell never waits for a probe in flight.
struct Control {
    /// True from `set_enabled(true)` until `set_enabled(false)`.
    enabled: bool,
    /// Set by `set_enabled(false)`. The worker returns at its next check.
    stop: bool,
    /// The host to probe, as the shell set it. `gateway` until the shell sets another.
    target: String,
    /// False when `target` is not valid. The reading is then `NotConfigured` and nothing is sent.
    target_valid: bool,
    /// Counts the target changes, so that an echo in flight for an old target is not recorded.
    generation: u64,
    state: LatencyState,
}

/// What the shell and the worker share.
struct Shared {
    control: Mutex<Control>,
    /// Wakes the worker when it is stopped. Its sleep also ends at the next probe time.
    wake: Condvar,
}

/// The latency reading of the Windows shell. See the module documentation.
pub struct LatencySampler {
    shared: Arc<Shared>,
    make_pinger: MakePinger,
    interval: Duration,
    /// The worker thread. `Some` only between `set_enabled(true)` and `set_enabled(false)`.
    worker: Option<JoinHandle<()>>,
}

impl Default for LatencySampler {
    fn default() -> Self {
        Self::new()
    }
}

impl LatencySampler {
    /// A disabled probe that targets the gateway. Nothing runs until [`set_enabled`](Self::set_enabled)
    /// is called with `true`.
    pub fn new() -> Self {
        LatencySampler::with_parts(Arc::new(icmp_pinger), PROBE_INTERVAL)
    }

    /// The probe with an injected pinger and interval, so that tests can run the real worker.
    fn with_parts(make_pinger: MakePinger, interval: Duration) -> Self {
        LatencySampler {
            shared: Arc::new(Shared {
                control: Mutex::new(Control {
                    enabled: false,
                    stop: false,
                    target: GATEWAY.to_owned(),
                    target_valid: true,
                    generation: 0,
                    state: LatencyState::new(),
                }),
                wake: Condvar::new(),
            }),
            make_pinger,
            interval,
            worker: None,
        }
    }

    /// Sets the host to probe: `gateway`, an IPv4 address or a host name. It applies from the next probe.
    /// A new target clears the reading, because it describes the old host.
    pub fn set_target(&mut self, target: &str) {
        let mut control = lock(&self.shared.control);
        if control.target == target {
            return;
        }
        control.target = target.to_owned();
        control.target_valid = is_valid_target(target);
        control.generation = control.generation.wrapping_add(1);
        control.state = LatencyState::new();
    }

    /// Starts or stops the probe. Starting while it runs does nothing. Stopping joins the worker, so no
    /// thread, ICMP handle or timer remains when this returns.
    pub fn set_enabled(&mut self, enabled: bool) {
        if !enabled {
            {
                let mut control = lock(&self.shared.control);
                control.enabled = false;
                control.stop = true;
                control.state = LatencyState::new();
            }
            self.shared.wake.notify_all();
            self.join_worker();
            return;
        }
        if self
            .worker
            .as_ref()
            .is_some_and(|worker| !worker.is_finished())
        {
            return;
        }
        // A worker that ended by itself (after a panic) is reaped here before a new one starts.
        self.join_worker();
        {
            let mut control = lock(&self.shared.control);
            control.enabled = true;
            control.stop = false;
            control.state = LatencyState::new();
        }
        let shared = Arc::clone(&self.shared);
        let make_pinger = Arc::clone(&self.make_pinger);
        let interval = self.interval;
        let spawned = thread::Builder::new()
            .name("vitalis-latency".to_owned())
            .spawn(move || worker_main(shared, make_pinger, interval));
        match spawned {
            Ok(worker) => self.worker = Some(worker),
            Err(_) => {
                // Without a thread there are no replies, so the reading shows offline.
                let mut control = lock(&self.shared.control);
                for _ in 0..OFFLINE_AFTER {
                    control.state.on_result(None);
                }
            }
        }
    }

    /// The reading. Before the first reply it is `NoSensor` ("not measured yet"); while disabled it is also
    /// `NoSensor`; with an invalid target it is `NotConfigured`.
    pub fn latest(&self) -> Sampled<LatencyReading> {
        let control = lock(&self.shared.control);
        if !control.enabled {
            return Err(Reason::NoSensor);
        }
        if !control.target_valid {
            return Err(Reason::NotConfigured);
        }
        control.state.reading()
    }

    /// Waits for the worker to end. Its panics are already contained, so the join result is not needed.
    fn join_worker(&mut self) {
        if let Some(worker) = self.worker.take() {
            let _ = worker.join();
        }
    }
}

impl Drop for LatencySampler {
    fn drop(&mut self) {
        self.set_enabled(false);
    }
}

/// The body of the worker thread. A panic inside the probe ends it and shows the reading as offline. The
/// next `set_enabled(true)` starts a new worker.
fn worker_main(shared: Arc<Shared>, make_pinger: MakePinger, interval: Duration) {
    let outcome = catch_unwind(AssertUnwindSafe(|| {
        let mut pinger = make_pinger();
        run_probes(&shared, pinger.as_mut(), interval);
    }));
    if outcome.is_err() {
        let mut control = lock(&shared.control);
        for _ in 0..OFFLINE_AFTER {
            control.state.on_result(None);
        }
    }
}

/// Probes until stopped. Each probe is due `interval` after the previous one, so the cadence does not
/// drift with the probe time. A probe that runs late is not made up for.
fn run_probes(shared: &Shared, pinger: &mut dyn Pinger, interval: Duration) {
    let mut cache: Option<(String, Ipv4Addr)> = None;
    let mut next_probe = Instant::now();
    loop {
        // The stop flag is checked under the lock, so a stop that arrives between two checks is not missed.
        let control = lock(&shared.control);
        let (control, _timed_out) = shared
            .wake
            .wait_timeout_while(
                control,
                next_probe.saturating_duration_since(Instant::now()),
                |control| !control.stop,
            )
            .unwrap_or_else(PoisonError::into_inner);
        if control.stop {
            return;
        }
        let target = control.target.clone();
        let valid = control.target_valid;
        let generation = control.generation;
        drop(control);

        if valid {
            // No lock is held during the echo, so the shell can change the settings meanwhile.
            let result = probe_once(&target, &mut cache, pinger);
            let mut control = lock(&shared.control);
            if control.generation == generation && !control.stop {
                control.state.on_result(result);
            }
        }

        next_probe += interval;
        let now = Instant::now();
        if next_probe < now {
            next_probe = now;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::atomic::{AtomicUsize, Ordering};
    use std::sync::mpsc::{channel, Receiver, Sender};

    /// The interval of the tests that run the real worker with fake pingers.
    const SHORT: Duration = Duration::from_millis(20);

    /// Literal addresses for the fake targets. A literal needs no name lookup or route query.
    const FIRST: Ipv4Addr = Ipv4Addr::new(10, 0, 0, 1);
    const SECOND: Ipv4Addr = Ipv4Addr::new(10, 0, 0, 2);

    /// What the fake pingers record. A pinger lives inside the worker thread, so `alive` counts the
    /// pingers that have not been dropped, which is the number of workers still running.
    #[derive(Default)]
    struct Record {
        addresses: Mutex<Vec<Ipv4Addr>>,
        created: AtomicUsize,
        alive: AtomicUsize,
    }

    impl Record {
        fn addresses(&self) -> Vec<Ipv4Addr> {
            lock(&self.addresses).clone()
        }

        fn pings_to(&self, address: Ipv4Addr) -> usize {
            self.addresses()
                .iter()
                .filter(|seen| **seen == address)
                .count()
        }

        fn alive(&self) -> usize {
            self.alive.load(Ordering::SeqCst)
        }
    }

    /// Answers every echo at once with `reply`.
    struct FixedPinger {
        record: Arc<Record>,
        reply: Option<f32>,
    }

    impl Pinger for FixedPinger {
        fn ping(&mut self, target: &ResolvedTarget, _timeout_ms: u32) -> Option<f32> {
            lock(&self.record.addresses).push(target.address);
            self.reply
        }
    }

    impl Drop for FixedPinger {
        fn drop(&mut self) {
            self.record.alive.fetch_sub(1, Ordering::SeqCst);
        }
    }

    /// A factory whose pingers answer `reply` at once and record into `record`.
    fn fixed_factory(record: &Arc<Record>, reply: Option<f32>) -> MakePinger {
        let record = Arc::clone(record);
        Arc::new(move || -> Box<dyn Pinger> {
            record.created.fetch_add(1, Ordering::SeqCst);
            record.alive.fetch_add(1, Ordering::SeqCst);
            Box::new(FixedPinger {
                record: Arc::clone(&record),
                reply,
            })
        })
    }

    /// Announces each echo on `started` and then waits for its answer on `answers`. A closed `answers`
    /// channel, or 2 s of silence, is a timeout.
    struct StepPinger {
        started: Sender<()>,
        answers: Receiver<Option<f32>>,
    }

    impl Pinger for StepPinger {
        fn ping(&mut self, _target: &ResolvedTarget, _timeout_ms: u32) -> Option<f32> {
            let _ = self.started.send(());
            self.answers
                .recv_timeout(Duration::from_secs(2))
                .ok()
                .flatten()
        }
    }

    /// Polls `condition` every millisecond for up to 5 s. Only the tests poll; the worker sleeps on its
    /// condition variable.
    fn wait_for(mut condition: impl FnMut() -> bool) -> bool {
        let deadline = Instant::now() + Duration::from_secs(5);
        while Instant::now() < deadline {
            if condition() {
                return true;
            }
            thread::sleep(Duration::from_millis(1));
        }
        condition()
    }

    #[test]
    fn nothing_measured_yet_is_not_yet_a_failure() {
        let state = LatencyState::new();
        assert_eq!(state.reading(), Err(Reason::NoSensor));
    }

    #[test]
    fn a_reply_is_the_reading() {
        let mut state = LatencyState::new();
        state.on_result(Some(12.5));
        assert_eq!(state.reading(), Ok(LatencyReading { ms: 12.5 }));
    }

    #[test]
    fn two_failures_keep_the_last_reply() {
        let mut state = LatencyState::new();
        state.on_result(Some(12.5));
        state.on_result(None);
        state.on_result(None);
        assert_eq!(state.reading(), Ok(LatencyReading { ms: 12.5 }));
    }

    #[test]
    fn three_failures_in_a_row_are_offline() {
        let mut state = LatencyState::new();
        state.on_result(Some(12.5));
        for _ in 0..3 {
            state.on_result(None);
        }
        assert_eq!(state.reading(), Err(Reason::Offline));
    }

    #[test]
    fn three_failures_before_any_reply_are_offline_only_at_the_third() {
        let mut state = LatencyState::new();
        state.on_result(None);
        state.on_result(None);
        assert_eq!(state.reading(), Err(Reason::NoSensor));
        state.on_result(None);
        assert_eq!(state.reading(), Err(Reason::Offline));
    }

    #[test]
    fn a_reply_recovers_from_offline() {
        let mut state = LatencyState::new();
        for _ in 0..3 {
            state.on_result(None);
        }
        state.on_result(Some(7.0));
        assert_eq!(state.reading(), Ok(LatencyReading { ms: 7.0 }));
    }

    #[test]
    fn a_reply_resets_the_failure_count() {
        let mut state = LatencyState::new();
        state.on_result(None);
        state.on_result(None);
        state.on_result(Some(5.0));
        state.on_result(None);
        state.on_result(None);
        assert_eq!(state.reading(), Ok(LatencyReading { ms: 5.0 }));
    }

    #[test]
    fn targets_are_gateway_ipv4_or_host_names() {
        assert!(is_valid_target("gateway"));
        assert!(is_valid_target("GATEWAY"));
        assert!(is_valid_target("192.168.0.254"));
        assert!(is_valid_target("example.com"));
        assert!(is_valid_target("router-1.local"));
    }

    #[test]
    fn a_name_of_253_characters_is_the_longest_accepted() {
        let longest = format!("{0}.{0}.{0}.{1}", "a".repeat(63), "a".repeat(61));
        assert_eq!(longest.len(), 253);
        assert!(is_valid_target(&longest));
        assert!(!is_valid_target(&format!(
            "{0}.{0}.{0}.{0}",
            "a".repeat(63)
        )));
    }

    #[test]
    fn invalid_targets_are_rejected() {
        assert!(!is_valid_target(""));
        assert!(!is_valid_target("bad host"));
        assert!(!is_valid_target("-leading.example"));
        assert!(!is_valid_target("a..b"));
        assert!(!is_valid_target("fe80::1"));
        assert!(!is_valid_target(&format!("{}.com", "a".repeat(64))));
    }

    #[test]
    fn a_disabled_probe_reads_not_measured_and_starts_nothing() {
        let record = Arc::new(Record::default());
        let sampler = LatencySampler::with_parts(fixed_factory(&record, Some(5.0)), SHORT);
        assert_eq!(sampler.latest(), Err(Reason::NoSensor));
        assert_eq!(record.created.load(Ordering::SeqCst), 0);
    }

    #[test]
    fn enabling_starts_one_worker_and_disabling_leaves_none() {
        let record = Arc::new(Record::default());
        let mut sampler = LatencySampler::with_parts(fixed_factory(&record, Some(5.0)), SHORT);
        sampler.set_target(&FIRST.to_string());
        sampler.set_enabled(true);
        assert!(wait_for(|| record.alive() == 1));
        sampler.set_enabled(false);
        // The worker is joined before set_enabled returns, so its pinger and its handle are gone.
        assert_eq!(record.alive(), 0);
    }

    #[test]
    fn disabling_interrupts_a_long_sleep_at_once() {
        let record = Arc::new(Record::default());
        let mut sampler =
            LatencySampler::with_parts(fixed_factory(&record, Some(5.0)), Duration::from_secs(10));
        sampler.set_target(&FIRST.to_string());
        sampler.set_enabled(true);
        // The first echo is sent at once; the worker then sleeps for the 10 s interval.
        assert!(wait_for(|| record.addresses().len() == 1));
        let started = Instant::now();
        sampler.set_enabled(false);
        let waited = started.elapsed();
        assert!(
            waited < Duration::from_millis(500),
            "disabling took {waited:?}"
        );
        assert_eq!(record.alive(), 0);
    }

    #[test]
    fn a_new_target_applies_from_the_next_echo() {
        let record = Arc::new(Record::default());
        let mut sampler = LatencySampler::with_parts(fixed_factory(&record, Some(5.0)), SHORT);
        sampler.set_target(&FIRST.to_string());
        sampler.set_enabled(true);
        assert!(wait_for(|| record.pings_to(FIRST) >= 2));
        sampler.set_target(&SECOND.to_string());
        assert!(wait_for(|| record.pings_to(SECOND) >= 1));
        // Echoes to the old target can only come before the first echo to the new one.
        let seen = record.addresses();
        let first_new = seen
            .iter()
            .position(|address| *address == SECOND)
            .unwrap_or(seen.len());
        assert!(seen[first_new..].iter().all(|address| *address == SECOND));
        sampler.set_enabled(false);
    }

    #[test]
    fn enabling_twice_keeps_one_worker() {
        let record = Arc::new(Record::default());
        let mut sampler = LatencySampler::with_parts(fixed_factory(&record, Some(5.0)), SHORT);
        sampler.set_target(&FIRST.to_string());
        sampler.set_enabled(true);
        sampler.set_enabled(true);
        assert!(wait_for(|| record.addresses().len() >= 3));
        assert_eq!(record.created.load(Ordering::SeqCst), 1);
        sampler.set_enabled(false);
        assert_eq!(record.alive(), 0);
    }

    #[test]
    fn dropping_an_enabled_probe_joins_its_worker() {
        let record = Arc::new(Record::default());
        {
            let mut sampler = LatencySampler::with_parts(fixed_factory(&record, Some(5.0)), SHORT);
            sampler.set_target(&FIRST.to_string());
            sampler.set_enabled(true);
            assert!(wait_for(|| record.alive() == 1));
        }
        assert_eq!(record.alive(), 0);
    }

    #[test]
    fn three_failures_in_a_row_show_offline_and_a_reply_recovers() {
        let (answers_tx, answers_rx) = channel();
        let (started_tx, started_rx) = channel();
        let slot = Mutex::new(Some(StepPinger {
            started: started_tx,
            answers: answers_rx,
        }));
        let factory: MakePinger = Arc::new(move || -> Box<dyn Pinger> {
            let pinger = lock(&slot).take().expect("the step pinger is created once");
            Box::new(pinger)
        });
        let mut sampler = LatencySampler::with_parts(factory, SHORT);
        sampler.set_target(&FIRST.to_string());
        sampler.set_enabled(true);

        // Each echo starts only after the result of the previous one is published, so every reading below
        // is checked without a race.
        let next_echo = || {
            started_rx
                .recv_timeout(Duration::from_secs(5))
                .expect("an echo started")
        };
        next_echo();
        answers_tx.send(Some(4.0)).expect("the worker waits");
        next_echo();
        assert_eq!(sampler.latest(), Ok(LatencyReading { ms: 4.0 }));

        // Two timeouts: the last reply is still the reading.
        for _ in 0..2 {
            answers_tx.send(None).expect("the worker waits");
            next_echo();
            assert_eq!(sampler.latest(), Ok(LatencyReading { ms: 4.0 }));
        }

        // The third timeout in a row: offline.
        answers_tx.send(None).expect("the worker waits");
        next_echo();
        assert_eq!(sampler.latest(), Err(Reason::Offline));

        // A reply restores the reading.
        answers_tx.send(Some(9.0)).expect("the worker waits");
        next_echo();
        assert_eq!(sampler.latest(), Ok(LatencyReading { ms: 9.0 }));

        // Closing the answers makes every further echo time out at once, so disabling does not wait.
        drop(answers_tx);
        sampler.set_enabled(false);
        assert_eq!(sampler.latest(), Err(Reason::NoSensor));
    }

    #[test]
    fn an_invalid_target_reads_not_configured_and_is_never_pinged() {
        let record = Arc::new(Record::default());
        let mut sampler = LatencySampler::with_parts(fixed_factory(&record, Some(5.0)), SHORT);
        sampler.set_target("bad host");
        sampler.set_enabled(true);
        assert_eq!(sampler.latest(), Err(Reason::NotConfigured));
        sampler.set_enabled(false);
        assert!(record.addresses().is_empty());
    }

    #[test]
    fn an_ip_literal_resolves_without_a_lookup() {
        let mut cache = None;
        assert_eq!(
            resolve(&FIRST.to_string(), &mut cache),
            Some(ResolvedTarget { address: FIRST })
        );
        assert_eq!(cache, None);
    }

    #[test]
    fn the_gateway_lookup_does_not_panic() {
        // The answer depends on the machine's routes, so the test only checks that the call returns.
        let _ = resolve_gateway();
    }

    #[test]
    fn a_loopback_echo_is_answered_below_50_ms() {
        let mut sampler = LatencySampler::new();
        sampler.set_target("127.0.0.1");
        sampler.set_enabled(true);
        // The loopback echo never leaves the machine.
        assert!(wait_for(|| sampler.latest().is_ok()));
        let reading = sampler.latest();
        sampler.set_enabled(false);
        match reading {
            Ok(LatencyReading { ms }) => assert!(ms < 50.0, "loopback took {ms} ms"),
            Err(reason) => panic!("loopback reading unavailable: {reason:?}"),
        }
    }
}
