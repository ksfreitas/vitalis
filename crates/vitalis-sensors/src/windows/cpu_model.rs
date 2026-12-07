//! The processor model name for the CPU panel (`CPU_MODEL`).
//!
//! The name is the `ProcessorNameString` value of `HKLM\HARDWARE\DESCRIPTION\System\CentralProcessor\0`.
//! Users can read it without elevation. It never changes while the machine runs, so it is read once, the
//! first time the CPU panel asks for it, and kept for the life of the sampler (a failed read is kept too).

use std::ptr::{null, null_mut};

use windows_sys::Win32::System::Registry::{
    RegCloseKey, RegOpenKeyExW, RegQueryValueExW, HKEY, HKEY_LOCAL_MACHINE, KEY_READ, REG_SZ,
};

use crate::cpu_model::normalize_model;
use crate::{Reason, Sampled};

/// The key of processor 0, which holds the model name of every processor of the machine.
const PROCESSOR_KEY: &str = r"HARDWARE\DESCRIPTION\System\CentralProcessor\0";
/// The value with the model name.
const NAME_VALUE: &str = "ProcessorNameString";

/// The cached model name of the sampler.
#[derive(Debug, Default)]
pub struct CpuModelSampler {
    /// The normalized name, or the reason it is unavailable. `None` until the first request.
    model: Option<Sampled<String>>,
}

impl CpuModelSampler {
    /// The normalized model name. The registry is read on the first call only.
    pub fn sample(&mut self) -> Sampled<String> {
        self.sample_with(read_processor_name)
    }

    /// The normalized model name, read with `read` on the first call only. A missing or unreadable name is
    /// `NoSensor`, and that answer is kept as well.
    fn sample_with(&mut self, read: impl FnOnce() -> Option<String>) -> Sampled<String> {
        self.model
            .get_or_insert_with(|| {
                read()
                    .map(|raw| normalize_model(&raw))
                    .ok_or(Reason::NoSensor)
            })
            .clone()
    }
}

/// The raw `ProcessorNameString` value, or `None` when the key or the value cannot be read.
fn read_processor_name() -> Option<String> {
    let key_name = wide(PROCESSOR_KEY);
    let value_name = wide(NAME_VALUE);
    let mut key: HKEY = null_mut();
    // SAFETY: both names are zero-terminated wide strings that live through the call, and `key` receives
    // the handle of the opened key.
    let status =
        unsafe { RegOpenKeyExW(HKEY_LOCAL_MACHINE, key_name.as_ptr(), 0, KEY_READ, &mut key) };
    if status != 0 {
        return None;
    }
    let name = read_string_value(key, &value_name);
    // SAFETY: `key` came from RegOpenKeyExW above and is closed once, here.
    unsafe { RegCloseKey(key) };
    name
}

/// The `REG_SZ` value `name` of an open key, without its terminating zero.
fn read_string_value(key: HKEY, name: &[u16]) -> Option<String> {
    let mut kind = 0u32;
    let mut bytes = 0u32;
    // SAFETY: a null data pointer asks only for the size, which the call writes to `bytes`.
    let status = unsafe {
        RegQueryValueExW(
            key,
            name.as_ptr(),
            null(),
            &mut kind,
            null_mut(),
            &mut bytes,
        )
    };
    if status != 0 || kind != REG_SZ || bytes == 0 {
        return None;
    }
    let mut units = vec![0u16; (bytes as usize).div_ceil(2)];
    let mut capacity = (units.len() * 2) as u32;
    // SAFETY: the buffer is `capacity` bytes long, and the call writes at most that many bytes into it.
    let status = unsafe {
        RegQueryValueExW(
            key,
            name.as_ptr(),
            null(),
            &mut kind,
            units.as_mut_ptr().cast(),
            &mut capacity,
        )
    };
    if status != 0 || kind != REG_SZ {
        return None;
    }
    let length = units
        .iter()
        .position(|&unit| unit == 0)
        .unwrap_or(units.len());
    Some(String::from_utf16_lossy(&units[..length]))
}

/// A zero-terminated UTF-16 copy of `text`, as the registry API takes it.
fn wide(text: &str) -> Vec<u16> {
    text.encode_utf16().chain(std::iter::once(0)).collect()
}

#[cfg(test)]
mod tests {
    use std::cell::Cell;

    use super::*;

    #[test]
    fn the_name_is_read_once_and_normalized() {
        let reads = Cell::new(0);
        let read = || {
            reads.set(reads.get() + 1);
            Some("AMD Ryzen 7 9800X3D 8-Core Processor".to_owned())
        };
        let mut sampler = CpuModelSampler::default();
        assert_eq!(
            sampler.sample_with(read),
            Ok("AMD Ryzen 7 9800X3D".to_owned())
        );
        let again = sampler.sample_with(|| panic!("the registry is read once"));
        assert_eq!(again, Ok("AMD Ryzen 7 9800X3D".to_owned()));
        assert_eq!(reads.get(), 1);
    }

    #[test]
    fn an_unreadable_name_is_a_reason_and_is_kept_too() {
        let reads = Cell::new(0);
        let mut sampler = CpuModelSampler::default();
        let first = sampler.sample_with(|| {
            reads.set(reads.get() + 1);
            None
        });
        assert_eq!(first, Err(Reason::NoSensor));
        let second = sampler.sample_with(|| {
            reads.set(reads.get() + 1);
            Some("Later".to_owned())
        });
        assert_eq!(
            second,
            Err(Reason::NoSensor),
            "a failed read is not retried"
        );
        assert_eq!(reads.get(), 1);
    }

    #[test]
    fn a_name_that_is_only_filler_is_an_empty_reading() {
        let mut sampler = CpuModelSampler::default();
        assert_eq!(
            sampler.sample_with(|| Some("Processor".to_owned())),
            Ok(String::new())
        );
    }
}
