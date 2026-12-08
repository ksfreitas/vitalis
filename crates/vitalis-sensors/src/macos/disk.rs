//! Volume space and physical disk counters for macOS (architecture Decision 11 and Decision 13; FR-005, FR-005a).
//!
//! The volumes are the local mounts that Finder shows: the system volume `/` and the mounts under `/Volumes/`.
//! The mount table comes from `getmntinfo` with `MNT_NOWAIT`, and the capacity and free space of each volume
//! from `statfs`. The system volume reports the shared APFS container figures, which match Finder and
//! Activity Monitor. A volume is identified by its volume UUID, read with `getattrlist`, or by `mount:<path>`
//! when the UUID cannot be read.
//!
//! The cumulative byte counters come from the IOKit registry: the `Statistics` dictionary of every
//! `IOBlockStorageDriver`. A driver below a disk image is virtual and is not a physical disk, so the image
//! I/O is not counted twice. Each physical disk is numbered in the order of its whole-disk BSD name (`disk0`,
//! `disk1`, ...). A volume maps to the disk that its mount source names, following the registry parents of
//! the media up to the driver; a system volume with no such match maps to the first internal disk. The
//! mapping is best effort: a volume without a known disk has no `physical_disk`.
//!
//! Free space is read at most once every 60 000 ms. Volumes that disappear stay in the table as disconnected,
//! as on Windows, so that the settings that refer to them keep working. The parsers, the mount filter, the
//! space policy and the disk numbering are plain functions and are tested directly. The live test runs on
//! the Mac, so its result is a run record and not a claim of this code alone.

use std::collections::{BTreeMap, BTreeSet};
use std::ffi::{c_char, c_void, CStr, CString};
use std::ptr::null;

use crate::{DiskIoCounters, DiskReading, Reason, Sampled, VolumeInfo};

/// Free space is read again after this many milliseconds (architecture Decision 11).
const SPACE_INTERVAL_MS: u64 = 60_000;

/// `MNT_LOCAL` from `sys/mount.h`: the file system is on a device of this machine.
const MNT_LOCAL: u32 = libc::MNT_LOCAL as u32;

/// Mounts at or below these paths are firmlinks, device nodes, VM storage or simulator volumes.
const EXCLUDED_PREFIXES: [&str; 4] = [
    "/dev",
    "/System/Volumes",
    "/private/var/vm",
    "/Library/Developer/CoreSimulator",
];

/// File system types that are not storage.
const PSEUDO_FS_TYPES: [&str; 4] = ["devfs", "autofs", "fdesc", "procfs"];

/// Classes of the disk image drivers. A block driver with one of these above it is a virtual disk.
const DISK_IMAGE_CLASSES: [&CStr; 4] = [
    c"AppleDiskImagesController",
    c"IOHDIXController",
    c"IOHDIXHDDriveInKernel",
    c"IODiskImageBlockStorageDeviceInKernel",
];

/// The registry is walked up to this many parents, which is far above the depth of any real tree.
const MAX_REGISTRY_HOPS: usize = 64;

/// The reply buffer of `getattrlist`. The name is at most 255 bytes and the UUID 16, so this is ample.
const ATTR_BUFFER_BYTES: usize = 1024;

/// `KERN_SUCCESS` from `mach/kern_return.h`.
const KERN_SUCCESS: i32 = 0;

/// `kCFStringEncodingUTF8`.
const K_CF_STRING_ENCODING_UTF8: u32 = 0x0800_0100;

/// `kCFNumberSInt64Type`. CFNumberType is a CFIndex, which is `isize` on 64-bit macOS.
const K_CF_NUMBER_SINT64_TYPE: isize = 4;

#[allow(non_snake_case)]
#[link(name = "IOKit", kind = "framework")]
extern "C" {
    // Same signatures as `ioreport::sys`, which the clashing_extern_declarations lint requires.
    fn IOServiceMatching(name: *const c_char) -> *const c_void;
    fn IOServiceGetMatchingServices(
        main_port: u32,
        matching: *const c_void,
        existing: *mut u32,
    ) -> i32;
    fn IOIteratorNext(iterator: u32) -> u32;
    fn IOObjectRelease(object: u32) -> i32;
    fn IOObjectConformsTo(object: u32, class_name: *const c_char) -> u8;
    fn IORegistryEntryGetParentEntry(entry: u32, plane: *const c_char, parent: *mut u32) -> i32;
    fn IORegistryEntryGetRegistryEntryID(entry: u32, entry_id: *mut u64) -> i32;
    fn IORegistryEntryCreateCFProperty(
        entry: u32,
        key: *const c_void,
        allocator: *const c_void,
        options: u32,
    ) -> *const c_void;
}

#[allow(non_snake_case)]
#[link(name = "CoreFoundation", kind = "framework")]
extern "C" {
    fn CFRelease(value: *const c_void);
    fn CFGetTypeID(value: *const c_void) -> usize;
    fn CFBooleanGetTypeID() -> usize;
    fn CFNumberGetTypeID() -> usize;
    fn CFStringGetTypeID() -> usize;
    fn CFDictionaryGetTypeID() -> usize;
    fn CFBooleanGetValue(value: *const c_void) -> u8;
    fn CFNumberGetValue(number: *const c_void, the_type: isize, value_ptr: *mut c_void) -> u8;
    fn CFStringCreateWithCString(
        allocator: *const c_void,
        text: *const c_char,
        encoding: u32,
    ) -> *const c_void;
    fn CFStringGetCString(
        text: *const c_void,
        buffer: *mut c_char,
        buffer_size: isize,
        encoding: u32,
    ) -> u8;
    fn CFDictionaryGetValue(dictionary: *const c_void, key: *const c_void) -> *const c_void;
}

