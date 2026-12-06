//! Physical memory, cache, commit and page file counters (architecture Decision 13, task T056).
//!
//! `GlobalMemoryStatusEx` gives the total and available physical memory. `GetPerformanceInfo` gives the
//! system cache and the commit charge in pages. Both work without administrator rights and without a
//! driver.
//!
//! Choices, each to be checked against Task Manager in T064:
//! - `cached_bytes` is `PERFORMANCE_INFORMATION.SystemCache` only. The standby list is not added: Windows
//!   reports it only through the memory-list information class, which needs elevation, and the spike
//!   did not measure a standby-inclusive value against Task Manager.
//! - Swap is approximate. Windows does not report page file sizes without elevation, so the swap total is
//!   `CommitLimit - PhysicalTotal` (the page file capacity, since the commit limit is RAM plus page files),
//!   and the swap used is the commit charge that does not fit in RAM (`CommitTotal - PhysicalTotal`).

use std::mem::size_of;

use windows_sys::Win32::System::ProcessStatus::{GetPerformanceInfo, PERFORMANCE_INFORMATION};
use windows_sys::Win32::System::SystemInformation::{GlobalMemoryStatusEx, MEMORYSTATUSEX};

use crate::{MemoryReading, Reason, Sampled};

/// Memory counters in bytes, after the page counts of `PERFORMANCE_INFORMATION` are converted.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct MemoryCounters {
    /// Physical memory installed and usable (`ullTotalPhys`).
    physical_total: u64,
    /// Physical memory available (`ullAvailPhys`).
    physical_available: u64,
    /// The system cache (`SystemCache`).
    system_cache: u64,
    /// The commit charge (`CommitTotal`).
    commit_total: u64,
    /// The commit limit (`CommitLimit`).
    commit_limit: u64,
}

/// Converts a page count of `PERFORMANCE_INFORMATION` to bytes, saturating at `u64::MAX`.
fn pages_to_bytes(pages: usize, page_bytes: usize) -> u64 {
    (pages as u64).saturating_mul(page_bytes as u64)
}

/// Builds the reading from the counters: used = total - available, and the swap estimates.
fn reading_from_counters(counters: MemoryCounters) -> MemoryReading {
    let total = counters.physical_total;
    let available = counters.physical_available.min(total);
    let swap_total = counters.commit_limit.saturating_sub(total);
    let swap_used = counters.commit_total.saturating_sub(total).min(swap_total);
    MemoryReading {
        total_bytes: total,
        used_bytes: total - available,
        available_bytes: available,
        cached_bytes: counters.system_cache,
        commit_used_bytes: counters.commit_total,
        commit_limit_bytes: counters.commit_limit,
        swap_used_bytes: swap_used,
        swap_total_bytes: swap_total,
    }
}

/// Total and available physical memory in bytes, from `GlobalMemoryStatusEx`.
fn physical_memory() -> Option<(u64, u64)> {
    let mut status = MEMORYSTATUSEX {
        dwLength: size_of::<MEMORYSTATUSEX>() as u32,
        ..Default::default()
    };
    // SAFETY: dwLength is the size of the structure, as the call requires, and the pointer is valid
    // for the call.
    let ok = unsafe { GlobalMemoryStatusEx(&mut status) };
    (ok != 0).then_some((status.ullTotalPhys, status.ullAvailPhys))
}

/// The counters of `GetPerformanceInfo`, or None when the call fails.
fn performance_info() -> Option<PERFORMANCE_INFORMATION> {
    let cb = size_of::<PERFORMANCE_INFORMATION>() as u32;
    let mut info = PERFORMANCE_INFORMATION {
        cb,
        ..Default::default()
    };
    // SAFETY: cb is the size of the structure, as the call requires, and the pointer is valid for the
    // call.
    let ok = unsafe { GetPerformanceInfo(&mut info, cb) };
    (ok != 0).then_some(info)
}

/// Reads memory counters. It keeps no state between calls.
#[derive(Debug, Default)]
pub struct MemorySampler;

impl MemorySampler {
    /// Creates a sampler.
    pub fn new() -> Self {
        Self
    }

    /// Reports whether the memory counters can be read.
    pub fn probe(&mut self) -> Sampled<()> {
        self.sample().map(|_| ())
    }

