//! The health of the solid-state disks and the temperatures of the connected disks for Windows (`DISK_HEALTH` and
//! `DISK_TEMP`, ADR 0017, architecture Decision 16).
//!
//! The source is `IOCTL_STORAGE_QUERY_PROPERTY` on `\\.\PhysicalDriveN`, opened with desired access 0, so no elevation,
//! no driver, no COM and no WMI is needed. The health comes from the NVMe health information log
//! (`StorageDeviceProtocolSpecificProperty`), which gives the verdict and the percentage used. The temperature comes
//! from `StorageDeviceTemperatureProperty` of every connected disk. The disk that hosts the system volume gives the system
//! reading. The health is kept for ten minutes. The temperatures are read on every sample while the Disk panel asks for
//! them, so the values are current. Only the numbers of the connected disks are kept between the samples, and the volume
//! table is enumerated again when they are not kept. Both are read only while the Disk panel asks for them. Each query
//! opens and closes its handle, and the first tick that does not ask drops the kept health and the kept disks (disabled
//! means free).
//!
//! A disk whose health query fails is unsupported: it is not asked again until the volume table changes, because the
//! failing first call on a RAID virtual disk took about 1.5 s on the spike machine. The temperature of an unsupported
//! disk is not asked either. A disk whose temperature query fails is remembered in a separate set, and its
//! temperature is not asked again until the volume table changes; that set never affects the health. A disk that
//! reports nothing gets no row.
//!
//! The byte layouts are the ones that the spike checked (`specs/archived/windows-popup-visual-parity/validation/disk-health-spike.md`).
//! The parsers, the request builders and the cache are plain code over byte buffers and the [`DiskQueries`] trait, so
//! the tests need no hardware.

use std::collections::BTreeSet;
use std::ptr::{null, null_mut};

use windows_sys::Win32::Foundation::{CloseHandle, HANDLE, INVALID_HANDLE_VALUE};
use windows_sys::Win32::Storage::FileSystem::{
    CreateFileW, FILE_SHARE_DELETE, FILE_SHARE_READ, FILE_SHARE_WRITE, OPEN_EXISTING,
};
use windows_sys::Win32::System::Ioctl::IOCTL_STORAGE_QUERY_PROPERTY;
use windows_sys::Win32::System::IO::DeviceIoControl;

use super::disk::DiskSampler;
use crate::{DiskHealth, DiskHealthStatus, DiskTemp, Reason, Sampled, VolumeInfo};

/// The health is read again after this many milliseconds, at the earliest (ADR 0017). The temperature value is not kept.
const INTERVAL_MS: u64 = 600_000;

/// Desired access 0 with full sharing, as `disk.rs` opens its handles: no elevation is needed.
const QUERY_ACCESS: u32 = 0;
const SHARE_ALL: u32 = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

/// The `STORAGE_PROPERTY_ID` values of ntddstor.h: `StorageDeviceProtocolSpecificProperty` (50) and
/// `StorageDeviceTemperatureProperty` (52).
const PROPERTY_PROTOCOL_SPECIFIC: u32 = 50;
const PROPERTY_TEMPERATURE: u32 = 52;

/// `PropertyStandardQuery`, the query type of both queries.
const QUERY_STANDARD: u32 = 0;

/// `ProtocolTypeNvme`, `NVMeDataTypeLogPage` and the health information log page (NVMe specification, log 02h).
const PROTOCOL_NVME: u32 = 3;
const NVME_DATA_TYPE_LOG_PAGE: u32 = 2;
const NVME_LOG_HEALTH_INFORMATION: u32 = 2;

/// The size of the NVMe health information log.
const NVME_LOG_BYTES: usize = 512;

/// The offset of the log in the request, counted from the start of the STORAGE_PROTOCOL_SPECIFIC_DATA. The spike
/// showed that 8 fails with ERROR_INVALID_PARAMETER and that 40, the size of that structure, works.
const PROTOCOL_DATA_OFFSET: u32 = 40;

/// The health reply: the descriptor header (Version and Size, 8 bytes), then the echoed STORAGE_PROTOCOL_SPECIFIC_DATA
/// (40 bytes), then the log. So the log starts at byte 48 and the reply is 560 bytes long.
const NVME_REPLY_HEADER: usize = 8 + PROTOCOL_DATA_OFFSET as usize;

/// The input sizes: the health request is the property id and query type plus the specific data (48 bytes), and the
/// temperature request is the property id, the query type and one padding word (12 bytes).
const NVME_REQUEST_BYTES: usize = 48;
const TEMPERATURE_REQUEST_BYTES: usize = 12;

/// The output buffer of each query. It holds either reply, which are 560 and 24 + 16 x entries bytes.
const REPLY_BYTES: usize = 1024;

/// The temperature reply: Version and Size (u32 each) at 0 and 4, the critical and warning thresholds (i16) at 8 and
/// 10, InfoCount (u16) at 12, then the entries from byte 24, 16 bytes each. An entry holds its Index (u16) and its
/// Temperature (i16, in degrees Celsius) at +2, then the thresholds and flags.
const TEMPERATURE_HEADER: usize = 24;
const TEMPERATURE_ENTRY: usize = 16;

/// The bits of the critical warning byte that mean the disk is failing: bit 0 (spare capacity below the threshold),
/// bit 2 (reliability degraded), bit 3 (media is read-only) and bit 4 (volatile memory backup failed). Bit 1
/// (temperature outside the range) is not a health verdict, as ADR 0013 says.
const FAILING_WARNING_BITS: u8 = 0b0001_1101;

/// The reads that the sampler makes. The Windows calls are behind this trait so that the tests replace them.
pub(super) trait DiskQueries {
    /// The volumes as the volume table knows them now, connected or not.
    fn volumes(&mut self) -> Vec<VolumeInfo>;
    /// The health of physical disk `disk`, or None when the disk does not answer its health log.
    fn health(&mut self, disk: u32) -> Option<DiskHealth>;
    /// The temperature of physical disk `disk` in degrees Celsius, or None when the disk does not answer.
    fn temperature(&mut self, disk: u32) -> Option<f32>;
}

