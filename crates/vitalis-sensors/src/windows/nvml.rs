//! NVIDIA board power from NVML, the management library of the installed display driver (architecture
//! Decision 3).
//!
//! `nvml.dll` is never shipped. It is loaded from `System32` with `LOAD_LIBRARY_SEARCH_SYSTEM32` on the first
//! read, which happens only while `GPU_DETAIL` or `ENERGY` is wanted. The first tick that wants neither shuts
//! NVML down and unloads the library (`release`). A machine without the library, or a failed `nvmlInit`, stays
//! unavailable until the release, so the library is not tried again on every tick. Each device is identified by
//! its PCI bus, device and function, and `gpu.rs` matches it to the adapter with the same address. The watts are
//! the milliwatts of `nvmlDeviceGetPowerUsage` divided by 1000.

use std::ffi::c_void;
use std::iter::once;

use windows_sys::Win32::Foundation::{FreeLibrary, FARPROC, HMODULE};
use windows_sys::Win32::System::LibraryLoader::{
    GetProcAddress, LoadLibraryExW, LOAD_LIBRARY_SEARCH_SYSTEM32,
};

/// A PCI address as the GPU sampler keys it: bus, device and function numbers.
pub(super) type PciAddress = (u32, u32, u32);

/// The NVML status of a successful call (`NVML_SUCCESS`).
const NVML_SUCCESS: u32 = 0;
/// Devices read from one library load. A machine has a few GPUs; the cap bounds the work of one load.
const MAX_DEVICES: u32 = 16;

/// The NVML calls that Vitalis makes. A failed call gives its NVML status. `Device` is an opaque device handle,
/// valid from `handle_by_index` until `shutdown`.
pub(super) trait NvmlApi {
    type Device: Copy;

    /// Initialises NVML.
    fn init(&mut self) -> Result<(), u32>;
    /// The number of devices.
    fn device_count(&mut self) -> Result<u32, u32>;
    /// The handle of the device at `index`.
    fn handle_by_index(&mut self, index: u32) -> Result<Self::Device, u32>;
    /// The PCI bus, device and function of a device.
    fn pci_address(&mut self, device: Self::Device) -> Result<PciAddress, u32>;
    /// The power draw of a device in milliwatts.
    fn power_mw(&mut self, device: Self::Device) -> Result<u32, u32>;
    /// Shuts NVML down. It is called once after each successful `init`.
    fn shutdown(&mut self);
}

/// The state of the reader. The library is loaded and initialised only in `Open`.
enum State<A: NvmlApi> {
    /// Not loaded. The next `read` loads it.
    Closed,
    /// Initialised, with every device that answered and its PCI address.
    Open {
        api: A,
        devices: Vec<(A::Device, PciAddress)>,
    },
    /// The library is missing, or `nvmlInit` failed. Nothing is retried until `release`.
    Unavailable,
}

/// Reads the power of the NVIDIA devices. The library is loaded on the first read after a release, and the
/// result of that load is kept until the next release.
pub(super) struct NvmlPower<A: NvmlApi> {
    /// Loads the library. It returns `None` when the library is missing.
    load: Box<dyn FnMut() -> Option<A>>,
    state: State<A>,
}

impl<A: NvmlApi> NvmlPower<A> {
    /// A reader that loads the library with `load` on its first read.
    pub(super) fn with_loader(load: Box<dyn FnMut() -> Option<A>>) -> Self {
        NvmlPower {
            load,
            state: State::Closed,
        }
    }

    /// The power of each device in watts, with its PCI address. The library is loaded on the first call after
    /// a release. The result is empty when the library is unavailable, and it leaves out a device that does not
    /// answer on this tick.
    pub(super) fn read(&mut self) -> Vec<(PciAddress, f32)> {
        if matches!(self.state, State::Closed) {
            self.state = self.open();
        }
        match &mut self.state {
            State::Open { api, devices } => devices
                .iter()
                .filter_map(|&(device, address)| {
                    let milliwatts = api.power_mw(device).ok()?;
                    Some((address, milliwatts as f32 / 1000.0))
                })
                .collect(),
            State::Closed | State::Unavailable => Vec::new(),
        }
    }

