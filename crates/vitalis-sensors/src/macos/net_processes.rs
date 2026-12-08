//! The per-process network list on macOS, from the private NetworkStatistics framework (ADR 0007).
//!
//! This file uses a private Apple interface under ADR 0007 and follows its fail-closed rule: when the
//! framework, a symbol or the manager is not available, the list is `Err(Reason::UnsupportedOs)`, the same
//! reason that ADR 0009 gives a Windows session that cannot run, so the core logs `net_processes_failed` once
//! and the shell hides the card. It never invents a value.
//!
//! What it reads is the byte counters that the kernel already keeps for every TCP and UDP socket
//! (the same data `nettop` prints without root). It makes no request of its own and sends nothing.
//!
//! # Call sequence
//!
//! The symbols are loaded with `dlopen` and `dlsym`, not linked, so the crate builds and starts on a
//! macOS that no longer has them. Seen on the development machine (Apple M5 Pro, macOS 27.2.1):
//!
//! 1. `dispatch_queue_create`: one serial queue owned by the sampler.
//! 2. `NStatManagerCreate(allocator, queue, block(source))`: the block runs on the queue once for every
//!    existing socket and then for each new one. It installs, on the source, `NStatSourceSetDescriptionBlock`
//!    (a dictionary with `processID`, `processName`, `rxBytes` and `txBytes`, among others) and
//!    `NStatSourceSetRemovedBlock`.
//! 3. `NStatManagerAddAllTCPWithFilter(manager, 0, 0)` and `NStatManagerAddAllUDPWithFilter(manager, 0, 0)`.
//! 4. Every tick: `NStatManagerQueryAllSourcesUpdate(manager, block())`. The description block of every
//!    source runs with fresh counters, then the completion block runs. [`NetProcessSampler::sample`] waits for
//!    the completion block with a bounded timeout, so the call is synchronous.
//! 5. Release: `NStatManagerDestroy(manager)` and `dispatch_release(queue)`.
//!
//! The callbacks are Objective-C blocks. The module builds them by hand (see [`block`]) as stack blocks with
//! copy and dispose helpers, which the framework copies to the heap when it keeps them.
//!
//! # Threads and cost
//!
//! The core starts no thread of its own. The serial queue is serviced by libdispatch's own worker threads,
//! and it exists only while the Network panel is open (the planner asks for `NET_PROCESSES` only then, and
//! [`NetProcessSampler::release`] frees everything on the first tick without it). Each tick takes about one
//! to five milliseconds of wall time while the queue runs the callbacks; the CPU cost per tick is recorded
//! in the ADR 0007 amendment. A tick that does not hear the completion within [`QUERY_TIMEOUT`] makes no
//! reading and keeps the history, and three such ticks in a row release the manager and report `UnsupportedOs`.
//!
//! # Rates
//!
//! A process has many sockets. Each source has its own cumulative counters, so the rate of a process is the
//! sum over its sources of the growth of each source between two ticks ([`Aggregator`]). A source that
//! closes keeps its last reading until the next tick, so its final growth is counted once. A counter that
//! went down means that the source is a new one that reused the identifier, and then its whole total counts.
//! A rate is never negative.

use std::collections::HashMap;
use std::ffi::{c_void, CStr};
use std::sync::{Arc, Condvar, Mutex, MutexGuard, OnceLock, PoisonError};
use std::time::Duration;

use super::ioreport::sys::{self, CFTypeRef, Cf};
use crate::{net_process_order, NetProcessRow, Reason, Sampled, MAX_PROCESS_ROWS};

const FRAMEWORK_PATH: &CStr =
    c"/System/Library/PrivateFrameworks/NetworkStatistics.framework/NetworkStatistics";

/// The longest wait for the completion of one query. A query takes one to five milliseconds on the
/// development machine, so this is a bound for a stalled framework, not a normal cost.
const QUERY_TIMEOUT: Duration = Duration::from_millis(50);

/// Consecutive ticks without a completion after which the manager is released and the list is unavailable.
const MAX_TIMEOUTS: u32 = 3;

/// The most closed sources kept between two ticks. A tick takes them all, so this only bounds a stall.
const DEPARTED_LIMIT: usize = 4096;

/// The keys of the description dictionary (the values of `kNStatSrcKeyPID` and the others).
const KEY_PID: &str = "processID";
const KEY_NAME: &str = "processName";
const KEY_RX: &str = "rxBytes";
const KEY_TX: &str = "txBytes";

// ---------------------------------------------------------------------------------------------
// Aggregation: pure, tested with injected readings.
// ---------------------------------------------------------------------------------------------

/// The cumulative counters of one source at one tick.
#[derive(Debug, Clone, PartialEq, Eq)]
pub(crate) struct SourceReading {
    /// An identifier that is unique among the live sources. It may be reused after the source closes.
    pub id: u64,
    pub pid: u32,
    /// The process name the framework reports. Empty when it reports none.
    pub name: String,
    /// Bytes received since the source opened.
    pub rx: u64,
    /// Bytes sent since the source opened.
    pub tx: u64,
}

/// The counters of the previous tick.
struct Baseline {
    at_ms: u64,
    totals: HashMap<u64, (u64, u64)>,
}