/// The Windows calls. The volumes come from the volume table of the disk sampler, which is enumerated now.
pub(super) struct LiveDisks<'a> {
    disks: &'a mut DiskSampler,
}

impl<'a> LiveDisks<'a> {
    /// The live reads, made through the volume table of `disks`.
    pub(super) fn new(disks: &'a mut DiskSampler) -> Self {
        Self { disks }
    }
}

impl DiskQueries for LiveDisks<'_> {
    fn volumes(&mut self) -> Vec<VolumeInfo> {
        // A failed enumeration keeps the table as it was, so the known volumes are used.
        self.disks.probe().1
    }

    fn health(&mut self, disk: u32) -> Option<DiskHealth> {
        let reply = query_drive(disk, &nvme_health_request())?;
        let (status, pct_used) = parse_nvme_health_log(nvme_log_of_reply(&reply)?)?;
        Some(DiskHealth {
            physical_disk: disk,
            status,
            pct_used,
        })
    }

    fn temperature(&mut self, disk: u32) -> Option<f32> {
        parse_temperature_reply(&query_drive(disk, &temperature_request())?)
    }
}

/// The cached health of the solid-state disks with the time it was read, the disks whose health query failed, and the
/// disks whose temperature query failed. The temperature itself is not kept.
#[derive(Default)]
pub(super) struct DiskHealthSampler {
    health: Option<(u64, Vec<DiskHealth>)>,
    /// The disks that did not answer their health query. They are not asked again until the volume table changes,
    /// and releasing the health keeps them.
    unsupported: BTreeSet<u32>,
    /// The disks that did not answer their temperature query. Their temperature is not asked again until the volume
    /// table changes, and releasing the temperature keeps them. This set is separate from `unsupported`, so it never
    /// hides a health row.
    temperature_unsupported: BTreeSet<u32>,
    /// The disks that the temperature reads, kept between the samples. The outer None means that the volume table is not
    /// looked up since the last release or table change.
    kept: Option<KeptDisks>,
    /// The volume table of the last read: the id, the physical disk and the connection of each volume.
    table: Option<Vec<(String, Option<u32>, bool)>>,
}

impl DiskHealthSampler {
    /// A sampler that reads on its first request.
    pub(super) fn new() -> Self {
        Self::default()
    }

    /// The health of every disk that reports it, in disk-number order. The disks are read when nothing is cached or
    /// the cached list is ten minutes old, and the cached list is returned otherwise. A machine whose disks report
    /// nothing gives an empty list.
    pub(super) fn sample_health(
        &mut self,
        now_mono_ms: u64,
        disks: &mut impl DiskQueries,
    ) -> Vec<DiskHealth> {
        if read_is_due(self.health.as_ref().map(|(at, _)| *at), now_mono_ms) {
            let volumes = disks.volumes();
            self.note_table(&volumes);
            let mut found = Vec::new();
            for disk in connected_disks(&volumes) {
                if self.unsupported.contains(&disk) {
                    continue;
                }
                match disks.health(disk) {
                    Some(health) => found.push(health),
                    None => {
                        self.unsupported.insert(disk);
                    }
                }
            }
            self.health = Some((now_mono_ms, found));
        }
        self.health
            .as_ref()
            .map(|(_, list)| list.clone())
            .unwrap_or_default()
    }

    /// The temperature of every connected disk and the temperature of the disk that hosts the system volume. The first
    /// value is the system reading: `NoSensor` when there is no such disk, it does not answer, or it is unsupported. The
    /// second holds one entry for each disk that answers, in number order. The temperatures are read on every call, so
    /// they are current at each sample. The volume table is looked up only when no disk list is kept, that is at the first
    /// call and after a release. A table change reaches the kept list only through `sample_health`, which looks the table
    /// up when the health is due, every ten minutes. The planner asks for DISK_HEALTH together with DISK_TEMP, so with both
    /// flags a disk that appears or leaves reaches the list up to ten minutes late. With DISK_TEMP alone, the list stays as
    /// it is until the next release.
    pub(super) fn sample_temperature(
        &mut self,
        disks: &mut impl DiskQueries,
    ) -> (Sampled<f32>, Vec<DiskTemp>) {
        let kept = match self.kept.take() {
            Some(kept) => kept,
            None => {
                let volumes = disks.volumes();
                self.note_table(&volumes);
                kept_disks(&volumes)
            }
        };
        let mut system: Sampled<f32> = Err(Reason::NoSensor);
        let mut temperatures = Vec::new();
        for &disk in &kept.disks {
            let reading = self.disk_temperature(disk, disks);
            if let Some(celsius) = reading {
                temperatures.push(DiskTemp {
                    physical_disk: disk,
                    celsius,
                });
            }
            if kept.system == Some(disk) {
                system = reading.ok_or(Reason::NoSensor);
            }
        }
        self.kept = Some(kept);
        (system, temperatures)
    }

    /// The temperature of `disk` in degrees Celsius, or None when it is not asked or does not answer. A disk that is
    /// unsupported for its health is not asked. A disk that does not answer is remembered in `temperature_unsupported`
    /// until the volume table changes.
    fn disk_temperature(&mut self, disk: u32, disks: &mut impl DiskQueries) -> Option<f32> {
        if self.unsupported.contains(&disk) || self.temperature_unsupported.contains(&disk) {
            return None;
        }
        let reading = disks.temperature(disk);
        if reading.is_none() {
            self.temperature_unsupported.insert(disk);
        }
        reading
    }

    /// Drops the cached health, so that the next request reads again. The unsupported disks are kept.
    pub(super) fn release_health(&mut self) {
        self.health = None;
    }

    /// Called when the temperature is not wanted. It drops the kept disks, so that the next wanted sample looks the
    /// volume table up again. The temperature-unsupported disks are kept, as the health-unsupported disks are.
    pub(super) fn release_temperature(&mut self) {
        self.kept = None;
    }

