//! Network counters and the connection kind on macOS, read from the routing socket (`sysctl`).
//!
//! `NET_RT_IFLIST2` returns one `if_msghdr2` per interface. Its `ifi_ibytes` and `ifi_obytes` are 64-bit
//! octet counters; the `if_data` of `getifaddrs` is 32-bit and wraps, so it is not used. Only hardware
//! interfaces are kept: `en<n>` (Ethernet, Wi-Fi and Thunderbolt Ethernet) and `pdp_ip<n>` (cellular), and
//! only the ones that are up. The virtual interfaces (`lo`, `utun`, `awdl`, `llw`, `ap`, `gif`, `stf`,
//! `anpi`, `bridge`) do not match those names.
//!
//! `NET_RT_FLAGS` with `RTF_GATEWAY` returns the gateway routes. The default route (destination 0.0.0.0,
//! not interface-scoped) names the primary interface by its index. The kind of that interface comes from
//! SystemConfiguration, and the lookup runs only when the primary interface changes.
//!
//! The sampler starts no thread and registers no callback: each call reads the tables on the caller's
//! thread. Every failure becomes a `Reason`.

use std::ffi::{c_char, c_int, c_uint, c_void, CStr};
use std::mem::offset_of;
use std::ptr::null_mut;

use libc::{if_data64, if_msghdr2, rt_msghdr};

use crate::{ConnectionKind, InterfaceCounters, NetworkReading, Reason, Sampled};

/// `RTF_IFSCOPE` as the `rtm_flags` of a route message carry it. A scoped default route serves only
/// sockets bound to an interface, so the unscoped default route is the one that names the primary interface.
const RTF_IFSCOPE: u32 = libc::RTF_IFSCOPE as u32;
/// `RTF_GATEWAY` as the `rtm_flags` of a route message carry it.
const RTF_GATEWAY: u32 = libc::RTF_GATEWAY as u32;
/// `RTA_DST`: the destination address is the first address that follows the header.
const RTA_DST: u32 = libc::RTA_DST as u32;

/// Counters of the hardware interfaces and the connection kind. The sampler keeps state between calls (the
/// interface set, the names of the interfaces and the primary interface's kind), so one sampler stays on the
/// tick thread.
pub struct NetworkSampler {
    /// Sorted indexes of the interfaces that were up at the previous reading. `None` before the first reading.
    previous_interfaces: Option<Vec<u32>>,
    /// Kind of the primary interface as of its last lookup, keyed by the interface index.
    kind_cache: Option<(u32, ConnectionKind)>,
    /// Names of the interfaces of the last table, so that a name is looked up only for a new index.
    names: NameCache,
}

impl Default for NetworkSampler {
    fn default() -> Self {
        Self::new()
    }
}

impl NetworkSampler {
    /// Creates a sampler. It registers nothing and starts no thread.
    pub fn new() -> NetworkSampler {
        NetworkSampler {
            previous_interfaces: None,
            kind_cache: None,
            names: NameCache::default(),
        }
    }

    /// Reports whether the machine has a hardware interface, up or down. `Err(NoSensor)` when the interface
    /// table cannot be read and `Err(NoHardware)` when it lists no hardware interface.
    pub fn probe(&mut self) -> Sampled<()> {
        let table = read_interface_table().ok_or(Reason::NoSensor)?;
        if hardware_interfaces(&table, &mut self.names, interface_name).is_empty() {
            Err(Reason::NoHardware)
        } else {
            Ok(())
        }
    }

    /// Reads the counters of the hardware interfaces that are up, and the connection state. `connected` is
    /// true when a default route exists, and `interface_changed` is true when the set of interfaces that
    /// are up differs from the previous reading (never on the first reading). `Err(NoHardware)` when no
    /// hardware interface exists and `Err(NoSensor)` when a table cannot be read.
    pub fn sample(&mut self) -> Sampled<NetworkReading> {
        let table = read_interface_table().ok_or(Reason::NoSensor)?;
        let hardware = hardware_interfaces(&table, &mut self.names, interface_name);
        if hardware.is_empty() {
            // The empty set is recorded, so that the first interface to come back reports a change.
            self.previous_interfaces = Some(Vec::new());
            return Err(Reason::NoHardware);
        }
        let mut up: Vec<InterfaceRow> = hardware.into_iter().filter(|row| row.up).collect();
        up.sort_unstable_by_key(|row| row.index);
        let indexes: Vec<u32> = up.iter().map(|row| row.index).collect();

        let routes = read_route_table().ok_or(Reason::NoSensor)?;
        let primary = default_route_index(&routes);

        let interface_changed =
            interface_set_changed(self.previous_interfaces.as_deref(), &indexes);
        self.previous_interfaces = Some(indexes);

        let connection = match primary {
            Some(index) => self.kind_of_primary(index),
            None => ConnectionKind::Unknown,
        };
        Ok(NetworkReading {
            interfaces: up
                .iter()
                .map(|row| InterfaceCounters {
                    id: u64::from(row.index),
                    rx_bytes: row.in_octets,
                    tx_bytes: row.out_octets,
                })
                .collect(),
            connection,
            connected: primary.is_some(),
            interface_changed,
        })
    }

