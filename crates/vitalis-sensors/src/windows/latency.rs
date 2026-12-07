//! Network latency probes for Windows (FR-006a, F2, ADR 0006, architecture Decision 4).
//!
//! [`LatencySampler`] owns one worker thread that exists only while the probe is enabled. While it runs,
//! it sends one ICMP echo every 10 s with a 32-byte payload and a 1 s timeout, through `IcmpSendEcho2`,
//! which needs no administrator rights. The target is `gateway`, the next hop of the route the stack uses
//! (`GetBestRoute2`, a table lookup that sends nothing, re-read before every probe), an IPv4 literal, or a
//! host name (`GetAddrInfoW`, IPv4 only, kept for `DNS_TTL`; a failed lookup is not kept, so the next probe
//! asks again). ADR 0006 (amendment of 2026-12-06) covers the name lookup.
//!
//! The reading is `Ok(LatencyReading { ms })` after a reply. Three probes in a row without a reply give
//! `Err(Reason::Offline)`, and a later reply restores the reading. From the third failed probe on, the interval
//! between probes doubles with each further failure, up to 60 s ([`next_interval`]), and a reply returns it to
//! 10 s. A failed name lookup is a failed probe, so the lookup is backed off the same way.
//!
//! The worker sleeps on a `Condvar`. Disabling sets a flag, wakes the worker and returns without waiting. The
//! worker then closes its ICMP handle and ends by itself, after at most one echo or one name lookup in flight.
//! Enabling again while that worker is still running takes it over, so there is never a second worker, and a
//! generation number keeps the results of the old session out of the new one. Only [`Drop`] waits, for at most
//! [`DROP_WAIT`], and then detaches the worker, which holds nothing but its own `Arc`s.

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

/// How long the address of a host name is kept before the name is looked up again (ADR 0006, amendment of
/// 2026-12-06). A host that moves is found after at most this long.
const DNS_TTL: Duration = Duration::from_secs(300);

/// Consecutive failed probes after which the reading is `offline` (contracts.md, "ICMP latency").
const OFFLINE_AFTER: u32 = 3;

/// Consecutive failed probes from which the interval between probes doubles with each further failure (ADR
/// 0006, amendment of 2026-12-06). Below this count the interval stays at its base value.
const BACKOFF_AFTER: u32 = 3;

/// The longest interval between two probes while they fail.
const BACKOFF_CAP: Duration = Duration::from_secs(60);

/// How long [`Drop`] waits for a worker that is still in an echo or a lookup, before it detaches the worker.
const DROP_WAIT: Duration = Duration::from_secs(2);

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

