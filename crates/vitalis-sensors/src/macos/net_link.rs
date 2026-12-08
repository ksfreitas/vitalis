//! The link of the active network interface for the Network panel (`NET_LINK`, panel only).
//!
//! The interface is the primary one of the default route, found with the lookup of `network.rs`. Its kind
//! comes from SystemConfiguration, the same mapping the connection kind uses, and is kept for as long as the
//! interface stays the same. For an Ethernet interface the link speed is the `ifi_baudrate` of its
//! `if_msghdr2` row (0 is unknown). For a Wi-Fi interface CoreWLAN, a public framework, gives the active PHY
//! mode, the channel number and the channel band. Every call reads local state: nothing starts a Wi-Fi scan
//! and nothing is sent to the network.
//!
//! CoreWLAN is reached through the Objective-C runtime, declared by hand. Each reading runs inside its own
//! autorelease pool, owns no object and keeps none: the shared client is a singleton that is fetched again
//! on every reading. The SSID and the BSSID are never asked for, so the reading needs no Location permission.

use std::ffi::{c_char, c_void, CString};

use super::network::{interface_baudrate, primary_interface, system_configuration_kind};
use crate::{ConnectionKind, NetLink, Reason, Sampled, WifiBand, WifiStandard};

/// `CWPHYMode`: the PHY mode of the active association (`CoreWLANTypes.h`). `None` is 0.
const PHY_MODE_NONE: isize = 0;
const PHY_MODE_11N: isize = 4;
const PHY_MODE_11AC: isize = 5;
const PHY_MODE_11AX: isize = 6;
const PHY_MODE_11BE: isize = 7;

/// `CWChannelBand`: the band of a channel (`CoreWLANTypes.h`). Unknown is 0.
const BAND_2GHZ: isize = 1;
const BAND_5GHZ: isize = 2;
const BAND_6GHZ: isize = 3;

/// The Wi-Fi standard of a `CWPHYMode`: 11a, b and g are `Legacy`, 11n is Wi-Fi 4, 11ac Wi-Fi 5, 11ax Wi-Fi 6
/// and 11be Wi-Fi 7. Mode 0 (none) and negative values mean that there is no association, so there is no
/// standard. A positive mode that this build does not know is `Legacy`, as on Windows.
fn standard_for_phy_mode(mode: isize) -> Option<WifiStandard> {
    match mode {
        mode if mode <= PHY_MODE_NONE => None,
        PHY_MODE_11N => Some(WifiStandard::Wifi4),
        PHY_MODE_11AC => Some(WifiStandard::Wifi5),
        PHY_MODE_11AX => Some(WifiStandard::Wifi6),
        PHY_MODE_11BE => Some(WifiStandard::Wifi7),
        _ => Some(WifiStandard::Legacy),
    }
}

/// The band of a `CWChannelBand`. `None` for the unknown band and for a value this build does not know.
fn band_for_channel_band(band: isize) -> Option<WifiBand> {
    match band {
        BAND_2GHZ => Some(WifiBand::Ghz2_4),
        BAND_5GHZ => Some(WifiBand::Ghz5),
        BAND_6GHZ => Some(WifiBand::Ghz6),
        _ => None,
    }
}

/// The channel number of a `CWChannel`. A channel number is positive, so 0 and a negative value mean that
/// there is no channel.
fn channel_number(number: isize) -> Option<u32> {
    u32::try_from(number).ok().filter(|&channel| channel > 0)
}

/// The Wi-Fi reading from the raw CoreWLAN values: the PHY mode, the channel number and the channel band.
/// Without a channel the band is not reported either. Wi-Fi 6 on the 6 GHz band is Wi-Fi 6E. An interface
/// that is not associated has no PHY mode and no channel, so all three fields are `None`.
fn wifi_link_fields(phy_mode: isize, channel: isize, band: isize) -> NetLink {
    let channel = channel_number(channel);
    let band = channel.and_then(|_| band_for_channel_band(band));
    let standard = match (standard_for_phy_mode(phy_mode), band) {
        (Some(WifiStandard::Wifi6), Some(WifiBand::Ghz6)) => Some(WifiStandard::Wifi6E),
        (standard, _) => standard,
    };
    NetLink::Wifi {
        standard,
        band,
        channel,
    }
}