/// Turns the cumulative counters of the sources into the rates of the processes.
pub(crate) struct Aggregator {
    baseline: Option<Baseline>,
    /// Most rows one update returns, between 1 and [`MAX_PROCESS_ROWS`]. It is the `process_rows` setting.
    row_limit: usize,
}

impl Default for Aggregator {
    /// No baseline, and the largest row limit until the setting says otherwise.
    fn default() -> Self {
        Aggregator {
            baseline: None,
            row_limit: MAX_PROCESS_ROWS,
        }
    }
}

impl Aggregator {
    /// Sets the most rows one update returns. The value is kept between 1 and [`MAX_PROCESS_ROWS`].
    pub(crate) fn set_row_limit(&mut self, rows: usize) {
        self.row_limit = rows.clamp(1, MAX_PROCESS_ROWS);
    }

    /// Forgets the previous tick, so that the next call only takes a baseline.
    pub(crate) fn reset(&mut self) {
        self.baseline = None;
    }

    /// True once a tick took the baseline.
    #[cfg(test)]
    pub(crate) fn has_baseline(&self) -> bool {
        self.baseline.is_some()
    }

    /// The rows of the list for `readings` at `now_ms`, ranked and capped. The first call after `new` or
    /// [`Aggregator::reset`] returns no rows. A source that the previous tick did not list adds no growth in the
    /// tick it first appears, because its counter may hold traffic from before it was described.
    pub(crate) fn update(&mut self, now_ms: u64, readings: &[SourceReading]) -> Vec<NetProcessRow> {
        let totals: HashMap<u64, (u64, u64)> = readings
            .iter()
            .map(|reading| (reading.id, (reading.rx, reading.tx)))
            .collect();
        let rows = match &self.baseline {
            None => Vec::new(),
            Some(before) => {
                let seconds = now_ms.saturating_sub(before.at_ms).max(1) as f64 / 1000.0;
                rows_between(&before.totals, readings, seconds, self.row_limit)
            }
        };
        self.baseline = Some(Baseline {
            at_ms: now_ms,
            totals,
        });
        rows
    }
}

/// The growth of one counter since the previous tick. A source that the previous tick did not list (`None`) adds
/// nothing: it was described after the baseline, so its counter may already hold earlier traffic. A counter that
/// went down belongs to a reused id, a new source, so its whole value counts.
fn growth(now: u64, before: Option<u64>) -> u64 {
    match before {
        Some(before) if now >= before => now - before,
        Some(_) => now,
        None => 0,
    }
}

/// The ranked rows of the growth of `readings` since `before`, over `seconds`.
fn rows_between(
    before: &HashMap<u64, (u64, u64)>,
    readings: &[SourceReading],
    seconds: f64,
    limit: usize,
) -> Vec<NetProcessRow> {
    struct Sum {
        name: String,
        down: u64,
        up: u64,
    }
    let mut by_pid: HashMap<u32, Sum> = HashMap::new();
    for reading in readings {
        let previous = before.get(&reading.id).copied();
        let down = growth(reading.rx, previous.map(|counters| counters.0));
        let up = growth(reading.tx, previous.map(|counters| counters.1));
        let sum = by_pid.entry(reading.pid).or_insert_with(|| Sum {
            name: String::new(),
            down: 0,
            up: 0,
        });
        if sum.name.is_empty() {
            sum.name.clone_from(&reading.name);
        }
        sum.down = sum.down.saturating_add(down);
        sum.up = sum.up.saturating_add(up);
    }
    let rows = by_pid
        .into_iter()
        .filter(|(_, sum)| sum.down > 0 || sum.up > 0)
        .map(|(pid, sum)| NetProcessRow {
            pid,
            name: sum.name,
            down_bytes_per_s: sum.down as f64 / seconds,
            up_bytes_per_s: sum.up as f64 / seconds,
        })
        .collect();
    ranked(rows, limit)
}

/// The rows with traffic, in the order of [`net_process_order`], at most `limit`. Above the limit the best rows
/// are picked with a partial selection, so the rows below it are not sorted.
fn ranked(mut rows: Vec<NetProcessRow>, limit: usize) -> Vec<NetProcessRow> {
    let limit = limit.max(1);
    rows.retain(|row| {
        let total = row.total_bytes_per_s();
        total.is_finite() && total > 0.0
    });
    if rows.len() > limit {
        rows.select_nth_unstable_by(limit - 1, net_process_order);
        rows.truncate(limit);
    }
    rows.sort_by(net_process_order);
    rows
}

// ---------------------------------------------------------------------------------------------
// Objective-C blocks, by hand. No crate is used for them.
// ---------------------------------------------------------------------------------------------

mod block {
    //! A stack block with copy and dispose helpers, as clang emits for a block that captures a value.
    //!
    //! The framework keeps a callback with `Block_copy`. The runtime then copies the whole block to the heap
    //! (`size` bytes) and calls the copy helper, which clones the captured closure into the copy. The dispose
    //! helper drops that clone when the framework releases the copy. The stack block stays owned by Rust and
    //! is dropped as a normal value, so the closure must be `Clone`.

