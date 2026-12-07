//! Installed memory modules for the memory panel (`MEMORY_INFO`).
//!
//! The SMBIOS table comes from `GetSystemFirmwareTable('RSMB', 0)`, which needs neither elevation nor a
//! driver. Each Memory Device structure (type 17) gives the size of one module, its memory type and its
//! speeds. The table is read once, the first time the memory panel asks for it, and the answer is kept for
//! the life of the sampler (a failed read is kept too), as the processor model is.
//!
//! CAS latency is not reported. It lives in the module's SPD, and reading the SPD needs a kernel driver,
//! which Vitalis does not install (FR-032).

use std::collections::BTreeMap;
use std::ptr::null_mut;

use windows_sys::Win32::System::SystemInformation::GetSystemFirmwareTable;

use crate::{MemoryInfo, MemoryKind, Reason, Sampled};

/// The firmware table provider signature 'RSMB', which returns the raw SMBIOS table.
const RSMB: u32 = 0x5253_4D42;
/// The table id that 'RSMB' takes. It is always zero.
const RSMB_TABLE_ID: u32 = 0;
/// Bytes before the structure table in the `RawSMBIOSData` buffer: four u8 fields and a u32 length.
const RAW_HEADER_LEN: usize = 8;
/// The structure type of a Memory Device.
const TYPE_MEMORY_DEVICE: u8 = 17;
/// The structure type that ends the table.
const TYPE_END_OF_TABLE: u8 = 127;

/// One kibibyte and one mebibyte, for the size units of the Size field.
const KIB: u64 = 1 << 10;
const MIB: u64 = 1 << 20;

/// Offsets in the formatted area of a Memory Device (SMBIOS 3.x, type 17).
const OFFSET_SIZE: usize = 0x0C;
const OFFSET_MEMORY_TYPE: usize = 0x12;
const OFFSET_SPEED: usize = 0x15;
const OFFSET_EXTENDED_SIZE: usize = 0x1C;
const OFFSET_CONFIGURED_SPEED: usize = 0x20;
const OFFSET_EXTENDED_SPEED: usize = 0x54;
const OFFSET_EXTENDED_CONFIGURED_SPEED: usize = 0x58;

/// One installed memory module, as its Memory Device structure describes it. Empty slots are not
/// represented: [`parse_memory_devices`] leaves them out.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct MemoryDevice {
    /// Size in bytes. `None` when the module is installed but its size is not reported.
    pub size_bytes: Option<u64>,
    /// Memory type. `None` when the structure is too short or the type is not one of [`MemoryKind`].
    pub kind: Option<MemoryKind>,
    /// Nominal speed in mega-transfers per second, from the Speed field.
    pub speed_mts: Option<u32>,
    /// Configured speed in mega-transfers per second, from the Configured Memory Speed field.
    pub configured_speed_mts: Option<u32>,
}

/// Reads the installed modules once and keeps the answer for the life of the sampler.
#[derive(Debug, Default)]
pub struct MemoryInfoSampler {
    /// The summary, or the reason it is unavailable. `None` until the first request.
    info: Option<Sampled<MemoryInfo>>,
}

impl MemoryInfoSampler {
    /// The installed memory. The SMBIOS table is read on the first call only.
    pub fn sample(&mut self) -> Sampled<MemoryInfo> {
        self.sample_with(read_smbios)
    }

    /// The summary of the table that `read` returns, read on the first call only. A table that cannot be
    /// read, or that lists no installed module, is `NoSensor`, and that answer is kept as well.
    fn sample_with(&mut self, read: impl FnOnce() -> Option<Vec<u8>>) -> Sampled<MemoryInfo> {
        self.info
            .get_or_insert_with(|| match read() {
                Some(raw) => summarize(&parse_memory_devices(&raw)),
                None => Err(Reason::NoSensor),
            })
            .clone()
    }
}

/// The raw SMBIOS table (`RawSMBIOSData`), or `None` when the firmware does not provide it.
fn read_smbios() -> Option<Vec<u8>> {
    // SAFETY: a null buffer with size zero asks only for the size of the table, which the call returns.
    let size = unsafe { GetSystemFirmwareTable(RSMB, RSMB_TABLE_ID, null_mut(), 0) };
    if size == 0 {
        return None;
    }
    let mut buffer = vec![0u8; size as usize];
    // SAFETY: the buffer is `size` bytes long, and the call writes at most that many bytes into it.
    let written = unsafe { GetSystemFirmwareTable(RSMB, RSMB_TABLE_ID, buffer.as_mut_ptr(), size) };
    if written == 0 || written > size {
        return None;
    }
    buffer.truncate(written as usize);
    Some(buffer)
}

