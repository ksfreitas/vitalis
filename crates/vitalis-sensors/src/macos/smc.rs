//! Fan speeds on macOS from the System Management Controller (`FANS`, ADR 0007 amendment of 2026-12-07).
//!
//! The SMC is reached through the private IOKit user client of the `AppleSMC` service. There is no public
//! header: the call is selector 2 (`kSMCHandleYPCEvent`) with the 80-byte `SMCKeyData_t` structure, which
//! the common open-source monitors also use. The keys read here:
//!
//! - `FNum` (`ui8`): the number of fans.
//! - `F<i>Ac` (`flt ` on Apple Silicon, `fpe2` on Intel): the actual speed in revolutions per minute.
//! - `F<i>Mn` and `F<i>Mx`: the lowest and highest speed. Optional.
//! - `F<i>ID`: a 16-byte description whose name starts at byte 4. Optional, kept only when it is printable.
//!
//! Seen on the development machine (Apple M5 Pro, macOS 27): `FNum` is 2, `F0Ac` and `F1Ac` are `flt ` with
//! four bytes, `F0Mn` and `F0Mx` are `flt `, and `F0ID` does not exist (result code 132), so no fan has a name.
//!
//! The same connection also reads four other facts, each by its own sampler so that each lives only while its own
//! source is wanted: the GPU temperature (`Tg*` keys, [`SmcTempSampler::gpu`], source `GPU_TEMP`), the memory
//! temperature (`Tm*` keys and the Intel `TM<digit>*` keys, [`SmcTempSampler::memory`], source `MEM_TEMP`), the
//! Wi-Fi module temperature (the single key `TW0P`, [`SmcTempSampler::wifi`], source `WIFI_TEMP`) and the
//! power of the whole system (`PSTR`, [`SmcPowerSampler`], source `ENERGY`). The temperature keys are found once
//! by walking the key table (`#KEY` is the count, and the command that reads a key by index gives its name) and
//! kept for the life of the sampler, so a later open costs only the connection. Seen on the development machine
//! (Apple M5 Pro, macOS 27): 3861 keys, 42 `Tg*` keys, 40 `Tm*` keys and `TMVR`, all `flt `; `PSTR` is `flt `.
//! The prefixes are the owner's candidates, confirmed only by their presence and plausible values on that
//! machine, not by an Apple document.
//!
//! This file follows the fail-closed rule of ADR 0007. A missing service, a refused open, a missing key or an
//! undecodable value gives no fan, or no value for that field, and never a zero that stands for "unknown".
//! The connection is opened by the first request of `FANS` and freed by [`SmcSampler::release`], which the
//! macOS sampler calls on the first tick without the flag, so a closed Temperature panel holds nothing. The
//! key facts that never change (type and size of each key, the minimum, the maximum and the name) are read
//! once per connection, so a tick costs one call per fan.

use std::ffi::{c_void, CStr};
use std::mem::{offset_of, size_of, MaybeUninit};

use super::ioreport::sys::{self, IoObject};
use crate::{FanReading, Reason, Sampled};

/// The SMC services to try, in order. The first is the class that the open-source monitors match; the second is
/// the registry entry that `ioreg` shows on Apple Silicon.
const SERVICE_CLASSES: [&CStr; 2] = [c"AppleSMC", c"AppleSMCKeysEndpoint"];
/// `kSMCHandleYPCEvent`, the selector of the user client.
const SELECTOR_YPC_EVENT: u32 = 2;
/// The command that reads the type and size of a key.
const COMMAND_READ_KEY_INFO: u8 = 9;
/// The command that reads the name of the key at an index.
const COMMAND_READ_INDEX: u8 = 8;
/// The command that reads the bytes of a key.
const COMMAND_READ_BYTES: u8 = 5;
/// The `result` of a successful SMC call.
const RESULT_OK: u8 = 0;
/// The most fans read. The key names carry a single digit (`F0Ac` to `F9Ac`).
const MAX_FANS: u8 = 10;
/// The highest speed accepted, in revolutions per minute. A larger number is a misread, not a fan.
const MAX_PLAUSIBLE_RPM: f32 = 30_000.0;
/// The most keys walked. The development machine has 3861; a count above this is a misread.
const MAX_KEYS: u32 = 16_384;
/// The highest temperature accepted, in Celsius. The lowest depends on the sensor kind.
const MAX_PLAUSIBLE_C: f32 = 125.0;
/// The lowest GPU temperature accepted, in Celsius: the rule of the HID path (`thermal::is_plausible`).
const MIN_GPU_C: f32 = 20.0;
/// The lowest memory temperature accepted, in Celsius.
const MIN_MEMORY_C: f32 = 10.0;
/// The range of the Wi-Fi module temperature, in Celsius, inclusive at both ends here. The core shows only the
/// values above zero and below 150 degrees, so an edge value is left out there.
const MIN_WIFI_C: f32 = 0.0;
const MAX_WIFI_C: f32 = 150.0;
/// The highest system power accepted, in watts. A larger number is a misread.
const MAX_PLAUSIBLE_SYSTEM_W: f32 = 1_000.0;
/// The size of the byte buffer of the SMC structure.
const BYTES_LEN: usize = 32;

/// Four-character codes of the data types that the keys use.
const TYPE_FLT: u32 = four_cc(*b"flt ");
const TYPE_FPE2: u32 = four_cc(*b"fpe2");
const TYPE_UI8: u32 = four_cc(*b"ui8 ");
const TYPE_UI32: u32 = four_cc(*b"ui32");
const TYPE_SP78: u32 = four_cc(*b"sp78");

/// A four-character code as the big-endian number that the SMC uses.
const fn four_cc(code: [u8; 4]) -> u32 {
    u32::from_be_bytes(code)
}

/// The name of a fan key, such as `F0Ac` for fan 0 and suffix `Ac`. `None` beyond the single digit of the key.
fn fan_key(index: u8, suffix: &str) -> Option<[u8; 4]> {
    let suffix = suffix.as_bytes();
    if index >= MAX_FANS || suffix.len() != 2 {
        return None;
    }
    Some([b'F', b'0' + index, suffix[0], suffix[1]])
}

/// Type and size of one key, as `read key info` returns them. The attributes are not used.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct KeyInfo {
    size: u32,
    data_type: u32,
}

/// Decodes the number of fans from `FNum`: one byte of type `ui8 `. `None` for another type or size.
fn decode_fan_count(info: KeyInfo, bytes: &[u8]) -> Option<u8> {
    if info.data_type != TYPE_UI8 || info.size != 1 {
        return None;
    }
    bytes.first().copied()
}

/// Decodes a speed in revolutions per minute. `flt ` is a little-endian float on these machines (Apple Silicon,
/// and the Intel Macs of the same byte order); `fpe2` is an unsigned fixed point of 14 integer and 2 fraction
/// bits, big-endian. Any other type, a short buffer, a size that does not match the type, a negative number, a
/// value that is not finite or one above [`MAX_PLAUSIBLE_RPM`] gives `None`.
fn decode_rpm(info: KeyInfo, bytes: &[u8]) -> Option<f32> {
    let value = match (info.data_type, info.size) {
        (TYPE_FLT, 4) => f32::from_le_bytes(bytes.get(..4)?.try_into().ok()?),
        (TYPE_FPE2, 2) => f32::from(u16::from_be_bytes(bytes.get(..2)?.try_into().ok()?)) / 4.0,
        _ => return None,
    };
    (value.is_finite() && (0.0..=MAX_PLAUSIBLE_RPM).contains(&value)).then_some(value)
}

