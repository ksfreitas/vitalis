//! Memory and swap counters for the macOS memory panel (plan phase M1, task T119).
//!
//! The total comes from `sysctl hw.memsize`, the page size from `sysctl hw.pagesize` and the page counts from
//! `host_statistics64` with `HOST_VM_INFO64`. The swap comes from `sysctl vm.swapusage`. None of these needs
//! elevation or a driver, and the sampler keeps no state between calls.
//!
//! The definitions follow Activity Monitor:
//! - `used_bytes` is "App Memory + Wired + Compressed": the internal pages minus the purgeable pages, plus the
//!   wired pages and the compressor pages.
//! - `cached_bytes` is "Cached Files": the external (file-backed) pages plus the purgeable pages.
//! - `available_bytes` is the total minus `used_bytes`.
//!
//! macOS has no commit counter, so the commit fields are zero. `used_bytes` and `cached_bytes` are capped at the
//! total, because the counters are read in separate calls and may disagree.

use std::ffi::CStr;
use std::mem::size_of;
use std::ptr;

use libc::{
    host_statistics64, vm_statistics64, HOST_VM_INFO64, HOST_VM_INFO64_COUNT, KERN_SUCCESS,
};
use mach2::mach_port::mach_port_deallocate;
use mach2::traps::mach_task_self;

use crate::{MemoryReading, Reason, Sampled};

extern "C" {
    /// The host port of the calling task, as a send right that the caller releases. libc declares it
    /// deprecated in favour of mach2, which does not provide it, so it is declared here.
    fn mach_host_self() -> libc::mach_port_t;
}

/// The page counts that the formulas need, and the page size in bytes. Plain numbers, so the arithmetic is
/// tested without the operating system.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
struct PageCounts {
    /// Anonymous pages (`internal_page_count`).
    internal: u64,
    /// File-backed pages (`external_page_count`).
    external: u64,
    /// Purgeable pages (`purgeable_count`). They are counted among the internal pages.
    purgeable: u64,
    /// Wired pages (`wire_count`).
    wired: u64,
    /// Pages held by the compressor (`compressor_page_count`).
    compressed: u64,
    /// Bytes per page.
    page_size: u64,
}

/// Builds the reading from the total in bytes, the page counts and the swap counters in bytes. It uses saturating
/// arithmetic only, so no input can panic.
fn reading_from_counts(
    total_bytes: u64,
    pages: PageCounts,
    swap_total: u64,
    swap_used: u64,
) -> MemoryReading {
    // App memory is the internal pages that are not purgeable; wired and compressed pages are added to it.
    let app_pages = pages.internal.saturating_sub(pages.purgeable);
    let used_pages = app_pages
        .saturating_add(pages.wired)
        .saturating_add(pages.compressed);
    let cached_pages = pages.external.saturating_add(pages.purgeable);
    let used_bytes = used_pages.saturating_mul(pages.page_size).min(total_bytes);
    MemoryReading {
        total_bytes,
        used_bytes,
        available_bytes: total_bytes.saturating_sub(used_bytes),
        cached_bytes: cached_pages
            .saturating_mul(pages.page_size)
            .min(total_bytes),
        commit_used_bytes: 0,
        commit_limit_bytes: 0,
        swap_used_bytes: swap_used.min(swap_total),
        swap_total_bytes: swap_total,
    }
}

/// Reads a numeric sysctl as `u64`. The kernel returns some values as 32-bit integers and others as 64-bit
/// ones, so the length that the call returns decides how the bytes are read. `None` when the call fails or
/// the value has another size.
pub(super) fn sysctl_u64(name: &CStr) -> Option<u64> {
    let mut buffer = [0u8; 8];
    let mut len = buffer.len();
    // SAFETY: `name` is NUL-terminated, `buffer` is writable for `len` bytes, which is the size that the call
    // is told, and no new value is set (a null `newp` with length zero).
    let status = unsafe {
        libc::sysctlbyname(
            name.as_ptr(),
            buffer.as_mut_ptr().cast(),
            &mut len,
            ptr::null_mut(),
            0,
        )
    };
    if status != 0 {
        return None;
    }
    match len {
        4 => Some(u64::from(u32::from_ne_bytes([
            buffer[0], buffer[1], buffer[2], buffer[3],
        ]))),
        8 => Some(u64::from_ne_bytes(buffer)),
        _ => None,
    }
}