/// Parses the installed Memory Device structures of a `RawSMBIOSData` buffer, in table order. Empty slots
/// (size zero) and structures that are too short or cut off are left out; the parse never panics.
pub fn parse_memory_devices(raw: &[u8]) -> Vec<MemoryDevice> {
    let Some(header) = raw.get(..RAW_HEADER_LEN) else {
        return Vec::new();
    };
    let declared = u32::from_le_bytes([header[4], header[5], header[6], header[7]]) as usize;
    let body = &raw[RAW_HEADER_LEN..];
    let table = &body[..declared.min(body.len())];

    let mut devices = Vec::new();
    let mut at = 0usize;
    while at + 4 <= table.len() {
        let structure_type = table[at];
        let formatted_len = usize::from(table[at + 1]);
        let formatted_end = at + formatted_len;
        if formatted_len < 4 || formatted_end > table.len() {
            break;
        }
        let Some(next) = string_set_end(table, formatted_end) else {
            break;
        };
        if structure_type == TYPE_END_OF_TABLE {
            break;
        }
        if structure_type == TYPE_MEMORY_DEVICE {
            if let Some(device) = device_from(&table[at..formatted_end]) {
                devices.push(device);
            }
        }
        at = next;
    }
    devices
}

/// The device of one Memory Device structure. `None` for an empty slot and for a structure too short to
/// give its size. A missing type, speed or configured speed is `None` in the device.
fn device_from(formatted: &[u8]) -> Option<MemoryDevice> {
    let size_bytes = match word(formatted, OFFSET_SIZE)? {
        0 => return None,
        0xFFFF => None,
        0x7FFF => match dword(formatted, OFFSET_EXTENDED_SIZE).map(|mib| mib & 0x7FFF_FFFF) {
            Some(0) => return None,
            Some(mib) => Some(u64::from(mib) * MIB),
            None => None,
        },
        size if (size & 0x8000) != 0 => Some(u64::from(size & 0x7FFF) * KIB),
        size => Some(u64::from(size) * MIB),
    };
    Some(MemoryDevice {
        size_bytes,
        kind: byte(formatted, OFFSET_MEMORY_TYPE).and_then(memory_kind_of),
        speed_mts: speed_field(formatted, OFFSET_SPEED, OFFSET_EXTENDED_SPEED),
        configured_speed_mts: speed_field(
            formatted,
            OFFSET_CONFIGURED_SPEED,
            OFFSET_EXTENDED_CONFIGURED_SPEED,
        ),
    })
}

/// A nominal or configured speed. Zero is unknown, and 0xFFFF defers to the extended dword at `extended_at`.
/// A field that the structure is too short to hold is unknown too.
fn speed_field(formatted: &[u8], at: usize, extended_at: usize) -> Option<u32> {
    match word(formatted, at)? {
        0 => None,
        0xFFFF => dword(formatted, extended_at)
            .map(|mts| mts & 0x7FFF_FFFF)
            .filter(|&mts| mts != 0),
        mts => Some(u32::from(mts)),
    }
}

/// The byte at `at`, when the structure is long enough to hold it.
fn byte(formatted: &[u8], at: usize) -> Option<u8> {
    formatted.get(at).copied()
}

/// The little-endian word at `at`, when the structure is long enough to hold it.
fn word(formatted: &[u8], at: usize) -> Option<u16> {
    let bytes: [u8; 2] = formatted.get(at..at + 2)?.try_into().ok()?;
    Some(u16::from_le_bytes(bytes))
}

/// The little-endian dword at `at`, when the structure is long enough to hold it.
fn dword(formatted: &[u8], at: usize) -> Option<u32> {
    let bytes: [u8; 4] = formatted.get(at..at + 4)?.try_into().ok()?;
    Some(u32::from_le_bytes(bytes))
}