/// Reads volume space and disk counters. The core decides how often through the flags of `sample`.
pub struct DiskSampler {
    /// The volumes seen since the process started, keyed by id.
    table: VolumeTable,
    /// The physical disks, numbered by the last enumeration.
    disks: DiskMap,
    /// The monotonic time of the last space read. None after the start, after `invalidate`, and after a
    /// probe, which has no clock: the next `sample` then reads the space again.
    space_read_at_ms: Option<u64>,
    /// True until the first enumeration and after `invalidate`: the next call enumerates the volumes.
    stale: bool,
}

impl Default for DiskSampler {
    fn default() -> Self {
        Self::new()
    }
}

impl DiskSampler {
    /// A sampler that enumerates the volumes on its first call.
    pub fn new() -> Self {
        DiskSampler {
            table: VolumeTable::default(),
            disks: DiskMap::default(),
            space_read_at_ms: None,
            stale: true,
        }
    }

    /// Forgets the cached volumes and the space read, so that the next call reads them again.
    pub fn invalidate(&mut self) {
        self.stale = true;
        self.space_read_at_ms = None;
    }

    /// Enumerates the volumes now. Returns the status and every known volume, connected or not.
    pub fn probe(&mut self) -> (Sampled<()>, Vec<VolumeInfo>) {
        let status = self.refresh(None);
        (status, self.table.volumes())
    }

    /// Reads the requested parts. With `want_space` the free space is read again when it is due (at most
    /// once every 60 000 ms); with `want_io` the cumulative counters of the physical disks that hold a
    /// connected volume are read. Parts that were not requested come back empty.
    pub fn sample(
        &mut self,
        want_space: bool,
        want_io: bool,
        now_mono_ms: u64,
    ) -> Sampled<DiskReading> {
        if self.stale || (want_space && space_is_due(self.space_read_at_ms, now_mono_ms)) {
            self.refresh(Some(now_mono_ms))?;
        }
        let volumes = if want_space {
            self.table.volumes()
        } else {
            Vec::new()
        };
        let io = if want_io { self.counters() } else { Vec::new() };
        Ok(DiskReading { volumes, io })
    }

    /// Enumerates the volumes and the physical disks, and merges them into the table.
    fn refresh(&mut self, now_mono_ms: Option<u64>) -> Sampled<()> {
        let (found, disks) = enumerate_volumes().ok_or(Reason::NoSensor)?;
        self.table.merge(found);
        self.disks = disks;
        self.space_read_at_ms = now_mono_ms;
        self.stale = false;
        Ok(())
    }

    /// The cumulative counters of the physical disks that hold a connected volume, in disk-number order.
    fn counters(&self) -> Vec<DiskIoCounters> {
        let connected = self.table.connected_disks();
        let mut io: Vec<DiskIoCounters> = services(c"IOBlockStorageDriver")
            .iter()
            .filter_map(|driver| {
                let number = *self.disks.by_driver.get(&driver.registry_id()?)?;
                if !connected.contains(&number) {
                    return None;
                }
                let (read_bytes, write_bytes) = driver_counters(driver)?;
                Some(DiskIoCounters {
                    physical_disk: number,
                    read_bytes,
                    write_bytes,
                })
            })
            .collect();
        io.sort_by_key(|counters| counters.physical_disk);
        io
    }
}

// ---------------------------------------------------------------------------------------------
// Pure policy and parsing. These never call the system and are tested directly.
// ---------------------------------------------------------------------------------------------

/// True when `path` is `prefix` or lies below it, compared by whole path components.
fn path_is_under(path: &str, prefix: &str) -> bool {
    path.strip_prefix(prefix)
        .is_some_and(|rest| rest.is_empty() || rest.starts_with('/'))
}

/// True when a mount is one that Vitalis lists: a local mount that is the system volume `/` or sits below
/// `/Volumes/`, and that is not a pseudo file system or under an excluded path.
fn is_monitored_mount(path: &str, fs_type: &str, flags: u32) -> bool {
    if (flags & MNT_LOCAL) == 0 || PSEUDO_FS_TYPES.contains(&fs_type) {
        return false;
    }
    if EXCLUDED_PREFIXES
        .iter()
        .any(|prefix| path_is_under(path, prefix))
    {
        return false;
    }
    path == "/"
        || path
            .strip_prefix("/Volumes/")
            .is_some_and(|name| !name.is_empty())
}

/// The whole-disk BSD name of a mount source, for example `disk3` for `/dev/disk3s1s1`. None for a source
/// that is not a disk partition, such as `map auto_home` or a network share.
fn whole_disk_name(source: &str) -> Option<String> {
    let device = source.strip_prefix("/dev/").unwrap_or(source);
    let digits = device.strip_prefix("disk")?;
    let number_len = digits.bytes().take_while(u8::is_ascii_digit).count();
    if number_len == 0 {
        return None;
    }
    let rest = &digits[number_len..];
    // Only partition suffixes (`s<number>`, one or more) may follow the number.
    let partitions_ok = rest.is_empty()
        || rest.strip_prefix('s').is_some_and(|tail| {
            tail.split('s')
                .all(|part| !part.is_empty() && part.bytes().all(|byte| byte.is_ascii_digit()))
        });
    partitions_ok.then(|| device[..4 + number_len].to_owned())
}

/// The number of a whole-disk name: `disk3` gives 3.
fn disk_number(name: &str) -> Option<u32> {
    name.strip_prefix("disk")?.parse().ok()
}

