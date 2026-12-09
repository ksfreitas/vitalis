//! The PawnIO device and the module calls of Tier B (architecture Decision 6, contracts.md "PawnIO device").
//!
//! One [`PawnExecutor`] is one device handle with one signed module loaded on it. The SHA-256 of the module blob
//! is checked against a constant compiled into the binary before anything is loaded. The chip code calls the
//! module only through [`PawnExecutor::call`], and its tests use a fake [`DeviceIo`] in place of the device.

use std::ptr::{null, null_mut};

use windows_sys::Win32::Foundation::{
    CloseHandle, GENERIC_READ, GENERIC_WRITE, HANDLE, INVALID_HANDLE_VALUE,
};
use windows_sys::Win32::Storage::FileSystem::{
    CreateFileW, FILE_SHARE_READ, FILE_SHARE_WRITE, OPEN_EXISTING,
};
use windows_sys::Win32::System::IO::DeviceIoControl;

use crate::SensorStatus;

/// The device path of the PawnIO driver.
const DEVICE_PATH: &str = r"\\?\GLOBALROOT\Device\PawnIO";

/// `IOCTL_PIO_LOAD_BINARY`, that is `CTL_CODE(0xA1B2, 0x821, METHOD_BUFFERED, FILE_ANY_ACCESS)`. The value comes
/// from the LibreHardwareMonitor constants and is not yet confirmed against the installed driver. The hardware
/// spike (T006) confirms it before any Tier B call.
pub const IOCTL_LOAD: u32 = 0xA1B2_2084;

/// `IOCTL_PIO_EXECUTE_FN`, that is `CTL_CODE(0xA1B2, 0x841, METHOD_BUFFERED, FILE_ANY_ACCESS)`. The same status as
/// [`IOCTL_LOAD`]: the hardware spike (T006) confirms it before any Tier B call.
pub const IOCTL_EXECUTE: u32 = 0xA1B2_2104;

/// The size of the function name field of an execute call.
const NAME_FIELD: usize = 32;
/// The longest function name. The field keeps one NUL byte after it.
const MAX_NAME_LEN: usize = NAME_FIELD - 1;

/// The module functions that Vitalis calls (contracts.md "Allowed module functions"). `encode_input` refuses any other
/// name before the call is sent, so that no chip code can call a function outside the list.
const ALLOWED_FUNCTIONS: [&str; 11] = [
    "ioctl_read_smn",
    "ioctl_read_msr",
    "ioctl_select_slot",
    "ioctl_superio_inb",
    "ioctl_superio_inw",
    "ioctl_superio_outb",
    "ioctl_find_bars",
    "ioctl_pio_inb",
    "ioctl_pio_outb",
    "ioctl_piix4_port_sel",
    "ioctl_smbus_xfer",
];

const ERROR_ACCESS_DENIED: u32 = 5;
const ERROR_FILE_NOT_FOUND: u32 = 2;
const ERROR_PATH_NOT_FOUND: u32 = 3;
const ERROR_INVALID_PARAMETER: u32 = 87;

/// The SHA-256 initial hash values (FIPS 180-4, section 5.3.3).
#[rustfmt::skip]
const SHA256_H0: [u32; 8] = [
    0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
    0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
];

/// The SHA-256 round constants (FIPS 180-4, section 4.2.2).
#[rustfmt::skip]
const SHA256_K: [u32; 64] = [
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
];

/// Why a device call failed, before it is mapped to a status.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum IoError {
    /// The process may not open the device or run the call (it is not elevated).
    AccessDenied,
    /// The device or the driver is not installed.
    NotFound,
    /// The driver refused to load the module.
    Refused,
    /// Any other Win32 error code.
    Failed(u32),
}

/// The operations the executor needs from a device handle. [`WinDevice`] is the real one, and the tests use a fake.
pub trait DeviceIo {
    /// Loads a module blob onto the handle. The executor calls it once, after the hash check.
    fn load(&mut self, blob: &[u8]) -> Result<(), IoError>;

    /// Runs one execute call. `input` holds the name field and the arguments, and the module writes its results
    /// into `output`. Returns the number of bytes written.
    fn execute(&mut self, input: &[u8], output: &mut [u8]) -> Result<usize, IoError>;
}

/// A handle to the PawnIO device. The handle closes on drop. Opening it loads no module.
pub struct WinDevice {
    handle: HANDLE,
}