/// The offset just past the string set that starts at `start`. A string set ends with a double NUL, which
/// an empty set has at once. `None` when the table ends before the double NUL.
fn string_set_end(table: &[u8], start: usize) -> Option<usize> {
    (start..table.len().saturating_sub(1))
        .find(|&at| table[at] == 0 && table[at + 1] == 0)
        .map(|at| at + 2)
}

/// Sums the installed modules into the panel's hardware summary. `installed_bytes` adds the modules whose
/// size is known. The speed is the most common configured speed among the modules, or the most common
/// nominal speed when no module reports a configured one; a tie goes to the lowest speed. The kind is the
/// most common kind. Without any module the answer is `NoSensor`.
pub fn summarize(devices: &[MemoryDevice]) -> Sampled<MemoryInfo> {
    if devices.is_empty() {
        return Err(Reason::NoSensor);
    }
    let installed_bytes = devices
        .iter()
        .filter_map(|device| device.size_bytes)
        .fold(0u64, u64::saturating_add);
    let module_count = u32::try_from(devices.len()).unwrap_or(u32::MAX);
    let kind = most_common(devices.iter().filter_map(|device| device.kind));
    let speed_mts = most_common(
        devices
            .iter()
            .filter_map(|device| device.configured_speed_mts),
    )
    .or_else(|| most_common(devices.iter().filter_map(|device| device.speed_mts)));
    Ok(MemoryInfo {
        installed_bytes,
        module_count,
        kind,
        speed_mts,
    })
}

/// The most common value, or `None` when there is none. A tie goes to the lowest value.
fn most_common<T: Ord + Copy>(values: impl Iterator<Item = T>) -> Option<T> {
    let mut counts: BTreeMap<T, u32> = BTreeMap::new();
    for value in values {
        *counts.entry(value).or_default() += 1;
    }
    counts
        .into_iter()
        .max_by(|a, b| a.1.cmp(&b.1).then(b.0.cmp(&a.0)))
        .map(|(value, _)| value)
}

/// The memory type of the Memory Type field, or `None` for a code that the core does not name.
fn memory_kind_of(code: u8) -> Option<MemoryKind> {
    Some(match code {
        0x13 => MemoryKind::Ddr2,
        0x18 => MemoryKind::Ddr3,
        0x1A => MemoryKind::Ddr4,
        0x1C => MemoryKind::Lpddr2,
        0x1D => MemoryKind::Lpddr3,
        0x1E => MemoryKind::Lpddr4,
        0x22 => MemoryKind::Ddr5,
        0x23 => MemoryKind::Lpddr5,
        _ => return None,
    })
}

#[cfg(test)]
mod tests {
    use std::cell::Cell;

    use super::*;

    const GIB: u64 = 1 << 30;

    /// Writes `value` into the formatted area at `at`.
    fn put(formatted: &mut [u8], at: usize, value: &[u8]) {
        formatted[at..at + value.len()].copy_from_slice(value);
    }

    /// A Memory Device of `length` formatted bytes. `set` writes its fields; `strings` form the string set,
    /// and an empty list gives the empty string set of two NUL bytes.
    fn device(length: usize, set: impl FnOnce(&mut [u8]), strings: &[&str]) -> Vec<u8> {
        let mut formatted = vec![0u8; length];
        formatted[0] = TYPE_MEMORY_DEVICE;
        formatted[1] = length as u8;
        formatted[2] = 0x20;
        set(formatted.as_mut_slice());
        let mut bytes = formatted;
        if strings.is_empty() {
            bytes.extend_from_slice(&[0, 0]);
        }
        for text in strings {
            bytes.extend_from_slice(text.as_bytes());
            bytes.push(0);
        }
        if !strings.is_empty() {
            bytes.push(0);
        }
        bytes
    }

    /// The end-of-table structure: type 127, formatted length 4 and the empty string set.
    fn end_of_table() -> Vec<u8> {
        vec![TYPE_END_OF_TABLE, 4, 0xFF, 0x7F, 0, 0]
    }

    /// A `RawSMBIOSData` buffer around the structures: the header of SMBIOS 3.7, then the table.
    fn raw(structures: &[Vec<u8>]) -> Vec<u8> {
        let table: Vec<u8> = structures.concat();
        let mut buffer = vec![0x00, 3, 7, 0];
        buffer.extend_from_slice(&(table.len() as u32).to_le_bytes());
        buffer.extend_from_slice(&table);
        buffer
    }

