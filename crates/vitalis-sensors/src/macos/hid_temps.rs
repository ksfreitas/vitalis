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
//! so a later reading can differ from the old merged maximum by about 1 degree. The name filter keeps only the
//! die, GPU and storage services and never reads `tdev*`, `tcal`, battery or `als-temp*`. The service and call
//! counts measured on one Mac are in `specs/archived/vitalis-system-monitor/validation/macos-sources-spike.md`.
//! Each call reads only the names that the caller's filter wants, so the storage name is read only for the Disk
//! panel.
//!
//! A tick that does not need every zone reads only the three chosen names with the highest last reading
//! (`HOT_NAMES_PER_TICK`), one call per die sensor name read. The 30 seconds of `FULL_PASS_EVERY` count from
//! the last visit of each name, so a full pass reads every wanted name again within that time and a zone outside the
//! hottest ones is seen within it. A full pass also runs when a wanted name is not chosen yet, when a rejected name is
//! due for a retry, or when no chosen name has a last reading to rank, so a pass with no ranked candidate is a full
//! pass. A caller that needs every zone asks for a full pass on each tick (see `thermal::ThermalSampler::sample`).
//!
//! A chosen reader that fails is skipped for that call, and it stays the reader of its name. Its last reading is
//! kept, so the name still ranks for the next hottest pass. A full pass drops the client when more than half of the
//! chosen readers it read failed. A hottest pass drops it only when every chosen reader it read failed. The next call
//! then discovers the services again.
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
/// Die sensor names read on a tick that does not need every zone: the hottest ones.
pub(in crate::macos) const HOT_NAMES_PER_TICK: usize = 3;
/// The longest time between two reads of every wanted name, so a zone outside the hottest ones is seen within this time.
const FULL_PASS_EVERY: Duration = Duration::from_secs(30);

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

/// True when the client has to be discovered again after a pass. A full pass uses the majority rule of
/// [`should_rediscover`]. A hottest pass reads few names, so it rediscovers only when every chosen read it made failed.
fn rediscover(mode: ReadMode, chosen_read: usize, chosen_failed: usize) -> bool {
    match mode {
        ReadMode::Full => should_rediscover(chosen_read, chosen_failed),
        ReadMode::Hottest(_) => chosen_read > 0 && chosen_failed == chosen_read,
    }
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

/// Which wanted names one read covers.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(in crate::macos) enum ReadMode {
    /// Every wanted name.
    Full,
    /// Only the given number of wanted chosen names with the highest last reading, unless a full pass is due.
    Hottest(usize),
}

