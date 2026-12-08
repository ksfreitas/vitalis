//! The health of the solid-state disks for macOS (`DISK_HEALTH`, ADR 0013).
//!
//! The source is the NVMe SMART plug-in of IOKit (`NVMeSMARTLib`, declared in the public header
//! `IOKit/storage/nvme/NVMeSMARTLibExternal.h`). A block storage device that has one publishes the property
//! `NVMe SMART Capable`. The plug-in is created for that registry entry, its `SMARTReadData` call returns the
//! 512 byte SMART log of the NVMe specification, and the plug-in is released again. The call only reads: it sends
//! no vendor command, needs no elevation and writes nothing to the disk.
//!
//! Each block storage driver that [`super::disk`] numbers as a physical disk is walked up a few parents to the
//! entry that is SMART capable. A disk image, a network volume and a disk without the plug-in have no such entry,
//! so they get no health. The Apple SSD of an Apple silicon Mac, and NVMe drives on Intel Macs, publish it;
//! an external drive behind a USB bridge usually does not, and then the panel shows no row (fail closed).
//!
//! A SMART log is read when the Disk panel opens and again at most every ten minutes, because wear changes over
//! months. Nothing is kept open between reads, and the cached values are dropped as soon as the panel closes
//! (disabled means free). The verdict and the parsing are plain functions, tested on byte buffers.

use std::ffi::{c_void, CStr};

use super::disk::{property_bool, scan_disks, services, IoObject};
use crate::{DiskHealth, DiskHealthStatus, Sampled};

/// The SMART log is read again after this many milliseconds, at the earliest.
const INTERVAL_MS: u64 = 600_000;

/// The size of the SMART / Health Information log page (NVMe specification, log page 02h).
const SMART_LOG_BYTES: usize = 512;

/// The property that marks a registry entry that has the NVMe SMART plug-in.
const SMART_CAPABLE_KEY: &CStr = c"NVMe SMART Capable";

/// The driver's parents that are searched for the SMART capable entry. The device is the first parent, and the
/// controller of an NVMe drive on an Intel Mac is one or two above it.
const MAX_ANCESTORS: usize = 4;

/// The bits of the critical warning byte that mean the disk is failing: bit 0 (spare capacity below the
/// threshold), bit 2 (reliability degraded), bit 3 (media is read-only) and bit 4 (volatile memory backup
/// failed). Bit 1 (temperature outside the range) is not a health verdict and is left out.
const FAILING_WARNING_BITS: u8 = 0b0001_1101;

/// `KERN_SUCCESS`.
const KERN_SUCCESS: i32 = 0;

/// The health sampler: the result of the last read and the time it was taken.
#[derive(Default)]
pub struct DiskHealthSampler {
    cached: Option<(u64, Vec<DiskHealth>)>,
}

impl DiskHealthSampler {
    /// A sampler that reads on its first request.
    pub fn new() -> Self {
        Self::default()
    }

    /// The health of every disk that reports it. The log is read when no value is cached or the cached one is
    /// ten minutes old, and the cached value is returned otherwise. A machine whose disks report nothing gives
    /// an empty list.
    pub fn sample(&mut self, now_mono_ms: u64) -> Sampled<Vec<DiskHealth>> {
        self.sample_with(now_mono_ms, read_all)
    }

    /// Drops the cached value, so the next request reads again. The planner stops requesting the source when
    /// the Disk panel closes, and the caller releases then.
    pub fn release(&mut self) {
        self.cached = None;
    }

    /// [`DiskHealthSampler::sample`] with the reader injected, for the tests.
    fn sample_with(
        &mut self,
        now_mono_ms: u64,
        read: impl FnOnce() -> Vec<DiskHealth>,
    ) -> Sampled<Vec<DiskHealth>> {
        let last = self.cached.as_ref().map(|(at, _)| *at);
        if read_is_due(last, now_mono_ms) {
            self.cached = Some((now_mono_ms, read()));
        }
        Ok(self
            .cached
            .as_ref()
            .map(|(_, health)| health.clone())
            .unwrap_or_default())
    }
}

// ---------------------------------------------------------------------------------------------
// Pure policy and parsing. These never call the system and are tested directly.
// ---------------------------------------------------------------------------------------------

/// True when the SMART log has to be read: nothing is cached, ten minutes have passed, or the clock went back.
fn read_is_due(last_read_ms: Option<u64>, now_mono_ms: u64) -> bool {
    match last_read_ms {
        None => true,
        Some(last) => now_mono_ms < last || now_mono_ms - last >= INTERVAL_MS,
    }
}