/// The page counts of the host, from `host_statistics64`, with the page size. `None` when the call fails.
fn page_counts(page_size: u64) -> Option<PageCounts> {
    // SAFETY: `mach_host_self` takes no arguments and returns a send right to the host port. The right is
    // released below, after the call.
    let host = unsafe { mach_host_self() };
    // SAFETY: every field of `vm_statistics64` is an integer, so the all-zero value is valid.
    let mut stats: vm_statistics64 = unsafe { std::mem::zeroed() };
    let mut count = HOST_VM_INFO64_COUNT;
    // SAFETY: `stats` is a `vm_statistics64`, and `count` gives its size in integer units, as the call requires.
    let status = unsafe {
        host_statistics64(
            host,
            HOST_VM_INFO64,
            (&mut stats as *mut vm_statistics64).cast(),
            &mut count,
        )
    };
    // SAFETY: `host` is the send right obtained above, and it is released once, in the task's own port space.
    unsafe { mach_port_deallocate(mach_task_self(), host) };
    if status != KERN_SUCCESS {
        return None;
    }
    Some(PageCounts {
        internal: u64::from(stats.internal_page_count),
        external: u64::from(stats.external_page_count),
        purgeable: u64::from(stats.purgeable_count),
        wired: u64::from(stats.wire_count),
        compressed: u64::from(stats.compressor_page_count),
        page_size,
    })
}