    /// Shuts NVML down and unloads the library. The next `read` loads it again.
    pub(super) fn release(&mut self) {
        if let State::Open { api, .. } = &mut self.state {
            api.shutdown();
        }
        // Dropping the open state unloads the library. A missing or failed library has nothing left to release.
        self.state = State::Closed;
    }

    /// True while nothing is loaded and nothing is kept.
    #[cfg(test)]
    pub(super) fn is_closed(&self) -> bool {
        matches!(self.state, State::Closed)
    }

    /// Loads and initialises the library and lists its devices.
    fn open(&mut self) -> State<A> {
        let Some(mut api) = (self.load)() else {
            return State::Unavailable;
        };
        if api.init().is_err() {
            // The library is dropped here, which unloads it. Nothing is tried again until `release`.
            return State::Unavailable;
        }
        let devices = list_devices(&mut api);
        State::Open { api, devices }
    }
}

impl<A: NvmlApi> Drop for NvmlPower<A> {
    fn drop(&mut self) {
        // An open session is shut down here, so that a reader that goes away does not leave NVML initialised.
        self.release();
    }
}

impl NvmlPower<NvmlDll> {
    /// The reader of the display driver's `nvml.dll`, loaded on the first read.
    pub(super) fn system() -> Self {
        NvmlPower::with_loader(Box::new(NvmlDll::load))
    }
}

/// The devices of an initialised library, each with its PCI address. A device that does not answer is left out,
/// and at most `MAX_DEVICES` are listed.
fn list_devices<A: NvmlApi>(api: &mut A) -> Vec<(A::Device, PciAddress)> {
    let Ok(count) = api.device_count() else {
        return Vec::new();
    };
    (0..count.min(MAX_DEVICES))
        .filter_map(|index| {
            let device = api.handle_by_index(index).ok()?;
            let address = api.pci_address(device).ok()?;
            Some((device, address))
        })
        .collect()
}

/// Turns an NVML status into a `Result`: zero is success, and any other value is the failure.
fn nvml_result(status: u32) -> Result<(), u32> {
    if status == NVML_SUCCESS {
        Ok(())
    } else {
        Err(status)
    }
}

/// The bus, device and function numbers of a PCI bus id text `DDDDDDDD:BB:DD.F`, whose fields are hexadecimal.
/// `None` when the text does not have that shape.
fn parse_bus_id(text: &str) -> Option<PciAddress> {
    let (_domain, rest) = text.split_once(':')?;
    let (bus, rest) = rest.split_once(':')?;
    let (device, function) = rest.split_once('.')?;
    Some((
        u32::from_str_radix(bus, 16).ok()?,
        u32::from_str_radix(device, 16).ok()?,
        u32::from_str_radix(function, 16).ok()?,
    ))
}

/// The text of a NUL-terminated NVML buffer, without the NUL and whatever follows it. Empty when it is not UTF-8.
fn bus_id_text(buffer: &[u8]) -> &str {
    let end = buffer
        .iter()
        .position(|&byte| byte == 0)
        .unwrap_or(buffer.len());
    std::str::from_utf8(&buffer[..end]).unwrap_or("")
}

/// `nvmlPciInfo_t`. Only the bus and device numbers and the bus id text are read; the other fields keep the
/// layout exact.
#[allow(dead_code)]
#[repr(C)]
#[derive(Default)]
struct NvmlPciInfo {
    bus_id_legacy: [u8; 16],
    domain: u32,
    bus: u32,
    device: u32,
    pci_device_id: u32,
    pci_sub_system_id: u32,
    bus_id: [u8; 32],
}

const _: () = assert!(size_of::<NvmlPciInfo>() == 68);

type InitFn = unsafe extern "system" fn() -> u32;
type ShutdownFn = unsafe extern "system" fn() -> u32;
type DeviceCountFn = unsafe extern "system" fn(*mut u32) -> u32;
type HandleByIndexFn = unsafe extern "system" fn(u32, *mut *mut c_void) -> u32;
type PciInfoFn = unsafe extern "system" fn(*mut c_void, *mut NvmlPciInfo) -> u32;
type PowerUsageFn = unsafe extern "system" fn(*mut c_void, *mut u32) -> u32;

