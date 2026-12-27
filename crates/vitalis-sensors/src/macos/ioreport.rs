//! CPU frequency, GPU frequency and GPU power from the private IOReport library (ADR 0007).
//!
//! This file uses private Apple interfaces under ADR 0007 and follows its fail-closed rule: every
//! failure (the library or a symbol is missing, a channel is absent or renamed, a table does not match)
//! makes the reading `None`, which the callers turn into an unavailable reading. It is never zero.
//!
//! The private IOReport symbols are loaded with `dlopen` and `dlsym`, not linked, so the crate builds
//! and starts on a macOS that no longer has them. The module also holds the small public CoreFoundation
//! and IOKit registry bindings (`sys`) that `gpu.rs` and `hid_temps.rs` share, because the sampler files
//! are the only files allowed to touch these frameworks.
//!
//! What was seen on the development machine (Apple M5 Pro, macOS 27), which is where the names below
//! come from:
//!
//! - `CPU Stats` / `CPU Core Performance States`: one state channel per core (`MCPU00`, `PCPU0`, ...)
//!   with the states `DOWN`, `IDLE` and `V<n>P<m>`, residency in 24 MHz ticks. State `V<n>` is entry `n`
//!   of the cluster's DVFS table.
//! - The DVFS tables are the `voltage-states*` properties of the IORegistry entry `pmgr`: pairs of
//!   little-endian `u32` (frequency, voltage). The `-sram` variants hold the frequency in kHz, ascending.
//!   A table belongs to a core when its entry count equals the number of `V<n>` states of the core.
//! - `GPU Stats` / `GPU Performance States`: the channel `GPUPH` with the states `OFF` and `P1` to `P15`.
//!   State `P<k>` is entry `k - 1` of `voltage-states9` (frequency in Hz, entry 0 is 0 MHz).
//! - `Energy Model`: the channel `GPU Energy`, a cumulative counter whose unit label is read from the
//!   channel (`mJ`, `uJ` or `nJ`). Power is the counter difference between two samples over the time
//!   between them.
//!
//! - The `Energy Model` group also feeds the `ENERGY` source (`energy_components`): the channels that stand for a
//!   whole component are subscribed (about 25 of the 365), and the power of each is read the same way. On the
//!   development machine only `GPU Energy` counts; every other channel of the group reads zero in every tick,
//!   even under load, so no CPU, memory or neural engine power is available there (see `energy_component`).
//!
//! A session (subscription plus the previous sample) is created lazily on the first call and freed by
//! [`release`]. The first call after a release only takes the baseline sample and returns `None`.

use std::ffi::CStr;
use std::sync::{Mutex, OnceLock, PoisonError};
use std::time::Instant;

use self::sys::{CFTypeRef, Cf};

/// Public CoreFoundation and IOKit registry bindings shared by the macOS sampler files.
///
/// Only public, documented functions are declared here. The private symbols live in the files that use
/// them and are loaded with `dlsym`.
pub(in crate::macos) mod sys {
    use std::ffi::{c_char, c_void, CStr};
    use std::ptr::NonNull;

    /// Any CoreFoundation object pointer. A null value means "no object".
    pub type CFTypeRef = *const c_void;

    const UTF8: u32 = 0x0800_0100;
    const NUMBER_SINT32: isize = 3;
    const NUMBER_FLOAT64: isize = 6;

    #[link(name = "CoreFoundation", kind = "framework")]
    extern "C" {
        static kCFTypeDictionaryKeyCallBacks: c_void;
        static kCFTypeDictionaryValueCallBacks: c_void;
        static kCFTypeArrayCallBacks: c_void;
        fn CFRelease(object: CFTypeRef);
        fn CFRetain(object: CFTypeRef) -> CFTypeRef;
        fn CFGetTypeID(object: CFTypeRef) -> usize;
        fn CFStringGetTypeID() -> usize;
        fn CFNumberGetTypeID() -> usize;
        fn CFDataGetTypeID() -> usize;
        fn CFStringCreateWithCString(
            allocator: CFTypeRef,
            text: *const c_char,
            encoding: u32,
        ) -> CFTypeRef;
        fn CFStringGetLength(string: CFTypeRef) -> isize;
        fn CFStringGetMaximumSizeForEncoding(length: isize, encoding: u32) -> isize;
        fn CFStringGetCString(
            string: CFTypeRef,
            buffer: *mut c_char,
            size: isize,
            encoding: u32,
        ) -> u8;
        fn CFDictionaryGetValue(dict: CFTypeRef, key: CFTypeRef) -> CFTypeRef;
        fn CFDictionaryGetCount(dict: CFTypeRef) -> isize;
        fn CFDictionaryGetKeysAndValues(
            dict: CFTypeRef,
            keys: *mut CFTypeRef,
            values: *mut CFTypeRef,
        );
        fn CFDictionaryCreate(
            allocator: CFTypeRef,
            keys: *const CFTypeRef,
            values: *const CFTypeRef,
            count: isize,
            key_callbacks: *const c_void,
            value_callbacks: *const c_void,
        ) -> CFTypeRef;
        fn CFDictionaryCreateMutableCopy(
            allocator: CFTypeRef,
            capacity: isize,
            dict: CFTypeRef,
        ) -> CFTypeRef;
        fn CFDictionarySetValue(dict: CFTypeRef, key: CFTypeRef, value: CFTypeRef);
        fn CFArrayCreate(
            allocator: CFTypeRef,
            values: *const CFTypeRef,
            count: isize,
            callbacks: *const c_void,
        ) -> CFTypeRef;
        fn CFArrayGetTypeID() -> usize;
        fn CFDictionaryGetTypeID() -> usize;
        fn CFArrayGetCount(array: CFTypeRef) -> isize;
        fn CFArrayGetValueAtIndex(array: CFTypeRef, index: isize) -> CFTypeRef;
        fn CFNumberGetValue(number: CFTypeRef, kind: isize, out: *mut c_void) -> u8;
        fn CFNumberCreate(allocator: CFTypeRef, kind: isize, value: *const c_void) -> CFTypeRef;
        fn CFDataGetLength(data: CFTypeRef) -> isize;
        fn CFDataGetBytePtr(data: CFTypeRef) -> *const u8;
    }

    #[link(name = "IOKit", kind = "framework")]
    extern "C" {
        fn IOServiceMatching(name: *const c_char) -> CFTypeRef;
        fn IOServiceNameMatching(name: *const c_char) -> CFTypeRef;
        fn IOServiceGetMatchingService(main_port: u32, matching: CFTypeRef) -> u32;
        fn IOServiceGetMatchingServices(
            main_port: u32,
            matching: CFTypeRef,
            iterator: *mut u32,
        ) -> i32;
        fn IOIteratorNext(iterator: u32) -> u32;
        fn IORegistryEntryGetChildIterator(
            entry: u32,
            plane: *const c_char,
            iterator: *mut u32,
        ) -> i32;
        fn IOObjectRelease(object: u32) -> i32;
        fn IOObjectGetClass(object: u32, class_name: *mut c_char) -> i32;
        fn IORegistryEntryCreateCFProperty(
            entry: u32,
            key: CFTypeRef,
            allocator: CFTypeRef,
            options: u32,
        ) -> CFTypeRef;
        fn IORegistryEntryCreateCFProperties(
            entry: u32,
            properties: *mut CFTypeRef,
            allocator: CFTypeRef,
            options: u32,
        ) -> i32;
    }

    /// An owned CoreFoundation object, released on drop.
    pub struct Cf(NonNull<c_void>);

    // SAFETY: CoreFoundation reference counting is atomic, and the objects held here are only read
    // through `&self` or used by one thread at a time behind the callers' mutexes.
    unsafe impl Send for Cf {}

    impl Cf {
        /// Takes ownership of an object returned by a `Create` or `Copy` function. `None` for null.
        pub fn new(object: CFTypeRef) -> Option<Cf> {
            NonNull::new(object.cast_mut()).map(Cf)
        }

        /// The raw pointer, valid while `self` lives.
        pub fn as_ptr(&self) -> CFTypeRef {
            self.0.as_ptr().cast_const()
        }

        /// Takes a new reference to a borrowed object (such as an item of a CFArray), so that it
        /// outlives its container. `None` for null.
        ///
        /// # Safety
        /// `object` must be null or a valid CoreFoundation object.
        pub unsafe fn retain(object: CFTypeRef) -> Option<Cf> {
            if object.is_null() {
                return None;
            }
            Cf::new(CFRetain(object))
        }
    }

    impl Drop for Cf {
        fn drop(&mut self) {
            // SAFETY: `self` owns one reference to a valid CoreFoundation object.
            unsafe { CFRelease(self.0.as_ptr().cast_const()) }
        }
    }

    /// An owned IOKit registry object (`io_object_t`), released on drop.
    pub struct IoObject(u32);

    impl IoObject {
        /// Takes ownership of an `io_object_t`. `None` for 0, which IOKit uses for "none".
        pub fn new(object: u32) -> Option<IoObject> {
            (object != 0).then_some(IoObject(object))
        }

        /// The raw handle, valid while `self` lives.
        pub fn raw(&self) -> u32 {
            self.0
        }
    }

    impl Drop for IoObject {
        fn drop(&mut self) {
            // SAFETY: `self` owns one reference to the registry object.
            unsafe { IOObjectRelease(self.0) };
        }
    }

    // SAFETY: an `io_object_t` is a Mach port name, usable from any thread.
    unsafe impl Send for IoObject {}

    /// Creates a CFString from UTF-8 text. `None` when the text has an interior NUL or CF fails.
    pub fn cf_string(text: &str) -> Option<Cf> {
        let c = std::ffi::CString::new(text).ok()?;
        // SAFETY: `c` is a valid NUL-terminated string, and a null allocator selects the default.
        Cf::new(unsafe { CFStringCreateWithCString(std::ptr::null(), c.as_ptr(), UTF8) })
    }

