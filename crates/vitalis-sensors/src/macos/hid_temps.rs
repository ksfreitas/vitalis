//! Temperature sensors from the private IOHIDEventSystemClient API (ADR 0007).
//!
//! This file uses private Apple interfaces under ADR 0007 and follows its fail-closed rule: when the
//! client, the services or an event is not available, the call returns `None` (or leaves the sensor
//! out). It never invents a value and never reports zero.
//!
//! The private IOKit symbols are loaded with `dlopen` and `dlsym`, not linked, so the crate builds and
//! starts on a macOS that no longer has them.
//!
//! The services are the HID devices with primary usage page `0xff00` and primary usage `5` (Apple's
//! temperature sensors). Each one has a `Product` property with its name and, for event type 15
//! (`kIOHIDEventTypeTemperature`), a float field `15 << 16` (`kIOHIDEventFieldTemperatureLevel`) with
//! the temperature in degrees Celsius. On the development machine (Apple M5 Pro, macOS 27) a service
//! with no valid reading reports about -9201, and a few services (`als-temp*`) return no event. This
//! module keeps only the die sensors (`thermal::is_cpu_die_sensor` and `thermal::is_gpu_sensor`) and only
//! the readings that are plausible for a die (`thermal::is_plausible`). The storage sensors (`NAND CH<n>
//! temp`, the internal SSD) are kept too, and are read only for the Disk panel.
//!
//! A name whose services give no plausible reading in a pass is rejected for [`RETRY_AFTER`]: it is not read
//! on each tick, and it is read again when that delay has passed, so an implausible reading does not silence the
//! sensor until the client closes.
//!
//! Cost model: one `IOHIDServiceClientCopyEvent` is a synchronous round trip to the sensor hardware. The call
//! cost is the same for any client type and for a repeated read of one service, so the only lever is how many
//! services are read (measured cost: see specs/archived/vitalis-system-monitor/validation/macos-sources-spike.md).
//! Several services share a name (three on the development machine, one per PMU). To keep the cost per
//! tick low, the client reads only ONE service per name: the first time a name is wanted, all of its
//! services are read once, the one with the highest plausible reading (the first one on a tie) becomes
//! the reader of that name, and the others are released. This is the per-name maximum at that moment,
//! so a later reading can differ from the old merged maximum by about 1 degree. The name filter keeps 43
//! of the 78 services of that Mac (14 die names and the storage name) and never reads `tdev*`, `tcal`,
//! battery or `als-temp*`, and each call reads only the names that the caller's filter wants, so the
//! storage name is read only for the Disk panel.
//!
//! A chosen reader that fails later is skipped for that call. When more than half of the chosen readers
//! read in a call fail, the client is dropped and the next call discovers the services again.
//!
//! The client and its services are created lazily by the first read and kept until [`close`], so a
//! source that is wanted over many ticks does not rebuild them on every tick.

use std::ffi::CStr;
use std::sync::{Mutex, OnceLock, PoisonError};
use std::time::{Duration, Instant};

use super::ioreport::sys::{self, CFTypeRef, Cf};
use super::thermal::{is_cpu_die_sensor, is_gpu_sensor, is_plausible, is_storage_sensor};

const IOKIT_PATH: &CStr = c"/System/Library/Frameworks/IOKit.framework/IOKit";
const USAGE_PAGE_KEY: &str = "PrimaryUsagePage";
const USAGE_KEY: &str = "PrimaryUsage";
const USAGE_PAGE_APPLE_VENDOR: i32 = 0xff00;
const USAGE_TEMPERATURE_SENSOR: i32 = 5;
const PRODUCT_KEY: &str = "Product";
/// `kIOHIDEventTypeTemperature`.
const EVENT_TYPE_TEMPERATURE: i64 = 15;
/// `kIOHIDEventFieldTemperatureLevel`.
const EVENT_FIELD_TEMPERATURE_LEVEL: i32 = 15 << 16;
/// How long to wait after a discovery that found nothing usable before trying again.
const RETRY_AFTER: Duration = Duration::from_secs(30);