    /// The kind of the primary interface. SystemConfiguration is asked only when the index differs from the
    /// one kept by the previous call.
    fn kind_of_primary(&mut self, index: u32) -> ConnectionKind {
        if let Some(kind) = cached_kind(self.kind_cache, index) {
            return kind;
        }
        let kind = kind_of_interface(index);
        self.kind_cache = Some((index, kind));
        kind
    }
}

/// One `RTM_IFINFO2` message, reduced to the fields the sampler reads.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct InterfaceRow {
    /// Interface index, as `if_indextoname` and the route messages use it.
    index: u32,
    /// True when `IFF_UP` is set.
    up: bool,
    /// Bytes received since boot.
    in_octets: u64,
    /// Bytes sent since boot.
    out_octets: u64,
}

/// The names of the interfaces, keyed by index and kept between readings, so that `if_indextoname` runs once
/// per index instead of on every reading. An index that is missing from the table is dropped on the next
/// reading, so an index that a different interface later reuses is named again.
#[derive(Debug, Default)]
struct NameCache {
    /// Interface index and its name. A table holds a few dozen rows, so a linear scan is enough.
    names: Vec<(u32, String)>,
}

impl NameCache {
    /// Brings the cache in line with `rows`, the interfaces of the current table. A cached index that `rows`
    /// no longer lists is dropped. An index that is not cached is named with `resolve` and kept. When
    /// `resolve` finds no name, nothing is kept and the index is looked up again on the next reading.
    fn refresh(&mut self, rows: &[InterfaceRow], resolve: impl Fn(u32) -> Option<String>) {
        self.names
            .retain(|(index, _)| rows.iter().any(|row| row.index == *index));
        for row in rows {
            if self.get(row.index).is_some() {
                continue;
            }
            if let Some(name) = resolve(row.index) {
                self.names.push((row.index, name));
            }
        }
    }

    /// The cached name of `index`, borrowed so that comparing it allocates nothing.
    fn get(&self, index: u32) -> Option<&str> {
        self.names
            .iter()
            .find(|(cached, _)| *cached == index)
            .map(|(_, name)| name.as_str())
    }
}

/// Reads a sysctl table in two calls: one for its size, then one for its data. A table that grows between
/// the calls is read again, up to three times. `None` when the sysctl fails.
fn read_sysctl(mib: &mut [c_int]) -> Option<Vec<u8>> {
    let namelen = mib.len() as c_uint;
    for _ in 0..3 {
        let mut size: libc::size_t = 0;
        // SAFETY: `mib` holds `namelen` integers. A null `oldp` asks only for the size, which is written to `size`.
        let sized = unsafe {
            libc::sysctl(
                mib.as_mut_ptr(),
                namelen,
                null_mut(),
                &mut size,
                null_mut(),
                0,
            )
        };
        if sized != 0 {
            return None;
        }
        let mut buffer = vec![0u8; size];
        let mut used = size;
        // SAFETY: `buffer` is `used` bytes long, the most the kernel writes. On return `used` holds the number of
        // bytes written, which is at most that length.
        let read = unsafe {
            libc::sysctl(
                mib.as_mut_ptr(),
                namelen,
                buffer.as_mut_ptr().cast(),
                &mut used,
                null_mut(),
                0,
            )
        };
        if read == 0 {
            buffer.truncate(used);
            return Some(buffer);
        }
        if std::io::Error::last_os_error().raw_os_error() != Some(libc::ENOMEM) {
            return None;
        }
    }
    None
}

/// The interface table (`NET_RT_IFLIST2`).
fn read_interface_table() -> Option<Vec<u8>> {
    read_sysctl(&mut [libc::CTL_NET, libc::PF_ROUTE, 0, 0, libc::NET_RT_IFLIST2, 0])
}

/// The gateway routes (`NET_RT_FLAGS` with `RTF_GATEWAY`). The default route is among them.
fn read_route_table() -> Option<Vec<u8>> {
    read_sysctl(&mut [
        libc::CTL_NET,
        libc::PF_ROUTE,
        0,
        libc::AF_INET,
        libc::NET_RT_FLAGS,
        libc::RTF_GATEWAY,
    ])
}

/// The name of an interface index, or `None` when no interface has it.
fn interface_name(index: u32) -> Option<String> {
    let mut buffer = [0 as c_char; libc::IF_NAMESIZE];
    // SAFETY: `buffer` holds IF_NAMESIZE bytes, the most `if_indextoname` writes including the NUL.
    let name = unsafe { libc::if_indextoname(index, buffer.as_mut_ptr()) };
    if name.is_null() {
        return None;
    }
    // SAFETY: a non-null result is the NUL-terminated name that was written into `buffer`.
    unsafe { CStr::from_ptr(buffer.as_ptr()) }
        .to_str()
        .ok()
        .map(str::to_owned)
}

