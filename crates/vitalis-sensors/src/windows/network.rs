//! Network counters and the connection kind, read through the IP Helper API (architecture Decision 13).
//!
//! `GetIfTable2` gives the octet counters of every interface. Only hardware interfaces are kept: the
//! `HardwareInterface` flag, minus loopback, PPP, tunnel and other virtual types, so loopback, VPN and
//! virtual switch traffic is not counted twice (spec FR-006, Q12). `GetBestRoute2` names the interface
//! of the route to 8.8.8.8, which gives the connection kind; it is a table lookup and sends no packet.
//! `NotifyIpInterfaceChange` sets a flag when an interface appears, disappears or changes, so the route
//! is looked up again only on the first reading and after such a change.

use std::ffi::c_void;
use std::mem::offset_of;
use std::ptr::{null, null_mut};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;

use windows_sys::Win32::Foundation::HANDLE;
use windows_sys::Win32::NetworkManagement::IpHelper::{
    CancelMibChangeNotify2, FreeMibTable, GetBestRoute2, GetIfTable2, NotifyIpInterfaceChange,
    IF_TYPE_ETHERNET_CSMACD, IF_TYPE_IEEE80211, IF_TYPE_PPP, IF_TYPE_PROP_VIRTUAL,
    IF_TYPE_SOFTWARE_LOOPBACK, IF_TYPE_TUNNEL, IF_TYPE_WWANPP, IF_TYPE_WWANPP2, MIB_IF_ROW2,
    MIB_IF_TABLE2, MIB_IPFORWARD_ROW2, MIB_IPINTERFACE_ROW, MIB_NOTIFICATION_TYPE,
};
use windows_sys::Win32::NetworkManagement::Ndis::IfOperStatusUp;
use windows_sys::Win32::Networking::WinSock::{AF_INET, AF_UNSPEC, SOCKADDR_INET};

use crate::{ConnectionKind, InterfaceCounters, NetworkReading, Reason, Sampled};

/// One interface row, reduced to the fields the sampler uses. It is plain data, so the pure helpers
/// and their tests need no Windows types.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct RawInterface {
    /// Interface LUID, which stays the same while the interface exists.
    luid: u64,
    /// IANA interface type (`Type` of `MIB_IF_ROW2`).
    if_type: u32,
    /// The `HardwareInterface` bit of `InterfaceAndOperStatusFlags`.
    hardware: bool,
    /// True when `OperStatus` is `IfOperStatusUp`.
    up: bool,
    /// Bytes received since boot.
    in_octets: u64,
    /// Bytes sent since boot.
    out_octets: u64,
}

/// Network counters and the connection kind. Keep one sampler on the tick thread: it owns the
/// interface-change registration, which is cancelled when the sampler is dropped.
pub struct NetworkSampler {
    /// Set by the interface-change callback; read and cleared by `sample`.
    changed: Arc<AtomicBool>,
    /// The registration, kept only so that Drop cancels it. `None` when registration failed; then no
    /// interface change is ever reported.
    _notification: Option<InterfaceNotification>,
    /// Kind of the default route's interface as of the last lookup.
    kind: Option<ConnectionKind>,
}

impl Default for NetworkSampler {
    fn default() -> Self {
        Self::new()
    }
}

impl NetworkSampler {
    /// Registers the interface-change notification. A failed registration is not an error: the
    /// sampler then never reports an interface change, and it looks the connection kind up only once.
    pub fn new() -> NetworkSampler {
        let changed = Arc::new(AtomicBool::new(false));
        let notification = InterfaceNotification::register(&changed);
        NetworkSampler {
            changed,
            _notification: notification,
            kind: None,
        }
    }

    /// Reports whether the machine has a hardware interface: `Err(NoHardware)` when it has none, and
    /// `Err(Offline)` when the interface table cannot be read.
    pub fn probe(&mut self) -> Sampled<()> {
        let rows = read_table().map_err(|_| Reason::Offline)?;
        if physical_counters(&rows).is_empty() {
            Err(Reason::NoHardware)
        } else {
            Ok(())
        }
    }

    /// Reads the counters of the hardware interfaces and the connection state. `Err(NoHardware)` when
    /// no hardware interface exists, and `Err(Offline)` when the interface table cannot be read.
    pub fn sample(&mut self) -> Sampled<NetworkReading> {
        let rows = read_table().map_err(|_| Reason::Offline)?;
        let interfaces = physical_counters(&rows);
        if interfaces.is_empty() {
            return Err(Reason::NoHardware);
        }
        // Swapped after the table read, so a failed read leaves the flag set for the next call.
        let interface_changed = take_change(&self.changed);
        if kind_needs_lookup(self.kind, interface_changed) {
            self.kind = Some(route_kind(&rows, default_route_luid()));
        }
        Ok(NetworkReading {
            interfaces,
            connection: self.kind.unwrap_or(ConnectionKind::Unknown),
            connected: any_physical_up(&rows),
            interface_changed,
        })
    }
}

