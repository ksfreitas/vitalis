//! Volume space and physical disk counters for Windows (architecture Decision 13; FR-005, FR-005a).
//!
//! A volume is identified by its GUID path (`\\?\Volume{...}\`), which does not change with the drive
//! letter. Free space comes from `GetDiskFreeSpaceExW`. Cumulative read and write bytes come from
//! `IOCTL_DISK_PERFORMANCE` on `\\.\PhysicalDriveN`, and the volume-to-disk map from
//! `IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS`. Every handle is opened with desired access 0, which the
//! spike (T054) showed is enough without elevation. Handles live only for the duration of one call.
//!
//! The parsers and the volume table never call Windows, so they are tested directly. A volume that is
//! not found in an enumeration stays in the table as disconnected, so the settings keep its disk.

use std::collections::{BTreeMap, BTreeSet};
use std::mem::{offset_of, size_of};
use std::ptr::{null, null_mut};

use windows_sys::Win32::Foundation::{
    CloseHandle, GetLastError, ERROR_MORE_DATA, ERROR_NO_MORE_FILES, HANDLE, INVALID_HANDLE_VALUE,
};
use windows_sys::Win32::Storage::FileSystem::{
    CreateFileW, FindFirstVolumeW, FindNextVolumeW, FindVolumeClose, GetDiskFreeSpaceExW,
    GetDriveTypeW, GetVolumeInformationW, GetVolumePathNamesForVolumeNameW, FILE_SHARE_DELETE,
    FILE_SHARE_READ, FILE_SHARE_WRITE, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, OPEN_EXISTING,
};
use windows_sys::Win32::System::Ioctl::{
    DISK_EXTENT, DISK_PERFORMANCE, IOCTL_DISK_PERFORMANCE, VOLUME_DISK_EXTENTS,
};
use windows_sys::Win32::System::SystemInformation::GetWindowsDirectoryW;
use windows_sys::Win32::System::IO::DeviceIoControl;

use crate::{DiskIoCounters, DiskReading, Reason, Sampled, VolumeInfo};

/// `GetDriveTypeW` results (WinBase.h) that Vitalis monitors. Every other type is skipped.
const DRIVE_REMOVABLE: u32 = 2;
const DRIVE_FIXED: u32 = 3;

/// Desired access 0 with full sharing: enough for the volume extents and the disk counters (T054).
const QUERY_ACCESS: u32 = 0;
const SHARE_ALL: u32 = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

/// The prefix of every volume GUID path.
const VOLUME_PREFIX: &str = r"\\?\Volume{";

/// Byte offset of the first extent in a VOLUME_DISK_EXTENTS reply, and the size of one extent.
const EXTENTS_OFFSET: usize = offset_of!(VOLUME_DISK_EXTENTS, Extents);
const EXTENT_SIZE: usize = size_of::<DISK_EXTENT>();
// The tests build replies with these offsets, so a binding change must fail the build.
const _: () = assert!(EXTENTS_OFFSET == 8 && EXTENT_SIZE == 24);
const _: () = assert!(offset_of!(DISK_PERFORMANCE, BytesRead) == 0);
const _: () = assert!(offset_of!(DISK_PERFORMANCE, BytesWritten) == 8);
const _: () = assert!(offset_of!(DISK_PERFORMANCE, StorageDeviceNumber) == 64);

/// The counters of one IOCTL_DISK_PERFORMANCE reply.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct DiskPerformance {
    read_bytes: u64,
    write_bytes: u64,
    device_number: u32,
}

/// The volumes seen since the process started, keyed by id. A volume that is not found in an
/// enumeration stays here as disconnected, with its last mount, name, size and disk, so that the
/// settings that refer to its id keep working when it comes back.
#[derive(Debug, Default)]
struct VolumeTable {
    known: BTreeMap<String, VolumeInfo>,
}

