//! Network latency probes for macOS (FR-006a, F2, ADR 0006, architecture Decision 4).
//!
//! This is the macOS counterpart of `windows/latency.rs`, with the same rules. [`LatencySampler`] owns one worker
//! thread that exists only while the probe is enabled. While it runs, it sends one ICMP echo every 10 s with a
//! 32-byte payload and a 1 s timeout. The target is `gateway`, an IPv4 literal or a host name, and a host name is
//! looked up through the platform resolver and kept for [`DNS_TTL`]. After three failed probes in a row the reading
//! is `offline`, and the interval between probes backs off ([`next_interval`]).
//!
//! Three platform calls differ from Windows:
//!
//! - The echo goes through an unprivileged ICMP datagram socket, `socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP)`, which
//!   needs no root. The kernel may replace the identifier of the echo, so a reply is matched by its sequence number
//!   and its source address ([`reply_matches`]). macOS delivers the IPv4 header in front of a reply, which
//!   [`icmp_message`] removes. The wait for a reply is bounded by `SO_RCVTIMEO`, and the round trip is measured
//!   with [`Instant`].
//! - The `gateway` target is the next hop of the default IPv4 route. [`default_gateway`] reads it from the routing
//!   table with `sysctl` (`NET_RT_FLAGS` with `RTF_GATEWAY`) before every probe, and sends nothing. A default route
//!   without a gateway is on-link, so there is nothing to ping and the reading is `offline`.
//! - A host name is resolved with `getaddrinfo` with an IPv4-only hint, which ADR 0006 allows.
//!
//! The worker sleeps on a `Condvar`. Disabling sets a flag, wakes the worker and returns without waiting. The worker
//! then closes its socket and ends by itself, after at most one echo or one name lookup in flight. [`Drop`] waits
//! for it for at most [`DROP_WAIT`], which is longer than the echo timeout, and then detaches it.
//!
//! The unit tests use fake pingers and fake lookups, so they prove the rules and not the hardware. The loopback test
//! proves the socket path on the machine that runs it. Results on a Mac are recorded in the macOS validation
//! record (phase M1), not here.

use std::ffi::CString;
use std::io;
use std::mem::{offset_of, size_of};
use std::net::Ipv4Addr;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::ptr::{null, null_mut};
use std::sync::{Arc, Condvar, Mutex, MutexGuard, PoisonError};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use crate::{LatencyReading, Reason, Sampled};

/// Interval between two echoes while enabled (contracts.md, "ICMP latency").
const PROBE_INTERVAL: Duration = Duration::from_secs(10);

/// Reply timeout of one echo, in milliseconds.
const PROBE_TIMEOUT_MS: u32 = 1_000;

/// Payload of one echo, 32 bytes as ADR 0006 fixes it.
const PAYLOAD: [u8; 32] = [0x61; 32];

/// Length of an echo request: the 8-byte ICMP header and the payload.
const ECHO_LEN: usize = 8 + PAYLOAD.len();

/// The ICMP type of an echo request.
const ICMP_ECHO_REQUEST: u8 = 8;

/// The ICMP type of an echo reply.
const ICMP_ECHO_REPLY: u8 = 0;

/// The version nibble of an IPv4 header.
const IPV4_VERSION: u8 = 4;

/// The smallest IPv4 header, in bytes (five 32-bit words).
const IPV4_MIN_HEADER: usize = 20;

/// The routing-message address bits that [`default_route_gateway`] reads, as the BSD routing socket defines them.
const RTA_DST: u32 = libc::RTA_DST as u32;
const RTA_GATEWAY: u32 = libc::RTA_GATEWAY as u32;
const RTA_NETMASK: u32 = libc::RTA_NETMASK as u32;
/// `RTF_IFSCOPE` as the `rtm_flags` of a route message carry it. A scoped default route serves only sockets bound
/// to an interface, so it is not the gateway of ordinary traffic (network.rs skips it the same way).
const RTF_IFSCOPE: u32 = libc::RTF_IFSCOPE as u32;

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
/// time or the reply was not the echo's. The worker thread owns its pinger; tests substitute a fake.
trait Pinger {
    fn ping(&mut self, target: &ResolvedTarget, timeout_ms: u32) -> Option<f32>;
}

/// Creates the pinger inside the worker thread. The pinger holds a socket descriptor, which is made in the thread
/// that uses it.
type MakePinger = Arc<dyn Fn() -> Box<dyn Pinger> + Send + Sync>;

