//! Cumulative GPU time per process on Apple Silicon, for the process list (phase M1).
//!
//! Under the Apple GPU accelerator (`AGXAcceleratorG17X` and its siblings) the IORegistry holds one
//! `AGXDeviceUserClient` child for each client of the GPU. Each child has two properties:
//! `IOUserClientCreator`, a string such as `"pid 840, AccessibilityVis"`, and `AppUsage`, an array with
//! one dictionary per API in use, `{"API"="Metal","lastSubmittedTime"=n,"accumulatedGPUTime"=n}`. The
//! `accumulatedGPUTime` value is the cumulative GPU time in nanoseconds, the figure Activity Monitor
//! shows. A process may own several clients, so the time of a pid is the sum over all its clients and
//! all their `AppUsage` entries.
//!
//! This is a read of the IORegistry through the public IOKit calls (`IORegistryEntryGetChildIterator`
//! and `IORegistryEntryCreateCFProperty`), like the `PerformanceStatistics` read of `gpu.rs`. The class
//! names and property keys are not documented by Apple, so a missing or reshaped entry leaves the
//! process without a GPU share and nothing else changes. The reader exists only while the process
//! sampler runs, and it is dropped with it.

use std::collections::HashMap;

use libc::pid_t;

use super::gpu::{is_apple_gpu_class, ACCELERATOR_CLASS};
use super::ioreport::sys;

/// The registry plane that holds the accelerator's clients as children.
const SERVICE_PLANE: &std::ffi::CStr = c"IOService";
/// The property that names the process that opened the client.
const CREATOR_KEY: &str = "IOUserClientCreator";
/// The property with the per-API usage entries of a client.
const USAGE_KEY: &str = "AppUsage";
/// The key of the cumulative GPU time, in nanoseconds, inside an `AppUsage` entry.
const GPU_TIME_KEY: &str = "accumulatedGPUTime";

/// The three CFString keys of a client entry, built once.
struct Keys {
    creator: sys::Cf,
    usage: sys::Cf,
    gpu_time: sys::Cf,
}

impl Keys {
    fn new() -> Option<Keys> {
        Some(Keys {
            creator: sys::cf_string(CREATOR_KEY)?,
            usage: sys::cf_string(USAGE_KEY)?,
            gpu_time: sys::cf_string(GPU_TIME_KEY)?,
        })
    }
}

/// Reads the cumulative GPU time of every process from the Apple accelerator.
///
/// It keeps the accelerator handle and the property keys between calls so the lookups run once.
/// Dropping it, or [`GpuClients::release`], frees them.
#[derive(Default)]
pub(super) struct GpuClients {
    /// The Apple accelerator service and the keys, once found.
    found: Option<(sys::IoObject, Keys)>,
    /// True once the lookup ran, so a machine without an Apple GPU is not searched again on every call.
    searched: bool,
}

impl GpuClients {
    /// The cumulative GPU nanoseconds of each pid, or `None` when there is no Apple accelerator.
    pub(super) fn read(&mut self) -> Option<HashMap<u32, u64>> {
        if !self.searched {
            self.searched = true;
            self.found = find_apple_accelerator().zip(Keys::new());
        }
        let (accelerator, keys) = self.found.as_ref()?;
        let clients: Vec<(String, Vec<u64>)> = sys::children(accelerator, SERVICE_PLANE)
            .iter()
            .filter_map(|client| read_client(client, keys))
            .collect();
        Some(sum_per_pid(&clients))
    }

    /// True while the accelerator handle is held.
    #[cfg(test)]
    pub(super) fn accelerator_found(&self) -> bool {
        self.found.is_some()
    }

    /// Frees the accelerator handle. The next `read` looks it up again.
    pub(super) fn release(&mut self) {
        self.found = None;
        self.searched = false;
    }
}

/// The first accelerator whose class is an Apple GPU one.
fn find_apple_accelerator() -> Option<sys::IoObject> {
    sys::services_of_class(ACCELERATOR_CLASS)
        .into_iter()
        .find(|object| sys::class_name(object).is_some_and(|class| is_apple_gpu_class(&class)))
}