/// The verdict and the used percentage of a SMART log. The log is the NVMe health information page: byte 0 is
/// the critical warning, byte 3 the available spare, byte 4 its threshold and byte 5 the percentage of the rated
/// endurance used, which the specification allows to pass 100. None when the buffer is shorter than a log page.
fn parse_smart_log(log: &[u8]) -> Option<(DiskHealthStatus, Option<u8>)> {
    if log.len() < SMART_LOG_BYTES {
        return None;
    }
    let warning = log[0];
    let spare = log[3];
    let spare_threshold = log[4];
    let used = log[5];
    // A threshold above 100 is not a percentage, so it is not compared.
    let spare_low = spare_threshold <= 100 && spare < spare_threshold;
    let status = if warning & FAILING_WARNING_BITS != 0 || spare_low {
        DiskHealthStatus::Failing
    } else {
        DiskHealthStatus::Verified
    };
    Some((status, Some(used.min(100))))
}

// ---------------------------------------------------------------------------------------------
// The IOKit plug-in. Hand-written bindings of the public headers IOCFPlugIn.h and NVMeSMARTLibExternal.h.
// ---------------------------------------------------------------------------------------------

/// `CFUUIDBytes`: a UUID as 16 bytes, passed and returned by value.
#[repr(C)]
#[derive(Clone, Copy)]
struct CfUuidBytes([u8; 16]);

/// The part of `IOCFPlugInInterface` that is used: `IUNKNOWN_C_GUTS`.
#[repr(C)]
struct PlugInVtable {
    _reserved: *mut c_void,
    query_interface:
        unsafe extern "C" fn(this: *mut c_void, iid: CfUuidBytes, out: *mut *mut c_void) -> i32,
    _add_ref: unsafe extern "C" fn(this: *mut c_void) -> u32,
    _release: unsafe extern "C" fn(this: *mut c_void) -> u32,
}

/// The part of `IONVMeSMARTInterface` that is used: `IUNKNOWN_C_GUTS`, `version` and `revision`, then
/// `SMARTReadData`, which fills a 512 byte `NVMeSMARTData`.
#[repr(C)]
struct SmartVtable {
    _reserved: *mut c_void,
    _query_interface:
        unsafe extern "C" fn(this: *mut c_void, iid: CfUuidBytes, out: *mut *mut c_void) -> i32,
    _add_ref: unsafe extern "C" fn(this: *mut c_void) -> u32,
    release: unsafe extern "C" fn(this: *mut c_void) -> u32,
    _version: u16,
    _revision: u16,
    smart_read_data: unsafe extern "C" fn(this: *mut c_void, data: *mut u8) -> i32,
}

#[allow(non_snake_case)]
#[link(name = "IOKit", kind = "framework")]
extern "C" {
    fn IOCreatePlugInInterfaceForService(
        service: u32,
        plugin_type: *const c_void,
        interface_type: *const c_void,
        interface: *mut *mut *mut PlugInVtable,
        score: *mut i32,
    ) -> i32;
    fn IODestroyPlugInInterface(interface: *mut *mut PlugInVtable) -> i32;
}

#[allow(non_snake_case)]
#[link(name = "CoreFoundation", kind = "framework")]
extern "C" {
    fn CFUUIDGetConstantUUIDWithBytes(
        allocator: *const c_void,
        b0: u8,
        b1: u8,
        b2: u8,
        b3: u8,
        b4: u8,
        b5: u8,
        b6: u8,
        b7: u8,
        b8: u8,
        b9: u8,
        b10: u8,
        b11: u8,
        b12: u8,
        b13: u8,
        b14: u8,
        b15: u8,
    ) -> *const c_void;
    fn CFUUIDGetUUIDBytes(uuid: *const c_void) -> CfUuidBytes;
}

/// A constant (never released) CFUUID from its 16 bytes.
fn constant_uuid(b: [u8; 16]) -> *const c_void {
    // SAFETY: a null allocator is the default one, and the function returns a constant that is never freed.
    unsafe {
        CFUUIDGetConstantUUIDWithBytes(
            std::ptr::null(),
            b[0],
            b[1],
            b[2],
            b[3],
            b[4],
            b[5],
            b[6],
            b[7],
            b[8],
            b[9],
            b[10],
            b[11],
            b[12],
            b[13],
            b[14],
            b[15],
        )
    }
}