/// Decodes the name of a fan from `F<i>ID`: 16 bytes whose text starts at byte 4 and ends at the first NUL. It
/// counts only when every character is printable ASCII and something remains after trimming.
fn decode_fan_name(bytes: &[u8]) -> Option<String> {
    let text = bytes.get(4..16)?;
    let end = text.iter().position(|b| *b == 0).unwrap_or(text.len());
    let text = &text[..end];
    if !text.iter().all(|b| (0x20..=0x7e).contains(b)) {
        return None;
    }
    let name = std::str::from_utf8(text).ok()?.trim();
    (!name.is_empty()).then(|| name.to_owned())
}

/// True for the GPU temperature keys of Apple Silicon: `Tg` followed by two characters (`Tg0f`, `Tg1c`, ...).
fn is_gpu_temp_key(key: &[u8; 4]) -> bool {
    key.starts_with(b"Tg")
}

/// True for the memory temperature keys: `Tm` and anything (Apple Silicon `Tm0p`, `Tm1E`, ... and the Intel
/// `Tm0P`), and the Intel `TM<digit>*` (`TM0P`, `TM0S`) and `TMLP`. `TMVR` (a voltage regulator) is not one.
fn is_memory_temp_key(key: &[u8; 4]) -> bool {
    key.starts_with(b"Tm") || (key.starts_with(b"TM") && key[2].is_ascii_digit()) || key == b"TMLP"
}

/// True for the Wi-Fi module temperature key `TW0P`, the only key the rule wants. Its meaning comes from the
/// community SMC key table; Apple does not document it and it is not checked against Wi-Fi load on the development
/// machine.
fn is_wifi_temp_key(key: &[u8; 4]) -> bool {
    key == b"TW0P"
}

/// Decodes a temperature in Celsius. `flt ` is a little-endian float and `sp78` a signed fixed point of 8 integer
/// and 8 fraction bits, big-endian. Any other type, a short buffer, a size that does not match the type or a
/// value that is not finite gives `None`. The range is checked by the caller.
fn decode_celsius(info: KeyInfo, bytes: &[u8]) -> Option<f32> {
    let value = match (info.data_type, info.size) {
        (TYPE_FLT, 4) => f32::from_le_bytes(bytes.get(..4)?.try_into().ok()?),
        (TYPE_SP78, 2) => f32::from(i16::from_be_bytes(bytes.get(..2)?.try_into().ok()?)) / 256.0,
        _ => return None,
    };
    value.is_finite().then_some(value)
}

/// Decodes the power of the system in watts: a `flt ` that is above zero and at most
/// [`MAX_PLAUSIBLE_SYSTEM_W`]. A machine that draws no power is not a reading.
fn decode_system_watts(info: KeyInfo, bytes: &[u8]) -> Option<f32> {
    if info.data_type != TYPE_FLT || info.size != 4 {
        return None;
    }
    let watts = f32::from_le_bytes(bytes.get(..4)?.try_into().ok()?);
    (watts.is_finite() && watts > 0.0 && watts <= MAX_PLAUSIBLE_SYSTEM_W).then_some(watts)
}

/// Decodes the number of keys from `#KEY`: four bytes of type `ui32`, big-endian. `None` for another type or
/// size, a zero count or a count above [`MAX_KEYS`].
fn decode_key_count(info: KeyInfo, bytes: &[u8]) -> Option<u32> {
    if info.data_type != TYPE_UI32 || info.size != 4 {
        return None;
    }
    let count = u32::from_be_bytes(bytes.get(..4)?.try_into().ok()?);
    (1..=MAX_KEYS).contains(&count).then_some(count)
}

/// The reading of keys, behind the connection. Tests inject their own.
trait SmcPort {
    /// The type and size of `key`, or `None` when the key does not exist or the call fails.
    fn key_info(&mut self, key: [u8; 4]) -> Option<KeyInfo>;
    /// The bytes of `key`, `info.size` of them, or `None` when the call fails.
    fn read_bytes(&mut self, key: [u8; 4], info: KeyInfo) -> Option<Vec<u8>>;
    /// The name of the key at `index` in the SMC key table, or `None` past the end or when the call fails.
    fn key_at(&mut self, index: u32) -> Option<[u8; 4]>;
}

/// What is known about one fan once the connection is open.
#[derive(Debug, Clone, PartialEq)]
struct FanSlot {
    /// The key of the actual speed, `F<i>Ac`.
    actual_key: [u8; 4],
    /// The type and size of `actual_key`, so that a tick skips the key-info call.
    actual_info: KeyInfo,
    name: Option<String>,
    min_rpm: Option<f32>,
    max_rpm: Option<f32>,
}

/// Reads one key whose type and size are not known yet, then decodes it with `decode`.
fn read_key<T>(
    port: &mut dyn SmcPort,
    key: [u8; 4],
    decode: fn(KeyInfo, &[u8]) -> Option<T>,
) -> Option<(KeyInfo, T)> {
    let info = port.key_info(key)?;
    let bytes = port.read_bytes(key, info)?;
    Some((info, decode(info, &bytes)?))
}

/// Finds the fans: the count from `FNum`, then for each fan the type of its actual speed, its limits and its
/// name. A fan whose actual speed cannot be read is left out. `None` when `FNum` cannot be read.
fn discover(port: &mut dyn SmcPort) -> Option<Vec<FanSlot>> {
    let (_, count) = read_key(port, *b"FNum", decode_fan_count)?;
    let mut slots = Vec::new();
    for index in 0..count.min(MAX_FANS) {
        let Some(actual_key) = fan_key(index, "Ac") else {
            continue;
        };
        let Some((actual_info, _)) = read_key(port, actual_key, decode_rpm) else {
            continue;
        };
        let limit = |port: &mut dyn SmcPort, suffix: &str| {
            let key = fan_key(index, suffix)?;
            read_key(port, key, decode_rpm).map(|(_, rpm)| rpm)
        };
        let mut min_rpm = limit(port, "Mn");
        let mut max_rpm = limit(port, "Mx");
        // A pair that contradicts itself is a misread: keep neither.
        if matches!((min_rpm, max_rpm), (Some(min), Some(max)) if min > max) {
            min_rpm = None;
            max_rpm = None;
        }
        let name = fan_key(index, "ID").and_then(|key| {
            let info = port.key_info(key)?;
            let bytes = port.read_bytes(key, info)?;
            decode_fan_name(&bytes)
        });
        slots.push(FanSlot {
            actual_key,
            actual_info,
            name,
            min_rpm,
            max_rpm,
        });
    }
    Some(slots)
}

/// Reads the actual speed of every slot. A fan whose read or decoding fails is left out of this tick.
fn read_fans(port: &mut dyn SmcPort, slots: &[FanSlot]) -> Vec<FanReading> {
    slots
        .iter()
        .filter_map(|slot| {
            let bytes = port.read_bytes(slot.actual_key, slot.actual_info)?;
            let rpm = decode_rpm(slot.actual_info, &bytes)?;
            Some(FanReading {
                name: slot.name.clone(),
                rpm,
                min_rpm: slot.min_rpm,
                max_rpm: slot.max_rpm,
            })
        })
        .collect()
}

/// One temperature key and the type and size it was found with.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct TempKey {
    key: [u8; 4],
    info: KeyInfo,
}

/// What a temperature sampler reads: which keys, and the range of temperatures that count (both ends inclusive).
#[derive(Clone, Copy)]
struct TempRule {
    wanted: fn(&[u8; 4]) -> bool,
    min_c: f32,
    max_c: f32,
}

/// The GPU temperature: the `Tg*` keys, 20 to 125 Celsius.
const GPU_RULE: TempRule = TempRule {
    wanted: is_gpu_temp_key,
    min_c: MIN_GPU_C,
    max_c: MAX_PLAUSIBLE_C,
};