/// A loaded module. The module is unloaded when the value is dropped.
struct Module(HMODULE);

impl Module {
    /// Loads `nvml.dll` from `System32`. `None` when the display driver's library is not installed.
    fn load_nvml() -> Option<Module> {
        let name: Vec<u16> = "nvml.dll".encode_utf16().chain(once(0)).collect();
        // SAFETY: `name` is a NUL-terminated UTF-16 string that lives across the call. With
        // LOAD_LIBRARY_SEARCH_SYSTEM32 the library is searched in System32 only.
        let module = unsafe {
            LoadLibraryExW(
                name.as_ptr(),
                std::ptr::null_mut(),
                LOAD_LIBRARY_SEARCH_SYSTEM32,
            )
        };
        (!module.is_null()).then_some(Module(module))
    }
}

impl Drop for Module {
    fn drop(&mut self) {
        // SAFETY: the handle came from LoadLibraryExW, and it is freed only here, once.
        unsafe { FreeLibrary(self.0) };
    }
}

/// The export `name` of `module`, as the function pointer type `F`. `None` when the module does not export it.
fn export<F>(module: &Module, name: &[u8]) -> Option<F> {
    // SAFETY: `module.0` is a loaded module, and `name` is a NUL-terminated ASCII name that lives across the call.
    let proc: FARPROC = unsafe { GetProcAddress(module.0, name.as_ptr()) };
    let proc = proc?;
    // SAFETY: `F` is one of the `unsafe extern "system"` function pointer types of this module, and `proc` is a
    // function pointer of the same size. The name selects the export whose signature NVML documents for `F`.
    Some(unsafe { std::mem::transmute_copy(&proc) })
}

/// The NVML functions of the loaded `nvml.dll`. The library stays loaded while the value lives.
pub(super) struct NvmlDll {
    init_fn: InitFn,
    shutdown_fn: ShutdownFn,
    device_count_fn: DeviceCountFn,
    handle_by_index_fn: HandleByIndexFn,
    pci_info_fn: PciInfoFn,
    power_usage_fn: PowerUsageFn,
    /// Declared last, so that the library is unloaded after the function pointers are no longer used.
    _module: Module,
}

impl NvmlDll {
    /// Loads the display driver's `nvml.dll` and resolves its six functions. `None` when the library or one of
    /// the functions is missing, so that a partial library is never used.
    fn load() -> Option<NvmlDll> {
        let module = Module::load_nvml()?;
        Some(NvmlDll {
            init_fn: export(&module, b"nvmlInit_v2\0")?,
            shutdown_fn: export(&module, b"nvmlShutdown\0")?,
            device_count_fn: export(&module, b"nvmlDeviceGetCount_v2\0")?,
            handle_by_index_fn: export(&module, b"nvmlDeviceGetHandleByIndex_v2\0")?,
            pci_info_fn: export(&module, b"nvmlDeviceGetPciInfo_v3\0")?,
            power_usage_fn: export(&module, b"nvmlDeviceGetPowerUsage\0")?,
            _module: module,
        })
    }
}

impl NvmlApi for NvmlDll {
    type Device = *mut c_void;

    fn init(&mut self) -> Result<(), u32> {
        // SAFETY: the function was resolved from `_module`, which this value keeps loaded.
        nvml_result(unsafe { (self.init_fn)() })
    }

    fn device_count(&mut self) -> Result<u32, u32> {
        let mut count = 0u32;
        // SAFETY: `count` is a valid u32 that the call writes once.
        nvml_result(unsafe { (self.device_count_fn)(&mut count) })?;
        Ok(count)
    }

    fn handle_by_index(&mut self, index: u32) -> Result<*mut c_void, u32> {
        let mut device: *mut c_void = std::ptr::null_mut();
        // SAFETY: `device` is a valid pointer slot that the call writes once.
        nvml_result(unsafe { (self.handle_by_index_fn)(index, &mut device) })?;
        Ok(device)
    }

