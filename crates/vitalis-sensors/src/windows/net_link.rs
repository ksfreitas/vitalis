//! The link of the active network interface for the Network panel (`NET_LINK`, panel only).
//!
//! The interface is the one of the default route, found with the lookup of `network.rs`. For an Ethernet
//! interface the link speed is in its IP Helper row (`GetIfEntry2`). For a Wi-Fi interface the WLAN service
//! gives the PHY type and the BSSID of the current connection, and the centre frequency of that access point
//! comes from the cached scan results (`WlanGetNetworkBssList`). The channel of the interface
//! (`wlan_intf_opcode_channel_number`) is the fallback. Every call reads local state: nothing starts a Wi-Fi
//! scan and nothing is sent to the network.
//!
//! The WLAN client handle is opened on the first Wi-Fi reading and kept while `NET_LINK` is requested.
//! [`NetLinkSampler::release`] closes it on a tick that does not request the source. The last Ok reading is
//! kept for five seconds, so a one-second tick does not ask the WLAN service each time.

use std::ffi::c_void;
use std::mem::{offset_of, size_of};
use std::ptr::{null, null_mut};
use std::time::{Duration, Instant};

use windows_sys::core::GUID;
use windows_sys::Win32::Foundation::HANDLE;
use windows_sys::Win32::NetworkManagement::IpHelper::{
    GetIfEntry2, IF_TYPE_ETHERNET_CSMACD, IF_TYPE_IEEE80211, MIB_IF_ROW2,
};
use windows_sys::Win32::NetworkManagement::WiFi::{
    dot11_BSS_type_infrastructure, dot11_phy_type_eht, dot11_phy_type_he, dot11_phy_type_ht,
    dot11_phy_type_vht, wlan_interface_state_connected, wlan_intf_opcode_channel_number,
    wlan_intf_opcode_current_connection, WlanCloseHandle, WlanFreeMemory, WlanGetNetworkBssList,
    WlanOpenHandle, WlanQueryInterface, WLAN_BSS_ENTRY, WLAN_BSS_LIST, WLAN_CONNECTION_ATTRIBUTES,
    WLAN_INTF_OPCODE, WLAN_OPCODE_VALUE_TYPE,
};

use super::network::default_route_luid;
use crate::{NetLink, Reason, Sampled, WifiBand, WifiStandard};

/// How long an Ok reading is reused before the Windows calls are made again.
const CACHE_TTL: Duration = Duration::from_secs(5);

/// The WLAN client version passed to `WlanOpenHandle`. Version 2 is the one of Windows Vista and later.
const WLAN_CLIENT_VERSION: u32 = 2;

/// The Wi-Fi standard of a PHY type (`DOT11_PHY_TYPE`): HT is Wi-Fi 4, VHT Wi-Fi 5, HE Wi-Fi 6 and EHT
/// Wi-Fi 7. Every other PHY type, the legacy ones included, is `Legacy`.
fn standard_for_phy(phy: i32) -> WifiStandard {
    // Compared with `==` rather than matched: the windows-sys constants are lowercase, and a pattern would
    // read them as new bindings.
    if phy == dot11_phy_type_ht {
        WifiStandard::Wifi4
    } else if phy == dot11_phy_type_vht {
        WifiStandard::Wifi5
    } else if phy == dot11_phy_type_he {
        WifiStandard::Wifi6
    } else if phy == dot11_phy_type_eht {
        WifiStandard::Wifi7
    } else {
        WifiStandard::Legacy
    }
}

/// The band of a centre frequency in kHz (`ulChCenterFrequency`). The 5 GHz range stops before 5925 MHz, so
/// that shared edge belongs to 6 GHz. Frequencies outside the three ranges have no band.
fn band_for_frequency(khz: u32) -> Option<WifiBand> {
    match khz {
        2_400_000..=2_500_000 => Some(WifiBand::Ghz2_4),
        5_150_000..=5_924_999 => Some(WifiBand::Ghz5),
        5_925_000..=7_125_000 => Some(WifiBand::Ghz6),
        _ => None,
    }
}