    /// Creates a CFDictionary of CFString keys and CFNumber (32-bit integer) values.
    pub fn int_dictionary(entries: &[(&str, i32)]) -> Option<Cf> {
        let mut keys: Vec<Cf> = Vec::with_capacity(entries.len());
        let mut values: Vec<Cf> = Vec::with_capacity(entries.len());
        for (key, value) in entries {
            keys.push(cf_string(key)?);
            // SAFETY: `value` points to a live `i32`, which is what `NUMBER_SINT32` reads.
            let number = unsafe {
                CFNumberCreate(
                    std::ptr::null(),
                    NUMBER_SINT32,
                    std::ptr::from_ref(value).cast(),
                )
            };
            values.push(Cf::new(number)?);
        }
        let raw_keys: Vec<CFTypeRef> = keys.iter().map(Cf::as_ptr).collect();
        let raw_values: Vec<CFTypeRef> = values.iter().map(Cf::as_ptr).collect();
        // SAFETY: both arrays hold `entries.len()` valid objects, and the type callbacks make the
        // dictionary retain them, so dropping `keys` and `values` afterwards is sound.
        let dict = unsafe {
            CFDictionaryCreate(
                std::ptr::null(),
                raw_keys.as_ptr(),
                raw_values.as_ptr(),
                isize::try_from(entries.len()).ok()?,
                std::ptr::addr_of!(kCFTypeDictionaryKeyCallBacks),
                std::ptr::addr_of!(kCFTypeDictionaryValueCallBacks),
            )
        };
        Cf::new(dict)
    }

    /// The text of a CFString, or `None` for null or another type.
    ///
    /// # Safety
    /// `value` must be null or a valid CoreFoundation object.
    pub unsafe fn string_value(value: CFTypeRef) -> Option<String> {
        if value.is_null() || CFGetTypeID(value) != CFStringGetTypeID() {
            return None;
        }
        let length = CFStringGetLength(value);
        let size = CFStringGetMaximumSizeForEncoding(length, UTF8).checked_add(1)?;
        let mut buffer = vec![0u8; usize::try_from(size).ok()?];
        if CFStringGetCString(value, buffer.as_mut_ptr().cast(), size, UTF8) == 0 {
            return None;
        }
        let text = CStr::from_bytes_until_nul(&buffer).ok()?;
        Some(text.to_string_lossy().into_owned())
    }

    /// A CFNumber as `f64`, or `None` for null or another type.
    ///
    /// # Safety
    /// `value` must be null or a valid CoreFoundation object.
    pub unsafe fn f64_value(value: CFTypeRef) -> Option<f64> {
        if value.is_null() || CFGetTypeID(value) != CFNumberGetTypeID() {
            return None;
        }
        let mut out = 0f64;
        let ok = CFNumberGetValue(value, NUMBER_FLOAT64, std::ptr::addr_of_mut!(out).cast());
        (ok != 0 && out.is_finite()).then_some(out)
    }

    /// The bytes of a CFData, or `None` for null or another type. The slice lives as long as `value`.
    ///
    /// # Safety
    /// `value` must be null or a valid CoreFoundation object that outlives the returned slice.
    pub unsafe fn data_bytes<'a>(value: CFTypeRef) -> Option<&'a [u8]> {
        if value.is_null() || CFGetTypeID(value) != CFDataGetTypeID() {
            return None;
        }
        let length = usize::try_from(CFDataGetLength(value)).ok()?;
        let bytes = CFDataGetBytePtr(value);
        if bytes.is_null() {
            return None;
        }
        Some(std::slice::from_raw_parts(bytes, length))
    }

    /// The value for a string key of a CFDictionary, borrowed (not retained). Null when missing.
    ///
    /// # Safety
    /// `dict` must be null or a valid CFDictionary.
    pub unsafe fn dict_value(dict: CFTypeRef, key: &str) -> CFTypeRef {
        if dict.is_null() {
            return std::ptr::null();
        }
        match cf_string(key) {
            Some(key) => CFDictionaryGetValue(dict, key.as_ptr()),
            None => std::ptr::null(),
        }
    }

    /// Every key and value of a CFDictionary, borrowed (not retained).
    ///
    /// # Safety
    /// `dict` must be null or a valid CFDictionary, and the result must not outlive it.
    pub unsafe fn dict_entries(dict: CFTypeRef) -> Vec<(CFTypeRef, CFTypeRef)> {
        if dict.is_null() {
            return Vec::new();
        }
        let count = usize::try_from(CFDictionaryGetCount(dict)).unwrap_or(0);
        let mut keys = vec![std::ptr::null(); count];
        let mut values = vec![std::ptr::null(); count];
        CFDictionaryGetKeysAndValues(dict, keys.as_mut_ptr(), values.as_mut_ptr());
        keys.into_iter().zip(values).collect()
    }

    /// A copy of a CFDictionary in which the CFArray stored under `key` is replaced by a new array of
    /// `items`. The new array retains the items.
    ///
    /// # Safety
    /// `dict` must be a valid CFDictionary, and every item must be a valid CoreFoundation object.
    pub unsafe fn dict_with_array(dict: CFTypeRef, key: &str, items: &[CFTypeRef]) -> Option<Cf> {
        let key = cf_string(key)?;
        let array = Cf::new(CFArrayCreate(
            std::ptr::null(),
            items.as_ptr(),
            isize::try_from(items.len()).ok()?,
            std::ptr::addr_of!(kCFTypeArrayCallBacks),
        ))?;
        let copy = Cf::new(CFDictionaryCreateMutableCopy(std::ptr::null(), 0, dict))?;
        CFDictionarySetValue(copy.as_ptr(), key.as_ptr(), array.as_ptr());
        Some(copy)
    }

    /// The items of a CFArray, borrowed (not retained).
    ///
    /// # Safety
    /// `array` must be null or a valid CFArray, and the result must not outlive it.
    pub unsafe fn array_items(array: CFTypeRef) -> Vec<CFTypeRef> {
        if array.is_null() {
            return Vec::new();
        }
        let count = CFArrayGetCount(array);
        (0..count)
            .map(|index| CFArrayGetValueAtIndex(array, index))
            .collect()
    }

    /// The items of `value` when it is a CFArray, borrowed (not retained). Empty for null or another
    /// type, so it is safe on a property of unknown type.
    ///
    /// # Safety
    /// `value` must be null or a valid CoreFoundation object, and the result must not outlive it.
    pub unsafe fn array_items_checked(value: CFTypeRef) -> Vec<CFTypeRef> {
        if value.is_null() || CFGetTypeID(value) != CFArrayGetTypeID() {
            return Vec::new();
        }
        array_items(value)
    }

    /// True when `value` is a CFDictionary.
    ///
    /// # Safety
    /// `value` must be null or a valid CoreFoundation object.
    pub unsafe fn is_dictionary(value: CFTypeRef) -> bool {
        !value.is_null() && CFGetTypeID(value) == CFDictionaryGetTypeID()
    }

    /// The direct children of a registry entry in the given plane (`IOService`, for example). Each child
    /// is released when its handle drops. Empty when the entry has no children or the call fails.
    pub fn children(object: &IoObject, plane: &CStr) -> Vec<IoObject> {
        let mut iterator = 0u32;
        // SAFETY: `object` is valid, `plane` is NUL-terminated, and `iterator` is a valid out-parameter.
        let status =
            unsafe { IORegistryEntryGetChildIterator(object.raw(), plane.as_ptr(), &mut iterator) };
        let Some(iterator) = IoObject::new(iterator).filter(|_| status == 0) else {
            return Vec::new();
        };
        let mut found = Vec::new();
        loop {
            // SAFETY: `iterator` is a valid registry iterator, owned by `iterator`.
            let next = unsafe { IOIteratorNext(iterator.raw()) };
            match IoObject::new(next) {
                Some(object) => found.push(object),
                None => break,
            }
        }
        found
    }

    /// Every registry service whose class matches `class_name`.
    pub fn services_of_class(class_name: &CStr) -> Vec<IoObject> {
        // SAFETY: `class_name` is NUL-terminated. The matching dictionary is consumed by the call.
        let matching = unsafe { IOServiceMatching(class_name.as_ptr()) };
        if matching.is_null() {
            return Vec::new();
        }
        let mut iterator = 0u32;
        // SAFETY: `matching` is valid, and `iterator` is a valid out-parameter.
        let status = unsafe { IOServiceGetMatchingServices(0, matching, &mut iterator) };
        let Some(iterator) = IoObject::new(iterator).filter(|_| status == 0) else {
            return Vec::new();
        };
        let mut found = Vec::new();
        loop {
            // SAFETY: `iterator` is a valid registry iterator, owned by `iterator`.
            let next = unsafe { IOIteratorNext(iterator.raw()) };
            match IoObject::new(next) {
                Some(object) => found.push(object),
                None => break,
            }
        }
        found
    }

    /// The registry service with the given entry name, such as `pmgr`.
    pub fn service_named(name: &CStr) -> Option<IoObject> {
        // SAFETY: `name` is NUL-terminated. The matching dictionary is consumed by the call.
        let matching = unsafe { IOServiceNameMatching(name.as_ptr()) };
        if matching.is_null() {
            return None;
        }
        // SAFETY: main port 0 is `kIOMainPortDefault`, and `matching` is a valid dictionary.
        IoObject::new(unsafe { IOServiceGetMatchingService(0, matching) })
    }

    /// The IOKit class name of a registry object.
    pub fn class_name(object: &IoObject) -> Option<String> {
        let mut buffer = [0 as c_char; 128];
        // SAFETY: `buffer` has the 128 bytes of an `io_name_t`, and `object` is valid.
        let status = unsafe { IOObjectGetClass(object.raw(), buffer.as_mut_ptr()) };
        if status != 0 {
            return None;
        }
        // SAFETY: on success IOKit wrote a NUL-terminated string into `buffer`.
        let text = unsafe { CStr::from_ptr(buffer.as_ptr()) };
        Some(text.to_string_lossy().into_owned())
    }

    /// One property of a registry entry, owned. `None` when the property is missing.
    pub fn property(object: &IoObject, key: &str) -> Option<Cf> {
        let key = cf_string(key)?;
        // SAFETY: `object` and `key` are valid, and a null allocator selects the default.
        Cf::new(unsafe {
            IORegistryEntryCreateCFProperty(object.raw(), key.as_ptr(), std::ptr::null(), 0)
        })
    }

    /// One property of a registry entry under a key that the caller already built, owned. `None` when the
    /// property is missing. Use it on a hot path to build the key once.
    pub fn property_with_key(object: &IoObject, key: &Cf) -> Option<Cf> {
        // SAFETY: `object` and `key` are valid, and a null allocator selects the default.
        Cf::new(unsafe {
            IORegistryEntryCreateCFProperty(object.raw(), key.as_ptr(), std::ptr::null(), 0)
        })
    }

    /// The value for a key of a CFDictionary when the key is already a CFString, borrowed (not retained).
    /// Null when missing.
    ///
    /// # Safety
    /// `dict` must be a valid CFDictionary.
    pub unsafe fn dict_value_with_key(dict: CFTypeRef, key: &Cf) -> CFTypeRef {
        CFDictionaryGetValue(dict, key.as_ptr())
    }

