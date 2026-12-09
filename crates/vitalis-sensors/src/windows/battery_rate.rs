//! The discharge rate of the battery as the power of the whole system on a laptop (`ENERGY`, architecture Decision 5).
//!
//! The rate comes from `IOCTL_BATTERY_QUERY_STATUS` of each battery device, which needs no driver and no elevation. A
//! discharging battery reports a negative rate in milliwatts, and that is the power the system draws. A charging battery
//! reports a positive rate. A battery whose rate is unknown reports `BATTERY_UNKNOWN_RATE`, and a battery whose rate is
//! relative to its capacity has the `BATTERY_CAPACITY_RELATIVE` flag. None of those gives a system value. A desktop has
//! no battery, so the system power stays absent there.
//!
//! The devices are enumerated only while ENERGY is requested, at the first sample after a release, and each handle lives
//! for one call. The paths of the batteries are kept until `release`, and so is the absence of a battery, so that no
//! later tick enumerates again.

use std::mem::size_of;
use std::ptr::{null, null_mut};

use windows_sys::Win32::Devices::DeviceAndDriverInstallation::{
    SetupDiDestroyDeviceInfoList, SetupDiEnumDeviceInterfaces, SetupDiGetClassDevsW,
    SetupDiGetDeviceInterfaceDetailW, DIGCF_DEVICEINTERFACE, DIGCF_PRESENT, GUID_DEVCLASS_BATTERY,
    HDEVINFO, SP_DEVICE_INTERFACE_DATA,
};
use windows_sys::Win32::Foundation::{
    CloseHandle, GENERIC_READ, GENERIC_WRITE, HANDLE, INVALID_HANDLE_VALUE,
};
use windows_sys::Win32::Storage::FileSystem::{
    CreateFileW, FILE_SHARE_READ, FILE_SHARE_WRITE, OPEN_EXISTING,
};
use windows_sys::Win32::System::Power::{
    BATTERY_CAPACITY_RELATIVE, BATTERY_STATUS, BATTERY_TAG_INVALID, BATTERY_UNKNOWN_RATE,
    BATTERY_WAIT_STATUS, IOCTL_BATTERY_QUERY_STATUS, IOCTL_BATTERY_QUERY_TAG,
};
use windows_sys::Win32::System::IO::DeviceIoControl;

/// The rate that a battery reports when it does not know it, read as the signed `rate_mw` field.
const UNKNOWN_RATE: i32 = BATTERY_UNKNOWN_RATE as i32;
/// The most battery interfaces that one enumeration reads. A machine has one or two batteries.
const MAX_INTERFACES: u32 = 16;
/// The largest interface detail that is read. A device path is a few hundred bytes.
const MAX_DETAIL_BYTES: u32 = 4096;
/// `INVALID_HANDLE_VALUE` as a device information set, which windows-sys types as an `isize`.
const INVALID_SET: HDEVINFO = -1;

/// The fields of one battery's `BATTERY_STATUS` that decide its contribution.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct BatteryStatus {
    /// The power-state flags, such as `BATTERY_CAPACITY_RELATIVE`.
    pub power_state: u32,
    /// The discharge rate in milliwatts: negative while discharging, positive while charging.
    pub rate_mw: i32,
}

/// True when the battery reports the power that the system draws: a negative rate that is not unknown, and in
/// milliwatts rather than relative to the capacity.
fn draws_power(battery: &BatteryStatus) -> bool {
    battery.rate_mw < 0
        && battery.rate_mw != UNKNOWN_RATE
        && (battery.power_state & BATTERY_CAPACITY_RELATIVE) == 0
}

/// The power that the system draws, in watts: the sum of the discharge rates of the batteries that report one. `None`
/// when no battery reports a discharge rate, as with no battery, a charging battery, or only unknown or relative rates.
pub fn system_watts(batteries: &[BatteryStatus]) -> Option<f32> {
    let mut total_mw = 0i64;
    let mut counted = false;
    for battery in batteries {
        if draws_power(battery) {
            total_mw += -i64::from(battery.rate_mw);
            counted = true;
        }
    }
    if counted {
        Some((total_mw as f64 / 1000.0) as f32)
    } else {
        None
    }
}

/// The Windows calls of one battery sample: the device paths and the status of each device. The tests replace them
/// with a fake that counts the enumerations.
trait BatteryDevices {
    /// The zero-terminated device paths of the battery interfaces that are present. Empty when there is no battery.
    fn paths(&mut self) -> Vec<Vec<u16>>;