/// The host-name lookup of the worker: the first IPv4 address of a name, or `None`. Tests substitute a fake.
type Lookup = Arc<dyn Fn(&str) -> Option<Ipv4Addr> + Send + Sync>;

/// The ICMP echo over an unprivileged datagram socket. One socket lives as long as the worker thread and is closed
/// when the thread ends. A socket that failed to open makes every echo fail, which the reading shows as offline.
struct IcmpPinger {
    /// The socket descriptor, or -1 when the socket did not open.
    fd: libc::c_int,
    /// The identifier that the echoes carry. The kernel may replace it, so replies are matched by sequence.
    identifier: u16,
    /// The sequence number of the last echo.
    sequence: u16,
}

impl IcmpPinger {
    fn open() -> IcmpPinger {
        // SAFETY: socket takes plain integer arguments and returns a descriptor, or -1 on failure. The descriptor
        // is closed in Drop.
        let fd = unsafe { libc::socket(libc::AF_INET, libc::SOCK_DGRAM, libc::IPPROTO_ICMP) };
        IcmpPinger {
            fd,
            identifier: std::process::id() as u16,
            sequence: 0,
        }
    }

    fn is_open(&self) -> bool {
        self.fd >= 0
    }
}

impl Pinger for IcmpPinger {
    fn ping(&mut self, target: &ResolvedTarget, timeout_ms: u32) -> Option<f32> {
        if !self.is_open() {
            return None;
        }
        self.sequence = self.sequence.wrapping_add(1);
        let sequence = self.sequence;
        let request = echo_request(self.identifier, sequence);
        let destination = sockaddr_in_for(target.address);
        let started = Instant::now();
        let deadline = started + Duration::from_millis(u64::from(timeout_ms));
        // SAFETY: request is valid for ECHO_LEN bytes, and destination is a sockaddr_in whose size is passed with it.
        let sent = unsafe {
            libc::sendto(
                self.fd,
                request.as_ptr().cast(),
                request.len(),
                0,
                (&destination as *const libc::sockaddr_in).cast(),
                size_of::<libc::sockaddr_in>() as libc::socklen_t,
            )
        };
        if sent < 0 {
            return None;
        }
        let mut datagram = [0u8; 512];
        // Replies to earlier echoes that arrive late are skipped, and the whole wait stays within the timeout.
        loop {
            let timeout = receive_timeout(deadline.saturating_duration_since(Instant::now()))?;
            // SAFETY: the timeval is passed with its size, and SO_RCVTIMEO only reads it.
            let set = unsafe {
                libc::setsockopt(
                    self.fd,
                    libc::SOL_SOCKET,
                    libc::SO_RCVTIMEO,
                    (&timeout as *const libc::timeval).cast(),
                    size_of::<libc::timeval>() as libc::socklen_t,
                )
            };
            if set != 0 {
                return None;
            }
            let mut source = sockaddr_in_for(Ipv4Addr::UNSPECIFIED);
            let mut source_len = size_of::<libc::sockaddr_in>() as libc::socklen_t;
            // SAFETY: datagram is valid for its length, and source with source_len is the address buffer. The call
            // writes into all three, and it reads none of them.
            let received = unsafe {
                libc::recvfrom(
                    self.fd,
                    datagram.as_mut_ptr().cast(),
                    datagram.len(),
                    0,
                    (&mut source as *mut libc::sockaddr_in).cast(),
                    &mut source_len,
                )
            };
            if received < 0 {
                if io::Error::last_os_error().kind() == io::ErrorKind::Interrupted {
                    continue;
                }
                return None;
            }
            let Ok(length) = usize::try_from(received) else {
                return None;
            };
            let from_target = source.sin_addr.s_addr == destination.sin_addr.s_addr;
            let is_reply = datagram
                .get(..length)
                .and_then(icmp_message)
                .is_some_and(|message| reply_matches(message, sequence));
            if from_target && is_reply {
                return Some(started.elapsed().as_secs_f32() * 1000.0);
            }
        }
    }
}

impl Drop for IcmpPinger {
    fn drop(&mut self) {
        if self.is_open() {
            // SAFETY: the descriptor came from socket and is closed only here.
            unsafe { libc::close(self.fd) };
        }
    }
}