    /// Every property of a registry entry as a dictionary, owned. `None` on failure.
    pub fn properties(object: &IoObject) -> Option<Cf> {
        let mut dict: CFTypeRef = std::ptr::null();
        // SAFETY: `object` is valid, and `dict` is a valid out-parameter.
        let status = unsafe {
            IORegistryEntryCreateCFProperties(object.raw(), &mut dict, std::ptr::null(), 0)
        };
        let dict = Cf::new(dict)?;
        (status == 0).then_some(dict)
    }

    /// Opens a dynamic library for its private symbols. `None` when the library is not available.
    pub fn open_library(path: &CStr) -> Option<NonNull<c_void>> {
        // SAFETY: `path` is NUL-terminated. Libraries in the dyld shared cache open by path.
        NonNull::new(unsafe { libc::dlopen(path.as_ptr(), libc::RTLD_LAZY | libc::RTLD_LOCAL) })
    }

    /// Looks up a function symbol and casts it to the function pointer type `F`.
    ///
    /// # Safety
    /// `F` must be an `unsafe extern "C" fn` type that matches the real signature of `name`.
    pub unsafe fn symbol<F: Copy>(library: NonNull<c_void>, name: &CStr) -> Option<F> {
        if std::mem::size_of::<F>() != std::mem::size_of::<*mut c_void>() {
            return None;
        }
        let address = libc::dlsym(library.as_ptr(), name.as_ptr());
        if address.is_null() {
            return None;
        }
        Some(std::mem::transmute_copy::<*mut c_void, F>(&address))
    }
}

// ---------------------------------------------------------------------------------------------
// Private IOReport symbols.
// ---------------------------------------------------------------------------------------------

const IOREPORT_PATH: &CStr = c"/usr/lib/libIOReport.dylib";
const CHANNELS_KEY: &str = "IOReportChannels";

const CPU_GROUP: &str = "CPU Stats";
const CPU_SUBGROUP: &str = "CPU Core Performance States";
const GPU_GROUP: &str = "GPU Stats";
const GPU_SUBGROUP: &str = "GPU Performance States";
const ENERGY_GROUP: &str = "Energy Model";
const GPU_ENERGY_CHANNEL: &str = "GPU Energy";
/// The IORegistry key of the GPU DVFS table (frequency in Hz).
const GPU_TABLE_KEY: &str = "voltage-states9";

/// IOReport format code of a state-residency channel.
const FORMAT_STATE: u8 = 2;
/// IOReport format code of a single-integer channel.
const FORMAT_SIMPLE: u8 = 1;

/// Shortest interval over which a power value is computed, in seconds. Shorter gaps are too noisy.
const MIN_POWER_INTERVAL_S: f64 = 0.05;
/// Largest power accepted as plausible for one GPU, in watts.
const MAX_PLAUSIBLE_GPU_W: f64 = 500.0;
/// Smallest and largest clock accepted from a table, in MHz.
const PLAUSIBLE_MHZ: std::ops::RangeInclusive<f32> = 100.0..=10_000.0;

type CopyChannelsInGroup = unsafe extern "C" fn(CFTypeRef, CFTypeRef, u64, u64, u64) -> CFTypeRef;
type MergeChannels = unsafe extern "C" fn(CFTypeRef, CFTypeRef, CFTypeRef);
type CreateSubscription =
    unsafe extern "C" fn(CFTypeRef, CFTypeRef, *mut CFTypeRef, u64, CFTypeRef) -> CFTypeRef;
type CreateSamples = unsafe extern "C" fn(CFTypeRef, CFTypeRef, CFTypeRef) -> CFTypeRef;
type CreateSamplesDelta = unsafe extern "C" fn(CFTypeRef, CFTypeRef, CFTypeRef) -> CFTypeRef;
type ChannelString = unsafe extern "C" fn(CFTypeRef) -> CFTypeRef;
type ChannelFormat = unsafe extern "C" fn(CFTypeRef) -> u8;
type StateCount = unsafe extern "C" fn(CFTypeRef) -> i32;
type StateName = unsafe extern "C" fn(CFTypeRef, i32) -> CFTypeRef;
type StateResidency = unsafe extern "C" fn(CFTypeRef, i32) -> i64;
type SimpleValue = unsafe extern "C" fn(CFTypeRef, i32) -> i64;

/// The IOReport functions this module uses, resolved once.
struct Api {
    copy_channels_in_group: CopyChannelsInGroup,
    merge_channels: MergeChannels,
    create_subscription: CreateSubscription,
    create_samples: CreateSamples,
    create_samples_delta: CreateSamplesDelta,
    channel_group: ChannelString,
    channel_subgroup: ChannelString,
    channel_name: ChannelString,
    channel_unit: ChannelString,
    channel_format: ChannelFormat,
    state_count: StateCount,
    state_name: StateName,
    state_residency: StateResidency,
    simple_value: SimpleValue,
}

impl Api {
    /// Loads the library and every symbol. `None` when any one is missing.
    fn load() -> Option<Api> {
        let library = sys::open_library(IOREPORT_PATH)?;
        // SAFETY: each type alias above matches the signature of the symbol it is loaded for, as
        // reverse-engineered for ADR 0007 and checked on the development machine.
        unsafe {
            Some(Api {
                copy_channels_in_group: sys::symbol(library, c"IOReportCopyChannelsInGroup")?,
                merge_channels: sys::symbol(library, c"IOReportMergeChannels")?,
                create_subscription: sys::symbol(library, c"IOReportCreateSubscription")?,
                create_samples: sys::symbol(library, c"IOReportCreateSamples")?,
                create_samples_delta: sys::symbol(library, c"IOReportCreateSamplesDelta")?,
                channel_group: sys::symbol(library, c"IOReportChannelGetGroup")?,
                channel_subgroup: sys::symbol(library, c"IOReportChannelGetSubGroup")?,
                channel_name: sys::symbol(library, c"IOReportChannelGetChannelName")?,
                channel_unit: sys::symbol(library, c"IOReportChannelGetUnitLabel")?,
                channel_format: sys::symbol(library, c"IOReportChannelGetFormat")?,
                state_count: sys::symbol(library, c"IOReportStateGetCount")?,
                state_name: sys::symbol(library, c"IOReportStateGetNameForIndex")?,
                state_residency: sys::symbol(library, c"IOReportStateGetResidency")?,
                simple_value: sys::symbol(library, c"IOReportSimpleGetIntegerValue")?,
            })
        }
    }
}

/// The resolved API, or `None` when this macOS does not provide it. Resolved once per process.
fn api() -> Option<&'static Api> {
    static API: OnceLock<Option<Api>> = OnceLock::new();
    API.get_or_init(Api::load).as_ref()
}

// ---------------------------------------------------------------------------------------------
// Sessions.
// ---------------------------------------------------------------------------------------------

/// One entry of a subscription: the group, its optional subgroup and its optional channel name.
type Subscribe<'a> = (&'a str, Option<&'a str>, Option<&'a str>);

/// A copy of a channel dictionary that holds only the channels called `name`. `None` when there is none.
fn only_channel(api: &Api, channels: &Cf, name: &str) -> Option<Cf> {
    // SAFETY: `channels` is a valid channel dictionary whose array and items live as long as it does.
    // The channel accessor is given an item of that array, and the returned name is borrowed and copied
    // before anything is released. The new array retains the kept items.
    unsafe {
        let array = sys::dict_value(channels.as_ptr(), CHANNELS_KEY);
        let kept: Vec<CFTypeRef> = sys::array_items(array)
            .into_iter()
            .filter(|channel| {
                sys::string_value((api.channel_name)(*channel)).as_deref() == Some(name)
            })
            .collect();
        if kept.is_empty() {
            return None;
        }
        sys::dict_with_array(channels.as_ptr(), CHANNELS_KEY, &kept)
    }
}

/// A copy of a channel dictionary that holds only the channels whose name `keep` accepts. `None` when there is
/// none.
fn channels_where(api: &Api, channels: &Cf, keep: fn(&str) -> bool) -> Option<Cf> {
    // SAFETY: as for `only_channel`: the array and its items live as long as `channels`, and each borrowed name
    // is copied before anything is released.
    unsafe {
        let array = sys::dict_value(channels.as_ptr(), CHANNELS_KEY);
        let kept: Vec<CFTypeRef> = sys::array_items(array)
            .into_iter()
            .filter(|channel| {
                sys::string_value((api.channel_name)(*channel)).is_some_and(|name| keep(&name))
            })
            .collect();
        if kept.is_empty() {
            return None;
        }
        sys::dict_with_array(channels.as_ptr(), CHANNELS_KEY, &kept)
    }
}

/// A subscription and the previous sample, so that each call reports the change since the last one.
struct Session {
    subscription: Cf,
    subscribed_channels: Cf,
    previous: Cf,
    previous_at: Instant,
}

/// The change between two samples, owned.
struct Delta {
    samples: Cf,
    seconds: f64,
}

impl Session {
    /// Subscribes to the given channels and takes the baseline sample. Each entry is a group, an optional
    /// subgroup and an optional channel name. With a channel name only that channel of the group is
    /// subscribed, because a sample costs time in proportion to the channels in the subscription (the
    /// whole `Energy Model` group has 365). An entry whose channel is not found is left out, so the other
    /// entries still work and the reading it would have given is unavailable.
    fn open(api: &Api, groups: &[Subscribe]) -> Option<Session> {
        let mut desired: Option<Cf> = None;
        for (group, subgroup, channel) in groups {
            let group = sys::cf_string(group)?;
            let subgroup = subgroup.and_then(sys::cf_string);
            let subgroup_ptr = subgroup.as_ref().map_or(std::ptr::null(), Cf::as_ptr);
            // SAFETY: both strings are valid or null, as the function accepts.
            let mut channels = Cf::new(unsafe {
                (api.copy_channels_in_group)(group.as_ptr(), subgroup_ptr, 0, 0, 0)
            })?;
            if let Some(name) = channel {
                match only_channel(api, &channels, name) {
                    Some(filtered) => channels = filtered,
                    None => continue,
                }
            }
            match &desired {
                None => desired = Some(channels),
                Some(first) => {
                    // SAFETY: both are valid channel dictionaries; the call adds `channels` to `first`.
                    unsafe {
                        (api.merge_channels)(first.as_ptr(), channels.as_ptr(), std::ptr::null());
                    }
                }
            }
        }
        Self::subscribe(api, desired?)
    }