impl WinDevice {
    /// Opens the PawnIO device. Fails with `AccessDenied` without elevation and with `NotFound` when the driver is
    /// not installed.
    pub fn open() -> Result<Self, IoError> {
        let path: Vec<u16> = DEVICE_PATH
            .encode_utf16()
            .chain(std::iter::once(0))
            .collect();
        // SAFETY: `path` is a NUL-terminated UTF-16 string that lives across the call. The security attributes and
        // the template file are null, which a device open accepts. The other arguments are constants.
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
        if handle == INVALID_HANDLE_VALUE {
            Err(open_error(last_error()))
        } else {
            Ok(Self { handle })
        }
    }
}

impl DeviceIo for WinDevice {
    fn load(&mut self, blob: &[u8]) -> Result<(), IoError> {
        let len = buffer_len(blob.len())?;
        let mut returned: u32 = 0;
        // SAFETY: `blob` is readable for `len` bytes during the call. The module writes no output, so the output
        // pointer is null with length 0. `returned` is a valid out pointer, and no overlapped I/O is used.
        let ok = unsafe {
            DeviceIoControl(
                self.handle,
                IOCTL_LOAD,
                blob.as_ptr().cast(),
                len,
                null_mut(),
                0,
                &mut returned,
                null_mut(),
            )
        };
        if ok == 0 {
            Err(load_error(last_error()))
        } else {
            Ok(())
        }
    }

    fn execute(&mut self, input: &[u8], output: &mut [u8]) -> Result<usize, IoError> {
        let in_len = buffer_len(input.len())?;
        let out_len = buffer_len(output.len())?;
        let mut returned: u32 = 0;
        // SAFETY: `input` is readable for `in_len` bytes and `output` is writable for `out_len` bytes during the
        // call. `returned` is a valid out pointer, and no overlapped I/O is used.
        let ok = unsafe {
            DeviceIoControl(
                self.handle,
                IOCTL_EXECUTE,
                input.as_ptr().cast(),
                in_len,
                output.as_mut_ptr().cast(),
                out_len,
                &mut returned,
                null_mut(),
            )
        };
        if ok == 0 {
            return Err(IoError::Failed(last_error()));
        }
        let written = usize::try_from(returned).unwrap_or(usize::MAX);
        if written > output.len() {
            // The device reported more bytes than the buffer holds.
            return Err(IoError::Failed(ERROR_INVALID_PARAMETER));
        }
        Ok(written)
    }
}

impl Drop for WinDevice {
    fn drop(&mut self) {
        // SAFETY: `handle` came from CreateFileW and is closed once, here.
        unsafe { CloseHandle(self.handle) };
    }
}

/// The failure of a PawnIO call, as the chip code sees it.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PawnError {
    /// The process may not open the device or run the call (it is not elevated).
    AccessDenied,
    /// The driver is not installed.
    NotFound,
    /// The driver refused to load the module.
    Refused,
    /// Any other Win32 error code from the device.
    Failed(u32),
    /// The module blob does not match its expected SHA-256. The device was not opened and nothing was loaded.
    HashMismatch,
    /// The function name is longer than 31 bytes, has a byte outside 0x21 to 0x7E, or is not on the allow-list. Nothing
    /// was sent.
    BadName,
    /// The device returned a byte count that is not a whole number of 64-bit values, or more than the buffer.
    BadOutput,
}

impl PawnError {
    /// The sensor status that this failure gives the source (contracts.md "State Transitions").
    pub fn status(&self) -> SensorStatus {
        match self {
            PawnError::AccessDenied => SensorStatus::NeedsElevation,
            PawnError::NotFound => SensorStatus::DriverMissing,
            PawnError::Refused | PawnError::HashMismatch => SensorStatus::DriverBlocked,
            PawnError::Failed(_) | PawnError::BadName | PawnError::BadOutput => {
                SensorStatus::NoSensor
            }
        }
    }
}

impl From<IoError> for PawnError {
    fn from(error: IoError) -> Self {
        match error {
            IoError::AccessDenied => PawnError::AccessDenied,
            IoError::NotFound => PawnError::NotFound,
            IoError::Refused => PawnError::Refused,
            IoError::Failed(code) => PawnError::Failed(code),
        }
    }
}

/// One signed module loaded on one device handle.
pub struct PawnExecutor<D: DeviceIo> {
    device: D,
}

