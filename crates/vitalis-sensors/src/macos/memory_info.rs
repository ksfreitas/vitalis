//! Installed memory for the macOS memory panel (`MEMORY_INFO`, plan phase M1, task T119).
//!
//! Apple Silicon has unified memory: the memory chips sit on the processor package, and macOS publishes no SMBIOS
//! memory table for them. The sampler therefore reports only what sysctl gives: the installed size from
//! `hw.memsize`, one module, and no memory kind and no speed. Kind and speed stay `None` rather than being guessed.
//!
//! The answer is read once, the first time it is asked for, and kept for the life of the sampler. A failed read is
//! kept too, as on Windows. The installed size does not change while the machine runs, so the read is not repeated.
//! Nothing here reads a firmware table, so no kernel driver and no elevation are needed (FR-032). Reading the module
//! table of Intel Macs would be a later decision and needs an ADR first.

use super::memory::sysctl_u64;
use crate::{MemoryInfo, Reason, Sampled};

/// Reads the installed memory once and keeps the answer for the life of the sampler.
#[derive(Debug, Default)]
pub struct MemoryInfoSampler {
    /// The summary, or the reason it is unavailable. `None` until the first request.
    info: Option<Sampled<MemoryInfo>>,
}

impl MemoryInfoSampler {
    /// The installed memory. `hw.memsize` is read on the first call only.
    pub fn sample(&mut self) -> Sampled<MemoryInfo> {
        self.sample_with(read_installed)
    }

    /// The summary that `read` returns, read on the first call only. Later calls return the kept answer, a failure
    /// included.
    fn sample_with(&mut self, read: impl FnOnce() -> Sampled<MemoryInfo>) -> Sampled<MemoryInfo> {
        self.info.get_or_insert_with(read).clone()
    }
}

/// The installed memory from `hw.memsize`, as one module of no known kind or speed. `NoSensor` when sysctl does not
/// give the size.
fn read_installed() -> Sampled<MemoryInfo> {
    let installed_bytes = sysctl_u64(c"hw.memsize").ok_or(Reason::NoSensor)?;
    Ok(MemoryInfo {
        installed_bytes,
        module_count: 1,
        kind: None,
        speed_mts: None,
    })
}

#[cfg(test)]
mod tests {
    use std::cell::Cell;

    use super::*;

    const GIB: u64 = 1 << 30;

    /// The summary of a machine with one installed module of 16 GiB.
    fn one_module() -> Sampled<MemoryInfo> {
        Ok(MemoryInfo {
            installed_bytes: 16 * GIB,
            module_count: 1,
            kind: None,
            speed_mts: None,
        })
    }

    /// One real read of this Mac: the installed size is the size that `hw.memsize` reports.
    #[test]
    fn installed_memory_comes_from_hw_memsize() {
        let info = MemoryInfoSampler::default()
            .sample()
            .expect("installed memory");
        assert!(
            info.installed_bytes > GIB,
            "installed {} bytes",
            info.installed_bytes
        );
        assert_eq!(info.module_count, 1);
        assert_eq!(info.kind, None);
        assert_eq!(info.speed_mts, None);
        assert_eq!(Some(info.installed_bytes), sysctl_u64(c"hw.memsize"));
    }

    #[test]
    fn the_summary_is_read_once_and_a_failed_read_is_kept() {
        let reads = Cell::new(0);
        let mut sampler = MemoryInfoSampler::default();
        let first = sampler.sample_with(|| {
            reads.set(reads.get() + 1);
            one_module()
        });
        assert_eq!(first, one_module());
        let again = sampler.sample_with(|| panic!("the summary is read once"));
        assert_eq!(again, one_module());
        assert_eq!(reads.get(), 1);

        let mut failed = MemoryInfoSampler::default();
        assert_eq!(
            failed.sample_with(|| Err(Reason::NoSensor)),
            Err(Reason::NoSensor)
        );
        assert_eq!(
            failed.sample_with(one_module),
            Err(Reason::NoSensor),
            "a failed read is not retried"
        );
    }
}