    /// Subscribes to the channels of one group that `keep` accepts and takes the baseline sample.
    fn open_group_where(api: &Api, group: &str, keep: fn(&str) -> bool) -> Option<Session> {
        let group = sys::cf_string(group)?;
        // SAFETY: the group string is valid and the other arguments are null or zero, as the function accepts.
        let all = Cf::new(unsafe {
            (api.copy_channels_in_group)(group.as_ptr(), std::ptr::null(), 0, 0, 0)
        })?;
        Self::subscribe(api, channels_where(api, &all, keep)?)
    }

    /// Subscribes to `desired` and takes the baseline sample.
    fn subscribe(api: &Api, desired: Cf) -> Option<Session> {
        let mut subscribed: CFTypeRef = std::ptr::null();
        // SAFETY: `desired` is a valid channel dictionary, and `subscribed` is a valid out-parameter.
        let subscription = Cf::new(unsafe {
            (api.create_subscription)(
                std::ptr::null(),
                desired.as_ptr(),
                &mut subscribed,
                0,
                std::ptr::null(),
            )
        })?;
        // The out-parameter is a +1 object that the caller releases, like `desired` before it.
        let subscribed_channels = Cf::new(subscribed)?;
        let previous = Self::take_sample(api, &subscription, &subscribed_channels)?;
        Some(Session {
            subscription,
            subscribed_channels,
            previous,
            previous_at: Instant::now(),
        })
    }

    fn take_sample(api: &Api, subscription: &Cf, channels: &Cf) -> Option<Cf> {
        // SAFETY: both objects come from a successful subscription and are alive.
        Cf::new(unsafe {
            (api.create_samples)(subscription.as_ptr(), channels.as_ptr(), std::ptr::null())
        })
    }

    /// Takes a new sample and returns its difference from the previous one. The new sample becomes
    /// the previous one, even when the difference fails.
    fn next_delta(&mut self, api: &Api) -> Option<Delta> {
        let now = Instant::now();
        let current = Self::take_sample(api, &self.subscription, &self.subscribed_channels)?;
        let seconds = now.duration_since(self.previous_at).as_secs_f64();
        // SAFETY: both samples are valid IOReport sample dictionaries.
        let samples = Cf::new(unsafe {
            (api.create_samples_delta)(self.previous.as_ptr(), current.as_ptr(), std::ptr::null())
        });
        self.previous = current;
        self.previous_at = now;
        Some(Delta {
            samples: samples?,
            seconds,
        })
    }
}

/// One state channel of a delta: its name and its `(state name, residency)` pairs.
#[derive(Debug, Clone, PartialEq)]
struct StateChannel {
    name: String,
    states: Vec<(String, i64)>,
}

/// One single-integer channel of a delta.
#[derive(Debug, Clone, PartialEq)]
struct SimpleChannel {
    name: String,
    unit: String,
    value: i64,
}

/// What a delta holds for one `(group, subgroup)` filter.
fn channels_of(api: &Api, delta: &Delta, group: &str, subgroup: Option<&str>) -> Channels {
    let mut out = Channels::default();
    // SAFETY: `delta.samples` is a valid IOReport sample dictionary, whose channel array and the
    // channels in it stay alive as long as the dictionary does. Every channel accessor is given one of
    // those channels, and each returned string is borrowed and copied before the dictionary is dropped.
    unsafe {
        let array = sys::dict_value(delta.samples.as_ptr(), CHANNELS_KEY);
        for channel in sys::array_items(array) {
            if sys::string_value((api.channel_group)(channel)).as_deref() != Some(group) {
                continue;
            }
            if let Some(wanted) = subgroup {
                if sys::string_value((api.channel_subgroup)(channel)).as_deref() != Some(wanted) {
                    continue;
                }
            }
            let name = sys::string_value((api.channel_name)(channel)).unwrap_or_default();
            match (api.channel_format)(channel) {
                FORMAT_STATE => {
                    let count = (api.state_count)(channel).max(0);
                    let states = (0..count)
                        .map(|index| {
                            let state = sys::string_value((api.state_name)(channel, index));
                            (
                                state.unwrap_or_default(),
                                (api.state_residency)(channel, index),
                            )
                        })
                        .collect();
                    out.states.push(StateChannel { name, states });
                }
                FORMAT_SIMPLE => {
                    let unit = sys::string_value((api.channel_unit)(channel)).unwrap_or_default();
                    let value = (api.simple_value)(channel, 0);
                    out.simple.push(SimpleChannel { name, unit, value });
                }
                _ => {}
            }
        }
    }
    out
}

#[derive(Default)]
struct Channels {
    states: Vec<StateChannel>,
    simple: Vec<SimpleChannel>,
}

// ---------------------------------------------------------------------------------------------
// Frequency tables from the IORegistry.
// ---------------------------------------------------------------------------------------------

/// One DVFS table: the registry key and the frequency of each performance state, in MHz.
#[derive(Debug, Clone, PartialEq)]
struct FreqTable {
    key: String,
    mhz: Vec<f32>,
}

impl FreqTable {
    fn max_mhz(&self) -> Option<f32> {
        self.mhz.iter().copied().reduce(f32::max)
    }
}

/// Parses one `voltage-states*` property: pairs of little-endian `u32` (frequency, voltage).
///
/// The frequency is in Hz when the largest value is above 100 million and in kHz otherwise. A table is
/// accepted only when its frequencies never decrease and its largest one is a plausible clock (100 to
/// 10000 MHz). The first entry may be 0 MHz, which the GPU table uses for its lowest state. This
/// rejects the tables that hold other quantities, such as periods or placeholder ones.
fn parse_voltage_states(key: &str, bytes: &[u8]) -> Option<FreqTable> {
    if bytes.is_empty() || bytes.len() % 8 != 0 {
        return None;
    }
    let raw: Vec<u32> = bytes
        .chunks_exact(8)
        .map(|pair| u32::from_le_bytes([pair[0], pair[1], pair[2], pair[3]]))
        .collect();
    if raw.windows(2).any(|pair| pair[1] < pair[0]) {
        return None;
    }
    let largest = *raw.last()?;
    let divisor = if largest > 100_000_000 {
        1_000_000.0
    } else {
        1_000.0
    };
    let mhz: Vec<f32> = raw.iter().map(|&value| value as f32 / divisor).collect();
    let top = mhz.last().copied()?;
    PLAUSIBLE_MHZ.contains(&top).then(|| FreqTable {
        key: key.to_string(),
        mhz,
    })
}

/// Reads every valid `voltage-states*` table of the `pmgr` registry entry.
fn load_freq_tables() -> Vec<FreqTable> {
    let Some(pmgr) = sys::service_named(c"pmgr") else {
        return Vec::new();
    };
    let Some(properties) = sys::properties(&pmgr) else {
        return Vec::new();
    };
    let mut tables = Vec::new();
    // SAFETY: `properties` is a valid dictionary that outlives these borrowed entries and the byte
    // slices taken from them, which are parsed into owned tables before it is dropped.
    unsafe {
        for (key, value) in sys::dict_entries(properties.as_ptr()) {
            let Some(key) = sys::string_value(key) else {
                continue;
            };
            if !key.starts_with("voltage-states") {
                continue;
            }
            if let Some(table) =
                sys::data_bytes(value).and_then(|bytes| parse_voltage_states(&key, bytes))
            {
                tables.push(table);
            }
        }
    }
    tables.sort_by(|a, b| a.key.cmp(&b.key));
    tables
}

/// The table that belongs to a CPU core with `count` `V<n>` states.
///
/// Only tables with exactly `count` entries qualify, and the `-sram` ones win when there are any,
/// because they hold the CPU clocks. When the candidates do not agree on their frequencies the answer
/// is `None` (fail closed): a wrong table would show a wrong clock without any sign of it.
fn select_cpu_table(tables: &[FreqTable], count: usize) -> Option<&FreqTable> {
    let same_len: Vec<&FreqTable> = tables.iter().filter(|t| t.mhz.len() == count).collect();
    let sram: Vec<&FreqTable> = same_len
        .iter()
        .copied()
        .filter(|t| t.key.ends_with("-sram"))
        .collect();
    let candidates = if sram.is_empty() { same_len } else { sram };
    let first = *candidates.first()?;
    candidates
        .iter()
        .all(|table| table.mhz == first.mhz)
        .then_some(first)
}

// ---------------------------------------------------------------------------------------------
// Pure state and energy arithmetic.
// ---------------------------------------------------------------------------------------------

/// The table index of a CPU state name `V<n>P<m>`, which is `n`. `None` for `DOWN`, `IDLE` and others.
fn parse_cpu_state(name: &str) -> Option<usize> {
    let rest = name.strip_prefix('V')?;
    let (index, power) = rest.split_once('P')?;
    power.parse::<u32>().ok()?;
    index.parse().ok()
}

/// The table index of a GPU state name `P<k>`, which is `k - 1`. `None` for `OFF` and others.
fn parse_gpu_state(name: &str) -> Option<usize> {
    let number: usize = name.strip_prefix('P')?.parse().ok()?;
    number.checked_sub(1)
}

/// Residency-weighted sums over the active states: the sum of `residency * MHz` and the residency.
/// States without a table entry are skipped, and a negative residency counts as zero.
fn weighted_mhz(
    states: &[(String, i64)],
    table: &FreqTable,
    index_of: fn(&str) -> Option<usize>,
) -> (f64, f64) {
    let mut weighted = 0.0;
    let mut residency = 0.0;
    for (name, value) in states {
        let Some(mhz) = index_of(name).and_then(|index| table.mhz.get(index)) else {
            continue;
        };
        let value = (*value).max(0) as f64;
        weighted += value * f64::from(*mhz);
        residency += value;
    }
    (weighted, residency)
}

/// The average CPU clock over all cores, weighted by how long each state was active, and the highest
/// clock of the tables in use. `None` when no core matched a table, or when no core was active.
fn cpu_frequency_from<'a>(
    channels: impl IntoIterator<Item = &'a StateChannel>,
    tables: &[FreqTable],
) -> Option<(f32, f32)> {
    let mut weighted = 0.0;
    let mut residency = 0.0;
    let mut max_mhz: Option<f32> = None;
    for channel in channels {
        let count = channel
            .states
            .iter()
            .filter_map(|(name, _)| parse_cpu_state(name))
            .max()
            .map(|top| top + 1)?;
        let Some(table) = select_cpu_table(tables, count) else {
            continue;
        };
        let (w, r) = weighted_mhz(&channel.states, table, parse_cpu_state);
        weighted += w;
        residency += r;
        max_mhz = match (max_mhz, table.max_mhz()) {
            (Some(a), Some(b)) => Some(a.max(b)),
            (a, b) => a.or(b),
        };
    }
    let max_mhz = max_mhz?;
    (residency > 0.0).then_some(((weighted / residency) as f32, max_mhz))
}