/// Reads volume space and disk counters. The core decides how often through the flags of `sample`.
pub struct DiskSampler {
    table: VolumeTable,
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
            stale: true,
        }
    }

    /// Makes the next call enumerate the volumes again, for example after a device change.
    pub fn invalidate(&mut self) {
        self.stale = true;
    }

    /// Enumerates the volumes now. Returns the status and every known volume, connected or not.
    pub fn probe(&mut self) -> (Sampled<()>, Vec<VolumeInfo>) {
        let status = self.refresh();
        (status, self.table.volumes())
    }

    /// Reads the requested parts. With `want_space` the volumes are enumerated again and their free
    /// space is read; with `want_io` the cumulative counters of every connected volume's disk are read.
    /// Parts that were not requested come back empty. `_now_mono_ms` is not used: the core decides how
    /// often space is read (architecture Decision 11).
    pub fn sample(
        &mut self,
        want_space: bool,
        want_io: bool,
        _now_mono_ms: u64,
    ) -> Sampled<DiskReading> {
        if want_space || self.stale {
            self.refresh()?;
        }
        let volumes = if want_space {
            self.table.volumes()
        } else {
            Vec::new()
        };
        let io: Vec<DiskIoCounters> = if want_io {
            self.table
                .connected_disks()
                .into_iter()
                .filter_map(read_disk_counters)
                .collect()
        } else {
            Vec::new()
        };
        Ok(DiskReading { volumes, io })
    }

    /// Enumerates the volumes and merges them into the table.
    fn refresh(&mut self) -> Sampled<()> {
        self.apply_enumeration(enumerate_volumes())
    }

    /// Applies the result of one enumeration. A failed enumeration is `NoSensor` and leaves the table
    /// unchanged; the next call that needs the volumes enumerates again.
    fn apply_enumeration(&mut self, found: Option<Vec<VolumeInfo>>) -> Sampled<()> {
        let found = found.ok_or(Reason::NoSensor)?;
        self.table.merge(found);
        self.stale = false;
        Ok(())
    }
}

/// Physical disk numbers listed in a VOLUME_DISK_EXTENTS reply, or None when the reply is malformed.
fn parse_volume_disk_extents(bytes: &[u8]) -> Option<Vec<u32>> {
    let count = read_u32(bytes, 0)? as usize;
    let end = count
        .checked_mul(EXTENT_SIZE)?
        .checked_add(EXTENTS_OFFSET)?;
    // Checked before any allocation, so a corrupt count cannot ask for a huge vector.
    if bytes.len() < end {
        return None;
    }
    (0..count)
        .map(|index| {
            let extent = EXTENTS_OFFSET + index * EXTENT_SIZE;
            read_u32(bytes, extent + offset_of!(DISK_EXTENT, DiskNumber))
        })
        .collect()
}

/// The counters of an IOCTL_DISK_PERFORMANCE reply, or None when the reply is too short or negative.
fn parse_disk_performance(bytes: &[u8]) -> Option<DiskPerformance> {
    let read = read_i64(bytes, offset_of!(DISK_PERFORMANCE, BytesRead))?;
    let written = read_i64(bytes, offset_of!(DISK_PERFORMANCE, BytesWritten))?;
    let device_number = read_u32(bytes, offset_of!(DISK_PERFORMANCE, StorageDeviceNumber))?;
    Some(DiskPerformance {
        read_bytes: u64::try_from(read).ok()?,
        write_bytes: u64::try_from(written).ok()?,
        device_number,
    })
}

/// Reads a little-endian u32 at `at`, or None when the reply is too short.
fn read_u32(bytes: &[u8], at: usize) -> Option<u32> {
    let chunk = bytes.get(at..)?.first_chunk::<4>()?;
    Some(u32::from_le_bytes(*chunk))
}

/// Reads a little-endian i64 at `at`, or None when the reply is too short.
fn read_i64(bytes: &[u8], at: usize) -> Option<i64> {
    let chunk = bytes.get(at..)?.first_chunk::<8>()?;
    Some(i64::from_le_bytes(*chunk))
}