/// The link speed of an Ethernet interface from its `ifi_baudrate` in bits per second. 0 is unknown.
fn ethernet_speed(baudrate: u64) -> Option<u64> {
    (baudrate != 0).then_some(baudrate)
}

/// The raw CoreWLAN values of one interface.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct RawWifi {
    phy_mode: isize,
    channel: isize,
    band: isize,
}

type Id = *mut c_void;
type Sel = *const c_void;

#[link(name = "objc")]
extern "C" {
    fn objc_getClass(name: *const c_char) -> Id;
    fn sel_registerName(name: *const c_char) -> Sel;
    fn objc_msgSend();
    fn objc_autoreleasePoolPush() -> *mut c_void;
    fn objc_autoreleasePoolPop(pool: *mut c_void);
}

// CoreWLAN gives CWWiFiClient, CWInterface and CWChannel. The classes are found by name at run time, so the
// frameworks are linked here only to be loaded. Foundation gives NSString.
#[link(name = "CoreWLAN", kind = "framework")]
extern "C" {}

#[link(name = "Foundation", kind = "framework")]
extern "C" {}

/// An autorelease pool that is popped when it is dropped, so that the objects the Objective-C calls
/// autorelease do not outlive the reading.
struct AutoreleasePool(*mut c_void);

impl AutoreleasePool {
    fn new() -> AutoreleasePool {
        // SAFETY: pushing a pool takes no arguments, and the token is popped once, in `drop`, on this thread.
        AutoreleasePool(unsafe { objc_autoreleasePoolPush() })
    }
}

impl Drop for AutoreleasePool {
    fn drop(&mut self) {
        // SAFETY: the token came from `objc_autoreleasePoolPush` on this thread and is popped once, here.
        unsafe { objc_autoreleasePoolPop(self.0) };
    }
}

/// The selector `name` (a NUL-terminated byte string).
fn selector(name: &'static [u8]) -> Sel {
    debug_assert_eq!(name.last(), Some(&0));
    // SAFETY: `name` is a NUL-terminated static string.
    unsafe { sel_registerName(name.as_ptr().cast()) }
}

/// Sends a message that takes no argument and returns an object. Messaging nil gives nil.
///
/// # Safety
/// `receiver` is nil or a live object or class, and `sel` names a method that takes no argument and
/// returns an object.
unsafe fn send_object(receiver: Id, sel: Sel) -> Id {
    // SAFETY: `objc_msgSend` is the entry point of every message, and it is called through the exact
    // function type of the method, as the caller guarantees.
    let call = unsafe {
        std::mem::transmute::<unsafe extern "C" fn(), unsafe extern "C" fn(Id, Sel) -> Id>(
            objc_msgSend,
        )
    };
    // SAFETY: as above; a nil receiver returns nil.
    unsafe { call(receiver, sel) }
}

/// Sends a message that takes no argument and returns an `NSInteger`. Messaging nil gives 0.
///
/// # Safety
/// `receiver` is nil or a live object, and `sel` names a method that takes no argument and returns an
/// `NSInteger`.
unsafe fn send_integer(receiver: Id, sel: Sel) -> isize {
    // SAFETY: the exact function type of the method, as the caller guarantees.
    let call = unsafe {
        std::mem::transmute::<unsafe extern "C" fn(), unsafe extern "C" fn(Id, Sel) -> isize>(
            objc_msgSend,
        )
    };
    // SAFETY: as above; a nil receiver returns 0.
    unsafe { call(receiver, sel) }
}