/// True when free space is due: it was never read, or it was read at least [`SPACE_INTERVAL_MS`] ago. A
/// clock that went backwards does not make it due.
fn space_is_due(last_read_ms: Option<u64>, now_mono_ms: u64) -> bool {
    match last_read_ms {
        None => true,
        Some(last) => now_mono_ms.saturating_sub(last) >= SPACE_INTERVAL_MS,
    }
}

/// The id of a volume: its UUID, or `mount:<path>` when the UUID cannot be read.
fn volume_id(uuid: Option<String>, mount: &str) -> String {
    uuid.unwrap_or_else(|| format!("mount:{mount}"))
}

/// The name of a volume. The system volume takes its label, else its mount path. Any other volume takes the
/// last part of its mount path, which is the name Finder shows for a mount under `/Volumes/`.
fn volume_name(mount: &str, label: Option<String>) -> String {
    if mount == "/" {
        return label.unwrap_or_else(|| mount.to_owned());
    }
    mount
        .rsplit('/')
        .next()
        .filter(|part| !part.is_empty())
        .map_or_else(|| mount.to_owned(), str::to_owned)
}

/// Where a volume's disk is: the disk named by its mount source, or for the system volume the first internal
/// disk when that name is unknown.
fn disk_for_volume(system: bool, source_disk: Option<&str>, disks: &DiskMap) -> Option<u32> {
    source_disk
        .and_then(|name| disks.by_media.get(name).copied())
        .or(if system { disks.first_internal } else { None })
}

/// Reads a little-endian u32 at `at`, or None when the bytes are too short.
fn read_u32(bytes: &[u8], at: usize) -> Option<u32> {
    bytes
        .get(at..)?
        .first_chunk::<4>()
        .map(|chunk| u32::from_le_bytes(*chunk))
}

/// Reads a little-endian i32 at `at`, or None when the bytes are too short.
fn read_i32(bytes: &[u8], at: usize) -> Option<i32> {
    bytes
        .get(at..)?
        .first_chunk::<4>()
        .map(|chunk| i32::from_le_bytes(*chunk))
}

/// The text of a `attrreference_t` at `at` (an offset and a length, the offset counted from the reference),
/// or None when it is out of range or empty.
fn name_reference(reply: &[u8], at: usize) -> Option<String> {
    let data_offset = read_i32(reply, at)?;
    let length = usize::try_from(read_u32(reply, at + 4)?).ok()?;
    let start = i64::try_from(at)
        .ok()?
        .checked_add(i64::from(data_offset))?;
    let start = usize::try_from(start).ok()?;
    let data = reply.get(start..start.checked_add(length)?)?;
    let name = data.split(|&byte| byte == 0).next().unwrap_or_default();
    let text = String::from_utf8_lossy(name).into_owned();
    (!text.is_empty()).then_some(text)
}

/// The UUID at `at` in text form, or None when it is out of range or all zero (no UUID).
fn uuid_at(reply: &[u8], at: usize) -> Option<String> {
    let bytes: &[u8; 16] = reply.get(at..)?.first_chunk::<16>()?;
    if bytes.iter().all(|&byte| byte == 0) {
        return None;
    }
    Some(format_uuid(bytes))
}

/// The text form of a UUID, 8-4-4-4-12 in upper-case hexadecimal.
fn format_uuid(bytes: &[u8; 16]) -> String {
    let hex = |range: std::ops::Range<usize>| -> String {
        bytes[range]
            .iter()
            .map(|byte| format!("{byte:02X}"))
            .collect()
    };
    format!(
        "{}-{}-{}-{}-{}",
        hex(0..4),
        hex(4..6),
        hex(6..8),
        hex(8..10),
        hex(10..16)
    )
}

/// Reads the name and the UUID out of a `getattrlist` reply that asked for `ATTR_VOL_INFO`, `ATTR_VOL_NAME`
/// and `ATTR_VOL_UUID`. The reply starts with its own length, then the name reference (at offset 4), then the
/// 16-byte UUID (at offset 12); the name bytes follow the fixed part. Either value is None when absent.
fn parse_volume_attributes(reply: &[u8]) -> (Option<String>, Option<String>) {
    let Some(length) = read_u32(reply, 0).and_then(|value| usize::try_from(value).ok()) else {
        return (None, None);
    };
    let Some(reply) = reply.get(..length) else {
        return (None, None);
    };
    (name_reference(reply, 4), uuid_at(reply, 12))
}

/// The table of known volumes. A volume that is not found in an enumeration stays here as disconnected, with
/// its last mount, name, size and disk, so that the settings that refer to its id keep working.
#[derive(Debug, Default)]
struct VolumeTable {
    known: BTreeMap<String, VolumeInfo>,
}

impl VolumeTable {
    /// Records one enumeration. The volumes found become connected with their new values; every other known
    /// volume becomes disconnected and loses its free space but keeps the rest.
    fn merge(&mut self, found: Vec<VolumeInfo>) {
        let present: BTreeSet<String> = found.iter().map(|volume| volume.id.clone()).collect();
        for volume in self.known.values_mut() {
            if !present.contains(&volume.id) {
                volume.connected = false;
                volume.free_bytes = None;
            }
        }
        for mut volume in found {
            volume.connected = true;
            self.known.insert(volume.id.clone(), volume);
        }
    }

    /// Every known volume in id order, connected or not.
    fn volumes(&self) -> Vec<VolumeInfo> {
        self.known.values().cloned().collect()
    }