    use std::ffi::{c_int, c_ulong, c_void};
    use std::panic::{catch_unwind, AssertUnwindSafe};

    extern "C" {
        static _NSConcreteStackBlock: [*const c_void; 32];
    }

    /// `BLOCK_HAS_COPY_DISPOSE`.
    const HAS_COPY_DISPOSE: c_int = 1 << 25;

    #[repr(C)]
    struct Descriptor {
        reserved: c_ulong,
        size: c_ulong,
        copy: unsafe extern "C" fn(*mut c_void, *const c_void),
        dispose: unsafe extern "C" fn(*mut c_void),
    }

    /// The layout of a block literal with one captured closure.
    #[repr(C)]
    pub(super) struct Block<F> {
        isa: *const c_void,
        flags: c_int,
        reserved: c_int,
        invoke: *const c_void,
        descriptor: *const Descriptor,
        closure: F,
    }

    impl<F: Clone + 'static> Block<F> {
        const DESCRIPTOR: Descriptor = Descriptor {
            reserved: 0,
            size: std::mem::size_of::<Block<F>>() as c_ulong,
            copy: copy_helper::<F>,
            dispose: dispose_helper::<F>,
        };

        fn new(invoke: *const c_void, closure: F) -> Block<F> {
            Block {
                // Only the address of the runtime's class object is taken, not its value.
                isa: std::ptr::addr_of!(_NSConcreteStackBlock).cast(),
                flags: HAS_COPY_DISPOSE,
                reserved: 0,
                invoke,
                descriptor: &Self::DESCRIPTOR,
                closure,
            }
        }

        /// The pointer to pass where a block is expected. It is valid while `self` is alive and not moved.
        pub(super) fn as_ptr(&self) -> *const c_void {
            std::ptr::from_ref(self).cast()
        }
    }

    /// Clones the closure of `src` into `dst`, which the runtime made with a byte copy of `src`.
    ///
    /// # Safety
    /// Called by the block runtime with two blocks of type `Block<F>`.
    unsafe extern "C" fn copy_helper<F: Clone>(dst: *mut c_void, src: *const c_void) {
        let dst = dst.cast::<Block<F>>();
        let src = src.cast::<Block<F>>();
        // The bytes of `dst.closure` are a bitwise copy of the source's, not an owned value, so they are
        // overwritten without a drop.
        std::ptr::write(
            std::ptr::addr_of_mut!((*dst).closure),
            (*src).closure.clone(),
        );
    }

    /// Drops the closure of a heap copy.
    ///
    /// # Safety
    /// Called by the block runtime with a block of type `Block<F>` made by [`copy_helper`].
    unsafe extern "C" fn dispose_helper<F>(block: *mut c_void) {
        let block = block.cast::<Block<F>>();
        std::ptr::drop_in_place(std::ptr::addr_of_mut!((*block).closure));
    }

    unsafe extern "C" fn invoke0<F: Fn()>(block: *mut Block<F>) {
        // A panic must not unwind into the framework.
        let _ = catch_unwind(AssertUnwindSafe(|| ((*block).closure)()));
    }

    unsafe extern "C" fn invoke1<F: Fn(*const c_void)>(
        block: *mut Block<F>,
        argument: *const c_void,
    ) {
        let _ = catch_unwind(AssertUnwindSafe(|| ((*block).closure)(argument)));
    }

    /// A block that takes no argument.
    pub(super) fn block0<F: Fn() + Clone + 'static>(closure: F) -> Block<F> {
        let invoke: unsafe extern "C" fn(*mut Block<F>) = invoke0::<F>;
        Block::new(invoke as *const c_void, closure)
    }

    /// A block that takes one pointer argument.
    pub(super) fn block1<F: Fn(*const c_void) + Clone + 'static>(closure: F) -> Block<F> {
        let invoke: unsafe extern "C" fn(*mut Block<F>, *const c_void) = invoke1::<F>;
        Block::new(invoke as *const c_void, closure)
    }

    #[cfg(test)]
    pub(super) mod abi {
        //! The runtime's own copy and release, to check the layout above without the framework.
        use std::ffi::c_void;

        extern "C" {
            pub(in super::super) fn _Block_copy(block: *const c_void) -> *mut c_void;
            pub(in super::super) fn _Block_release(block: *const c_void);
        }

        /// The invoke function of a block, as the caller of a block reads it.
        ///
        /// # Safety
        /// `block` must be a valid block.
        pub(in super::super) unsafe fn invoke_of(block: *const c_void) -> *const c_void {
            // The invoke pointer is the fourth field: isa (8 bytes), flags and reserved (4 each).
            *block.cast::<u8>().add(16).cast::<*const c_void>()
        }
    }
}

use self::block::{block0, block1};

// ---------------------------------------------------------------------------------------------
// The private framework.
// ---------------------------------------------------------------------------------------------

type ManagerCreate = unsafe extern "C" fn(CFTypeRef, *mut c_void, *const c_void) -> *mut c_void;
type ManagerAdd = unsafe extern "C" fn(*mut c_void, i32, i32) -> i32;
type ManagerQuery = unsafe extern "C" fn(*mut c_void, *const c_void) -> i32;
type ManagerDestroy = unsafe extern "C" fn(*mut c_void);
type SourceSetBlock = unsafe extern "C" fn(*const c_void, *const c_void);

