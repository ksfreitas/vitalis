//! The processor model name on macOS (`CPU_MODEL`, task T118).
//!
//! The name is the `machdep.cpu.brand_string` sysctl. Apple Silicon reports a name such as `Apple M2 Pro`,
//! and Intel reports its trademarked name, which `normalize_model` cleans up. The name does not change while
//! the machine runs, so it is read once, the first time it is asked for, and kept for the life of the sampler.
//! A failed read is kept too.

use std::ffi::CString;
use std::ptr::null_mut;

use crate::cpu_model::normalize_model;
use crate::{Reason, Sampled};

/// The sysctl key that holds the processor brand string.
const BRAND_KEY: &str = "machdep.cpu.brand_string";

/// The cached model name of the sampler.
#[derive(Debug, Default)]
pub struct CpuModelSampler {
    /// The normalized name, or the reason it is unavailable. `None` until the first request.
    model: Option<Sampled<String>>,
}

impl CpuModelSampler {
    /// The normalized model name. The sysctl is read on the first call only.
    pub fn sample(&mut self) -> Sampled<String> {
        self.sample_with(read_brand)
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

/// The raw brand string, or `None` when the key does not exist or the call fails.
fn read_brand() -> Option<String> {
    let key = CString::new(BRAND_KEY).ok()?;
    let mut size = 0usize;
    // SAFETY: `key` is zero-terminated and lives through both calls. The first call passes a null buffer, so it
    // only writes the size of the value to `size`.
    let status = unsafe { libc::sysctlbyname(key.as_ptr(), null_mut(), &mut size, null_mut(), 0) };
    if status != 0 {
        return None;
    }
    let mut buffer = vec![0u8; size];
    // SAFETY: `buffer` is `size` bytes long and the call writes at most that many bytes, setting `size` to the
    // count written. No new value is passed, because newp is null.
    let status = unsafe {
        libc::sysctlbyname(
            key.as_ptr(),
            buffer.as_mut_ptr().cast(),
            &mut size,
            null_mut(),
            0,
        )
    };
    if status != 0 {
        return None;
    }
    buffer.truncate(size);
    let end = buffer
        .iter()
        .position(|&byte| byte == 0)
        .unwrap_or(buffer.len());
    Some(String::from_utf8_lossy(&buffer[..end]).into_owned())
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
        let again = sampler.sample_with(|| panic!("the sysctl is read once"));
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

    #[test]
    fn the_brand_string_is_normalized_as_intel_names_are() {
        let mut sampler = CpuModelSampler::default();
        assert_eq!(
            sampler.sample_with(|| Some("Intel(R) Core(TM) i7-12700K CPU @ 3.60GHz".to_owned())),
            Ok("Intel Core i7-12700K".to_owned())
        );
    }

    /// The real sysctl on this machine: a non-empty model, kept for the next call.
    #[test]
    fn live_model_name_is_read_and_kept() {
        let mut sampler = CpuModelSampler::default();
        let model = sampler.sample().expect("the processor model");
        assert!(!model.is_empty(), "the brand string is not empty");
        assert_eq!(sampler.sample(), Ok(model));
    }
}