/// True for the hardware interfaces: `en<n>` (Ethernet, Wi-Fi and Thunderbolt Ethernet) and `pdp_ip<n>`
/// (cellular). Every other name is virtual or is not a connection of the machine itself.
fn is_hardware_interface_name(name: &str) -> bool {
    ["en", "pdp_ip"].iter().any(|prefix| {
        name.strip_prefix(prefix).is_some_and(|digits| {
            !digits.is_empty() && digits.bytes().all(|byte| byte.is_ascii_digit())
        })
    })
}

/// Splits a routing-socket dump into its messages. Each message starts with its own length, and a length
/// that is zero or runs past the end of the buffer ends the walk.
fn route_messages(mut rest: &[u8]) -> impl Iterator<Item = &[u8]> {
    std::iter::from_fn(move || {
        let length = usize::from(read_u16(rest, 0)?);
        if length == 0 || length > rest.len() {
            return None;
        }
        let (message, tail) = rest.split_at(length);
        rest = tail;
        Some(message)
    })
}

/// Reads the hardware interfaces of an `NET_RT_IFLIST2` table, whether they are up or down. The names are
/// brought up to date with every row of the table first, and `resolve` names only the indexes that `names`
/// does not hold. The name decides what is hardware. Messages of other types are skipped.
fn hardware_interfaces(
    table: &[u8],
    names: &mut NameCache,
    resolve: impl Fn(u32) -> Option<String>,
) -> Vec<InterfaceRow> {
    let rows: Vec<InterfaceRow> = route_messages(table)
        .filter_map(parse_interface_row)
        .collect();
    names.refresh(&rows, resolve);
    rows.into_iter()
        .filter(|row| names.get(row.index).is_some_and(is_hardware_interface_name))
        .collect()
}

/// Reads one `RTM_IFINFO2` message. `None` for other message types and for a message shorter than the struct.
fn parse_interface_row(message: &[u8]) -> Option<InterfaceRow> {
    if *message.get(offset_of!(if_msghdr2, ifm_type))? != libc::RTM_IFINFO2 as u8 {
        return None;
    }
    if message.len() < size_of::<if_msghdr2>() {
        return None;
    }
    let index = read_u16(message, offset_of!(if_msghdr2, ifm_index))?;
    let flags = read_u32(message, offset_of!(if_msghdr2, ifm_flags))?;
    let data = offset_of!(if_msghdr2, ifm_data);
    Some(InterfaceRow {
        index: u32::from(index),
        up: (flags & (libc::IFF_UP as u32)) != 0,
        in_octets: read_u64(message, data + offset_of!(if_data64, ifi_ibytes))?,
        out_octets: read_u64(message, data + offset_of!(if_data64, ifi_obytes))?,
    })
}

/// The index of the primary interface: the interface of the first unscoped default route. `None` when the
/// table has no default route.
fn default_route_index(table: &[u8]) -> Option<u32> {
    route_messages(table).find_map(default_route_of)
}

/// The primary interface for the link reading: its index and BSD name, from the first unscoped default
/// route. `Ok(None)` when there is no default route or the interface has no name any more, and
/// `Err(NoSensor)` when the route table cannot be read.
pub(super) fn primary_interface() -> Sampled<Option<(u32, String)>> {
    let routes = read_route_table().ok_or(Reason::NoSensor)?;
    Ok(default_route_index(&routes)
        .and_then(|index| interface_name(index).map(|name| (index, name))))
}

/// The link speed in bits per second that the kernel reports for the interface `index` (`ifi_baudrate` of its
/// `RTM_IFINFO2` message). `Err(NoSensor)` when the interface table cannot be read, `Ok(None)` when the
/// interface is not listed or reports 0 (unknown).
pub(super) fn interface_baudrate(index: u32) -> Sampled<Option<u64>> {
    let table = read_interface_table().ok_or(Reason::NoSensor)?;
    Ok(baudrate_of(&table, index))
}

/// The `ifi_baudrate` of the interface `index` in an `NET_RT_IFLIST2` table. 0 means unknown and gives `None`.
fn baudrate_of(table: &[u8], index: u32) -> Option<u64> {
    let baudrate = route_messages(table).find_map(|message| {
        let row = parse_interface_row(message)?;
        if row.index != index {
            return None;
        }
        let data = offset_of!(if_msghdr2, ifm_data);
        read_u64(message, data + offset_of!(if_data64, ifi_baudrate))
    })?;
    (baudrate != 0).then_some(baudrate)
}