/// The memory temperature: the `Tm*` and `TM<digit>*` keys, 10 to 125 Celsius.
const MEMORY_RULE: TempRule = TempRule {
    wanted: is_memory_temp_key,
    min_c: MIN_MEMORY_C,
    max_c: MAX_PLAUSIBLE_C,
};

/// The Wi-Fi module temperature: the single `TW0P` key, 0 to 150 Celsius (see `MIN_WIFI_C`).
const WIFI_RULE: TempRule = TempRule {
    wanted: is_wifi_temp_key,
    min_c: MIN_WIFI_C,
    max_c: MAX_WIFI_C,
};

/// Walks the key table and keeps the keys that the rule wants and whose type this file can decode. `None` when
/// the number of keys cannot be read. A key whose name or type cannot be read is skipped.
fn find_temp_keys(port: &mut dyn SmcPort, rule: TempRule) -> Option<Vec<TempKey>> {
    let (_, count) = read_key(port, *b"#KEY", decode_key_count)?;
    let mut keys = Vec::new();
    for index in 0..count {
        let Some(key) = port.key_at(index) else {
            continue;
        };
        if !(rule.wanted)(&key) {
            continue;
        }
        let Some(info) = port.key_info(key) else {
            continue;
        };
        if matches!((info.data_type, info.size), (TYPE_FLT, 4) | (TYPE_SP78, 2)) {
            keys.push(TempKey { key, info });
        }
    }
    Some(keys)
}

/// The plausible readings of `keys` from the highest down, at most `limit` of them. A key whose read fails or
/// whose value is outside the range is left out.
fn rank_hottest(
    port: &mut dyn SmcPort,
    keys: &[TempKey],
    rule: TempRule,
    limit: usize,
) -> Vec<(TempKey, f32)> {
    let mut ranked: Vec<(TempKey, f32)> = keys
        .iter()
        .filter_map(|entry| {
            let bytes = port.read_bytes(entry.key, entry.info)?;
            let celsius = decode_celsius(entry.info, &bytes)?;
            (rule.min_c..=rule.max_c)
                .contains(&celsius)
                .then_some((*entry, celsius))
        })
        .collect();
    ranked.sort_by(|a, b| b.1.total_cmp(&a.1));
    ranked.truncate(limit);
    ranked
}

/// The hottest plausible reading of `keys`. A key whose read fails or whose value is outside the range is left
/// out, so `None` means that no key gave a usable value.
fn hottest_celsius(port: &mut dyn SmcPort, keys: &[TempKey], rule: TempRule) -> Option<f32> {
    keys.iter()
        .filter_map(|entry| {
            let bytes = port.read_bytes(entry.key, entry.info)?;
            decode_celsius(entry.info, &bytes)
        })
        .filter(|celsius| (rule.min_c..=rule.max_c).contains(celsius))
        .reduce(f32::max)
}

// ---------------------------------------------------------------------------------------------
// The IOKit user client.
// ---------------------------------------------------------------------------------------------

/// `SMCKeyData_t` of the user client, 80 bytes. The names follow the common open-source layout. Only `key`,
/// `key_info`, `result`, `data8` and `bytes` are used; the rest is there for the offsets.
#[repr(C)]
#[derive(Clone, Copy)]
struct KeyData {
    key: u32,
    version: [u8; 6],
    // Two bytes of padding come from the alignment of `p_limit`, which holds u32 fields.
    p_limit: [u32; 4],
    key_info: RawKeyInfo,
    result: u8,
    status: u8,
    data8: u8,
    data32: u32,
    bytes: [u8; BYTES_LEN],
}

/// `SMCKeyData_keyInfo_t`: size, type and attributes of a key.
#[repr(C)]
#[derive(Clone, Copy)]
struct RawKeyInfo {
    data_size: u32,
    data_type: u32,
    data_attributes: u8,
}

// The SMC checks the length and the offsets, so a change here must be deliberate.
const _: () = assert!(size_of::<KeyData>() == 80);
const _: () = assert!(offset_of!(KeyData, key_info) == 28);
const _: () = assert!(offset_of!(KeyData, result) == 40);
const _: () = assert!(offset_of!(KeyData, data32) == 44);
const _: () = assert!(offset_of!(KeyData, bytes) == 48);

impl KeyData {
    /// A structure of zeros, padding included, so that the kernel never sees stale bytes.
    fn zeroed() -> KeyData {
        // SAFETY: `KeyData` holds only integers and arrays of integers, for which all-zero bytes are valid.
        unsafe { MaybeUninit::<KeyData>::zeroed().assume_init() }
    }
}

#[link(name = "IOKit", kind = "framework")]
extern "C" {
    fn IOServiceOpen(
        service: u32,
        owning_task: u32,
        connection_type: u32,
        connect: *mut u32,
    ) -> i32;
    fn IOServiceClose(connect: u32) -> i32;
    fn IOConnectCallStructMethod(
        connection: u32,
        selector: u32,
        input: *const c_void,
        input_size: usize,
        output: *mut c_void,
        output_size: *mut usize,
    ) -> i32;
}

/// An open connection to the SMC user client, closed on drop.
struct Connection(u32);

impl Connection {
    /// Opens the user client of the first SMC service that accepts it. `None` when there is none or the open
    /// is refused.
    fn open() -> Option<Connection> {
        for class in SERVICE_CLASSES {
            for service in sys::services_of_class(class) {
                if let Some(connection) = Connection::open_service(&service) {
                    return Some(connection);
                }
            }
        }
        None
    }

    fn open_service(service: &IoObject) -> Option<Connection> {
        let mut connect = 0u32;
        // SAFETY: `service` is a valid registry object, the task port is this task's own, and `connect` is a
        // valid out-parameter. On success the connection is closed by `Drop`.
        let status = unsafe {
            IOServiceOpen(
                service.raw(),
                mach2::traps::mach_task_self(),
                0,
                &mut connect,
            )
        };
        (status == 0 && connect != 0).then_some(Connection(connect))
    }

    /// One SMC call. `None` when the call fails or the SMC reports a result other than success.
    fn call(&self, input: &KeyData) -> Option<KeyData> {
        let mut output = KeyData::zeroed();
        let mut output_size = size_of::<KeyData>();
        // SAFETY: `input` and `output` are 80-byte `repr(C)` structures that match the layout the user client
        // expects, `output_size` holds the capacity of `output`, and the connection is open until `self` drops.
        let status = unsafe {
            IOConnectCallStructMethod(
                self.0,
                SELECTOR_YPC_EVENT,
                std::ptr::from_ref(input).cast(),
                size_of::<KeyData>(),
                std::ptr::from_mut(&mut output).cast(),
                &mut output_size,
            )
        };
        (status == 0 && output.result == RESULT_OK).then_some(output)
    }
}

impl Drop for Connection {
    fn drop(&mut self) {
        // SAFETY: `self.0` is a connection that `IOServiceOpen` returned and nothing else closes.
        unsafe { IOServiceClose(self.0) };
    }
}

impl SmcPort for Connection {
    fn key_info(&mut self, key: [u8; 4]) -> Option<KeyInfo> {
        let mut input = KeyData::zeroed();
        input.key = four_cc(key);
        input.data8 = COMMAND_READ_KEY_INFO;
        let output = self.call(&input)?;
        let size = output.key_info.data_size;
        // A key with no data, or more than the buffer holds, is not one this file can read.
        (size > 0 && size as usize <= BYTES_LEN).then_some(KeyInfo {
            size,
            data_type: output.key_info.data_type,
        })
    }

