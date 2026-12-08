//! The system uptime on macOS (`UPTIME`, task T118).
//!
//! The boot instant is the `kern.boottime` sysctl, a `timeval` of the wall clock at the boot. The uptime is
//! the wall clock now minus that instant, rounded down to whole seconds. It follows the wall clock, so a clock
//! that is set during the session changes the result: a clock set back shortens it, and a clock set before the
//! boot gives zero. Nothing is kept between requests: every call reads the two values again.

use std::ffi::CString;
use std::mem::size_of;
use std::ptr::null_mut;

use crate::{Reason, Sampled};

/// The uptime source. It has no state and no handle, so it costs nothing between requests.
#[derive(Debug, Default)]
pub struct UptimeSampler;

impl UptimeSampler {
    /// Whole seconds since the boot. `Err(NoSensor)` when the boot time or the wall clock cannot be read.
    pub fn sample(&self) -> Sampled<u64> {
        let boot = boot_time().ok_or(Reason::NoSensor)?;
        let now = wall_clock().ok_or(Reason::NoSensor)?;
        Ok(whole_seconds_between(boot, now))
    }
}

/// The boot instant as (seconds, nanoseconds) of the wall clock, from `kern.boottime`.
fn boot_time() -> Option<(i64, i64)> {
    let name = CString::new("kern.boottime").ok()?;
    let mut boot = libc::timeval {
        tv_sec: 0,
        tv_usec: 0,
    };
    let mut size = size_of::<libc::timeval>();
    // SAFETY: `name` is zero-terminated and lives through the call. The output buffer is `boot`, and `size` gives
    // its length. No new value is passed, because newp is null.
    let status = unsafe {
        libc::sysctlbyname(
            name.as_ptr(),
            (&mut boot as *mut libc::timeval).cast(),
            &mut size,
            null_mut(),
            0,
        )
    };
    (status == 0 && size == size_of::<libc::timeval>())
        .then_some((boot.tv_sec, i64::from(boot.tv_usec) * 1_000))
}

/// The wall clock as (seconds, nanoseconds), from `CLOCK_REALTIME`.
fn wall_clock() -> Option<(i64, i64)> {
    let mut now = libc::timespec {
        tv_sec: 0,
        tv_nsec: 0,
    };
    // SAFETY: `now` is a valid timespec, which the call overwrites.
    let status = unsafe { libc::clock_gettime(libc::CLOCK_REALTIME, &mut now) };
    (status == 0).then_some((now.tv_sec, now.tv_nsec))
}

/// Whole seconds from the boot instant to now, both as (seconds, nanoseconds). A boot instant after now gives
/// zero, and so does an instant that is in the same second.
fn whole_seconds_between(boot: (i64, i64), now: (i64, i64)) -> u64 {
    let (boot_sec, boot_nsec) = boot;
    let (now_sec, now_nsec) = now;
    let mut seconds = now_sec.saturating_sub(boot_sec);
    if now_nsec < boot_nsec {
        seconds = seconds.saturating_sub(1);
    }
    u64::try_from(seconds).unwrap_or(0)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn whole_seconds_are_counted_from_the_boot_instant() {
        // 60 s later, but the boot had 0.5 s and now has 0.4 s: 59 whole seconds.
        assert_eq!(
            whole_seconds_between((100, 500_000_000), (160, 400_000_000)),
            59
        );
        assert_eq!(
            whole_seconds_between((100, 500_000_000), (160, 600_000_000)),
            60
        );
        assert_eq!(whole_seconds_between((5, 0), (5, 0)), 0);
    }

    #[test]
    fn a_boot_instant_after_now_gives_zero() {
        assert_eq!(whole_seconds_between((200, 0), (100, 0)), 0);
    }

    /// The real sysctl and clock: a machine that booted before this test has a positive uptime.
    #[test]
    fn live_uptime_is_positive() {
        let seconds = UptimeSampler.sample().expect("the uptime");
        assert!(seconds > 0, "uptime {seconds} s");
    }
}
