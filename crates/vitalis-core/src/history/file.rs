//! History file format: header, index and completed bucket slots on disk.
//!
//! Layout (little-endian, see `contracts.md` "history.vtr" and ADR 0005):
//! - header, 64 bytes: magic `VTRH`, `u16` version 1, `u16` tier count 3,
//!   `u32` series count, `u64` creation time, tier table (`u32` step and
//!   `u32` slots per tier), 16 bytes of padding, `u32` CRC32 of the first 60 bytes;
//! - index: per series `u16` key length, UTF-8 key and `u64` offset of its block,
//!   followed by `u32` CRC32 of those entries; replaced atomically when a series
//!   is added or dropped;
//! - series block: for each tier, `slots` records of 12 bytes: `u32` stamp
//!   (bucket start divided by the step, low 32 bits), `f32` avg, `f32` max.
//!
//! A record is valid only when its stamp matches its slot, so stale, torn or
//! never-written records read as gaps, and a NaN or infinite average or maximum is an
//! explicit gap.
//! A file with a bad magic, an unknown version, a bad CRC or an unreadable index
//! is moved to `history.vtr.corrupt` and a new empty file takes its place.

use std::fs::{self, File, OpenOptions};
use std::io::{self, BufReader, BufWriter, Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};

/// File name of the history store inside the data folder.
pub const HISTORY_FILE: &str = "history.vtr";
/// Bucket width of each tier, in seconds.
pub const TIER_STEPS_S: [u32; 3] = [10, 60, 600];
/// Number of slots (buckets kept) of each tier.
pub const TIER_SLOTS: [u32; 3] = [360, 1440, 1008];

const MAGIC: &[u8; 4] = b"VTRH";
const VERSION: u16 = 1;
const TIER_COUNT: usize = 3;
const HEADER_LEN: usize = 64;
const HEADER_CRC_AT: usize = 60;
const RECORD_LEN: usize = 12;
const RECORDS_PER_SERIES: usize = (TIER_SLOTS[0] + TIER_SLOTS[1] + TIER_SLOTS[2]) as usize;
const SERIES_BLOCK_LEN: u64 = RECORDS_PER_SERIES as u64 * RECORD_LEN as u64;

/// One completed bucket to store with [`HistoryFile::write_buckets`].
#[derive(Debug, Clone, PartialEq)]
pub struct BucketWrite {
    pub series: String,
    pub tier: usize,
    pub bucket_start_s: u64,
    pub avg: f32,
    pub max: f32,
}

/// Result of [`HistoryFile::open`].
#[derive(Debug)]
pub struct Opened {
    pub file: HistoryFile,
    /// True when an unreadable file was moved to `history.vtr.corrupt` and replaced.
    pub moved_corrupt: bool,
}

/// Handle on `history.vtr`. Only the index is kept in memory; records are read
/// and written on demand, and no file handle stays open between calls.
#[derive(Debug)]
pub struct HistoryFile {
    path: PathBuf,
    created_unix_s: u64,
    series: Vec<SeriesEntry>,
}

#[derive(Debug, Clone)]
struct SeriesEntry {
    key: String,
    offset: u64,
}

impl HistoryFile {
    /// Opens `dir/history.vtr`, creating the directory and an empty file when
    /// they are missing. A damaged file is moved aside and replaced.
    pub fn open(dir: &Path, now_unix_s: u64) -> io::Result<Opened> {
        fs::create_dir_all(dir)?;
        let path = dir.join(HISTORY_FILE);
        let mut moved_corrupt = false;
        let loaded = match load(&path) {
            Ok(loaded) => loaded,
            Err(err) if is_damage(&err) => {
                fs::rename(
                    &path,
                    path.with_file_name(format!("{HISTORY_FILE}.corrupt")),
                )?;
                moved_corrupt = true;
                None
            }
            Err(err) => return Err(err),
        };
        if let Some((created_unix_s, series)) = loaded {
            return Ok(Opened {
                file: Self {
                    path,
                    created_unix_s,
                    series,
                },
                moved_corrupt: false,
            });
        }
        write_file(&path, now_unix_s, &[])?;
        Ok(Opened {
            file: Self {
                path,
                created_unix_s: now_unix_s,
                series: Vec::new(),
            },
            moved_corrupt,
        })
    }

    /// Series keys in index order.
    pub fn series_keys(&self) -> Vec<String> {
        self.series.iter().map(|s| s.key.clone()).collect()
    }

    /// Whether the index lists `key`.
    pub fn has_series(&self, key: &str) -> bool {
        self.block_offset(key).is_some()
    }

    /// Adds a series with blank blocks. Rewrites the index atomically; does nothing
    /// when the series already exists.
    pub fn ensure_series(&mut self, key: &str) -> io::Result<()> {
        if self.has_series(key) {
            return Ok(());
        }
        if key.is_empty() || key.len() > usize::from(u16::MAX) {
            return Err(invalid_input("series key must be 1 to 65535 bytes"));
        }
        let mut entries: Vec<(String, Option<u64>)> = self
            .series
            .iter()
            .map(|s| (s.key.clone(), Some(s.offset)))
            .collect();
        entries.push((key.to_owned(), None));
        self.series = write_file(&self.path, self.created_unix_s, &entries)?;
        Ok(())
    }