    /// A DDR5 module of 32 GiB: the size word is 0x7FFF and the size is in the extended field. Nominal
    /// 6400 MT/s, configured 6000 MT/s.
    fn ddr5_32_gib() -> Vec<u8> {
        device(
            0x5B,
            |f| {
                put(f, 0x0C, &0x7FFFu16.to_le_bytes());
                put(f, 0x12, &[0x22]);
                put(f, 0x15, &6400u16.to_le_bytes());
                put(f, 0x1C, &32_768u32.to_le_bytes());
                put(f, 0x20, &6000u16.to_le_bytes());
            },
            &["DIMM A1"],
        )
    }

    /// A DDR4 module of 8 GiB at 3200 MT/s, nominal and configured.
    fn ddr4_8_gib() -> Vec<u8> {
        device(
            0x22,
            |f| {
                put(f, 0x0C, &8192u16.to_le_bytes());
                put(f, 0x12, &[0x1A]);
                put(f, 0x15, &3200u16.to_le_bytes());
                put(f, 0x20, &3200u16.to_le_bytes());
            },
            &[],
        )
    }

    fn module(
        size_bytes: Option<u64>,
        kind: Option<MemoryKind>,
        speed: Option<u32>,
        configured: Option<u32>,
    ) -> MemoryDevice {
        MemoryDevice {
            size_bytes,
            kind,
            speed_mts: speed,
            configured_speed_mts: configured,
        }
    }

    #[test]
    fn two_ddr5_modules_report_the_configured_speed_and_the_summed_size() {
        let devices = parse_memory_devices(&raw(&[ddr5_32_gib(), ddr5_32_gib(), end_of_table()]));
        assert_eq!(devices.len(), 2);
        assert_eq!(devices[0].size_bytes, Some(32 * GIB));
        assert_eq!(devices[0].kind, Some(MemoryKind::Ddr5));
        assert_eq!(devices[0].speed_mts, Some(6400), "nominal");
        assert_eq!(devices[0].configured_speed_mts, Some(6000), "configured");

        assert_eq!(
            summarize(&devices),
            Ok(MemoryInfo {
                installed_bytes: 64 * GIB,
                module_count: 2,
                kind: Some(MemoryKind::Ddr5),
                speed_mts: Some(6000),
            })
        );
    }

    #[test]
    fn four_ddr4_modules_at_3200_are_summed() {
        let structures = [
            ddr4_8_gib(),
            ddr4_8_gib(),
            ddr4_8_gib(),
            ddr4_8_gib(),
            end_of_table(),
        ];
        let info = summarize(&parse_memory_devices(&raw(&structures)));
        assert_eq!(
            info,
            Ok(MemoryInfo {
                installed_bytes: 32 * GIB,
                module_count: 4,
                kind: Some(MemoryKind::Ddr4),
                speed_mts: Some(3200),
            })
        );
    }

    #[test]
    fn an_empty_slot_is_ignored() {
        let empty = device(0x22, |f| put(f, 0x0C, &0u16.to_le_bytes()), &[]);
        let devices = parse_memory_devices(&raw(&[empty, ddr4_8_gib(), end_of_table()]));
        assert_eq!(devices.len(), 1);
        assert_eq!(devices[0].size_bytes, Some(8 * GIB));
    }

    #[test]
    fn a_table_with_only_empty_slots_has_no_installed_module() {
        let empty = device(0x22, |f| put(f, 0x0C, &0u16.to_le_bytes()), &[]);
        let devices = parse_memory_devices(&raw(&[empty, end_of_table()]));
        assert!(devices.is_empty());
        assert_eq!(summarize(&devices), Err(Reason::NoSensor));
    }

    #[test]
    fn extended_size_in_megabytes_is_used_when_the_size_word_is_0x7fff() {
        // Bit 31 of the extended dword is reserved, so only bits 0 to 30 count: 0x8000_4000 is 16384 MB.
        let module = device(
            0x20,
            |f| {
                put(f, 0x0C, &0x7FFFu16.to_le_bytes());
                put(f, 0x1C, &0x8000_4000u32.to_le_bytes());
            },
            &[],
        );
        let devices = parse_memory_devices(&raw(&[module, end_of_table()]));
        assert_eq!(devices[0].size_bytes, Some(16 * GIB));
    }