/// A registered interface-change notification. Dropping it cancels the registration.
struct InterfaceNotification {
    handle: HANDLE,
    /// Keeps the flag that the callback writes alive until the registration is cancelled.
    _flag: Arc<AtomicBool>,
}

impl InterfaceNotification {
    /// Registers the callback for all families. Returns `None` when the registration fails.
    fn register(flag: &Arc<AtomicBool>) -> Option<InterfaceNotification> {
        let mut handle: HANDLE = null_mut();
        let context: *const c_void = Arc::as_ptr(flag).cast();
        // SAFETY: `context` points into the Arc that the returned value clones, so it stays valid until
        // the registration is cancelled in Drop. `handle` is a valid out-parameter. `initialnotification`
        // is false, so no callback is made for the interfaces that already exist.
        let status = unsafe {
            NotifyIpInterfaceChange(
                AF_UNSPEC,
                Some(on_interface_change),
                context,
                false,
                &mut handle,
            )
        };
        if status != 0 || handle.is_null() {
            return None;
        }
        Some(InterfaceNotification {
            handle,
            _flag: Arc::clone(flag),
        })
    }
}

impl Drop for InterfaceNotification {
    fn drop(&mut self) {
        // SAFETY: the handle came from NotifyIpInterfaceChange and is cancelled only here.
        unsafe { CancelMibChangeNotify2(self.handle) };
    }
}

// SAFETY: the handle is an opaque registration token that the IP Helper API accepts from any thread, and
// the callback touches only an AtomicBool, which is shareable. The sampler can therefore move to the
// thread that ticks it.
unsafe impl Send for InterfaceNotification {}

/// Runs on a system thread whenever an IP interface changes. It only sets the flag: no allocation,
/// no blocking and no panic.
unsafe extern "system" fn on_interface_change(
    context: *const c_void,
    _row: *const MIB_IPINTERFACE_ROW,
    _kind: MIB_NOTIFICATION_TYPE,
) {
    if context.is_null() {
        return;
    }
    // SAFETY: `context` is the pointer that `InterfaceNotification::register` passed, and the
    // registration keeps the Arc it points into alive until the handle is cancelled.
    let flag = unsafe { &*context.cast::<AtomicBool>() };
    flag.store(true, Ordering::Release);
}

/// Copies the interface table into plain rows. A failed call returns its Win32 error code.
fn read_table() -> Result<Vec<RawInterface>, u32> {
    let mut table: *mut MIB_IF_TABLE2 = null_mut();
    // SAFETY: on success GetIfTable2 allocates the table, which FreeMibTable releases below.
    let status = unsafe { GetIfTable2(&mut table) };
    if status != 0 {
        return Err(status);
    }
    // SAFETY: on success `table` holds NumEntries rows that start at the Table member. Each row is copied
    // out before the table is freed, and the reads are unaligned because the row layout does not promise
    // alignment beyond the allocation.
    let rows: Vec<RawInterface> = unsafe {
        let count = (*table).NumEntries as usize;
        let first = table
            .cast::<u8>()
            .add(offset_of!(MIB_IF_TABLE2, Table))
            .cast::<MIB_IF_ROW2>();
        (0..count)
            .map(|index| raw_from_row(&first.add(index).read_unaligned()))
            .collect()
    };
    // SAFETY: the table came from GetIfTable2 and is freed exactly once.
    unsafe { FreeMibTable(table.cast()) };
    Ok(rows)
}

/// Reduces one table row to the fields the sampler uses.
fn raw_from_row(row: &MIB_IF_ROW2) -> RawInterface {
    // SAFETY: `Value` is the 8-byte member of the NET_LUID union, and every bit pattern is a valid u64.
    let luid = unsafe { row.InterfaceLuid.Value };
    RawInterface {
        luid,
        if_type: row.Type,
        // Bit 0 of the flags is HardwareInterface (netioapi.h).
        hardware: (row.InterfaceAndOperStatusFlags._bitfield & 0x01) != 0,
        up: row.OperStatus == IfOperStatusUp,
        in_octets: row.InOctets,
        out_octets: row.OutOctets,
    }
}

