//! PawnIO access for the Tier B sources (ADR 0018, architecture Decisions 6, 7 and 17).
//!
//! The read-only PawnIO driver is used only in the elevated mode (ADR 0010). [`executor`] opens the device and
//! calls the module functions, [`hwmutex`] takes the shared hardware mutexes before each access group, and this
//! module holds the elevation gate and the state of each source ([`TierBSource`]).

pub mod amd_cpu;
pub mod executor;
pub mod hwmutex;
pub mod intel_cpu;
pub mod modules;
pub mod spd5118;
pub mod superio_ite;

use std::ffi::c_void;
use std::mem::size_of;
use std::ptr::null_mut;

use windows_sys::Win32::Foundation::{CloseHandle, HANDLE};
use windows_sys::Win32::Security::{
    GetTokenInformation, TokenElevation, TOKEN_ELEVATION, TOKEN_QUERY,
};
use windows_sys::Win32::System::Threading::{GetCurrentProcess, OpenProcessToken};

pub use executor::{ModuleCalls, PawnError};

use crate::SensorStatus;

/// True when the calling process is elevated: its token has `TokenIsElevated` set. A failed query counts as not
/// elevated, so the elevated-only sources and the per-process network list report `NeedsElevation`.
pub(crate) fn is_process_elevated() -> bool {
    let mut token: HANDLE = null_mut();
    // SAFETY: GetCurrentProcess returns a pseudo handle that needs no closing. `token` receives a handle that is
    // closed below when the call succeeds.
    if unsafe { OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mut token) } == 0 {
        return false;
    }
    let mut elevation = TOKEN_ELEVATION { TokenIsElevated: 0 };
    let mut returned: u32 = 0;
    // SAFETY: `elevation` is a TOKEN_ELEVATION of the size given, and `returned` is a valid out pointer.
    let ok = unsafe {
        GetTokenInformation(
            token,
            TokenElevation,
            (&mut elevation as *mut TOKEN_ELEVATION).cast::<c_void>(),
            size_of::<TOKEN_ELEVATION>() as u32,
            &mut returned,
        )
    };
    // SAFETY: `token` came from OpenProcessToken above and is closed once.
    unsafe { CloseHandle(token) };
    ok != 0 && elevation.TokenIsElevated != 0
}

/// The state of one Tier B source (contracts.md "State Transitions").
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum TierBState {
    /// Not opened. The next tick whose plan bit is on tries to open it.
    Closed,
    /// Opened, and its calls may run.
    Open,
    /// Not usable for this reason, until the source is released. A failed open is not retried on every tick.
    Unavailable(SensorStatus),
}

/// One Tier B source: its state and, while it is open, its handle. Releasing the source drops the handle, which
/// closes the device.
pub struct TierBSource<T> {
    state: TierBState,
    handle: Option<T>,
}

impl<T> Default for TierBSource<T> {
    fn default() -> Self {
        Self {
            state: TierBState::Closed,
            handle: None,
        }
    }
}

impl<T> TierBSource<T> {
    /// The current state.
    pub fn state(&self) -> TierBState {
        self.state
    }

    /// Called on a tick whose plan bit is on. A closed source opens here, once. Without an elevated token the open
    /// is not tried and the state becomes `Unavailable(NeedsElevation)`. Otherwise `open` runs, and its failure
    /// becomes `Unavailable(status)`. Returns the handle while the source is open.
    pub fn ensure_open(
        &mut self,
        elevated: bool,
        open: impl FnOnce() -> Result<T, SensorStatus>,
    ) -> Option<&mut T> {
        if self.state == TierBState::Closed {
            if elevated {
                match open() {
                    Ok(handle) => {
                        self.handle = Some(handle);
                        self.state = TierBState::Open;
                    }
                    Err(status) => self.state = TierBState::Unavailable(status),
                }
            } else {
                self.state = TierBState::Unavailable(SensorStatus::NeedsElevation);
            }
        }
        if self.state == TierBState::Open {
            self.handle.as_mut()
        } else {
            None
        }
    }