/// The band and the channel number of a centre frequency in kHz. The channel grid of each band:
/// 2.4 GHz channels 1 to 13 are 2412 + 5 (n - 1) MHz and channel 14 is 2484 MHz; 5 GHz channels are
/// 5000 + 5 n MHz; 6 GHz channels are 5950 + 5 n MHz. A frequency off the grid has no channel.
fn band_and_channel(khz: u32) -> Option<(WifiBand, u32)> {
    let band = band_for_frequency(khz)?;
    let mhz = khz / 1_000;
    let channel = match band {
        WifiBand::Ghz2_4 => match mhz {
            2_484 => Some(14),
            2_412..=2_472 if (mhz - 2_407) % 5 == 0 => Some((mhz - 2_407) / 5),
            _ => None,
        },
        WifiBand::Ghz5 => ((mhz - 5_000) % 5 == 0).then(|| (mhz - 5_000) / 5),
        WifiBand::Ghz6 => (mhz >= 5_955 && (mhz - 5_950) % 5 == 0).then(|| (mhz - 5_950) / 5),
    }?;
    Some((band, channel))
}

/// The link speed of an Ethernet interface from its receive and transmit speeds in bits per second. A speed
/// of 0 or `u64::MAX` is unknown and is ignored. When both are known, the smaller one is the link speed.
fn ethernet_speed(receive_bps: u64, transmit_bps: u64) -> Option<u64> {
    let known = |speed: u64| (speed != 0 && speed != u64::MAX).then_some(speed);
    match (known(receive_bps), known(transmit_bps)) {
        (Some(receive), Some(transmit)) => Some(receive.min(transmit)),
        (one, other) => one.or(other),
    }
}

/// The Wi-Fi reading from the PHY type of the connection and the band and channel of its access point.
/// `from_frequency` is the band and channel of the BSS entry; without it, the channel comes from the
/// interface (`opcode_channel`) and the band stays unknown, because channel numbers repeat across bands.
/// Wi-Fi 6 on the 6 GHz band is Wi-Fi 6E.
fn wifi_link_fields(
    phy: Option<i32>,
    from_frequency: Option<(WifiBand, u32)>,
    opcode_channel: Option<u32>,
) -> NetLink {
    let standard = phy.map(standard_for_phy);
    let (band, channel) = match from_frequency {
        Some((band, channel)) => (Some(band), Some(channel)),
        None => (None, opcode_channel),
    };
    let standard = match (standard, band) {
        (Some(WifiStandard::Wifi6), Some(WifiBand::Ghz6)) => Some(WifiStandard::Wifi6E),
        (standard, _) => standard,
    };
    NetLink::Wifi {
        standard,
        band,
        channel,
    }
}

/// The cached reading when it was taken less than `CACHE_TTL` before `now`.
fn fresh_reading(cached: Option<(Instant, NetLink)>, now: Instant) -> Option<NetLink> {
    let (taken, link) = cached?;
    (now.saturating_duration_since(taken) < CACHE_TTL).then_some(link)
}

/// An open WLAN client handle. Dropping it closes the handle.
struct WlanClient {
    handle: HANDLE,
}

impl WlanClient {
    /// Opens a client handle. A failure is `NoSensor`: the WLAN service is stopped or there is no Wi-Fi support.
    fn open() -> Sampled<WlanClient> {
        let mut negotiated = 0u32;
        let mut handle: HANDLE = null_mut();
        // SAFETY: both out-parameters are valid for the call, and the reserved argument is null as the API requires.
        let status =
            unsafe { WlanOpenHandle(WLAN_CLIENT_VERSION, null(), &mut negotiated, &mut handle) };
        if status != 0 || handle.is_null() {
            return Err(Reason::NoSensor);
        }
        Ok(WlanClient { handle })
    }
}

impl Drop for WlanClient {
    fn drop(&mut self) {
        // SAFETY: the handle came from WlanOpenHandle and is closed only here, once.
        unsafe { WlanCloseHandle(self.handle, null()) };
    }
}