    /// The physical disks of the connected volumes, each once and in number order.
    fn connected_disks(&self) -> BTreeSet<u32> {
        self.known
            .values()
            .filter(|volume| volume.connected)
            .filter_map(|volume| volume.physical_disk)
            .collect()
    }
}

/// One whole-disk media found in the registry, with the physical driver it leads to.
#[derive(Debug, Clone, PartialEq, Eq)]
struct MediaWalk {
    /// The whole-disk BSD name, for example `disk0`. An APFS container shows its own name here too.
    media: String,
    /// The registry entry ID of the nearest block storage driver above the media.
    driver_id: u64,
    /// The number of parents between the media and that driver.
    depth: usize,
    /// True when the media is neither removable nor ejectable.
    internal: bool,
    /// True when a disk image driver is among the ancestors, so the disk is virtual.
    is_virtual: bool,
}

/// The physical disks of the machine.
#[derive(Debug, Default, Clone, PartialEq, Eq)]
pub(super) struct DiskMap {
    /// The physical disk number of each physical block storage driver, by registry entry ID.
    pub(super) by_driver: BTreeMap<u64, u32>,
    /// The physical disk number of each whole-disk BSD name that leads to a physical driver.
    by_media: BTreeMap<String, u32>,
    /// The first internal physical disk, if any.
    first_internal: Option<u32>,
}

/// Numbers the physical disks 0, 1, 2 and so on, in the order of the whole-disk name nearest to each driver.
/// The media that lead to virtual drivers are left out, and the other media map to their driver's number.
fn number_disks(walks: &[MediaWalk]) -> DiskMap {
    // The whole disk nearest to each physical driver stands for it: the fewest parents, then the lowest name.
    let mut representatives: BTreeMap<u64, &MediaWalk> = BTreeMap::new();
    for walk in walks.iter().filter(|walk| !walk.is_virtual) {
        let entry = representatives.entry(walk.driver_id).or_insert(walk);
        if (walk.depth, &walk.media) < (entry.depth, &entry.media) {
            *entry = walk;
        }
    }
    let mut order: Vec<(u64, &MediaWalk)> = representatives.into_iter().collect();
    order.sort_by_key(|(driver_id, walk)| {
        (disk_number(&walk.media).unwrap_or(u32::MAX), *driver_id)
    });

    let mut map = DiskMap::default();
    for (index, (driver_id, walk)) in order.iter().enumerate() {
        let number = u32::try_from(index).unwrap_or(u32::MAX);
        map.by_driver.insert(*driver_id, number);
        if walk.internal && map.first_internal.is_none() {
            map.first_internal = Some(number);
        }
    }
    for walk in walks.iter().filter(|walk| !walk.is_virtual) {
        if let Some(number) = map.by_driver.get(&walk.driver_id) {
            map.by_media.insert(walk.media.clone(), *number);
        }
    }
    map
}

/// The free space of a volume and the mount source that `statfs` reports for it.
struct Space {
    total: u64,
    available: u64,
    source: String,
}

/// One entry of the mount table.
struct Mount {
    path: String,
    fs_type: String,
    flags: u32,
}

/// The text of a zero-terminated C array, read up to the first zero byte.
fn c_text(bytes: &[c_char]) -> String {
    let text: Vec<u8> = bytes
        .iter()
        .take_while(|&&byte| byte != 0)
        .map(|&byte| byte as u8)
        .collect();
    String::from_utf8_lossy(&text).into_owned()
}

// ---------------------------------------------------------------------------------------------
// System calls. Each unsafe call sits in a small function with its SAFETY reason.
// ---------------------------------------------------------------------------------------------

/// Lists the mounts. None when the mount table cannot be read.
fn mount_table() -> Option<Vec<Mount>> {
    let mut table: *mut libc::statfs = std::ptr::null_mut();
    // SAFETY: getmntinfo stores in `table` a pointer to its own static table and returns the number of its
    // entries. The entries are copied below, before any other mount call, and the table is not freed.
    let count = unsafe { libc::getmntinfo(&mut table, libc::MNT_NOWAIT) };
    if count <= 0 || table.is_null() {
        return None;
    }
    let count = usize::try_from(count).ok()?;
    // SAFETY: `table` points to `count` statfs entries, as getmntinfo reported them.
    let entries = unsafe { std::slice::from_raw_parts(table, count) };
    Some(
        entries
            .iter()
            .map(|entry| Mount {
                path: c_text(&entry.f_mntonname),
                fs_type: c_text(&entry.f_fstypename),
                flags: entry.f_flags,
            })
            .collect(),
    )
}

/// The capacity, the free bytes for the caller and the mount source of a mount path, from `statfs`.
fn statfs_of(path: &str) -> Option<Space> {
    let path = CString::new(path).ok()?;
    // SAFETY: statfs is plain data, so an all-zero value is valid, and `statfs` overwrites it on success.
    let mut buffer: libc::statfs = unsafe { std::mem::zeroed() };
    // SAFETY: `path` is NUL-terminated and `buffer` is a valid statfs out-parameter.
    if unsafe { libc::statfs(path.as_ptr(), &mut buffer) } != 0 {
        return None;
    }
    let block = u64::from(buffer.f_bsize);
    Some(Space {
        total: buffer.f_blocks.saturating_mul(block),
        available: buffer.f_bavail.saturating_mul(block),
        source: c_text(&buffer.f_mntfromname),
    })
}