type ClientCreate = unsafe extern "C" fn(CFTypeRef) -> CFTypeRef;
type ClientSetMatching = unsafe extern "C" fn(CFTypeRef, CFTypeRef) -> i32;
type ClientCopyServices = unsafe extern "C" fn(CFTypeRef) -> CFTypeRef;
type ServiceCopyProperty = unsafe extern "C" fn(CFTypeRef, CFTypeRef) -> CFTypeRef;
type ServiceCopyEvent = unsafe extern "C" fn(CFTypeRef, i64, i32, i64) -> CFTypeRef;
type EventGetFloat = unsafe extern "C" fn(CFTypeRef, i32) -> f64;

/// The private functions this module uses, resolved once.
struct Api {
    client_create: ClientCreate,
    client_set_matching: ClientSetMatching,
    client_copy_services: ClientCopyServices,
    service_copy_property: ServiceCopyProperty,
    service_copy_event: ServiceCopyEvent,
    event_get_float: EventGetFloat,
}

impl Api {
    /// Loads every symbol. `None` when the library or any one symbol is missing.
    fn load() -> Option<Api> {
        let library = sys::open_library(IOKIT_PATH)?;
        // SAFETY: each type alias above matches the signature of the symbol it is loaded for, as
        // reverse-engineered for ADR 0007 and checked on the development machine.
        unsafe {
            Some(Api {
                client_create: sys::symbol(library, c"IOHIDEventSystemClientCreate")?,
                client_set_matching: sys::symbol(library, c"IOHIDEventSystemClientSetMatching")?,
                client_copy_services: sys::symbol(library, c"IOHIDEventSystemClientCopyServices")?,
                service_copy_property: sys::symbol(library, c"IOHIDServiceClientCopyProperty")?,
                service_copy_event: sys::symbol(library, c"IOHIDServiceClientCopyEvent")?,
                event_get_float: sys::symbol(library, c"IOHIDEventGetFloatValue")?,
            })
        }
    }
}

/// The resolved API, or `None` when this macOS does not provide it. Resolved once per process.
fn api() -> Option<&'static Api> {
    static API: OnceLock<Option<Api>> = OnceLock::new();
    API.get_or_init(Api::load).as_ref()
}

/// True for the names of the sensors that this module keeps: processor die, GPU and storage (`NAND CH<n> temp`)
/// sensors. The storage sensors are only read when a caller's filter asks for them (the Disk panel).
fn is_kept_sensor(name: &str) -> bool {
    is_cpu_die_sensor(name) || is_gpu_sensor(name) || is_storage_sensor(name)
}

/// True when more than half of the chosen readers that were read failed, so the service list is
/// probably stale and has to be discovered again. Nothing read means nothing failed.
fn should_rediscover(chosen_read: usize, chosen_failed: usize) -> bool {
    chosen_read > 0 && chosen_failed * 2 > chosen_read
}

/// True once a failed discovery is old enough to be tried again.
fn retry_due(since_failure: Duration) -> bool {
    since_failure >= RETRY_AFTER
}

/// The service that reads one sensor name.
enum Reader {
    /// Every service of the name, not read yet. The first wanted read picks the winner.
    Unchecked(Vec<Cf>),
    /// The one service that is read on every call.
    Chosen(Cf),
    /// No service had a plausible reading in the last pass. The services are kept, and they are read again
    /// once [`RETRY_AFTER`] has passed since `since`.
    Rejected { group: Vec<Cf>, since: Instant },
}

/// One sensor name and its reader.
struct Tracked {
    name: String,
    reader: Reader,
}

/// What one pass over the kept names found.
struct Pass {
    readings: Vec<(String, f32)>,
    /// Chosen readers that were read in this pass, and how many of them failed.
    chosen_read: usize,
    chosen_failed: usize,
}

/// An open client with the readers of its die sensors.
struct Client {
    // Declared first so that the services are released before the client that produced them.
    tracked: Vec<Tracked>,
    _client: Cf,
}

enum Slot {
    /// No client. The next read creates one.
    Closed,
    /// Discovery found nothing usable, at the given time. The next read after `RETRY_AFTER` tries again.
    Failed(Instant),
    Open(Client),
}

static CLIENT: Mutex<Slot> = Mutex::new(Slot::Closed);

/// The index of the highest reading, or `None` when no reading is valid. The first one wins a tie.
fn pick_winner(readings: &[Option<f32>]) -> Option<usize> {
    let mut best: Option<(usize, f32)> = None;
    for (index, reading) in readings.iter().enumerate() {
        if let Some(celsius) = *reading {
            if best.map_or(true, |(_, highest)| celsius > highest) {
                best = Some((index, celsius));
            }
        }
    }
    best.map(|(index, _)| index)
}