// SAFETY: the handle is an opaque token of the WLAN service. The sampler that owns it is used from one tick
// thread at a time, the same reasoning as the interface-change registration in network.rs.
unsafe impl Send for WlanClient {}

/// Runs `WlanQueryInterface` for `opcode` and copies the answer out as `T`. The WLAN memory is freed in every
/// case. `None` when the query fails or the answer is smaller than `T`, which includes a Wi-Fi interface that
/// is not connected for the connection query.
fn query_interface<T: Copy>(handle: HANDLE, guid: &GUID, opcode: WLAN_INTF_OPCODE) -> Option<T> {
    let mut size = 0u32;
    let mut data: *mut c_void = null_mut();
    let mut value_type: WLAN_OPCODE_VALUE_TYPE = 0;
    // SAFETY: the out-parameters are valid for the call. On success `data` is WLAN memory of `size` bytes, freed below.
    let status = unsafe {
        WlanQueryInterface(
            handle,
            guid,
            opcode,
            null(),
            &mut size,
            &mut data,
            &mut value_type,
        )
    };
    let value = if status == 0 && !data.is_null() && size as usize >= size_of::<T>() {
        // SAFETY: the buffer holds at least `size_of::<T>()` bytes, and `T` is a plain C struct or integer.
        Some(unsafe { data.cast::<T>().read_unaligned() })
    } else {
        None
    };
    if !data.is_null() {
        // SAFETY: `data` came from WlanQueryInterface and is freed once, here.
        unsafe { WlanFreeMemory(data) };
    }
    value
}

/// The PHY type and the BSSID of the current connection, or `None` when the interface is not connected.
fn current_association(handle: HANDLE, guid: &GUID) -> Option<(i32, [u8; 6])> {
    let attributes: WLAN_CONNECTION_ATTRIBUTES =
        query_interface(handle, guid, wlan_intf_opcode_current_connection)?;
    if attributes.isState != wlan_interface_state_connected {
        return None;
    }
    let association = attributes.wlanAssociationAttributes;
    Some((association.dot11PhyType, association.dot11Bssid))
}

/// The channel number the interface reports (`wlan_intf_opcode_channel_number`).
fn interface_channel(handle: HANDLE, guid: &GUID) -> Option<u32> {
    query_interface(handle, guid, wlan_intf_opcode_channel_number)
}

/// The centre frequency in kHz of the access point with `bssid`, from the cached scan results of the
/// infrastructure networks. The scan is never started. `None` when the list has no entry for the access point
/// or the query fails.
fn bss_frequency(handle: HANDLE, guid: &GUID, bssid: &[u8; 6]) -> Option<u32> {
    let mut list: *mut WLAN_BSS_LIST = null_mut();
    // SAFETY: a null SSID asks for every entry and the security filter is off. `list` receives the buffer of
    // the service, which is freed below. The call reads the cache and starts no scan.
    let status = unsafe {
        WlanGetNetworkBssList(
            handle,
            guid,
            null(),
            dot11_BSS_type_infrastructure,
            0,
            null(),
            &mut list,
        )
    };
    let frequency = if status == 0 && !list.is_null() {
        bss_frequency_of(list, bssid)
    } else {
        None
    };
    if !list.is_null() {
        // SAFETY: `list` came from WlanGetNetworkBssList and is freed once, here.
        unsafe { WlanFreeMemory(list.cast::<c_void>()) };
    }
    frequency
}