    /// Marks an open source as failed, for example after an execute call failed. The handle stays until `release`.
    pub fn fail(&mut self, status: SensorStatus) {
        self.state = TierBState::Unavailable(status);
    }

    /// Drops the handle and returns to `Closed`. Called when the plan bit goes off and in `suspend_optional`.
    pub fn release(&mut self) {
        self.handle = None;
        self.state = TierBState::Closed;
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::cell::Cell;
    use std::rc::Rc;

    /// A handle that counts its drops, so the tests see when a source closes its device.
    struct Handle {
        drops: Rc<Cell<u32>>,
    }

    impl Drop for Handle {
        fn drop(&mut self) {
            self.drops.set(self.drops.get() + 1);
        }
    }

    #[test]
    fn closed_source_without_elevation_is_unavailable_and_never_opens() {
        let opens = Cell::new(0);
        let mut source: TierBSource<u32> = TierBSource::default();
        let handle = source.ensure_open(false, || {
            opens.set(opens.get() + 1);
            Ok(7)
        });
        assert!(handle.is_none());
        assert_eq!(
            source.state(),
            TierBState::Unavailable(SensorStatus::NeedsElevation)
        );
        assert_eq!(opens.get(), 0, "the open is not tried without elevation");
    }

    #[test]
    fn elevated_source_opens_once_and_stays_open() {
        let opens = Cell::new(0);
        let mut source: TierBSource<u32> = TierBSource::default();
        let first = source
            .ensure_open(true, || {
                opens.set(opens.get() + 1);
                Ok(41)
            })
            .copied();
        let second = source
            .ensure_open(true, || {
                opens.set(opens.get() + 1);
                Ok(42)
            })
            .copied();
        assert_eq!(first, Some(41));
        assert_eq!(second, Some(41), "the first handle is kept");
        assert_eq!(opens.get(), 1);
        assert_eq!(source.state(), TierBState::Open);
    }

    #[test]
    fn failed_open_stays_unavailable_until_release() {
        let opens = Cell::new(0);
        let mut source: TierBSource<u32> = TierBSource::default();
        let first = source.ensure_open(true, || {
            opens.set(opens.get() + 1);
            Err(SensorStatus::DriverMissing)
        });
        assert!(first.is_none());
        assert_eq!(
            source.state(),
            TierBState::Unavailable(SensorStatus::DriverMissing)
        );

        let next_tick = source.ensure_open(true, || {
            opens.set(opens.get() + 1);
            Ok(1)
        });
        assert!(next_tick.is_none());
        assert_eq!(opens.get(), 1, "no retry on the next tick");

        source.release();
        assert_eq!(source.state(), TierBState::Closed);
        let after_release = source.ensure_open(true, || {
            opens.set(opens.get() + 1);
            Ok(1)
        });
        assert!(after_release.is_some());
        assert_eq!(opens.get(), 2, "a release allows one new attempt");
    }

    #[test]
    fn execute_failure_is_unavailable_and_release_closes_the_handle_once() {
        let drops = Rc::new(Cell::new(0));
        let mut source: TierBSource<Handle> = TierBSource::default();
        let opened = source.ensure_open(true, || {
            Ok(Handle {
                drops: Rc::clone(&drops),
            })
        });
        assert!(opened.is_some());

        source.fail(SensorStatus::NoSensor);
        assert_eq!(
            source.state(),
            TierBState::Unavailable(SensorStatus::NoSensor)
        );
        let again = source.ensure_open(true, || {
            Ok(Handle {
                drops: Rc::clone(&drops),
            })
        });
        assert!(again.is_none(), "an unavailable source hands out no handle");
        assert_eq!(drops.get(), 0, "the handle stays until release");

        source.release();
        assert_eq!(source.state(), TierBState::Closed);
        assert_eq!(drops.get(), 1, "release closes the handle once");
    }
}
