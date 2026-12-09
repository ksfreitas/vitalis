//! The shared hardware mutexes (architecture Decision 7, contracts.md "Shared mutexes").
//!
//! GIGABYTE Control Center, RGB tools and other monitors take these named mutexes before they touch the same SMN,
//! Super I/O or SMBus ports. Vitalis takes the same names before each access group and waits at most [`WAIT_MS`].
//! A timeout skips the group for that tick. The names are a convention shared by these tools, not an API.

use std::ptr::null;

use windows_sys::Win32::Foundation::{CloseHandle, HANDLE, WAIT_ABANDONED, WAIT_OBJECT_0};
use windows_sys::Win32::Storage::FileSystem::SYNCHRONIZE;
use windows_sys::Win32::System::Threading::{
    CreateMutexW, OpenMutexW, ReleaseMutex, WaitForSingleObject, MUTEX_MODIFY_STATE,
};

/// The SMN access group of the AMD samplers.
pub const NAME_PCI: &str = r"Global\Access_PCI";
/// The Super I/O access group.
pub const NAME_ISA: &str = r"Global\Access_ISABUS.HTP.Method";
/// The SMBus access group of the SPD5118 reads.
pub const NAME_SMBUS: &str = r"Global\Access_SMBUS.HTP.Method";
/// The longest wait for an access group, in milliseconds.
pub const WAIT_MS: u32 = 10;

/// A named mutex that other hardware tools share.
pub struct HwMutex {
    handle: HANDLE,
}

impl HwMutex {
    /// Opens the existing mutex `name` with the minimum rights it needs (SYNCHRONIZE and MUTEX_MODIFY_STATE), so that
    /// a mutex whose owner grants no more than those rights still works. When no mutex has that name, creates it.
    /// `None` when the system gives no handle.
    pub fn open(name: &str) -> Option<Self> {
        let wide: Vec<u16> = name.encode_utf16().chain(std::iter::once(0)).collect();
        // SAFETY: `wide` is a NUL-terminated UTF-16 string that lives across the call. The handle is not inheritable
        // (FALSE), and the two rights are the ones that `lock` (SYNCHRONIZE) and the guard's release
        // (MUTEX_MODIFY_STATE) use.
        let opened = unsafe { OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, 0, wide.as_ptr()) };
        if !opened.is_null() {
            return Some(Self { handle: opened });
        }
        // The minimum rights opened no mutex: it does not exist yet, or the system denies these rights. Fall back to
        // creating it.
        // SAFETY: `wide` is a NUL-terminated UTF-16 string that lives across the call. The security attributes are
        // null (the default), and the mutex is not initially owned by the caller.
        let handle = unsafe { CreateMutexW(null(), 0, wide.as_ptr()) };
        if handle.is_null() {
            None
        } else {
            Some(Self { handle })
        }
    }

    /// Waits up to `timeout_ms` for the mutex. Returns the guard once the mutex is taken, and `None` on a timeout or
    /// a failed wait. A mutex whose previous owner ended without releasing it (WAIT_ABANDONED) counts as taken.
    pub fn lock(&self, timeout_ms: u32) -> Option<Guard<'_>> {
        // SAFETY: `handle` is a mutex handle that `self` owns and keeps open until it is dropped.
        let result = unsafe { WaitForSingleObject(self.handle, timeout_ms) };
        if result == WAIT_OBJECT_0 || result == WAIT_ABANDONED {
            Some(Guard { mutex: self })
        } else {
            None
        }
    }
}

impl Drop for HwMutex {
    fn drop(&mut self) {
        // SAFETY: `handle` came from OpenMutexW or CreateMutexW and is closed once, here.
        unsafe { CloseHandle(self.handle) };
    }
}

/// A taken mutex. Dropping the guard releases the mutex. The guard is not `Send`, because a mutex is released by
/// the thread that took it.
pub struct Guard<'a> {
    mutex: &'a HwMutex,
}

impl Drop for Guard<'_> {
    fn drop(&mut self) {
        // SAFETY: the thread that dropped this guard took the mutex in `HwMutex::lock`, and the handle stays open
        // while the borrow lasts.
        unsafe { ReleaseMutex(self.mutex.handle) };
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::mpsc;
    use std::thread;

    #[test]
    fn lock_times_out_while_another_thread_holds_the_mutex_and_succeeds_after_release() {
        // A Local name with this process ID is used, so that no shared mutex is touched by the test.
        let name = format!(r"Local\VitalisTest{}", std::process::id());
        let mutex = HwMutex::open(&name).expect("the test mutex can be created");

        let (held_tx, held_rx) = mpsc::channel::<()>();
        let (release_tx, release_rx) = mpsc::channel::<()>();
        let holder_name = name.clone();
        // The holder thread lives only in this test. It takes the mutex, reports it, and waits for the release.
        let holder = thread::spawn(move || {
            let own = HwMutex::open(&holder_name).expect("the holder opens the same mutex");
            let guard = own.lock(1_000).expect("the holder takes the free mutex");
            held_tx.send(()).ok();
            release_rx.recv().ok();
            drop(guard);
        });

        held_rx
            .recv()
            .expect("the holder reports the mutex as taken");
        assert!(
            mutex.lock(WAIT_MS).is_none(),
            "a mutex held elsewhere times out"
        );

        release_tx
            .send(())
            .expect("the holder is waiting for the release");
        holder.join().expect("the holder thread ends");
        assert!(mutex.lock(1_000).is_some(), "a released mutex is taken");
    }

    #[test]
    fn open_creates_the_mutex_and_a_second_open_returns_the_existing_one() {
        // A Local name with this process ID and a suffix, so that no shared mutex is touched by the test.
        let name = format!(r"Local\VitalisTest{}-open", std::process::id());
        // The first open creates the mutex. The second open finds it and opens it.
        let _created = HwMutex::open(&name).expect("the first open creates the mutex");
        let _opened = HwMutex::open(&name).expect("a second open returns the existing mutex");
    }
}