    /// Forgets the unsupported disks, for the health and for the temperature, and the kept disks, when the volume
    /// table differs from the table of the last read. The id, the disk and the connection of each volume are compared,
    /// not the free space, which changes on every read.
    fn note_table(&mut self, volumes: &[VolumeInfo]) {
        let table: Vec<(String, Option<u32>, bool)> = volumes
            .iter()
            .map(|volume| (volume.id.clone(), volume.physical_disk, volume.connected))
            .collect();
        if self.table.as_ref() != Some(&table) {
            self.unsupported.clear();
            self.temperature_unsupported.clear();
            self.kept = None;
            self.table = Some(table);
        }
    }

    /// True when no health reading and no disk list is kept, so the next request reads again. The tests use it to see
    /// that a tick without the flags kept nothing.
    #[cfg(test)]
    pub(super) fn holds_nothing(&self) -> bool {
        self.health.is_none() && self.kept.is_none()
    }
}

// ---------------------------------------------------------------------------------------------
// Pure policy, requests and parsing. These never call Windows and are tested directly.
// ---------------------------------------------------------------------------------------------

/// True when a reading has to be taken: nothing is cached, ten minutes have passed, or the clock went back.
fn read_is_due(last_read_ms: Option<u64>, now_mono_ms: u64) -> bool {
    match last_read_ms {
        None => true,
        Some(last) => now_mono_ms < last || now_mono_ms - last >= INTERVAL_MS,
    }
}

/// The disks of the connected volumes, each once and in number order.
fn connected_disks(volumes: &[VolumeInfo]) -> BTreeSet<u32> {
    volumes
        .iter()
        .filter(|volume| volume.connected)
        .filter_map(|volume| volume.physical_disk)
        .collect()
}

/// The disk of the connected system volume, or None when there is no such volume or it has no known disk.
fn system_disk(volumes: &[VolumeInfo]) -> Option<u32> {
    volumes
        .iter()
        .find(|volume| volume.connected && volume.system)
        .and_then(|volume| volume.physical_disk)
}

/// The disks that the temperature reads, kept between the samples.
struct KeptDisks {
    /// Every connected disk, each once and in number order.
    disks: Vec<u32>,
    /// The disk of the connected system volume, or None when there is no such volume or it has no known disk.
    system: Option<u32>,
}

/// The disks that the temperature reads, from a volume table.
fn kept_disks(volumes: &[VolumeInfo]) -> KeptDisks {
    KeptDisks {
        disks: connected_disks(volumes).into_iter().collect(),
        system: system_disk(volumes),
    }
}

/// Writes `words` as little-endian u32 values into `bytes`, which must hold four bytes per word.
fn put_words(words: &[u32], bytes: &mut [u8]) {
    for (chunk, word) in bytes.chunks_exact_mut(4).zip(words) {
        chunk.copy_from_slice(&word.to_le_bytes());
    }
}

/// The input of the NVMe health query: the property id and the query type, then the STORAGE_PROTOCOL_SPECIFIC_DATA
/// that asks for the health information log: NVMe, the log page data type, log 02h, 512 bytes at offset 40.
fn nvme_health_request() -> [u8; NVME_REQUEST_BYTES] {
    let mut request = [0u8; NVME_REQUEST_BYTES];
    put_words(
        &[
            PROPERTY_PROTOCOL_SPECIFIC,
            QUERY_STANDARD,
            PROTOCOL_NVME,
            NVME_DATA_TYPE_LOG_PAGE,
            NVME_LOG_HEALTH_INFORMATION,
            0, // ProtocolDataRequestSubValue
            PROTOCOL_DATA_OFFSET,
            NVME_LOG_BYTES as u32,
            0, // FixedProtocolReturnData
            0, // ProtocolDataRequestSubValue2
            0, // ProtocolDataRequestSubValue3
            0, // ProtocolDataRequestSubValue4
        ],
        &mut request,
    );
    request
}

/// The input of the temperature query: the property id, the query type and one padding word.
fn temperature_request() -> [u8; TEMPERATURE_REQUEST_BYTES] {
    let mut request = [0u8; TEMPERATURE_REQUEST_BYTES];
    put_words(&[PROPERTY_TEMPERATURE, QUERY_STANDARD, 0], &mut request);
    request
}

/// The log of a health reply, or None when the reply does not echo the request: the ProtocolType, the DataType, the
/// ProtocolDataOffset and the ProtocolDataLength must be NVMe, log page, 40 and 512. They sit at 8, 12, 24 and 28.
fn nvme_log_of_reply(reply: &[u8]) -> Option<&[u8]> {
    let echoed = [
        (8, PROTOCOL_NVME),
        (12, NVME_DATA_TYPE_LOG_PAGE),
        (24, PROTOCOL_DATA_OFFSET),
        (28, NVME_LOG_BYTES as u32),
    ];
    for (at, expected) in echoed {
        if read_u32(reply, at)? != expected {
            return None;
        }
    }
    reply.get(NVME_REPLY_HEADER..NVME_REPLY_HEADER + NVME_LOG_BYTES)
}

/// The verdict and the used percentage of an NVMe health information log. Byte 0 is the critical warning, byte 3 the
/// available spare, byte 4 its threshold and byte 5 the percentage of the rated endurance used, which the
/// specification lets pass 100 and which is capped here. The verdict is the rule of ADR 0013. None when the buffer is
/// shorter than a log page.
fn parse_nvme_health_log(log: &[u8]) -> Option<(DiskHealthStatus, Option<u8>)> {
    if log.len() < NVME_LOG_BYTES {
        return None;
    }
    let warning = log[0];
    let spare = log[3];
    let spare_threshold = log[4];
    let used = log[5];
    // A threshold above 100 is not a percentage, so the spare is not compared with it.
    let spare_low = spare_threshold <= 100 && spare < spare_threshold;
    let status = if warning & FAILING_WARNING_BITS != 0 || spare_low {
        DiskHealthStatus::Failing
    } else {
        DiskHealthStatus::Verified
    };
    Some((status, Some(used.min(100))))
}