/// LUID of the interface of the route to 8.8.8.8, or `None` when there is no route. GetBestRoute2 is a
/// table lookup and sends no packet.
pub(super) fn default_route_luid() -> Option<u64> {
    // SAFETY: an all-zero SOCKADDR_INET is valid; its IPv4 member is set below before the call reads it.
    let mut destination: SOCKADDR_INET = unsafe { std::mem::zeroed() };
    destination.Ipv4.sin_family = AF_INET;
    // 8.8.8.8 has four equal bytes, so the byte order of the native-endian conversion does not matter.
    destination.Ipv4.sin_addr.S_un.S_addr = u32::from_ne_bytes([8, 8, 8, 8]);
    // SAFETY: an all-zero MIB_IPFORWARD_ROW2 is valid; the call fills it on success.
    let mut route: MIB_IPFORWARD_ROW2 = unsafe { std::mem::zeroed() };
    // SAFETY: an all-zero SOCKADDR_INET is valid; the call fills it on success.
    let mut source: SOCKADDR_INET = unsafe { std::mem::zeroed() };
    // SAFETY: the destination and the out-parameters are valid for the call. Null means "any" for the
    // interface and the source address, and zero means the default sort options.
    let status =
        unsafe { GetBestRoute2(null(), 0, null(), &destination, 0, &mut route, &mut source) };
    if status != 0 {
        return None;
    }
    // SAFETY: the call succeeded and filled `route`; `Value` is a plain u64 member of the LUID union.
    Some(unsafe { route.InterfaceLuid.Value })
}

/// True for the interfaces that carry the machine's own traffic: a hardware adapter that is not loopback,
/// PPP (dial-up and VPN links), a tunnel or another virtual interface.
fn is_physical(row: &RawInterface) -> bool {
    row.hardware
        && !matches!(
            row.if_type,
            IF_TYPE_SOFTWARE_LOOPBACK | IF_TYPE_PPP | IF_TYPE_TUNNEL | IF_TYPE_PROP_VIRTUAL
        )
}

/// Counters of the physical interfaces in table order. The id is the interface LUID.
fn physical_counters(rows: &[RawInterface]) -> Vec<InterfaceCounters> {
    rows.iter()
        .filter(|row| is_physical(row))
        .map(|row| InterfaceCounters {
            id: row.luid,
            rx_bytes: row.in_octets,
            tx_bytes: row.out_octets,
        })
        .collect()
}

/// True when at least one physical interface is up.
fn any_physical_up(rows: &[RawInterface]) -> bool {
    rows.iter().any(|row| row.up && is_physical(row))
}

/// Connection kind for an IANA interface type: Ethernet, Wi-Fi, cellular (WWAN) or other.
fn kind_for_type(if_type: u32) -> ConnectionKind {
    match if_type {
        IF_TYPE_ETHERNET_CSMACD => ConnectionKind::Ethernet,
        IF_TYPE_IEEE80211 => ConnectionKind::Wifi,
        IF_TYPE_WWANPP | IF_TYPE_WWANPP2 => ConnectionKind::Cellular,
        _ => ConnectionKind::Other,
    }
}

/// Connection kind of the interface the default route uses. `Unknown` when there is no route or the
/// route's interface is not in the table.
fn route_kind(rows: &[RawInterface], route_luid: Option<u64>) -> ConnectionKind {
    let Some(luid) = route_luid else {
        return ConnectionKind::Unknown;
    };
    rows.iter()
        .find(|row| row.luid == luid)
        .map_or(ConnectionKind::Unknown, |row| kind_for_type(row.if_type))
}

/// The connection kind is looked up on the first reading and whenever the change flag was set.
fn kind_needs_lookup(cached: Option<ConnectionKind>, changed: bool) -> bool {
    cached.is_none() || changed
}