/// Reads the SMART log of a SMART capable registry entry through the plug-in. None when the plug-in cannot be
/// created, does not answer the interface, or the read fails.
fn read_smart_log(service: &IoObject) -> Option<[u8; SMART_LOG_BYTES]> {
    // AA0FA6F9-C2D6-457F-B10B-59A13253292F, kIONVMeSMARTUserClientTypeID.
    let plugin_type = constant_uuid([
        0xAA, 0x0F, 0xA6, 0xF9, 0xC2, 0xD6, 0x45, 0x7F, 0xB1, 0x0B, 0x59, 0xA1, 0x32, 0x53, 0x29,
        0x2F,
    ]);
    // C244E858-109C-11D4-91D4-0050E4C6426F, kIOCFPlugInInterfaceID.
    let plugin_interface = constant_uuid([
        0xC2, 0x44, 0xE8, 0x58, 0x10, 0x9C, 0x11, 0xD4, 0x91, 0xD4, 0x00, 0x50, 0xE4, 0xC6, 0x42,
        0x6F,
    ]);
    // CCD1DB19-FD9A-4DAF-BF95-12454B230AB6, kIONVMeSMARTInterfaceID.
    let smart_interface = constant_uuid([
        0xCC, 0xD1, 0xDB, 0x19, 0xFD, 0x9A, 0x4D, 0xAF, 0xBF, 0x95, 0x12, 0x45, 0x4B, 0x23, 0x0A,
        0xB6,
    ]);

    let mut plug: *mut *mut PlugInVtable = std::ptr::null_mut();
    let mut score: i32 = 0;
    // SAFETY: `service` is a live registry entry, the UUIDs are constants, and `plug` and `score` are valid
    // out-parameters. On success the plug-in is retained for the caller and is destroyed below.
    let status = unsafe {
        IOCreatePlugInInterfaceForService(
            service.0,
            plugin_type,
            plugin_interface,
            &mut plug,
            &mut score,
        )
    };
    if status != KERN_SUCCESS || plug.is_null() {
        return None;
    }

    let mut log = [0u8; SMART_LOG_BYTES];
    let mut smart: *mut *mut SmartVtable = std::ptr::null_mut();
    // SAFETY: `plug` is the live plug-in created above, so `*plug` is its vtable. QueryInterface fills `smart`
    // with a retained interface on success, which is released below. `smart_interface` is a live constant.
    let queried = unsafe {
        let vtable = &**plug;
        (vtable.query_interface)(
            plug.cast(),
            CFUUIDGetUUIDBytes(smart_interface),
            std::ptr::addr_of_mut!(smart).cast(),
        )
    };
    let mut read = false;
    if queried == 0 && !smart.is_null() {
        // SAFETY: `smart` is a live NVMe SMART interface, so `*smart` is its vtable, and `log` is a writable
        // buffer of the 512 bytes that SMARTReadData fills. The interface is released once, here.
        unsafe {
            let vtable = &**smart;
            read = (vtable.smart_read_data)(smart.cast(), log.as_mut_ptr()) == KERN_SUCCESS;
            (vtable.release)(smart.cast());
        }
    }
    // SAFETY: `plug` is the plug-in created above, and it is destroyed once.
    unsafe { IODestroyPlugInInterface(plug) };
    read.then_some(log)
}

/// The first of the driver's parents that has the NVMe SMART plug-in.
fn smart_capable_ancestor(driver: &IoObject) -> Option<IoObject> {
    let mut node = driver.parent();
    for _ in 0..MAX_ANCESTORS {
        let current = node?;
        if property_bool(&current, SMART_CAPABLE_KEY) == Some(true) {
            return Some(current);
        }
        node = current.parent();
    }
    None
}