/// The private functions this module uses, resolved once.
struct Api {
    create: ManagerCreate,
    add_tcp: ManagerAdd,
    add_udp: ManagerAdd,
    query_update: ManagerQuery,
    destroy: ManagerDestroy,
    set_description: SourceSetBlock,
    set_removed: SourceSetBlock,
}

impl Api {
    /// Loads every symbol. `None` when the framework or any one symbol is missing.
    fn load() -> Option<Api> {
        let library = sys::open_library(FRAMEWORK_PATH)?;
        // SAFETY: each type alias above matches the signature of the symbol it is loaded for, as found
        // for ADR 0007 with a test program on the development machine. The blocks are the framework's
        // callbacks, passed as pointers.
        unsafe {
            Some(Api {
                create: sys::symbol(library, c"NStatManagerCreate")?,
                add_tcp: sys::symbol(library, c"NStatManagerAddAllTCPWithFilter")?,
                add_udp: sys::symbol(library, c"NStatManagerAddAllUDPWithFilter")?,
                query_update: sys::symbol(library, c"NStatManagerQueryAllSourcesUpdate")?,
                destroy: sys::symbol(library, c"NStatManagerDestroy")?,
                set_description: sys::symbol(library, c"NStatSourceSetDescriptionBlock")?,
                set_removed: sys::symbol(library, c"NStatSourceSetRemovedBlock")?,
            })
        }
    }
}

/// The resolved API, or `None` when this macOS does not provide it. Resolved once per process.
fn api() -> Option<&'static Api> {
    static API: OnceLock<Option<Api>> = OnceLock::new();
    API.get_or_init(Api::load).as_ref()
}

extern "C" {
    fn dispatch_queue_create(label: *const std::ffi::c_char, attr: *const c_void) -> *mut c_void;
    fn dispatch_release(object: *mut c_void);
}

// ---------------------------------------------------------------------------------------------
// The state the callbacks write and the tick reads.
// ---------------------------------------------------------------------------------------------

/// What the callbacks know about one source.
#[derive(Default)]
struct Entry {
    pid: u32,
    name: String,
    rx: u64,
    tx: u64,
    /// True once a description arrived, so that the counters are real.
    described: bool,
}

struct Keys {
    pid: Cf,
    name: Cf,
    rx: Cf,
    tx: Cf,
}

struct State {
    /// False once the session is released: a callback that still runs then does nothing.
    open: bool,
    next_id: u64,
    live: HashMap<u64, Entry>,
    /// Sources that closed since the last tick, with their last reading.
    departed: Vec<(u64, Entry)>,
    /// The number of queries started and the highest one whose completion block ran.
    started: u64,
    completed: u64,
    keys: Keys,
}

struct Shared {
    state: Mutex<State>,
    changed: Condvar,
}

impl Shared {
    fn lock(&self) -> MutexGuard<'_, State> {
        self.state.lock().unwrap_or_else(PoisonError::into_inner)
    }
}

/// A number of a description dictionary as unsigned. `None` when it is missing or negative.
///
/// # Safety
/// `dict` must be a valid CFDictionary and `key` a valid CFString.
unsafe fn number(dict: CFTypeRef, key: &Cf) -> Option<u64> {
    let value = sys::f64_value(sys::dict_value_with_key(dict, key))?;
    (value >= 0.0).then_some(value as u64)
}

/// Stores the description of source `id`.
fn describe(shared: &Shared, id: u64, dict: CFTypeRef) {
    if dict.is_null() {
        return;
    }
    let mut state = shared.lock();
    if !state.open {
        return;
    }
    let State { live, keys, .. } = &mut *state;
    let Some(entry) = live.get_mut(&id) else {
        return;
    };
    // SAFETY: the framework passes a valid CFDictionary for the call, and the keys are CFStrings.
    unsafe {
        let (Some(rx), Some(tx)) = (number(dict, &keys.rx), number(dict, &keys.tx)) else {
            return;
        };
        entry.rx = rx;
        entry.tx = tx;
        entry.pid = number(dict, &keys.pid).map_or(0, |pid| u32::try_from(pid).unwrap_or(0));
        if entry.name.is_empty() {
            entry.name =
                sys::string_value(sys::dict_value_with_key(dict, &keys.name)).unwrap_or_default();
        }
    }
    entry.described = true;
}

/// Moves source `id` to the departed list, so that its last growth counts once.
fn remove(shared: &Shared, id: u64) {
    let mut state = shared.lock();
    if let Some(entry) = state.live.remove(&id) {
        if entry.described && state.departed.len() < DEPARTED_LIMIT {
            state.departed.push((id, entry));
        }
    }
}