/// A volume GUID path in the form Windows returns (`\\?\Volume{guid}\`, with the trailing backslash and
/// lower-case hex), or None when the text is not a volume GUID path.
fn normalize_volume_guid(text: &str) -> Option<String> {
    let rest = text.strip_prefix(VOLUME_PREFIX)?;
    let guid = rest.trim_end_matches('\\').strip_suffix('}')?;
    if !is_guid(guid) {
        return None;
    }
    let guid = guid.to_ascii_lowercase();
    Some(format!("{VOLUME_PREFIX}{guid}}}\\"))
}

/// True for the 8-4-4-4-12 hexadecimal layout of a GUID.
fn is_guid(text: &str) -> bool {
    text.len() == 36
        && text.bytes().enumerate().all(|(index, byte)| match index {
            8 | 13 | 18 | 23 => byte == b'-',
            _ => byte.is_ascii_hexdigit(),
        })
}

/// True for a path of the form `X:\`, the root of a drive letter.
fn is_drive_root(path: &str) -> bool {
    matches!(path.as_bytes(), [letter, b':', b'\\'] if letter.is_ascii_alphabetic())
}

/// The mount to show for a volume: its first drive-letter path (`C:\`), else its first path, else empty.
fn select_mount(paths: &[String]) -> String {
    paths
        .iter()
        .find(|path| is_drive_root(path))
        .or_else(|| paths.first())
        .cloned()
        .unwrap_or_default()
}

/// True when the Windows directory lies under one of the volume's mount paths, compared without case.
fn is_system_volume(mounts: &[String], windows_dir: &str) -> bool {
    let directory = windows_dir.to_ascii_lowercase();
    mounts.iter().any(|mount| {
        if mount.is_empty() {
            return false;
        }
        let root = format!("{}\\", mount.trim_end_matches('\\')).to_ascii_lowercase();
        directory.starts_with(&root)
    })
}

/// True when a mount is a floppy drive letter (A: or B:), which Windows reports as removable.
fn is_floppy_mount(mounts: &[String]) -> bool {
    mounts.iter().any(|mount| {
        is_drive_root(mount) && matches!(mount.as_bytes()[0].to_ascii_uppercase(), b'A' | b'B')
    })
}