/// The volume name and UUID of a mount path, from `getattrlist`. Each is None when it cannot be read.
fn volume_attributes(path: &str) -> (Option<String>, Option<String>) {
    let Ok(path) = CString::new(path) else {
        return (None, None);
    };
    let mut request = libc::attrlist {
        bitmapcount: libc::ATTR_BIT_MAP_COUNT,
        reserved: 0,
        commonattr: 0,
        volattr: libc::ATTR_VOL_INFO | libc::ATTR_VOL_NAME | libc::ATTR_VOL_UUID,
        dirattr: 0,
        fileattr: 0,
        forkattr: 0,
    };
    let mut buffer = [0u8; ATTR_BUFFER_BYTES];
    // SAFETY: `path` is NUL-terminated, `request` is a valid attrlist for the call, and `buffer` is writable
    // for its whole length, which is the size the call is given. The options are 0.
    let status = unsafe {
        libc::getattrlist(
            path.as_ptr(),
            (&mut request as *mut libc::attrlist).cast(),
            buffer.as_mut_ptr().cast(),
            buffer.len(),
            0,
        )
    };
    if status != 0 {
        return (None, None);
    }
    parse_volume_attributes(&buffer)
}

/// True when a CoreFoundation object is of the given kind. A null pointer is not.
#[derive(Clone, Copy)]
enum CfKind {
    Boolean,
    Number,
    String,
    Dictionary,
}

fn is_kind(value: *const c_void, kind: CfKind) -> bool {
    if value.is_null() {
        return false;
    }
    // SAFETY: the caller passes a live CoreFoundation object or a borrowed one that is still alive, and
    // CFGetTypeID only inspects it.
    let actual = unsafe { CFGetTypeID(value) };
    // SAFETY: the type getters have no preconditions.
    let expected = unsafe {
        match kind {
            CfKind::Boolean => CFBooleanGetTypeID(),
            CfKind::Number => CFNumberGetTypeID(),
            CfKind::String => CFStringGetTypeID(),
            CfKind::Dictionary => CFDictionaryGetTypeID(),
        }
    };
    actual == expected
}

/// A retained CoreFoundation object, released on drop.
struct CfObject(*const c_void);

impl CfObject {
    /// Takes ownership of a value a Create or Copy function returned, or None for null.
    fn from_raw(value: *const c_void) -> Option<CfObject> {
        if value.is_null() {
            None
        } else {
            Some(CfObject(value))
        }
    }
}

impl Drop for CfObject {
    fn drop(&mut self) {
        // SAFETY: the object was retained by the call that created it, and this is its only release.
        unsafe { CFRelease(self.0) };
    }
}

/// A CFString made from a C string literal.
fn cf_string(text: &CStr) -> Option<CfObject> {
    // SAFETY: `text` is NUL-terminated, and a null allocator selects the default one. The result is retained
    // and released through CfObject.
    let created =
        unsafe { CFStringCreateWithCString(null(), text.as_ptr(), K_CF_STRING_ENCODING_UTF8) };
    CfObject::from_raw(created)
}

/// The value of a CFNumber as an unsigned 64-bit integer, or None for another type or a negative value.
fn number_value(value: *const c_void) -> Option<u64> {
    if !is_kind(value, CfKind::Number) {
        return None;
    }
    let mut out: i64 = 0;
    // SAFETY: `value` is a CFNumber (checked above), and `out` is a writable i64 for kCFNumberSInt64Type.
    let converted = unsafe {
        CFNumberGetValue(
            value,
            K_CF_NUMBER_SINT64_TYPE,
            (&mut out as *mut i64).cast(),
        )
    };
    if converted == 0 {
        return None;
    }
    u64::try_from(out).ok()
}

/// The value of a CFBoolean, or None for another type.
fn bool_value(value: *const c_void) -> Option<bool> {
    if !is_kind(value, CfKind::Boolean) {
        return None;
    }
    // SAFETY: `value` is a CFBoolean (checked above).
    Some(unsafe { CFBooleanGetValue(value) } != 0)
}

/// The text of a CFString as UTF-8, or None for another type or text that does not fit.
fn string_value(value: *const c_void) -> Option<String> {
    if !is_kind(value, CfKind::String) {
        return None;
    }
    let mut buffer: [c_char; 256] = [0; 256];
    // SAFETY: `value` is a CFString (checked above), and the buffer length is passed in bytes.
    let ok = unsafe {
        CFStringGetCString(
            value,
            buffer.as_mut_ptr(),
            buffer.len() as isize,
            K_CF_STRING_ENCODING_UTF8,
        )
    };
    if ok == 0 {
        return None;
    }
    // SAFETY: a successful CFStringGetCString writes a NUL-terminated string into the buffer.
    let text = unsafe { CStr::from_ptr(buffer.as_ptr()) };
    text.to_str().ok().map(str::to_owned)
}

/// The number stored under `key` in a CFDictionary. The value is borrowed, so it is not released here.
fn dictionary_number(dictionary: *const c_void, key: &CStr) -> Option<u64> {
    if !is_kind(dictionary, CfKind::Dictionary) {
        return None;
    }
    let key = cf_string(key)?;
    // SAFETY: `dictionary` is a live CFDictionary (checked above) and `key` is a live CFString. The returned
    // value is borrowed from the dictionary, and it is only read here.
    let value = unsafe { CFDictionaryGetValue(dictionary, key.0) };
    number_value(value)
}

/// An IOKit registry entry or iterator, released on drop. Zero is no object.
pub(super) struct IoObject(pub(super) u32);

impl Drop for IoObject {
    fn drop(&mut self) {
        if self.0 != 0 {
            // SAFETY: the object was returned by an IOKit call that retains it for the caller, and this is its
            // only release.
            unsafe { IOObjectRelease(self.0) };
        }
    }
}