/// Reads the PHY mode, the channel number and the channel band of the Wi-Fi interface `name` from CoreWLAN.
/// `None` when the framework is not there or has no such interface. An interface that is not associated has
/// no channel, so its values are 0.
fn read_raw_wifi(name: &str) -> Option<RawWifi> {
    let name = CString::new(name).ok()?;
    let _pool = AutoreleasePool::new();
    // SAFETY: every receiver below is a class from `objc_getClass` or an object that CoreWLAN returned inside
    // this pool, checked for nil before use. Each selector is sent with the exact function type of its method
    // (CWWiFiClient.h, CWInterface.h, CWChannel.h, NSString). Nothing is retained or released: the objects
    // are autoreleased and the pool pops them.
    unsafe {
        let client_class = objc_getClass(c"CWWiFiClient".as_ptr());
        let string_class = objc_getClass(c"NSString".as_ptr());
        if client_class.is_null() || string_class.is_null() {
            return None;
        }
        let client = send_object(client_class, selector(b"sharedWiFiClient\0"));
        if client.is_null() {
            return None;
        }
        let make_string = std::mem::transmute::<
            unsafe extern "C" fn(),
            unsafe extern "C" fn(Id, Sel, *const c_char) -> Id,
        >(objc_msgSend);
        let ns_name = make_string(
            string_class,
            selector(b"stringWithUTF8String:\0"),
            name.as_ptr(),
        );
        if ns_name.is_null() {
            return None;
        }
        let with_name = std::mem::transmute::<
            unsafe extern "C" fn(),
            unsafe extern "C" fn(Id, Sel, Id) -> Id,
        >(objc_msgSend);
        let interface = with_name(client, selector(b"interfaceWithName:\0"), ns_name);
        if interface.is_null() {
            return None;
        }
        let phy_mode = send_integer(interface, selector(b"activePHYMode\0"));
        let channel = send_object(interface, selector(b"wlanChannel\0"));
        // A nil channel (not associated) answers 0 to both messages.
        let number = send_integer(channel, selector(b"channelNumber\0"));
        let band = send_integer(channel, selector(b"channelBand\0"));
        Some(RawWifi {
            phy_mode,
            channel: number,
            band,
        })
    }
}

/// The link of the active network interface. It holds no operating-system object: the only thing kept
/// between readings is the connection kind of the primary interface, so SystemConfiguration is asked only
/// when the primary interface changes.
#[derive(Default)]
pub struct NetLinkSampler {
    /// Index, name and kind of the primary interface as of its last lookup.
    kind_cache: Option<(u32, String, ConnectionKind)>,
}

impl NetLinkSampler {
    /// Creates a sampler. It reads nothing and holds nothing.
    pub fn new() -> NetLinkSampler {
        NetLinkSampler::default()
    }

    /// The link of the active interface. `Ok(NetLink::None)` without a default route and for an interface
    /// that is neither Ethernet nor Wi-Fi. `Err(NoSensor)` when a table cannot be read, or when CoreWLAN
    /// does not know the Wi-Fi interface at all.
    pub fn sample(&mut self) -> Sampled<NetLink> {
        let Some((index, name)) = primary_interface()? else {
            return Ok(NetLink::None);
        };
        match self.kind_of(index, &name) {
            ConnectionKind::Ethernet => Ok(NetLink::Ethernet {
                speed_bps: interface_baudrate(index)?.and_then(ethernet_speed),
            }),
            ConnectionKind::Wifi => {
                let raw = read_raw_wifi(&name).ok_or(Reason::NoSensor)?;
                Ok(wifi_link_fields(raw.phy_mode, raw.channel, raw.band))
            }
            _ => Ok(NetLink::None),
        }
    }

    /// Drops what the sampler keeps, so that nothing stays while the panel does not ask for the link. It
    /// costs nothing when nothing is kept.
    pub fn release(&mut self) {
        self.kind_cache = None;
    }