/// The hottest entry of a temperature reply, in degrees Celsius. None when the reply does not match its own entry
/// count (Version and Size must both be 24 + 16 x InfoCount), when it has no entry, or when its entries do not fit in
/// the reply.
fn parse_temperature_reply(reply: &[u8]) -> Option<f32> {
    let version = read_u32(reply, 0)? as usize;
    let size = read_u32(reply, 4)? as usize;
    let count = usize::from(read_u16(reply, 12)?);
    let expected = TEMPERATURE_HEADER + TEMPERATURE_ENTRY * count;
    // The sizes are checked before any entry is read, so a corrupt count reads nothing.
    if count == 0 || version != expected || size != expected || reply.len() < expected {
        return None;
    }
    let mut hottest: Option<f32> = None;
    for index in 0..count {
        let at = TEMPERATURE_HEADER + TEMPERATURE_ENTRY * index;
        let celsius = f32::from(read_i16(reply, at + 2)?);
        hottest = Some(hottest.map_or(celsius, |so_far| so_far.max(celsius)));
    }
    hottest
}

/// The composite temperature of an NVMe health log in degrees Celsius: bytes 1 and 2 hold it in Kelvin, and zero means
/// that it is not reported. Production reports the temperature property instead, so this is kept for the tests, which
/// check it against the 60 C that the spike read from both sources.
#[cfg(test)]
fn parse_composite_kelvin(log: &[u8]) -> Option<f32> {
    let kelvin = read_u16(log, 1)?;
    if kelvin == 0 {
        None
    } else {
        Some(f32::from(kelvin) - 273.0)
    }
}

/// Reads a little-endian u16 at `at`, or None when the bytes are too short.
fn read_u16(bytes: &[u8], at: usize) -> Option<u16> {
    let chunk = bytes.get(at..)?.first_chunk::<2>()?;
    Some(u16::from_le_bytes(*chunk))
}

/// Reads a little-endian i16 at `at`, or None when the bytes are too short.
fn read_i16(bytes: &[u8], at: usize) -> Option<i16> {
    let chunk = bytes.get(at..)?.first_chunk::<2>()?;
    Some(i16::from_le_bytes(*chunk))
}

/// Reads a little-endian u32 at `at`, or None when the bytes are too short.
fn read_u32(bytes: &[u8], at: usize) -> Option<u32> {
    let chunk = bytes.get(at..)?.first_chunk::<4>()?;
    Some(u32::from_le_bytes(*chunk))
}

// ---------------------------------------------------------------------------------------------
// Windows calls. Each unsafe call sits in a small function with its SAFETY reason.
// ---------------------------------------------------------------------------------------------

/// An open physical drive handle, closed on drop. Only valid handles are wrapped.
struct DriveHandle(HANDLE);

impl Drop for DriveHandle {
    fn drop(&mut self) {
        // SAFETY: a DriveHandle is built only from a valid handle that CreateFileW returned, and this is its only close.
        unsafe { CloseHandle(self.0) };
    }
}

/// Opens `\\.\PhysicalDriveN` with desired access 0 and full sharing. None when the drive cannot be opened.
fn open_physical_drive(disk: u32) -> Option<DriveHandle> {
    let path: Vec<u16> = format!(r"\\.\PhysicalDrive{disk}")
        .encode_utf16()
        .chain(std::iter::once(0))
        .collect();
    // SAFETY: `path` is zero-terminated and lives across the call. The security attributes and the template handle are
    // null, which CreateFileW accepts; the other arguments are plain values.
    let handle = unsafe {
        CreateFileW(
            path.as_ptr(),
            QUERY_ACCESS,
            SHARE_ALL,
            null(),
            OPEN_EXISTING,
            0,
            null_mut(),
        )
    };
    (handle != INVALID_HANDLE_VALUE).then(|| DriveHandle(handle))
}

/// Sends one storage query with `request` as its input to physical drive `disk`, and returns the reply. None when the
/// drive cannot be opened or the call fails. The handle lives only for this call.
fn query_drive(disk: u32, request: &[u8]) -> Option<Vec<u8>> {
    let drive = open_physical_drive(disk)?;
    // The reply buffer is made of u64 words, so that it is 8-byte aligned as the structures require.
    let mut words = vec![0u64; REPLY_BYTES / 8];
    let mut returned = 0u32;
    // SAFETY: `request` is passed with its length and lives across the call. `words` holds REPLY_BYTES bytes, and
    // REPLY_BYTES is passed as the output size. The call has no OVERLAPPED structure, and `returned` is a valid
    // out-parameter.
    let ok = unsafe {
        DeviceIoControl(
            drive.0,
            IOCTL_STORAGE_QUERY_PROPERTY,
            request.as_ptr().cast(),
            request.len() as u32,
            words.as_mut_ptr().cast(),
            REPLY_BYTES as u32,
            &mut returned,
            null_mut(),
        )
    };
    if ok == 0 {
        return None;
    }
    let mut reply: Vec<u8> = words.iter().flat_map(|word| word.to_le_bytes()).collect();
    reply.truncate((returned as usize).min(REPLY_BYTES));
    Some(reply)
}

#[cfg(test)]
mod tests {
    use std::collections::BTreeMap;

    use super::*;

    /// A volume with a disk, a system flag and a connection.
    fn volume(id: &str, disk: Option<u32>, system: bool, connected: bool) -> VolumeInfo {
        VolumeInfo {
            id: id.to_string(),
            mount: String::new(),
            name: id.to_string(),
            system,
            connected,
            total_bytes: 1_000,
            free_bytes: Some(500),
            physical_disk: disk,
        }
    }

    /// A temperature entry of physical disk `disk`, in degrees Celsius.
    fn temp(disk: u32, celsius: f32) -> DiskTemp {
        DiskTemp {
            physical_disk: disk,
            celsius,
        }
    }