impl VolumeTable {
    /// Records one enumeration. The volumes found become connected with their new values; every other
    /// known volume becomes disconnected and loses its free space but keeps the rest.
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

// ---------------------------------------------------------------------------------------------
// Windows calls. Each unsafe call sits in a small function with its SAFETY reason.
// ---------------------------------------------------------------------------------------------

/// An open volume or disk handle, closed on drop. Only valid handles are wrapped.
struct Device(HANDLE);

impl Drop for Device {
    fn drop(&mut self) {
        // SAFETY: a Device is built only from a valid handle returned by CreateFileW, and this is its
        // only close.
        unsafe { CloseHandle(self.0) };
    }
}

/// The calling thread's last Win32 error.
fn last_code() -> u32 {
    // SAFETY: GetLastError only reads the calling thread's last error value.
    unsafe { GetLastError() }
}

/// UTF-16 with a terminating zero, as the wide-string APIs take it.
fn wide(text: &str) -> Vec<u16> {
    text.encode_utf16().chain(std::iter::once(0)).collect()
}

/// Text up to the first zero in a fixed-size UTF-16 buffer.
fn from_wide(buffer: &[u16]) -> String {
    let end = buffer
        .iter()
        .position(|&unit| unit == 0)
        .unwrap_or(buffer.len());
    String::from_utf16_lossy(&buffer[..end])
}

/// Opens a volume or disk with desired access 0 and full sharing. Returns None when it cannot be opened.
fn open_query_device(path: &str) -> Option<Device> {
    let wide_path = wide(path);
    // SAFETY: `wide_path` is zero-terminated and lives across the call. The security attributes and the
    // template handle are null, which CreateFileW accepts; the other arguments are plain values.
    let handle = unsafe {
        CreateFileW(
            wide_path.as_ptr(),
            QUERY_ACCESS,
            SHARE_ALL,
            null(),
            OPEN_EXISTING,
            0,
            null_mut(),
        )
    };
    if handle == INVALID_HANDLE_VALUE {
        None
    } else {
        Some(Device(handle))
    }
}

/// Runs a query IOCTL with no input and returns its reply, or the Win32 error code. The buffer is made of
/// u64 words so that the reply is 8-byte aligned, as the structures require.
fn ioctl_reply(device: &Device, code: u32, size: usize) -> Result<Vec<u8>, u32> {
    let mut words = vec![0u64; size.div_ceil(8)];
    let mut returned = 0u32;
    // SAFETY: the output buffer is `words`, which holds `size` bytes rounded up to 8, and `size` is passed
    // as its length. There is no input buffer and no OVERLAPPED structure.
    let ok = unsafe {
        DeviceIoControl(
            device.0,
            code,
            null(),
            0,
            words.as_mut_ptr().cast(),
            size as u32,
            &mut returned,
            null_mut(),
        )
    };
    if ok == 0 {
        return Err(last_code());
    }
    let mut bytes: Vec<u8> = words.iter().flat_map(|word| word.to_le_bytes()).collect();
    bytes.truncate((returned as usize).min(bytes.len()));
    Ok(bytes)
}

/// Physical disk numbers of a volume, or None when the volume does not answer the extents query.
fn volume_disks(id: &str) -> Option<Vec<u32>> {
    let device = open_query_device(id.trim_end_matches('\\'))?;
    // 512 bytes hold 21 extents and 4096 hold 170. A volume that needs more reports ERROR_MORE_DATA.
    for size in [512, 4096] {
        match ioctl_reply(&device, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, size) {
            Ok(reply) => return parse_volume_disk_extents(&reply),
            Err(code) if code == ERROR_MORE_DATA => continue,
            Err(_) => return None,
        }
    }
    None
}

/// The counters of disk `number` from its parsed reply, or None when the reply names another device. A
/// reused number must not be credited to the wrong disk.
fn counters_for(number: u32, perf: DiskPerformance) -> Option<DiskIoCounters> {
    (perf.device_number == number).then_some(DiskIoCounters {
        physical_disk: number,
        read_bytes: perf.read_bytes,
        write_bytes: perf.write_bytes,
    })
}

/// Cumulative counters of one physical disk, or None when the disk cannot be opened or its reply does not
/// name this disk.
fn read_disk_counters(number: u32) -> Option<DiskIoCounters> {
    let device = open_query_device(&format!(r"\\.\PhysicalDrive{number}"))?;
    let reply = ioctl_reply(
        &device,
        IOCTL_DISK_PERFORMANCE,
        size_of::<DISK_PERFORMANCE>(),
    )
    .ok()?;
    counters_for(number, parse_disk_performance(&reply)?)
}

/// The volume GUID paths the system lists, or None when the enumeration fails before its end.
fn find_volume_ids() -> Option<Vec<String>> {
    let mut first = [0u16; 128];
    // SAFETY: `first` is writable, and its length is passed in characters as the call requires.
    let find = unsafe { FindFirstVolumeW(first.as_mut_ptr(), first.len() as u32) };
    if find == INVALID_HANDLE_VALUE {
        return None;
    }
    let mut ids = vec![from_wide(&first)];
    let complete = loop {
        let mut next = [0u16; 128];
        // SAFETY: `find` is the handle FindFirstVolumeW returned and is closed after this loop. The buffer
        // length is passed in characters.
        if unsafe { FindNextVolumeW(find, next.as_mut_ptr(), next.len() as u32) } == 0 {
            // ERROR_NO_MORE_FILES is the normal end of the list. Any other error makes it incomplete.
            break last_code() == ERROR_NO_MORE_FILES;
        }
        ids.push(from_wide(&next));
    };
    // SAFETY: `find` came from FindFirstVolumeW and is closed exactly once.
    unsafe { FindVolumeClose(find) };
    complete.then_some(ids)
}

/// Mount paths of a volume (drive letters and folders). Empty when it has none or the call fails.
fn volume_mounts(id: &str) -> Vec<String> {
    let root = wide(id);
    let mut buffer = vec![0u16; 512];
    let mut needed = 0u32;
    // SAFETY: the buffer length is passed in characters, and `needed` is a valid out-parameter.
    let mut ok = unsafe {
        GetVolumePathNamesForVolumeNameW(
            root.as_ptr(),
            buffer.as_mut_ptr(),
            buffer.len() as u32,
            &mut needed,
        )
    };
    if ok == 0 && last_code() == ERROR_MORE_DATA {
        buffer = vec![0u16; needed as usize];
        // SAFETY: the buffer has the length that the previous call asked for.
        ok = unsafe {
            GetVolumePathNamesForVolumeNameW(
                root.as_ptr(),
                buffer.as_mut_ptr(),
                buffer.len() as u32,
                &mut needed,
            )
        };
    }
    if ok == 0 {
        return Vec::new();
    }
    buffer
        .split(|&unit| unit == 0)
        .filter(|part| !part.is_empty())
        .map(String::from_utf16_lossy)
        .collect()
}

/// The volume label, or an empty string when the volume has none or the call fails.
fn volume_label(id: &str) -> String {
    let root = wide(id);
    let mut label = [0u16; 261];
    // SAFETY: the label buffer length is passed in characters. The other out-parameters are optional and
    // null, which the call accepts.
    let ok = unsafe {
        GetVolumeInformationW(
            root.as_ptr(),
            label.as_mut_ptr(),
            label.len() as u32,
            null_mut(),
            null_mut(),
            null_mut(),
            null_mut(),
            0,
        )
    };
    if ok == 0 {
        String::new()
    } else {
        from_wide(&label)
    }
}

/// The drive type of a volume (`DRIVE_*`), where 0 means unknown.
fn drive_type(id: &str) -> u32 {
    let root = wide(id);
    // SAFETY: `root` is a zero-terminated wide string that lives across the call.
    unsafe { GetDriveTypeW(root.as_ptr()) }
}

/// Capacity and the free bytes available to the caller, or None when the volume has no size.
fn volume_space(id: &str) -> Option<(u64, u64)> {
    let root = wide(id);
    let (mut available, mut total, mut free) = (0u64, 0u64, 0u64);
    // SAFETY: `root` is zero-terminated, and the three out-parameters are valid u64 locations.
    let ok = unsafe { GetDiskFreeSpaceExW(root.as_ptr(), &mut available, &mut total, &mut free) };
    (ok != 0).then_some((total, available))
}

/// The Windows directory, for example `C:\WINDOWS`, or an empty string when the call fails.
fn windows_directory() -> String {
    let mut buffer = [0u16; 1024];
    // SAFETY: the buffer length is passed in characters. The call writes a zero-terminated path, or nothing.
    let length = unsafe { GetWindowsDirectoryW(buffer.as_mut_ptr(), buffer.len() as u32) };
    let length = length as usize;
    if length == 0 || length >= buffer.len() {
        String::new()
    } else {
        from_wide(&buffer[..length])
    }
}

/// Lists the volumes that Vitalis monitors: fixed or removable, with a size, and not floppy letters.
/// Returns None when the volume list cannot be read to its end.
fn enumerate_volumes() -> Option<Vec<VolumeInfo>> {
    let ids = find_volume_ids()?;
    let windows_dir = windows_directory();
    let mut found = Vec::new();
    for raw in &ids {
        let Some(id) = normalize_volume_guid(raw) else {
            continue;
        };
        let drive = drive_type(&id);
        if drive != DRIVE_FIXED && drive != DRIVE_REMOVABLE {
            continue;
        }
        let mounts = volume_mounts(&id);
        if drive == DRIVE_REMOVABLE && is_floppy_mount(&mounts) {
            continue;
        }
        // A removable slot without media has no size, so it is skipped like a zero-size volume.
        let Some((total, available)) = volume_space(&id) else {
            continue;
        };
        if total == 0 {
            continue;
        }
        let mount = select_mount(&mounts);
        let label = volume_label(&id);
        let name = if !label.is_empty() {
            label
        } else if !mount.is_empty() {
            mount.clone()
        } else {
            id.clone()
        };
        found.push(VolumeInfo {
            system: is_system_volume(&mounts, &windows_dir),
            physical_disk: volume_disks(&id).and_then(|disks| disks.first().copied()),
            id,
            mount,
            name,
            connected: true,
            total_bytes: total,
            free_bytes: Some(available),
        });
    }
    Some(found)
}

#[cfg(test)]
mod tests {
    use super::*;