    /// True when nothing is kept. Only the unit tests of the sampler ask.
    #[cfg(test)]
    pub(super) fn kind_cache_is_empty(&self) -> bool {
        self.kind_cache.is_none()
    }

    /// The kind of the interface `index` named `name`. SystemConfiguration is asked only when the pair
    /// differs from the one kept by the previous call.
    fn kind_of(&mut self, index: u32, name: &str) -> ConnectionKind {
        if let Some((cached_index, cached_name, kind)) = &self.kind_cache {
            if *cached_index == index && cached_name == name {
                return *kind;
            }
        }
        let kind = system_configuration_kind(name);
        self.kind_cache = Some((index, name.to_owned(), kind));
        kind
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn phy_modes_map_to_wifi_standards() {
        assert_eq!(standard_for_phy_mode(0), None, "none");
        assert_eq!(standard_for_phy_mode(-1), None);
        for legacy in [1, 2, 3] {
            assert_eq!(
                standard_for_phy_mode(legacy),
                Some(WifiStandard::Legacy),
                "mode {legacy}"
            );
        }
        assert_eq!(standard_for_phy_mode(4), Some(WifiStandard::Wifi4));
        assert_eq!(standard_for_phy_mode(5), Some(WifiStandard::Wifi5));
        assert_eq!(standard_for_phy_mode(6), Some(WifiStandard::Wifi6));
        assert_eq!(standard_for_phy_mode(7), Some(WifiStandard::Wifi7));
        assert_eq!(
            standard_for_phy_mode(99),
            Some(WifiStandard::Legacy),
            "an unknown positive mode"
        );
    }

    #[test]
    fn channel_bands_map_to_wifi_bands() {
        assert_eq!(band_for_channel_band(1), Some(WifiBand::Ghz2_4));
        assert_eq!(band_for_channel_band(2), Some(WifiBand::Ghz5));
        assert_eq!(band_for_channel_band(3), Some(WifiBand::Ghz6));
        assert_eq!(band_for_channel_band(0), None, "unknown band");
        assert_eq!(band_for_channel_band(4), None);
        assert_eq!(band_for_channel_band(-1), None);
    }

    #[test]
    fn channel_numbers_are_positive() {
        assert_eq!(channel_number(36), Some(36));
        assert_eq!(channel_number(1), Some(1));
        assert_eq!(channel_number(0), None);
        assert_eq!(channel_number(-3), None);
        assert_eq!(channel_number(isize::MAX), u32::try_from(isize::MAX).ok());
    }

    #[test]
    fn wifi_fields_come_from_the_phy_mode_the_channel_and_the_band() {
        assert_eq!(
            wifi_link_fields(PHY_MODE_11AX, 36, BAND_5GHZ),
            NetLink::Wifi {
                standard: Some(WifiStandard::Wifi6),
                band: Some(WifiBand::Ghz5),
                channel: Some(36),
            }
        );
        assert_eq!(
            wifi_link_fields(PHY_MODE_11AC, 149, BAND_5GHZ),
            NetLink::Wifi {
                standard: Some(WifiStandard::Wifi5),
                band: Some(WifiBand::Ghz5),
                channel: Some(149),
            }
        );
        assert_eq!(
            wifi_link_fields(3, 6, BAND_2GHZ),
            NetLink::Wifi {
                standard: Some(WifiStandard::Legacy),
                band: Some(WifiBand::Ghz2_4),
                channel: Some(6),
            }
        );
    }

    #[test]
    fn wifi_6_on_the_6_ghz_band_is_wifi_6e_and_other_standards_keep_their_name() {
        assert_eq!(
            wifi_link_fields(PHY_MODE_11AX, 37, BAND_6GHZ),
            NetLink::Wifi {
                standard: Some(WifiStandard::Wifi6E),
                band: Some(WifiBand::Ghz6),
                channel: Some(37),
            }
        );
        assert_eq!(
            wifi_link_fields(PHY_MODE_11BE, 37, BAND_6GHZ),
            NetLink::Wifi {
                standard: Some(WifiStandard::Wifi7),
                band: Some(WifiBand::Ghz6),
                channel: Some(37),
            }
        );
        // Wi-Fi 6 on the 5 GHz band is not Wi-Fi 6E.
        assert_eq!(
            wifi_link_fields(PHY_MODE_11AX, 37, BAND_5GHZ),
            NetLink::Wifi {
                standard: Some(WifiStandard::Wifi6),
                band: Some(WifiBand::Ghz5),
                channel: Some(37),
            }
        );
    }

    #[test]
    fn an_unknown_band_is_not_the_6_ghz_band() {
        assert_eq!(
            wifi_link_fields(PHY_MODE_11AX, 37, 0),
            NetLink::Wifi {
                standard: Some(WifiStandard::Wifi6),
                band: None,
                channel: Some(37),
            }
        );
    }

    #[test]
    fn an_interface_that_is_not_associated_reports_nothing() {
        let nothing = NetLink::Wifi {
            standard: None,
            band: None,
            channel: None,
        };
        assert_eq!(wifi_link_fields(0, 0, 0), nothing);
        // A band without a channel is not reported either.
        assert_eq!(wifi_link_fields(0, 0, BAND_5GHZ), nothing);
    }

    #[test]
    fn an_ethernet_baudrate_of_zero_is_unknown() {
        assert_eq!(ethernet_speed(1_000_000_000), Some(1_000_000_000));
        assert_eq!(ethernet_speed(10_000_000_000), Some(10_000_000_000));
        assert_eq!(ethernet_speed(0), None);
    }

    #[test]
    fn release_drops_the_kept_kind_and_is_harmless_twice() {
        let mut sampler = NetLinkSampler {
            kind_cache: Some((4, "en0".to_owned(), ConnectionKind::Wifi)),
        };
        sampler.release();
        assert!(sampler.kind_cache.is_none());
        sampler.release();
        assert!(sampler.kind_cache.is_none());
    }

    #[test]
    fn a_kept_kind_is_reused_only_for_the_same_index_and_name() {
        let mut sampler = NetLinkSampler {
            kind_cache: Some((4, "en0".to_owned(), ConnectionKind::Wifi)),
        };
        assert_eq!(sampler.kind_of(4, "en0"), ConnectionKind::Wifi);
        // The index is reused by another interface: the kind is looked up again, and the cache follows it.
        let _ = sampler.kind_of(4, "no-such-interface0");
        assert_eq!(
            sampler
                .kind_cache
                .as_ref()
                .map(|(_, name, _)| name.as_str()),
            Some("no-such-interface0")
        );
    }

    /// Live reading of the machine the test runs on. It accepts a value or `NoSensor` and never panics, and
    /// the fields stay consistent with the kind of the link.
    #[test]
    fn a_live_reading_is_consistent_with_its_kind() {
        let mut sampler = NetLinkSampler::new();
        for _ in 0..2 {
            match sampler.sample() {
                Ok(NetLink::Ethernet { speed_bps }) => {
                    assert_ne!(speed_bps, Some(0), "an unknown speed is None, never 0");
                }
                Ok(NetLink::Wifi {
                    standard,
                    band,
                    channel,
                }) => {
                    if standard.is_none() {
                        // Without a PHY mode the interface is not associated: no band either.
                        assert!(band.is_none() || channel.is_some());
                    }
                    assert_ne!(channel, Some(0), "no channel is None, never 0");
                    if band == Some(WifiBand::Ghz6) {
                        assert_ne!(standard, Some(WifiStandard::Wifi6));
                    }
                }
                Ok(NetLink::None) => {}
                Err(reason) => assert_eq!(reason, Reason::NoSensor),
            }
        }
        sampler.release();
    }
}