/// The `sockaddr_in` of an IPv4 address, with the length and family that the BSD sockets API expects.
fn sockaddr_in_for(address: Ipv4Addr) -> libc::sockaddr_in {
    libc::sockaddr_in {
        sin_len: size_of::<libc::sockaddr_in>() as u8,
        sin_family: libc::AF_INET as libc::sa_family_t,
        sin_port: 0,
        sin_addr: libc::in_addr {
            s_addr: u32::from_ne_bytes(address.octets()),
        },
        sin_zero: [0; 8],
    }
}

/// The ICMP echo request with the given identifier and sequence number and the payload of [`PAYLOAD`]: the type (8),
/// the code (0), the checksum, the identifier and the sequence number, all in network byte order, then the payload.
/// The checksum covers the whole message, with its own field at zero while it is computed.
fn echo_request(identifier: u16, sequence: u16) -> [u8; ECHO_LEN] {
    let mut packet = [0u8; ECHO_LEN];
    packet[0] = ICMP_ECHO_REQUEST;
    packet[4..6].copy_from_slice(&identifier.to_be_bytes());
    packet[6..8].copy_from_slice(&sequence.to_be_bytes());
    packet[8..].copy_from_slice(&PAYLOAD);
    let checksum = internet_checksum(&packet);
    packet[2..4].copy_from_slice(&checksum.to_be_bytes());
    packet
}

/// The Internet checksum (RFC 1071) of `data`: the one's complement of the one's complement sum of its 16-bit
/// words, with an odd last byte padded by a zero byte. A message that carries a correct checksum sums to zero.
fn internet_checksum(data: &[u8]) -> u16 {
    let mut sum: u64 = 0;
    let mut words = data.chunks_exact(2);
    for word in &mut words {
        sum += u64::from(u16::from_be_bytes([word[0], word[1]]));
    }
    if let [last] = words.remainder() {
        sum += u64::from(*last) << 8;
    }
    while sum > 0xffff {
        sum = (sum & 0xffff) + (sum >> 16);
    }
    !(sum as u16)
}

/// The ICMP message of a received datagram. macOS puts the IPv4 header in front of an ICMP message, so a datagram
/// that starts with an IPv4 header has it removed, and any other datagram is the message. The two are told apart by
/// the high nibble of the first byte: an echo reply starts with type 0, and an IPv4 header starts with version 4.
fn icmp_message(datagram: &[u8]) -> Option<&[u8]> {
    let first = *datagram.first()?;
    if first >> 4 != IPV4_VERSION {
        return Some(datagram);
    }
    let header_len = usize::from(first & 0x0f) * 4;
    if header_len < IPV4_MIN_HEADER {
        return None;
    }
    datagram.get(header_len..)
}

/// True when `message` is the echo reply (type 0, code 0) to the echo request with `sequence`. The identifier is
/// not compared, because the kernel may replace it on a datagram socket.
fn reply_matches(message: &[u8], sequence: u16) -> bool {
    match message {
        [ICMP_ECHO_REPLY, 0, _, _, _, _, sequence_high, sequence_low, ..] => {
            u16::from_be_bytes([*sequence_high, *sequence_low]) == sequence
        }
        _ => false,
    }
}

/// The `SO_RCVTIMEO` value for a wait of `remaining`. A zero timeval means "wait forever" to the kernel, so a
/// remainder below one microsecond is raised to one microsecond. No remainder at all gives no timeval.
fn receive_timeout(remaining: Duration) -> Option<libc::timeval> {
    if remaining.is_zero() {
        return None;
    }
    let seconds = remaining.as_secs();
    let micros = if seconds == 0 {
        remaining.subsec_micros().max(1)
    } else {
        remaining.subsec_micros()
    };
    Some(libc::timeval {
        tv_sec: seconds as libc::time_t,
        tv_usec: micros as libc::suseconds_t,
    })
}

/// The space that a `sockaddr` of `length` bytes takes in a routing message: rounded up to a multiple of four, and
/// four bytes for an empty one, as the BSD routing socket lays them out.
fn roundup(length: usize) -> usize {
    const WORD: usize = size_of::<u32>();
    if length == 0 {
        WORD
    } else {
        length.div_ceil(WORD) * WORD
    }
}

/// The IPv4 address of a `sockaddr_in` (length, family, port, address), or `None` for another family or a
/// truncated structure.
fn sockaddr_ipv4(sockaddr: &[u8]) -> Option<Ipv4Addr> {
    match sockaddr {
        &[_, family, _, _, a, b, c, d, ..] if family == libc::AF_INET as u8 => {
            Some(Ipv4Addr::new(a, b, c, d))
        }
        _ => None,
    }
}