impl<D: DeviceIo> PawnExecutor<D> {
    /// Calls the module function `name` with `args` and returns the values it wrote, at most `out_len` of them.
    pub fn call(
        &mut self,
        name: &str,
        args: &[u64],
        out_len: usize,
    ) -> Result<Vec<u64>, PawnError> {
        let input = encode_input(name, args)?;
        let out_bytes = out_len.checked_mul(8).ok_or(PawnError::BadOutput)?;
        let mut output = vec![0u8; out_bytes];
        let returned = self.device.execute(&input, &mut output)?;
        let written = output.get(..returned).ok_or(PawnError::BadOutput)?;
        let words = written.chunks_exact(8);
        if !words.remainder().is_empty() {
            return Err(PawnError::BadOutput);
        }
        words
            .map(|word| {
                <[u8; 8]>::try_from(word)
                    .map(u64::from_le_bytes)
                    .map_err(|_| PawnError::BadOutput)
            })
            .collect()
    }
}

/// What the chip code needs from a loaded module: one function call. [`PawnExecutor`] is the real one, and the
/// tests of each chip implement it with a fake register map. The chip code must only call the functions listed in
/// contracts.md ("Allowed module functions").
pub trait ModuleCalls {
    /// Calls the module function `name` with `args` and returns at most `out_len` values.
    fn call(&mut self, name: &str, args: &[u64], out_len: usize) -> Result<Vec<u64>, PawnError>;
}

impl<D: DeviceIo> ModuleCalls for PawnExecutor<D> {
    fn call(&mut self, name: &str, args: &[u64], out_len: usize) -> Result<Vec<u64>, PawnError> {
        PawnExecutor::call(self, name, args, out_len)
    }
}

/// Checks the SHA-256 of `blob`, then opens the device with `open_device` and loads the blob on it, and returns the
/// executor. A blob that does not match `expected_sha256` is refused before the device is opened, so a refused file never
/// reaches the driver. The hash is computed once.
pub fn open_module<D: DeviceIo>(
    blob: &[u8],
    expected_sha256: &[u8; 32],
    open_device: impl FnOnce() -> Result<D, PawnError>,
) -> Result<PawnExecutor<D>, PawnError> {
    if sha256(blob) != *expected_sha256 {
        return Err(PawnError::HashMismatch);
    }
    let mut device = open_device()?;
    device.load(blob)?;
    Ok(PawnExecutor { device })
}

/// The execute input: the name as ASCII, NUL-padded to 32 bytes, then each argument as a little-endian u64. The name must
/// be on `ALLOWED_FUNCTIONS` and must hold only the printable bytes 0x21 to 0x7E, so that no NUL or space is sent.
fn encode_input(name: &str, args: &[u64]) -> Result<Vec<u8>, PawnError> {
    let printable = name.bytes().all(|byte| (0x21..=0x7E).contains(&byte));
    if name.len() > MAX_NAME_LEN || !printable || !ALLOWED_FUNCTIONS.contains(&name) {
        return Err(PawnError::BadName);
    }
    let mut input = Vec::with_capacity(NAME_FIELD + args.len() * 8);
    input.extend_from_slice(name.as_bytes());
    input.resize(NAME_FIELD, 0);
    for arg in args {
        input.extend_from_slice(&arg.to_le_bytes());
    }
    Ok(input)
}

/// The length of a buffer as the `u32` that `DeviceIoControl` takes.
fn buffer_len(len: usize) -> Result<u32, IoError> {
    u32::try_from(len).map_err(|_| IoError::Failed(ERROR_INVALID_PARAMETER))
}

/// The Win32 error of the last failed call on this thread, or 0 when none is recorded.
fn last_error() -> u32 {
    std::io::Error::last_os_error()
        .raw_os_error()
        .and_then(|code| u32::try_from(code).ok())
        .unwrap_or(0)
}

/// Maps the Win32 error of a failed device open.
fn open_error(code: u32) -> IoError {
    match code {
        ERROR_ACCESS_DENIED => IoError::AccessDenied,
        ERROR_FILE_NOT_FOUND | ERROR_PATH_NOT_FOUND => IoError::NotFound,
        other => IoError::Failed(other),
    }
}

/// Maps the Win32 error of a failed module load. Any other failure is a refused load.
fn load_error(code: u32) -> IoError {
    match code {
        ERROR_ACCESS_DENIED => IoError::AccessDenied,
        ERROR_FILE_NOT_FOUND | ERROR_PATH_NOT_FOUND => IoError::NotFound,
        _ => IoError::Refused,
    }
}