    /// Reads total, used, available, cached, commit and swap memory, in bytes. Fails with
    /// `Reason::NoSensor` when either Win32 call fails.
    pub fn sample(&mut self) -> Sampled<MemoryReading> {
        let (physical_total, physical_available) = physical_memory().ok_or(Reason::NoSensor)?;
        let info = performance_info().ok_or(Reason::NoSensor)?;
        Ok(reading_from_counters(MemoryCounters {
            physical_total,
            physical_available,
            system_cache: pages_to_bytes(info.SystemCache, info.PageSize),
            commit_total: pages_to_bytes(info.CommitTotal, info.PageSize),
            commit_limit: pages_to_bytes(info.CommitLimit, info.PageSize),
        }))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const MIB: u64 = 1 << 20;
    const GIB: u64 = 1 << 30;

    fn counters(total: u64, available: u64) -> MemoryCounters {
        MemoryCounters {
            physical_total: total,
            physical_available: available,
            system_cache: 0,
            commit_total: 0,
            commit_limit: 0,
        }
    }

    #[test]
    fn pages_are_converted_with_the_page_size() {
        // 4096 pages of 4096 bytes is 16 MiB.
        assert_eq!(pages_to_bytes(4096, 4096), 16 * MIB);
    }

    #[test]
    fn page_conversion_saturates_instead_of_overflowing() {
        assert_eq!(pages_to_bytes(usize::MAX, 4096), u64::MAX);
    }

    #[test]
    fn used_memory_is_total_minus_available() {
        let reading = reading_from_counters(counters(16 * GIB, 6 * GIB));
        assert_eq!(reading.total_bytes, 16 * GIB);
        assert_eq!(reading.available_bytes, 6 * GIB);
        assert_eq!(reading.used_bytes, 10 * GIB);
    }

    #[test]
    fn available_above_total_is_clamped_so_used_is_zero() {
        let reading = reading_from_counters(counters(8 * GIB, 9 * GIB));
        assert_eq!(reading.available_bytes, 8 * GIB);
        assert_eq!(reading.used_bytes, 0);
    }

    #[test]
    fn cache_and_commit_are_reported_in_bytes() {
        let reading = reading_from_counters(MemoryCounters {
            system_cache: 3 * GIB,
            commit_total: 10 * GIB,
            commit_limit: 20 * GIB,
            ..counters(16 * GIB, 6 * GIB)
        });
        assert_eq!(reading.cached_bytes, 3 * GIB);
        assert_eq!(reading.commit_used_bytes, 10 * GIB);
        assert_eq!(reading.commit_limit_bytes, 20 * GIB);
    }

    #[test]
    fn swap_is_the_commit_that_does_not_fit_in_ram() {
        // Page files add 24 GiB to 16 GiB of RAM; 4 GiB of the commit is beyond RAM.
        let reading = reading_from_counters(MemoryCounters {
            commit_total: 20 * GIB,
            commit_limit: 40 * GIB,
            ..counters(16 * GIB, 6 * GIB)
        });
        assert_eq!(reading.swap_total_bytes, 24 * GIB);
        assert_eq!(reading.swap_used_bytes, 4 * GIB);
    }

    #[test]
    fn swap_is_zero_when_the_commit_limit_is_below_ram() {
        let reading = reading_from_counters(MemoryCounters {
            commit_total: 10 * GIB,
            commit_limit: 12 * GIB,
            ..counters(16 * GIB, 6 * GIB)
        });
        assert_eq!(reading.swap_total_bytes, 0);
        assert_eq!(reading.swap_used_bytes, 0);
    }

    /// One real pass over the memory sources on this machine.
    #[test]
    fn live_memory_sampler_reports_plausible_values() {
        let mut sampler = MemorySampler::new();
        assert_eq!(sampler.probe(), Ok(()));

        let reading = sampler.sample().expect("memory counters");
        assert!(
            reading.total_bytes > GIB,
            "total {} bytes",
            reading.total_bytes
        );
        assert!(reading.available_bytes <= reading.total_bytes);
        assert_eq!(
            reading.used_bytes + reading.available_bytes,
            reading.total_bytes
        );
        assert!(reading.commit_used_bytes > 0);
        assert!(reading.commit_limit_bytes >= reading.commit_used_bytes);
        assert!(reading.cached_bytes <= reading.total_bytes);
        assert!(reading.swap_used_bytes <= reading.swap_total_bytes);
    }
}