/// The IPv4 gateway of the default route in a routing table dump, as `sysctl` returns it for `NET_RT_FLAGS`: a
/// sequence of routing messages, each one starting with its own length. The first unscoped default route with an
/// IPv4 gateway wins. `None` when no such route exists, or when the default route is on-link and has no gateway.
fn default_gateway(table: &[u8]) -> Option<Ipv4Addr> {
    let mut rest = table;
    while let [low, high, ..] = rest {
        let length = usize::from(u16::from_ne_bytes([*low, *high]));
        if length < size_of::<libc::rt_msghdr>() {
            return None;
        }
        let (message, tail) = rest.split_at_checked(length)?;
        if let Some(gateway) = default_route_gateway(message) {
            return Some(gateway);
        }
        rest = tail;
    }
    None
}

/// The IPv4 gateway of one routing message, when the message is an unscoped default route: its destination is
/// 0.0.0.0 and its netmask is zero (or absent), and its gateway is an IPv4 address other than 0.0.0.0.
fn default_route_gateway(message: &[u8]) -> Option<Ipv4Addr> {
    let version = *message.get(offset_of!(libc::rt_msghdr, rtm_version))?;
    if i32::from(version) != libc::RTM_VERSION {
        return None;
    }
    let flags_at = offset_of!(libc::rt_msghdr, rtm_flags);
    let flags = u32::from_ne_bytes(message.get(flags_at..flags_at + 4)?.try_into().ok()?);
    if flags & RTF_IFSCOPE != 0 {
        return None;
    }
    let addrs_at = offset_of!(libc::rt_msghdr, rtm_addrs);
    let addrs = u32::from_ne_bytes(message.get(addrs_at..addrs_at + 4)?.try_into().ok()?);

    // The sockaddrs follow the header in bit order. The destination, the gateway and the netmask come first, so
    // the walk stops after them and never needs the interface address that follows.
    let mut cursor = size_of::<libc::rt_msghdr>();
    let mut destination_is_zero = false;
    let mut netmask_is_zero = true;
    let mut gateway = None;
    for flag in [RTA_DST, RTA_GATEWAY, RTA_NETMASK] {
        if (addrs & flag) == 0 {
            continue;
        }
        let length = usize::from(*message.get(cursor)?);
        let sockaddr = message.get(cursor..cursor + length)?;
        let address = sockaddr_ipv4(sockaddr);
        let is_zero = length == 0 || address == Some(Ipv4Addr::UNSPECIFIED);
        match flag {
            RTA_DST => destination_is_zero = is_zero,
            RTA_GATEWAY => gateway = address.filter(|address| !address.is_unspecified()),
            _ => netmask_is_zero = is_zero,
        }
        cursor += roundup(length);
    }
    if destination_is_zero && netmask_is_zero {
        gateway
    } else {
        None
    }
}

/// The routing messages that `sysctl` returns for the IPv4 routes with a gateway. The size is asked first, and
/// the read is repeated when the table grew between the two calls.
fn read_gateway_routes() -> Option<Vec<u8>> {
    let mut mib = [
        libc::CTL_NET,
        libc::PF_ROUTE,
        0,
        libc::AF_INET,
        libc::NET_RT_FLAGS,
        libc::RTF_GATEWAY,
    ];
    let mib_len = mib.len() as libc::c_uint;
    for _ in 0..3 {
        let mut size: libc::size_t = 0;
        // SAFETY: a null buffer asks only for the size. mib holds the six values that the call reads, and size is
        // valid for the write.
        let sized = unsafe {
            libc::sysctl(
                mib.as_mut_ptr(),
                mib_len,
                null_mut(),
                &mut size,
                null_mut(),
                0,
            )
        };
        if sized != 0 {
            return None;
        }
        let mut table = vec![0u8; size.saturating_add(size / 4 + 512)];
        let mut capacity = table.len();
        // SAFETY: table is valid for capacity bytes. The call writes at most capacity bytes and reports the number
        // it wrote in capacity.
        let read = unsafe {
            libc::sysctl(
                mib.as_mut_ptr(),
                mib_len,
                table.as_mut_ptr().cast(),
                &mut capacity,
                null_mut(),
                0,
            )
        };
        if read == 0 {
            table.truncate(capacity);
            return Some(table);
        }
        if io::Error::last_os_error().raw_os_error() != Some(libc::ENOMEM) {
            return None;
        }
    }
    None
}