/// The interface index of a route message when it is the unscoped default route (destination 0.0.0.0 with
/// the gateway flag). `None` for every other message.
fn default_route_of(message: &[u8]) -> Option<u32> {
    if *message.get(offset_of!(rt_msghdr, rtm_type))? != libc::RTM_GET as u8 {
        return None;
    }
    let flags = read_u32(message, offset_of!(rt_msghdr, rtm_flags))?;
    if (flags & RTF_GATEWAY) == 0 || (flags & RTF_IFSCOPE) != 0 {
        return None;
    }
    let addrs = read_u32(message, offset_of!(rt_msghdr, rtm_addrs))?;
    if (addrs & RTA_DST) == 0 {
        return None;
    }
    // The destination is the first address after the header: a sockaddr_in, whose sin_family is at byte 1
    // and whose sin_addr is at bytes 4 to 8.
    let destination = message.get(size_of::<rt_msghdr>()..)?;
    let family = *destination.get(1)?;
    let address = destination.get(4..8)?;
    if family != libc::AF_INET as u8 || address.iter().any(|&byte| byte != 0) {
        return None;
    }
    let index = read_u16(message, offset_of!(rt_msghdr, rtm_index))?;
    (index != 0).then_some(u32::from(index))
}

/// Connection kind for a SystemConfiguration interface type. The strings are the values of the
/// `kSCNetworkInterfaceType*` constants: `IEEE80211` (Wi-Fi), `Ethernet` and `WWAN` (cellular).
fn kind_for_interface_type(type_name: &str) -> ConnectionKind {
    match type_name {
        "IEEE80211" => ConnectionKind::Wifi,
        "Ethernet" => ConnectionKind::Ethernet,
        "WWAN" => ConnectionKind::Cellular,
        _ => ConnectionKind::Other,
    }
}

/// The kind kept for `index`, when the cache holds that same index.
fn cached_kind(cache: Option<(u32, ConnectionKind)>, index: u32) -> Option<ConnectionKind> {
    cache.and_then(|(cached, kind)| (cached == index).then_some(kind))
}

/// True when the set of interfaces that are up differs from the previous reading. The first reading has no
/// previous set and reports no change. Both sets are sorted.
fn interface_set_changed(previous: Option<&[u32]>, current: &[u32]) -> bool {
    previous.is_some_and(|previous| previous != current)
}

/// Kind of the interface with `index`: `Unknown` when the index has no name or SystemConfiguration does not
/// list it.
fn kind_of_interface(index: u32) -> ConnectionKind {
    match interface_name(index) {
        Some(name) => system_configuration_kind(&name),
        None => ConnectionKind::Unknown,
    }
}

/// Looks the BSD name up in the SystemConfiguration interface list and maps its type. `Unknown` when no
/// configured interface has that name, and `Other` when the type is absent or not one of the named kinds.
pub(super) fn system_configuration_kind(bsd_name: &str) -> ConnectionKind {
    // SAFETY: SCNetworkInterfaceCopyAll takes no arguments. It returns an array that the caller owns, or null.
    let interfaces = unsafe { SCNetworkInterfaceCopyAll() };
    if interfaces.is_null() {
        return ConnectionKind::Unknown;
    }
    let mut kind = ConnectionKind::Unknown;
    // SAFETY: `interfaces` is a valid array until it is released below.
    let count = unsafe { CFArrayGetCount(interfaces) };
    for position in 0..count {
        // SAFETY: `position` is below the count. The element belongs to the array (Get rule), so it is not released.
        let interface = unsafe { CFArrayGetValueAtIndex(interfaces, position) };
        if interface.is_null() {
            continue;
        }
        // SAFETY: `interface` is a live SCNetworkInterfaceRef from the array. The name belongs to the interface (Get rule).
        let name = cf_string(unsafe { SCNetworkInterfaceGetBSDName(interface) });
        if name.as_deref() != Some(bsd_name) {
            continue;
        }
        // SAFETY: as for the name above; the type string belongs to the interface (Get rule).
        let type_name = cf_string(unsafe { SCNetworkInterfaceGetInterfaceType(interface) });
        kind = type_name.map_or(ConnectionKind::Other, |text| kind_for_interface_type(&text));
        break;
    }
    // SAFETY: the array came from SCNetworkInterfaceCopyAll, which the caller owns, and it is released once here.
    unsafe { CFRelease(interfaces) };
    kind
}

/// Copies a CFString into a Rust string. `None` for null or for a string that does not fit the buffer.
fn cf_string(string: CfRef) -> Option<String> {
    if string.is_null() {
        return None;
    }
    let mut buffer = [0 as c_char; 128];
    // SAFETY: `string` is a live CFString and `buffer` is as long as the size passed to CFStringGetCString.
    let copied = unsafe {
        CFStringGetCString(
            string,
            buffer.as_mut_ptr(),
            buffer.len() as CfIndex,
            K_CF_STRING_ENCODING_UTF8,
        )
    };
    if copied == 0 {
        return None;
    }
    // SAFETY: a successful call NUL-terminates the copied text inside `buffer`.
    unsafe { CStr::from_ptr(buffer.as_ptr()) }
        .to_str()
        .ok()
        .map(str::to_owned)
}