    const GUID_C: &str = r"\\?\Volume{ea05d5d5-928f-4060-a36d-38e33b3a9dca}\";
    const GUID_E: &str = r"\\?\Volume{d1675f76-e851-4ee1-bcdd-771a0ee558e4}\";

    fn owned(paths: &[&str]) -> Vec<String> {
        paths.iter().map(|path| path.to_string()).collect()
    }

    fn volume(id: &str, mount: &str, disk: Option<u32>, free: u64) -> VolumeInfo {
        VolumeInfo {
            id: id.to_string(),
            mount: mount.to_string(),
            name: mount.to_string(),
            system: false,
            connected: true,
            total_bytes: 1_000_000,
            free_bytes: Some(free),
            physical_disk: disk,
        }
    }

    /// A VOLUME_DISK_EXTENTS reply: the count, 4 bytes of padding, then one 24-byte extent per disk from
    /// offset 8. The disk number comes first in each extent; the start and length stay zero.
    fn extents_reply(disks: &[u32]) -> Vec<u8> {
        let mut bytes = vec![0u8; 8 + 24 * disks.len()];
        bytes[0..4].copy_from_slice(&(disks.len() as u32).to_le_bytes());
        for (index, disk) in disks.iter().enumerate() {
            let at = 8 + 24 * index;
            bytes[at..at + 4].copy_from_slice(&disk.to_le_bytes());
        }
        bytes
    }