    /// The status of the battery at `path`, or `None` when it does not open or does not answer as a battery.
    fn status(&mut self, path: &[u16]) -> Option<BatteryStatus>;
}

/// The battery devices of the running machine, through SetupAPI and the battery IOCTLs.
struct LiveBatteries;

impl BatteryDevices for LiveBatteries {
    fn paths(&mut self) -> Vec<Vec<u16>> {
        battery_paths()
    }

    fn status(&mut self, path: &[u16]) -> Option<BatteryStatus> {
        battery_status(path)
    }
}

/// Reads the discharge rate of the batteries. The device paths are enumerated by the first sample after a release and
/// kept until `release`. A machine without a battery keeps the empty list the same way. Each sample with ENERGY reads
/// the status of each kept battery.
#[derive(Default)]
pub struct BatterySampler {
    /// The device paths of the first enumeration after a release. `Some` with no path means that no battery was found.
    paths: Option<Vec<Vec<u16>>>,
}

impl BatterySampler {
    /// Creates a sampler that has not enumerated yet.
    pub fn new() -> BatterySampler {
        BatterySampler::default()
    }

    /// The system power in watts from the batteries, or `None` when none reports a discharge rate.
    pub fn sample(&mut self) -> Option<f32> {
        self.sample_with(&mut LiveBatteries)
    }

    /// The system power in watts from the batteries of `devices`. The paths are asked for only while none are kept.
    fn sample_with<D: BatteryDevices>(&mut self, devices: &mut D) -> Option<f32> {
        let paths = self.paths.get_or_insert_with(|| devices.paths());
        let batteries: Vec<BatteryStatus> = paths
            .iter()
            .filter_map(|path| devices.status(path))
            .collect();
        system_watts(&batteries)
    }

    /// Forgets the kept device paths, so that the next sample enumerates again.
    pub fn release(&mut self) {
        self.paths = None;
    }
}

/// A device information set from SetupAPI. It is destroyed on drop.
struct DeviceSet(HDEVINFO);

impl Drop for DeviceSet {
    fn drop(&mut self) {
        // SAFETY: a DeviceSet is built only from a set that SetupDiGetClassDevsW returned, and this is its only destroy.
        unsafe { SetupDiDestroyDeviceInfoList(self.0) };
    }
}

/// An open battery device handle, closed on drop. Only valid handles are wrapped.
struct DeviceHandle(HANDLE);

impl Drop for DeviceHandle {
    fn drop(&mut self) {
        // SAFETY: a DeviceHandle is built only from a valid handle that CreateFileW returned, and this is its only close.
        unsafe { CloseHandle(self.0) };
    }
}

/// The zero-terminated device paths of the battery interfaces that are present. Empty when there is no battery.
fn battery_paths() -> Vec<Vec<u16>> {
    // SAFETY: the class GUID lives across the call. A null enumerator and a null parent window are the defaults that
    // SetupDiGetClassDevsW accepts.
    let set = unsafe {
        SetupDiGetClassDevsW(
            &GUID_DEVCLASS_BATTERY,
            null(),
            null_mut(),
            DIGCF_PRESENT | DIGCF_DEVICEINTERFACE,
        )
    };
    if set == INVALID_SET {
        return Vec::new();
    }
    let set = DeviceSet(set);
    let mut paths = Vec::new();
    for index in 0..MAX_INTERFACES {
        let mut interface = SP_DEVICE_INTERFACE_DATA {
            cbSize: size_of::<SP_DEVICE_INTERFACE_DATA>() as u32,
            InterfaceClassGuid: GUID_DEVCLASS_BATTERY,
            Flags: 0,
            Reserved: 0,
        };
        // SAFETY: `set` is a valid device set, the class GUID lives across the call, and `interface` is a valid
        // out-parameter whose size is set.
        let found = unsafe {
            SetupDiEnumDeviceInterfaces(
                set.0,
                null(),
                &GUID_DEVCLASS_BATTERY,
                index,
                &mut interface,
            )
        };
        if found == 0 {
            break;
        }
        if let Some(path) = interface_path(set.0, &interface) {
            paths.push(path);
        }
    }
    paths
}