impl Client {
    /// Creates the client and groups the services whose name is a die sensor by name, in the order the
    /// names first appear. Reads no temperature.
    fn open(api: &Api) -> Option<Client> {
        let matching = sys::int_dictionary(&[
            (USAGE_PAGE_KEY, USAGE_PAGE_APPLE_VENDOR),
            (USAGE_KEY, USAGE_TEMPERATURE_SENSOR),
        ])?;
        // SAFETY: a null allocator selects the default one.
        let client = Cf::new(unsafe { (api.client_create)(std::ptr::null()) })?;
        // SAFETY: both objects are valid. The call copies what it needs from the dictionary.
        unsafe { (api.client_set_matching)(client.as_ptr(), matching.as_ptr()) };
        // SAFETY: `client` is valid. The returned array is owned by us.
        let services = Cf::new(unsafe { (api.client_copy_services)(client.as_ptr()) })?;
        let product = sys::cf_string(PRODUCT_KEY)?;
        let mut tracked: Vec<Tracked> = Vec::new();
        // SAFETY: `services` is a valid CFArray that outlives the borrowed items, and every item is a
        // service client that the property call accepts. Each returned name is owned and freed here,
        // and each kept service gets its own reference, so it outlives the array.
        unsafe {
            for service in sys::array_items(services.as_ptr()) {
                let Some(name) = Cf::new((api.service_copy_property)(service, product.as_ptr()))
                    .and_then(|name| sys::string_value(name.as_ptr()))
                else {
                    continue;
                };
                if !is_kept_sensor(&name) {
                    continue;
                }
                let Some(service) = Cf::retain(service) else {
                    continue;
                };
                match tracked.iter_mut().find(|known| known.name == name) {
                    Some(Tracked {
                        reader: Reader::Unchecked(group),
                        ..
                    }) => group.push(service),
                    _ => tracked.push(Tracked {
                        name,
                        reader: Reader::Unchecked(vec![service]),
                    }),
                }
            }
        }
        if tracked.is_empty() {
            return None;
        }
        Some(Client {
            tracked,
            _client: client,
        })
    }

    /// Reads the names that `wanted` accepts. A name read for the first time reads all of its services and keeps
    /// the winner. `read_raw` gives the temperature of one service, and only a plausible one is used. A rejected
    /// name is read again once its delay has passed.
    fn read(&mut self, read_raw: &dyn Fn(&Cf) -> Option<f32>, wanted: fn(&str) -> bool) -> Pass {
        let plausible = |service: &Cf| read_raw(service).filter(|celsius| is_plausible(*celsius));
        let mut pass = Pass {
            readings: Vec::new(),
            chosen_read: 0,
            chosen_failed: 0,
        };
        for tracked in &mut self.tracked {
            if !wanted(&tracked.name) {
                continue;
            }
            let celsius = match &mut tracked.reader {
                Reader::Rejected { since, .. } if !retry_due(since.elapsed()) => None,
                Reader::Chosen(service) => {
                    let celsius = plausible(service);
                    pass.chosen_read += 1;
                    pass.chosen_failed += usize::from(celsius.is_none());
                    celsius
                }
                Reader::Unchecked(group) | Reader::Rejected { group, .. } => {
                    let mut group = std::mem::take(group);
                    let readings: Vec<Option<f32>> = group.iter().map(&plausible).collect();
                    match pick_winner(&readings) {
                        Some(index) => {
                            tracked.reader = Reader::Chosen(group.swap_remove(index));
                            readings[index]
                        }
                        None => {
                            tracked.reader = Reader::Rejected {
                                group,
                                since: Instant::now(),
                            };
                            None
                        }
                    }
                }
            };
            if let Some(celsius) = celsius {
                pass.readings.push((tracked.name.clone(), celsius));
            }
        }
        pass
    }

    /// True when every name has been rejected, so nothing is left to read.
    fn is_exhausted(&self) -> bool {
        self.tracked
            .iter()
            .all(|tracked| matches!(tracked.reader, Reader::Rejected { .. }))
    }
}

