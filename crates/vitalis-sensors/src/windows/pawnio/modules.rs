//! The signed PawnIO modules of Tier B: their file names, their SHA-256 values and the opening of one module
//! (architecture Decisions 6 and 14, contracts.md "Allowed module functions").
//!
//! The blobs are the files of `native/windows/third_party/pawnio/modules`, which the packaging copies into the app
//! folder as `pawnio\modules`. Each blob is read with a size bound and checked against the constant of its module before
//! the device is opened, so a changed or oversized file is refused. The constants are literals that copy the digests of
//! the `SHA256SUMS` file of the same folder, and a test checks that they still match it.

use std::io::Read;
use std::path::{Path, PathBuf};

use super::executor::{open_module, PawnError, PawnExecutor, WinDevice};
use crate::SensorStatus;

/// The largest blob that is read. The signed modules are a few tens of kilobytes; the bound keeps an oversized file from
/// being read in full before its hash is checked.
const MAX_BLOB_BYTES: u64 = 4 * 1024 * 1024;

/// One signed module of the PawnIO.Modules release that the app carries.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Module {
    /// AMD families 17h to 1Ah: SMN reads and the RAPL MSRs (`AMDFamily17.bin`).
    AmdFamily17,
    /// Intel: the thermal and RAPL MSRs (`IntelMSR.bin`).
    IntelMsr,
    /// The ITE Super I/O through the LPC bus, with the environment controller ports (`LpcIO.bin`).
    LpcIo,
    /// The SMBus controller of AMD (`SmbusPIIX4.bin`).
    SmbusPiix4,
    /// The SMBus controller of Intel (`SmbusI801.bin`).
    SmbusI801,
}

impl Module {
    /// The file name of the blob, in the `modules` folder of the app.
    pub fn file_name(self) -> &'static str {
        match self {
            Module::AmdFamily17 => "AMDFamily17.bin",
            Module::IntelMsr => "IntelMSR.bin",
            Module::LpcIo => "LpcIO.bin",
            Module::SmbusPiix4 => "SmbusPIIX4.bin",
            Module::SmbusI801 => "SmbusI801.bin",
        }
    }

    /// The SHA-256 of the blob, from the vendored `SHA256SUMS` file.
    pub fn sha256(self) -> [u8; 32] {
        match self {
            Module::AmdFamily17 => AMD_FAMILY17_SHA256,
            Module::IntelMsr => INTEL_MSR_SHA256,
            Module::LpcIo => LPC_IO_SHA256,
            Module::SmbusPiix4 => SMBUS_PIIX4_SHA256,
            Module::SmbusI801 => SMBUS_I801_SHA256,
        }
    }
}

/// SHA-256 of `modules/AMDFamily17.bin` in `SHA256SUMS`.
const AMD_FAMILY17_SHA256: [u8; 32] =
    hex32("dae74615761b78bdf064dfb3e136252ddcc6fc727d88f14738d0e5800d427a91");
/// SHA-256 of `modules/IntelMSR.bin` in `SHA256SUMS`.
const INTEL_MSR_SHA256: [u8; 32] =
    hex32("30a5a302283de1e080dfee99e686eca91d7e53e911095cb91a320fb961f1ce12");
/// SHA-256 of `modules/LpcIO.bin` in `SHA256SUMS`.
const LPC_IO_SHA256: [u8; 32] =
    hex32("b3896a1cab0d808fca31fe2ebcae045d59dac690da87b17c858bb8da357eb45e");
/// SHA-256 of `modules/SmbusI801.bin` in `SHA256SUMS`.
const SMBUS_I801_SHA256: [u8; 32] =
    hex32("a0f7d066e7efda28c0e754c1f52dbd8dc280d388ba8575b514a80cb67490530c");
/// SHA-256 of `modules/SmbusPIIX4.bin` in `SHA256SUMS`.
const SMBUS_PIIX4_SHA256: [u8; 32] =
    hex32("91f9b4b1c39e3d399ce48477a89d8f6bd3e58a2241064a4daec3a1513dff56e5");

/// The bytes of a SHA-256 value written as 64 hexadecimal digits. The text is checked when the constant is built, so a
/// wrong length or a non-hexadecimal digit does not compile.
const fn hex32(text: &str) -> [u8; 32] {
    let digits = text.as_bytes();
    assert!(
        digits.len() == 64,
        "a SHA-256 value has 64 hexadecimal digits"
    );
    let mut bytes = [0u8; 32];
    let mut index = 0;
    while index < 32 {
        bytes[index] = (hex_digit(digits[2 * index]) << 4) | hex_digit(digits[2 * index + 1]);
        index += 1;
    }
    bytes
}

/// The value of one hexadecimal digit, in either case.
const fn hex_digit(digit: u8) -> u8 {
    match digit {
        b'0'..=b'9' => digit - b'0',
        b'a'..=b'f' => digit - b'a' + 10,
        b'A'..=b'F' => digit - b'A' + 10,
        _ => panic!("not a hexadecimal digit"),
    }
}

/// The folder of the module blobs: `pawnio\modules` next to the executable of the app. `None` when the path of the
/// executable is not known.
pub fn modules_dir() -> Option<PathBuf> {
    let exe = std::env::current_exe().ok()?;
    Some(exe.parent()?.join("pawnio").join("modules"))
}

/// True when the blob of `module` is a file in `folder`. Only the file is looked at: the device is not opened and the blob
/// is neither read nor hashed.
fn blob_present(folder: &Path, module: Module) -> bool {
    folder.join(module.file_name()).is_file()
}