    fn pci_address(&mut self, device: *mut c_void) -> Result<PciAddress, u32> {
        let mut info = NvmlPciInfo::default();
        // SAFETY: `device` came from `handle_by_index` of this library, and `info` has the layout of
        // `nvmlPciInfo_t` that the call writes.
        nvml_result(unsafe { (self.pci_info_fn)(device, &mut info) })?;
        // The bus and device numbers are in the structure; the function number is only in the bus id text.
        let function = parse_bus_id(bus_id_text(&info.bus_id)).map_or(0, |(_, _, f)| f);
        Ok((info.bus, info.device, function))
    }

    fn power_mw(&mut self, device: *mut c_void) -> Result<u32, u32> {
        let mut milliwatts = 0u32;
        // SAFETY: `device` came from `handle_by_index` of this library, and `milliwatts` is a valid u32 that the
        // call writes once.
        nvml_result(unsafe { (self.power_usage_fn)(device, &mut milliwatts) })?;
        Ok(milliwatts)
    }

    fn shutdown(&mut self) {
        // SAFETY: the callers shut NVML down only after a successful `init`, and the library stays loaded here.
        unsafe { (self.shutdown_fn)() };
    }
}

#[cfg(test)]
mod tests {
    use std::cell::{Cell, RefCell};
    use std::rc::Rc;

    use super::*;

    /// The NVML status that the fake gives for an unknown device or index.
    const NOT_FOUND: u32 = 1;

    /// A fake library. Every load, init and shutdown is recorded in `events`, which the clones share.
    #[derive(Clone, Default)]
    struct FakeNvml {
        /// The status that `init` returns. Zero is success.
        init_status: u32,
        /// The PCI address and the milliwatts of each device, in index order.
        devices: Vec<(PciAddress, u32)>,
        events: Rc<RefCell<Vec<&'static str>>>,
    }

    impl NvmlApi for FakeNvml {
        type Device = usize;

        fn init(&mut self) -> Result<(), u32> {
            self.events.borrow_mut().push("init");
            nvml_result(self.init_status)
        }

        fn device_count(&mut self) -> Result<u32, u32> {
            Ok(self.devices.len() as u32)
        }

        fn handle_by_index(&mut self, index: u32) -> Result<usize, u32> {
            let index = index as usize;
            if index < self.devices.len() {
                Ok(index)
            } else {
                Err(NOT_FOUND)
            }
        }

        fn pci_address(&mut self, device: usize) -> Result<PciAddress, u32> {
            self.devices
                .get(device)
                .map(|&(address, _)| address)
                .ok_or(NOT_FOUND)
        }

        fn power_mw(&mut self, device: usize) -> Result<u32, u32> {
            self.devices
                .get(device)
                .map(|&(_, milliwatts)| milliwatts)
                .ok_or(NOT_FOUND)
        }

        fn shutdown(&mut self) {
            self.events.borrow_mut().push("shutdown");
        }
    }

    /// A loader that hands out copies of `fake` and records each load in its event log.
    fn loader_of(fake: FakeNvml) -> Box<dyn FnMut() -> Option<FakeNvml>> {
        Box::new(move || {
            fake.events.borrow_mut().push("load");
            Some(fake.clone())
        })
    }

    impl<A: NvmlApi> NvmlPower<A> {
        fn is_open(&self) -> bool {
            matches!(self.state, State::Open { .. })
        }

        fn is_unavailable(&self) -> bool {
            matches!(self.state, State::Unavailable)
        }
    }

    fn assert_watts(actual: f32, expected: f32) {
        assert!(
            (actual - expected).abs() < 1e-3,
            "{actual} W is not {expected} W"
        );
    }