fn read_array<const N: usize>(bytes: &[u8], offset: usize) -> Option<[u8; N]> {
    let end = offset.checked_add(N)?;
    bytes.get(offset..end)?.try_into().ok()
}

fn read_u16(bytes: &[u8], offset: usize) -> Option<u16> {
    read_array(bytes, offset).map(u16::from_ne_bytes)
}

fn read_u32(bytes: &[u8], offset: usize) -> Option<u32> {
    read_array(bytes, offset).map(u32::from_ne_bytes)
}

fn read_u64(bytes: &[u8], offset: usize) -> Option<u64> {
    read_array(bytes, offset).map(u64::from_ne_bytes)
}

type CfRef = *const c_void;
type CfIndex = isize;

/// `kCFStringEncodingUTF8`.
const K_CF_STRING_ENCODING_UTF8: u32 = 0x0800_0100;

#[link(name = "CoreFoundation", kind = "framework")]
#[allow(non_snake_case)]
extern "C" {
    fn CFArrayGetCount(array: CfRef) -> CfIndex;
    fn CFArrayGetValueAtIndex(array: CfRef, index: CfIndex) -> CfRef;
    fn CFStringGetCString(
        string: CfRef,
        buffer: *mut c_char,
        buffer_size: CfIndex,
        encoding: u32,
    ) -> u8;
    fn CFRelease(cf: CfRef);
}