/// The creator text and the GPU times of one client entry. `None` when it has no GPU time to count
/// (no `AppUsage` entry with a time) or no creator string, which is the case for entries that are not
/// clients of a process. The usage is read first because most clients have none, and then the creator
/// text is not built.
fn read_client(client: &sys::IoObject, keys: &Keys) -> Option<(String, Vec<u64>)> {
    let usage = sys::property_with_key(client, &keys.usage)?;
    // SAFETY: `usage` is a valid CF object that outlives the borrowed items read from it, and each item
    // is converted to a plain number before `usage` is dropped. The helpers check the types.
    let times: Vec<u64> = unsafe {
        sys::array_items_checked(usage.as_ptr())
            .into_iter()
            .filter(|&entry| sys::is_dictionary(entry))
            .filter_map(|entry| {
                gpu_time(sys::f64_value(sys::dict_value_with_key(
                    entry,
                    &keys.gpu_time,
                )))
            })
            .collect()
    };
    if times.is_empty() {
        return None;
    }
    let creator = sys::property_with_key(client, &keys.creator)?;
    // SAFETY: `creator` is a valid CF object that lives past this call, and the text is copied out.
    let creator = unsafe { sys::string_value(creator.as_ptr()) }?;
    Some((creator, times))
}

// -------------------------------------------------------------------------------------------------
// Pure helpers. Each one is covered by a test in `tests`.
// -------------------------------------------------------------------------------------------------

/// The pid and the process name of an `IOUserClientCreator` value (`"pid 840, AccessibilityVis"`). The
/// name may hold commas and spaces. `None` when the text does not start with `pid `, when the pid is not
/// a positive number, or when the separator is missing.
fn parse_creator(creator: &str) -> Option<(pid_t, String)> {
    let rest = creator.strip_prefix("pid ")?;
    let (pid, name) = rest.split_once(',')?;
    let pid: pid_t = pid.trim().parse().ok().filter(|&pid| pid > 0)?;
    Some((pid, name.trim().to_owned()))
}

/// A GPU time in nanoseconds from a CFNumber read as `f64`. Negative, missing and non-finite values
/// give `None`; a value above the range saturates.
fn gpu_time(value: Option<f64>) -> Option<u64> {
    value
        .filter(|nanoseconds| nanoseconds.is_finite() && *nanoseconds >= 0.0)
        .map(|nanoseconds| nanoseconds as u64)
}

/// The GPU nanoseconds of each pid: the saturating sum over every client entry of that pid. An entry
/// whose creator text is not understood is ignored.
fn sum_per_pid(clients: &[(String, Vec<u64>)]) -> HashMap<u32, u64> {
    let mut totals: HashMap<u32, u64> = HashMap::new();
    for (creator, times) in clients {
        let Some((pid, _)) = parse_creator(creator) else {
            continue;
        };
        let Ok(pid) = u32::try_from(pid) else {
            continue;
        };
        let total = totals.entry(pid).or_insert(0);
        for &time in times {
            *total = total.saturating_add(time);
        }
    }
    totals
}