/// A new source: records it and installs its blocks.
fn add_source(api: &'static Api, shared: &Arc<Shared>, source: *const c_void) {
    if source.is_null() {
        return;
    }
    let id = {
        let mut state = shared.lock();
        if !state.open {
            return;
        }
        let id = state.next_id;
        state.next_id += 1;
        state.live.insert(id, Entry::default());
        id
    };
    let for_description = Arc::clone(shared);
    let description = block1(move |dict: *const c_void| describe(&for_description, id, dict));
    let for_removed = Arc::clone(shared);
    let removed = block0(move || remove(&for_removed, id));
    // SAFETY: `source` is the source the framework passed to the manager block, valid for this call.
    // The blocks are stack blocks with copy helpers, and the framework copies them to keep them. The
    // stack copies live until the end of this function.
    unsafe {
        (api.set_description)(source, description.as_ptr());
        (api.set_removed)(source, removed.as_ptr());
    }
}

// ---------------------------------------------------------------------------------------------
// The session: one manager and its queue, open only while the panel asks.
// ---------------------------------------------------------------------------------------------

struct Session {
    api: &'static Api,
    shared: Arc<Shared>,
    manager: *mut c_void,
    queue: *mut c_void,
}

// SAFETY: the raw pointers are the manager and the queue. The manager is called only from the thread that
// owns the sampler (one thread per core handle, AGENTS.md), and the framework runs its callbacks on the
// queue, which only touches the `Arc<Shared>` behind its mutex.
unsafe impl Send for Session {}

impl Session {
    /// Opens the manager and subscribes to every TCP and UDP source. `None` when the framework, a symbol or
    /// the manager is not available.
    fn open() -> Option<Session> {
        let api = api()?;
        let keys = Keys {
            pid: sys::cf_string(KEY_PID)?,
            name: sys::cf_string(KEY_NAME)?,
            rx: sys::cf_string(KEY_RX)?,
            tx: sys::cf_string(KEY_TX)?,
        };
        let shared = Arc::new(Shared {
            state: Mutex::new(State {
                open: true,
                next_id: 1,
                live: HashMap::new(),
                departed: Vec::new(),
                started: 0,
                completed: 0,
                keys,
            }),
            changed: Condvar::new(),
        });
        // SAFETY: a serial queue (null attributes) with a static label.
        let queue =
            unsafe { dispatch_queue_create(c"vitalis.netprocesses".as_ptr(), std::ptr::null()) };
        if queue.is_null() {
            return None;
        }
        let for_manager = Arc::clone(&shared);
        let on_source = block1(move |source: *const c_void| add_source(api, &for_manager, source));
        // SAFETY: `queue` is a valid dispatch queue, the allocator is the default one (null), and the block
        // is a stack block with copy helpers that the framework copies and keeps.
        let manager = unsafe { (api.create)(std::ptr::null(), queue, on_source.as_ptr()) };
        if manager.is_null() {
            // SAFETY: the queue was created above and nothing else holds it.
            unsafe { dispatch_release(queue) };
            return None;
        }
        // SAFETY: `manager` is the live manager made above. The filter arguments are the "no filter" values.
        // The result codes are not used: a subscription that failed delivers no source, and the list is empty.
        unsafe {
            (api.add_tcp)(manager, 0, 0);
            (api.add_udp)(manager, 0, 0);
        }
        Some(Session {
            api,
            shared,
            manager,
            queue,
        })
    }

    /// Asks every source for fresh counters and waits for the completion, at most [`QUERY_TIMEOUT`].
    /// True when the completion arrived.
    fn refresh(&self) -> bool {
        let generation = {
            let mut state = self.shared.lock();
            state.started += 1;
            state.started
        };
        let for_completion = Arc::clone(&self.shared);
        let done = block0(move || {
            let mut state = for_completion.lock();
            state.completed = state.completed.max(generation);
            for_completion.changed.notify_all();
        });
        // SAFETY: `manager` is live while `self` is. The completion block is a stack block that the
        // framework copies when it keeps it.
        unsafe { (self.api.query_update)(self.manager, done.as_ptr()) };
        let state = self.shared.lock();
        let (_state, wait) = self
            .shared
            .changed
            .wait_timeout_while(state, QUERY_TIMEOUT, |state| state.completed < generation)
            .unwrap_or_else(PoisonError::into_inner);
        !wait.timed_out()
    }

    /// The readings of every live source and of the sources that closed since the last call.
    fn take_readings(&self) -> Vec<SourceReading> {
        let mut state = self.shared.lock();
        let departed = std::mem::take(&mut state.departed);
        state
            .live
            .iter()
            .filter(|(_, entry)| entry.described)
            .map(|(&id, entry)| (id, entry))
            .chain(departed.iter().map(|(id, entry)| (*id, entry)))
            .map(|(id, entry)| SourceReading {
                id,
                pid: entry.pid,
                name: entry.name.clone(),
                rx: entry.rx,
                tx: entry.tx,
            })
            .collect()
    }
}

impl Drop for Session {
    fn drop(&mut self) {
        {
            let mut state = self.shared.lock();
            state.open = false;
            state.live.clear();
            state.departed.clear();
        }
        // SAFETY: the manager and the queue were made by `open` and are released once, here. The framework
        // keeps its own reference to the queue until the manager is gone. A callback that is already queued
        // finds `open` false and does nothing.
        unsafe {
            (self.api.destroy)(self.manager);
            dispatch_release(self.queue);
        }
    }
}