/// Returns the change flag and clears it, so each change is reported once.
fn take_change(flag: &AtomicBool) -> bool {
    flag.swap(false, Ordering::AcqRel)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A row whose receive and send counts differ, so a swapped pair fails a test.
    fn row(luid: u64, if_type: u32, hardware: bool, up: bool) -> RawInterface {
        RawInterface {
            luid,
            if_type,
            hardware,
            up,
            in_octets: luid * 10,
            out_octets: luid * 100,
        }
    }

    #[test]
    fn physical_filter_keeps_hardware_adapters_and_drops_virtual_types() {
        let rows = [
            row(1, IF_TYPE_ETHERNET_CSMACD, true, true),
            row(2, IF_TYPE_SOFTWARE_LOOPBACK, true, true),
            row(3, IF_TYPE_TUNNEL, false, true),
            row(4, IF_TYPE_ETHERNET_CSMACD, false, true),
            row(5, IF_TYPE_PPP, true, true),
            row(6, IF_TYPE_PROP_VIRTUAL, true, true),
            row(7, IF_TYPE_IEEE80211, true, false),
        ];
        let kept: Vec<u64> = physical_counters(&rows)
            .iter()
            .map(|counters| counters.id)
            .collect();
        assert_eq!(kept, [1, 7]);
    }

    #[test]
    fn without_a_hardware_adapter_there_are_no_counters_and_no_connection() {
        let rows = [row(3, IF_TYPE_TUNNEL, false, true)];
        assert!(physical_counters(&rows).is_empty());
        assert!(!any_physical_up(&rows));
    }

    #[test]
    fn counters_are_keyed_by_luid_and_map_in_octets_to_rx_and_out_octets_to_tx() {
        let rows = [RawInterface {
            luid: 0x1234,
            if_type: IF_TYPE_ETHERNET_CSMACD,
            hardware: true,
            up: true,
            in_octets: 700,
            out_octets: 300,
        }];
        assert_eq!(
            physical_counters(&rows),
            [InterfaceCounters {
                id: 0x1234,
                rx_bytes: 700,
                tx_bytes: 300,
            }]
        );
    }

    #[test]
    fn connected_needs_an_up_hardware_interface() {
        assert!(!any_physical_up(&[row(
            1,
            IF_TYPE_ETHERNET_CSMACD,
            true,
            false
        )]));
        assert!(!any_physical_up(&[row(2, IF_TYPE_TUNNEL, false, true)]));
        assert!(any_physical_up(&[
            row(1, IF_TYPE_ETHERNET_CSMACD, true, false),
            row(3, IF_TYPE_IEEE80211, true, true),
        ]));
    }

    #[test]
    fn interface_type_maps_to_connection_kind() {
        assert_eq!(
            kind_for_type(IF_TYPE_ETHERNET_CSMACD),
            ConnectionKind::Ethernet
        );
        assert_eq!(kind_for_type(IF_TYPE_IEEE80211), ConnectionKind::Wifi);
        assert_eq!(kind_for_type(IF_TYPE_WWANPP), ConnectionKind::Cellular);
        assert_eq!(kind_for_type(IF_TYPE_WWANPP2), ConnectionKind::Cellular);
        assert_eq!(kind_for_type(IF_TYPE_TUNNEL), ConnectionKind::Other);
        assert_eq!(kind_for_type(IF_TYPE_PPP), ConnectionKind::Other);
        assert_eq!(kind_for_type(0), ConnectionKind::Other);
    }

    #[test]
    fn route_kind_follows_the_route_interface_and_is_unknown_without_one() {
        let rows = [
            row(1, IF_TYPE_ETHERNET_CSMACD, true, true),
            row(2, IF_TYPE_IEEE80211, true, true),
        ];
        assert_eq!(route_kind(&rows, None), ConnectionKind::Unknown);
        assert_eq!(route_kind(&rows, Some(99)), ConnectionKind::Unknown);
        assert_eq!(route_kind(&rows, Some(1)), ConnectionKind::Ethernet);
        assert_eq!(route_kind(&rows, Some(2)), ConnectionKind::Wifi);
    }

    #[test]
    fn connection_kind_is_looked_up_on_first_reading_and_after_a_change_only() {
        assert!(kind_needs_lookup(None, false));
        assert!(kind_needs_lookup(None, true));
        assert!(!kind_needs_lookup(Some(ConnectionKind::Wifi), false));
        assert!(kind_needs_lookup(Some(ConnectionKind::Wifi), true));
    }

    #[test]
    fn change_flag_is_taken_once_per_change() {
        let flag = AtomicBool::new(false);
        assert!(!take_change(&flag), "no notification has arrived yet");

        // The callback stores true with Release ordering.
        flag.store(true, Ordering::Release);
        assert!(take_change(&flag));
        assert!(!take_change(&flag), "the first take clears the flag");

        flag.store(true, Ordering::Release);
        flag.store(true, Ordering::Release);
        assert!(
            take_change(&flag),
            "two notifications between reads are one change"
        );
        assert!(!take_change(&flag));
    }

    #[test]
    #[ignore = "needs a physical network interface; run with --ignored"]
    fn live_sample_reports_interfaces_and_counters_never_decrease() {
        let mut sampler = NetworkSampler::new();
        assert_eq!(sampler.probe(), Ok(()));
        let first = sampler
            .sample()
            .expect("sample() should succeed on this machine");
        assert!(
            !first.interfaces.is_empty(),
            "no hardware interface was reported"
        );

        let second = sampler
            .sample()
            .expect("the second sample() should succeed");
        for before in &first.interfaces {
            let after = second
                .interfaces
                .iter()
                .find(|counters| counters.id == before.id);
            if let Some(after) = after {
                assert!(
                    after.rx_bytes >= before.rx_bytes,
                    "rx of interface {:#x} decreased",
                    before.id
                );
                assert!(
                    after.tx_bytes >= before.tx_bytes,
                    "tx of interface {:#x} decreased",
                    before.id
                );
            }
        }
    }
}