/// The zero-terminated device path of one interface. The first call asks for the size of the detail, and the second
/// call fills it. `None` when the size is out of range or the second call fails.
fn interface_path(set: HDEVINFO, interface: &SP_DEVICE_INTERFACE_DATA) -> Option<Vec<u16>> {
    let mut required = 0u32;
    // SAFETY: a null detail buffer with size 0 asks for the size, which is written to `required`. The call fails by
    // design with ERROR_INSUFFICIENT_BUFFER, so its result is not used.
    unsafe {
        SetupDiGetDeviceInterfaceDetailW(set, interface, null_mut(), 0, &mut required, null_mut())
    };
    if !(8..=MAX_DETAIL_BYTES).contains(&required) {
        return None;
    }
    // Whole u64 words keep the buffer 8-byte aligned, as the structure requires.
    let mut words = vec![0u64; (required as usize).div_ceil(8)];
    // cbSize is the size of the fixed part of the structure: 8 on 64-bit targets and 6 on 32-bit ones. It is the first
    // field, so on the little-endian Windows targets it is the low word of the first u64.
    let fixed_size: u32 = if cfg!(target_pointer_width = "64") {
        8
    } else {
        6
    };
    words[0] = u64::from(fixed_size);
    // SAFETY: `words` holds `required` bytes or more, is 8-byte aligned, and starts with the cbSize that the call checks.
    let ok = unsafe {
        SetupDiGetDeviceInterfaceDetailW(
            set,
            interface,
            words.as_mut_ptr().cast(),
            required,
            null_mut(),
            null_mut(),
        )
    };
    if ok == 0 {
        return None;
    }
    let bytes: Vec<u8> = words.iter().flat_map(|word| word.to_le_bytes()).collect();
    // The path starts after the four-byte cbSize and ends at the first zero unit.
    let mut path: Vec<u16> = bytes[4..]
        .chunks_exact(2)
        .map(|pair| u16::from_le_bytes([pair[0], pair[1]]))
        .take_while(|&unit| unit != 0)
        .collect();
    path.push(0);
    Some(path)
}

/// The status of the battery at `path`: its tag, then its status. `None` when the device does not open or does not
/// answer as a battery, as for an AC adapter that the same class lists.
fn battery_status(path: &[u16]) -> Option<BatteryStatus> {
    let device = open_device(path)?;
    let tag = query_tag(&device)?;
    query_status(&device, tag)
}

/// Opens the battery device with read and write access and full sharing, as the battery class expects. The handle lives
/// for one call.
fn open_device(path: &[u16]) -> Option<DeviceHandle> {
    // SAFETY: `path` is zero-terminated and lives across the call. The security attributes and the template handle are
    // null, which CreateFileW accepts; the other arguments are plain values.
    let handle = unsafe {
        CreateFileW(
            path.as_ptr(),
            GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            null(),
            OPEN_EXISTING,
            0,
            null_mut(),
        )
    };
    (handle != INVALID_HANDLE_VALUE).then(|| DeviceHandle(handle))
}

/// The battery tag (`IOCTL_BATTERY_QUERY_TAG`). A tag of zero (`BATTERY_TAG_INVALID`) or a failed call gives `None`.
fn query_tag(device: &DeviceHandle) -> Option<u32> {
    let mut tag = 0u32;
    let mut returned = 0u32;
    // SAFETY: no input is passed, so its size is zero. `tag` is the four-byte output and its size is passed with it.
    // `returned` is a valid out-parameter.
    let ok = unsafe {
        DeviceIoControl(
            device.0,
            IOCTL_BATTERY_QUERY_TAG,
            null(),
            0,
            (&mut tag as *mut u32).cast(),
            size_of::<u32>() as u32,
            &mut returned,
            null_mut(),
        )
    };
    (ok != 0 && tag != BATTERY_TAG_INVALID).then_some(tag)
}