/// The cluster letter of a CPU core channel from its name prefix: `E` for the efficiency cluster, `M` for the
/// middle one and `P` for the performance one, followed by `CPU` (`ECPU1`, `MCPU00`, `PCPU0`) or `ACC`
/// (`EACC_CPU0`, `PACC0_CPU3`). `None` for any other name.
fn cluster_letter(name: &str) -> Option<char> {
    let mut chars = name.chars();
    let letter = chars
        .next()
        .filter(|letter| matches!(letter, 'E' | 'M' | 'P'))?;
    let rest = chars.as_str();
    (rest.starts_with("CPU") || rest.starts_with("ACC")).then_some(letter)
}

/// Groups the core channels by cluster, one group per performance level. The clusters are ordered by their
/// letter (`E`, then `M`, then `P`), which is the order of the levels from the lowest rank up. The grouping is
/// accepted only when the number of clusters equals the number of levels and every cluster has as many
/// channels as its level has logical processors. Any other result, or a channel whose name gives no cluster,
/// is `None`, so a wrong mapping is never shown as a clock (architecture risk R2).
fn group_by_level<'a>(
    channels: &'a [StateChannel],
    levels: &[(u8, usize)],
) -> Option<Vec<Vec<&'a StateChannel>>> {
    if levels.len() < 2 {
        return None;
    }
    let mut clusters: std::collections::BTreeMap<char, Vec<&StateChannel>> =
        std::collections::BTreeMap::new();
    for channel in channels {
        clusters
            .entry(cluster_letter(&channel.name)?)
            .or_default()
            .push(channel);
    }
    let fits = clusters.len() == levels.len()
        && clusters
            .values()
            .zip(levels)
            .all(|(group, (_, logical))| group.len() == *logical);
    fits.then(|| clusters.into_values().collect())
}

/// The average CPU clock of each performance level, as `(rank, MHz)` pairs in ascending rank order.
///
/// `levels` holds the `(rank, logical processors)` of each level from the lowest rank up, and is empty on a
/// symmetric machine. When the channels map onto the levels (see `group_by_level`), each level has its own
/// residency-weighted average, and a level whose cluster was idle in the interval or has no table has no entry.
/// When they cannot be mapped, or there is one level, the result is one entry: `average` under `fallback_class`.
/// The same holds when the top level has no reading: a list that holds only the lower levels would make the core
/// take a lower class as the performance clock, so the one-entry average stands for the interval instead.
fn class_frequencies_from(
    channels: &[StateChannel],
    tables: &[FreqTable],
    levels: &[(u8, usize)],
    fallback_class: u8,
    average: f32,
) -> Vec<(u8, f32)> {
    let Some(groups) = group_by_level(channels, levels) else {
        return vec![(fallback_class, average)];
    };
    let readings: Vec<Option<(u8, f32)>> = groups
        .into_iter()
        .zip(levels)
        .map(|(group, (rank, _))| {
            cpu_frequency_from(group, tables).map(|(clock, _)| (*rank, clock))
        })
        .collect();
    if readings.last().is_some_and(Option::is_none) {
        return vec![(fallback_class, average)];
    }
    readings.into_iter().flatten().collect()
}

/// The average GPU clock over the active states, in MHz. `None` when the GPU was off for the whole
/// interval or the table is missing.
fn gpu_frequency_from(channels: &[StateChannel], table: &FreqTable) -> Option<f32> {
    let channel = channels
        .iter()
        .find(|channel| channel.name == "GPUPH")
        .or_else(|| channels.first())?;
    let (weighted, residency) = weighted_mhz(&channel.states, table, parse_gpu_state);
    (residency > 0.0).then_some((weighted / residency) as f32)
}

/// Joules in one unit of an IOReport energy channel, from its unit label.
fn joules_per_unit(label: &str) -> Option<f64> {
    match label.trim() {
        "J" => Some(1.0),
        "mJ" => Some(1e-3),
        "uJ" | "\u{b5}J" => Some(1e-6),
        "nJ" => Some(1e-9),
        _ => None,
    }
}

/// Watts from an energy counter difference. `None` for a negative value, an interval that is too
/// short, or a result that is not plausible for one GPU.
fn watts_from(energy_delta: i64, label: &str, seconds: f64) -> Option<f32> {
    if energy_delta < 0 || seconds < MIN_POWER_INTERVAL_S {
        return None;
    }
    let watts = energy_delta as f64 * joules_per_unit(label)? / seconds;
    (watts.is_finite() && watts <= MAX_PLAUSIBLE_GPU_W).then_some(watts as f32)
}

/// The GPU power from the simple channels of the energy group.
fn gpu_power_from(channels: &[SimpleChannel], seconds: f64) -> Option<f32> {
    let channel = channels
        .iter()
        .find(|channel| channel.name == GPU_ENERGY_CHANNEL)?;
    watts_from(channel.value, &channel.unit, seconds)
}

// ---------------------------------------------------------------------------------------------
// Public entry points.
// ---------------------------------------------------------------------------------------------

/// What one sampling slot holds.
enum Slot<T> {
    /// Nothing is open. The next call opens a session.
    Closed,
    /// Opening failed. Nothing is retried until `release`.
    Failed,
    /// The session is open.
    Open(T),
}

struct CpuState {
    session: Session,
    tables: Vec<FreqTable>,
}

struct GpuState {
    session: Session,
    table: Option<FreqTable>,
}

static CPU: Mutex<Slot<CpuState>> = Mutex::new(Slot::Closed);
static GPU: Mutex<Slot<GpuState>> = Mutex::new(Slot::Closed);

/// The CPU clocks of one interval, in MHz.
#[derive(Debug, Clone, PartialEq)]
pub(in crate::macos) struct CpuClock {
    /// The average over every core.
    pub average_mhz: f32,
    /// The highest clock of the tables in use.
    pub max_mhz: f32,
    /// The average of each core class as `(class id, MHz)`, in ascending class id order.
    pub classes: Vec<(u8, f32)>,
}

/// The CPU clocks: the average and the highest clock over all cores, and the average of each core class.
///
/// The average is over every core and weighted by how long each core was active at each state since the
/// previous call. The first call only takes the baseline and returns `None`, and so does a call during
/// which no core was active. `None` also when IOReport or a frequency table is not available. The
/// session stays open until [`release`], so call this only while CPU_DETAIL is read, by a panel or a due
/// background read.
///
/// `levels` and `fallback_class` describe the performance levels as `class_frequencies_from` takes them.
pub(in crate::macos) fn cpu_frequency_mhz(
    levels: &[(u8, usize)],
    fallback_class: u8,
) -> Option<CpuClock> {
    let api = api()?;
    let mut slot = CPU.lock().unwrap_or_else(PoisonError::into_inner);
    if matches!(*slot, Slot::Closed) {
        let opened =
            Session::open(api, &[(CPU_GROUP, Some(CPU_SUBGROUP), None)]).map(|session| CpuState {
                session,
                tables: load_freq_tables(),
            });
        *slot = opened.map_or(Slot::Failed, Slot::Open);
        return None;
    }
    let Slot::Open(state) = &mut *slot else {
        return None;
    };
    let Some(delta) = state.session.next_delta(api) else {
        *slot = Slot::Closed;
        return None;
    };
    let channels = channels_of(api, &delta, CPU_GROUP, Some(CPU_SUBGROUP));
    let (average_mhz, max_mhz) = cpu_frequency_from(&channels.states, &state.tables)?;
    Some(CpuClock {
        average_mhz,
        max_mhz,
        classes: class_frequencies_from(
            &channels.states,
            &state.tables,
            levels,
            fallback_class,
            average_mhz,
        ),
    })
}

/// The GPU clock and power over the interval since the previous call.
#[derive(Debug, Clone, Copy, PartialEq)]
pub(in crate::macos) struct GpuIoReading {
    /// Average clock in MHz, `None` when unavailable.
    pub clock_mhz: Option<f32>,
    /// Power in watts, `None` when unavailable.
    pub power_w: Option<f32>,
}

/// The GPU clock and power since the previous call. The first call after a release only takes the
/// baseline and returns `None`; later calls return `Some` with each field `None` when it is unavailable.
/// The session stays open until [`release_gpu`] or [`release`].
pub(in crate::macos) fn gpu_clock_power() -> Option<GpuIoReading> {
    let api = api()?;
    let mut slot = GPU.lock().unwrap_or_else(PoisonError::into_inner);
    if matches!(*slot, Slot::Closed) {
        let opened = Session::open(
            api,
            &[
                (GPU_GROUP, Some(GPU_SUBGROUP), None),
                (ENERGY_GROUP, None, Some(GPU_ENERGY_CHANNEL)),
            ],
        )
        .map(|session| GpuState {
            session,
            table: load_freq_tables()
                .into_iter()
                .find(|table| table.key == GPU_TABLE_KEY),
        });
        *slot = opened.map_or(Slot::Failed, Slot::Open);
        return None;
    }
    let Slot::Open(state) = &mut *slot else {
        return None;
    };
    let Some(delta) = state.session.next_delta(api) else {
        *slot = Slot::Closed;
        return None;
    };
    let states = channels_of(api, &delta, GPU_GROUP, Some(GPU_SUBGROUP));
    let energy = channels_of(api, &delta, ENERGY_GROUP, None);
    Some(GpuIoReading {
        clock_mhz: state
            .table
            .as_ref()
            .and_then(|table| gpu_frequency_from(&states.states, table)),
        power_w: gpu_power_from(&energy.simple, delta.seconds),
    })
}

/// Frees the GPU subscription, if any. The next [`gpu_clock_power`] call opens a new one.
pub(in crate::macos) fn release_gpu() {
    *GPU.lock().unwrap_or_else(PoisonError::into_inner) = Slot::Closed;
}

// ---------------------------------------------------------------------------------------------
// Energy components (`ENERGY`).
// ---------------------------------------------------------------------------------------------