/// Swap total and used, in bytes, from `vm.swapusage` (`struct xsw_usage`). `None` when the call fails.
fn swap_usage() -> Option<(u64, u64)> {
    let mut usage = libc::xsw_usage {
        xsu_total: 0,
        xsu_avail: 0,
        xsu_used: 0,
        xsu_pagesize: 0,
        xsu_encrypted: 0,
    };
    let mut len = size_of::<libc::xsw_usage>();
    // SAFETY: `usage` is writable for `len` bytes, which is the size of the structure that the call is told, the
    // name is NUL-terminated, and no new value is set.
    let status = unsafe {
        libc::sysctlbyname(
            c"vm.swapusage".as_ptr(),
            (&mut usage as *mut libc::xsw_usage).cast(),
            &mut len,
            ptr::null_mut(),
            0,
        )
    };
    (status == 0 && len == size_of::<libc::xsw_usage>())
        .then_some((usage.xsu_total, usage.xsu_used))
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

    /// Reads total, used, available, cached and swap memory, in bytes. Fails with `Reason::NoSensor` when
    /// `hw.memsize`, `hw.pagesize` or `host_statistics64` cannot be read. A failed swap read gives zero swap.
    pub fn sample(&mut self) -> Sampled<MemoryReading> {
        let total_bytes = sysctl_u64(c"hw.memsize").ok_or(Reason::NoSensor)?;
        let page_size = sysctl_u64(c"hw.pagesize").ok_or(Reason::NoSensor)?;
        let pages = page_counts(page_size).ok_or(Reason::NoSensor)?;
        let (swap_total, swap_used) = swap_usage().unwrap_or((0, 0));
        Ok(reading_from_counts(
            total_bytes,
            pages,
            swap_total,
            swap_used,
        ))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const GIB: u64 = 1 << 30;
    /// The page size of Apple Silicon Macs.
    const PAGE: u64 = 16_384;

    fn counts(
        internal: u64,
        external: u64,
        purgeable: u64,
        wired: u64,
        compressed: u64,
    ) -> PageCounts {
        PageCounts {
            internal,
            external,
            purgeable,
            wired,
            compressed,
            page_size: PAGE,
        }
    }

    #[test]
    fn used_is_app_memory_plus_wired_plus_compressed() {
        // App memory is 500 000 - 50 000 = 450 000 pages; with 200 000 wired and 100 000 compressed, 750 000.
        let reading = reading_from_counts(
            16 * GIB,
            counts(500_000, 300_000, 50_000, 200_000, 100_000),
            0,
            0,
        );
        assert_eq!(reading.used_bytes, 750_000 * PAGE);
    }

    #[test]
    fn cached_is_external_plus_purgeable() {
        // 300 000 external and 50 000 purgeable pages: 350 000.
        let reading = reading_from_counts(
            16 * GIB,
            counts(500_000, 300_000, 50_000, 200_000, 100_000),
            0,
            0,
        );
        assert_eq!(reading.cached_bytes, 350_000 * PAGE);
    }

    #[test]
    fn available_is_the_total_minus_used() {
        let reading = reading_from_counts(
            16 * GIB,
            counts(500_000, 300_000, 50_000, 200_000, 100_000),
            0,
            0,
        );
        assert_eq!(reading.total_bytes, 16 * GIB);
        assert_eq!(reading.available_bytes, 16 * GIB - 750_000 * PAGE);
        assert_eq!(
            reading.used_bytes + reading.available_bytes,
            reading.total_bytes
        );
    }

    #[test]
    fn the_page_size_multiplies_every_count() {
        // Intel Macs use 4 KiB pages: the same page counts give a quarter of the bytes.
        let intel = PageCounts {
            page_size: 4_096,
            ..counts(500_000, 300_000, 50_000, 200_000, 100_000)
        };
        let reading = reading_from_counts(16 * GIB, intel, 0, 0);
        assert_eq!(reading.used_bytes, 750_000 * 4_096);
        assert_eq!(reading.cached_bytes, 350_000 * 4_096);
    }

    #[test]
    fn purgeable_above_internal_does_not_underflow() {
        // Purgeable pages are a part of the internal pages, so this count is not expected from the kernel. It must
        // still give no app memory, not a wrapped value.
        let reading = reading_from_counts(16 * GIB, counts(10, 0, 50, 0, 0), 0, 0);
        assert_eq!(reading.used_bytes, 0);
        assert_eq!(reading.cached_bytes, 50 * PAGE);
    }

    #[test]
    fn used_above_the_total_is_capped_so_available_is_zero() {
        // 2 000 000 pages of 16 KiB is about 32 GB, more than the 16 GiB total.
        let reading = reading_from_counts(16 * GIB, counts(2_000_000, 0, 0, 0, 0), 0, 0);
        assert_eq!(reading.used_bytes, 16 * GIB);
        assert_eq!(reading.available_bytes, 0);
    }

    #[test]
    fn cached_above_the_total_is_capped() {
        let reading = reading_from_counts(GIB, counts(0, 2_000_000, 0, 0, 0), 0, 0);
        assert_eq!(reading.cached_bytes, GIB);
    }

    #[test]
    fn zero_pages_leave_the_whole_memory_available() {
        let reading = reading_from_counts(8 * GIB, counts(0, 0, 0, 0, 0), 0, 0);
        assert_eq!(reading.used_bytes, 0);
        assert_eq!(reading.cached_bytes, 0);
        assert_eq!(reading.available_bytes, 8 * GIB);
    }

    #[test]
    fn the_commit_fields_are_zero_on_macos() {
        let reading = reading_from_counts(
            16 * GIB,
            counts(500_000, 300_000, 50_000, 200_000, 100_000),
            0,
            0,
        );
        assert_eq!(reading.commit_used_bytes, 0);
        assert_eq!(reading.commit_limit_bytes, 0);
    }

    #[test]
    fn swap_is_passed_through_and_used_is_capped_at_the_total() {
        let reading = reading_from_counts(16 * GIB, counts(0, 0, 0, 0, 0), 4 * GIB, GIB);
        assert_eq!(reading.swap_total_bytes, 4 * GIB);
        assert_eq!(reading.swap_used_bytes, GIB);

        let over = reading_from_counts(16 * GIB, counts(0, 0, 0, 0, 0), 4 * GIB, 5 * GIB);
        assert_eq!(over.swap_used_bytes, 4 * GIB);
    }

    #[test]
    fn huge_counts_saturate_instead_of_overflowing() {
        let huge = PageCounts {
            page_size: u64::MAX,
            ..counts(u64::MAX, u64::MAX, 0, u64::MAX, u64::MAX)
        };
        let reading = reading_from_counts(16 * GIB, huge, 0, 0);
        assert_eq!(reading.used_bytes, 16 * GIB);
    }

    /// One real pass over the memory sources of this Mac.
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
        assert!(reading.used_bytes <= reading.total_bytes);
        assert_eq!(
            reading.used_bytes + reading.available_bytes,
            reading.total_bytes
        );
        assert!(reading.cached_bytes <= reading.total_bytes);
        assert_eq!(reading.commit_used_bytes, 0);
        assert_eq!(reading.commit_limit_bytes, 0);
        assert!(reading.swap_used_bytes <= reading.swap_total_bytes);
    }
}