    fn verified(disk: u32) -> DiskHealth {
        DiskHealth {
            physical_disk: disk,
            status: DiskHealthStatus::Verified,
            pct_used: Some(3),
        }
    }

    /// Fixed answers for the tests. Every question is recorded, so that a test can see which disks were asked.
    #[derive(Default)]
    struct FakeDisks {
        volumes: Vec<VolumeInfo>,
        health: BTreeMap<u32, DiskHealth>,
        temperature: BTreeMap<u32, f32>,
        health_asks: Vec<u32>,
        temperature_asks: Vec<u32>,
        volume_lookups: usize,
    }

    impl DiskQueries for FakeDisks {
        fn volumes(&mut self) -> Vec<VolumeInfo> {
            self.volume_lookups += 1;
            self.volumes.clone()
        }

        fn health(&mut self, disk: u32) -> Option<DiskHealth> {
            self.health_asks.push(disk);
            self.health.get(&disk).copied()
        }

        fn temperature(&mut self, disk: u32) -> Option<f32> {
            self.temperature_asks.push(disk);
            self.temperature.get(&disk).copied()
        }
    }

    /// A machine with one system volume on disk 0. Disk 0 answers its health when `health` is set, and its
    /// temperature when `celsius` is given.
    fn machine(health: bool, celsius: Option<f32>) -> FakeDisks {
        let mut fake = FakeDisks {
            volumes: vec![volume("sys", Some(0), true, true)],
            ..Default::default()
        };
        if health {
            fake.health.insert(0, verified(0));
        }
        if let Some(celsius) = celsius {
            fake.temperature.insert(0, celsius);
        }
        fake
    }

    /// A 512-byte NVMe health log with the given critical warning, spare, spare threshold and percentage used.
    fn health_log(warning: u8, spare: u8, threshold: u8, used: u8) -> [u8; NVME_LOG_BYTES] {
        let mut log = [0u8; NVME_LOG_BYTES];
        log[0] = warning;
        log[3] = spare;
        log[4] = threshold;
        log[5] = used;
        log
    }

    /// The little-endian u32 words of `bytes`, in order.
    fn words_of(bytes: &[u8]) -> Vec<u32> {
        bytes
            .chunks_exact(4)
            .map(|chunk| u32::from_le_bytes([chunk[0], chunk[1], chunk[2], chunk[3]]))
            .collect()
    }

    /// A health reply that echoes the request (NVMe, log page, offset 40, length 512) and carries `log` after the
    /// 48-byte header.
    fn nvme_reply(log: &[u8]) -> Vec<u8> {
        let mut reply = vec![0u8; NVME_REPLY_HEADER + log.len()];
        put_words(
            &[
                0,
                0,
                PROTOCOL_NVME,
                NVME_DATA_TYPE_LOG_PAGE,
                NVME_LOG_HEALTH_INFORMATION,
                0,
            ],
            &mut reply[..24],
        );
        put_words(
            &[PROTOCOL_DATA_OFFSET, NVME_LOG_BYTES as u32],
            &mut reply[24..32],
        );
        reply[NVME_REPLY_HEADER..].copy_from_slice(log);
        reply
    }

    /// A temperature reply with one entry per value of `celsius`, laid out as the spike read it: Version and Size are
    /// the total size, the critical and warning thresholds are 84 and 82, and each entry holds its index and its
    /// temperature.
    fn temperature_reply(celsius: &[i16]) -> Vec<u8> {
        let size = TEMPERATURE_HEADER + TEMPERATURE_ENTRY * celsius.len();
        let mut reply = vec![0u8; size];
        put_words(&[size as u32, size as u32], &mut reply[..8]);
        reply[8..10].copy_from_slice(&84i16.to_le_bytes());
        reply[10..12].copy_from_slice(&82i16.to_le_bytes());
        reply[12..14].copy_from_slice(&(celsius.len() as u16).to_le_bytes());
        for (index, degrees) in celsius.iter().enumerate() {
            let at = TEMPERATURE_HEADER + TEMPERATURE_ENTRY * index;
            reply[at..at + 2].copy_from_slice(&(index as u16).to_le_bytes());
            reply[at + 2..at + 4].copy_from_slice(&degrees.to_le_bytes());
        }
        reply
    }

    #[test]
    fn a_clean_log_is_verified_with_its_percentage_used() {
        assert_eq!(
            parse_nvme_health_log(&health_log(0, 100, 10, 11)),
            Some((DiskHealthStatus::Verified, Some(11)))
        );
    }

    #[test]
    fn the_spare_may_equal_its_threshold() {
        assert_eq!(
            parse_nvme_health_log(&health_log(0, 99, 99, 0)),
            Some((DiskHealthStatus::Verified, Some(0)))
        );
    }

    #[test]
    fn a_spare_below_its_threshold_is_failing() {
        assert_eq!(
            parse_nvme_health_log(&health_log(0, 8, 10, 40)),
            Some((DiskHealthStatus::Failing, Some(40)))
        );
    }

    #[test]
    fn each_failing_warning_bit_is_failing() {
        for bit in [0u8, 2, 3, 4] {
            assert_eq!(
                parse_nvme_health_log(&health_log(1 << bit, 100, 10, 0)).map(|read| read.0),
                Some(DiskHealthStatus::Failing),
                "bit {bit}"
            );
        }
    }

    #[test]
    fn the_temperature_warning_alone_is_not_a_health_failure() {
        assert_eq!(
            parse_nvme_health_log(&health_log(0b10, 100, 10, 0)).map(|read| read.0),
            Some(DiskHealthStatus::Verified)
        );
    }

    #[test]
    fn a_threshold_that_is_not_a_percentage_is_not_compared() {
        assert_eq!(
            parse_nvme_health_log(&health_log(0, 0, 200, 0)).map(|read| read.0),
            Some(DiskHealthStatus::Verified)
        );
    }

    #[test]
    fn the_percentage_used_stops_at_100() {
        assert_eq!(
            parse_nvme_health_log(&health_log(0, 100, 10, 254)).and_then(|read| read.1),
            Some(100)
        );
    }