/// The component that a channel of the `Energy Model` group stands for, or `None` for a channel that only splits
/// another one (the cores, the SRAM of a cluster and the per-state detail of a cluster) or repeats one that is
/// reported under its aggregate name.
///
/// The names are the ones seen on the development machine (Apple M5 Pro, macOS 27) and the ones the common
/// open-source monitors read on earlier chips:
///
/// - `CPU Energy` (and `ECPU Energy` and `PCPU Energy` on chips that split them) is the processor. The channels
///   of the clusters and cores (`PACC_<n>`, `MCPU<n>`, `PCPU<n>_SRAM`, `...DTL<nn>` and so on) are parts of it.
/// - `GPU Energy` is the GPU. `GPU0` repeats it, and `GPU SRAM<n>` is a part of the GPU that has its own row.
/// - `ANE<n>` is the neural engine, `DRAM<n>` the memory and `DISP<n>` and `DISPEXT<n>` the displays. Each is one
///   component, whatever the number of instances.
/// - Every other name (`AMCC0`, `ISP0`, `PCIe Port 0 Energy` and so on) is its own component with its own name.
pub(in crate::macos) fn energy_component(channel: &str) -> Option<String> {
    let name = channel.trim();
    if name.is_empty() || name.contains("DTL") || name.ends_with("_SRAM") {
        return None;
    }
    if name.ends_with("CPU Energy") {
        return Some("CPU Energy".to_owned());
    }
    // The parts of the processor.
    const CPU_PARTS: [&str; 8] = [
        "PACC", "EACC", "MCPU", "PCPU", "ECPU", "MCPM", "PCPM", "ECPM",
    ];
    if CPU_PARTS.iter().any(|part| name.starts_with(part)) {
        return None;
    }
    if name == "GPU Energy" {
        return Some(name.to_owned());
    }
    if name.starts_with("GPU SRAM") {
        return Some("GPU SRAM".to_owned());
    }
    // `GPU0` repeats `GPU Energy`.
    if name.starts_with("GPU") {
        return None;
    }
    for (prefix, component) in [("ANE", "ANE"), ("DRAM", "DRAM"), ("DISP", "DISP")] {
        if name.starts_with(prefix) {
            return Some(component.to_owned());
        }
    }
    Some(name.to_owned())
}

/// The rank of a component in the list: the processor, the GPU, the neural engine, the memory and the displays
/// first, in that order, then the others by name.
fn component_rank(name: &str) -> (usize, &str) {
    let rank = [
        "CPU Energy",
        "GPU Energy",
        "GPU SRAM",
        "ANE",
        "DRAM",
        "DISP",
    ]
    .iter()
    .position(|known| *known == name)
    .unwrap_or(usize::MAX);
    (rank, name)
}

/// The power of each component over `seconds`, from the simple channels of one delta.
///
/// A component is the sum of its channels, and it is left out when any of them cannot be converted this tick (a
/// counter that went backwards, an unknown unit, an interval that is too short). A component whose counter has
/// never moved is also left out: a counter that stays at zero is not a reading, and on the development machine
/// every channel but the GPU one is like that. Once a component has moved it is listed on every later tick,
/// including with zero watts. `seen` holds the components that have moved and is kept by the caller between ticks.
fn components_from(
    channels: &[SimpleChannel],
    seconds: f64,
    seen: &mut std::collections::HashSet<String>,
) -> Vec<(String, f32)> {
    let mut sums: Vec<(String, Option<f64>, bool)> = Vec::new();
    for channel in channels {
        let Some(component) = energy_component(&channel.name) else {
            continue;
        };
        let watts = watts_from(channel.value, &channel.unit, seconds).map(f64::from);
        let moved = channel.value > 0;
        match sums.iter_mut().find(|(known, _, _)| *known == component) {
            Some((_, total, any_moved)) => {
                *total = total.zip(watts).map(|(a, b)| a + b);
                *any_moved |= moved;
            }
            None => sums.push((component, watts, moved)),
        }
    }
    let mut out = Vec::new();
    for (component, total, moved) in sums {
        if moved {
            seen.insert(component.clone());
        }
        let Some(total) = total else { continue };
        if seen.contains(&component) && total.is_finite() && total <= MAX_PLAUSIBLE_GPU_W {
            out.push((component, total as f32));
        }
    }
    out.sort_by(|a, b| component_rank(&a.0).cmp(&component_rank(&b.0)));
    out
}

struct EnergyState {
    session: Session,
    /// The components whose counter has moved since the subscription opened.
    seen: std::collections::HashSet<String>,
}

static ENERGY: Mutex<Slot<EnergyState>> = Mutex::new(Slot::Closed);

/// The power of each energy component since the previous call, in watts. The first call after a release only
/// takes the baseline and returns `None`, and so does a machine where IOReport or the group is not available.
/// A later call returns the components that report a reading (possibly none). The session stays open until
/// [`release_energy`], so call this only while the `ENERGY` source is wanted.
pub(in crate::macos) fn energy_components() -> Option<Vec<(String, f32)>> {
    let api = api()?;
    let mut slot = ENERGY.lock().unwrap_or_else(PoisonError::into_inner);
    if matches!(*slot, Slot::Closed) {
        let opened =
            Session::open_group_where(api, ENERGY_GROUP, |name| energy_component(name).is_some())
                .map(|session| EnergyState {
                    session,
                    seen: std::collections::HashSet::new(),
                });
        *slot = opened.map_or(Slot::Failed, Slot::Open);
        return None;
    }
    let Slot::Open(state) = &mut *slot else {
        return None;
    };
    let Some(delta) = state.session.next_delta(api) else {
        *slot = Slot::Closed;
        return None;
    };
    let channels = channels_of(api, &delta, ENERGY_GROUP, None);
    Some(components_from(
        &channels.simple,
        delta.seconds,
        &mut state.seen,
    ))
}

/// Frees the energy subscription, if any. The next [`energy_components`] call opens a new one.
pub(in crate::macos) fn release_energy() {
    *ENERGY.lock().unwrap_or_else(PoisonError::into_inner) = Slot::Closed;
}

/// Frees the CPU frequency session only. The GPU session stays open, because GPU_DETAIL may be read or kept
/// while CPU_DETAIL is released (contracts.md section 6: a source is released only when it is in neither set).
/// The next [`cpu_frequency_mhz`] call opens a new session.
pub(in crate::macos) fn release_cpu() {
    *CPU.lock().unwrap_or_else(PoisonError::into_inner) = Slot::Closed;
}

/// Frees every IOReport subscription and sample held by this module, for a suspend. The next call of
/// [`cpu_frequency_mhz`] or [`gpu_clock_power`] opens a new session.
pub fn release() {
    release_cpu();
    release_gpu();
}

#[cfg(test)]
mod tests {
    use super::*;

    fn states(list: &[(&str, i64)]) -> Vec<(String, i64)> {
        list.iter().map(|(n, v)| ((*n).to_string(), *v)).collect()
    }

    fn table(key: &str, mhz: &[f32]) -> FreqTable {
        FreqTable {
            key: key.to_string(),
            mhz: mhz.to_vec(),
        }
    }

    fn pairs(freqs: &[u32]) -> Vec<u8> {
        freqs
            .iter()
            .flat_map(|f| f.to_le_bytes().into_iter().chain(700u32.to_le_bytes()))
            .collect()
    }

    #[test]
    fn voltage_states_in_khz_and_hz_become_mhz() {
        let khz = parse_voltage_states("a-sram", &pairs(&[1_308_000, 1_620_000, 4_608_000]));
        assert_eq!(khz.unwrap().mhz, vec![1308.0, 1620.0, 4608.0]);
        let hz = parse_voltage_states("b", &pairs(&[0, 338_000_000, 1_620_000_000]));
        assert_eq!(hz.unwrap().mhz, vec![0.0, 338.0, 1620.0]);
    }

    #[test]
    fn voltage_states_that_are_not_clocks_are_rejected() {
        // Descending: a table of periods, as seen in the non-sram CPU tables.
        assert!(parse_voltage_states("a", &pairs(&[48_761, 39_863, 32_899])).is_none());
        // Placeholder tables full of 1.
        assert!(parse_voltage_states("b", &pairs(&[1, 1, 1, 1])).is_none());
        // Odd length and empty.
        assert!(parse_voltage_states("c", &[0u8; 12]).is_none());
        assert!(parse_voltage_states("d", &[]).is_none());
    }

    #[test]
    fn cpu_state_names_give_the_table_index() {
        assert_eq!(parse_cpu_state("V0P14"), Some(0));
        assert_eq!(parse_cpu_state("V19P0"), Some(19));
        assert_eq!(parse_cpu_state("IDLE"), None);
        assert_eq!(parse_cpu_state("DOWN"), None);
        assert_eq!(parse_cpu_state("VxP1"), None);
    }

    #[test]
    fn gpu_state_names_give_the_table_index() {
        assert_eq!(parse_gpu_state("P1"), Some(0));
        assert_eq!(parse_gpu_state("P13"), Some(12));
        assert_eq!(parse_gpu_state("P0"), None);
        assert_eq!(parse_gpu_state("OFF"), None);
    }

    #[test]
    fn cpu_table_selection_prefers_sram_and_fails_closed_on_disagreement() {
        let tables = vec![
            table("voltage-states1", &[10.0, 20.0, 30.0]),
            table("voltage-states2-sram", &[1000.0, 2000.0, 3000.0]),
            table("voltage-states3-sram", &[1000.0, 2000.0, 3000.0]),
            table("voltage-states4-sram", &[500.0, 600.0]),
        ];
        let chosen = select_cpu_table(&tables, 3).unwrap();
        assert_eq!(chosen.mhz, vec![1000.0, 2000.0, 3000.0]);
        assert!(select_cpu_table(&tables, 7).is_none());
        let disagree = vec![
            table("a-sram", &[1000.0, 2000.0]),
            table("b-sram", &[1000.0, 2500.0]),
        ];
        assert!(select_cpu_table(&disagree, 2).is_none());
    }

    #[test]
    fn cpu_frequency_is_weighted_by_active_residency() {
        let tables = vec![table("t-sram", &[1000.0, 2000.0, 4000.0])];
        let core_a = StateChannel {
            name: "PCPU0".into(),
            states: states(&[
                ("DOWN", 0),
                ("IDLE", 900),
                ("V0P2", 100),
                ("V1P1", 0),
                ("V2P0", 100),
            ]),
        };
        let core_b = StateChannel {
            name: "PCPU1".into(),
            states: states(&[
                ("DOWN", 0),
                ("IDLE", 0),
                ("V0P2", 0),
                ("V1P1", 200),
                ("V2P0", 0),
            ]),
        };
        let (avg, max) = cpu_frequency_from(&[core_a, core_b], &tables).unwrap();
        // (100*1000 + 100*4000 + 200*2000) / 400 = 2250. Idle residency does not count.
        assert!((avg - 2250.0).abs() < 1e-3);
        assert_eq!(max, 4000.0);
    }