/// The interval to wait before the next probe, given the number of failed probes in a row. Up to two failures
/// it is `base`. From the third failure on it doubles with each further failure (20 s, 40 s), up to
/// [`BACKOFF_CAP`], which it keeps from the fifth failure on. A base above the cap is not shortened. Pure, so
/// that the rule is tested without the network.
fn next_interval(consecutive_failures: u32, base: Duration) -> Duration {
    if consecutive_failures < BACKOFF_AFTER {
        return base;
    }
    let doublings = consecutive_failures - (BACKOFF_AFTER - 1);
    let factor = 1u32.checked_shl(doublings).unwrap_or(u32::MAX);
    base.saturating_mul(factor).min(BACKOFF_CAP.max(base))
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

/// The host-name lookup of the worker: the first IPv4 address of a name, or `None`. Tests substitute a fake.
type Lookup = Arc<dyn Fn(&str) -> Option<Ipv4Addr> + Send + Sync>;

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

/// The address of the host name that the probe last looked up, and when the lookup started. The address is
/// used only within [`DNS_TTL`] of `resolved_at`.
#[derive(Debug, Clone, PartialEq)]
struct ResolvedName {
    name: String,
    address: Ipv4Addr,
    resolved_at: Instant,
}

/// The address a target means for one probe. `gateway` is read from the routing table on every call, and an
/// IPv4 literal needs no lookup. A host name is looked up through `lookup` (the platform resolver in the
/// product) unless the address kept for it is still within [`DNS_TTL`]. A failed lookup is not kept, so the
/// next probe asks again. The lookup is a parameter so that the TTL rules are tested without the name service.
fn resolve(
    target: &str,
    cache: &mut Option<ResolvedName>,
    now: Instant,
    lookup: &dyn Fn(&str) -> Option<Ipv4Addr>,
) -> Option<ResolvedTarget> {
    if target.eq_ignore_ascii_case(GATEWAY) {
        return resolve_gateway().map(|address| ResolvedTarget { address });
    }
    if let Ok(address) = target.parse::<Ipv4Addr>() {
        return Some(ResolvedTarget { address });
    }
    if let Some(kept) = cache.as_ref() {
        if kept.name == target && now.saturating_duration_since(kept.resolved_at) < DNS_TTL {
            return Some(ResolvedTarget {
                address: kept.address,
            });
        }
    }
    // A name that changed or whose address expired is dropped before the lookup, so an old address is never
    // used past its TTL, even when the new lookup fails.
    *cache = None;
    let address = lookup(target)?;
    *cache = Some(ResolvedName {
        name: target.to_owned(),
        address,
        resolved_at: now,
    });
    Some(ResolvedTarget { address })
}

/// One probe: resolve the target, then send one echo. `None` when the target does not resolve or the echo
/// gets no reply.
fn probe_once(
    target: &str,
    cache: &mut Option<ResolvedName>,
    now: Instant,
    pinger: &mut dyn Pinger,
    lookup: &dyn Fn(&str) -> Option<Ipv4Addr>,
) -> Option<f32> {
    let resolved = resolve(target, cache, now, lookup)?;
    pinger.ping(&resolved, PROBE_TIMEOUT_MS)
}

/// One probe, with a panic inside it turned into a failed probe. A panic therefore never ends the worker
/// without the worker deciding so.
fn probe_contained(
    target: &str,
    cache: &mut Option<ResolvedName>,
    pinger: &mut dyn Pinger,
    lookup: &dyn Fn(&str) -> Option<Ipv4Addr>,
) -> Option<f32> {
    catch_unwind(AssertUnwindSafe(|| {
        probe_once(target, cache, Instant::now(), pinger, lookup)
    }))
    .unwrap_or(None)
}

/// The pinger of a worker whose real pinger could not be created. Every echo fails, so the reading shows
/// offline.
struct NoPinger;

impl Pinger for NoPinger {
    fn ping(&mut self, _target: &ResolvedTarget, _timeout_ms: u32) -> Option<f32> {
        None
    }
}

/// Creates the pinger of a worker. A panic in the factory gives [`NoPinger`].
fn create_pinger(make_pinger: &MakePinger) -> Box<dyn Pinger> {
    match catch_unwind(AssertUnwindSafe(|| make_pinger())) {
        Ok(pinger) => pinger,
        Err(_) => Box::new(NoPinger),
    }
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
    /// True from `set_enabled(true)` until `set_enabled(false)`. A worker ends at its next check after that.
    enabled: bool,
    /// True from the start of a worker until the worker decides to end. The worker clears it under the same lock
    /// in which it decides, so `set_enabled(true)` either finds a worker that will still see the new session or
    /// starts a new one, and never finds a worker that has already decided to end.
    running: bool,
    /// The host to probe, as the shell set it. `gateway` until the shell sets another.
    target: String,
    /// False when `target` is not valid. The reading is then `NotConfigured` and nothing is sent.
    target_valid: bool,
    /// Counts the target changes and the enables. An echo or a lookup that started under an older value is not
    /// recorded, and the worker drops its kept address and probes at once when the value changes.
    generation: u64,
    state: LatencyState,
}

/// What the shell and the worker share.
struct Shared {
    control: Mutex<Control>,
    /// Wakes the worker when the probe is disabled, enabled again or retargeted. Its sleep also ends at the
    /// next probe time.
    wake: Condvar,
}

/// The latency reading of the Windows shell. See the module documentation.
pub struct LatencySampler {
    shared: Arc<Shared>,
    make_pinger: MakePinger,
    lookup: Lookup,
    interval: Duration,
    /// The handle of the last worker started. Only [`Drop`] waits for it. Starting a worker again replaces the
    /// handle, which detaches a previous worker that had already decided to end.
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

    /// The probe with an injected pinger and interval, and the platform's name lookup.
    fn with_parts(make_pinger: MakePinger, interval: Duration) -> Self {
        LatencySampler::with_lookup(make_pinger, Arc::new(lookup_ipv4), interval)
    }

    /// The probe with an injected pinger, name lookup and interval, so that tests can run the real worker.
    fn with_lookup(make_pinger: MakePinger, lookup: Lookup, interval: Duration) -> Self {
        LatencySampler {
            shared: Arc::new(Shared {
                control: Mutex::new(Control {
                    enabled: false,
                    running: false,
                    target: GATEWAY.to_owned(),
                    target_valid: true,
                    generation: 0,
                    state: LatencyState::new(),
                }),
                wake: Condvar::new(),
            }),
            make_pinger,
            lookup,
            interval,
            worker: None,
        }
    }

    /// Sets the host to probe: `gateway`, an IPv4 address or a host name. A new target clears the reading,
    /// because it describes the old host, and it is probed at once rather than after a backed-off wait.
    pub fn set_target(&mut self, target: &str) {
        {
            let mut control = lock(&self.shared.control);
            if control.target == target {
                return;
            }
            control.target = target.to_owned();
            control.target_valid = is_valid_target(target);
            control.generation = control.generation.wrapping_add(1);
            control.state = LatencyState::new();
        }
        self.shared.wake.notify_all();
    }

    /// Starts or stops the probe. Starting while it runs does nothing. Stopping does not wait: it sets a flag
    /// and wakes the worker, which closes its ICMP handle and ends by itself after at most one echo or one name
    /// lookup in flight. Starting again while that worker still runs takes it over, so there is never a second
    /// worker. The reading of a new start is not the old session's.
    pub fn set_enabled(&mut self, enabled: bool) {
        if !enabled {
            {
                let mut control = lock(&self.shared.control);
                control.enabled = false;
                control.state = LatencyState::new();
            }
            self.shared.wake.notify_all();
            return;
        }
        let worker_running = {
            let mut control = lock(&self.shared.control);
            if control.enabled {
                return;
            }
            control.enabled = true;
            control.generation = control.generation.wrapping_add(1);
            control.state = LatencyState::new();
            std::mem::replace(&mut control.running, true)
        };
        self.shared.wake.notify_all();
        if worker_running {
            return;
        }
        let shared = Arc::clone(&self.shared);
        let make_pinger = Arc::clone(&self.make_pinger);
        let lookup = Arc::clone(&self.lookup);
        let interval = self.interval;
        let spawned = thread::Builder::new()
            .name("vitalis-latency".to_owned())
            .spawn(move || worker_main(shared, make_pinger, lookup, interval));
        match spawned {
            // The handle of an earlier worker is dropped here. That worker had already decided to end.
            Ok(worker) => self.worker = Some(worker),
            Err(_) => {
                // Without a thread there are no replies, so the reading shows offline until the next start.
                let mut control = lock(&self.shared.control);
                control.running = false;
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

    /// True when the target is `gateway`, an IPv4 address or a valid host name. The shell starts no probe for an
    /// invalid target. Nothing is sent by this call.
    pub fn target_is_valid(&self) -> bool {
        lock(&self.shared.control).target_valid
    }

    /// True while the probe is enabled, that is between `set_enabled(true)` and `set_enabled(false)`. After a
    /// disable the worker may still be ending for a moment, as described at [`set_enabled`](Self::set_enabled).
    pub fn is_running(&self) -> bool {
        lock(&self.shared.control).enabled
    }
}

// Dropping the probe stops it and waits for its worker for at most DROP_WAIT. A worker still in an echo or a
// lookup after that is detached: it owns only Arc clones and ends by itself.
impl Drop for LatencySampler {
    fn drop(&mut self) {
        self.set_enabled(false);
        if let Some(worker) = self.worker.take() {
            let deadline = Instant::now() + DROP_WAIT;
            while !worker.is_finished() && Instant::now() < deadline {
                thread::sleep(Duration::from_millis(5));
            }
            if worker.is_finished() {
                let _ = worker.join();
            }
        }
    }
}

/// The body of the worker thread. It ends only when the probe is disabled. The pinger is closed before the
/// worker is marked as ended, so the worker holds no ICMP handle once it no longer counts as running. A
/// worker that finds the probe enabled again while it closes its pinger goes on with a new one.
fn worker_main(shared: Arc<Shared>, make_pinger: MakePinger, lookup: Lookup, interval: Duration) {
    loop {
        {
            let mut pinger = create_pinger(&make_pinger);
            run_probes(&shared, pinger.as_mut(), &*lookup, interval);
        }
        let mut control = lock(&shared.control);
        if !control.enabled {
            control.running = false;
            return;
        }
    }
}

/// Probes until the probe is disabled. Each probe is due `interval` after the previous one, stretched by
/// [`next_interval`] while probes fail, so the cadence does not drift with the probe time. A probe that runs
/// late is not made up for. A new target or a new enable drops the kept address and probes at once.
fn run_probes(
    shared: &Shared,
    pinger: &mut dyn Pinger,
    lookup: &dyn Fn(&str) -> Option<Ipv4Addr>,
    interval: Duration,
) {
    let mut cache: Option<ResolvedName> = None;
    let mut generation = lock(&shared.control).generation;
    let mut next_probe = Instant::now();
    loop {
        // The enabled flag and the generation are checked under the lock, so a change between two checks is
        // not missed.
        let control = lock(&shared.control);
        let (control, _timed_out) = shared
            .wake
            .wait_timeout_while(
                control,
                next_probe.saturating_duration_since(Instant::now()),
                |control| control.enabled && control.generation == generation,
            )
            .unwrap_or_else(PoisonError::into_inner);
        if !control.enabled {
            return;
        }
        if control.generation != generation {
            generation = control.generation;
            cache = None;
            next_probe = Instant::now();
        }
        let target = control.target.clone();
        let valid = control.target_valid;
        drop(control);

        // No lock is held during the echo or the lookup, so the shell never waits for them.
        let outcome = valid.then(|| probe_contained(&target, &mut cache, pinger, lookup));
        let mut control = lock(&shared.control);
        if let Some(result) = outcome {
            if control.generation == generation && control.enabled {
                control.state.on_result(result);
            }
        }
        let delay = next_interval(control.state.consecutive_failures, interval);
        drop(control);

        next_probe += delay;
        let now = Instant::now();
        if next_probe < now {
            next_probe = now;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::cell::Cell;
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

    /// A factory that hands out one [`StepPinger`] and counts its calls in `created`.
    fn step_factory(
        created: &Arc<AtomicUsize>,
        started: Sender<()>,
        answers: Receiver<Option<f32>>,
    ) -> MakePinger {
        let created = Arc::clone(created);
        let slot = Mutex::new(Some(StepPinger { started, answers }));
        Arc::new(move || -> Box<dyn Pinger> {
            created.fetch_add(1, Ordering::SeqCst);
            let pinger = lock(&slot).take().expect("the step pinger is created once");
            Box::new(pinger)
        })
    }

    /// A name lookup that announces each call on `entered` and blocks until `release` is dropped. The wait is
    /// bounded, so a regression that waits for the lookup fails its test instead of hanging it.
    fn blocking_lookup(entered: Sender<()>, release: Receiver<()>) -> Lookup {
        let entered = Mutex::new(entered);
        let release = Mutex::new(release);
        Arc::new(move |_host: &str| -> Option<Ipv4Addr> {
            let _ = lock(&entered).send(());
            let _ = lock(&release).recv_timeout(Duration::from_secs(5));
            None
        })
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
    fn zero_to_two_failures_keep_the_base_interval() {
        for failures in 0..=2 {
            assert_eq!(
                next_interval(failures, PROBE_INTERVAL),
                Duration::from_secs(10),
                "{failures} failures"
            );
        }
    }

    #[test]
    fn the_third_failure_doubles_the_interval_to_20_s() {
        assert_eq!(next_interval(3, PROBE_INTERVAL), Duration::from_secs(20));
    }

    #[test]
    fn the_fourth_failure_doubles_the_interval_to_40_s() {
        assert_eq!(next_interval(4, PROBE_INTERVAL), Duration::from_secs(40));
    }

    #[test]
    fn the_fifth_and_later_failures_keep_the_interval_at_60_s() {
        for failures in [5, 6, 100, u32::MAX] {
            assert_eq!(
                next_interval(failures, PROBE_INTERVAL),
                Duration::from_secs(60),
                "{failures} failures"
            );
        }
    }

    #[test]
    fn a_base_interval_above_the_cap_is_not_shortened() {
        assert_eq!(
            next_interval(5, Duration::from_secs(90)),
            Duration::from_secs(90)
        );
    }

    #[test]
    fn a_reply_resets_the_backoff_to_the_base_interval() {
        let mut state = LatencyState::new();
        for _ in 0..5 {
            state.on_result(None);
        }
        assert_eq!(
            next_interval(state.consecutive_failures, PROBE_INTERVAL),
            Duration::from_secs(60)
        );
        state.on_result(Some(6.0));
        assert_eq!(
            next_interval(state.consecutive_failures, PROBE_INTERVAL),
            PROBE_INTERVAL
        );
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
        // Disabling does not wait: the worker closes its pinger and ends on its own.
        assert!(
            wait_for(|| record.alive() == 0),
            "the worker ends after disabling"
        );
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
        assert!(
            wait_for(|| record.alive() == 0),
            "the worker ends after disabling"
        );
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
        assert!(
            wait_for(|| record.alive() == 0),
            "the worker ends after disabling"
        );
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
    fn disabling_returns_at_once_while_an_echo_is_in_flight() {
        let created = Arc::new(AtomicUsize::new(0));
        let (answers_tx, answers_rx) = channel();
        let (started_tx, started_rx) = channel();
        let mut sampler =
            LatencySampler::with_parts(step_factory(&created, started_tx, answers_rx), SHORT);
        sampler.set_target(&FIRST.to_string());
        sampler.set_enabled(true);
        started_rx
            .recv_timeout(Duration::from_secs(5))
            .expect("the echo started");

        sampler.set_enabled(false);
        // The disable returned without waiting for the echo, so the worker is still inside it.
        assert!(
            lock(&sampler.shared.control).running,
            "the worker is still in the echo when set_enabled(false) returns"
        );
        // The answer arrives after the disable: the worker sees the stop and ends by itself.
        answers_tx.send(None).expect("the worker waits");
    }

    #[test]
    fn disabling_returns_at_once_while_a_name_lookup_is_in_flight() {
        let record = Arc::new(Record::default());
        let (entered_tx, entered_rx) = channel();
        let (release_tx, release_rx) = channel();
        let mut sampler = LatencySampler::with_lookup(
            fixed_factory(&record, Some(5.0)),
            blocking_lookup(entered_tx, release_rx),
            SHORT,
        );
        sampler.set_target("router.example");
        sampler.set_enabled(true);
        entered_rx
            .recv_timeout(Duration::from_secs(5))
            .expect("the lookup started");

        sampler.set_enabled(false);
        // The disable returned without waiting for the lookup, so the worker is still inside it.
        assert!(
            lock(&sampler.shared.control).running,
            "the worker is still in the lookup when set_enabled(false) returns"
        );
        // Releasing the lookup lets the worker see the stop, close its pinger and end.
        drop(release_tx);
        assert!(
            wait_for(|| record.alive() == 0),
            "the worker ends after the lookup"
        );
    }

    #[test]
    fn re_enabling_while_the_old_echo_is_in_flight_keeps_one_worker() {
        let created = Arc::new(AtomicUsize::new(0));
        let (answers_tx, answers_rx) = channel();
        let (started_tx, started_rx) = channel();
        let mut sampler =
            LatencySampler::with_parts(step_factory(&created, started_tx, answers_rx), SHORT);
        sampler.set_target(&FIRST.to_string());
        sampler.set_enabled(true);
        started_rx
            .recv_timeout(Duration::from_secs(5))
            .expect("the first echo started");

        // Disable and enable again while the first echo still waits for its answer.
        sampler.set_enabled(false);
        sampler.set_enabled(true);
        // The late answer belongs to the old session and must not become the reading.
        answers_tx.send(Some(100.0)).expect("the worker waits");
        // The new session probes at once, on the same worker.
        started_rx
            .recv_timeout(Duration::from_secs(5))
            .expect("the new session's echo started");
        assert_eq!(created.load(Ordering::SeqCst), 1, "one worker, one pinger");
        assert_eq!(
            sampler.latest(),
            Err(Reason::NoSensor),
            "the late answer is not recorded"
        );

        answers_tx.send(Some(7.0)).expect("the worker waits");
        assert!(wait_for(|| sampler.latest().is_ok()));
        assert_eq!(sampler.latest(), Ok(LatencyReading { ms: 7.0 }));
        sampler.set_enabled(false);
    }

    #[test]
    fn re_enabling_after_the_worker_has_ended_starts_exactly_one_new_worker() {
        let record = Arc::new(Record::default());
        let mut sampler = LatencySampler::with_parts(fixed_factory(&record, Some(5.0)), SHORT);
        sampler.set_target(&FIRST.to_string());
        sampler.set_enabled(true);
        assert!(wait_for(|| record.alive() == 1));
        sampler.set_enabled(false);
        assert!(
            wait_for(|| record.alive() == 0),
            "the old worker ends by itself"
        );

        sampler.set_enabled(true);
        assert!(wait_for(|| record.pings_to(FIRST) >= 2));
        assert_eq!(record.created.load(Ordering::SeqCst), 2);
        assert_eq!(record.alive(), 1, "exactly one live worker");
        sampler.set_enabled(false);
    }

    #[test]
    fn dropping_while_a_name_lookup_is_in_flight_returns_within_about_2_s() {
        let record = Arc::new(Record::default());
        let (entered_tx, entered_rx) = channel();
        let (release_tx, release_rx) = channel();
        let mut sampler = LatencySampler::with_lookup(
            fixed_factory(&record, Some(5.0)),
            blocking_lookup(entered_tx, release_rx),
            SHORT,
        );
        sampler.set_target("router.example");
        sampler.set_enabled(true);
        entered_rx
            .recv_timeout(Duration::from_secs(5))
            .expect("the lookup started");

        let started = Instant::now();
        drop(sampler);
        let waited = started.elapsed();
        assert!(
            waited >= Duration::from_millis(1_900) && waited < Duration::from_millis(2_500),
            "dropping took {waited:?}"
        );
        // The detached worker ends by itself once the lookup returns.
        drop(release_tx);
        assert!(
            wait_for(|| record.alive() == 0),
            "the detached worker ends on its own"
        );
    }

    /// A lookup that answers `FIRST` for the first call and `SECOND` for every later call.
    fn first_then_second(calls: &Cell<u32>) -> impl Fn(&str) -> Option<Ipv4Addr> + '_ {
        move |_name: &str| {
            let call = calls.get();
            calls.set(call + 1);
            Some(if call == 0 { FIRST } else { SECOND })
        }
    }

    #[test]
    fn an_ip_literal_or_the_gateway_never_looks_a_name_up() {
        let calls = Cell::new(0);
        let lookup = |_: &str| {
            calls.set(calls.get() + 1);
            Some(SECOND)
        };
        let mut cache = None;
        let now = Instant::now();
        assert_eq!(
            resolve(&FIRST.to_string(), &mut cache, now, &lookup),
            Some(ResolvedTarget { address: FIRST })
        );
        let _ = resolve("gateway", &mut cache, now, &lookup);
        assert_eq!(
            calls.get(),
            0,
            "no name lookup for a literal or the gateway"
        );
        assert!(
            cache.is_none(),
            "nothing is cached for a literal or the gateway"
        );
    }

    #[test]
    fn a_host_name_is_looked_up_once_within_its_ttl() {
        let calls = Cell::new(0);
        let lookup = first_then_second(&calls);
        let mut cache = None;
        let start = Instant::now();
        assert_eq!(
            resolve("router.example", &mut cache, start, &lookup),
            Some(ResolvedTarget { address: FIRST })
        );
        // The next probe, 10 s later, uses the kept address.
        let next = start + PROBE_INTERVAL;
        assert_eq!(
            resolve("router.example", &mut cache, next, &lookup),
            Some(ResolvedTarget { address: FIRST })
        );
        assert_eq!(calls.get(), 1, "one lookup within the TTL");
    }

    #[test]
    fn a_host_name_is_looked_up_again_once_its_ttl_has_passed() {
        let calls = Cell::new(0);
        let lookup = first_then_second(&calls);
        let mut cache = None;
        let start = Instant::now();
        resolve("router.example", &mut cache, start, &lookup);
        assert_eq!(
            resolve("router.example", &mut cache, start + DNS_TTL, &lookup),
            Some(ResolvedTarget { address: SECOND }),
            "a host that moved is found after the TTL"
        );
        assert_eq!(calls.get(), 2);
    }

    #[test]
    fn a_failed_lookup_is_not_kept_and_the_next_probe_asks_again() {
        let calls = Cell::new(0);
        let lookup = |_: &str| {
            calls.set(calls.get() + 1);
            None
        };
        let mut cache = None;
        let start = Instant::now();
        assert_eq!(resolve("nowhere.example", &mut cache, start, &lookup), None);
        assert_eq!(
            resolve(
                "nowhere.example",
                &mut cache,
                start + PROBE_INTERVAL,
                &lookup
            ),
            None
        );
        assert_eq!(calls.get(), 2);
    }

    #[test]
    fn an_expired_address_is_not_used_when_the_new_lookup_fails() {
        let calls = Cell::new(0);
        let lookup = |_: &str| {
            let call = calls.get();
            calls.set(call + 1);
            if call == 0 {
                Some(FIRST)
            } else {
                None
            }
        };
        let mut cache = None;
        let start = Instant::now();
        resolve("router.example", &mut cache, start, &lookup);
        assert_eq!(
            resolve("router.example", &mut cache, start + DNS_TTL, &lookup),
            None,
            "the old address is not used past its TTL"
        );
    }

    #[test]
    fn a_new_host_name_is_looked_up_at_once() {
        let calls = Cell::new(0);
        let lookup = |name: &str| {
            calls.set(calls.get() + 1);
            Some(if name == "first.example" {
                FIRST
            } else {
                SECOND
            })
        };
        let mut cache = None;
        let start = Instant::now();
        resolve("first.example", &mut cache, start, &lookup);
        assert_eq!(
            resolve(
                "second.example",
                &mut cache,
                start + PROBE_INTERVAL,
                &lookup
            ),
            Some(ResolvedTarget { address: SECOND })
        );
        assert_eq!(calls.get(), 2);
    }

    #[test]
    fn the_gateway_lookup_does_not_panic() {
        // The answer depends on the machine's routes, so the test only checks that the call returns.
        let _ = resolve_gateway();
    }

    /// Sends a real ICMP echo to the loopback address, so it needs a host that answers ICMP. Run it with
    /// `cargo test -p vitalis-sensors -- --ignored a_loopback --test-threads=1`.
    #[test]
    #[ignore = "sends a real ICMP echo; run with --ignored on a host that answers ICMP"]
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