/// True when the blob of `module` is in the module folder of the app (see [`modules_dir`]). The probe uses it to report the
/// processor temperature, so it never opens a device.
pub fn module_present(module: Module) -> bool {
    modules_dir().is_some_and(|folder| blob_present(&folder, module))
}

/// Opens one module on its own device handle. The blob is read first and must match its hash, and only then is the device
/// opened and the blob loaded, so a refused file never reaches the driver. A missing blob or device is `DriverMissing`, an
/// oversized blob, a hash mismatch or a refused load is `DriverBlocked`, and an open without elevation is
/// `NeedsElevation` (see [`PawnError::status`]).
pub fn open(module: Module) -> Result<PawnExecutor<WinDevice>, SensorStatus> {
    let folder = modules_dir().ok_or(SensorStatus::DriverMissing)?;
    let blob = read_blob(&folder.join(module.file_name()))?;
    open_module(&blob, &module.sha256(), || {
        WinDevice::open().map_err(PawnError::from)
    })
    .map_err(|error| error.status())
}

/// Reads the blob at `path`, at most `MAX_BLOB_BYTES` long. A file that cannot be opened or read is `DriverMissing`, and
/// a larger file is `DriverBlocked`, as a blob that fails its hash is.
fn read_blob(path: &Path) -> Result<Vec<u8>, SensorStatus> {
    let file = std::fs::File::open(path).map_err(|_| SensorStatus::DriverMissing)?;
    match read_bounded(file) {
        Ok(Some(blob)) => Ok(blob),
        Ok(None) => Err(SensorStatus::DriverBlocked),
        Err(_) => Err(SensorStatus::DriverMissing),
    }
}

/// The bytes of `reader` when it holds at most `MAX_BLOB_BYTES`, and `None` when it holds more. One byte past the bound is
/// read, so that a larger file is seen without reading all of it.
fn read_bounded(reader: impl Read) -> std::io::Result<Option<Vec<u8>>> {
    let mut blob = Vec::new();
    reader.take(MAX_BLOB_BYTES + 1).read_to_end(&mut blob)?;
    Ok(((blob.len() as u64) <= MAX_BLOB_BYTES).then_some(blob))
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Every module of the app, in the order of `SHA256SUMS`.
    const ALL: [Module; 5] = [
        Module::AmdFamily17,
        Module::IntelMsr,
        Module::LpcIo,
        Module::SmbusPiix4,
        Module::SmbusI801,
    ];

    /// Each constant equals the hash of its blob's line in the vendored `SHA256SUMS`, so the table cannot drift. The
    /// path is five levels up from this file: `pawnio`, `windows`, `src`, `vitalis-sensors` and `crates`.
    #[test]
    fn module_hashes_match_the_vendored_sha256sums() {
        let sums = include_str!("../../../../../native/windows/third_party/pawnio/SHA256SUMS");
        for module in ALL {
            let wanted = format!("modules/{}", module.file_name());
            let digest = sums.lines().find_map(|line| {
                let mut fields = line.split_whitespace();
                let digest = fields.next()?;
                (fields.next()? == wanted).then_some(digest)
            });
            assert_eq!(digest.map(hex32), Some(module.sha256()), "{wanted}");
        }
    }

    /// The decoder reads both letter cases and keeps the byte order of the digest.
    #[test]
    fn hex_text_decodes_to_bytes_in_both_cases() {
        let text = "0123456789abcdef".repeat(4);
        let bytes = hex32(&text);
        assert_eq!(bytes[0], 0x01);
        assert_eq!(bytes[7], 0xEF);
        assert_eq!(bytes[8], 0x01);
        assert_eq!(hex32(&text.to_uppercase()), bytes);
    }

    /// A blob of at most the bound is read whole, and one that is a byte larger is refused.
    #[test]
    fn a_blob_over_the_size_bound_is_refused() {
        let short = read_bounded(&b"abc"[..]).expect("the bytes are read");
        assert_eq!(short, Some(b"abc".to_vec()));

        let at_bound = std::io::repeat(7).take(MAX_BLOB_BYTES);
        let kept = read_bounded(at_bound).expect("the bytes are read");
        assert_eq!(kept.map(|blob| blob.len()), Some(MAX_BLOB_BYTES as usize));

        let over = std::io::repeat(7).take(MAX_BLOB_BYTES + 1);
        assert_eq!(read_bounded(over).expect("the bytes are read"), None);
    }

    /// The module folder is `pawnio\modules` next to the executable.
    #[test]
    fn modules_dir_is_the_pawnio_modules_folder_of_the_app() {
        let dir = modules_dir().expect("the test executable has a path");
        assert!(dir.ends_with("pawnio/modules") || dir.ends_with(r"pawnio\modules"));
    }

    /// A blob is present only as a file of its own name in the folder: a missing file, or another module's file, is not.
    #[test]
    fn a_blob_is_present_only_as_a_file_of_its_own_name() {
        let folder =
            std::env::temp_dir().join(format!("vitalis-modules-test-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&folder);
        std::fs::create_dir_all(&folder).expect("the test folder");
        assert!(!blob_present(&folder, Module::AmdFamily17), "no file yet");

        let blob = folder.join(Module::AmdFamily17.file_name());
        std::fs::write(&blob, b"blob").expect("the test blob");
        assert!(
            blob_present(&folder, Module::AmdFamily17),
            "the file is there"
        );
        assert!(
            !blob_present(&folder, Module::IntelMsr),
            "another module's file is not this one"
        );

        let _ = std::fs::remove_dir_all(&folder);
    }
}