/// SHA-256 (FIPS 180-4) of `data`. It is written here so that the module check adds no crate.
fn sha256(data: &[u8]) -> [u8; 32] {
    let mut state = SHA256_H0;
    let bit_len = (data.len() as u64).wrapping_mul(8);
    // The message, the 0x80 byte, zeros, and the bit length as a big-endian u64, in whole 64-byte blocks.
    let padded_len = (data.len() + 9).div_ceil(64) * 64;
    let mut message = Vec::with_capacity(padded_len);
    message.extend_from_slice(data);
    message.push(0x80);
    message.resize(padded_len - 8, 0);
    message.extend_from_slice(&bit_len.to_be_bytes());
    for block in message.chunks_exact(64) {
        compress(&mut state, block);
    }
    let mut digest = [0u8; 32];
    for (out, word) in digest.chunks_exact_mut(4).zip(state) {
        out.copy_from_slice(&word.to_be_bytes());
    }
    digest
}

/// Runs the SHA-256 compression function over one 64-byte block.
fn compress(state: &mut [u32; 8], block: &[u8]) {
    let mut w = [0u32; 64];
    for (word, bytes) in w.iter_mut().zip(block.chunks_exact(4)) {
        let mut be = [0u8; 4];
        be.copy_from_slice(bytes);
        *word = u32::from_be_bytes(be);
    }
    for i in 16..64 {
        let s0 = w[i - 15].rotate_right(7) ^ w[i - 15].rotate_right(18) ^ (w[i - 15] >> 3);
        let s1 = w[i - 2].rotate_right(17) ^ w[i - 2].rotate_right(19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16]
            .wrapping_add(s0)
            .wrapping_add(w[i - 7])
            .wrapping_add(s1);
    }

    let [mut a, mut b, mut c, mut d, mut e, mut f, mut g, mut h] = *state;
    for (&k, &wi) in SHA256_K.iter().zip(w.iter()) {
        let s1 = e.rotate_right(6) ^ e.rotate_right(11) ^ e.rotate_right(25);
        let ch = (e & f) ^ (!e & g);
        let t1 = h
            .wrapping_add(s1)
            .wrapping_add(ch)
            .wrapping_add(k)
            .wrapping_add(wi);
        let s0 = a.rotate_right(2) ^ a.rotate_right(13) ^ a.rotate_right(22);
        let maj = (a & b) ^ (a & c) ^ (b & c);
        let t2 = s0.wrapping_add(maj);
        h = g;
        g = f;
        f = e;
        e = d.wrapping_add(t1);
        d = c;
        c = b;
        b = a;
        a = t1.wrapping_add(t2);
    }
    for (value, add) in state.iter_mut().zip([a, b, c, d, e, f, g, h]) {
        *value = value.wrapping_add(add);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::cell::Cell;
    use std::rc::Rc;

    /// A device that records what it receives and answers with fixed results.
    #[derive(Default)]
    struct FakeDevice {
        load_error: Option<IoError>,
        execute_error: Option<IoError>,
        /// The bytes the module writes into the output buffer.
        reply: Vec<u8>,
        /// The count the device reports. `None` reports the bytes written.
        reported: Option<usize>,
        /// Counts the load calls. The test keeps a clone to read the count after the device has moved.
        loads: Rc<Cell<u32>>,
        /// The input of each execute call.
        inputs: Vec<Vec<u8>>,
    }

    impl DeviceIo for FakeDevice {
        fn load(&mut self, _blob: &[u8]) -> Result<(), IoError> {
            self.loads.set(self.loads.get() + 1);
            match self.load_error {
                Some(error) => Err(error),
                None => Ok(()),
            }
        }

        fn execute(&mut self, input: &[u8], output: &mut [u8]) -> Result<usize, IoError> {
            self.inputs.push(input.to_vec());
            if let Some(error) = self.execute_error {
                return Err(error);
            }
            let written = self.reply.len().min(output.len());
            output[..written].copy_from_slice(&self.reply[..written]);
            Ok(self.reported.unwrap_or(written))
        }
    }

    fn executor_with(device: FakeDevice) -> PawnExecutor<FakeDevice> {
        PawnExecutor { device }
    }

    /// The little-endian bytes of `values`, as the module writes them.
    fn words(values: &[u64]) -> Vec<u8> {
        values
            .iter()
            .flat_map(|value| value.to_le_bytes())
            .collect()
    }

    /// The hexadecimal text of `bytes`, for the SHA-256 vectors.
    fn hex(bytes: &[u8]) -> String {
        let mut text = String::new();
        for byte in bytes {
            text.push_str(&format!("{byte:02x}"));
        }
        text
    }

    #[test]
    fn name_is_padded_with_nul_to_32_bytes() {
        let mut executor = executor_with(FakeDevice::default());
        let name = "ioctl_read_msr";
        executor
            .call(name, &[], 0)
            .expect("a short name is accepted");
        let input = &executor.device.inputs[0];
        assert_eq!(input.len(), 32);
        assert_eq!(&input[..name.len()], name.as_bytes());
        assert!(input[name.len()..].iter().all(|&byte| byte == 0));
    }

    #[test]
    fn arguments_are_little_endian_u64_after_the_name() {
        let mut executor = executor_with(FakeDevice::default());
        executor
            .call("ioctl_superio_inb", &[0x0102_0304_0506_0708, 1], 0)
            .expect("the call runs");
        let input = &executor.device.inputs[0];
        assert_eq!(input.len(), 32 + 16);
        assert_eq!(
            &input[32..40],
            &[0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01]
        );
        assert_eq!(&input[40..48], &[1, 0, 0, 0, 0, 0, 0, 0]);
    }

    #[test]
    fn output_words_decode_from_little_endian_bytes() {
        let device = FakeDevice {
            reply: words(&[0xAABB, 7]),
            ..Default::default()
        };
        let mut executor = executor_with(device);
        let values = executor
            .call("ioctl_read_msr", &[], 2)
            .expect("the call runs");
        assert_eq!(values, [0xAABB, 7]);
    }

    #[test]
    fn output_that_is_not_whole_words_is_refused() {
        let device = FakeDevice {
            reply: vec![1, 2, 3],
            ..Default::default()
        };
        let mut executor = executor_with(device);
        assert_eq!(
            executor.call("ioctl_read_msr", &[], 1),
            Err(PawnError::BadOutput)
        );
    }

    #[test]
    fn returned_count_past_the_buffer_is_refused() {
        let device = FakeDevice {
            reply: words(&[1]),
            reported: Some(16),
            ..Default::default()
        };
        let mut executor = executor_with(device);
        assert_eq!(
            executor.call("ioctl_read_msr", &[], 1),
            Err(PawnError::BadOutput)
        );
    }

    #[test]
    fn names_that_are_long_non_printable_or_not_listed_are_refused_before_any_call() {
        let mut executor = executor_with(FakeDevice::default());
        let long = format!("ioctl_read_msr{}", "x".repeat(20));
        assert_eq!(executor.call(&long, &[], 0), Err(PawnError::BadName));
        assert_eq!(
            executor.call("ioctl_read_msr\0x", &[], 0),
            Err(PawnError::BadName),
            "a NUL byte is not printable"
        );
        assert_eq!(
            executor.call("ioctl_read_msr ", &[], 0),
            Err(PawnError::BadName),
            "a space is not printable"
        );
        assert_eq!(executor.call("caf\u{e9}", &[], 0), Err(PawnError::BadName));
        assert_eq!(
            executor.call("ioctl_write_msr", &[], 0),
            Err(PawnError::BadName),
            "a write is never called"
        );
        assert!(executor.device.inputs.is_empty(), "no execute call is made");
    }

    #[test]
    fn every_listed_name_is_sent() {
        for name in ALLOWED_FUNCTIONS {
            let mut executor = executor_with(FakeDevice::default());
            assert!(executor.call(name, &[], 0).is_ok(), "{name}");
            assert_eq!(executor.device.inputs.len(), 1, "{name} is sent once");
        }
    }

    #[test]
    fn a_blob_that_does_not_match_its_hash_never_opens_the_device() {
        let opens = Rc::new(Cell::new(0));
        let loads = Rc::new(Cell::new(0));
        let (opened, loaded) = (Rc::clone(&opens), Rc::clone(&loads));
        let blob = b"module";
        let wrong = [0u8; 32];
        let result = open_module(blob, &wrong, move || {
            opened.set(opened.get() + 1);
            Ok(FakeDevice {
                loads: loaded,
                ..Default::default()
            })
        });
        assert!(matches!(result, Err(PawnError::HashMismatch)));
        assert_eq!(opens.get(), 0, "a refused blob does not open the device");
        assert_eq!(loads.get(), 0, "a mismatched blob never reaches the device");
    }

    #[test]
    fn a_matching_blob_opens_the_device_and_is_loaded_once() {
        let opens = Rc::new(Cell::new(0));
        let loads = Rc::new(Cell::new(0));
        let (opened, loaded) = (Rc::clone(&opens), Rc::clone(&loads));
        let blob = b"abc";
        let result = open_module(blob, &sha256(blob), move || {
            opened.set(opened.get() + 1);
            Ok(FakeDevice {
                loads: loaded,
                ..Default::default()
            })
        });
        assert!(result.is_ok());
        assert_eq!(opens.get(), 1);
        assert_eq!(loads.get(), 1);
    }

    #[test]
    fn load_failures_map_to_status_codes() {
        let cases = [
            (IoError::AccessDenied, SensorStatus::NeedsElevation),
            (IoError::NotFound, SensorStatus::DriverMissing),
            (IoError::Refused, SensorStatus::DriverBlocked),
        ];
        for (error, status) in cases {
            let blob = b"abc";
            let result = open_module(blob, &sha256(blob), move || {
                Ok(FakeDevice {
                    load_error: Some(error),
                    ..Default::default()
                })
            });
            match result {
                Ok(_) => panic!("a refused load must not open the module"),
                Err(failure) => assert_eq!(failure.status(), status),
            }
        }
    }

    #[test]
    fn a_failed_execute_reports_its_error_and_the_status_of_no_sensor() {
        let device = FakeDevice {
            execute_error: Some(IoError::Failed(87)),
            ..Default::default()
        };
        let mut executor = executor_with(device);
        assert_eq!(
            executor.call("ioctl_read_msr", &[], 1),
            Err(PawnError::Failed(87))
        );
        assert_eq!(PawnError::Failed(87).status(), SensorStatus::NoSensor);
    }

    #[test]
    fn pawn_errors_map_to_sensor_statuses() {
        assert_eq!(
            PawnError::AccessDenied.status(),
            SensorStatus::NeedsElevation
        );
        assert_eq!(PawnError::NotFound.status(), SensorStatus::DriverMissing);
        assert_eq!(PawnError::Refused.status(), SensorStatus::DriverBlocked);
        assert_eq!(
            PawnError::HashMismatch.status(),
            SensorStatus::DriverBlocked
        );
        assert_eq!(PawnError::Failed(1).status(), SensorStatus::NoSensor);
        assert_eq!(PawnError::BadName.status(), SensorStatus::NoSensor);
        assert_eq!(PawnError::BadOutput.status(), SensorStatus::NoSensor);
    }

    #[test]
    fn win32_codes_map_to_io_errors() {
        assert_eq!(open_error(ERROR_ACCESS_DENIED), IoError::AccessDenied);
        assert_eq!(open_error(ERROR_FILE_NOT_FOUND), IoError::NotFound);
        assert_eq!(open_error(ERROR_PATH_NOT_FOUND), IoError::NotFound);
        assert_eq!(open_error(1), IoError::Failed(1));
        assert_eq!(load_error(ERROR_ACCESS_DENIED), IoError::AccessDenied);
        assert_eq!(load_error(ERROR_FILE_NOT_FOUND), IoError::NotFound);
        assert_eq!(load_error(ERROR_PATH_NOT_FOUND), IoError::NotFound);
        assert_eq!(load_error(1), IoError::Refused);
    }

    #[test]
    fn ioctl_codes_follow_the_ctl_code_layout() {
        // CTL_CODE(device, function, METHOD_BUFFERED, FILE_ANY_ACCESS) is device << 16 | function << 2.
        assert_eq!(IOCTL_LOAD, (0xA1B2u32 << 16) | (0x821u32 << 2));
        assert_eq!(IOCTL_EXECUTE, (0xA1B2u32 << 16) | (0x841u32 << 2));
    }

    #[test]
    fn sha256_matches_the_standard_vectors() {
        const EMPTY: &str = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
        const ABC: &str = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
        const MULTI: &str = "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1";
        assert_eq!(hex(&sha256(b"")), EMPTY);
        assert_eq!(hex(&sha256(b"abc")), ABC);
        let two_blocks = b"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
        assert_eq!(hex(&sha256(two_blocks)), MULTI);
    }
}