/// The status of the battery (`IOCTL_BATTERY_QUERY_STATUS`) for `tag`. The wait timeout is zero, so the call returns at
/// once.
fn query_status(device: &DeviceHandle, tag: u32) -> Option<BatteryStatus> {
    let wait = BATTERY_WAIT_STATUS {
        BatteryTag: tag,
        Timeout: 0,
        PowerState: 0,
        LowCapacity: 0,
        HighCapacity: 0,
    };
    let mut status = BATTERY_STATUS::default();
    let mut returned = 0u32;
    // SAFETY: `wait` and `status` are alive across the call, and each is passed with its size, so the device writes only
    // into `status`. `returned` is a valid out-parameter.
    let ok = unsafe {
        DeviceIoControl(
            device.0,
            IOCTL_BATTERY_QUERY_STATUS,
            (&wait as *const BATTERY_WAIT_STATUS).cast(),
            size_of::<BATTERY_WAIT_STATUS>() as u32,
            (&mut status as *mut BATTERY_STATUS).cast(),
            size_of::<BATTERY_STATUS>() as u32,
            &mut returned,
            null_mut(),
        )
    };
    if ok == 0 {
        None
    } else {
        Some(BatteryStatus {
            power_state: status.PowerState,
            rate_mw: status.Rate,
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A battery with the given power-state flags and rate.
    fn battery(power_state: u32, rate_mw: i32) -> BatteryStatus {
        BatteryStatus {
            power_state,
            rate_mw,
        }
    }

    #[test]
    fn a_discharging_battery_gives_its_rate_in_watts() {
        assert_eq!(system_watts(&[battery(0, -12_500)]), Some(12.5));
    }

    #[test]
    fn a_charging_battery_gives_no_system_power() {
        assert_eq!(system_watts(&[battery(0, 8_000)]), None);
    }

    #[test]
    fn an_unknown_rate_gives_no_system_power() {
        assert_eq!(
            system_watts(&[battery(0, UNKNOWN_RATE)]),
            None,
            "the unknown rate is negative as a signed value"
        );
    }

    #[test]
    fn a_relative_rate_gives_no_system_power() {
        assert_eq!(
            system_watts(&[battery(BATTERY_CAPACITY_RELATIVE, -20)]),
            None
        );
    }

    #[test]
    fn a_relative_battery_is_left_out_beside_a_discharging_one() {
        let pair = [battery(BATTERY_CAPACITY_RELATIVE, -20), battery(0, -7_500)];
        assert_eq!(system_watts(&pair), Some(7.5));
    }

    #[test]
    fn no_battery_gives_no_system_power() {
        assert_eq!(system_watts(&[]), None);
    }

    #[test]
    fn two_discharging_batteries_add_up() {
        let pair = [battery(0, -12_500), battery(0, -7_500)];
        assert_eq!(system_watts(&pair), Some(20.0));
    }

    /// A fake of the battery devices. It counts the enumerations and the status reads, so that a test can see how often
    /// the device paths are asked for.
    #[derive(Default)]
    struct FakeBatteries {
        /// The device path and the status of each battery.
        batteries: Vec<(Vec<u16>, BatteryStatus)>,
        enumerations: u32,
        status_reads: u32,
    }

    impl BatteryDevices for FakeBatteries {
        fn paths(&mut self) -> Vec<Vec<u16>> {
            self.enumerations += 1;
            self.batteries
                .iter()
                .map(|(path, _)| path.clone())
                .collect()
        }

        fn status(&mut self, path: &[u16]) -> Option<BatteryStatus> {
            self.status_reads += 1;
            self.batteries
                .iter()
                .find(|(known, _)| known.as_slice() == path)
                .map(|(_, status)| *status)
        }
    }

    #[test]
    fn two_samples_enumerate_the_batteries_once() {
        let mut fake = FakeBatteries {
            batteries: vec![(vec![0x5C, 0], battery(0, -12_500))],
            ..FakeBatteries::default()
        };
        let mut sampler = BatterySampler::new();
        assert_eq!(sampler.sample_with(&mut fake), Some(12.5));
        assert_eq!(sampler.sample_with(&mut fake), Some(12.5));
        assert_eq!(
            fake.enumerations, 1,
            "the paths are kept after the first enumeration"
        );
        assert_eq!(
            fake.status_reads, 2,
            "each sample reads the status of the kept battery"
        );
    }

    #[test]
    fn no_battery_is_enumerated_once_until_release() {
        let mut fake = FakeBatteries::default();
        let mut sampler = BatterySampler::new();
        assert_eq!(sampler.sample_with(&mut fake), None);
        assert_eq!(sampler.sample_with(&mut fake), None);
        assert_eq!(
            fake.enumerations, 1,
            "no later tick enumerates while the absence is kept"
        );
        assert_eq!(fake.status_reads, 0, "no battery, no status read");

        sampler.release();
        assert_eq!(sampler.sample_with(&mut fake), None);
        assert_eq!(fake.enumerations, 2, "release forgets the absence");
    }

    /// Live test: a machine without a battery (a desktop, a VM) gives no value, and a battery gives a value that is not
    /// negative.
    #[test]
    fn live_battery_is_sane_or_absent() {
        let mut sampler = BatterySampler::new();
        if let Some(watts) = sampler.sample() {
            assert!(watts.is_finite() && watts >= 0.0, "got {watts}");
        }
        sampler.release();
    }
}