/// The GPU share of a process in percent of one GPU over the window: the growth of its cumulative
/// time divided by the elapsed time, clamped to 0..=100. `None` when the process has no earlier
/// reading, when its total went down (the pid was reused, or the client was closed and its time left
/// the sum), when no time passed, or when the process used no GPU time in the window.
pub(super) fn gpu_share(previous_ns: Option<u64>, current_ns: u64, elapsed_ns: u64) -> Option<f32> {
    let previous_ns = previous_ns?;
    if elapsed_ns == 0 || current_ns <= previous_ns {
        return None;
    }
    let used = current_ns - previous_ns;
    Some((used as f64 / elapsed_ns as f64 * 100.0).clamp(0.0, 100.0) as f32)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn client(creator: &str, times: &[u64]) -> (String, Vec<u64>) {
        (creator.to_owned(), times.to_vec())
    }

    // ---- creator text -----------------------------------------------------------------------

    #[test]
    fn creator_gives_the_pid_and_the_name() {
        assert_eq!(
            parse_creator("pid 840, AccessibilityVis"),
            Some((840, "AccessibilityVis".to_owned()))
        );
    }

    #[test]
    fn creator_name_may_hold_commas_and_spaces() {
        assert_eq!(
            parse_creator("pid 12, Foo, Bar Baz"),
            Some((12, "Foo, Bar Baz".to_owned()))
        );
    }

    #[test]
    fn creator_with_a_bad_pid_or_shape_is_rejected() {
        assert_eq!(parse_creator("pid abc, Foo"), None);
        assert_eq!(parse_creator("pid , Foo"), None);
        assert_eq!(parse_creator("pid -4, Foo"), None);
        assert_eq!(parse_creator("pid 0, kernel_task"), None);
        assert_eq!(parse_creator("pid 12"), None);
        assert_eq!(parse_creator("12, Foo"), None);
        assert_eq!(parse_creator(""), None);
        // A pid that does not fit the type is not a number of this platform.
        assert_eq!(parse_creator("pid 99999999999, Foo"), None);
    }

    // ---- values and sums --------------------------------------------------------------------

    #[test]
    fn gpu_time_ignores_negative_missing_and_non_finite_values() {
        assert_eq!(gpu_time(Some(195_781_166.0)), Some(195_781_166));
        assert_eq!(gpu_time(Some(0.0)), Some(0));
        assert_eq!(gpu_time(Some(-1.0)), None);
        assert_eq!(gpu_time(Some(f64::NAN)), None);
        assert_eq!(gpu_time(Some(f64::INFINITY)), None);
        assert_eq!(gpu_time(None), None);
    }

    #[test]
    fn sums_add_every_client_and_entry_of_a_pid() {
        let clients = vec![
            client("pid 479, WindowServer", &[100, 200, 0]),
            client("pid 479, WindowServer", &[]),
            client("pid 893, intelligenceflow", &[7]),
            client("pid 479, WindowServer", &[50]),
        ];
        let totals = sum_per_pid(&clients);
        assert_eq!(totals.len(), 2);
        assert_eq!(totals.get(&479), Some(&350));
        assert_eq!(totals.get(&893), Some(&7));
    }

    #[test]
    fn sums_saturate_and_skip_creators_that_do_not_parse() {
        let clients = vec![
            client("pid 5, A", &[u64::MAX, 10]),
            client("pid 5, A", &[1]),
            client("garbage", &[99]),
            client("pid x, B", &[99]),
        ];
        let totals = sum_per_pid(&clients);
        assert_eq!(totals.len(), 1);
        assert_eq!(totals.get(&5), Some(&u64::MAX));
    }

    #[test]
    fn a_client_without_times_still_lists_its_pid_with_zero() {
        let totals = sum_per_pid(&[client("pid 9, Idle", &[])]);
        assert_eq!(totals.get(&9), Some(&0));
    }

    // ---- share ------------------------------------------------------------------------------

    #[test]
    fn share_is_the_growth_over_the_window_in_percent() {
        // 250 ms of GPU time in a 1 s window is 25 %.
        let share = gpu_share(Some(1_000), 250_001_000, 1_000_000_000).unwrap();
        assert!((share - 25.0).abs() < 1e-3, "{share}");
    }

    #[test]
    fn share_is_clamped_to_one_hundred() {
        assert_eq!(
            gpu_share(Some(0), 5_000_000_000, 1_000_000_000),
            Some(100.0)
        );
    }

    #[test]
    fn share_has_no_value_for_a_gap_a_new_process_or_a_drop() {
        // No earlier reading: a new process, or the first call.
        assert_eq!(gpu_share(None, 500, 1_000_000_000), None);
        // The total went down: a reused pid, or a client closed.
        assert_eq!(gpu_share(Some(900), 100, 1_000_000_000), None);
        // No time passed.
        assert_eq!(gpu_share(Some(0), 500, 0), None);
        // No GPU time used: no share to show.
        assert_eq!(gpu_share(Some(500), 500, 1_000_000_000), None);
    }

    // ---- live -------------------------------------------------------------------------------

    /// Tolerates a machine without an Apple GPU (Intel, a virtual machine, CI).
    #[test]
    fn live_read_gives_pids_or_no_accelerator() {
        let mut clients = GpuClients::default();
        match clients.read() {
            None => assert!(!clients.accelerator_found()),
            Some(totals) => {
                assert!(clients.accelerator_found());
                assert!(totals.keys().all(|&pid| pid > 0));
                // A second read finds the accelerator again without a new lookup.
                assert!(clients.read().is_some());
            }
        }
        clients.release();
        assert!(!clients.accelerator_found() && !clients.searched);
    }
}