/// The health of every physical disk that reports it, in disk-number order.
fn read_all() -> Vec<DiskHealth> {
    let disks = scan_disks();
    let mut found: Vec<DiskHealth> = Vec::new();
    for driver in services(c"IOBlockStorageDriver") {
        let Some(number) = driver
            .registry_id()
            .and_then(|id| disks.by_driver.get(&id).copied())
        else {
            continue;
        };
        if found.iter().any(|health| health.physical_disk == number) {
            continue;
        }
        let Some(device) = smart_capable_ancestor(&driver) else {
            continue;
        };
        let Some((status, pct_used)) =
            read_smart_log(&device).and_then(|log| parse_smart_log(&log))
        else {
            continue;
        };
        found.push(DiskHealth {
            physical_disk: number,
            status,
            pct_used,
        });
    }
    found.sort_by_key(|health| health.physical_disk);
    found
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A SMART log with the given critical warning, spare, spare threshold and percentage used.
    fn log(warning: u8, spare: u8, threshold: u8, used: u8) -> [u8; SMART_LOG_BYTES] {
        let mut log = [0u8; SMART_LOG_BYTES];
        log[0] = warning;
        log[3] = spare;
        log[4] = threshold;
        log[5] = used;
        log
    }

    fn health(disk: u32) -> DiskHealth {
        DiskHealth {
            physical_disk: disk,
            status: DiskHealthStatus::Verified,
            pct_used: Some(1),
        }
    }

    #[test]
    fn a_clean_log_is_verified_with_its_percentage_used() {
        assert_eq!(
            parse_smart_log(&log(0, 100, 10, 3)),
            Some((DiskHealthStatus::Verified, Some(3)))
        );
    }

    #[test]
    fn the_spare_may_equal_its_threshold() {
        // The Apple SSD of the development machine reports 99 for both.
        assert_eq!(
            parse_smart_log(&log(0, 99, 99, 0)),
            Some((DiskHealthStatus::Verified, Some(0)))
        );
    }

    #[test]
    fn a_spare_below_its_threshold_is_failing() {
        assert_eq!(
            parse_smart_log(&log(0, 8, 10, 40)),
            Some((DiskHealthStatus::Failing, Some(40)))
        );
    }

    #[test]
    fn each_failing_warning_bit_is_failing() {
        for bit in [0u8, 2, 3, 4] {
            assert_eq!(
                parse_smart_log(&log(1 << bit, 100, 10, 0)).map(|read| read.0),
                Some(DiskHealthStatus::Failing),
                "bit {bit}"
            );
        }
    }

    #[test]
    fn the_temperature_warning_alone_is_not_a_health_failure() {
        assert_eq!(
            parse_smart_log(&log(0b10, 100, 10, 0)).map(|read| read.0),
            Some(DiskHealthStatus::Verified)
        );
    }

    #[test]
    fn a_threshold_that_is_not_a_percentage_is_not_compared() {
        assert_eq!(
            parse_smart_log(&log(0, 0, 200, 0)).map(|read| read.0),
            Some(DiskHealthStatus::Verified)
        );
    }

    #[test]
    fn the_percentage_used_stops_at_100() {
        assert_eq!(
            parse_smart_log(&log(0, 100, 10, 254)).and_then(|r| r.1),
            Some(100)
        );
    }

    #[test]
    fn a_buffer_shorter_than_a_log_page_is_nothing() {
        assert_eq!(parse_smart_log(&[]), None);
        assert_eq!(parse_smart_log(&[0u8; SMART_LOG_BYTES - 1]), None);
    }

    #[test]
    fn the_log_is_read_at_most_every_ten_minutes() {
        assert!(read_is_due(None, 0));
        assert!(!read_is_due(Some(1_000), 1_000 + INTERVAL_MS - 1));
        assert!(read_is_due(Some(1_000), 1_000 + INTERVAL_MS));
        assert!(
            read_is_due(Some(5_000), 4_000),
            "a clock that went back reads again"
        );
    }

    #[test]
    fn the_sampler_reads_once_and_serves_the_cache_until_it_is_due() {
        let mut sampler = DiskHealthSampler::new();
        let mut reads = 0;
        let mut read = |disk| {
            reads += 1;
            vec![health(disk)]
        };
        assert_eq!(sampler.sample_with(0, || read(0)), Ok(vec![health(0)]));
        assert_eq!(sampler.sample_with(60_000, || read(1)), Ok(vec![health(0)]));
        assert_eq!(
            sampler.sample_with(INTERVAL_MS, || read(2)),
            Ok(vec![health(2)])
        );
        assert_eq!(reads, 2);
    }

    #[test]
    fn a_release_forgets_the_cache_so_the_next_request_reads_again() {
        let mut sampler = DiskHealthSampler::new();
        assert_eq!(
            sampler.sample_with(0, || vec![health(0)]),
            Ok(vec![health(0)])
        );
        sampler.release();
        assert_eq!(
            sampler.sample_with(1_000, || vec![health(1)]),
            Ok(vec![health(1)])
        );
    }

    #[test]
    fn a_machine_that_reports_nothing_gives_an_empty_list_and_is_not_read_again_at_once() {
        let mut sampler = DiskHealthSampler::new();
        let mut reads = 0;
        for now in [0, 1_000, 2_000] {
            let list = sampler.sample_with(now, || {
                reads += 1;
                Vec::new()
            });
            assert_eq!(list, Ok(Vec::new()));
        }
        assert_eq!(reads, 1);
    }

    /// The live reading on this machine. It needs the NVMe SMART plug-in, so a Mac whose disks do not publish
    /// it skips the check. The result is a run record of this Mac, not a claim of this code alone.
    #[test]
    #[ignore = "needs the NVMe SMART plug-in of a Mac whose disks publish their SMART log"]
    fn live_read_on_this_machine() {
        let list = read_all();
        if list.is_empty() {
            eprintln!("no disk reports its SMART log here, so the live check is skipped");
            return;
        }
        for entry in &list {
            assert!(entry.pct_used.is_some_and(|used| used <= 100));
        }
        let mut disks: Vec<u32> = list.iter().map(|health| health.physical_disk).collect();
        disks.dedup();
        assert_eq!(disks.len(), list.len(), "one entry per physical disk");
    }
}