    #[test]
    fn milliwatts_become_watts() {
        let fake = FakeNvml {
            devices: vec![((1, 0, 0), 212_345), ((2, 0, 0), 60_000)],
            ..FakeNvml::default()
        };
        let mut power = NvmlPower::<FakeNvml>::with_loader(loader_of(fake));
        let readings = power.read();
        assert_eq!(readings.len(), 2);
        assert_eq!(readings[0].0, (1, 0, 0));
        assert_watts(readings[0].1, 212.345);
        assert_eq!(readings[1].0, (2, 0, 0));
        assert_watts(readings[1].1, 60.0);
    }

    #[test]
    fn a_failed_init_is_kept_until_release() {
        let fake = FakeNvml {
            init_status: 3,
            devices: vec![((1, 0, 0), 1_000)],
            ..FakeNvml::default()
        };
        let events = fake.events.clone();
        let mut power = NvmlPower::<FakeNvml>::with_loader(loader_of(fake));
        assert!(power.read().is_empty());
        assert!(power.read().is_empty());
        assert!(power.read().is_empty());
        assert!(power.is_unavailable());
        assert_eq!(
            *events.borrow(),
            ["load", "init"],
            "init is tried once, not on each tick"
        );

        // A failed init has nothing to shut down, and the next read after the release tries again.
        power.release();
        assert!(power.read().is_empty());
        assert_eq!(*events.borrow(), ["load", "init", "load", "init"]);
    }

    #[test]
    fn a_missing_library_gives_no_devices_and_is_not_retried() {
        let loads = Rc::new(Cell::new(0));
        let counter = loads.clone();
        let mut power = NvmlPower::<FakeNvml>::with_loader(Box::new(move || {
            counter.set(counter.get() + 1);
            None
        }));
        assert!(power.read().is_empty());
        assert!(power.read().is_empty());
        assert!(power.is_unavailable());
        assert_eq!(loads.get(), 1, "the missing library is looked for once");
    }

    #[test]
    fn release_shuts_nvml_down_and_the_next_read_opens_it_again() {
        let fake = FakeNvml {
            devices: vec![((1, 0, 0), 60_000)],
            ..FakeNvml::default()
        };
        let events = fake.events.clone();
        let mut power = NvmlPower::<FakeNvml>::with_loader(loader_of(fake));
        assert_eq!(power.read().len(), 1);
        assert!(power.is_open());
        assert_eq!(power.read().len(), 1);
        assert_eq!(
            *events.borrow(),
            ["load", "init"],
            "an open library is not loaded again"
        );

        power.release();
        assert!(!power.is_open());
        assert_eq!(power.read().len(), 1);
        assert!(power.is_open());
        assert_eq!(
            *events.borrow(),
            ["load", "init", "shutdown", "load", "init"]
        );
    }

    #[test]
    fn dropping_an_open_reader_shuts_nvml_down_once() {
        let fake = FakeNvml {
            devices: vec![((1, 0, 0), 60_000)],
            ..FakeNvml::default()
        };
        let events = fake.events.clone();
        let mut power = NvmlPower::<FakeNvml>::with_loader(loader_of(fake));
        assert_eq!(power.read().len(), 1);
        drop(power);
        assert_eq!(
            *events.borrow(),
            ["load", "init", "shutdown"],
            "the open library is shut down on drop"
        );
    }

    #[test]
    fn dropping_a_reader_that_never_opened_calls_nothing() {
        let fake = FakeNvml::default();
        let events = fake.events.clone();
        let power = NvmlPower::<FakeNvml>::with_loader(loader_of(fake));
        drop(power);
        assert!(events.borrow().is_empty(), "no load and no shutdown");
    }

    #[test]
    fn bus_id_text_gives_bus_device_and_function() {
        assert_eq!(parse_bus_id("00000000:01:00.0"), Some((1, 0, 0)));
        assert_eq!(parse_bus_id("00000000:0A:1F.3"), Some((10, 31, 3)));
        assert_eq!(parse_bus_id("not a bus id"), None);
    }

    #[test]
    fn the_bus_id_buffer_stops_at_its_first_nul() {
        let mut buffer = [0u8; 32];
        buffer[..16].copy_from_slice(b"00000000:01:00.0");
        buffer[20] = b'x';
        assert_eq!(bus_id_text(&buffer), "00000000:01:00.0");
    }
}