// ---------------------------------------------------------------------------------------------
// The sampler.
// ---------------------------------------------------------------------------------------------

/// The per-process network list. Create it idle: nothing is opened until the first [`sample`].
///
/// [`sample`]: NetProcessSampler::sample
#[derive(Default)]
pub struct NetProcessSampler {
    session: Option<Session>,
    aggregator: Aggregator,
    /// True after an open that failed. It stays until [`NetProcessSampler::release`], so a panel that is open
    /// does not retry on every tick.
    unavailable: bool,
    timeouts: u32,
}

impl NetProcessSampler {
    /// Creates a sampler that holds nothing.
    pub fn new() -> NetProcessSampler {
        NetProcessSampler::default()
    }

    /// Sets how many rows the list keeps, between 1 and [`MAX_PROCESS_ROWS`]. It survives [`NetProcessSampler::release`].
    pub fn set_rows(&mut self, rows: usize) {
        self.aggregator.set_row_limit(rows);
    }

    /// How many rows the list keeps. For the tests of the parent module.
    #[cfg(test)]
    pub(super) fn row_limit(&self) -> usize {
        self.aggregator.row_limit
    }

    /// True while the manager and its queue exist.
    pub fn is_open(&self) -> bool {
        self.session.is_some()
    }

    /// The list at `now_mono_ms` (the shell's monotonic clock). The first call after `new` or `release` opens
    /// the manager and returns an empty list (a gap), because nothing is yet to compare with.
    ///
    /// `Err(UnsupportedOs)` when the private framework, a symbol or the manager is not available, or when the
    /// framework stopped answering.
    pub fn sample(&mut self, now_mono_ms: u64) -> Sampled<Vec<NetProcessRow>> {
        if self.unavailable {
            return Err(Reason::UnsupportedOs);
        }
        if self.session.is_none() {
            match Session::open() {
                Some(session) => self.session = Some(session),
                None => {
                    self.unavailable = true;
                    return Err(Reason::UnsupportedOs);
                }
            }
        }
        let Some(session) = self.session.as_ref() else {
            return Err(Reason::UnsupportedOs);
        };
        if !session.refresh() {
            self.timeouts += 1;
            if self.timeouts >= MAX_TIMEOUTS {
                self.release();
                self.unavailable = true;
                return Err(Reason::UnsupportedOs);
            }
            // No reading this tick: the history stays, and the next tick spans the two intervals.
            return Ok(Vec::new());
        }
        self.timeouts = 0;
        let readings = session.take_readings();
        let mut rows = self.aggregator.update(now_mono_ms, &readings);
        for row in &mut rows {
            if row.name.is_empty() {
                row.name = process_name(row.pid);
            }
        }
        Ok(rows)
    }

    /// Frees the manager, its queue and the history, and clears a failed open so that the next
    /// [`NetProcessSampler::sample`] tries again. Safe to call when nothing is open.
    pub fn release(&mut self) {
        self.session = None;
        self.aggregator.reset();
        self.unavailable = false;
        self.timeouts = 0;
    }
}

/// The name of a process from `proc_name`, else the pid as text.
fn process_name(pid: u32) -> String {
    let mut name = [0u8; 64];
    // SAFETY: the buffer is 64 bytes and its length is passed.
    let length = unsafe {
        libc::proc_name(
            pid as libc::pid_t,
            name.as_mut_ptr().cast(),
            name.len() as u32,
        )
    };
    match usize::try_from(length) {
        Ok(length) if length > 0 && length <= name.len() => {
            String::from_utf8_lossy(&name[..length]).into_owned()
        }
        _ => pid.to_string(),
    }
}

#[cfg(test)]
mod tests {
    use super::block::abi::{_Block_copy, _Block_release, invoke_of};
    use super::*;
    use std::sync::atomic::{AtomicUsize, Ordering};

    fn reading(id: u64, pid: u32, name: &str, rx: u64, tx: u64) -> SourceReading {
        SourceReading {
            id,
            pid,
            name: name.to_owned(),
            rx,
            tx,
        }
    }

    #[test]
    fn the_first_call_takes_the_baseline_and_lists_nothing() {
        let mut aggregator = Aggregator::default();
        assert!(!aggregator.has_baseline());
        let rows = aggregator.update(1_000, &[reading(1, 10, "curl", 5_000, 100)]);
        assert!(rows.is_empty());
        assert!(aggregator.has_baseline());
    }

    #[test]
    fn the_rate_is_the_growth_over_the_elapsed_time() {
        let mut aggregator = Aggregator::default();
        aggregator.update(1_000, &[reading(1, 10, "curl", 5_000, 100)]);
        let rows = aggregator.update(3_000, &[reading(1, 10, "curl", 9_000, 300)]);
        assert_eq!(rows.len(), 1);
        assert_eq!(rows[0].pid, 10);
        assert_eq!(rows[0].name, "curl");
        assert_eq!(rows[0].down_bytes_per_s, 2_000.0);
        assert_eq!(rows[0].up_bytes_per_s, 100.0);
    }