/// One sensor name and its reader.
struct Tracked {
    name: String,
    reader: Reader,
    /// The last plausible reading of the chosen service and when it was read. It only ranks the name for a hottest
    /// pass and is never returned as a reading. A failed read of a chosen name keeps it. It is `None` before the first
    /// reading and while the name is rejected.
    last: Option<(f32, Instant)>,
    /// When a read last visited the name, in any mode and with any result. `None` before the first visit.
    checked: Option<Instant>,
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

/// True when a full pass is due: a name has not been visited, or its last visit is at least [`FULL_PASS_EVERY`] old.
fn full_pass_due(lasts: &[Option<Instant>], now: Instant) -> bool {
    lasts.iter().any(|last| match last {
        None => true,
        Some(at) => now.saturating_duration_since(*at) >= FULL_PASS_EVERY,
    })
}

/// The indexes of the `count` highest values, highest first. A tie keeps the earlier index.
fn hottest(lasts: &[(usize, f32)], count: usize) -> Vec<usize> {
    let mut ranked = lasts.to_vec();
    ranked.sort_by(|a, b| b.1.total_cmp(&a.1).then(a.0.cmp(&b.0)));
    ranked
        .into_iter()
        .take(count)
        .map(|(index, _)| index)
        .collect()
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
                        last: None,
                        checked: None,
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
    /// name is read again once its delay has passed. In [`ReadMode::Hottest`] only the hottest chosen names are read,
    /// unless a full pass is due, which reads every wanted name as in [`ReadMode::Full`].
    fn read(
        &mut self,
        read_raw: &dyn Fn(&Cf) -> Option<f32>,
        wanted: fn(&str) -> bool,
        mode: ReadMode,
    ) -> Pass {
        let now = Instant::now();
        let plausible = |service: &Cf| read_raw(service).filter(|celsius| is_plausible(*celsius));
        let only = match mode {
            ReadMode::Full => None,
            ReadMode::Hottest(count) => self.hottest_chosen(wanted, count, now),
        };
        let mut pass = Pass {
            readings: Vec::new(),
            chosen_read: 0,
            chosen_failed: 0,
        };
        for (index, tracked) in self.tracked.iter_mut().enumerate() {
            if !wanted(&tracked.name) {
                continue;
            }
            if only.as_ref().is_some_and(|names| !names.contains(&index)) {
                continue;
            }
            tracked.checked = Some(now);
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
            // A failed read of a chosen name keeps its previous reading, which only ranks the name for a hottest pass.
            // A name that is rejected has no reader to rank by, so its reading is cleared.
            if let Some(celsius) = celsius {
                tracked.last = Some((celsius, now));
                pass.readings.push((tracked.name.clone(), celsius));
            } else if matches!(tracked.reader, Reader::Rejected { .. }) {
                tracked.last = None;
            }
        }
        pass
    }

    /// The indexes of the names that a hottest pass reads, or `None` when a full pass runs instead. A full pass runs
    /// when a wanted name is not chosen yet, when a rejected name is due for a retry, when a wanted name was not visited
    /// for [`FULL_PASS_EVERY`] (see [`full_pass_due`]), or when no wanted chosen name has a last reading to rank, so a
    /// pass with no ranked candidate is a full pass. Otherwise the `count` hottest wanted chosen names with a last
    /// reading are read. A rejected name whose retry is not due is not a candidate and does not force a full pass by
    /// itself.
    fn hottest_chosen(
        &self,
        wanted: fn(&str) -> bool,
        count: usize,
        now: Instant,
    ) -> Option<Vec<usize>> {
        let wanted_tracked: Vec<(usize, &Tracked)> = self
            .tracked
            .iter()
            .enumerate()
            .filter(|(_, tracked)| wanted(&tracked.name))
            .collect();
        let needs_full = wanted_tracked
            .iter()
            .any(|(_, tracked)| match &tracked.reader {
                Reader::Unchecked(_) => true,
                Reader::Rejected { since, .. } => retry_due(since.elapsed()),
                Reader::Chosen(_) => false,
            });
        let checked: Vec<Option<Instant>> = wanted_tracked
            .iter()
            .map(|(_, tracked)| tracked.checked)
            .collect();
        if needs_full || full_pass_due(&checked, now) {
            return None;
        }
        let candidates: Vec<(usize, f32)> = wanted_tracked
            .iter()
            .filter(|(_, tracked)| matches!(tracked.reader, Reader::Chosen(_)))
            .filter_map(|(index, tracked)| tracked.last.map(|(celsius, _)| (*index, celsius)))
            .collect();
        if candidates.is_empty() {
            return None;
        }
        Some(hottest(&candidates, count))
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
    read_where_mode(wanted, ReadMode::Full)
}

/// Like [`read_where`], with the names that are read chosen by `mode`: every wanted name, or only the hottest chosen
/// ones (see [`ReadMode::Hottest`]). `None` when nothing was read.
pub(in crate::macos) fn read_where_mode(
    wanted: fn(&str) -> bool,
    mode: ReadMode,
) -> Option<Vec<(String, f32)>> {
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
    let pass = client.read(&read_raw, wanted, mode);
    if rediscover(mode, pass.chosen_read, pass.chosen_failed) {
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
                last: None,
                checked: None,
            }],
            _client: sys::cf_string("client").expect("a CFString"),
        };

        let pass = client.read(&read, accept_all, ReadMode::Full);
        assert!(pass.readings.is_empty(), "19.5 is below the floor");
        assert!(matches!(client.tracked[0].reader, Reader::Rejected { .. }));

        let pass = client.read(&read, accept_all, ReadMode::Full);
        assert!(pass.readings.is_empty());
        assert_eq!(script.borrow().len(), 1, "nothing is read before the delay");