    #[test]
    fn a_buffer_shorter_than_a_log_page_is_nothing() {
        assert_eq!(parse_nvme_health_log(&[]), None);
        assert_eq!(parse_nvme_health_log(&[0u8; NVME_LOG_BYTES - 1]), None);
    }

    #[test]
    fn the_log_is_taken_from_a_reply_that_echoes_the_request() {
        let log = health_log(0, 100, 10, 11);
        let reply = nvme_reply(&log);
        assert_eq!(reply.len(), 560);
        assert_eq!(nvme_log_of_reply(&reply), Some(&log[..]));

        let mut wrong_offset = reply.clone();
        put_words(&[8], &mut wrong_offset[24..28]);
        assert_eq!(nvme_log_of_reply(&wrong_offset), None);
        assert_eq!(nvme_log_of_reply(&reply[..559]), None, "a short reply");
    }

    #[test]
    fn the_nvme_health_request_has_the_layout_of_the_spike() {
        let request = nvme_health_request();
        assert_eq!(request.len(), 48);
        assert_eq!(words_of(&request), [50, 0, 3, 2, 2, 0, 40, 512, 0, 0, 0, 0]);
    }

    #[test]
    fn the_temperature_request_has_the_layout_of_the_spike() {
        let request = temperature_request();
        assert_eq!(request.len(), 12);
        assert_eq!(words_of(&request), [52, 0, 0]);
    }

    #[test]
    fn the_composite_temperature_is_kelvin_in_bytes_1_and_2() {
        let mut log = [0u8; NVME_LOG_BYTES];
        log[1..3].copy_from_slice(&333u16.to_le_bytes());
        assert_eq!(parse_composite_kelvin(&log), Some(60.0));
        assert_eq!(parse_composite_kelvin(&[0u8; NVME_LOG_BYTES]), None);
        assert_eq!(parse_composite_kelvin(&log[..2]), None);
    }

    #[test]
    fn a_temperature_reply_gives_its_entry_in_degrees() {
        assert_eq!(
            parse_temperature_reply(&temperature_reply(&[60])),
            Some(60.0)
        );
        assert_eq!(
            parse_temperature_reply(&temperature_reply(&[41, 63, 52])),
            Some(63.0),
            "the hottest entry"
        );
    }

    #[test]
    fn a_temperature_reply_with_a_bad_size_is_refused() {
        let mut size = temperature_reply(&[60]);
        size[4..8].copy_from_slice(&41u32.to_le_bytes());
        assert_eq!(parse_temperature_reply(&size), None);

        let mut version = temperature_reply(&[60]);
        version[0..4].copy_from_slice(&41u32.to_le_bytes());
        assert_eq!(parse_temperature_reply(&version), None);
    }

    #[test]
    fn a_temperature_reply_without_entries_is_nothing() {
        assert_eq!(parse_temperature_reply(&temperature_reply(&[])), None);
    }

    #[test]
    fn a_temperature_reply_whose_entries_do_not_fit_is_refused() {
        let mut reply = temperature_reply(&[60, 61]);
        reply.truncate(40);
        assert_eq!(parse_temperature_reply(&reply), None);
    }

    #[test]
    fn the_clock_decides_when_a_reading_is_due() {
        assert!(read_is_due(None, 0));
        assert!(!read_is_due(Some(1_000), 1_000 + INTERVAL_MS - 1));
        assert!(read_is_due(Some(1_000), 1_000 + INTERVAL_MS));
        assert!(
            read_is_due(Some(5_000), 4_000),
            "a clock that went back reads again"
        );
    }

    #[test]
    fn the_health_is_read_once_and_served_from_the_cache_until_it_is_due() {
        let mut sampler = DiskHealthSampler::new();
        let mut disks = machine(true, None);
        assert_eq!(sampler.sample_health(0, &mut disks), [verified(0)]);
        assert_eq!(sampler.sample_health(60_000, &mut disks), [verified(0)]);
        assert_eq!(
            disks.health_asks,
            [0],
            "the second request is served from the cache"
        );
        assert_eq!(
            sampler.sample_health(INTERVAL_MS, &mut disks),
            [verified(0)]
        );
        assert_eq!(disks.health_asks, [0, 0]);
    }

    #[test]
    fn a_release_forgets_the_cache_but_keeps_the_unsupported_disks() {
        let mut sampler = DiskHealthSampler::new();
        let volumes = vec![
            volume("sys", Some(0), true, true),
            volume("data", Some(1), false, true),
        ];
        let mut disks = FakeDisks {
            volumes,
            health: BTreeMap::from([(0, verified(0))]),
            ..Default::default()
        };
        assert_eq!(sampler.sample_health(0, &mut disks), [verified(0)]);
        assert_eq!(disks.health_asks, [0, 1], "disk 1 does not answer");

        sampler.release_health();
        disks.health_asks.clear();
        assert_eq!(sampler.sample_health(1_000, &mut disks), [verified(0)]);
        assert_eq!(
            disks.health_asks,
            [0],
            "the reading is taken again, and disk 1 is not asked"
        );
    }

    #[test]
    fn a_disk_that_does_not_answer_is_asked_again_only_after_the_volume_table_changes() {
        let mut sampler = DiskHealthSampler::new();
        let volumes = vec![
            volume("sys", Some(0), true, true),
            volume("data", Some(1), false, true),
        ];
        let mut disks = FakeDisks {
            volumes,
            health: BTreeMap::from([(0, verified(0))]),
            ..Default::default()
        };
        sampler.sample_health(0, &mut disks);
        disks.health_asks.clear();

        // A later read with the same table does not ask disk 1 again.
        sampler.sample_health(INTERVAL_MS, &mut disks);
        assert_eq!(disks.health_asks, [0]);

        // A new volume on disk 2 changes the table, so disk 1 is asked again, and disk 2 too.
        disks.volumes.push(volume("new", Some(2), false, true));
        disks.health_asks.clear();
        sampler.sample_health(2 * INTERVAL_MS, &mut disks);
        assert_eq!(disks.health_asks, [0, 1, 2]);
    }