    /// Removes the listed series by rewriting the file atomically, keeping the
    /// data of the others at their new offsets.
    pub fn drop_series(&mut self, keys: &[String]) -> io::Result<()> {
        if !self.series.iter().any(|s| keys.contains(&s.key)) {
            return Ok(());
        }
        let entries: Vec<(String, Option<u64>)> = self
            .series
            .iter()
            .filter(|s| !keys.contains(&s.key))
            .map(|s| (s.key.clone(), Some(s.offset)))
            .collect();
        self.series = write_file(&self.path, self.created_unix_s, &entries)?;
        Ok(())
    }

    /// Writes a batch of buckets in place, opening the file once. A NaN `avg`
    /// writes an explicit gap. Nothing is written if any entry is invalid.
    pub fn write_buckets(&mut self, batch: &[BucketWrite]) -> io::Result<()> {
        if batch.is_empty() {
            return Ok(());
        }
        let mut writes = Vec::with_capacity(batch.len());
        for bucket in batch {
            let step = u64::from(tier_step(bucket.tier)?);
            let slots = u64::from(TIER_SLOTS[bucket.tier]);
            let block = self.block_offset(&bucket.series).ok_or_else(|| {
                io::Error::new(io::ErrorKind::NotFound, "series is not in the history file")
            })?;
            let quotient = bucket.bucket_start_s / step;
            let position = block + tier_base(bucket.tier) + (quotient % slots) * RECORD_LEN as u64;
            // The stamp keeps the low 32 bits of the quotient, as the format defines.
            let record = encode_record(quotient as u32, bucket.avg, bucket.max);
            writes.push((position, record));
        }
        let mut file = OpenOptions::new().write(true).open(&self.path)?;
        for (position, record) in writes {
            file.seek(SeekFrom::Start(position))?;
            file.write_all(&record)?;
        }
        Ok(())
    }

    /// Reads `count` consecutive buckets of `tier` starting at `first_bucket_start_s`
    /// (a multiple of the tier step). `None` is a gap: a stale or unwritten
    /// record, a NaN or infinite average or maximum, or data cut off by a truncated
    /// file. An unknown series reads as all gaps.
    pub fn read_buckets(
        &self,
        series: &str,
        tier: usize,
        first_bucket_start_s: u64,
        count: usize,
    ) -> io::Result<Vec<Option<(f32, f32)>>> {
        let step = u64::from(tier_step(tier)?);
        let slots = u64::from(TIER_SLOTS[tier]);
        if count == 0 {
            return Ok(Vec::new());
        }
        let Some(block) = self.block_offset(series) else {
            return Ok(vec![None; count]);
        };
        let first = first_bucket_start_s / step;
        let mut file = File::open(&self.path)?;
        let mut out = Vec::new();
        while out.len() < count {
            let start = out.len() as u64;
            let slot = first.wrapping_add(start) % slots;
            // Read the part of the ring that is contiguous from `slot`; the
            // remainder, if any, is read by the next pass.
            let run = (count - out.len()).min((slots - slot) as usize);
            let mut buf = vec![0u8; run * RECORD_LEN];
            let at = block + tier_base(tier) + slot * RECORD_LEN as u64;
            let got = read_available(&mut file, at, &mut buf)?;
            let full = got / RECORD_LEN;
            for k in 0..run {
                let value = if k < full {
                    let record = &buf[k * RECORD_LEN..(k + 1) * RECORD_LEN];
                    record_value(record, first.wrapping_add(start + k as u64))
                } else {
                    None
                };
                out.push(value);
            }
        }
        Ok(out)
    }

    /// Start of the newest non-gap bucket of the series across all tiers, if any.
    pub fn newest_stamp_s(&self, series: &str) -> io::Result<Option<u64>> {
        let Some(block) = self.block_offset(series) else {
            return Ok(None);
        };
        let mut file = File::open(&self.path)?;
        let mut newest: Option<u64> = None;
        for (tier, (&step, &slots)) in TIER_STEPS_S.iter().zip(TIER_SLOTS.iter()).enumerate() {
            let mut buf = vec![0u8; slots as usize * RECORD_LEN];
            let got = read_available(&mut file, block + tier_base(tier), &mut buf)?;
            let full = got / RECORD_LEN;
            for (slot, record) in buf.chunks_exact(RECORD_LEN).take(full).enumerate() {
                let stamp = le_u32(record, 0);
                let avg = f32::from_bits(le_u32(record, 4));
                let max = f32::from_bits(le_u32(record, 8));
                // The stamp must belong to this slot, and a gap does not count.
                if is_gap(avg, max) || u64::from(stamp) % u64::from(slots) != slot as u64 {
                    continue;
                }
                newest = newest.max(Some(u64::from(stamp) * u64::from(step)));
            }
        }
        Ok(newest)
    }

    /// Creation time stored in the header.
    pub fn created_unix_s(&self) -> u64 {
        self.created_unix_s
    }

    /// Current size of the file on disk, in bytes.
    pub fn file_len(&self) -> io::Result<u64> {
        Ok(fs::metadata(&self.path)?.len())
    }

    /// Offset of a series block, if the series is in the index.
    fn block_offset(&self, series: &str) -> Option<u64> {
        self.series
            .iter()
            .find(|s| s.key == series)
            .map(|s| s.offset)
    }
}

/// Table for [`crc32`], built at compile time.
const CRC32_TABLE: [u32; 256] = crc32_table();