    #[test]
    fn size_in_kilobytes_when_bit_15_is_set() {
        // 0x8000 | 1024 is 1024 KB, which is 1 MiB.
        let module = device(0x0E, |f| put(f, 0x0C, &0x8400u16.to_le_bytes()), &[]);
        let devices = parse_memory_devices(&raw(&[module, end_of_table()]));
        assert_eq!(devices[0].size_bytes, Some(MIB));
        assert_eq!(devices[0].kind, None, "a short structure has no type");
        assert_eq!(devices[0].speed_mts, None, "and no speed");
        assert_eq!(devices[0].configured_speed_mts, None);
    }

    #[test]
    fn speed_0xffff_uses_the_extended_speed() {
        let module = device(
            0x5C,
            |f| {
                put(f, 0x0C, &0x2000u16.to_le_bytes());
                put(f, 0x15, &0xFFFFu16.to_le_bytes());
                put(f, 0x54, &5600u32.to_le_bytes());
            },
            &[],
        );
        let devices = parse_memory_devices(&raw(&[module, end_of_table()]));
        assert_eq!(devices[0].speed_mts, Some(5600));
        assert_eq!(
            devices[0].configured_speed_mts, None,
            "a zero configured speed is unknown"
        );
    }

    #[test]
    fn configured_speed_0xffff_uses_the_extended_configured_speed() {
        let module = device(
            0x5C,
            |f| {
                put(f, 0x0C, &0x2000u16.to_le_bytes());
                put(f, 0x15, &4800u16.to_le_bytes());
                put(f, 0x20, &0xFFFFu16.to_le_bytes());
                put(f, 0x58, &5200u32.to_le_bytes());
            },
            &[],
        );
        let devices = parse_memory_devices(&raw(&[module, end_of_table()]));
        assert_eq!(devices[0].speed_mts, Some(4800));
        assert_eq!(devices[0].configured_speed_mts, Some(5200));
    }

    #[test]
    fn a_truncated_structure_is_skipped_without_a_panic() {
        // A Memory Device that claims 0x5B formatted bytes but the buffer ends after 12 bytes.
        let mut cut = vec![TYPE_MEMORY_DEVICE, 0x5B, 0x20, 0x00];
        cut.extend_from_slice(&[0; 8]);
        let devices = parse_memory_devices(&raw(&[ddr4_8_gib(), cut]));
        assert_eq!(
            devices.len(),
            1,
            "the complete module is kept, the cut one is not"
        );

        // A Memory Device whose formatted area ends before the Size field has no size and is skipped.
        let short = device(0x0C, |_| {}, &[]);
        assert!(parse_memory_devices(&raw(&[short, end_of_table()])).is_empty());

        // A string set that never ends stops the parse after the structures before it.
        let mut open = device(0x22, |f| put(f, 0x0C, &0x2000u16.to_le_bytes()), &[]);
        open.truncate(open.len() - 2);
        open.extend_from_slice(b"AB");
        let devices = parse_memory_devices(&raw(&[ddr4_8_gib(), open]));
        assert_eq!(devices.len(), 1);
    }

    #[test]
    fn a_string_set_is_skipped_up_to_its_double_nul() {
        let named = device(
            0x22,
            |f| {
                put(f, 0x0C, &0x2000u16.to_le_bytes());
                put(f, 0x12, &[0x1A]);
            },
            &["Bank 0", "DIMM A1"],
        );
        let devices = parse_memory_devices(&raw(&[named, ddr4_8_gib(), end_of_table()]));
        assert_eq!(devices.len(), 2);
        assert_eq!(devices[0].size_bytes, Some(8 * GIB));
        assert_eq!(
            devices[1].size_bytes,
            Some(8 * GIB),
            "the structure after the strings is read"
        );
    }

    #[test]
    fn garbage_input_gives_no_devices() {
        assert!(parse_memory_devices(&[]).is_empty());
        assert!(parse_memory_devices(&[1, 2, 3]).is_empty());
        assert!(parse_memory_devices(&[0xFF; 64]).is_empty());
        // A structure whose formatted length is below its own header is not a structure.
        assert!(parse_memory_devices(&raw(&[vec![TYPE_MEMORY_DEVICE, 2, 0, 0, 0, 0]])).is_empty());
    }