    #[test]
    fn cpu_frequency_is_none_without_activity_or_table() {
        let tables = vec![table("t-sram", &[1000.0, 2000.0])];
        let idle = StateChannel {
            name: "PCPU0".into(),
            states: states(&[("DOWN", 0), ("IDLE", 500), ("V0P1", 0), ("V1P0", 0)]),
        };
        assert!(cpu_frequency_from(&[idle], &tables).is_none());
        let odd = StateChannel {
            name: "PCPU0".into(),
            states: states(&[
                ("V0P4", 5),
                ("V1P3", 5),
                ("V2P2", 5),
                ("V3P1", 5),
                ("V4P0", 5),
            ]),
        };
        assert!(cpu_frequency_from(&[odd], &tables).is_none());
        assert!(cpu_frequency_from(&[], &tables).is_none());
    }

    /// A core channel with the given `V<n>` residencies (state `V<n>` is table entry `n`) and an idle residency.
    fn core(name: &str, idle: i64, v: &[i64]) -> StateChannel {
        let mut list = vec![("DOWN".to_string(), 0), ("IDLE".to_string(), idle)];
        for (index, residency) in v.iter().enumerate() {
            list.push((format!("V{index}P{}", v.len() - 1 - index), *residency));
        }
        StateChannel {
            name: name.into(),
            states: list,
        }
    }

    /// The tables of a chip with two clusters: two states for the efficiency cores, three for the performance cores.
    fn two_cluster_tables() -> Vec<FreqTable> {
        vec![
            table("voltage-states1-sram", &[1000.0, 2000.0]),
            table("voltage-states5-sram", &[2000.0, 3000.0, 4000.0]),
        ]
    }

    #[test]
    fn cluster_letters_come_from_the_channel_name_prefix() {
        assert_eq!(cluster_letter("ECPU1"), Some('E'));
        assert_eq!(cluster_letter("MCPU00"), Some('M'));
        assert_eq!(cluster_letter("PCPU0"), Some('P'));
        assert_eq!(cluster_letter("EACC_CPU0"), Some('E'));
        assert_eq!(cluster_letter("PACC0_CPU3"), Some('P'));
        assert_eq!(cluster_letter("GPUPH"), None);
        assert_eq!(cluster_letter("XCPU0"), None);
        assert_eq!(cluster_letter("CPU0"), None);
        assert_eq!(cluster_letter(""), None);
    }

    #[test]
    fn two_perf_levels_give_a_residency_weighted_clock_per_cluster() {
        let channels = [
            core("ECPU0", 800, &[100, 100]),
            core("ECPU1", 800, &[0, 200]),
            core("PCPU0", 0, &[0, 0, 300]),
            core("PCPU1", 500, &[0, 0, 0]),
        ];
        // Ranks count from the lowest level, as the core classes do: the efficiency level is 0.
        let levels = [(0u8, 2usize), (1, 2)];
        let classes = class_frequencies_from(&channels, &two_cluster_tables(), &levels, 1, 3100.0);
        // Efficiency: (100*1000 + 100*2000 + 200*2000) / 400 = 1750. Performance: all 300 at 4000.
        assert_eq!(classes.len(), 2);
        assert_eq!(classes[0].0, 0);
        assert!((classes[0].1 - 1750.0).abs() < 1e-3);
        assert_eq!(classes[1].0, 1);
        assert!((classes[1].1 - 4000.0).abs() < 1e-3);
    }

    #[test]
    fn a_lower_cluster_without_activity_has_no_entry() {
        let channels = [core("ECPU0", 900, &[0, 0]), core("PCPU0", 0, &[0, 300, 0])];
        let levels = [(0u8, 1usize), (1, 1)];
        let classes = class_frequencies_from(&channels, &two_cluster_tables(), &levels, 1, 3000.0);
        assert_eq!(classes, vec![(1, 3000.0)]);
    }

    /// An idle performance cluster must not leave the efficiency clock alone in the list: the core would take it as
    /// the performance clock. The list is the one-entry average under the fallback class, as for an unmapped layout.
    #[test]
    fn an_idle_top_cluster_gives_the_average_under_the_fallback_class() {
        let channels = [
            core("ECPU0", 0, &[100, 100]),
            core("PCPU0", 900, &[0, 0, 0]),
        ];
        let tables = two_cluster_tables();
        let (average, _) = cpu_frequency_from(&channels, &tables).unwrap();
        let levels = [(0u8, 1usize), (1, 1)];
        let classes = class_frequencies_from(&channels, &tables, &levels, 1, average);
        assert_eq!(classes, vec![(1, average)]);
        assert!((average - 1500.0).abs() < 1e-3);
    }

    #[test]
    fn one_perf_level_gives_one_entry_with_the_average_as_the_performance_class() {
        let channels = [
            core("PCPU0", 0, &[0, 0, 100]),
            core("PCPU1", 0, &[0, 100, 0]),
        ];
        let tables = two_cluster_tables();
        let (average, _) = cpu_frequency_from(&channels, &tables).unwrap();
        // No levels is a symmetric machine: its single class is the fallback class, 1 on macOS.
        let classes = class_frequencies_from(&channels, &tables, &[], 1, average);
        assert_eq!(classes, vec![(1, 3500.0)]);
        // One reported level behaves the same.
        let one = class_frequencies_from(&channels, &tables, &[(0, 2)], 0, average);
        assert_eq!(one, vec![(0, 3500.0)]);
    }

    #[test]
    fn channel_counts_that_disagree_with_the_levels_fall_back_to_the_average() {
        let channels = [
            core("ECPU0", 0, &[100, 100]),
            core("PCPU0", 0, &[0, 0, 100]),
            core("PCPU1", 0, &[0, 0, 100]),
        ];
        let tables = two_cluster_tables();
        let (average, _) = cpu_frequency_from(&channels, &tables).unwrap();
        // The topology says 2 efficiency and 1 performance cores, but the channels are 1 and 2.
        let classes = class_frequencies_from(&channels, &tables, &[(0, 2), (1, 1)], 1, average);
        assert_eq!(classes, vec![(1, average)]);
        // Three clusters of channels cannot map to two levels either.
        let three = [
            core("ECPU0", 0, &[100, 100]),
            core("MCPU0", 0, &[0, 100, 0]),
            core("PCPU0", 0, &[0, 0, 100]),
        ];
        let (average, _) = cpu_frequency_from(&three, &tables).unwrap();
        let classes = class_frequencies_from(&three, &tables, &[(0, 1), (1, 1)], 1, average);
        assert_eq!(classes, vec![(1, average)]);
    }

    #[test]
    fn channels_with_unknown_names_fall_back_to_the_average() {
        let channels = [
            core("CORE0", 0, &[0, 0, 100]),
            core("CORE1", 0, &[100, 0, 0]),
        ];
        let tables = two_cluster_tables();
        let (average, _) = cpu_frequency_from(&channels, &tables).unwrap();
        let classes = class_frequencies_from(&channels, &tables, &[(0, 1), (1, 1)], 1, average);
        assert_eq!(classes, vec![(1, 3000.0)]);
    }

    #[test]
    fn the_layout_pairs_each_cluster_with_the_level_in_ascending_letter_order() {
        // Three levels with the channel letters E, M and P map to ranks 0, 1 and 2.
        let channels = [
            core("PCPU0", 0, &[0, 0, 100]),
            core("ECPU0", 0, &[100, 0]),
            core("MCPU0", 0, &[0, 100, 0]),
        ];
        let tables = vec![
            table("voltage-states1-sram", &[1000.0, 2000.0]),
            table("voltage-states5-sram", &[2000.0, 3000.0, 4000.0]),
        ];
        let levels = [(0u8, 1usize), (1, 1), (2, 1)];
        let classes = class_frequencies_from(&channels, &tables, &levels, 2, 0.0);
        assert_eq!(classes, vec![(0, 1000.0), (1, 3000.0), (2, 4000.0)]);
    }

    #[test]
    fn gpu_frequency_skips_off_and_maps_p_states() {
        // P1 is entry 0 (0 MHz), P3 is entry 2. The extra state P4 has no entry and is ignored.
        let gpu = table("voltage-states9", &[0.0, 500.0, 1500.0]);
        let channel = StateChannel {
            name: "GPUPH".into(),
            states: states(&[
                ("OFF", 9000),
                ("P1", 100),
                ("P2", 100),
                ("P3", 200),
                ("P4", 50),
            ]),
        };
        let mhz = gpu_frequency_from(&[channel], &gpu).unwrap();
        // (100*0 + 100*500 + 200*1500) / 400 = 875.
        assert!((mhz - 875.0).abs() < 1e-3);
        let off = StateChannel {
            name: "GPUPH".into(),
            states: states(&[("OFF", 9000), ("P1", 0), ("P2", 0)]),
        };
        assert!(gpu_frequency_from(&[off], &gpu).is_none());
    }

    #[test]
    fn energy_units_convert_to_watts() {
        // 174164357 nJ over 0.5 s is 0.348 W.
        let w = watts_from(174_164_357, "nJ", 0.5).unwrap();
        assert!((w - 0.348_328_7).abs() < 1e-4);
        assert!((watts_from(2_000, "mJ", 1.0).unwrap() - 2.0).abs() < 1e-6);
        assert!((watts_from(3_000_000, "uJ", 1.0).unwrap() - 3.0).abs() < 1e-6);
        assert!((watts_from(5, "J", 2.0).unwrap() - 2.5).abs() < 1e-6);
    }

    #[test]
    fn implausible_energy_readings_are_unavailable() {
        assert!(watts_from(-1, "mJ", 1.0).is_none());
        assert!(watts_from(10, "mJ", 0.01).is_none());
        assert!(watts_from(10, "kWh", 1.0).is_none());
        assert!(watts_from(1_000_000_000, "J", 1.0).is_none());
    }

    #[test]
    fn gpu_power_uses_the_gpu_energy_channel_only() {
        let channels = vec![
            SimpleChannel {
                name: "CPU Energy".into(),
                unit: "mJ".into(),
                value: 9_000,
            },
            SimpleChannel {
                name: GPU_ENERGY_CHANNEL.into(),
                unit: "mJ".into(),
                value: 500,
            },
        ];
        assert!((gpu_power_from(&channels, 1.0).unwrap() - 0.5).abs() < 1e-6);
        assert!(gpu_power_from(&channels[..1], 1.0).is_none());
    }