    #[test]
    fn a_machine_without_a_connected_disk_reads_nothing() {
        let mut sampler = DiskHealthSampler::new();
        let mut disks = FakeDisks {
            volumes: vec![volume("sys", Some(0), true, false)],
            ..Default::default()
        };
        assert!(sampler.sample_health(0, &mut disks).is_empty());
        assert!(disks.health_asks.is_empty());
    }

    #[test]
    fn the_system_disk_value_is_the_system_reading_and_every_other_disk_is_read_too() {
        let mut sampler = DiskHealthSampler::new();
        let volumes = vec![
            volume("sys", Some(0), true, true),
            volume("data", Some(1), false, true),
        ];
        let mut disks = FakeDisks {
            volumes,
            temperature: BTreeMap::from([(0, 60.0), (1, 30.0)]),
            ..Default::default()
        };
        let (system, temperatures) = sampler.sample_temperature(&mut disks);
        assert_eq!(system, Ok(60.0));
        assert_eq!(temperatures, [temp(0, 60.0), temp(1, 30.0)]);
        assert_eq!(disks.temperature_asks, [0, 1]);
    }

    #[test]
    fn a_system_disk_that_answers_nothing_is_no_sensor() {
        let mut sampler = DiskHealthSampler::new();
        let mut disks = machine(true, None);
        assert_eq!(
            sampler.sample_temperature(&mut disks).0,
            Err(Reason::NoSensor)
        );
        assert_eq!(disks.temperature_asks, [0]);
    }

    #[test]
    fn a_system_disk_whose_health_does_not_answer_is_not_asked_for_its_temperature() {
        let mut sampler = DiskHealthSampler::new();
        let mut disks = machine(false, Some(60.0));
        assert!(sampler.sample_health(0, &mut disks).is_empty());
        assert_eq!(
            sampler.sample_temperature(&mut disks).0,
            Err(Reason::NoSensor)
        );
        assert!(disks.temperature_asks.is_empty());
    }

    #[test]
    fn no_connected_system_volume_gives_no_system_reading_and_the_other_disks_are_read() {
        let mut sampler = DiskHealthSampler::new();
        let volumes = vec![
            volume("sys", Some(0), true, false),
            volume("data", Some(1), false, true),
        ];
        let mut disks = FakeDisks {
            volumes,
            temperature: BTreeMap::from([(0, 60.0), (1, 30.0)]),
            ..Default::default()
        };
        let (system, temperatures) = sampler.sample_temperature(&mut disks);
        assert_eq!(system, Err(Reason::NoSensor));
        assert_eq!(temperatures, [temp(1, 30.0)]);
        assert_eq!(disks.temperature_asks, [1]);
    }

    #[test]
    fn two_volumes_on_one_disk_ask_that_disk_once() {
        let mut sampler = DiskHealthSampler::new();
        let volumes = vec![
            volume("sys", Some(0), true, true),
            volume("data", Some(0), false, true),
        ];
        let mut disks = FakeDisks {
            volumes,
            temperature: BTreeMap::from([(0, 41.0)]),
            ..Default::default()
        };
        let (system, temperatures) = sampler.sample_temperature(&mut disks);
        assert_eq!(system, Ok(41.0));
        assert_eq!(temperatures, [temp(0, 41.0)]);
        assert_eq!(disks.temperature_asks, [0]);
    }

    #[test]
    fn a_disk_that_fails_is_skipped_until_the_table_changes_and_the_other_still_reports() {
        let mut sampler = DiskHealthSampler::new();
        let volumes = vec![
            volume("sys", Some(0), true, true),
            volume("data", Some(1), false, true),
        ];
        // Disk 1 answers nothing, as a disk that fails with error 1117 does on the live machine.
        let mut disks = FakeDisks {
            volumes,
            temperature: BTreeMap::from([(0, 60.0)]),
            ..Default::default()
        };
        let (system, temperatures) = sampler.sample_temperature(&mut disks);
        assert_eq!(system, Ok(60.0));
        assert_eq!(temperatures, [temp(0, 60.0)]);

        // Disk 1 is skipped, and disk 0 still reports.
        disks.temperature_asks.clear();
        let (system, temperatures) = sampler.sample_temperature(&mut disks);
        assert_eq!(system, Ok(60.0));
        assert_eq!(temperatures, [temp(0, 60.0)]);
        assert_eq!(disks.temperature_asks, [0]);

        // Disk 1 answers from now on, but the memo holds while the volume table is the same.
        disks.temperature.insert(1, 35.0);
        disks.temperature_asks.clear();
        let (_, temperatures) = sampler.sample_temperature(&mut disks);
        assert_eq!(temperatures, [temp(0, 60.0)]);
        assert_eq!(disks.temperature_asks, [0]);

        // A new volume changes the table, which the next lookup sees, so disk 1 is asked again.
        disks.volumes.push(volume("new", Some(2), false, true));
        sampler.release_temperature();
        disks.temperature_asks.clear();
        let (_, temperatures) = sampler.sample_temperature(&mut disks);
        assert_eq!(temperatures, [temp(0, 60.0), temp(1, 35.0)]);
        assert_eq!(disks.temperature_asks, [0, 1, 2]);
    }

    #[test]
    fn a_raid_like_disk_with_no_health_is_not_asked_and_gives_no_entry() {
        let mut sampler = DiskHealthSampler::new();
        let volumes = vec![
            volume("sys", Some(0), true, true),
            volume("raid", Some(2), false, true),
        ];
        // Disk 2 has no health, so it is unsupported and its temperature is not asked, though the fake would answer.
        let mut disks = FakeDisks {
            volumes,
            health: BTreeMap::from([(0, verified(0))]),
            temperature: BTreeMap::from([(0, 60.0), (2, 45.0)]),
            ..Default::default()
        };
        assert_eq!(sampler.sample_health(0, &mut disks), [verified(0)]);
        disks.temperature_asks.clear();
        let (system, temperatures) = sampler.sample_temperature(&mut disks);
        assert_eq!(system, Ok(60.0));
        assert_eq!(temperatures, [temp(0, 60.0)]);
        assert_eq!(disks.temperature_asks, [0]);
    }