        let Reader::Rejected { since, .. } = &mut client.tracked[0].reader else {
            unreachable!("the first pass rejected the name");
        };
        let Some(aged) = since.checked_sub(RETRY_AFTER) else {
            // The monotonic clock is younger than the delay (shortly after boot), so the rejection cannot be aged.
            eprintln!("skipped: the clock is younger than the retry delay");
            return;
        };
        *since = aged;
        let pass = client.read(&read, accept_all, ReadMode::Full);
        assert_eq!(pass.readings, vec![("PMU tdie1".to_owned(), 24.0)]);
        assert!(matches!(client.tracked[0].reader, Reader::Chosen(_)));
    }

    #[test]
    fn hottest_returns_the_highest_indexes_first_and_keeps_the_earlier_index_on_a_tie() {
        let lasts = [(0, 40.0), (1, 52.0), (2, 47.5), (3, 52.0), (4, 30.0)];
        assert_eq!(hottest(&lasts, 3), vec![1, 3, 2]);
        assert_eq!(
            hottest(&[(4, 45.0), (7, 45.0)], 1),
            vec![4],
            "a tie keeps the earlier index"
        );
        assert_eq!(
            hottest(&[(0, 40.0), (1, 41.0)], 3),
            vec![1, 0],
            "fewer values than count"
        );
    }

    #[test]
    fn a_full_pass_is_due_with_a_missing_reading_or_an_old_one() {
        let now = Instant::now();
        assert!(full_pass_due(&[Some(now), None], now));
        assert!(!full_pass_due(&[Some(now), Some(now)], now));
        let Some(old) = now.checked_sub(Duration::from_secs(31)) else {
            // The monotonic clock is younger than 31 s (shortly after boot), so no old reading can be made.
            eprintln!("skipped: the clock is younger than 31 s");
            return;
        };
        assert!(full_pass_due(&[Some(now), Some(old)], now));
    }

    /// A reader for the tests that counts its calls and gives 45 degrees for every service.
    fn counting(calls: &std::cell::Cell<usize>) -> impl Fn(&Cf) -> Option<f32> + '_ {
        |_service: &Cf| {
            calls.set(calls.get() + 1);
            Some(45.0_f32)
        }
    }

    /// Fourteen chosen names, all visited and read at `now`: `PMU tdie1` is the coolest and `PMU tdie14` the hottest.
    fn fresh_chosen(now: Instant) -> Vec<Tracked> {
        (0..14)
            .map(|index| Tracked {
                name: format!("PMU tdie{}", index + 1),
                reader: Reader::Chosen(sys::cf_string("service").expect("a CFString")),
                last: Some((40.0 + index as f32, now)),
                checked: Some(now),
            })
            .collect()
    }

    fn client_with(tracked: Vec<Tracked>) -> Client {
        Client {
            tracked,
            _client: sys::cf_string("client").expect("a CFString"),
        }
    }

    /// Fourteen fresh chosen names: a hottest pass reads the three with the highest last reading, and a name that was
    /// never visited makes the next pass a full one.
    #[test]
    fn a_hottest_pass_reads_three_chosen_names_and_an_unvisited_name_makes_it_full() {
        let now = Instant::now();
        let calls = std::cell::Cell::new(0_usize);
        let read = counting(&calls);
        let mut client = client_with(fresh_chosen(now));

        let pass = client.read(&read, accept_all, ReadMode::Hottest(3));
        assert_eq!(calls.get(), 3, "only the three hottest are read");
        let names: Vec<&str> = pass
            .readings
            .iter()
            .map(|(name, _)| name.as_str())
            .collect();
        assert_eq!(names, ["PMU tdie12", "PMU tdie13", "PMU tdie14"]);

        client.tracked[0].checked = None;
        let pass = client.read(&read, accept_all, ReadMode::Hottest(3));
        assert_eq!(
            calls.get(),
            3 + 14,
            "a name that was never visited makes the pass full"
        );
        assert_eq!(pass.readings.len(), 14);
    }

    /// A rejected name whose retry is not due does not make the hottest pass full, and it is not read.
    #[test]
    fn a_rejected_name_that_is_not_due_does_not_make_the_hottest_pass_full() {
        let now = Instant::now();
        let calls = std::cell::Cell::new(0_usize);
        let read = counting(&calls);
        let mut tracked = fresh_chosen(now);
        tracked.push(Tracked {
            name: "PMU tdie15".to_owned(),
            reader: Reader::Rejected {
                group: vec![sys::cf_string("service").expect("a CFString")],
                since: now,
            },
            last: None,
            checked: Some(now),
        });
        let mut client = client_with(tracked);

        let pass = client.read(&read, accept_all, ReadMode::Hottest(3));
        assert_eq!(
            calls.get(),
            3,
            "the rejected name is not read before its retry is due"
        );
        assert_eq!(pass.readings.len(), 3);
    }

    /// A chosen name without a last reading is not a candidate: it is not read, and it does not make the pass full.
    #[test]
    fn a_chosen_name_without_a_reading_is_not_a_candidate_and_does_not_make_the_pass_full() {
        let now = Instant::now();
        let calls = std::cell::Cell::new(0_usize);
        let read = counting(&calls);
        let mut tracked = fresh_chosen(now);
        // The hottest name by its old reading loses its last reading, so the three candidates are the next ones.
        tracked[13].last = None;
        let mut client = client_with(tracked);

        let pass = client.read(&read, accept_all, ReadMode::Hottest(3));
        assert_eq!(calls.get(), 3, "only three candidates are read");
        let names: Vec<&str> = pass
            .readings
            .iter()
            .map(|(name, _)| name.as_str())
            .collect();
        assert_eq!(names, ["PMU tdie11", "PMU tdie12", "PMU tdie13"]);
    }

    /// Fourteen chosen names visited at `at`, with their readings kept as they are.
    fn visited_at(mut tracked: Vec<Tracked>, at: Instant) -> Vec<Tracked> {
        for tracked in &mut tracked {
            tracked.checked = Some(at);
        }
        tracked
    }

    /// A chosen name whose read fails keeps its last reading, so it still ranks for the next hottest pass. Here the
    /// hottest name (`PMU tdie1`, at 90 degrees) is the first read of the pass and its read fails once: it keeps its
    /// 90 degrees after the pass, and the next hottest pass reads it again.
    #[test]
    fn a_failed_hottest_read_keeps_the_last_reading_and_the_name_is_read_again() {
        let now = Instant::now();
        let mut tracked = fresh_chosen(now);
        tracked[0].last = Some((90.0, now));
        let calls = std::cell::Cell::new(0_usize);
        // Only the first read fails. The reads of a pass follow the order of the names, so it is `PMU tdie1`.
        let read = |_service: &Cf| -> Option<f32> {
            let call = calls.get();
            calls.set(call + 1);
            (call != 0).then_some(45.0_f32)
        };
        let mut client = client_with(tracked);

        let pass = client.read(&read, accept_all, ReadMode::Hottest(3));
        assert_eq!(pass.chosen_read, 3);
        assert_eq!(pass.chosen_failed, 1);
        assert_eq!(
            client.tracked[0].last,
            Some((90.0, now)),
            "the failed name keeps its last reading"
        );
        assert!(matches!(client.tracked[0].reader, Reader::Chosen(_)));

        let pass = client.read(&read, accept_all, ReadMode::Hottest(3));
        assert_eq!(
            pass.chosen_read, 3,
            "the name is among the three hottest again"
        );
        assert!(
            pass.readings.iter().any(|(name, _)| name == "PMU tdie1"),
            "the next hottest pass reads the name again"
        );
        assert_eq!(
            client.tracked[0].last.map(|(celsius, _)| celsius),
            Some(45.0)
        );
    }

    /// A full pass rediscovers when more than half of its chosen reads failed. A hottest pass rediscovers only when
    /// every chosen read it made failed, because it reads few names.
    #[test]
    fn rediscovery_after_a_pass_depends_on_its_mode() {
        assert!(
            rediscover(ReadMode::Full, 3, 2),
            "2 of 3 failed in a full pass"
        );
        assert!(
            !rediscover(ReadMode::Hottest(3), 3, 2),
            "2 of 3 failed in a hottest pass"
        );
        assert!(
            rediscover(ReadMode::Hottest(3), 3, 3),
            "every chosen read of a hottest pass failed"
        );
        assert!(
            !rediscover(ReadMode::Hottest(3), 0, 0),
            "nothing was read in a hottest pass"
        );
        assert!(
            !rediscover(ReadMode::Full, 0, 0),
            "nothing was read in a full pass"
        );
    }

    /// Fourteen fresh chosen names and one wanted name that is not chosen yet: the pass is full, so every wanted name
    /// is read (the 14 chosen names and the one service of the unchecked name), and the name becomes chosen.
    #[test]
    fn an_unchecked_wanted_name_makes_a_hottest_pass_full() {
        let now = Instant::now();
        let calls = std::cell::Cell::new(0_usize);
        let read = counting(&calls);
        let mut tracked = fresh_chosen(now);
        tracked.push(Tracked {
            name: "PMU tdie15".to_owned(),
            reader: Reader::Unchecked(vec![sys::cf_string("service").expect("a CFString")]),
            last: None,
            checked: None,
        });
        let mut client = client_with(tracked);

        let pass = client.read(&read, accept_all, ReadMode::Hottest(3));
        assert_eq!(calls.get(), 15, "14 chosen names and one unchecked service");
        assert_eq!(pass.readings.len(), 15);
        assert!(matches!(client.tracked[14].reader, Reader::Chosen(_)));
    }

    /// Fourteen fresh chosen names and one rejected name whose retry is due: the pass is full, every wanted name is
    /// read, and the rejected name becomes chosen with its plausible reading.
    #[test]
    fn a_rejected_name_whose_retry_is_due_makes_a_hottest_pass_full() {
        let now = Instant::now();
        let Some(due) = now.checked_sub(RETRY_AFTER) else {
            // The monotonic clock is younger than the retry delay (shortly after boot), so no retry can be due.
            eprintln!("skipped: the clock is younger than the retry delay");
            return;
        };
        let calls = std::cell::Cell::new(0_usize);
        let read = counting(&calls);
        let mut tracked = fresh_chosen(now);
        tracked.push(Tracked {
            name: "PMU tdie15".to_owned(),
            reader: Reader::Rejected {
                group: vec![sys::cf_string("service").expect("a CFString")],
                since: due,
            },
            last: None,
            checked: Some(now),
        });
        let mut client = client_with(tracked);

        let pass = client.read(&read, accept_all, ReadMode::Hottest(3));
        assert_eq!(calls.get(), 15, "the due retry makes the pass full");
        assert_eq!(pass.readings.len(), 15);
        assert!(matches!(client.tracked[14].reader, Reader::Chosen(_)));
    }

    /// The full pass of a hottest read comes at 30 seconds after the last visit of a name, not before: a name visited
    /// 29.9 seconds ago keeps the pass hottest (3 reads), and one visited 30 seconds ago makes it full (14 reads).
    #[test]
    fn a_hottest_pass_turns_full_at_thirty_seconds_after_the_last_visit() {
        let now = Instant::now();
        let Some(thirty_seconds_ago) = now.checked_sub(FULL_PASS_EVERY) else {
            // The monotonic clock is younger than 30 s (shortly after boot), so the boundary cannot be made.
            eprintln!("skipped: the clock is younger than 30 s");
            return;
        };
        // 0.1 s later than 30 s ago is 29.9 s ago.
        let just_under = thirty_seconds_ago + Duration::from_millis(100);

        let calls = std::cell::Cell::new(0_usize);
        let read = counting(&calls);
        let mut client = client_with(visited_at(fresh_chosen(now), just_under));
        client.read(&read, accept_all, ReadMode::Hottest(3));
        assert_eq!(
            calls.get(),
            3,
            "29.9 s since the last visit is not a full pass yet"
        );

        let calls = std::cell::Cell::new(0_usize);
        let read = counting(&calls);
        let mut client = client_with(visited_at(fresh_chosen(now), thirty_seconds_ago));
        client.read(&read, accept_all, ReadMode::Hottest(3));
        assert_eq!(
            calls.get(),
            14,
            "30 s since the last visit makes the pass full"
        );
    }

    /// Fourteen chosen names without a last reading give no ranked candidate, so a hottest pass is a full pass.
    #[test]
    fn a_hottest_pass_without_a_ranked_candidate_is_a_full_pass() {
        let now = Instant::now();
        let calls = std::cell::Cell::new(0_usize);
        let read = counting(&calls);
        let mut tracked = fresh_chosen(now);
        for tracked in &mut tracked {
            tracked.last = None;
        }
        let mut client = client_with(tracked);

        let pass = client.read(&read, accept_all, ReadMode::Hottest(3));
        assert_eq!(calls.get(), 14, "no ranked candidate: every name is read");
        assert_eq!(pass.readings.len(), 14);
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