impl IoObject {
    /// The parent of this entry in the IOService plane, or None at the root.
    pub(super) fn parent(&self) -> Option<IoObject> {
        let mut parent: u32 = 0;
        // SAFETY: `self.0` is a live registry entry, the plane name is a C string literal, and `parent` is a
        // valid out-parameter. The parent is retained for the caller, and it is released through IoObject.
        let status =
            unsafe { IORegistryEntryGetParentEntry(self.0, c"IOService".as_ptr(), &mut parent) };
        if status == KERN_SUCCESS && parent != 0 {
            Some(IoObject(parent))
        } else {
            None
        }
    }

    /// The registry entry ID, which identifies the entry for the whole time it is registered.
    pub(super) fn registry_id(&self) -> Option<u64> {
        let mut id: u64 = 0;
        // SAFETY: `self.0` is a live registry entry and `id` is a valid out-parameter.
        let status = unsafe { IORegistryEntryGetRegistryEntryID(self.0, &mut id) };
        if status == KERN_SUCCESS {
            Some(id)
        } else {
            None
        }
    }

    /// True when the entry is of the class `class` or inherits from it.
    fn conforms_to(&self, class: &CStr) -> bool {
        // SAFETY: `self.0` is a live object and `class` is NUL-terminated.
        unsafe { IOObjectConformsTo(self.0, class.as_ptr()) != 0 }
    }
}

/// A registry property, retained for the caller.
fn property_value(entry: &IoObject, key: &CStr) -> Option<CfObject> {
    let key = cf_string(key)?;
    // SAFETY: `entry` is a live registry entry and `key` is a live CFString. The value is retained for the
    // caller, and it is released through CfObject.
    let value = unsafe { IORegistryEntryCreateCFProperty(entry.0, key.0, null(), 0) };
    CfObject::from_raw(value)
}

pub(super) fn property_bool(entry: &IoObject, key: &CStr) -> Option<bool> {
    let value = property_value(entry, key)?;
    bool_value(value.0)
}

fn property_string(entry: &IoObject, key: &CStr) -> Option<String> {
    let value = property_value(entry, key)?;
    string_value(value.0)
}

/// The registry entries of one class. Empty when the class cannot be matched.
pub(super) fn services(class: &CStr) -> Vec<IoObject> {
    // SAFETY: `class` is NUL-terminated. The call returns a new dictionary, which
    // IOServiceGetMatchingServices consumes whether or not it succeeds.
    let matching = unsafe { IOServiceMatching(class.as_ptr()) };
    if matching.is_null() {
        return Vec::new();
    }
    let mut iterator: u32 = 0;
    // SAFETY: `matching` is consumed by this call, the main port 0 is the default port, and `iterator` is a
    // valid out-parameter.
    let status = unsafe { IOServiceGetMatchingServices(0, matching, &mut iterator) };
    if status != KERN_SUCCESS {
        return Vec::new();
    }
    let iterator = IoObject(iterator);
    let mut found = Vec::new();
    loop {
        // SAFETY: `iterator` is a live iterator owned by this function. Zero means the end of the list.
        let next = IoObject(unsafe { IOIteratorNext(iterator.0) });
        if next.0 == 0 {
            break;
        }
        found.push(next);
    }
    found
}

/// The cumulative read and write bytes of a block storage driver, from its `Statistics` dictionary.
fn driver_counters(driver: &IoObject) -> Option<(u64, u64)> {
    let statistics = property_value(driver, c"Statistics")?;
    let read = dictionary_number(statistics.0, c"Bytes (Read)")?;
    let write = dictionary_number(statistics.0, c"Bytes (Write)")?;
    Some((read, write))
}

/// Follows a whole-disk media up its parents to the nearest block storage driver, and records whether a disk
/// image sits above it. None for a partition, a media without a name, or a media with no driver above it.
fn media_walk(media: &IoObject) -> Option<MediaWalk> {
    if property_bool(media, c"Whole") != Some(true) {
        return None;
    }
    let name = property_string(media, c"BSD Name")?;
    let internal = property_bool(media, c"Removable") == Some(false)
        && property_bool(media, c"Ejectable") == Some(false);
    let mut driver: Option<(u64, usize)> = None;
    let mut is_virtual = false;
    let mut hops = 0usize;
    let mut node = media.parent();
    while let Some(current) = node {
        hops += 1;
        if hops > MAX_REGISTRY_HOPS {
            break;
        }
        if driver.is_none() && current.conforms_to(c"IOBlockStorageDriver") {
            driver = current.registry_id().map(|id| (id, hops));
        }
        if DISK_IMAGE_CLASSES
            .iter()
            .any(|class| current.conforms_to(class))
        {
            is_virtual = true;
        }
        node = current.parent();
    }
    let (driver_id, depth) = driver?;
    Some(MediaWalk {
        media: name,
        driver_id,
        depth,
        internal,
        is_virtual,
    })
}

/// Scans the registry for the physical disks and their whole-disk names.
pub(super) fn scan_disks() -> DiskMap {
    let walks: Vec<MediaWalk> = services(c"IOMedia").iter().filter_map(media_walk).collect();
    number_disks(&walks)
}