/// The temperature of one service in Celsius, or `None` when it has no event or a non-finite value.
///
/// # Safety
/// `service` must be a valid IOHIDServiceClient.
unsafe fn read_service(api: &Api, service: &Cf) -> Option<f32> {
    // SAFETY: `service` is valid by the caller's contract. The event is owned by us and freed on drop.
    let event = Cf::new((api.service_copy_event)(
        service.as_ptr(),
        EVENT_TYPE_TEMPERATURE,
        0,
        0,
    ))?;
    // SAFETY: `event` is a valid temperature event, and the field is its temperature level.
    let celsius = (api.event_get_float)(event.as_ptr(), EVENT_FIELD_TEMPERATURE_LEVEL);
    finite_celsius(celsius)
}

/// The value as `f32`, or `None` when it is not a finite number.
fn finite_celsius(value: f64) -> Option<f32> {
    value.is_finite().then_some(value as f32)
}

/// Every die sensor with a plausible reading, as its name and degrees Celsius.
///
/// Each name appears once, with the reading of its chosen service (see the module documentation). `None` when the private API, the client or the services are not
/// available, or when no sensor returned a plausible value.
pub fn read_temperatures() -> Option<Vec<(String, f32)>> {
    read_where(|_| true)
}

/// Like [`read_temperatures`], but reads only the services whose name `wanted` accepts, so a caller that
/// wants one kind of sensor does not pay for the others. `None` when nothing was read.
pub(in crate::macos) fn read_where(wanted: fn(&str) -> bool) -> Option<Vec<(String, f32)>> {
    let api = api()?;
    let mut slot = CLIENT.lock().unwrap_or_else(PoisonError::into_inner);
    if let Slot::Failed(at) = &*slot {
        if !retry_due(at.elapsed()) {
            return None;
        }
        *slot = Slot::Closed;
    }
    if matches!(*slot, Slot::Closed) {
        *slot = Client::open(api).map_or_else(|| Slot::Failed(Instant::now()), Slot::Open);
    }
    let Slot::Open(client) = &mut *slot else {
        return None;
    };
    // SAFETY (inside the closure): every service of the client is a valid service client it owns.
    let read_raw = |service: &Cf| unsafe { read_service(api, service) };
    let pass = client.read(&read_raw, wanted);
    if should_rediscover(pass.chosen_read, pass.chosen_failed) {
        *slot = Slot::Closed;
    } else if client.is_exhausted() {
        *slot = Slot::Failed(Instant::now());
    }
    (!pass.readings.is_empty()).then_some(pass.readings)
}

/// Whether any sensor on this machine has a name that `wanted` accepts: `Some(false)` when the services are
/// listed and none matches, `None` when the private API or the services are not available. It reads no
/// temperature, but it creates the client if there is none, like [`read_where`].
pub(in crate::macos) fn has_name_where(wanted: fn(&str) -> bool) -> Option<bool> {
    let api = api()?;
    let mut slot = CLIENT.lock().unwrap_or_else(PoisonError::into_inner);
    if let Slot::Failed(at) = &*slot {
        if !retry_due(at.elapsed()) {
            return None;
        }
        *slot = Slot::Closed;
    }
    if matches!(*slot, Slot::Closed) {
        *slot = Client::open(api).map_or_else(|| Slot::Failed(Instant::now()), Slot::Open);
    }
    let Slot::Open(client) = &*slot else {
        return None;
    };
    Some(client.tracked.iter().any(|tracked| wanted(&tracked.name)))
}

