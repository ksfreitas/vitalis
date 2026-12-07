//! The system uptime for the CPU panel (`UPTIME`).
//!
//! `GetTickCount64` returns the milliseconds since the system started. It is one call that reads a kernel
//! counter and allocates nothing, so the sampler keeps no state: every request is a fresh read.

use windows_sys::Win32::System::SystemInformation::GetTickCount64;

use crate::Sampled;

/// The uptime source. It has no state and no handle, so it costs nothing between requests.
#[derive(Debug, Default)]
pub struct UptimeSampler;

impl UptimeSampler {
    /// The seconds since the system started, rounded down. The call cannot fail, so the result is always `Ok`.
    pub fn sample(&self) -> Sampled<u64> {
        // SAFETY: GetTickCount64 takes no arguments and returns a plain counter value.
        let millis = unsafe { GetTickCount64() };
        Ok(seconds_of(millis))
    }
}

/// Converts the milliseconds of the tick counter to whole seconds, rounded down.
fn seconds_of(millis: u64) -> u64 {
    millis / 1_000
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn milliseconds_are_rounded_down_to_whole_seconds() {
        assert_eq!(seconds_of(0), 0);
        assert_eq!(seconds_of(999), 0);
        assert_eq!(seconds_of(1_000), 1);
        assert_eq!(seconds_of(1_999), 1);
        assert_eq!(seconds_of(90_061_000), 90_061);
    }

    #[test]
    fn the_counter_is_read_as_an_ok_reading() {
        // The live counter is always ahead of zero on a running system, and it is never an error.
        let seconds = UptimeSampler.sample().expect("the uptime read cannot fail");
        assert!(seconds > 0);
    }
}