/// Lists the volumes that Vitalis monitors, with their space, and the physical disks they live on. None when
/// the mount table cannot be read.
fn enumerate_volumes() -> Option<(Vec<VolumeInfo>, DiskMap)> {
    let mounts = mount_table()?;
    let disks = scan_disks();
    let mut found: Vec<VolumeInfo> = Vec::new();
    for mount in mounts
        .iter()
        .filter(|mount| is_monitored_mount(&mount.path, &mount.fs_type, mount.flags))
    {
        let Some(space) = statfs_of(&mount.path) else {
            continue;
        };
        if space.total == 0 {
            continue;
        }
        let (label, uuid) = volume_attributes(&mount.path);
        let system = mount.path == "/";
        let id = volume_id(uuid, &mount.path);
        if found.iter().any(|volume| volume.id == id) {
            continue;
        }
        let source_disk = whole_disk_name(&space.source);
        found.push(VolumeInfo {
            name: volume_name(&mount.path, label),
            system,
            connected: true,
            total_bytes: space.total,
            free_bytes: Some(space.available),
            physical_disk: disk_for_volume(system, source_disk.as_deref(), &disks),
            id,
            mount: mount.path.clone(),
        });
    }
    Some((found, disks))
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The local flag of a mount, as getmntinfo reports it for a local file system.
    const LOCAL: u32 = MNT_LOCAL;

    fn volume(id: &str, mount: &str, disk: Option<u32>, free: u64) -> VolumeInfo {
        VolumeInfo {
            id: id.to_owned(),
            mount: mount.to_owned(),
            name: volume_name(mount, None),
            system: mount == "/",
            connected: true,
            total_bytes: 1000,
            free_bytes: Some(free),
            physical_disk: disk,
        }
    }

    fn walk(
        media: &str,
        driver_id: u64,
        depth: usize,
        internal: bool,
        is_virtual: bool,
    ) -> MediaWalk {
        MediaWalk {
            media: media.to_owned(),
            driver_id,
            depth,
            internal,
            is_virtual,
        }
    }

    /// A getattrlist reply for ATTR_VOL_INFO, ATTR_VOL_NAME and ATTR_VOL_UUID: the length, the name reference
    /// (offset 24 from the reference, which sits at 4), the UUID, then the NUL-terminated name.
    fn attributes_reply(name: &str, uuid: [u8; 16]) -> Vec<u8> {
        let mut reply = vec![0u8; 4];
        reply.extend_from_slice(&24i32.to_le_bytes());
        reply.extend_from_slice(&((name.len() + 1) as u32).to_le_bytes());
        reply.extend_from_slice(&uuid);
        reply.extend_from_slice(name.as_bytes());
        reply.push(0);
        let length = reply.len() as u32;
        reply[..4].copy_from_slice(&length.to_le_bytes());
        reply
    }

    #[test]
    fn keeps_the_system_volume_and_the_volumes_under_volumes() {
        assert!(is_monitored_mount("/", "apfs", LOCAL));
        assert!(is_monitored_mount("/Volumes/Backup", "apfs", LOCAL));
        assert!(is_monitored_mount("/Volumes/Photos Disk", "exfat", LOCAL));
    }

    #[test]
    fn drops_firmlinks_pseudo_file_systems_remote_and_simulator_mounts() {
        assert!(!is_monitored_mount("/System/Volumes/Data", "apfs", LOCAL));
        assert!(!is_monitored_mount("/System/Volumes/VM", "apfs", LOCAL));
        assert!(!is_monitored_mount("/dev", "devfs", LOCAL));
        assert!(!is_monitored_mount("/net", "autofs", LOCAL));
        assert!(!is_monitored_mount("/private/var/vm", "apfs", LOCAL));
        assert!(!is_monitored_mount(
            "/Library/Developer/CoreSimulator/Volumes/iOS",
            "apfs",
            LOCAL
        ));
        assert!(!is_monitored_mount("/Volumes", "apfs", LOCAL));
        assert!(!is_monitored_mount("/Users/someone/mnt", "apfs", LOCAL));
        assert!(
            !is_monitored_mount("/Volumes/NAS", "smbfs", 0),
            "not a local mount"
        );
    }

    #[test]
    fn whole_disk_names_drop_the_partition_suffix() {
        assert_eq!(whole_disk_name("/dev/disk3s1s1").as_deref(), Some("disk3"));
        assert_eq!(whole_disk_name("/dev/disk10s2").as_deref(), Some("disk10"));
        assert_eq!(whole_disk_name("disk0").as_deref(), Some("disk0"));
        assert_eq!(whole_disk_name("map auto_home"), None);
        assert_eq!(whole_disk_name("//server/share"), None);
        assert_eq!(whole_disk_name("/dev/disk"), None);
        assert_eq!(whole_disk_name("/dev/diskXs1"), None);
        assert_eq!(whole_disk_name("/dev/disk3s"), None);
    }

    #[test]
    fn free_space_is_read_at_most_once_a_minute() {
        assert!(space_is_due(None, 0));
        assert!(!space_is_due(Some(1_000), 1_000 + SPACE_INTERVAL_MS - 1));
        assert!(space_is_due(Some(1_000), 1_000 + SPACE_INTERVAL_MS));
        // A clock that went backwards does not force a read.
        assert!(!space_is_due(Some(5_000), 1_000));
    }

    #[test]
    fn the_volume_id_falls_back_to_the_mount_path() {
        assert_eq!(volume_id(Some("ABCD".to_owned()), "/"), "ABCD");
        assert_eq!(volume_id(None, "/Volumes/Backup"), "mount:/Volumes/Backup");
    }

    #[test]
    fn the_name_is_the_label_of_the_system_volume_and_the_last_mount_part_otherwise() {
        assert_eq!(volume_name("/", Some("Label".to_owned())), "Label");
        assert_eq!(volume_name("/", None), "/");
        assert_eq!(
            volume_name("/Volumes/Backup", Some("Ignored".to_owned())),
            "Backup"
        );
        assert_eq!(volume_name("/Volumes/Backup", None), "Backup");
    }

    #[test]
    fn reads_the_name_and_the_uuid_from_a_getattrlist_reply() {
        let uuid = [
            0x1A, 0x2B, 0x3C, 0x4D, 0x00, 0x01, 0x40, 0x00, 0x80, 0x00, 0, 0, 0, 0, 0, 0x2A,
        ];
        let reply = attributes_reply("Macintosh HD", uuid);
        assert_eq!(
            parse_volume_attributes(&reply),
            (
                Some("Macintosh HD".to_owned()),
                Some("1A2B3C4D-0001-4000-8000-00000000002A".to_owned())
            )
        );
    }

    #[test]
    fn an_all_zero_uuid_is_absent() {
        let reply = attributes_reply("Data", [0; 16]);
        assert_eq!(
            parse_volume_attributes(&reply),
            (Some("Data".to_owned()), None)
        );
    }

    #[test]
    fn a_truncated_reply_yields_nothing() {
        let reply = attributes_reply("Data", [1; 16]);
        assert_eq!(parse_volume_attributes(&reply[..10]), (None, None));
        assert_eq!(parse_volume_attributes(&[]), (None, None));
    }

    #[test]
    fn uuids_print_as_upper_case_8_4_4_4_12() {
        assert_eq!(
            format_uuid(&[0xAB; 16]),
            "ABABABAB-ABAB-ABAB-ABAB-ABABABABABAB"
        );
    }

    #[test]
    fn physical_disks_are_numbered_by_whole_disk_name_and_aliases_follow_their_driver() {
        let walks = vec![
            walk("disk10", 9, 1, false, false),
            walk("disk3", 7, 3, true, false),
            walk("disk0", 7, 1, true, false),
            walk("disk2", 8, 1, false, false),
            walk("disk8", 5, 1, false, true),
        ];
        let map = number_disks(&walks);
        assert_eq!(map.by_driver, BTreeMap::from([(7, 0), (8, 1), (9, 2)]));
        assert_eq!(map.by_media.get("disk0"), Some(&0));
        assert_eq!(
            map.by_media.get("disk3"),
            Some(&0),
            "the container shares its driver's disk"
        );
        assert_eq!(
            map.by_media.get("disk8"),
            None,
            "a disk image is not a physical disk"
        );
        assert_eq!(map.first_internal, Some(0));
    }

    #[test]
    fn volumes_map_to_their_named_disk_and_the_system_volume_falls_back_to_internal() {
        let map = number_disks(&[
            walk("disk0", 7, 1, true, false),
            walk("disk10", 9, 1, false, false),
        ]);
        assert_eq!(disk_for_volume(false, Some("disk10"), &map), Some(1));
        assert_eq!(disk_for_volume(false, Some("disk9"), &map), None);
        assert_eq!(disk_for_volume(false, None, &map), None);
        assert_eq!(disk_for_volume(true, Some("disk99"), &map), Some(0));
        assert_eq!(disk_for_volume(true, Some("disk0"), &map), Some(0));
    }

    #[test]
    fn known_volumes_stay_listed_as_disconnected() {
        let mut table = VolumeTable::default();
        table.merge(vec![
            volume("a", "/", Some(0), 400),
            volume("b", "/Volumes/Backup", Some(1), 900),
        ]);
        assert_eq!(table.connected_disks(), BTreeSet::from([0, 1]));

        // Backup is unplugged. It stays listed, disconnected, without free space, and keeps its disk.
        table.merge(vec![volume("a", "/", Some(0), 350)]);
        let unplugged = table
            .volumes()
            .into_iter()
            .find(|volume| volume.id == "b")
            .expect("the backup is still known");
        assert!(!unplugged.connected);
        assert_eq!(unplugged.free_bytes, None);
        assert_eq!(unplugged.physical_disk, Some(1));
        assert_eq!(table.connected_disks(), BTreeSet::from([0]));

        // Backup comes back under the same id.
        table.merge(vec![
            volume("a", "/", Some(0), 350),
            volume("b", "/Volumes/Backup", Some(1), 800),
        ]);
        let back = table
            .volumes()
            .into_iter()
            .find(|volume| volume.id == "b")
            .expect("the backup is known");
        assert!(back.connected);
        assert_eq!(back.free_bytes, Some(800));
    }

    #[test]
    fn invalidate_forces_enumeration_and_a_space_read() {
        let mut sampler = DiskSampler::new();
        sampler.stale = false;
        sampler.space_read_at_ms = Some(10);
        sampler.invalidate();
        assert!(sampler.stale);
        assert_eq!(sampler.space_read_at_ms, None);
    }

    /// Runs on the Mac. It reads the real mount table, statfs, getattrlist and the IOKit registry.
    #[test]
    fn live_probe_and_sample_on_this_machine() {
        let mut sampler = DiskSampler::new();
        let (status, volumes) = sampler.probe();
        assert_eq!(status, Ok(()));
        assert!(
            volumes.iter().any(|v| v.system && v.total_bytes > 0),
            "no system volume in {volumes:?}"
        );
        let reading = sampler
            .sample(true, true, 0)
            .expect("the disk source is available");
        assert!(reading
            .volumes
            .iter()
            .any(|v| v.system && v.total_bytes > 0));
        let nothing = sampler
            .sample(false, false, 1)
            .expect("an empty request is always available");
        assert!(nothing.volumes.is_empty() && nothing.io.is_empty());
    }
}