    /// An IOCTL_DISK_PERFORMANCE reply of 88 bytes: BytesRead at 0, BytesWritten at 8 and
    /// StorageDeviceNumber at 64. The other bytes stay zero.
    fn performance_reply(read: i64, written: i64, device: u32) -> Vec<u8> {
        let mut bytes = vec![0u8; 88];
        bytes[0..8].copy_from_slice(&read.to_le_bytes());
        bytes[8..16].copy_from_slice(&written.to_le_bytes());
        bytes[64..68].copy_from_slice(&device.to_le_bytes());
        bytes
    }

    #[test]
    fn parses_volume_disk_extents_from_bytes() {
        assert_eq!(
            parse_volume_disk_extents(&extents_reply(&[0, 3])),
            Some(vec![0, 3])
        );
        // One extent written out by hand: count 1, padding, then disk 2 at offset 8 and 20 unused bytes.
        let mut raw = vec![1, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0];
        raw.extend([0u8; 20]);
        assert_eq!(parse_volume_disk_extents(&raw), Some(vec![2]));
    }

    #[test]
    fn parses_empty_extent_reply() {
        assert_eq!(
            parse_volume_disk_extents(&extents_reply(&[])),
            Some(Vec::new())
        );
    }

    #[test]
    fn rejects_extent_reply_shorter_than_its_count() {
        let mut reply = extents_reply(&[0, 3]);
        reply.truncate(8 + 24); // the second extent is missing
        assert_eq!(parse_volume_disk_extents(&reply), None);
        // A reply without a complete header is refused.
        assert_eq!(parse_volume_disk_extents(&[1, 0]), None);
        // An absurd count is refused before any allocation.
        assert_eq!(
            parse_volume_disk_extents(&[0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0]),
            None
        );
    }