#[link(name = "SystemConfiguration", kind = "framework")]
#[allow(non_snake_case)]
extern "C" {
    fn SCNetworkInterfaceCopyAll() -> CfRef;
    fn SCNetworkInterfaceGetBSDName(interface: CfRef) -> CfRef;
    fn SCNetworkInterfaceGetInterfaceType(interface: CfRef) -> CfRef;
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Writes `bytes` into `message` at `offset`.
    fn put(message: &mut [u8], offset: usize, bytes: &[u8]) {
        message[offset..offset + bytes.len()].copy_from_slice(bytes);
    }

    /// One routing message: a header with the given fields, then a sockaddr_in holding `destination`.
    fn route_message(
        kind: u8,
        index: u16,
        flags: u32,
        addrs: u32,
        destination: [u8; 4],
    ) -> Vec<u8> {
        let header = size_of::<rt_msghdr>();
        let mut message = vec![0u8; header + 16];
        let length = message.len() as u16;
        put(&mut message, 0, &length.to_ne_bytes());
        message[2] = 5;
        message[offset_of!(rt_msghdr, rtm_type)] = kind;
        put(
            &mut message,
            offset_of!(rt_msghdr, rtm_index),
            &index.to_ne_bytes(),
        );
        put(
            &mut message,
            offset_of!(rt_msghdr, rtm_flags),
            &flags.to_ne_bytes(),
        );
        put(
            &mut message,
            offset_of!(rt_msghdr, rtm_addrs),
            &addrs.to_ne_bytes(),
        );
        message[header] = 16;
        message[header + 1] = libc::AF_INET as u8;
        put(&mut message, header + 4, &destination);
        message
    }

    /// One `RTM_IFINFO2` message with the given index, flags and 64-bit octet counters.
    fn interface_message(
        kind: u8,
        index: u16,
        flags: u32,
        in_octets: u64,
        out_octets: u64,
    ) -> Vec<u8> {
        let mut message = vec![0u8; size_of::<if_msghdr2>()];
        let length = message.len() as u16;
        put(&mut message, 0, &length.to_ne_bytes());
        message[2] = 5;
        message[offset_of!(if_msghdr2, ifm_type)] = kind;
        put(
            &mut message,
            offset_of!(if_msghdr2, ifm_index),
            &index.to_ne_bytes(),
        );
        put(
            &mut message,
            offset_of!(if_msghdr2, ifm_flags),
            &flags.to_ne_bytes(),
        );
        let data = offset_of!(if_msghdr2, ifm_data);
        put(
            &mut message,
            data + offset_of!(if_data64, ifi_ibytes),
            &in_octets.to_ne_bytes(),
        );
        put(
            &mut message,
            data + offset_of!(if_data64, ifi_obytes),
            &out_octets.to_ne_bytes(),
        );
        message
    }

    const DEFAULT: [u8; 4] = [0, 0, 0, 0];

    #[test]
    fn default_route_names_the_index_of_the_unscoped_gateway_route() {
        let dump = route_message(libc::RTM_GET as u8, 7, RTF_GATEWAY, RTA_DST, DEFAULT);
        assert_eq!(default_route_index(&dump), Some(7));
    }

    #[test]
    fn scoped_and_non_default_routes_are_not_the_default_route() {
        let scoped = route_message(
            libc::RTM_GET as u8,
            8,
            RTF_GATEWAY | RTF_IFSCOPE,
            RTA_DST,
            DEFAULT,
        );
        assert_eq!(default_route_index(&scoped), None);

        let not_gateway = route_message(libc::RTM_GET as u8, 9, 0, RTA_DST, DEFAULT);
        assert_eq!(default_route_index(&not_gateway), None);

        let subnet = route_message(libc::RTM_GET as u8, 10, RTF_GATEWAY, RTA_DST, [10, 0, 0, 0]);
        assert_eq!(default_route_index(&subnet), None);

        let no_destination = route_message(libc::RTM_GET as u8, 11, RTF_GATEWAY, 0, DEFAULT);
        assert_eq!(default_route_index(&no_destination), None);
    }

    #[test]
    fn route_dump_skips_other_messages_and_ends_at_a_truncated_one() {
        let mut dump = route_message(0x01, 3, RTF_GATEWAY, RTA_DST, DEFAULT);
        dump.extend(route_message(
            libc::RTM_GET as u8,
            9,
            RTF_GATEWAY,
            RTA_DST,
            DEFAULT,
        ));
        assert_eq!(default_route_index(&dump), Some(9));

        // A message whose length runs past the buffer ends the walk; nothing after it is read.
        let mut truncated = route_message(libc::RTM_GET as u8, 4, RTF_GATEWAY, RTA_DST, DEFAULT);
        truncated.truncate(size_of::<rt_msghdr>() + 6);
        assert_eq!(default_route_index(&truncated), None);
    }

    #[test]
    fn empty_or_zero_length_dumps_have_no_default_route() {
        assert_eq!(default_route_index(&[]), None);
        assert_eq!(default_route_index(&[0xff, 0x00, 0x05]), None);
        assert_eq!(default_route_index(&[0, 0, 5, 4]), None);
    }

    #[test]
    fn interface_rows_read_index_flags_and_64_bit_counters() {
        let in_octets = (1u64 << 40) + 7;
        let out_octets = (1u64 << 33) + 9;
        let table = interface_message(
            libc::RTM_IFINFO2 as u8,
            5,
            libc::IFF_UP as u32,
            in_octets,
            out_octets,
        );
        let rows = hardware_interfaces(&table, &mut NameCache::default(), |_| {
            Some("en0".to_owned())
        });
        assert_eq!(
            rows,
            [InterfaceRow {
                index: 5,
                up: true,
                in_octets,
                out_octets,
            }]
        );
    }

    #[test]
    fn baudrate_is_read_for_the_matching_interface_and_zero_is_unknown() {
        let mut table = interface_message(libc::RTM_IFINFO2 as u8, 4, libc::IFF_UP as u32, 1, 2);
        let mut second = interface_message(libc::RTM_IFINFO2 as u8, 5, libc::IFF_UP as u32, 3, 4);
        let data = offset_of!(if_msghdr2, ifm_data);
        put(
            &mut second,
            data + offset_of!(if_data64, ifi_baudrate),
            &1_000_000_000u64.to_ne_bytes(),
        );
        table.extend(second);
        assert_eq!(baudrate_of(&table, 5), Some(1_000_000_000));
        assert_eq!(baudrate_of(&table, 4), None, "0 is unknown");
        assert_eq!(baudrate_of(&table, 9), None, "not listed");
        assert_eq!(baudrate_of(&[], 5), None);
    }

    #[test]
    fn messages_of_other_types_are_skipped() {
        let mut table = interface_message(0x0c, 2, libc::IFF_UP as u32, 1, 2);
        table.extend(interface_message(libc::RTM_IFINFO2 as u8, 5, 0, 3, 4));
        let rows = hardware_interfaces(&table, &mut NameCache::default(), |_| {
            Some("en0".to_owned())
        });
        assert_eq!(rows.iter().map(|row| row.index).collect::<Vec<_>>(), [5]);
        assert!(!rows[0].up);
    }

    #[test]
    fn hardware_filter_keeps_en_and_pdp_ip_names_whatever_their_state() {
        let mut table = Vec::new();
        table.extend(interface_message(
            libc::RTM_IFINFO2 as u8,
            1,
            libc::IFF_UP as u32,
            0,
            0,
        ));
        table.extend(interface_message(
            libc::RTM_IFINFO2 as u8,
            5,
            libc::IFF_UP as u32,
            0,
            0,
        ));
        table.extend(interface_message(libc::RTM_IFINFO2 as u8, 6, 0, 0, 0));
        table.extend(interface_message(
            libc::RTM_IFINFO2 as u8,
            7,
            libc::IFF_UP as u32,
            0,
            0,
        ));
        table.extend(interface_message(
            libc::RTM_IFINFO2 as u8,
            8,
            libc::IFF_UP as u32,
            0,
            0,
        ));
        let names: [(u32, &str); 5] = [
            (1, "lo0"),
            (5, "en0"),
            (6, "en1"),
            (7, "utun0"),
            (8, "pdp_ip0"),
        ];
        let name_of = |index: u32| {
            names
                .iter()
                .find(|(known, _)| *known == index)
                .map(|(_, name)| (*name).to_owned())
        };
        let kept: Vec<u32> = hardware_interfaces(&table, &mut NameCache::default(), name_of)
            .iter()
            .map(|row| row.index)
            .collect();
        assert_eq!(kept, [5, 6, 8]);
    }

    #[test]
    fn interface_names_are_hardware_only_with_digits_after_the_prefix() {
        for name in ["en0", "en12", "pdp_ip0", "pdp_ip3"] {
            assert!(is_hardware_interface_name(name), "{name} is hardware");
        }
        for name in [
            "en", "enx", "pdp_ip", "lo0", "utun3", "awdl0", "llw0", "ap1", "gif0", "stf0", "anpi0",
            "bridge0", "",
        ] {
            assert!(!is_hardware_interface_name(name), "{name} is not hardware");
        }
    }

    #[test]
    fn interface_type_maps_to_connection_kind() {
        assert_eq!(kind_for_interface_type("IEEE80211"), ConnectionKind::Wifi);
        assert_eq!(
            kind_for_interface_type("Ethernet"),
            ConnectionKind::Ethernet
        );
        assert_eq!(kind_for_interface_type("WWAN"), ConnectionKind::Cellular);
        assert_eq!(kind_for_interface_type("Bridge"), ConnectionKind::Other);
        assert_eq!(kind_for_interface_type(""), ConnectionKind::Other);
    }

    #[test]
    fn cached_kind_applies_only_to_the_same_index() {
        assert_eq!(cached_kind(None, 5), None);
        let cache = Some((5, ConnectionKind::Wifi));
        assert_eq!(cached_kind(cache, 5), Some(ConnectionKind::Wifi));
        assert_eq!(cached_kind(cache, 6), None);
    }

    #[test]
    fn interface_change_is_reported_once_the_set_differs() {
        assert!(
            !interface_set_changed(None, &[5]),
            "the first reading has no change"
        );
        assert!(!interface_set_changed(Some(&[5]), &[5]));
        assert!(interface_set_changed(Some(&[5]), &[5, 6]));
        assert!(interface_set_changed(Some(&[5, 6]), &[5]));
        assert!(
            interface_set_changed(Some(&[]), &[5]),
            "an interface coming back is a change"
        );
    }

    /// A table row for `index`. The name cache reads only the index.
    fn row(index: u32) -> InterfaceRow {
        InterfaceRow {
            index,
            up: true,
            in_octets: 0,
            out_octets: 0,
        }
    }

    #[test]
    fn name_cache_looks_up_only_the_indexes_it_does_not_hold() {
        let lookups = std::cell::RefCell::new(Vec::new());
        let resolve = |index: u32| {
            lookups.borrow_mut().push(index);
            Some(format!("en{index}"))
        };
        let mut names = NameCache::default();

        // Misses: both indexes are new, so both are looked up.
        names.refresh(&[row(5), row(6)], resolve);
        assert_eq!(names.get(5), Some("en5"));
        assert_eq!(names.get(6), Some("en6"));
        assert_eq!(*lookups.borrow(), [5, 6]);

        // Hits: the same table again looks up nothing.
        names.refresh(&[row(5), row(6)], resolve);
        assert_eq!(
            *lookups.borrow(),
            [5, 6],
            "cached indexes are not looked up"
        );
        assert_eq!(names.get(5), Some("en5"));
    }

    #[test]
    fn name_cache_drops_the_indexes_that_left_the_table() {
        let mut names = NameCache::default();
        names.refresh(&[row(5), row(6)], |index| Some(format!("en{index}")));

        names.refresh(&[row(5)], |index| Some(format!("en{index}")));

        assert_eq!(names.get(6), None, "index 6 left the table");
        assert_eq!(names.get(5), Some("en5"), "index 5 stayed in the table");
    }

    #[test]
    fn name_cache_names_a_reused_index_again_after_it_disappeared() {
        let mut names = NameCache::default();
        names.refresh(&[row(7)], |_| Some("en1".to_owned()));
        assert_eq!(names.get(7), Some("en1"));

        // Index 7 is absent for one reading, so it is dropped.
        names.refresh(&[], |_| Some("en1".to_owned()));
        assert_eq!(names.get(7), None);

        // The same index now belongs to another interface, and that name is the one kept.
        names.refresh(&[row(7)], |_| Some("utun3".to_owned()));
        assert_eq!(names.get(7), Some("utun3"));
    }

    #[test]
    fn name_cache_keeps_nothing_for_an_index_without_a_name() {
        let mut names = NameCache::default();
        names.refresh(&[row(9)], |_| None);
        assert_eq!(names.get(9), None);

        // The index is looked up again on the next reading, and its name is kept once it has one.
        names.refresh(&[row(9)], |_| Some("en9".to_owned()));
        assert_eq!(names.get(9), Some("en9"));
    }

    /// The 32-bit octet counters of every interface that `getifaddrs` lists, by name. They are an
    /// independent source for the 64-bit counters of the interface table.
    fn legacy_octets() -> Vec<(String, u32, u32)> {
        let mut list: *mut libc::ifaddrs = null_mut();
        // SAFETY: on success getifaddrs allocates the list, which freeifaddrs releases below.
        if unsafe { libc::getifaddrs(&mut list) } != 0 {
            return Vec::new();
        }
        let mut found = Vec::new();
        let mut cursor = list;
        while !cursor.is_null() {
            // SAFETY: `cursor` walks the list from getifaddrs, which stays allocated until freeifaddrs.
            let entry = unsafe { &*cursor };
            // SAFETY: an address-family entry has a valid sockaddr and an `if_data` block, which lives as
            // long as the list.
            unsafe {
                if !entry.ifa_addr.is_null()
                    && i32::from((*entry.ifa_addr).sa_family) == libc::AF_LINK
                    && !entry.ifa_data.is_null()
                {
                    let name = CStr::from_ptr(entry.ifa_name)
                        .to_string_lossy()
                        .into_owned();
                    let data = &*entry.ifa_data.cast::<libc::if_data>();
                    found.push((name, data.ifi_ibytes, data.ifi_obytes));
                }
            }
            cursor = entry.ifa_next;
        }
        // SAFETY: the list came from getifaddrs and is freed once here.
        unsafe { libc::freeifaddrs(list) };
        found
    }

    #[test]
    fn kernel_messages_carry_the_counters_at_the_offsets_libc_declares() {
        // The legacy counters are read first, so the table read below is not older than they are.
        let legacy = legacy_octets();
        let table = read_interface_table().expect("the interface table can be read");
        let data = offset_of!(if_msghdr2, ifm_data);
        let in_offset = data + offset_of!(if_data64, ifi_ibytes);
        let out_offset = data + offset_of!(if_data64, ifi_obytes);
        let mut checked = 0;
        for message in route_messages(&table) {
            if message[offset_of!(if_msghdr2, ifm_type)] != libc::RTM_IFINFO2 as u8 {
                continue;
            }
            // The kernel may write more than libc's struct (newer fields come after the leading ones), so
            // the message is at least as long as the struct and the leading fields keep their offsets.
            let length = usize::from(read_u16(message, 0).expect("the length is present"));
            assert!(
                length >= size_of::<if_msghdr2>(),
                "message of {length} bytes"
            );
            assert_eq!(message.len(), length);

            let index = read_u16(message, offset_of!(if_msghdr2, ifm_index)).expect("index");
            let Some(name) = interface_name(u32::from(index)) else {
                continue;
            };
            let Some((_, legacy_in, legacy_out)) =
                legacy.iter().find(|(known, _, _)| *known == name)
            else {
                continue;
            };
            // The 32-bit counter is the low half of the 64-bit one, so the difference is small and
            // non-negative (modulo 2^32). A wrong offset gives an unrelated value.
            let in_low = read_u64(message, in_offset).expect("ibytes") as u32;
            let out_low = read_u64(message, out_offset).expect("obytes") as u32;
            assert!(
                in_low.wrapping_sub(*legacy_in) < 1 << 30,
                "ifi_ibytes of {name}"
            );
            assert!(
                out_low.wrapping_sub(*legacy_out) < 1 << 30,
                "ifi_obytes of {name}"
            );
            checked += 1;
        }
        assert!(checked > 0, "at least one interface was compared");
        assert_eq!(offset_of!(if_msghdr2, ifm_flags), 8);
        assert_eq!(offset_of!(if_msghdr2, ifm_index), 12);
        assert_eq!(offset_of!(rt_msghdr, rtm_index), 4);
        assert_eq!(offset_of!(rt_msghdr, rtm_flags), 8);
        assert_eq!(offset_of!(rt_msghdr, rtm_addrs), 12);
    }

    #[test]
    fn default_route_index_names_an_interface_of_the_table() {
        let routes = read_route_table().expect("the route table can be read");
        // A machine without a default route has nothing to check.
        if let Some(index) = default_route_index(&routes) {
            assert!(
                interface_name(index).is_some(),
                "route index {index} has no name"
            );
        }
    }

    #[test]
    fn smoke_sample_reads_real_interfaces_and_counters_that_never_decrease() {
        let mut sampler = NetworkSampler::new();
        assert_eq!(sampler.probe(), Ok(()), "this Mac has a hardware interface");

        let first = sampler
            .sample()
            .expect("sample succeeds where probe succeeds");
        assert!(!first.interfaces.is_empty(), "at least one interface is up");
        assert!(
            !first.interface_changed,
            "the first reading reports no change"
        );

        let second = sampler.sample().expect("the second sample succeeds");
        for before in &first.interfaces {
            if let Some(after) = second
                .interfaces
                .iter()
                .find(|counters| counters.id == before.id)
            {
                assert!(
                    after.rx_bytes >= before.rx_bytes,
                    "rx of interface {} decreased",
                    before.id
                );
                assert!(
                    after.tx_bytes >= before.tx_bytes,
                    "tx of interface {} decreased",
                    before.id
                );
            }
        }
    }
}