/// Searches a WLAN_BSS_LIST for `bssid` and returns its centre frequency in kHz. The entry count is capped by
/// the buffer size that the list reports, so no entry is read past the buffer.
fn bss_frequency_of(list: *const WLAN_BSS_LIST, bssid: &[u8; 6]) -> Option<u32> {
    let header = offset_of!(WLAN_BSS_LIST, wlanBssEntries);
    // SAFETY: `list` is a WLAN_BSS_LIST from WlanGetNetworkBssList, so its header is readable. The entries start
    // at `header` inside the buffer, and `dwTotalSize` is at least the size of the entries, whether or not it
    // counts the header. Dividing it by the entry size therefore never drops an entry, and `count` never reads
    // past the buffer.
    unsafe {
        let total = (*list).dwTotalSize as usize;
        let number = (*list).dwNumberOfItems as usize;
        let fits = total / size_of::<WLAN_BSS_ENTRY>();
        let count = number.min(fits);
        let first = list.cast::<u8>().add(header).cast::<WLAN_BSS_ENTRY>();
        (0..count).find_map(|index| {
            let entry = first.add(index).read_unaligned();
            (entry.dot11Bssid == *bssid).then_some(entry.ulChCenterFrequency)
        })
    }
}

/// The IP Helper row of the interface with `luid`, or `None` when the row cannot be read.
fn interface_row(luid: u64) -> Option<MIB_IF_ROW2> {
    // SAFETY: an all-zero MIB_IF_ROW2 is a valid value; GetIfEntry2 reads the LUID and fills the rest on success.
    let mut row: MIB_IF_ROW2 = unsafe { std::mem::zeroed() };
    row.InterfaceLuid.Value = luid;
    // SAFETY: `row` is a valid out-parameter, and its LUID selects the interface.
    let status = unsafe { GetIfEntry2(&mut row) };
    (status == 0).then_some(row)
}

/// The link of the active network interface. It keeps the WLAN handle only while Wi-Fi readings are needed,
/// and the last Ok reading for `CACHE_TTL`.
#[derive(Default)]
pub struct NetLinkSampler {
    /// The WLAN client, opened on the first Wi-Fi reading and closed by [`NetLinkSampler::release`].
    wlan: Option<WlanClient>,
    /// The last Ok reading and the time it was taken.
    cached: Option<(Instant, NetLink)>,
}

impl NetLinkSampler {
    /// The link of the active interface. An Ok reading is reused for five seconds. `Err(NoSensor)` when the
    /// interface row cannot be read, or when a Wi-Fi interface has no WLAN client.
    pub fn sample(&mut self) -> Sampled<NetLink> {
        let now = Instant::now();
        if let Some(link) = fresh_reading(self.cached, now) {
            return Ok(link);
        }
        let link = self.read_link()?;
        self.cached = Some((now, link));
        Ok(link)
    }

    /// Closes the WLAN handle and drops the cached reading, so that nothing is held while the panel does not
    /// ask for the link. It costs nothing when nothing is open.
    pub fn release(&mut self) {
        self.wlan = None;
        self.cached = None;
    }

    /// Reads the active interface now: the interface of the default route, then its link.
    fn read_link(&mut self) -> Sampled<NetLink> {
        // Without a default route there is no active interface. The lookup is a table read and sends nothing.
        let Some(luid) = default_route_luid() else {
            return Ok(NetLink::None);
        };
        let row = interface_row(luid).ok_or(Reason::NoSensor)?;
        match row.Type {
            IF_TYPE_ETHERNET_CSMACD => Ok(NetLink::Ethernet {
                speed_bps: ethernet_speed(row.ReceiveLinkSpeed, row.TransmitLinkSpeed),
            }),
            IF_TYPE_IEEE80211 => self.wifi_link(&row.InterfaceGuid),
            _ => Ok(NetLink::None),
        }
    }