    #[test]
    fn a_release_clears_the_kept_disks() {
        let mut sampler = DiskHealthSampler::new();
        let mut disks = machine(true, Some(41.0));
        let (system, _) = sampler.sample_temperature(&mut disks);
        assert_eq!(system, Ok(41.0));
        assert!(sampler.kept.is_some());
        sampler.release_temperature();
        assert!(sampler.kept.is_none());
    }

    #[test]
    fn the_temperature_is_read_on_every_sample_and_is_never_stale() {
        let mut sampler = DiskHealthSampler::new();
        let mut disks = machine(true, Some(41.0));
        assert_eq!(sampler.sample_temperature(&mut disks).0, Ok(41.0));
        assert_eq!(sampler.sample_temperature(&mut disks).0, Ok(41.0));
        assert_eq!(disks.temperature_asks, [0, 0], "one read per sample");

        disks.temperature.insert(0, 47.0);
        assert_eq!(sampler.sample_temperature(&mut disks).0, Ok(47.0));
        assert_eq!(disks.temperature_asks, [0, 0, 0]);
    }

    #[test]
    fn two_samples_look_the_volume_up_once_and_read_the_temperature_twice() {
        let mut sampler = DiskHealthSampler::new();
        let mut disks = machine(true, Some(41.0));
        assert_eq!(sampler.sample_temperature(&mut disks).0, Ok(41.0));
        assert_eq!(sampler.sample_temperature(&mut disks).0, Ok(41.0));
        assert_eq!(disks.volume_lookups, 1);
        assert_eq!(disks.temperature_asks, [0, 0]);
    }

    #[test]
    fn a_release_looks_the_volume_up_again() {
        let mut sampler = DiskHealthSampler::new();
        let mut disks = machine(true, Some(41.0));
        assert_eq!(sampler.sample_temperature(&mut disks).0, Ok(41.0));
        sampler.release_temperature();
        assert_eq!(sampler.sample_temperature(&mut disks).0, Ok(41.0));
        assert_eq!(disks.volume_lookups, 2);
    }

    #[test]
    fn a_release_of_either_reading_does_not_stop_the_temperature_reads() {
        let mut sampler = DiskHealthSampler::new();
        let mut disks = machine(true, Some(41.0));
        assert_eq!(sampler.sample_health(0, &mut disks), [verified(0)]);
        sampler.release_health();
        assert_eq!(sampler.sample_temperature(&mut disks).0, Ok(41.0));
        sampler.release_temperature();
        assert_eq!(sampler.sample_temperature(&mut disks).0, Ok(41.0));
        assert_eq!(disks.temperature_asks, [0, 0]);
    }

    #[test]
    fn a_temperature_that_fails_is_not_asked_again_until_the_volume_table_changes() {
        let mut sampler = DiskHealthSampler::new();
        let mut disks = machine(true, None);
        assert_eq!(
            sampler.sample_temperature(&mut disks).0,
            Err(Reason::NoSensor)
        );
        assert_eq!(
            sampler.sample_temperature(&mut disks).0,
            Err(Reason::NoSensor)
        );
        sampler.release_temperature();
        assert_eq!(
            sampler.sample_temperature(&mut disks).0,
            Err(Reason::NoSensor)
        );
        assert_eq!(
            disks.temperature_asks,
            [0],
            "asked once, and the memo holds across the samples and the release"
        );

        // The disk answers from now on, but the memo holds until the volume table changes.
        disks.temperature.insert(0, 50.0);
        assert_eq!(
            sampler.sample_temperature(&mut disks).0,
            Err(Reason::NoSensor)
        );
        assert_eq!(disks.temperature_asks, [0]);

        // A new volume changes the table. The table is read by the health, so the memo clears there, and the disk is
        // asked again at the next sample.
        disks.volumes.push(volume("new", Some(2), false, true));
        sampler.sample_health(INTERVAL_MS, &mut disks);
        assert_eq!(sampler.sample_temperature(&mut disks).0, Ok(50.0));
        assert_eq!(disks.temperature_asks, [0, 0]);
    }

    #[test]
    fn a_temperature_failure_does_not_hide_the_health_row() {
        let mut sampler = DiskHealthSampler::new();
        let mut disks = machine(true, None);
        assert_eq!(
            sampler.sample_temperature(&mut disks).0,
            Err(Reason::NoSensor)
        );
        assert_eq!(sampler.sample_health(0, &mut disks), [verified(0)]);
        assert_eq!(disks.health_asks, [0], "the health is still read");

        // The health is read again when it is due, and the row is still there.
        assert_eq!(
            sampler.sample_health(INTERVAL_MS, &mut disks),
            [verified(0)]
        );
        assert_eq!(disks.health_asks, [0, 0]);
    }

    /// The live reading of this machine. It opens the physical drives, so it is run by hand on the Windows machine
    /// that the spike used. A machine whose disks answer nothing skips the check.
    #[test]
    #[ignore = "reads the physical drives of this machine and needs a disk that answers the storage queries"]
    fn live_read_on_this_machine() {
        let mut volumes = DiskSampler::new();
        let mut live = LiveDisks::new(&mut volumes);
        let mut sampler = DiskHealthSampler::new();
        let health = sampler.sample_health(0, &mut live);
        let (temperature, _) = sampler.sample_temperature(&mut live);
        if health.is_empty() && temperature.is_err() {
            eprintln!("no disk answers the storage queries here, so the live check is skipped");
            return;
        }
        for entry in &health {
            assert!(entry.pct_used.is_some_and(|used| used <= 100), "{entry:?}");
        }
        if let Ok(celsius) = temperature {
            assert!((-40.0..=125.0).contains(&celsius), "{celsius}");
        }
    }
}