    #[test]
    fn parses_disk_performance_counters() {
        assert_eq!(
            parse_disk_performance(&performance_reply(1000, 2000, 3)),
            Some(DiskPerformance {
                read_bytes: 1000,
                write_bytes: 2000,
                device_number: 3,
            })
        );
    }

    #[test]
    fn rejects_short_or_negative_disk_performance() {
        let reply = performance_reply(1000, 2000, 3);
        assert_eq!(parse_disk_performance(&reply[..60]), None); // the device number is cut off
        assert_eq!(
            parse_disk_performance(&performance_reply(-1, 2000, 3)),
            None
        );
    }

    #[test]
    fn normalizes_volume_guid_with_trailing_backslash() {
        let normalized = GUID_C;
        // Already in the form Windows returns: unchanged.
        assert_eq!(
            normalize_volume_guid(normalized).as_deref(),
            Some(normalized)
        );
        // Without the trailing backslash: the backslash is added.
        assert_eq!(
            normalize_volume_guid(normalized.trim_end_matches('\\')).as_deref(),
            Some(normalized)
        );
        // Upper-case hex is folded to lower case, so one volume has one id.
        assert_eq!(
            normalize_volume_guid(r"\\?\Volume{EA05D5D5-928F-4060-A36D-38E33B3A9DCA}\").as_deref(),
            Some(normalized)
        );
    }

    #[test]
    fn rejects_paths_that_are_not_volume_guids() {
        assert_eq!(normalize_volume_guid(r"C:\"), None);
        assert_eq!(normalize_volume_guid(r"\\server\share\"), None);
        assert_eq!(
            normalize_volume_guid(r"\\?\Volume{ea05d5d5-928f-4060-a36d-38e33b3a9dc}\"),
            None
        );
        assert_eq!(
            normalize_volume_guid(r"\\?\Volume{ea05d5d5-928f-4060-a36d-38e33b3a9dcz}\"),
            None
        );
        assert_eq!(
            normalize_volume_guid(r"\\?\Volume{ea05d5d5-928f-4060-a36d-38e33b3a9dca\"),
            None
        );
    }

    #[test]
    fn selects_drive_letter_mount_first() {
        assert_eq!(
            select_mount(&owned(&["C:\\Users\\cassio\\Drive\\", "G:\\"])),
            "G:\\"
        );
        assert_eq!(
            select_mount(&owned(&["C:\\Users\\cassio\\Drive\\"])),
            "C:\\Users\\cassio\\Drive\\"
        );
        assert_eq!(select_mount(&owned(&["C:\\"])), "C:\\");
        assert_eq!(select_mount(&[]), "");
    }

    #[test]
    fn detects_system_volume_from_path_prefix() {
        assert!(is_system_volume(&owned(&["C:\\"]), "C:\\WINDOWS"));
        assert!(is_system_volume(&owned(&["c:\\"]), "C:\\Windows"));
        assert!(is_system_volume(&owned(&["E:\\", "C:\\"]), "C:\\WINDOWS"));
        assert!(!is_system_volume(&owned(&["E:\\"]), "C:\\WINDOWS"));
        assert!(!is_system_volume(
            &owned(&["C:\\Users\\cassio\\Drive\\"]),
            "C:\\WINDOWS"
        ));
        assert!(!is_system_volume(&[], "C:\\WINDOWS"));
        assert!(!is_system_volume(&owned(&[""]), "C:\\WINDOWS"));
        assert!(!is_system_volume(&owned(&["C:\\"]), ""));
    }

    #[test]
    fn skips_floppy_drive_letters() {
        assert!(is_floppy_mount(&owned(&["A:\\"])));
        assert!(is_floppy_mount(&owned(&["b:\\"])));
        assert!(!is_floppy_mount(&owned(&["C:\\"])));
        assert!(!is_floppy_mount(&owned(&["C:\\Users\\cassio\\A\\"])));
    }

    #[test]
    fn known_volumes_stay_listed_as_disconnected() {
        let mut table = VolumeTable::default();
        table.merge(vec![
            volume(GUID_C, "C:\\", Some(0), 400),
            volume(GUID_E, "E:\\", Some(1), 900),
        ]);
        assert_eq!(table.connected_disks(), BTreeSet::from([0, 1]));

        // E: is unplugged. It stays listed, disconnected, without free space, and keeps its disk.
        table.merge(vec![volume(GUID_C, "C:\\", Some(0), 350)]);
        let volumes = table.volumes();
        assert_eq!(volumes.len(), 2);
        let unplugged = volumes
            .iter()
            .find(|v| v.id == GUID_E)
            .expect("E: is still known");
        assert!(!unplugged.connected);
        assert_eq!(unplugged.free_bytes, None);
        assert_eq!(unplugged.physical_disk, Some(1));
        assert_eq!(unplugged.mount, "E:\\");
        assert_eq!(table.connected_disks(), BTreeSet::from([0]));

        // E: comes back under the same id, so its settings still apply.
        table.merge(vec![
            volume(GUID_C, "C:\\", Some(0), 350),
            volume(GUID_E, "E:\\", Some(1), 800),
        ]);
        let returned = table
            .volumes()
            .into_iter()
            .find(|v| v.id == GUID_E)
            .expect("E: is known");
        assert!(returned.connected);
        assert_eq!(returned.free_bytes, Some(800));
        assert_eq!(table.connected_disks(), BTreeSet::from([0, 1]));
    }

    #[test]
    fn counters_are_credited_only_to_the_disk_that_replied() {
        let perf = DiskPerformance {
            read_bytes: 1000,
            write_bytes: 2000,
            device_number: 3,
        };
        assert_eq!(
            counters_for(3, perf),
            Some(DiskIoCounters {
                physical_disk: 3,
                read_bytes: 1000,
                write_bytes: 2000,
            })
        );
        // The number was reused: the reply names disk 3 and is read for disk 4, so no counters.
        assert_eq!(counters_for(4, perf), None);
    }

    #[test]
    fn a_failed_enumeration_is_no_sensor_and_keeps_the_table() {
        let mut sampler = DiskSampler::new();
        assert_eq!(sampler.apply_enumeration(None), Err(Reason::NoSensor));
        assert!(
            sampler.stale,
            "a failed first enumeration leaves the sampler stale"
        );
        assert!(sampler.table.volumes().is_empty());

        let found = vec![volume(GUID_C, "C:\\", Some(0), 400)];
        assert_eq!(sampler.apply_enumeration(Some(found)), Ok(()));
        assert!(!sampler.stale);

        assert_eq!(sampler.apply_enumeration(None), Err(Reason::NoSensor));
        assert_eq!(
            sampler.table.volumes().len(),
            1,
            "the known volume stays listed"
        );
        assert!(!sampler.stale);
    }

    #[test]
    fn invalidate_forces_enumeration_on_the_next_call() {
        let mut sampler = DiskSampler::new();
        assert!(sampler.stale);
        sampler.stale = false; // as after a successful enumeration
        sampler.invalidate();
        assert!(sampler.stale);
    }

    /// Runs on this Windows machine. It needs a system volume and one disk counter entry, both of which
    /// the unelevated spike (T054) read.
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
        assert!(!reading.io.is_empty(), "no disk counters were read");
    }
}