    fn read_bytes(&mut self, key: [u8; 4], info: KeyInfo) -> Option<Vec<u8>> {
        let mut input = KeyData::zeroed();
        input.key = four_cc(key);
        input.key_info.data_size = info.size;
        input.key_info.data_type = info.data_type;
        input.data8 = COMMAND_READ_BYTES;
        let output = self.call(&input)?;
        Some(output.bytes[..info.size as usize].to_vec())
    }

    fn key_at(&mut self, index: u32) -> Option<[u8; 4]> {
        let mut input = KeyData::zeroed();
        input.data32 = index;
        input.data8 = COMMAND_READ_INDEX;
        let output = self.call(&input)?;
        Some(output.key.to_be_bytes())
    }
}

// ---------------------------------------------------------------------------------------------
// The sampler.
// ---------------------------------------------------------------------------------------------

/// The state of the connection.
enum State {
    /// Nothing is open. The next sample opens it.
    Closed,
    /// The connection and the fans found on it.
    Open(Connection, Vec<FanSlot>),
    /// The service is missing, the open was refused or a read failed: no fan until the source is released.
    Unavailable,
}

/// Reads the fans. It holds the SMC connection only between the first request of `FANS` and `release`.
pub struct SmcSampler {
    state: State,
}

impl Default for SmcSampler {
    fn default() -> Self {
        SmcSampler::new()
    }
}

impl SmcSampler {
    /// Creates a sampler. Nothing is opened until the first `sample`.
    pub fn new() -> SmcSampler {
        SmcSampler {
            state: State::Closed,
        }
    }

    /// Reads every fan. The first call opens the connection and reads the facts that do not change. `Ok` with an
    /// empty list is a machine without fans, and `Err(NoSensor)` is a machine whose SMC cannot be read. A failure
    /// is remembered until [`SmcSampler::release`], so a closed or refused SMC is not tried again on every tick.
    pub fn sample(&mut self) -> Sampled<Vec<FanReading>> {
        if matches!(self.state, State::Closed) {
            self.state = match Connection::open() {
                Some(mut connection) => match discover(&mut connection) {
                    Some(slots) => State::Open(connection, slots),
                    None => State::Unavailable,
                },
                None => State::Unavailable,
            };
        }
        let State::Open(connection, slots) = &mut self.state else {
            return Err(Reason::NoSensor);
        };
        if slots.is_empty() {
            return Ok(Vec::new());
        }
        let fans = read_fans(connection, slots);
        if fans.is_empty() {
            // Every read failed: the connection is no longer good.
            self.state = State::Unavailable;
            return Err(Reason::NoSensor);
        }
        Ok(fans)
    }

    /// Frees the connection and forgets a failure, so that the next `sample` starts again. It does nothing when
    /// nothing is open, so the macOS sampler may call it on every tick without the flag.
    pub fn release(&mut self) {
        self.state = State::Closed;
    }

    /// True while a connection is open. For tests.
    #[cfg(test)]
    pub(super) fn is_open(&self) -> bool {
        matches!(self.state, State::Open(..))
    }
}

/// The state of a connection that a temperature or power sampler holds.
enum LightState {
    /// Nothing is open. The next sample opens it.
    Closed,
    Open(Connection),
    /// The service is missing, the open was refused or the machine has no such key: nothing is tried again
    /// until the source is released.
    Unavailable,
}

/// How many keys a steady tick reads. One SMC read is cheap, but the 40 or so keys of a kind sit within about a
/// degree of each other, so the first reading after an open ranks them all and the next ticks read only the hottest
/// few (ADR 0007, amendment of 2026-12-07; measured cost: see specs/archived/vitalis-system-monitor/validation/macos-sources-spike.md).
const KEYS_PER_TICK: usize = 3;

/// Reads one temperature (the GPU or the memory) as the hottest plausible value of its SMC keys. The connection
/// is open only between the first request and [`SmcTempSampler::release`]. The key list is found once and kept,
/// because the key table never changes; a machine that has no such key never opens a connection again. Each
/// open ranks every key once and keeps the hottest [`KEYS_PER_TICK`] for the steady ticks.
pub struct SmcTempSampler {
    rule: TempRule,
    keys: Option<Vec<TempKey>>,
    /// The keys that a steady tick reads, ranked at the open. `None` until the first reading after an open.
    chosen: Option<Vec<TempKey>>,
    state: LightState,
}

impl SmcTempSampler {
    fn with_rule(rule: TempRule) -> SmcTempSampler {
        SmcTempSampler {
            rule,
            keys: None,
            chosen: None,
            state: LightState::Closed,
        }
    }

    /// A sampler of the GPU temperature (`Tg*` keys, 20 to 125 Celsius).
    pub fn gpu() -> SmcTempSampler {
        SmcTempSampler::with_rule(GPU_RULE)
    }

    /// A sampler of the memory temperature (`Tm*` and `TM<digit>*` keys, 10 to 125 Celsius).
    pub fn memory() -> SmcTempSampler {
        SmcTempSampler::with_rule(MEMORY_RULE)
    }

    /// A sampler of the Wi-Fi module temperature, the `TW0P` key (0 to 150 Celsius). It is the community SMC
    /// key table's name for the wireless module, not a value Apple documents, and the core shows the reading only
    /// above zero and below 150 degrees. The key is found by the same table walk as the others, once per sampler.
    pub fn wifi() -> SmcTempSampler {
        SmcTempSampler::with_rule(WIFI_RULE)
    }

    /// Reads the temperature. `Err(NoSensor)` when the machine has no such key, the SMC cannot be read or no
    /// key gives a plausible value. The first call opens the connection and finds the keys.
    pub fn sample(&mut self) -> Sampled<f32> {
        if matches!(self.state, LightState::Closed) {
            self.state = match (&self.keys, Connection::open()) {
                // The table was walked before and had no such key.
                (Some(keys), _) if keys.is_empty() => LightState::Unavailable,
                (_, None) => LightState::Unavailable,
                (_, Some(connection)) => LightState::Open(connection),
            };
        }
        let LightState::Open(connection) = &mut self.state else {
            return Err(Reason::NoSensor);
        };
        if self.keys.is_none() {
            self.keys = find_temp_keys(connection, self.rule);
        }
        let keys = match &self.keys {
            Some(keys) if !keys.is_empty() => keys,
            // No key to read: free the connection now, since there will never be anything to read.
            _ => {
                self.state = LightState::Unavailable;
                return Err(Reason::NoSensor);
            }
        };
        let hottest = match &self.chosen {
            Some(chosen) => hottest_celsius(connection, chosen, self.rule),
            None => {
                let ranked = rank_hottest(connection, keys, self.rule, KEYS_PER_TICK);
                let hottest = ranked.first().map(|(_, celsius)| *celsius);
                self.chosen = Some(ranked.into_iter().map(|(entry, _)| entry).collect());
                if hottest.is_none() {
                    // No key gave a plausible value: do not rank them all again on every tick.
                    self.state = LightState::Unavailable;
                }
                hottest
            }
        };
        hottest.ok_or(Reason::NoSensor)
    }

    /// Frees the connection and forgets a failure, so that the next `sample` starts again. The key list stays,
    /// and the ranking is done again at the next open. It does nothing when nothing is open, so the caller may
    /// repeat it on every tick without the flag.
    pub fn release(&mut self) {
        self.state = LightState::Closed;
        self.chosen = None;
    }

    /// True while a connection is open. For tests.
    #[cfg(test)]
    pub(super) fn is_open(&self) -> bool {
        matches!(self.state, LightState::Open(_))
    }
}

/// The key of the power of the whole system, in watts.
const SYSTEM_POWER_KEY: [u8; 4] = *b"PSTR";

/// Reads the power of the whole system (`PSTR`). The connection is open only between the first request and
/// [`SmcPowerSampler::release`].
pub struct SmcPowerSampler {
    info: Option<KeyInfo>,
    state: LightState,
}