    #[test]
    fn the_memory_type_codes_map_to_kinds_and_others_to_none() {
        assert_eq!(memory_kind_of(0x13), Some(MemoryKind::Ddr2));
        assert_eq!(memory_kind_of(0x18), Some(MemoryKind::Ddr3));
        assert_eq!(memory_kind_of(0x1A), Some(MemoryKind::Ddr4));
        assert_eq!(memory_kind_of(0x1C), Some(MemoryKind::Lpddr2));
        assert_eq!(memory_kind_of(0x1D), Some(MemoryKind::Lpddr3));
        assert_eq!(memory_kind_of(0x1E), Some(MemoryKind::Lpddr4));
        assert_eq!(memory_kind_of(0x22), Some(MemoryKind::Ddr5));
        assert_eq!(memory_kind_of(0x23), Some(MemoryKind::Lpddr5));
        assert_eq!(memory_kind_of(0x00), None, "other");
        assert_eq!(memory_kind_of(0x12), None, "DDR is not a kind of the core");
        assert_eq!(memory_kind_of(0x20), None, "HBM is not a kind of the core");
    }

    #[test]
    fn the_configured_speed_is_the_most_common_and_a_tie_takes_the_lowest() {
        let ddr5 = |configured| {
            module(
                Some(8 * GIB),
                Some(MemoryKind::Ddr5),
                Some(6400),
                configured,
            )
        };
        let most = [
            ddr5(Some(6000)),
            ddr5(Some(6000)),
            ddr5(Some(6000)),
            ddr5(Some(5600)),
        ];
        assert_eq!(summarize(&most).map(|info| info.speed_mts), Ok(Some(6000)));

        let tie = [ddr5(Some(6000)), ddr5(Some(5600))];
        assert_eq!(summarize(&tie).map(|info| info.speed_mts), Ok(Some(5600)));
    }

    #[test]
    fn the_nominal_speed_is_used_when_no_module_reports_a_configured_one() {
        let nominal = |speed| module(Some(8 * GIB), None, Some(speed), None);
        let devices = [nominal(4800), nominal(4800), nominal(3200)];
        assert_eq!(
            summarize(&devices).map(|info| info.speed_mts),
            Ok(Some(4800))
        );
    }

    #[test]
    fn the_kind_is_the_most_common_and_is_none_without_a_known_kind() {
        let ddr4 = module(Some(8 * GIB), Some(MemoryKind::Ddr4), None, None);
        let ddr5 = module(Some(8 * GIB), Some(MemoryKind::Ddr5), None, None);
        assert_eq!(
            summarize(&[ddr4, ddr5, ddr5]).map(|info| info.kind),
            Ok(Some(MemoryKind::Ddr5))
        );
        let unknown = module(Some(8 * GIB), None, None, None);
        assert_eq!(summarize(&[unknown]).map(|info| info.kind), Ok(None));
    }

    #[test]
    fn a_module_without_a_size_is_counted_but_adds_no_bytes() {
        let known = module(Some(8 * GIB), Some(MemoryKind::Ddr4), None, None);
        let unknown = module(None, Some(MemoryKind::Ddr4), None, None);
        assert_eq!(
            summarize(&[known, unknown]),
            Ok(MemoryInfo {
                installed_bytes: 8 * GIB,
                module_count: 2,
                kind: Some(MemoryKind::Ddr4),
                speed_mts: None,
            })
        );
    }

    #[test]
    fn no_module_is_no_sensor() {
        assert_eq!(summarize(&[]), Err(Reason::NoSensor));
    }

    #[test]
    fn the_table_is_read_once_and_a_failed_read_is_kept() {
        let reads = Cell::new(0);
        let mut sampler = MemoryInfoSampler::default();
        let first = sampler.sample_with(|| {
            reads.set(reads.get() + 1);
            Some(raw(&[ddr4_8_gib(), end_of_table()]))
        });
        assert_eq!(first.map(|info| info.module_count), Ok(1));
        let again = sampler.sample_with(|| panic!("the table is read once"));
        assert_eq!(again.map(|info| info.module_count), Ok(1));
        assert_eq!(reads.get(), 1);

        let mut failed = MemoryInfoSampler::default();
        assert_eq!(failed.sample_with(|| None), Err(Reason::NoSensor));
        assert_eq!(
            failed.sample_with(|| Some(raw(&[ddr4_8_gib()]))),
            Err(Reason::NoSensor),
            "a failed read is not retried"
        );
    }
}