const fn crc32_table() -> [u32; 256] {
    let mut table = [0u32; 256];
    let mut i = 0;
    while i < 256 {
        let mut crc = i as u32;
        let mut bit = 0;
        while bit < 8 {
            crc = if crc & 1 == 1 {
                0xEDB8_8320 ^ (crc >> 1)
            } else {
                crc >> 1
            };
            bit += 1;
        }
        table[i] = crc;
        i += 1;
    }
    table
}

/// CRC32 (IEEE 802.3, reflected polynomial 0xEDB88320) of `data`.
fn crc32(data: &[u8]) -> u32 {
    let mut crc = 0xFFFF_FFFFu32;
    for &byte in data {
        crc = CRC32_TABLE[((crc ^ u32::from(byte)) & 0xFF) as usize] ^ (crc >> 8);
    }
    !crc
}

fn invalid_input(reason: &'static str) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidInput, reason)
}

fn corrupt(reason: &'static str) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, reason)
}

/// Errors that mean the file is damaged, as opposed to a failing disk or
/// missing permissions, which are passed on to the caller.
fn is_damage(err: &io::Error) -> bool {
    matches!(
        err.kind(),
        io::ErrorKind::InvalidData | io::ErrorKind::UnexpectedEof
    )
}

fn le_u16(bytes: &[u8], at: usize) -> u16 {
    u16::from_le_bytes([bytes[at], bytes[at + 1]])
}

fn le_u32(bytes: &[u8], at: usize) -> u32 {
    u32::from_le_bytes([bytes[at], bytes[at + 1], bytes[at + 2], bytes[at + 3]])
}

fn le_u64(bytes: &[u8], at: usize) -> u64 {
    let mut raw = [0u8; 8];
    raw.copy_from_slice(&bytes[at..at + 8]);
    u64::from_le_bytes(raw)
}

/// Byte offset of a tier's ring inside a series block. `tier` must be valid.
fn tier_base(tier: usize) -> u64 {
    TIER_SLOTS[..tier]
        .iter()
        .map(|&slots| u64::from(slots) * RECORD_LEN as u64)
        .sum()
}

fn tier_step(tier: usize) -> io::Result<u32> {
    TIER_STEPS_S
        .get(tier)
        .copied()
        .ok_or_else(|| invalid_input("tier index out of range"))
}

fn encode_record(stamp: u32, avg: f32, max: f32) -> [u8; RECORD_LEN] {
    let mut record = [0u8; RECORD_LEN];
    record[0..4].copy_from_slice(&stamp.to_le_bytes());
    record[4..8].copy_from_slice(&avg.to_le_bytes());
    record[8..12].copy_from_slice(&max.to_le_bytes());
    record
}

/// Record used for new blocks. Its stamp never matches a real bucket, and its
/// NaN average reads as a gap, so a block that was never written reads as gaps.
fn blank_record() -> [u8; RECORD_LEN] {
    encode_record(u32::MAX, f32::NAN, f32::NAN)
}

/// Value of the record that holds bucket `quotient`, or `None` for a gap.
fn record_value(record: &[u8], quotient: u64) -> Option<(f32, f32)> {
    // The stamp keeps the low 32 bits of the quotient, as the format defines.
    if le_u32(record, 0) != quotient as u32 {
        return None;
    }
    let avg = f32::from_bits(le_u32(record, 4));
    let max = f32::from_bits(le_u32(record, 8));
    if is_gap(avg, max) {
        None
    } else {
        Some((avg, max))
    }
}

/// True when a record's average or maximum is not finite. The aggregator writes NaN only
/// for a gap, so any other non-finite value can only come from damage, and it reads as a
/// gap too.
fn is_gap(avg: f32, max: f32) -> bool {
    !avg.is_finite() || !max.is_finite()
}

fn encode_header(series_count: u32, created_unix_s: u64) -> [u8; HEADER_LEN] {
    let mut header = [0u8; HEADER_LEN];
    header[0..4].copy_from_slice(MAGIC);
    header[4..6].copy_from_slice(&VERSION.to_le_bytes());
    header[6..8].copy_from_slice(&(TIER_COUNT as u16).to_le_bytes());
    header[8..12].copy_from_slice(&series_count.to_le_bytes());
    header[12..20].copy_from_slice(&created_unix_s.to_le_bytes());
    for (tier, (step, slots)) in TIER_STEPS_S.iter().zip(TIER_SLOTS.iter()).enumerate() {
        let at = 20 + 8 * tier;
        header[at..at + 4].copy_from_slice(&step.to_le_bytes());
        header[at + 4..at + 8].copy_from_slice(&slots.to_le_bytes());
    }
    // Bytes 44..60 are padding and stay zero.
    let crc = crc32(&header[..HEADER_CRC_AT]);
    header[HEADER_CRC_AT..].copy_from_slice(&crc.to_le_bytes());
    header
}