    /// The Wi-Fi link of the interface `guid`. The WLAN client is opened here on first need.
    fn wifi_link(&mut self, guid: &GUID) -> Sampled<NetLink> {
        if self.wlan.is_none() {
            self.wlan = Some(WlanClient::open()?);
        }
        let handle = self.wlan.as_ref().ok_or(Reason::NoSensor)?.handle;

        let Some((phy, bssid)) = current_association(handle, guid) else {
            return Ok(NetLink::Wifi {
                standard: None,
                band: None,
                channel: None,
            });
        };
        let from_frequency = bss_frequency(handle, guid, &bssid).and_then(band_and_channel);
        // The interface channel is asked for only when the access point gives no band and channel.
        let opcode_channel = if from_frequency.is_none() {
            interface_channel(handle, guid)
        } else {
            None
        };
        Ok(wifi_link_fields(Some(phy), from_frequency, opcode_channel))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use windows_sys::Win32::NetworkManagement::WiFi::{
        dot11_phy_type_any, dot11_phy_type_dmg, dot11_phy_type_dsss, dot11_phy_type_erp,
        dot11_phy_type_fhss, dot11_phy_type_hrdsss, dot11_phy_type_irbaseband, dot11_phy_type_ofdm,
        dot11_phy_type_unknown,
    };

    #[test]
    fn phy_types_map_to_wifi_standards() {
        assert_eq!(standard_for_phy(dot11_phy_type_ht), WifiStandard::Wifi4);
        assert_eq!(standard_for_phy(dot11_phy_type_vht), WifiStandard::Wifi5);
        assert_eq!(standard_for_phy(dot11_phy_type_he), WifiStandard::Wifi6);
        assert_eq!(standard_for_phy(dot11_phy_type_eht), WifiStandard::Wifi7);
        assert_eq!(standard_for_phy(11), WifiStandard::Wifi7, "EHT is 11");
        for legacy in [
            dot11_phy_type_erp,
            dot11_phy_type_ofdm,
            dot11_phy_type_hrdsss,
            dot11_phy_type_dsss,
            dot11_phy_type_fhss,
            dot11_phy_type_irbaseband,
            dot11_phy_type_dmg,
            dot11_phy_type_unknown,
            dot11_phy_type_any,
            -5,
        ] {
            assert_eq!(
                standard_for_phy(legacy),
                WifiStandard::Legacy,
                "phy {legacy}"
            );
        }
    }

    #[test]
    fn frequencies_map_to_bands_by_range() {
        assert_eq!(band_for_frequency(2_412_000), Some(WifiBand::Ghz2_4));
        assert_eq!(band_for_frequency(2_484_000), Some(WifiBand::Ghz2_4));
        assert_eq!(band_for_frequency(5_180_000), Some(WifiBand::Ghz5));
        assert_eq!(band_for_frequency(5_924_999), Some(WifiBand::Ghz5));
        assert_eq!(band_for_frequency(5_955_000), Some(WifiBand::Ghz6));
        assert_eq!(band_for_frequency(7_115_000), Some(WifiBand::Ghz6));
        assert_eq!(band_for_frequency(900_000), None);
        assert_eq!(band_for_frequency(0), None);
    }

    #[test]
    fn the_shared_edge_of_the_5_and_6_ghz_ranges_is_6_ghz() {
        // 5925 MHz is the start of the 6 GHz range and the end of the 5 GHz one; no channel has that centre.
        assert_eq!(band_for_frequency(5_925_000), Some(WifiBand::Ghz6));
    }

    #[test]
    fn channels_follow_the_band_frequency_formulas() {
        assert_eq!(band_and_channel(2_412_000), Some((WifiBand::Ghz2_4, 1)));
        assert_eq!(band_and_channel(2_472_000), Some((WifiBand::Ghz2_4, 13)));
        assert_eq!(band_and_channel(2_484_000), Some((WifiBand::Ghz2_4, 14)));
        assert_eq!(band_and_channel(5_180_000), Some((WifiBand::Ghz5, 36)));
        assert_eq!(band_and_channel(5_745_000), Some((WifiBand::Ghz5, 149)));
        assert_eq!(band_and_channel(5_825_000), Some((WifiBand::Ghz5, 165)));
        assert_eq!(band_and_channel(5_955_000), Some((WifiBand::Ghz6, 1)));
        assert_eq!(band_and_channel(5_975_000), Some((WifiBand::Ghz6, 5)));
        assert_eq!(band_and_channel(7_115_000), Some((WifiBand::Ghz6, 233)));
    }

    #[test]
    fn a_frequency_off_the_channel_grid_has_no_channel() {
        assert_eq!(band_and_channel(2_410_000), None, "below channel 1");
        assert_eq!(
            band_and_channel(2_413_000),
            None,
            "2413 MHz is not a centre"
        );
        assert_eq!(
            band_and_channel(2_477_000),
            None,
            "no 2.4 GHz channel between 13 and 14"
        );
        assert_eq!(band_and_channel(5_182_000), None, "not a 5 MHz step");
        assert_eq!(band_and_channel(5_950_000), None, "6 GHz has no channel 0");
        assert_eq!(band_and_channel(900_000), None, "outside every band");
    }

    #[test]
    fn link_speed_is_the_smaller_valid_speed_and_unknown_values_are_ignored() {
        assert_eq!(
            ethernet_speed(1_000_000_000, 1_000_000_000),
            Some(1_000_000_000)
        );
        assert_eq!(
            ethernet_speed(2_500_000_000, 1_000_000_000),
            Some(1_000_000_000)
        );
        assert_eq!(ethernet_speed(0, 100_000_000), Some(100_000_000));
        assert_eq!(ethernet_speed(u64::MAX, 100_000_000), Some(100_000_000));
        assert_eq!(ethernet_speed(0, 0), None);
        assert_eq!(ethernet_speed(u64::MAX, u64::MAX), None);
    }

    #[test]
    fn wifi_fields_come_from_the_phy_type_and_the_frequency() {
        assert_eq!(
            wifi_link_fields(Some(dot11_phy_type_he), Some((WifiBand::Ghz5, 36)), None),
            NetLink::Wifi {
                standard: Some(WifiStandard::Wifi6),
                band: Some(WifiBand::Ghz5),
                channel: Some(36),
            }
        );
    }

    #[test]
    fn wifi_6_on_the_6_ghz_band_is_wifi_6e_and_other_standards_keep_their_name() {
        assert_eq!(
            wifi_link_fields(Some(dot11_phy_type_he), Some((WifiBand::Ghz6, 37)), None),
            NetLink::Wifi {
                standard: Some(WifiStandard::Wifi6E),
                band: Some(WifiBand::Ghz6),
                channel: Some(37),
            }
        );
        assert_eq!(
            wifi_link_fields(Some(dot11_phy_type_eht), Some((WifiBand::Ghz6, 37)), None),
            NetLink::Wifi {
                standard: Some(WifiStandard::Wifi7),
                band: Some(WifiBand::Ghz6),
                channel: Some(37),
            }
        );
    }

    #[test]
    fn without_a_bss_entry_the_channel_comes_from_the_opcode_and_the_band_stays_unknown() {
        assert_eq!(
            wifi_link_fields(Some(dot11_phy_type_vht), None, Some(44)),
            NetLink::Wifi {
                standard: Some(WifiStandard::Wifi5),
                band: None,
                channel: Some(44),
            }
        );
    }

    #[test]
    fn an_interface_that_is_not_connected_reports_nothing() {
        assert_eq!(
            wifi_link_fields(None, None, None),
            NetLink::Wifi {
                standard: None,
                band: None,
                channel: None,
            }
        );
    }

    #[test]
    fn a_reading_is_reused_for_five_seconds_only() {
        let taken = Instant::now();
        let cached = Some((taken, NetLink::None));
        assert_eq!(fresh_reading(cached, taken), Some(NetLink::None));
        assert_eq!(
            fresh_reading(cached, taken + Duration::from_secs(4)),
            Some(NetLink::None)
        );
        assert_eq!(fresh_reading(cached, taken + Duration::from_secs(5)), None);
        assert_eq!(fresh_reading(None, taken), None);
    }

    #[test]
    fn release_drops_the_cached_reading_and_holds_no_handle() {
        let mut sampler = NetLinkSampler {
            wlan: None,
            cached: Some((Instant::now(), NetLink::None)),
        };
        sampler.release();
        assert!(sampler.cached.is_none());
        assert!(sampler.wlan.is_none());
        // Releasing again, with nothing open, is harmless.
        sampler.release();
        assert!(sampler.wlan.is_none());
    }
}