    /// Serializes the tests that read or reset the shared sessions of this module.
    static SESSIONS: Mutex<()> = Mutex::new(());

    /// Releasing the CPU session leaves the GPU session open; the full release closes both. A failed slot
    /// stands for an open one here, since neither needs the hardware.
    #[test]
    fn releasing_the_cpu_session_keeps_the_gpu_session() {
        let _guard = SESSIONS.lock().unwrap_or_else(PoisonError::into_inner);
        *CPU.lock().unwrap_or_else(PoisonError::into_inner) = Slot::Failed;
        *GPU.lock().unwrap_or_else(PoisonError::into_inner) = Slot::Failed;
        release_cpu();
        assert!(matches!(
            *CPU.lock().unwrap_or_else(PoisonError::into_inner),
            Slot::Closed
        ));
        assert!(
            matches!(
                *GPU.lock().unwrap_or_else(PoisonError::into_inner),
                Slot::Failed
            ),
            "the GPU session is not the CPU session's to close"
        );
        *CPU.lock().unwrap_or_else(PoisonError::into_inner) = Slot::Failed;
        release();
        assert!(matches!(
            *CPU.lock().unwrap_or_else(PoisonError::into_inner),
            Slot::Closed
        ));
        assert!(matches!(
            *GPU.lock().unwrap_or_else(PoisonError::into_inner),
            Slot::Closed
        ));
    }

    /// Smoke test: tolerates a machine without IOReport (VM, CI). It may only return `None` or sane
    /// numbers, and it frees what it opened.
    #[test]
    fn live_cpu_frequency_is_sane_or_unavailable() {
        let _guard = SESSIONS.lock().unwrap_or_else(PoisonError::into_inner);
        release();
        // The first call is a baseline. Tests share the module state, so its result is not asserted.
        let _ = cpu_frequency_mhz(&[], 1);
        std::thread::sleep(std::time::Duration::from_millis(200));
        if let Some(clock) = cpu_frequency_mhz(&[], 1) {
            let (avg, max) = (clock.average_mhz, clock.max_mhz);
            assert!(avg > 0.0 && avg <= max && max <= 10_000.0, "{avg} {max}");
            // Without levels the clock is one entry, the average, under the fallback class.
            assert_eq!(clock.classes, vec![(1, avg)]);
        }
        release();
    }

    #[test]
    fn live_gpu_clock_and_power_are_sane_or_unavailable() {
        let _guard = SESSIONS.lock().unwrap_or_else(PoisonError::into_inner);
        release_gpu();
        // The first call is a baseline. Tests share the module state, so its result is not asserted.
        let _ = gpu_clock_power();
        std::thread::sleep(std::time::Duration::from_millis(200));
        if let Some(reading) = gpu_clock_power() {
            if let Some(mhz) = reading.clock_mhz {
                assert!((0.0..=10_000.0).contains(&mhz), "{mhz}");
            }
            if let Some(w) = reading.power_w {
                assert!((0.0..=MAX_PLAUSIBLE_GPU_W as f32).contains(&w), "{w}");
            }
        }
        release_gpu();
    }

    fn simple(name: &str, unit: &str, value: i64) -> SimpleChannel {
        SimpleChannel {
            name: name.to_owned(),
            unit: unit.to_owned(),
            value,
        }
    }

    #[test]
    fn whole_components_are_kept_and_their_parts_are_not() {
        let kept = |name: &str| energy_component(name);
        assert_eq!(kept("CPU Energy").as_deref(), Some("CPU Energy"));
        assert_eq!(kept("ECPU Energy").as_deref(), Some("CPU Energy"));
        assert_eq!(kept("GPU Energy").as_deref(), Some("GPU Energy"));
        assert_eq!(kept("GPU SRAM0").as_deref(), Some("GPU SRAM"));
        assert_eq!(kept("ANE0").as_deref(), Some("ANE"));
        assert_eq!(kept("ANE").as_deref(), Some("ANE"));
        assert_eq!(kept("DRAM0").as_deref(), Some("DRAM"));
        assert_eq!(kept("DISPEXT0").as_deref(), Some("DISP"));
        assert_eq!(kept("DISP0").as_deref(), Some("DISP"));
        assert_eq!(kept("AMCC0").as_deref(), Some("AMCC0"));
        assert_eq!(
            kept("PCIe Port 1 Energy").as_deref(),
            Some("PCIe Port 1 Energy")
        );
        for part in [
            "PACC_0",
            "PACC_3_SRAM",
            "MCPU0_2",
            "MCPU1",
            "MCPM0",
            "PCPU",
            "PCPU2_SRAM",
            "MCPU0DTL0a",
            "PCPUDTL513",
            "GPU0",
            "",
        ] {
            assert_eq!(kept(part), None, "{part}");
        }
    }

    #[test]
    fn component_power_converts_every_unit_and_sums_the_instances() {
        let mut seen = std::collections::HashSet::new();
        let channels = vec![
            simple("CPU Energy", "mJ", 4_000),
            simple("GPU Energy", "nJ", 500_000_000),
            simple("DRAM0", "mJ", 300),
            simple("DRAM1", "uJ", 200_000),
            simple("PCIe Port 0 Energy", "uJ", 1_000_000),
            simple("PACC_0", "mJ", 99_999),
        ];
        let out = components_from(&channels, 2.0, &mut seen);
        let names: Vec<&str> = out.iter().map(|(n, _)| n.as_str()).collect();
        assert_eq!(
            names,
            ["CPU Energy", "GPU Energy", "DRAM", "PCIe Port 0 Energy"]
        );
        let watts: Vec<f32> = out.iter().map(|(_, w)| *w).collect();
        assert!((watts[0] - 2.0).abs() < 1e-6);
        assert!((watts[1] - 0.25).abs() < 1e-6);
        assert!((watts[2] - 0.25).abs() < 1e-6, "0.3 J plus 0.2 J over 2 s");
        assert!((watts[3] - 0.5).abs() < 1e-6);
    }

    #[test]
    fn a_component_that_never_moves_is_not_a_reading() {
        let mut seen = std::collections::HashSet::new();
        let tick = vec![simple("CPU Energy", "mJ", 0), simple("GPU Energy", "nJ", 9)];
        let out = components_from(&tick, 1.0, &mut seen);
        assert_eq!(out.len(), 1);
        assert_eq!(out[0].0, "GPU Energy");
        // After it moved, the component stays listed, with zero watts when it is idle.
        let moving = vec![simple("ANE0", "mJ", 50)];
        assert_eq!(components_from(&moving, 1.0, &mut seen).len(), 1);
        let idle = vec![simple("ANE0", "mJ", 0)];
        let out = components_from(&idle, 1.0, &mut seen);
        assert_eq!(out, vec![("ANE".to_owned(), 0.0)]);
    }

    #[test]
    fn a_counter_reset_or_an_unknown_unit_drops_the_component_for_that_tick() {
        let mut seen = std::collections::HashSet::new();
        let channels = vec![
            simple("CPU Energy", "mJ", -5),
            simple("GPU Energy", "kWh", 5),
            simple("ANE0", "mJ", 100),
        ];
        let out = components_from(&channels, 1.0, &mut seen);
        assert_eq!(out.len(), 1);
        assert_eq!(out[0].0, "ANE");
        // One bad instance drops the whole component, never a partial sum.
        let mut seen = std::collections::HashSet::new();
        let channels = vec![simple("DRAM0", "mJ", 100), simple("DRAM1", "mJ", -1)];
        assert!(components_from(&channels, 1.0, &mut seen).is_empty());
    }

    #[test]
    fn a_short_interval_or_an_absurd_power_gives_no_component() {
        let mut seen = std::collections::HashSet::new();
        let channels = vec![simple("CPU Energy", "mJ", 1_000)];
        assert!(components_from(&channels, 0.01, &mut seen).is_empty());
        let huge = vec![simple("CPU Energy", "J", 1_000_000)];
        assert!(components_from(&huge, 1.0, &mut seen).is_empty());
    }

    /// Smoke test: tolerates a machine without the energy components (VM, CI). Each one has a name and a plausible power.
    #[test]
    fn live_energy_components_are_sane_or_unavailable() {
        release_energy();
        // The first call is a baseline. Tests share the module state, so its result is not asserted.
        let _ = energy_components();
        std::thread::sleep(std::time::Duration::from_millis(300));
        match energy_components() {
            None => eprintln!("skipped: no energy components on this machine"),
            Some(components) => {
                for (name, watts) in &components {
                    assert!(!name.is_empty());
                    assert!(
                        (0.0..=MAX_PLAUSIBLE_GPU_W as f32).contains(watts),
                        "{name} {watts}"
                    );
                }
            }
        }
        release_energy();
    }

    /// A probe that prints the frequency tables of this machine. Run with
    /// `cargo test -p vitalis-sensors --lib live_tables_are_listed -- --ignored --nocapture`.
    #[test]
    #[ignore = "probe: prints the frequency tables of this machine"]
    fn live_tables_are_listed() {
        for table in load_freq_tables() {
            println!(
                "{}: {} entries, {:?}..{:?} MHz",
                table.key,
                table.mhz.len(),
                table.mhz.first(),
                table.mhz.last()
            );
        }
    }

    /// The channel filter keeps exactly the named channel, and leaves the original dictionary alone.
    /// Tolerates a machine without the `Energy Model` group (VM, CI).
    #[test]
    fn live_channel_filter_keeps_only_the_named_channel() {
        let Some(api) = api() else { return };
        let group = sys::cf_string(ENERGY_GROUP).unwrap();
        // SAFETY: the group string is valid and the other arguments are null or zero.
        let Some(all) = Cf::new(unsafe {
            (api.copy_channels_in_group)(group.as_ptr(), std::ptr::null(), 0, 0, 0)
        }) else {
            return;
        };
        let count = |dict: &Cf| {
            // SAFETY: `dict` is a valid channel dictionary that outlives the borrowed array.
            unsafe { sys::array_items(sys::dict_value(dict.as_ptr(), CHANNELS_KEY)).len() }
        };
        let before = count(&all);
        match only_channel(api, &all, GPU_ENERGY_CHANNEL) {
            Some(one) => {
                assert_eq!(count(&one), 1);
                assert!(before > 1);
            }
            None => eprintln!("skipped: no {GPU_ENERGY_CHANNEL} channel on this machine"),
        }
        assert_eq!(count(&all), before);
        assert!(only_channel(api, &all, "No Such Channel").is_none());
    }
}