/// Checks a header and returns its creation time and series count.
fn parse_header(header: &[u8; HEADER_LEN]) -> io::Result<(u64, u32)> {
    if &header[0..4] != MAGIC {
        return Err(corrupt("history file has a bad magic"));
    }
    if le_u16(header, 4) != VERSION {
        return Err(corrupt("history file has an unknown version"));
    }
    if le_u32(header, HEADER_CRC_AT) != crc32(&header[..HEADER_CRC_AT]) {
        return Err(corrupt("history header CRC mismatch"));
    }
    if usize::from(le_u16(header, 6)) != TIER_COUNT {
        return Err(corrupt("unexpected tier count"));
    }
    for (tier, (step, slots)) in TIER_STEPS_S.iter().zip(TIER_SLOTS.iter()).enumerate() {
        let at = 20 + 8 * tier;
        if le_u32(header, at) != *step || le_u32(header, at + 4) != *slots {
            return Err(corrupt("unexpected tier table"));
        }
    }
    Ok((le_u64(header, 12), le_u32(header, 8)))
}

/// Reads the header and index of an existing file. Returns `None` when the file
/// does not exist. Damage is reported as an error that [`is_damage`] accepts.
fn load(path: &Path) -> io::Result<Option<(u64, Vec<SeriesEntry>)>> {
    let file = match File::open(path) {
        Ok(file) => file,
        Err(err) if err.kind() == io::ErrorKind::NotFound => return Ok(None),
        Err(err) => return Err(err),
    };
    let mut reader = BufReader::new(file);
    let mut header = [0u8; HEADER_LEN];
    reader.read_exact(&mut header)?;
    let (created_unix_s, series_count) = parse_header(&header)?;

    let mut index = Vec::new();
    let mut keys_and_offsets = Vec::new();
    for _ in 0..series_count {
        let mut len = [0u8; 2];
        reader.read_exact(&mut len)?;
        let mut key = vec![0u8; usize::from(u16::from_le_bytes(len))];
        reader.read_exact(&mut key)?;
        let mut offset = [0u8; 8];
        reader.read_exact(&mut offset)?;
        index.extend_from_slice(&len);
        index.extend_from_slice(&key);
        index.extend_from_slice(&offset);
        let key = String::from_utf8(key).map_err(|_| corrupt("series key is not UTF-8"))?;
        keys_and_offsets.push((key, u64::from_le_bytes(offset)));
    }
    let mut index_crc = [0u8; 4];
    reader.read_exact(&mut index_crc)?;
    if u32::from_le_bytes(index_crc) != crc32(&index) {
        return Err(corrupt("history index CRC mismatch"));
    }

    let data_start = (HEADER_LEN + index.len() + 4) as u64;
    let mut series = Vec::with_capacity(keys_and_offsets.len());
    for (key, offset) in keys_and_offsets {
        if offset < data_start {
            return Err(corrupt("series block overlaps the index"));
        }
        series.push(SeriesEntry { key, offset });
    }
    Ok(Some((created_unix_s, series)))
}

/// Writes a complete history file to a temporary sibling and renames it over
/// `path`. Each entry is a series key and, for a series that already exists, the
/// offset of its block in the current file, which is copied; `None` gives a blank
/// block. Returns the series table of the new file.
fn write_file(
    path: &Path,
    created_unix_s: u64,
    entries: &[(String, Option<u64>)],
) -> io::Result<Vec<SeriesEntry>> {
    let index_len: usize = entries.iter().map(|(key, _)| 2 + key.len() + 8).sum();
    let data_start = (HEADER_LEN + index_len + 4) as u64;
    let mut index = Vec::with_capacity(index_len + 4);
    let mut series = Vec::with_capacity(entries.len());
    for (i, (key, _)) in entries.iter().enumerate() {
        let len = u16::try_from(key.len()).map_err(|_| invalid_input("series key too long"))?;
        let offset = data_start + i as u64 * SERIES_BLOCK_LEN;
        index.extend_from_slice(&len.to_le_bytes());
        index.extend_from_slice(key.as_bytes());
        index.extend_from_slice(&offset.to_le_bytes());
        series.push(SeriesEntry {
            key: key.clone(),
            offset,
        });
    }
    let index_crc = crc32(&index);
    index.extend_from_slice(&index_crc.to_le_bytes());
    let header = encode_header(entries.len() as u32, created_unix_s);

    let tmp = path.with_file_name(format!("{HISTORY_FILE}.tmp"));
    let written = write_temp(&tmp, path, &header, &index, entries);
    if let Err(err) = written.and_then(|()| fs::rename(&tmp, path)) {
        let _ = fs::remove_file(&tmp);
        return Err(err);
    }
    Ok(series)
}

/// Writes the body of a new file to `tmp`, copying series blocks from `live`
/// (the file being replaced) where an entry names an old offset.
fn write_temp(
    tmp: &Path,
    live: &Path,
    header: &[u8],
    index: &[u8],
    entries: &[(String, Option<u64>)],
) -> io::Result<()> {
    let mut old = if entries.iter().any(|(_, offset)| offset.is_some()) {
        Some(File::open(live)?)
    } else {
        None
    };
    let mut out = BufWriter::new(File::create(tmp)?);
    out.write_all(header)?;
    out.write_all(index)?;
    for (_, offset) in entries {
        match (offset, old.as_mut()) {
            (Some(offset), Some(file)) => out.write_all(&read_block(file, *offset)?)?,
            _ => write_blank_block(&mut out)?,
        }
    }
    out.flush()?;
    out.get_ref().sync_all()
}

fn write_blank_block(out: &mut impl Write) -> io::Result<()> {
    let blank = blank_record();
    for _ in 0..RECORDS_PER_SERIES {
        out.write_all(&blank)?;
    }
    Ok(())
}