impl Default for SmcPowerSampler {
    fn default() -> Self {
        SmcPowerSampler::new()
    }
}

impl SmcPowerSampler {
    /// Creates a sampler. Nothing is opened until the first `sample`.
    pub fn new() -> SmcPowerSampler {
        SmcPowerSampler {
            info: None,
            state: LightState::Closed,
        }
    }

    /// The power of the system in watts, or `None` when the SMC cannot be read, the key does not exist or its
    /// value is not plausible.
    pub fn sample(&mut self) -> Option<f32> {
        if matches!(self.state, LightState::Closed) {
            self.state = Connection::open().map_or(LightState::Unavailable, LightState::Open);
        }
        let LightState::Open(connection) = &mut self.state else {
            return None;
        };
        let info = match self.info {
            Some(info) => info,
            None => match connection.key_info(SYSTEM_POWER_KEY) {
                Some(info) => *self.info.insert(info),
                None => {
                    self.state = LightState::Unavailable;
                    return None;
                }
            },
        };
        let bytes = connection.read_bytes(SYSTEM_POWER_KEY, info)?;
        decode_system_watts(info, &bytes)
    }

    /// Frees the connection and forgets a failure. It does nothing when nothing is open.
    pub fn release(&mut self) {
        self.state = LightState::Closed;
    }