/// The next hop of the default IPv4 route, read from the routing table. Nothing is sent. `None` when the table
/// cannot be read or has no default route with a gateway.
fn resolve_gateway() -> Option<Ipv4Addr> {
    default_gateway(&read_gateway_routes()?)
}

/// The platform lookup of a host name: the first IPv4 address that `getaddrinfo` returns for it. `None` when the
/// name does not resolve, has no IPv4 address, or contains a NUL byte. There is no timeout of its own; the
/// resolver's timeouts apply.
fn lookup_ipv4(host: &str) -> Option<Ipv4Addr> {
    let node = CString::new(host).ok()?;
    // SAFETY: an all-zero addrinfo is a valid hints value, and the fields that the lookup reads are set below.
    let mut hints: libc::addrinfo = unsafe { std::mem::zeroed() };
    hints.ai_family = libc::AF_INET;
    hints.ai_socktype = libc::SOCK_STREAM;
    let mut results: *mut libc::addrinfo = null_mut();
    // SAFETY: node is a NUL-terminated string that lives across the call. The service is null, and hints is valid
    // for the call. On success results is released with freeaddrinfo below.
    let status = unsafe { libc::getaddrinfo(node.as_ptr(), null(), &hints, &mut results) };
    if status != 0 {
        return None;
    }
    let mut address = None;
    let mut entry = results;
    while !entry.is_null() {
        // SAFETY: the list stays valid until freeaddrinfo, and each entry is read only before that.
        let info = unsafe { &*entry };
        if info.ai_family == libc::AF_INET
            && !info.ai_addr.is_null()
            && info.ai_addrlen as usize >= size_of::<libc::sockaddr_in>()
        {
            // SAFETY: the entry is an IPv4 sockaddr whose length was checked above. The read does not need the
            // alignment of the structure.
            let sockaddr = unsafe { info.ai_addr.cast::<libc::sockaddr_in>().read_unaligned() };
            address = Some(Ipv4Addr::from(sockaddr.sin_addr.s_addr.to_ne_bytes()));
            break;
        }
        entry = info.ai_next;
    }
    // SAFETY: results came from a successful getaddrinfo and is freed exactly once.
    unsafe { libc::freeaddrinfo(results) };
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

/// The latency reading of the macOS shell. See the module documentation.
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
    /// and wakes the worker, which closes its socket and ends by itself after at most one echo or one name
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
/// worker is marked as ended, so the worker holds no socket once it no longer counts as running. A worker that
/// finds the probe enabled again while it closes its pinger goes on with a new one.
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

/// The echo and worker counts of a probe built by [`counting_probe`].
#[cfg(test)]
#[derive(Default)]
pub(super) struct ProbeCounts {
    echoes: std::sync::atomic::AtomicUsize,
    pingers: std::sync::atomic::AtomicUsize,
}

#[cfg(test)]
impl ProbeCounts {
    /// The echoes sent so far, to any target.
    pub(super) fn echoes(&self) -> usize {
        self.echoes.load(std::sync::atomic::Ordering::SeqCst)
    }

    /// The pingers alive now: one per worker that runs, so zero once every worker has ended.
    pub(super) fn pingers(&self) -> usize {
        self.pingers.load(std::sync::atomic::Ordering::SeqCst)
    }
}

/// A probe for the tests of the parent module. Its pinger counts each echo and its own life in `counts` and never
/// gets a reply, so the real worker runs without any network. The interval is the production one, and a disable
/// wakes the worker at once.
#[cfg(test)]
pub(super) fn counting_probe(counts: Arc<ProbeCounts>) -> LatencySampler {
    use std::sync::atomic::Ordering;

    struct CountingPinger(Arc<ProbeCounts>);

    impl Pinger for CountingPinger {
        fn ping(&mut self, _target: &ResolvedTarget, _timeout_ms: u32) -> Option<f32> {
            self.0.echoes.fetch_add(1, Ordering::SeqCst);
            None
        }
    }

    impl Drop for CountingPinger {
        fn drop(&mut self) {
            self.0.pingers.fetch_sub(1, Ordering::SeqCst);
        }
    }

    let make_pinger: MakePinger = Arc::new(move || -> Box<dyn Pinger> {
        counts.pingers.fetch_add(1, Ordering::SeqCst);
        Box::new(CountingPinger(Arc::clone(&counts)))
    });
    LatencySampler::with_lookup(make_pinger, Arc::new(lookup_ipv4), PROBE_INTERVAL)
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

    /// An echo reply to the request with `identifier` and `sequence`: the same bytes with type 0 and a checksum
    /// computed again.
    fn echo_reply(identifier: u16, sequence: u16) -> [u8; ECHO_LEN] {
        let mut reply = echo_request(identifier, sequence);
        reply[0] = ICMP_ECHO_REPLY;
        reply[2..4].copy_from_slice(&[0, 0]);
        let checksum = internet_checksum(&reply);
        reply[2..4].copy_from_slice(&checksum.to_be_bytes());
        reply
    }

    /// A sockaddr_in of `address` in the layout the kernel writes into a routing message.
    fn ipv4_sockaddr(address: [u8; 4]) -> Vec<u8> {
        let mut bytes = vec![0u8; 16];
        bytes[0] = 16;
        bytes[1] = libc::AF_INET as u8;
        bytes[4..8].copy_from_slice(&address);
        bytes
    }

    /// An empty sockaddr, as the kernel writes a zero netmask: a length of zero and nothing else.
    fn empty_sockaddr() -> Vec<u8> {
        vec![0]
    }

    /// A link-level sockaddr of 20 bytes (AF_LINK), the interface address of a route.
    fn link_sockaddr() -> Vec<u8> {
        let mut bytes = vec![0u8; 20];
        bytes[0] = 20;
        bytes[1] = libc::AF_LINK as u8;
        bytes
    }

    /// One routing message as the kernel lays it out: the header with the address mask, then the sockaddrs in
    /// the order of their bits, each padded as the kernel pads it.
    fn route_message(addrs: u32, sockaddrs: &[Vec<u8>]) -> Vec<u8> {
        let mut message = vec![0u8; size_of::<libc::rt_msghdr>()];
        message[offset_of!(libc::rt_msghdr, rtm_version)] = libc::RTM_VERSION as u8;
        message[offset_of!(libc::rt_msghdr, rtm_type)] = libc::RTM_GET as u8;
        let addrs_at = offset_of!(libc::rt_msghdr, rtm_addrs);
        message[addrs_at..addrs_at + 4].copy_from_slice(&addrs.to_ne_bytes());
        for sockaddr in sockaddrs {
            let mut padded = sockaddr.clone();
            padded.resize(roundup(usize::from(sockaddr[0])), 0);
            message.extend_from_slice(&padded);
        }
        let length = message.len() as u16;
        message[0..2].copy_from_slice(&length.to_ne_bytes());
        message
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
    fn an_echo_request_carries_type_identifier_sequence_and_payload() {
        let request = echo_request(0x1234, 0x0007);
        assert_eq!(request[0], ICMP_ECHO_REQUEST);
        assert_eq!(request[1], 0, "code");
        assert_eq!(&request[4..6], &[0x12, 0x34], "identifier");
        assert_eq!(&request[6..8], &[0x00, 0x07], "sequence");
        assert_eq!(&request[8..], &PAYLOAD[..], "payload");
        assert_eq!(
            internet_checksum(&request),
            0,
            "a message with a correct checksum sums to zero"
        );
    }

    #[test]
    fn the_internet_checksum_matches_the_rfc_1071_example() {
        let data = [0x00, 0x01, 0xf2, 0x03, 0xf4, 0xf5, 0xf6, 0xf7];
        assert_eq!(internet_checksum(&data), 0x220d);
    }

    #[test]
    fn an_odd_length_is_padded_with_a_zero_byte() {
        assert_eq!(internet_checksum(&[0xab]), !0xab00u16);
    }

    #[test]
    fn a_reply_without_an_ip_header_is_its_own_icmp_message() {
        let reply = echo_reply(1, 9);
        let message = icmp_message(&reply).expect("the ICMP message");
        assert_eq!(message, &reply[..]);
        assert!(reply_matches(message, 9));
    }

    #[test]
    fn a_reply_with_an_ip_header_is_read_after_the_header() {
        let reply = echo_reply(1, 9);
        let mut datagram = vec![
            0x45, 0, 0, 60, 0, 0, 0, 0, 64, 1, 0, 0, 10, 0, 0, 1, 10, 0, 0, 2,
        ];
        datagram.extend_from_slice(&reply);
        let message = icmp_message(&datagram).expect("the ICMP message");
        assert_eq!(message, &reply[..]);
        assert!(reply_matches(message, 9));
    }

    #[test]
    fn an_ip_header_shorter_than_twenty_bytes_gives_no_message() {
        let datagram = [0x42u8; 40];
        assert_eq!(icmp_message(&datagram), None);
        assert_eq!(icmp_message(&[]), None);
    }

    #[test]
    fn a_reply_matches_only_its_own_sequence_type_and_code() {
        let reply = echo_reply(1, 9);
        assert!(reply_matches(&reply, 9));
        assert!(!reply_matches(&reply, 10), "another sequence");
        let request = echo_request(1, 9);
        assert!(
            !reply_matches(&request, 9),
            "an echo request is not a reply"
        );
        let mut with_code = reply;
        with_code[1] = 1;
        assert!(!reply_matches(&with_code, 9), "a non-zero code");
        assert!(!reply_matches(&reply[..7], 9), "a truncated message");
    }

    #[test]
    fn the_identifier_is_not_compared_because_the_kernel_may_replace_it() {
        assert!(reply_matches(&echo_reply(0x0000, 4), 4));
        assert!(reply_matches(&echo_reply(0xbeef, 4), 4));
    }

    #[test]
    fn the_receive_timeout_is_the_remaining_wait() {
        let timeout = receive_timeout(Duration::from_millis(1_500)).expect("a timeval");
        assert_eq!(timeout.tv_sec, 1);
        assert_eq!(timeout.tv_usec, 500_000);
    }

    #[test]
    fn a_sub_microsecond_remainder_is_not_a_zero_timeval() {
        let timeout = receive_timeout(Duration::from_nanos(500)).expect("a timeval");
        assert_eq!((timeout.tv_sec, timeout.tv_usec), (0, 1));
        assert!(receive_timeout(Duration::ZERO).is_none());
    }

    #[test]
    fn roundup_pads_to_four_bytes_and_gives_four_for_an_empty_sockaddr() {
        assert_eq!(roundup(0), 4);
        assert_eq!(roundup(1), 4);
        assert_eq!(roundup(16), 16);
        assert_eq!(roundup(20), 20);
        assert_eq!(roundup(21), 24);
    }

    #[test]
    fn the_default_gateway_is_the_gateway_of_the_default_route() {
        let host_route = route_message(
            RTA_DST | RTA_GATEWAY | RTA_NETMASK,
            &[
                ipv4_sockaddr([10, 1, 2, 3]),
                ipv4_sockaddr([192, 168, 1, 1]),
                ipv4_sockaddr([255, 255, 255, 255]),
            ],
        );
        let default_route = route_message(
            RTA_DST | RTA_GATEWAY | RTA_NETMASK | 0x10,
            &[
                ipv4_sockaddr([0, 0, 0, 0]),
                ipv4_sockaddr([192, 168, 1, 254]),
                empty_sockaddr(),
                link_sockaddr(),
            ],
        );
        let table = [host_route, default_route].concat();
        assert_eq!(
            default_gateway(&table),
            Some(Ipv4Addr::new(192, 168, 1, 254))
        );
    }

    /// The message with `flags` written into its `rtm_flags`.
    fn with_flags(mut message: Vec<u8>, flags: u32) -> Vec<u8> {
        let flags_at = offset_of!(libc::rt_msghdr, rtm_flags);
        message[flags_at..flags_at + 4].copy_from_slice(&flags.to_ne_bytes());
        message
    }

    #[test]
    fn a_scoped_default_route_is_skipped_even_when_it_comes_first() {
        let scoped = with_flags(
            route_message(
                RTA_DST | RTA_GATEWAY | RTA_NETMASK,
                &[
                    ipv4_sockaddr([0, 0, 0, 0]),
                    ipv4_sockaddr([192, 168, 9, 1]),
                    empty_sockaddr(),
                ],
            ),
            libc::RTF_GATEWAY as u32 | RTF_IFSCOPE,
        );
        let unscoped = with_flags(
            route_message(
                RTA_DST | RTA_GATEWAY | RTA_NETMASK,
                &[
                    ipv4_sockaddr([0, 0, 0, 0]),
                    ipv4_sockaddr([10, 0, 0, 1]),
                    empty_sockaddr(),
                ],
            ),
            libc::RTF_GATEWAY as u32,
        );
        assert_eq!(default_gateway(&scoped), None, "a scoped default alone");
        let table = [scoped, unscoped].concat();
        assert_eq!(
            default_gateway(&table),
            Some(Ipv4Addr::new(10, 0, 0, 1)),
            "the unscoped default behind it is the gateway"
        );
    }

    #[test]
    fn an_on_link_default_route_has_no_gateway() {
        let on_link = route_message(
            RTA_DST | RTA_NETMASK | 0x10,
            &[
                ipv4_sockaddr([0, 0, 0, 0]),
                empty_sockaddr(),
                link_sockaddr(),
            ],
        );
        assert_eq!(default_gateway(&on_link), None);
    }

    #[test]
    fn a_zero_gateway_is_no_gateway() {
        let zero = route_message(
            RTA_DST | RTA_GATEWAY | RTA_NETMASK,
            &[
                ipv4_sockaddr([0, 0, 0, 0]),
                ipv4_sockaddr([0, 0, 0, 0]),
                empty_sockaddr(),
            ],
        );
        assert_eq!(default_gateway(&zero), None);
    }

    #[test]
    fn a_route_with_a_non_zero_netmask_is_not_the_default_route() {
        let narrow = route_message(
            RTA_DST | RTA_GATEWAY | RTA_NETMASK,
            &[
                ipv4_sockaddr([0, 0, 0, 0]),
                ipv4_sockaddr([192, 168, 1, 254]),
                ipv4_sockaddr([128, 0, 0, 0]),
            ],
        );
        assert_eq!(default_gateway(&narrow), None);
    }

    #[test]
    fn an_empty_table_and_a_zero_length_message_give_no_gateway() {
        assert_eq!(default_gateway(&[]), None);
        assert_eq!(
            default_gateway(&[0u8; 64]),
            None,
            "a zero length ends the walk"
        );
    }

    #[test]
    fn a_message_longer_than_the_table_is_not_read() {
        let default_route = route_message(
            RTA_DST | RTA_GATEWAY | RTA_NETMASK,
            &[
                ipv4_sockaddr([0, 0, 0, 0]),
                ipv4_sockaddr([192, 168, 1, 254]),
                empty_sockaddr(),
            ],
        );
        assert_eq!(
            default_gateway(&default_route[..default_route.len() - 4]),
            None
        );
    }

    #[test]
    fn the_gateway_lookup_does_not_panic() {
        // The answer depends on the machine's routes, so the test only checks that the call returns.
        let _ = resolve_gateway();
    }

    #[test]
    fn the_platform_lookup_resolves_localhost_without_the_network() {
        assert_eq!(lookup_ipv4("localhost"), Some(Ipv4Addr::LOCALHOST));
    }

    #[test]
    fn the_platform_lookup_of_a_name_with_a_nul_byte_gives_nothing() {
        assert_eq!(lookup_ipv4("bad\0host"), None);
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

    /// Sends a real ICMP echo to the default gateway, through the datagram socket and the `gateway` target, and
    /// expects its reply. The gateway is on the local network and answers ICMP. The test fails when the machine
    /// has no default gateway.
    #[test]
    #[ignore = "needs a working ICMP path on this host; run with --ignored"]
    fn a_gateway_echo_is_answered_on_the_local_network() {
        assert!(
            resolve_gateway().is_some(),
            "the machine has a default gateway"
        );
        let mut sampler = LatencySampler::new();
        sampler.set_enabled(true);
        assert!(wait_for(|| sampler.latest().is_ok()));
        let reading = sampler.latest();
        sampler.set_enabled(false);
        assert!(reading.is_ok(), "gateway reading: {reading:?}");
    }

    /// Sends a real ICMP echo to the loopback address through the datagram socket. The loopback echo never
    /// leaves the machine, and an unprivileged process may send it on macOS.
    #[test]
    #[ignore = "needs a working ICMP path on this host; run with --ignored"]
    fn a_loopback_echo_is_answered_below_50_ms() {
        let mut sampler = LatencySampler::new();
        sampler.set_target("127.0.0.1");
        sampler.set_enabled(true);
        assert!(wait_for(|| sampler.latest().is_ok()));
        let reading = sampler.latest();
        sampler.set_enabled(false);
        match reading {
            Ok(LatencyReading { ms }) => assert!(ms < 50.0, "loopback took {ms} ms"),
            Err(reason) => panic!("loopback reading unavailable: {reason:?}"),
        }
    }
}