    #[test]
    fn the_sockets_of_a_process_are_summed() {
        let mut aggregator = Aggregator::default();
        aggregator.update(
            0,
            &[
                reading(1, 10, "browser", 1_000, 0),
                reading(2, 10, "browser", 0, 500),
                reading(3, 20, "mail", 0, 0),
            ],
        );
        let rows = aggregator.update(
            1_000,
            &[
                reading(1, 10, "browser", 3_000, 0),
                reading(2, 10, "browser", 0, 1_500),
                reading(3, 20, "mail", 0, 0),
            ],
        );
        assert_eq!(rows.len(), 1, "a process with no growth is left out");
        assert_eq!(rows[0].down_bytes_per_s, 2_000.0);
        assert_eq!(rows[0].up_bytes_per_s, 1_000.0);
    }

    /// A source first described after the baseline tick adds no growth in that tick, however large its counter,
    /// and its growth counts from the next tick on.
    #[test]
    fn a_source_first_described_after_the_baseline_counts_from_the_next_tick() {
        let mut aggregator = Aggregator::default();
        aggregator.update(0, &[reading(1, 10, "a", 100, 0)]);
        let rows = aggregator.update(
            1_000,
            &[
                reading(1, 10, "a", 100, 0),
                reading(2, 20, "b", 50_000_000, 0),
            ],
        );
        assert!(
            rows.is_empty(),
            "the 50 MB already counted before the baseline is not a rate: {rows:?}"
        );
        let rows = aggregator.update(
            2_000,
            &[
                reading(1, 10, "a", 100, 0),
                reading(2, 20, "b", 50_001_000, 0),
            ],
        );
        assert_eq!(rows.len(), 1);
        assert_eq!(rows[0].pid, 20);
        assert_eq!(rows[0].down_bytes_per_s, 1_000.0);
    }

    #[test]
    fn a_source_that_disappears_never_makes_the_rate_negative() {
        let mut aggregator = Aggregator::default();
        aggregator.update(
            0,
            &[reading(1, 10, "a", 9_000, 0), reading(2, 10, "a", 1_000, 0)],
        );
        // Source 1 is gone, source 2 grew by 500: the process total fell, but the rate is the growth.
        let rows = aggregator.update(1_000, &[reading(2, 10, "a", 1_500, 0)]);
        assert_eq!(rows[0].down_bytes_per_s, 500.0);
        // Nothing else is left to compare with, so the next tick is the growth of source 2 alone.
        let rows = aggregator.update(2_000, &[reading(2, 10, "a", 1_500, 0)]);
        assert!(rows.is_empty());
    }

    #[test]
    fn a_closed_source_counts_its_last_growth_once() {
        let mut aggregator = Aggregator::default();
        aggregator.update(0, &[reading(1, 10, "a", 1_000, 0)]);
        // The source closed after it grew; the sampler passes its last reading once.
        let rows = aggregator.update(1_000, &[reading(1, 10, "a", 4_000, 0)]);
        assert_eq!(rows[0].down_bytes_per_s, 3_000.0);
        let rows = aggregator.update(2_000, &[]);
        assert!(rows.is_empty(), "the next tick does not see it again");
    }

    #[test]
    fn a_reused_source_id_with_a_lower_counter_counts_as_new() {
        let mut aggregator = Aggregator::default();
        aggregator.update(0, &[reading(7, 10, "old", 50_000, 9_000)]);
        let rows = aggregator.update(1_000, &[reading(7, 30, "new", 400, 20)]);
        assert_eq!(rows.len(), 1);
        assert_eq!(rows[0].pid, 30);
        assert_eq!(rows[0].down_bytes_per_s, 400.0);
        assert_eq!(rows[0].up_bytes_per_s, 20.0);
    }

    #[test]
    fn one_counter_going_down_does_not_cancel_the_other() {
        let mut aggregator = Aggregator::default();
        aggregator.update(0, &[reading(1, 10, "a", 5_000, 100)]);
        let rows = aggregator.update(1_000, &[reading(1, 10, "a", 10, 600)]);
        assert_eq!(rows[0].down_bytes_per_s, 10.0);
        assert_eq!(rows[0].up_bytes_per_s, 500.0);
    }

    /// Twelve processes whose download grows by a different amount each: the busiest is pid 111.
    fn twelve_busy_processes() -> (Vec<SourceReading>, Vec<SourceReading>) {
        let before: Vec<SourceReading> = (0..12)
            .map(|index| reading(index, 100 + index as u32, "p", 0, 0))
            .collect();
        let after: Vec<SourceReading> = (0..12)
            .map(|index| reading(index, 100 + index as u32, "p", (index + 1) * 1_000, 0))
            .collect();
        (before, after)
    }

    #[test]
    fn rows_are_ranked_and_capped_at_the_row_limit() {
        let mut aggregator = Aggregator::default();
        aggregator.set_row_limit(8);
        let (before, after) = twelve_busy_processes();
        aggregator.update(0, &before);
        let rows = aggregator.update(1_000, &after);
        assert_eq!(rows.len(), 8);
        assert_eq!(rows[0].pid, 111, "the busiest first");
        assert!(rows
            .windows(2)
            .all(|pair| pair[0].total_bytes_per_s() >= pair[1].total_bytes_per_s()));
    }