    /// True while a connection is open. For tests.
    #[cfg(test)]
    pub(super) fn is_open(&self) -> bool {
        matches!(self.state, LightState::Open(_))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::HashMap;

    const FLT: KeyInfo = KeyInfo {
        size: 4,
        data_type: TYPE_FLT,
    };
    const FPE2: KeyInfo = KeyInfo {
        size: 2,
        data_type: TYPE_FPE2,
    };
    const UI8: KeyInfo = KeyInfo {
        size: 1,
        data_type: TYPE_UI8,
    };
    const UI32: KeyInfo = KeyInfo {
        size: 4,
        data_type: TYPE_UI32,
    };
    const SP78: KeyInfo = KeyInfo {
        size: 2,
        data_type: TYPE_SP78,
    };

    /// A scripted SMC: each key has its type and bytes. A key that is not listed does not exist.
    #[derive(Default)]
    struct FakePort {
        keys: HashMap<[u8; 4], (KeyInfo, Vec<u8>)>,
        /// The names in table order, for the key-by-index command.
        order: Vec<[u8; 4]>,
        key_info_calls: usize,
        read_calls: usize,
    }

    impl FakePort {
        fn with(mut self, key: &[u8; 4], info: KeyInfo, bytes: &[u8]) -> Self {
            if self.keys.insert(*key, (info, bytes.to_vec())).is_none() {
                self.order.push(*key);
            }
            self
        }

        /// Adds `#KEY` with the number of keys that the table holds, itself included.
        fn with_table(self) -> Self {
            let count = u32::try_from(self.order.len() + 1).unwrap();
            self.with(b"#KEY", UI32, &count.to_be_bytes())
        }

        fn flt(self, key: &[u8; 4], value: f32) -> Self {
            self.with(key, FLT, &value.to_le_bytes())
        }
    }

    impl SmcPort for FakePort {
        fn key_info(&mut self, key: [u8; 4]) -> Option<KeyInfo> {
            self.key_info_calls += 1;
            self.keys.get(&key).map(|(info, _)| *info)
        }

        fn read_bytes(&mut self, key: [u8; 4], _info: KeyInfo) -> Option<Vec<u8>> {
            self.read_calls += 1;
            self.keys.get(&key).map(|(_, bytes)| bytes.clone())
        }

        fn key_at(&mut self, index: u32) -> Option<[u8; 4]> {
            self.order.get(index as usize).copied()
        }
    }

    /// The two fans seen on the development machine, without names.
    fn two_flt_fans() -> FakePort {
        FakePort::default()
            .with(b"FNum", UI8, &[2])
            .flt(b"F0Ac", 1350.0)
            .flt(b"F0Mn", 1350.0)
            .flt(b"F0Mx", 6250.0)
            .flt(b"F1Ac", 1457.0)
            .flt(b"F1Mn", 1350.0)
            .flt(b"F1Mx", 6250.0)
    }

    #[test]
    fn fan_keys_are_named_by_index_and_suffix() {
        assert_eq!(fan_key(0, "Ac"), Some(*b"F0Ac"));
        assert_eq!(fan_key(1, "Mn"), Some(*b"F1Mn"));
        assert_eq!(fan_key(9, "ID"), Some(*b"F9ID"));
        assert_eq!(fan_key(10, "Ac"), None, "the key has a single digit");
        assert_eq!(fan_key(0, "A"), None);
        assert_eq!(fan_key(0, "Act"), None);
    }

    #[test]
    fn four_character_codes_are_big_endian_numbers() {
        assert_eq!(four_cc(*b"FNum"), 0x464e_756d);
        assert_eq!(TYPE_FLT, 0x666c_7420);
    }

    #[test]
    fn a_float_speed_is_little_endian() {
        // The bytes read from F0Ac on the development machine.
        assert_eq!(decode_rpm(FLT, &[0x00, 0xc0, 0xa8, 0x44]), Some(1350.0));
        assert_eq!(decode_rpm(FLT, &2150.5f32.to_le_bytes()), Some(2150.5));
        assert_eq!(decode_rpm(FLT, &0.0f32.to_le_bytes()), Some(0.0));
    }

    #[test]
    fn a_fixed_point_speed_has_two_fraction_bits() {
        // 0x21c0 is 8640, and 8640 / 4 is 2160.
        assert_eq!(decode_rpm(FPE2, &[0x21, 0xc0]), Some(2160.0));
        assert_eq!(decode_rpm(FPE2, &[0x21, 0xc1]), Some(2160.25));
        assert_eq!(decode_rpm(FPE2, &[0x00, 0x00]), Some(0.0));
    }

    #[test]
    fn a_count_is_one_byte_of_type_ui8() {
        assert_eq!(decode_fan_count(UI8, &[2]), Some(2));
        assert_eq!(decode_fan_count(UI8, &[0]), Some(0));
        assert_eq!(decode_fan_count(UI8, &[]), None);
        assert_eq!(decode_fan_count(FLT, &[0, 0, 0, 0]), None);
        let wide = KeyInfo {
            size: 2,
            data_type: TYPE_UI8,
        };
        assert_eq!(decode_fan_count(wide, &[0, 2]), None);
    }

    #[test]
    fn a_malformed_buffer_gives_no_speed() {
        // A short buffer, an empty one, a type that is not a speed and a size that does not fit the type.
        assert_eq!(decode_rpm(FLT, &[0x00, 0xc0]), None);
        assert_eq!(decode_rpm(FLT, &[]), None);
        assert_eq!(decode_rpm(FPE2, &[0x21]), None);
        assert_eq!(decode_rpm(UI8, &[5]), None);
        let odd = KeyInfo {
            size: 3,
            data_type: TYPE_FLT,
        };
        assert_eq!(decode_rpm(odd, &[0, 0, 0]), None);
        let unknown = KeyInfo {
            size: 4,
            data_type: four_cc(*b"sp78"),
        };
        assert_eq!(decode_rpm(unknown, &[0, 0, 0, 0]), None);
    }

    #[test]
    fn an_implausible_speed_gives_none() {
        assert_eq!(decode_rpm(FLT, &f32::NAN.to_le_bytes()), None);
        assert_eq!(decode_rpm(FLT, &f32::INFINITY.to_le_bytes()), None);
        assert_eq!(decode_rpm(FLT, &(-1.0f32).to_le_bytes()), None);
        assert_eq!(decode_rpm(FLT, &30_001.0f32.to_le_bytes()), None);
        assert_eq!(decode_rpm(FLT, &30_000.0f32.to_le_bytes()), Some(30_000.0));
    }

    #[test]
    fn a_fan_name_starts_at_byte_four_and_must_be_printable() {
        let mut bytes = [0u8; 16];
        bytes[4..12].copy_from_slice(b"Left fan");
        assert_eq!(decode_fan_name(&bytes), Some("Left fan".to_owned()));

        let mut padded = [0u8; 16];
        padded[4..9].copy_from_slice(b"  CPU");
        assert_eq!(decode_fan_name(&padded), Some("CPU".to_owned()));

        let mut binary = [0u8; 16];
        binary[4..8].copy_from_slice(&[0x01, 0x02, b'a', b'b']);
        assert_eq!(decode_fan_name(&binary), None, "control characters");

        let mut high = [0u8; 16];
        high[4..6].copy_from_slice(&[0xc3, 0xa9]);
        assert_eq!(decode_fan_name(&high), None, "not ASCII");

        assert_eq!(decode_fan_name(&[0u8; 16]), None, "empty");
        assert_eq!(decode_fan_name(&[0u8; 3]), None, "short");
        let spaces = [b' '; 16];
        assert_eq!(decode_fan_name(&spaces), None, "only spaces");
    }

    #[test]
    fn discovery_finds_the_fans_with_their_limits() {
        let mut port = two_flt_fans();
        let slots = discover(&mut port).expect("FNum is readable");
        assert_eq!(slots.len(), 2);
        assert_eq!(slots[0].actual_key, *b"F0Ac");
        assert_eq!(slots[0].actual_info, FLT);
        assert_eq!(slots[0].min_rpm, Some(1350.0));
        assert_eq!(slots[0].max_rpm, Some(6250.0));
        assert_eq!(slots[0].name, None, "F0ID does not exist");
        assert_eq!(slots[1].actual_key, *b"F1Ac");
    }

    #[test]
    fn discovery_reads_a_name_when_it_decodes() {
        let mut id = [0u8; 16];
        id[4..8].copy_from_slice(b"Left");
        let mut port = FakePort::default()
            .with(b"FNum", UI8, &[1])
            .flt(b"F0Ac", 1200.0)
            .with(
                b"F0ID",
                KeyInfo {
                    size: 16,
                    data_type: four_cc(*b"{fds"),
                },
                &id,
            );
        let slots = discover(&mut port).expect("FNum is readable");
        assert_eq!(slots[0].name.as_deref(), Some("Left"));
        assert_eq!(slots[0].min_rpm, None);
        assert_eq!(slots[0].max_rpm, None);
    }

    #[test]
    fn discovery_supports_the_intel_fixed_point_type() {
        let mut port = FakePort::default()
            .with(b"FNum", UI8, &[1])
            .with(b"F0Ac", FPE2, &[0x21, 0xc0])
            .with(b"F0Mn", FPE2, &[0x1e, 0x00])
            .with(b"F0Mx", FPE2, &[0x6d, 0x60]);
        let slots = discover(&mut port).expect("FNum is readable");
        let fans = read_fans(&mut port, &slots);
        assert_eq!(fans.len(), 1);
        assert_eq!(fans[0].rpm, 2160.0);
        assert_eq!(fans[0].min_rpm, Some(1920.0));
        assert_eq!(fans[0].max_rpm, Some(7000.0));
    }

    #[test]
    fn a_machine_without_fans_has_no_slots() {
        let mut port = FakePort::default().with(b"FNum", UI8, &[0]);
        assert_eq!(discover(&mut port), Some(Vec::new()));
        assert_eq!(read_fans(&mut port, &[]), Vec::new());
    }

    #[test]
    fn a_missing_count_is_no_discovery() {
        let mut port = FakePort::default().flt(b"F0Ac", 1200.0);
        assert_eq!(discover(&mut port), None);
    }

    #[test]
    fn a_fan_with_an_unreadable_speed_is_left_out() {
        let mut port = FakePort::default()
            .with(b"FNum", UI8, &[2])
            // F0Ac has a type that is not a speed. F1Ac is fine.
            .with(b"F0Ac", UI8, &[7])
            .flt(b"F1Ac", 1500.0);
        let slots = discover(&mut port).expect("FNum is readable");
        assert_eq!(slots.len(), 1);
        assert_eq!(slots[0].actual_key, *b"F1Ac");
    }

    #[test]
    fn contradicting_limits_are_dropped_together() {
        let mut port = FakePort::default()
            .with(b"FNum", UI8, &[1])
            .flt(b"F0Ac", 2000.0)
            .flt(b"F0Mn", 6000.0)
            .flt(b"F0Mx", 1000.0);
        let slots = discover(&mut port).expect("FNum is readable");
        assert_eq!(slots[0].min_rpm, None);
        assert_eq!(slots[0].max_rpm, None);
    }

    #[test]
    fn the_count_is_bounded_by_the_single_digit_of_the_key() {
        let mut port = FakePort::default().with(b"FNum", UI8, &[200]);
        for index in 0..MAX_FANS {
            let key = fan_key(index, "Ac").expect("a valid index");
            port = port.flt(&key, 1000.0 + f32::from(index));
        }
        let slots = discover(&mut port).expect("FNum is readable");
        assert_eq!(slots.len(), usize::from(MAX_FANS));
    }

    #[test]
    fn the_aggregator_reads_one_key_per_fan_per_tick() {
        let mut port = two_flt_fans();
        let slots = discover(&mut port).expect("FNum is readable");
        port.key_info_calls = 0;
        port.read_calls = 0;
        let fans = read_fans(&mut port, &slots);
        assert_eq!(port.key_info_calls, 0, "the key info is cached");
        assert_eq!(port.read_calls, 2);
        assert_eq!(
            fans,
            vec![
                FanReading {
                    name: None,
                    rpm: 1350.0,
                    min_rpm: Some(1350.0),
                    max_rpm: Some(6250.0),
                },
                FanReading {
                    name: None,
                    rpm: 1457.0,
                    min_rpm: Some(1350.0),
                    max_rpm: Some(6250.0),
                },
            ]
        );
    }

    #[test]
    fn the_aggregator_follows_the_injected_readings() {
        let mut port = two_flt_fans();
        let slots = discover(&mut port).expect("FNum is readable");
        port = port.flt(b"F0Ac", 3000.0);
        // The second fan stops answering: it is left out of this tick, never reported as zero.
        port.keys.remove(b"F1Ac");
        let fans = read_fans(&mut port, &slots);
        assert_eq!(fans.len(), 1);
        assert_eq!(fans[0].rpm, 3000.0);
    }

    #[test]
    fn the_user_client_structure_has_the_layout_of_the_smc() {
        assert_eq!(size_of::<KeyData>(), 80);
        assert_eq!(offset_of!(KeyData, key), 0);
        assert_eq!(offset_of!(KeyData, key_info), 28);
        assert_eq!(offset_of!(KeyData, result), 40);
        assert_eq!(offset_of!(KeyData, data8), 42);
        assert_eq!(offset_of!(KeyData, bytes), 48);
    }

    #[test]
    fn gpu_temperature_keys_start_with_tg() {
        for key in [b"Tg0f", b"Tg0j", b"Tg43", b"Tg1c"] {
            assert!(is_gpu_temp_key(key), "{key:?}");
        }
        for key in [
            b"Tp00", b"Te04", b"Ts0P", b"TG0P", b"Tm00", b"FNum", b"PSTR",
        ] {
            assert!(!is_gpu_temp_key(key), "{key:?}");
        }
    }

    #[test]
    fn memory_temperature_keys_are_the_tm_family_and_not_the_regulator() {
        for key in [
            b"Tm00", b"Tm0p", b"Tm1E", b"Tm0P", b"TM0P", b"TM0S", b"TM1P", b"TMLP",
        ] {
            assert!(is_memory_temp_key(key), "{key:?}");
        }
        for key in [b"TMVR", b"Tg0f", b"Tp00", b"TC0P", b"PSTR", b"Th0N"] {
            assert!(!is_memory_temp_key(key), "{key:?}");
        }
    }

    #[test]
    fn a_celsius_value_is_a_float_or_a_fixed_point() {
        // The bytes of a Tg key of the development machine: 59.28125 as a little-endian float.
        assert_eq!(
            decode_celsius(FLT, &59.28125f32.to_le_bytes()),
            Some(59.28125)
        );
        // 0x3c80 is 60.5 in 8.8 fixed point, as the Intel sensors report.
        assert_eq!(decode_celsius(SP78, &[0x3c, 0x80]), Some(60.5));
        assert_eq!(decode_celsius(SP78, &[0xff, 0x00]), Some(-1.0));
        assert_eq!(decode_celsius(FLT, &f32::NAN.to_le_bytes()), None);
        assert_eq!(decode_celsius(FLT, &[1, 2]), None);
        assert_eq!(decode_celsius(SP78, &[1]), None);
        assert_eq!(decode_celsius(UI8, &[40]), None);
        let odd = KeyInfo {
            size: 3,
            data_type: TYPE_FLT,
        };
        assert_eq!(decode_celsius(odd, &[0, 0, 0]), None);
    }

    #[test]
    fn the_system_power_is_a_positive_plausible_float() {
        assert_eq!(decode_system_watts(FLT, &18.5f32.to_le_bytes()), Some(18.5));
        assert_eq!(decode_system_watts(FLT, &0.0f32.to_le_bytes()), None);
        assert_eq!(decode_system_watts(FLT, &(-3.0f32).to_le_bytes()), None);
        assert_eq!(decode_system_watts(FLT, &1_001.0f32.to_le_bytes()), None);
        assert_eq!(decode_system_watts(FLT, &f32::NAN.to_le_bytes()), None);
        assert_eq!(decode_system_watts(SP78, &[1, 0]), None);
    }

    #[test]
    fn the_key_count_is_a_big_endian_ui32_within_bounds() {
        assert_eq!(decode_key_count(UI32, &[0, 0, 0x0f, 0x15]), Some(3861));
        assert_eq!(decode_key_count(UI32, &[0, 0, 0, 0]), None);
        assert_eq!(
            decode_key_count(UI32, &[0, 1, 0, 0]),
            None,
            "65536 is too many"
        );
        assert_eq!(decode_key_count(FLT, &[0, 0, 0, 5]), None);
        assert_eq!(decode_key_count(UI32, &[0, 5]), None);
    }

    fn gpu_rule() -> TempRule {
        GPU_RULE
    }

    /// A small table: three GPU keys (one implausible), a CPU key, and a key of another type.
    fn gpu_table() -> FakePort {
        FakePort::default()
            .flt(b"FNum", 2.0)
            .flt(b"Tg0f", 59.5)
            .flt(b"Tg0j", 61.25)
            .flt(b"Tg1c", 0.0)
            .flt(b"Tp00", 80.0)
            .with(b"Tg2x", UI8, &[40])
            .with_table()
    }

    #[test]
    fn the_key_table_walk_keeps_only_decodable_keys_of_the_rule() {
        let mut port = gpu_table();
        let keys = find_temp_keys(&mut port, gpu_rule()).expect("the count is readable");
        let names: Vec<[u8; 4]> = keys.iter().map(|entry| entry.key).collect();
        assert_eq!(names, vec![*b"Tg0f", *b"Tg0j", *b"Tg1c"]);
        assert!(keys.iter().all(|entry| entry.info == FLT));
    }

    #[test]
    fn the_key_table_walk_fails_without_a_count_and_finds_nothing_without_keys() {
        let mut no_count = FakePort::default().flt(b"Tg0f", 59.0);
        assert_eq!(find_temp_keys(&mut no_count, gpu_rule()), None);
        let mut none = FakePort::default().flt(b"Tp00", 50.0).with_table();
        assert_eq!(find_temp_keys(&mut none, gpu_rule()), Some(Vec::new()));
    }

    #[test]
    fn a_key_the_walk_cannot_name_is_skipped() {
        // The table claims one more key than it lists.
        let mut port = gpu_table();
        port.keys
            .insert(*b"#KEY", (UI32, 40u32.to_be_bytes().to_vec()));
        let keys = find_temp_keys(&mut port, gpu_rule()).expect("the count is readable");
        assert_eq!(keys.len(), 3);
    }

    #[test]
    fn the_hottest_plausible_key_wins_and_implausible_ones_are_ignored() {
        let mut port = gpu_table();
        let keys = find_temp_keys(&mut port, gpu_rule()).unwrap();
        // Tg1c reads 0, below the 20 C floor.
        assert_eq!(hottest_celsius(&mut port, &keys, GPU_RULE), Some(61.25));
        port = port.flt(b"Tg0j", 126.0);
        assert_eq!(hottest_celsius(&mut port, &keys, GPU_RULE), Some(59.5));
        port = port.flt(b"Tg0f", 19.9);
        assert_eq!(hottest_celsius(&mut port, &keys, GPU_RULE), None);
        // The memory floor is lower.
        port = port.flt(b"Tg0f", 12.0);
        assert_eq!(hottest_celsius(&mut port, &keys, MEMORY_RULE), Some(12.0));
        // A key that stops answering is left out, never read as zero.
        port.keys.remove(b"Tg0f");
        assert_eq!(hottest_celsius(&mut port, &keys, MEMORY_RULE), None);
    }

    #[test]
    fn the_ranking_keeps_the_hottest_plausible_keys_in_order() {
        let mut port = FakePort::default()
            .flt(b"Tg00", 50.0)
            .flt(b"Tg01", 63.0)
            .flt(b"Tg02", 61.0)
            .flt(b"Tg03", 130.0)
            .flt(b"Tg04", 0.0)
            .flt(b"Tg05", 62.5)
            .with_table();
        let keys = find_temp_keys(&mut port, gpu_rule()).unwrap();
        assert_eq!(keys.len(), 6);
        let ranked = rank_hottest(&mut port, &keys, GPU_RULE, 3);
        let names: Vec<[u8; 4]> = ranked.iter().map(|(entry, _)| entry.key).collect();
        assert_eq!(names, vec![*b"Tg01", *b"Tg05", *b"Tg02"]);
        assert_eq!(ranked[0].1, 63.0);
        // A steady tick reads only the chosen keys: 3 reads, not 6.
        let chosen: Vec<TempKey> = ranked.into_iter().map(|(entry, _)| entry).collect();
        port.read_calls = 0;
        assert_eq!(hottest_celsius(&mut port, &chosen, GPU_RULE), Some(63.0));
        assert_eq!(port.read_calls, 3);
        assert!(rank_hottest(&mut port, &[], GPU_RULE, 3).is_empty());
    }

    #[test]
    fn memory_keys_of_both_encodings_are_read() {
        let mut port = FakePort::default()
            .with(b"TM0P", SP78, &[0x2d, 0x80])
            .flt(b"Tm0p", 41.5)
            .flt(b"TMVR", 90.0)
            .with_table();
        let keys = find_temp_keys(&mut port, MEMORY_RULE).unwrap();
        assert_eq!(keys.len(), 2, "TMVR is not a memory key");
        // 0x2d80 is 45.5.
        assert_eq!(hottest_celsius(&mut port, &keys, MEMORY_RULE), Some(45.5));
    }

    #[test]
    fn wifi_key_is_recognized_by_its_name() {
        assert!(is_wifi_temp_key(b"TW0P"));
        for key in [b"TW0Q", b"TMVR", b"Tg0f", b"Tm0p", b"TC0P"] {
            assert!(!is_wifi_temp_key(key), "{key:?}");
        }
    }

    #[test]
    fn wifi_temperature_reads_only_its_own_key() {
        let mut port = FakePort::default()
            .flt(b"TW0P", 44.5)
            .flt(b"Tg0f", 59.0)
            .flt(b"Tm0p", 41.0)
            .with_table();
        let keys = find_temp_keys(&mut port, WIFI_RULE).unwrap();
        assert_eq!(
            keys.iter().map(|entry| entry.key).collect::<Vec<_>>(),
            vec![*b"TW0P"]
        );
        assert_eq!(hottest_celsius(&mut port, &keys, WIFI_RULE), Some(44.5));
    }

    #[test]
    fn wifi_temperature_above_its_range_or_without_the_key_is_no_value() {
        // 160 C is outside the 0 to 150 C range of the rule, so the key gives no value.
        let mut port = FakePort::default().flt(b"TW0P", 160.0).with_table();
        let keys = find_temp_keys(&mut port, WIFI_RULE).unwrap();
        assert_eq!(hottest_celsius(&mut port, &keys, WIFI_RULE), None);
        // Without TW0P the rule wants no key at all.
        let mut absent = FakePort::default().flt(b"Tg0f", 59.0).with_table();
        assert!(find_temp_keys(&mut absent, WIFI_RULE).unwrap().is_empty());
    }

    /// Live test: tolerates a machine without an SMC or without such keys (a virtual machine, CI).
    #[test]
    fn live_temperature_samplers_read_or_report_none() {
        for (name, mut sampler, min, max) in [
            ("gpu", SmcTempSampler::gpu(), MIN_GPU_C, MAX_PLAUSIBLE_C),
            (
                "memory",
                SmcTempSampler::memory(),
                MIN_MEMORY_C,
                MAX_PLAUSIBLE_C,
            ),
            (
                "wifi",
                SmcTempSampler::wifi(),
                WIFI_RULE.min_c,
                WIFI_RULE.max_c,
            ),
        ] {
            match sampler.sample() {
                Ok(celsius) => {
                    assert!((min..=max).contains(&celsius), "{name} {celsius}");
                    assert!(
                        sampler.is_open(),
                        "{name} keeps the connection while wanted"
                    );
                    assert!(sampler.sample().is_ok(), "{name} reads again");
                }
                Err(reason) => {
                    eprintln!("skipped: no {name} temperature key ({reason:?})");
                    assert_eq!(reason, Reason::NoSensor);
                    assert!(!sampler.is_open(), "{name} holds nothing without a key");
                }
            }
            sampler.release();
            assert!(!sampler.is_open(), "release frees the connection");
        }
    }

    /// Live test: the system power is plausible, or the machine does not give it.
    #[test]
    fn live_system_power_is_plausible_or_unavailable() {
        let mut sampler = SmcPowerSampler::new();
        match sampler.sample() {
            Some(watts) => {
                assert!(watts > 0.0 && watts <= MAX_PLAUSIBLE_SYSTEM_W, "{watts}");
                assert!(sampler.is_open());
            }
            None => eprintln!("skipped: this machine gives no system power"),
        }
        sampler.release();
        assert!(!sampler.is_open());
    }

    /// Prints the keys that the rules of this file match on this machine. Run with `--nocapture`.
    #[test]
    #[ignore = "lists keys; run by hand"]
    fn list_the_temperature_keys_of_this_machine() {
        let Some(mut connection) = Connection::open() else {
            return;
        };
        for (name, rule) in [("gpu", GPU_RULE), ("memory", MEMORY_RULE)] {
            let keys = find_temp_keys(&mut connection, rule).unwrap_or_default();
            let names: Vec<String> = keys
                .iter()
                .map(|entry| String::from_utf8_lossy(&entry.key).into_owned())
                .collect();
            println!("{name}: {} keys {names:?}", keys.len());
        }
    }

    /// Measures the cost of the temperature and power readings in a release build. Run it with
    /// `cargo test -p vitalis-sensors --release --lib smc::tests::measure_the_temperature -- --ignored --nocapture`.
    #[test]
    #[ignore = "measures time; run by hand in a release build"]
    fn measure_the_temperature_and_power_costs() {
        const TICKS: u32 = 1_000;
        for (name, mut sampler) in [
            ("gpu", SmcTempSampler::gpu()),
            ("memory", SmcTempSampler::memory()),
        ] {
            let opened = std::time::Instant::now();
            let first = sampler.sample();
            let first_cost = opened.elapsed();
            sampler.release();
            let reopened = std::time::Instant::now();
            let _ = sampler.sample();
            let reopen_cost = reopened.elapsed();
            let started = std::time::Instant::now();
            for _ in 0..TICKS {
                std::hint::black_box(sampler.sample()).ok();
            }
            println!(
                "{name}: first (open and walk) {first_cost:?} -> {first:?}; reopen {reopen_cost:?}; steady tick {:?}",
                started.elapsed() / TICKS
            );
        }
        let mut power = SmcPowerSampler::new();
        let _ = power.sample();
        let started = std::time::Instant::now();
        for _ in 0..TICKS {
            std::hint::black_box(power.sample());
        }
        println!("system power: steady tick {:?}", started.elapsed() / TICKS);
    }

    /// Live test: tolerates a machine without an SMC or without fans (a virtual machine, CI). With fans, every
    /// speed is plausible and the connection closes on release.
    #[test]
    fn live_sampler_reads_the_fans_or_reports_none() {
        let mut sampler = SmcSampler::new();
        match sampler.sample() {
            Ok(fans) if fans.is_empty() => {
                eprintln!("skipped: this machine reports no fan");
            }
            Ok(fans) => {
                assert!(sampler.is_open());
                for fan in &fans {
                    assert!(fan.rpm.is_finite() && fan.rpm >= 0.0, "{fan:?}");
                    if let (Some(min), Some(max)) = (fan.min_rpm, fan.max_rpm) {
                        assert!(min <= max, "{fan:?}");
                    }
                }
                // A second tick reuses the connection and gives the same number of fans.
                assert_eq!(sampler.sample().map(|f| f.len()), Ok(fans.len()));
            }
            Err(reason) => {
                eprintln!("skipped: the SMC cannot be read ({reason:?})");
                assert_eq!(reason, Reason::NoSensor);
            }
        }
        sampler.release();
        assert!(!sampler.is_open(), "release frees the connection");
    }

    /// Measures the cost of one tick in a release build. Run it with
    /// `cargo test -p vitalis-sensors --release --lib smc::tests::measure -- --ignored --nocapture`.
    #[test]
    #[ignore = "measures time; run by hand in a release build"]
    fn measure_the_cost_of_a_tick() {
        let mut sampler = SmcSampler::new();
        let opened = std::time::Instant::now();
        let first = sampler.sample();
        let open_cost = opened.elapsed();
        let Ok(fans) = first else {
            eprintln!("no SMC on this machine");
            return;
        };
        const TICKS: u32 = 1_000;
        let started = std::time::Instant::now();
        for _ in 0..TICKS {
            std::hint::black_box(sampler.sample()).ok();
        }
        let per_tick = started.elapsed() / TICKS;
        println!(
            "fans {}; first sample (open, discover and read) {open_cost:?}; steady tick {per_tick:?}",
            fans.len()
        );
    }
}