/// Frees the client and its services. The next read creates them again.
pub fn close() {
    *CLIENT.lock().unwrap_or_else(PoisonError::into_inner) = Slot::Closed;
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn non_finite_values_are_dropped() {
        assert_eq!(finite_celsius(50.5), Some(50.5));
        assert_eq!(finite_celsius(f64::NAN), None);
        assert_eq!(finite_celsius(f64::INFINITY), None);
    }

    #[test]
    fn only_die_sensors_are_kept() {
        for name in [
            "PMU tdie1",
            "PMU tdie14",
            "pACC MTR Temp Sensor3",
            "eACC MTR Temp Sensor0",
            "GPU MTR Temp Sensor1",
        ] {
            assert!(is_kept_sensor(name), "{name}");
        }
        for name in [
            "PMU tdev1",
            "PMU tcal",
            "gas gauge battery",
            "als-temp-0",
            "",
        ] {
            assert!(!is_kept_sensor(name), "{name}");
        }
        assert!(is_kept_sensor("NAND CH0 temp"), "the Disk panel reads it");
    }

    #[test]
    fn the_highest_valid_reading_wins_and_the_first_wins_a_tie() {
        assert_eq!(pick_winner(&[Some(38.2), Some(40.1), Some(39.0)]), Some(1));
        assert_eq!(pick_winner(&[Some(40.0), Some(40.0), Some(39.0)]), Some(0));
        assert_eq!(pick_winner(&[Some(39.0), Some(40.0), Some(40.0)]), Some(1));
        // A name with a single service.
        assert_eq!(pick_winner(&[Some(45.0)]), Some(0));
        // Invalid readings never win, wherever they are.
        assert_eq!(pick_winner(&[None, Some(30.0), None]), Some(1));
        assert_eq!(pick_winner(&[None, None]), None);
        assert_eq!(pick_winner(&[None]), None);
        assert_eq!(pick_winner(&[]), None);
    }

    #[test]
    fn rediscovery_needs_more_than_half_of_the_accepted_reads_to_fail() {
        assert!(!should_rediscover(0, 0));
        assert!(!should_rediscover(42, 0));
        assert!(!should_rediscover(42, 21));
        assert!(should_rediscover(42, 22));
        assert!(should_rediscover(1, 1));
        assert!(!should_rediscover(2, 1));
        assert!(should_rediscover(3, 2));
    }

    #[test]
    fn a_failed_discovery_is_retried_only_after_the_delay() {
        assert!(!retry_due(Duration::ZERO));
        assert!(!retry_due(RETRY_AFTER - Duration::from_millis(1)));
        assert!(retry_due(RETRY_AFTER));
    }

    /// A reader for the tests: every service of the client gives the next value of `script`, in call order.
    fn scripted(
        script: &std::cell::RefCell<std::collections::VecDeque<Option<f32>>>,
    ) -> impl Fn(&Cf) -> Option<f32> + '_ {
        |_service: &Cf| script.borrow_mut().pop_front().flatten()
    }

    fn accept_all(_name: &str) -> bool {
        true
    }

    /// One implausible reading (19.5, below the floor) does not reject the name until the client closes. It is
    /// read again once the delay has passed, and the plausible 24 is kept.
    #[test]
    fn an_implausible_reading_is_read_again_after_the_delay() {
        let script = std::cell::RefCell::new(std::collections::VecDeque::from([
            Some(19.5_f32),
            Some(24.0),
        ]));
        let read = scripted(&script);
        let mut client = Client {
            tracked: vec![Tracked {
                name: "PMU tdie1".to_owned(),
                reader: Reader::Unchecked(vec![sys::cf_string("service").expect("a CFString")]),
            }],
            _client: sys::cf_string("client").expect("a CFString"),
        };

        let pass = client.read(&read, accept_all);
        assert!(pass.readings.is_empty(), "19.5 is below the floor");
        assert!(matches!(client.tracked[0].reader, Reader::Rejected { .. }));

        let pass = client.read(&read, accept_all);
        assert!(pass.readings.is_empty());
        assert_eq!(script.borrow().len(), 1, "nothing is read before the delay");

        if let Reader::Rejected { since, .. } = &mut client.tracked[0].reader {
            *since = since
                .checked_sub(RETRY_AFTER)
                .expect("the clock is older than the delay");
        }
        let pass = client.read(&read, accept_all);
        assert_eq!(pass.readings, vec![("PMU tdie1".to_owned(), 24.0)]);
        assert!(matches!(client.tracked[0].reader, Reader::Chosen(_)));
    }

    /// Smoke test: tolerates a machine without the sensors (VM, CI). It checks what is found.
    #[test]
    #[ignore = "needs the HID temperature services of a Mac"]
    fn live_temperatures_are_listed_or_unavailable() {
        close();
        match read_temperatures() {
            None => eprintln!("skipped: no HID temperature sensors on this machine"),
            Some(readings) => {
                assert!(!readings.is_empty());
                assert!(readings
                    .iter()
                    .all(|(name, c)| is_kept_sensor(name) && is_plausible(*c)));
                let mut names: Vec<&str> = readings.iter().map(|(n, _)| n.as_str()).collect();
                names.sort_unstable();
                let total = names.len();
                names.dedup();
                assert_eq!(names.len(), total, "one reading per name");
            }
        }
        close();
        assert!(matches!(
            *CLIENT.lock().unwrap_or_else(PoisonError::into_inner),
            Slot::Closed
        ));
    }
}