    #[test]
    fn the_row_limit_follows_the_setting_up_to_the_maximum() {
        let mut aggregator = Aggregator::default();
        let (before, after) = twelve_busy_processes();
        aggregator.set_row_limit(10);
        aggregator.update(0, &before);
        assert_eq!(aggregator.update(1_000, &after).len(), 10);
        aggregator.set_row_limit(500);
        assert_eq!(
            aggregator.update(2_000, &after).len(),
            0,
            "the same counters again give no growth"
        );
        aggregator.set_row_limit(0);
        assert_eq!(aggregator.row_limit, 1);
    }

    #[test]
    fn rows_are_ranked_and_listed_up_to_the_default_limit() {
        let mut aggregator = Aggregator::default();
        let (before, after) = twelve_busy_processes();
        aggregator.update(0, &before);
        let rows = aggregator.update(1_000, &after);
        assert_eq!(rows.len(), 12);
        assert_eq!(rows[0].pid, 111, "the busiest first");
        assert!(rows
            .windows(2)
            .all(|pair| pair[0].total_bytes_per_s() >= pair[1].total_bytes_per_s()));
    }

    #[test]
    fn a_time_that_did_not_advance_does_not_divide_by_zero() {
        let mut aggregator = Aggregator::default();
        aggregator.update(5_000, &[reading(1, 10, "a", 0, 0)]);
        let rows = aggregator.update(5_000, &[reading(1, 10, "a", 10, 0)]);
        assert!(rows[0].down_bytes_per_s.is_finite());
        assert!(rows[0].down_bytes_per_s > 0.0);
    }

    #[test]
    fn reset_forgets_the_baseline() {
        let mut aggregator = Aggregator::default();
        aggregator.update(0, &[reading(1, 10, "a", 1, 0)]);
        aggregator.reset();
        assert!(!aggregator.has_baseline());
        assert!(aggregator
            .update(1_000, &[reading(1, 10, "a", 999, 0)])
            .is_empty());
    }

    /// The block layout matches the runtime: a copy keeps the closure alive, calls it through the invoke
    /// pointer, and the dispose helper drops the clone when the copy is released.
    #[test]
    fn a_hand_built_block_survives_the_runtime_copy_and_release() {
        let counter = Arc::new(AtomicUsize::new(0));
        let captured = Arc::clone(&counter);
        let stack = block1(move |argument: *const c_void| {
            captured.fetch_add(argument as usize, Ordering::SeqCst);
        });
        assert_eq!(Arc::strong_count(&counter), 2);

        // SAFETY: `stack` is a valid block with copy and dispose helpers.
        let heap = unsafe { _Block_copy(stack.as_ptr()) };
        assert!(!heap.is_null());
        assert_eq!(
            Arc::strong_count(&counter),
            3,
            "the copy helper cloned the closure"
        );

        // SAFETY: `heap` is a block whose invoke takes the block and one pointer.
        unsafe {
            let invoke: unsafe extern "C" fn(*const c_void, *const c_void) =
                std::mem::transmute(invoke_of(heap));
            invoke(heap, 5usize as *const c_void);
            invoke(heap, 2usize as *const c_void);
        }
        assert_eq!(counter.load(Ordering::SeqCst), 7);

        // SAFETY: `heap` came from `_Block_copy` and is released once.
        unsafe { _Block_release(heap) };
        assert_eq!(
            Arc::strong_count(&counter),
            2,
            "the dispose helper dropped the clone"
        );
        drop(stack);
        assert_eq!(Arc::strong_count(&counter), 1);
    }

    #[test]
    fn a_block_without_an_argument_is_called() {
        let counter = Arc::new(AtomicUsize::new(0));
        let captured = Arc::clone(&counter);
        let stack = block0(move || {
            captured.fetch_add(1, Ordering::SeqCst);
        });
        // SAFETY: as above, with a block that takes no argument.
        unsafe {
            let heap = _Block_copy(stack.as_ptr());
            let invoke: unsafe extern "C" fn(*const c_void) = std::mem::transmute(invoke_of(heap));
            invoke(heap);
            _Block_release(heap);
        }
        assert_eq!(counter.load(Ordering::SeqCst), 1);
    }

    /// An idle sampler holds nothing, and `release` on it is harmless.
    #[test]
    fn an_idle_sampler_opens_nothing() {
        let mut sampler = NetProcessSampler::new();
        assert!(!sampler.is_open());
        sampler.release();
        assert!(!sampler.is_open());
    }

    /// The manager opens on the first request and is freed by `release`. The test skips when the framework
    /// is not available.
    #[test]
    fn the_manager_lives_only_between_the_first_sample_and_release() {
        let mut sampler = NetProcessSampler::new();
        match sampler.sample(0) {
            Err(_) => {
                eprintln!("skipped: the NetworkStatistics framework is not available");
                assert!(!sampler.is_open());
                return;
            }
            Ok(rows) => assert!(rows.is_empty(), "the first call is a gap"),
        }
        assert!(sampler.is_open());
        assert!(sampler.sample(1_000).is_ok());
        sampler.release();
        assert!(!sampler.is_open());
    }
}