/// Reads one series block. Records past the end of the file, including a partial
/// one, come back as blank records.
fn read_block(file: &mut File, offset: u64) -> io::Result<Vec<u8>> {
    let mut block = vec![0u8; SERIES_BLOCK_LEN as usize];
    let got = read_available(file, offset, &mut block)?;
    let full = got / RECORD_LEN;
    let blank = blank_record();
    for record in block.chunks_exact_mut(RECORD_LEN).skip(full) {
        record.copy_from_slice(&blank);
    }
    Ok(block)
}

/// Fills `buf` from `offset` and returns how many bytes the file had there.
/// Bytes past the end of a truncated file are left untouched.
fn read_available(file: &mut File, offset: u64, buf: &mut [u8]) -> io::Result<usize> {
    file.seek(SeekFrom::Start(offset))?;
    let mut total = 0;
    while total < buf.len() {
        match file.read(&mut buf[total..]) {
            Ok(0) => break,
            Ok(n) => total += n,
            Err(err) if err.kind() == io::ErrorKind::Interrupted => {}
            Err(err) => return Err(err),
        }
    }
    Ok(total)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::{SystemTime, UNIX_EPOCH};

    /// Byte offsets of the tier rings inside a series block (360 * 12 and (360 + 1440) * 12).
    const TIER_BASE: [usize; 3] = [0, 360 * 12, (360 + 1440) * 12];

    struct TempDir(PathBuf);

    impl TempDir {
        fn new(name: &str) -> Self {
            let nanos = SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .map_or(0, |d| d.as_nanos());
            let dir = std::env::temp_dir().join(format!(
                "vitalis-history-{name}-{}-{nanos}",
                std::process::id()
            ));
            fs::create_dir_all(&dir).expect("create test dir");
            Self(dir)
        }

        fn path(&self) -> &Path {
            &self.0
        }

        fn file(&self) -> PathBuf {
            self.0.join(HISTORY_FILE)
        }
    }

    impl Drop for TempDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    fn bucket(series: &str, tier: usize, bucket_start_s: u64, avg: f32, max: f32) -> BucketWrite {
        BucketWrite {
            series: series.to_owned(),
            tier,
            bucket_start_s,
            avg,
            max,
        }
    }

    fn open_file(dir: &TempDir, now_unix_s: u64) -> HistoryFile {
        HistoryFile::open(dir.path(), now_unix_s)
            .expect("open history")
            .file
    }

    fn read_bytes(path: &Path) -> Vec<u8> {
        fs::read(path).expect("read history bytes")
    }

    /// Offset of a series block, found by walking the index as stored on disk.
    fn series_offset(bytes: &[u8], key: &str) -> usize {
        let count = u32::from_le_bytes(bytes[8..12].try_into().unwrap()) as usize;
        let mut pos = HEADER_LEN;
        for _ in 0..count {
            let len = u16::from_le_bytes([bytes[pos], bytes[pos + 1]]) as usize;
            let name = &bytes[pos + 2..pos + 2 + len];
            let offset =
                u64::from_le_bytes(bytes[pos + 2 + len..pos + 10 + len].try_into().unwrap());
            if name == key.as_bytes() {
                return offset as usize;
            }
            pos += 10 + len;
        }
        panic!("series {key} is not in the index");
    }

    fn record_pos(bytes: &[u8], key: &str, tier: usize, slot: usize) -> usize {
        series_offset(bytes, key) + TIER_BASE[tier] + slot * 12
    }

    /// Replaces the history file with `damaged`, opens it and checks that the
    /// damaged bytes were moved aside and a fresh empty file was created.
    fn reopen_after_damage(dir: &TempDir, damaged: &[u8]) {
        fs::write(dir.file(), damaged).expect("write damaged file");
        let opened = HistoryFile::open(dir.path(), 2_000).expect("open after damage");
        assert!(opened.moved_corrupt, "damaged file must be moved aside");
        assert_eq!(
            read_bytes(&dir.path().join("history.vtr.corrupt")),
            damaged,
            "the moved file must hold the damaged bytes"
        );
        assert!(dir.file().exists(), "a fresh history file must exist");
        assert_eq!(opened.file.created_unix_s(), 2_000);
        assert!(opened.file.series_keys().is_empty());
    }

    /// Creates a file with series "a" and "b" and returns its bytes.
    fn two_series_bytes(dir: &TempDir) -> Vec<u8> {
        let mut file = open_file(dir, 1_000);
        file.ensure_series("a").expect("add a");
        file.ensure_series("b").expect("add b");
        read_bytes(&dir.file())
    }

    #[test]
    fn crc32_matches_ieee_check_value() {
        assert_eq!(crc32(b"123456789"), 0xCBF4_3926);
        assert_eq!(crc32(b""), 0);
    }

    #[test]
    fn new_file_has_header_with_magic_version_tiers_and_crc() {
        let dir = TempDir::new("header");
        let nested = dir.path().join("nested").join("data");
        let opened = HistoryFile::open(&nested, 1_700_000_000).expect("open");
        assert!(!opened.moved_corrupt);
        assert_eq!(opened.file.created_unix_s(), 1_700_000_000);
        assert!(opened.file.series_keys().is_empty());

        let bytes = read_bytes(&nested.join(HISTORY_FILE));
        assert_eq!(bytes.len(), 68, "header plus the CRC of an empty index");
        assert_eq!(&bytes[0..4], b"VTRH");
        assert_eq!(u16::from_le_bytes([bytes[4], bytes[5]]), 1);
        assert_eq!(u16::from_le_bytes([bytes[6], bytes[7]]), 3);
        assert_eq!(u32::from_le_bytes(bytes[8..12].try_into().unwrap()), 0);
        assert_eq!(
            u64::from_le_bytes(bytes[12..20].try_into().unwrap()),
            1_700_000_000
        );
        let tiers = [(10u32, 360u32), (60, 1440), (600, 1008)];
        for (i, (step, slots)) in tiers.into_iter().enumerate() {
            let at = 20 + 8 * i;
            assert_eq!(
                u32::from_le_bytes(bytes[at..at + 4].try_into().unwrap()),
                step
            );
            assert_eq!(
                u32::from_le_bytes(bytes[at + 4..at + 8].try_into().unwrap()),
                slots
            );
        }
        assert_eq!(
            u32::from_le_bytes(bytes[60..64].try_into().unwrap()),
            crc32(&bytes[..60])
        );
    }

    #[test]
    fn index_lists_series_in_order_and_its_crc_covers_it() {
        let dir = TempDir::new("index");
        let bytes = two_series_bytes(&dir);
        // Two entries of 2 + 1 + 8 bytes after the header, then the 4-byte CRC.
        assert_eq!(
            u32::from_le_bytes(bytes[86..90].try_into().unwrap()),
            crc32(&bytes[64..86])
        );
        assert_eq!(series_offset(&bytes, "a"), 90);
        assert_eq!(series_offset(&bytes, "b"), 90 + SERIES_BLOCK_LEN as usize);
        assert_eq!(open_file(&dir, 5_000).series_keys(), vec!["a", "b"]);
    }

    #[test]
    fn adding_a_series_rewrites_the_index_and_keeps_existing_data() {
        let dir = TempDir::new("add");
        let mut file = open_file(&dir, 1_000);
        file.ensure_series("a").expect("add a");
        file.write_buckets(&[bucket("a", 0, 1_000, 1.5, 2.5)])
            .expect("write");
        let before = series_offset(&read_bytes(&dir.file()), "a");

        file.ensure_series("b").expect("add b");
        assert!(
            !dir.path().join("history.vtr.tmp").exists(),
            "the temp file must be renamed away"
        );
        let after = series_offset(&read_bytes(&dir.file()), "a");
        assert_ne!(before, after, "the index grew, so existing blocks move");
        assert_eq!(
            file.read_buckets("a", 0, 1_000, 1).expect("read a"),
            vec![Some((1.5, 2.5))]
        );
        assert_eq!(
            file.read_buckets("b", 0, 1_000, 1).expect("read b"),
            vec![None]
        );

        let reopened = open_file(&dir, 9_000);
        assert_eq!(reopened.series_keys(), vec!["a", "b"]);
        assert_eq!(
            reopened.read_buckets("a", 0, 1_000, 1).expect("read"),
            vec![Some((1.5, 2.5))]
        );
    }

    #[test]
    fn stale_and_never_written_records_read_as_gaps() {
        let dir = TempDir::new("stamp");
        let mut file = open_file(&dir, 1_000);
        file.ensure_series("a").expect("add");
        // Tier 0, slot (1000 / 10) % 360 = 100.
        file.write_buckets(&[bucket("a", 0, 1_000, 1.0, 1.0)])
            .expect("write");
        assert_eq!(
            file.read_buckets("a", 0, 1_000, 1).expect("read"),
            vec![Some((1.0, 1.0))]
        );
        // One lap later the same slot is reused, so the old bucket is stale.
        file.write_buckets(&[bucket("a", 0, 4_600, 2.0, 2.0)])
            .expect("write second lap");
        assert_eq!(
            file.read_buckets("a", 0, 1_000, 1).expect("read stale"),
            vec![None]
        );
        assert_eq!(
            file.read_buckets("a", 0, 4_600, 1).expect("read new"),
            vec![Some((2.0, 2.0))]
        );
        // Slots that were never written read as gaps, in every tier.
        assert_eq!(
            file.read_buckets("a", 0, 1_010, 1).expect("read empty"),
            vec![None]
        );
        assert_eq!(
            file.read_buckets("a", 2, 600 * 5_000, 1)
                .expect("read tier 2"),
            vec![None]
        );
    }

    #[test]
    fn nan_average_is_an_explicit_gap() {
        let dir = TempDir::new("nan");
        let mut file = open_file(&dir, 1_000);
        file.ensure_series("a").expect("add");
        file.write_buckets(&[bucket("a", 1, 6_000, 3.0, 4.0)])
            .expect("write");
        file.write_buckets(&[bucket("a", 1, 6_060, f32::NAN, f32::NAN)])
            .expect("write pause");
        assert_eq!(
            file.read_buckets("a", 1, 6_000, 2).expect("read"),
            vec![Some((3.0, 4.0)), None]
        );
    }

    #[test]
    fn infinite_average_or_maximum_reads_as_a_gap() {
        let dir = TempDir::new("infinite");
        let mut file = open_file(&dir, 1_000);
        file.ensure_series("a").expect("add");
        file.write_buckets(&[
            bucket("a", 0, 1_000, f32::INFINITY, 1.0),
            bucket("a", 0, 1_010, 2.0, f32::NEG_INFINITY),
            bucket("a", 0, 1_020, 3.0, 4.0),
        ])
        .expect("write");
        assert_eq!(
            file.read_buckets("a", 0, 1_000, 3).expect("read"),
            vec![None, None, Some((3.0, 4.0))]
        );

        // The newest bucket of "b" is not finite, so the newest real bucket is the older one.
        file.ensure_series("b").expect("add b");
        file.write_buckets(&[
            bucket("b", 0, 1_000, 1.0, 1.0),
            bucket("b", 0, 1_010, f32::INFINITY, f32::INFINITY),
        ])
        .expect("write b");
        assert_eq!(
            file.newest_stamp_s("b").expect("newest"),
            Some(1_000),
            "a non-finite bucket does not count as the newest"
        );
    }

    #[test]
    fn file_size_depends_only_on_the_series_count() {
        let dir = TempDir::new("size");
        let mut file = open_file(&dir, 1_000);
        for key in ["a", "b", "c"] {
            file.ensure_series(key).expect("add");
        }
        // 64 header + 3 * (2 + 1 + 8) index bytes + 4 index CRC + 3 * 12 * (360 + 1440 + 1008).
        let expected = 64 + 33 + 4 + 3 * 33_696;
        assert_eq!(expected, 101_189);
        assert_eq!(file.file_len().expect("len"), expected);
        file.write_buckets(&[bucket("c", 2, 600 * 100_000, 1.0, 1.0)])
            .expect("write");
        assert_eq!(file.file_len().expect("len after write"), expected);
        assert_eq!(fs::metadata(dir.file()).expect("metadata").len(), expected);
    }

    #[test]
    fn bad_magic_moves_the_file_aside() {
        let dir = TempDir::new("magic");
        let mut bytes = two_series_bytes(&dir);
        bytes[0] ^= 0xFF;
        reopen_after_damage(&dir, &bytes);
    }

    #[test]
    fn bad_header_crc_moves_the_file_aside() {
        let dir = TempDir::new("header-crc");
        let mut bytes = two_series_bytes(&dir);
        bytes[12] ^= 0x01; // creation time, covered by the header CRC
        reopen_after_damage(&dir, &bytes);
    }

    #[test]
    fn bad_index_crc_moves_the_file_aside() {
        let dir = TempDir::new("index-crc");
        let mut bytes = two_series_bytes(&dir);
        bytes[66] ^= 0x20; // first byte of key "a": the index CRC no longer matches
        reopen_after_damage(&dir, &bytes);
    }

    #[test]
    fn unknown_version_moves_the_file_aside() {
        let dir = TempDir::new("version");
        let mut bytes = two_series_bytes(&dir);
        bytes[4..6].copy_from_slice(&2u16.to_le_bytes());
        let crc = crc32(&bytes[..60]);
        bytes[60..64].copy_from_slice(&crc.to_le_bytes()); // valid CRC, so only the version is wrong
        reopen_after_damage(&dir, &bytes);
    }

    #[test]
    fn a_new_corrupt_file_replaces_the_previous_one() {
        let dir = TempDir::new("replace");
        fs::write(dir.path().join("history.vtr.corrupt"), b"older damage").expect("seed");
        let mut bytes = two_series_bytes(&dir);
        bytes[0] ^= 0xFF;
        reopen_after_damage(&dir, &bytes);
    }

    #[test]
    fn truncated_file_reads_missing_parts_as_gaps() {
        let dir = TempDir::new("truncated");
        let mut file = open_file(&dir, 1_000);
        file.ensure_series("a").expect("add a");
        file.ensure_series("b").expect("add b");
        file.write_buckets(&[
            bucket("b", 0, 1_000, 4.0, 5.0),
            bucket("b", 0, 1_010, 6.0, 7.0),
        ])
        .expect("write");
        let bytes = read_bytes(&dir.file());
        // Cut inside the tier 0 ring of "b": slot 100 survives, slot 101 is partial.
        let cut = record_pos(&bytes, "b", 0, 101) + 5;
        fs::write(dir.file(), &bytes[..cut]).expect("truncate");

        let reopened = HistoryFile::open(dir.path(), 2_000).expect("open truncated");
        assert!(
            !reopened.moved_corrupt,
            "a cut inside the series data is not index damage"
        );
        let file = reopened.file;
        assert_eq!(
            file.read_buckets("b", 0, 1_000, 2).expect("read"),
            vec![Some((4.0, 5.0)), None]
        );
        let wide = file.read_buckets("b", 0, 1_000, 400).expect("wide read");
        assert_eq!(wide.len(), 400);
        assert_eq!(wide[0], Some((4.0, 5.0)));
        assert!(wide[1..].iter().all(Option::is_none));
        assert_eq!(
            file.read_buckets("b", 1, 0, 10).expect("tier 1"),
            vec![None; 10]
        );
        assert_eq!(
            file.read_buckets("a", 0, 1_000, 3).expect("series a"),
            vec![None; 3]
        );

        // Cut at the start of the first series block: every record reads as a gap.
        fs::write(dir.file(), &bytes[..series_offset(&bytes, "a")]).expect("truncate more");
        let file = HistoryFile::open(dir.path(), 3_000).expect("open").file;
        assert_eq!(
            file.read_buckets("b", 0, 1_000, 2).expect("read"),
            vec![None, None]
        );
    }

    #[test]
    fn flipped_stamp_reads_as_gap_and_flipped_average_keeps_the_stamp() {
        let dir = TempDir::new("flip");
        let mut file = open_file(&dir, 1_000);
        file.ensure_series("a").expect("add");
        file.write_buckets(&[bucket("a", 0, 1_000, 3.0, 4.0)])
            .expect("write");
        let original = read_bytes(&dir.file());
        let pos = record_pos(&original, "a", 0, 100);

        let mut stamp_hit = original.clone();
        stamp_hit[pos] ^= 0x01;
        fs::write(dir.file(), &stamp_hit).expect("write stamp hit");
        assert_eq!(
            open_file(&dir, 2_000)
                .read_buckets("a", 0, 1_000, 1)
                .expect("read"),
            vec![None]
        );

        let mut avg_hit = original;
        avg_hit[pos + 4] ^= 0x01;
        fs::write(dir.file(), &avg_hit).expect("write avg hit");
        let values = open_file(&dir, 2_000)
            .read_buckets("a", 0, 1_000, 1)
            .expect("read");
        let (avg, max) = values[0].expect("the stamp still matches");
        assert_ne!(avg.to_bits(), 3.0f32.to_bits());
        assert_eq!(max.to_bits(), 4.0f32.to_bits());
    }

    #[test]
    fn read_spans_the_end_of_the_ring() {
        let dir = TempDir::new("wrap");
        let mut file = open_file(&dir, 1_000);
        file.ensure_series("a").expect("add");
        // Buckets 359, 360 and 361 use slots 359, 0 and 1.
        file.write_buckets(&[
            bucket("a", 0, 3_590, 1.0, 1.0),
            bucket("a", 0, 3_600, 2.0, 2.0),
            bucket("a", 0, 3_610, 3.0, 3.0),
        ])
        .expect("write");
        assert_eq!(
            file.read_buckets("a", 0, 3_590, 4).expect("read"),
            vec![Some((1.0, 1.0)), Some((2.0, 2.0)), Some((3.0, 3.0)), None]
        );
    }

    #[test]
    fn drop_series_rewrites_the_index_without_them() {
        let dir = TempDir::new("drop");
        let mut file = open_file(&dir, 1_000);
        for key in ["a", "b", "c"] {
            file.ensure_series(key).expect("add");
        }
        file.write_buckets(&[bucket("b", 0, 1_000, 5.0, 6.0)])
            .expect("write");
        file.drop_series(&["a".to_owned(), "c".to_owned()])
            .expect("drop");
        assert_eq!(file.series_keys(), vec!["b"]);
        assert_eq!(
            file.read_buckets("b", 0, 1_000, 1).expect("read"),
            vec![Some((5.0, 6.0))]
        );
        assert!(!dir.path().join("history.vtr.tmp").exists());
        assert_eq!(file.file_len().expect("len"), (64 + 11 + 4 + 33_696) as u64);
        assert_eq!(open_file(&dir, 2_000).series_keys(), vec!["b"]);
    }

    #[test]
    fn newest_stamp_is_the_latest_non_gap_bucket() {
        let dir = TempDir::new("newest");
        let mut file = open_file(&dir, 1_000);
        file.ensure_series("a").expect("add a");
        file.ensure_series("b").expect("add b");
        file.write_buckets(&[
            bucket("a", 2, 600_000, 1.0, 1.0),
            bucket("a", 0, 1_000_000, 2.0, 2.0),
            bucket("b", 2, 3_000, f32::NAN, f32::NAN),
        ])
        .expect("write");
        assert_eq!(file.newest_stamp_s("a").expect("newest a"), Some(1_000_000));
        assert_eq!(file.newest_stamp_s("b").expect("newest b"), None);
        assert_eq!(
            file.newest_stamp_s("missing").expect("newest missing"),
            None
        );
    }

    #[test]
    fn invalid_batch_writes_nothing_and_bad_tier_is_an_error() {
        let dir = TempDir::new("reject");
        let mut file = open_file(&dir, 1_000);
        file.ensure_series("a").expect("add");
        let batch = [
            bucket("a", 0, 1_000, 1.0, 1.0),
            bucket("missing", 0, 1_000, 1.0, 1.0),
        ];
        assert!(file.write_buckets(&batch).is_err());
        assert_eq!(
            file.read_buckets("a", 0, 1_000, 1).expect("read"),
            vec![None]
        );
        assert!(file
            .write_buckets(&[bucket("a", 3, 1_000, 1.0, 1.0)])
            .is_err());
        assert!(file.read_buckets("a", 3, 1_000, 1).is_err());
    }

    #[test]
    fn a_valid_header_with_another_tier_table_moves_the_file_aside() {
        let dir = TempDir::new("tier-table");
        let mut bytes = two_series_bytes(&dir);
        // The step of tier 1 is 61 s, not 60 s. The header CRC is recomputed, so only the table is wrong.
        bytes[28..32].copy_from_slice(&61u32.to_le_bytes());
        let crc = crc32(&bytes[..HEADER_CRC_AT]);
        bytes[HEADER_CRC_AT..HEADER_LEN].copy_from_slice(&crc.to_le_bytes());
        reopen_after_damage(&dir, &bytes);
    }
}
