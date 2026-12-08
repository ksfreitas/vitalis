//! Temperature readings from the PDH thermal zone counter (architecture Decision 13, FR-007, Q2).
//!
//! The counter `\Thermal Zone Information(*)\Temperature` lists the ACPI thermal zones in Kelvin. A zone
//! counts only when it is plausible for a processor or system sensor (20 to 125 degrees Celsius,
//! inclusive). The spike (`specs/archived/vitalis-system-monitor/validation/windows-sources-spike.md`) saw a
//! 16.9 C zone on a running desktop, which is not a processor reading, so it is ignored. When no zone
//! is accepted the source reports `NoSensor` and the module shows as unavailable (FR-007).
//!
//! The temperature is an instantaneous gauge, so one PDH collection gives its formatted value. The
//! two-collection rule of the rate counters (T055) does not apply here, and no wait is needed.
//!
//! The query stays open between samples while the source is wanted. `close` or drop releases it.

use std::iter::once;
use std::mem::size_of;
use std::ptr::{null, null_mut};

use windows_sys::Win32::System::Performance::{
    PdhAddEnglishCounterW, PdhCloseQuery, PdhCollectQueryData, PdhGetFormattedCounterArrayW,
    PdhOpenQueryW, PDH_CSTATUS_NEW_DATA, PDH_CSTATUS_VALID_DATA, PDH_FMT_COUNTERVALUE_ITEM_W,
    PDH_FMT_DOUBLE, PDH_HCOUNTER, PDH_HQUERY, PDH_MORE_DATA,
};

use crate::{Reason, Sampled, ThermalReading};

/// The PDH counter that lists every ACPI thermal zone, in Kelvin.
const ZONE_COUNTER: &str = r"\Thermal Zone Information(*)\Temperature";
/// Offset between Kelvin and Celsius.
const KELVIN_OFFSET: f64 = 273.15;
/// Lowest zone temperature accepted as a processor or system sensor, in Celsius, inclusive.
const MIN_PLAUSIBLE_C: f64 = 20.0;
/// Highest zone temperature accepted as a processor or system sensor, in Celsius, inclusive.
const MAX_PLAUSIBLE_C: f64 = 125.0;
/// Slack at the inclusive limits: a Kelvin value minus 273.15 is not exact in binary floating point.
const LIMIT_TOLERANCE_C: f64 = 1e-6;

/// Reads the hottest plausible thermal zone. The PDH query is open only while the source is wanted.
#[derive(Default)]
pub struct ThermalSampler {
    state: ZoneState<ZoneQuery>,
}

impl ThermalSampler {
    /// Creates a sampler with no query open.
    pub fn new() -> ThermalSampler {
        ThermalSampler::default()
    }

    /// Opens the query once, reads it and closes it again. Reports `Ok` when at least one zone is
    /// plausible, and `NoSensor` otherwise.
    pub fn probe(&mut self) -> Sampled<()> {
        // A local query: it is closed when it goes out of scope at the end of this function.
        let query = ZoneQuery::open().map_err(|_| Reason::NoSensor)?;
        let kelvin = query.read().map_err(|_| Reason::NoSensor)?;
        reading_from_zones(&accept_zones(&kelvin)).map(|_| ())
    }

    /// Reads the hottest accepted zone. The query stays open for the next call. A failed collection
    /// closes the query, so the next call opens it again. A failed open is kept until `close`, so a
    /// machine without thermal zones is not probed again on every tick.
    pub fn sample(&mut self) -> Sampled<ThermalReading> {
        sample_from(&mut self.state, ZoneQuery::open)
    }

    /// Releases the PDH query and forgets a failed open, so the next sample opens again. Dropping the
    /// sampler also releases the query.
    pub fn close(&mut self) {
        self.state.close();
    }
}

/// What the thermal sampler holds between two samples.
enum ZoneState<Q> {
    /// No query is open. The next sample opens one.
    Closed,
    /// The last open failed. Nothing is retried until `close`.
    Unavailable,
    /// The query is open, and each sample reads it.
    Open(Q),
}

// Not derived: the derive would require `Q: Default`, which the PDH query does not implement.
#[allow(clippy::derivable_impls)]
impl<Q> Default for ZoneState<Q> {
    fn default() -> Self {
        ZoneState::Closed
    }
}

impl<Q> ZoneState<Q> {
    /// Drops the query, if any, and forgets a failed open.
    fn close(&mut self) {
        *self = ZoneState::Closed;
    }
}

/// Reads the zones held in `state`. A closed state opens the query through `open`, once per call; a
/// failed open leaves the state `Unavailable`, and the next sample reports `NoSensor` without opening.
/// A failed collection drops the query, so the next sample opens it again.
fn sample_from<Q: ZoneReader>(
    state: &mut ZoneState<Q>,
    open: impl FnOnce() -> Result<Q, u32>,
) -> Sampled<ThermalReading> {
    if matches!(state, ZoneState::Closed) {
        *state = match open() {
            Ok(query) => ZoneState::Open(query),
            Err(_) => ZoneState::Unavailable,
        };
    }
    let kelvin = match state {
        ZoneState::Open(query) => query.read(),
        ZoneState::Closed | ZoneState::Unavailable => return Err(Reason::NoSensor),
    };
    match kelvin {
        Ok(kelvin) => reading_from_zones(&accept_zones(&kelvin)),
        Err(_) => {
            *state = ZoneState::Closed;
            Err(Reason::NoSensor)
        }
    }
}

/// The zones that are plausible for a processor or system sensor, in Celsius.
///
/// Each Kelvin value is converted to Celsius, then kept only when it lies between 20.0 and 125.0
/// inclusive. A NaN value fails the range test and is dropped.
pub fn accept_zones(kelvin: &[f64]) -> Vec<f64> {
    kelvin
        .iter()
        .map(|&value| value - KELVIN_OFFSET)
        .filter(|&celsius| {
            (MIN_PLAUSIBLE_C - LIMIT_TOLERANCE_C..=MAX_PLAUSIBLE_C + LIMIT_TOLERANCE_C)
                .contains(&celsius)
        })
        .collect()
}

/// The reading from zones already accepted, in Celsius: the hottest and every zone. No zone means
/// `NoSensor`.
fn reading_from_zones(accepted_c: &[f64]) -> Sampled<ThermalReading> {
    let zones: Vec<f32> = accepted_c.iter().map(|&celsius| celsius as f32).collect();
    let hottest_c = zones
        .iter()
        .copied()
        .reduce(f32::max)
        .ok_or(Reason::NoSensor)?;
    Ok(ThermalReading {
        hottest_c,
        zones,
        zone_names: Vec::new(),
    })
}

/// An open PDH query on the thermal zone counter. The query handle is closed on drop.
struct ZoneQuery {
    query: PDH_HQUERY,
    counter: PDH_HCOUNTER,
}

// SAFETY: the PDH query is not tied to a thread. The sampler is used through `&mut`, so one thread
// at a time calls into a given query, and moving the handle to another thread keeps that rule.
unsafe impl Send for ZoneQuery {}

impl ZoneQuery {
    /// Opens a query with the zone counter. On failure returns the PDH status.
    fn open() -> Result<ZoneQuery, u32> {
        let query = open_query()?;
        match add_counter(query, ZONE_COUNTER) {
            Ok(counter) => Ok(ZoneQuery { query, counter }),
            Err(status) => {
                close_query(query);
                Err(status)
            }
        }
    }
}

/// A query that yields the Kelvin value of each zone. The sampler's state machine is written against
/// this trait, so that its tests need no PDH.
trait ZoneReader {
    /// Collects once and returns the Kelvin value of every zone that holds valid data.
    fn read(&self) -> Result<Vec<f64>, u32>;
}

impl ZoneReader for ZoneQuery {
    fn read(&self) -> Result<Vec<f64>, u32> {
        collect_query(self.query)?;
        read_kelvin(self.counter)
    }
}

impl Drop for ZoneQuery {
    fn drop(&mut self) {
        close_query(self.query);
    }
}

/// Opens a PDH query on live data. The caller closes it with [`close_query`].
fn open_query() -> Result<PDH_HQUERY, u32> {
    let mut query: PDH_HQUERY = null_mut();
    // SAFETY: a null data source selects live data, and `query` is a valid out-parameter.
    let status = unsafe { PdhOpenQueryW(null(), 0, &mut query) };
    if status == 0 {
        Ok(query)
    } else {
        Err(status)
    }
}

/// Adds an English-named counter path to an open query.
fn add_counter(query: PDH_HQUERY, path: &str) -> Result<PDH_HCOUNTER, u32> {
    let wide_path: Vec<u16> = path.encode_utf16().chain(once(0)).collect();
    let mut counter: PDH_HCOUNTER = null_mut();
    // SAFETY: `query` is an open query and `wide_path` is a zero-terminated string that outlives the call.
    let status = unsafe { PdhAddEnglishCounterW(query, wide_path.as_ptr(), 0, &mut counter) };
    if status == 0 {
        Ok(counter)
    } else {
        Err(status)
    }
}

/// Takes one collection of an open query.
fn collect_query(query: PDH_HQUERY) -> Result<(), u32> {
    // SAFETY: the caller passes a query that is open and not yet closed.
    let status = unsafe { PdhCollectQueryData(query) };
    if status == 0 {
        Ok(())
    } else {
        Err(status)
    }
}

/// Closes a query opened by [`open_query`]. Called once per handle.
fn close_query(query: PDH_HQUERY) {
    // SAFETY: the caller passes a handle from `open_query` that has not been closed before.
    unsafe { PdhCloseQuery(query) };
}

/// The Kelvin value of every instance of a counter that holds valid data, after the last collection.
fn read_kelvin(counter: PDH_HCOUNTER) -> Result<Vec<f64>, u32> {
    let mut size = 0u32;
    let mut count = 0u32;
    // SAFETY: a null buffer asks PDH for the size it needs, which it reports in `size`.
    let status = unsafe {
        PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &mut size, &mut count, null_mut())
    };
    if status == 0 {
        return Ok(Vec::new());
    }
    if status != PDH_MORE_DATA {
        return Err(status);
    }
    // Whole u64 words, so the buffer is 8-byte aligned for the item structures.
    let mut buffer: Vec<u64> = vec![0; (size as usize).div_ceil(8)];
    // SAFETY: the buffer holds at least `size` bytes and is 8-byte aligned, as PDH asked.
    let status = unsafe {
        PdhGetFormattedCounterArrayW(
            counter,
            PDH_FMT_DOUBLE,
            &mut size,
            &mut count,
            buffer.as_mut_ptr().cast(),
        )
    };
    if status != 0 {
        return Err(status);
    }
    let item_size = size_of::<PDH_FMT_COUNTERVALUE_ITEM_W>();
    let items = (count as usize).min((buffer.len() * size_of::<u64>()) / item_size);
    let base = buffer.as_ptr().cast::<PDH_FMT_COUNTERVALUE_ITEM_W>();
    let mut kelvin = Vec::with_capacity(items);
    for index in 0..items {
        // SAFETY: `index` is below `items`, so the item lies inside the buffer that PDH filled.
        let item = unsafe { base.add(index).read_unaligned() };
        let state = item.FmtValue.CStatus;
        if state == PDH_CSTATUS_VALID_DATA || state == PDH_CSTATUS_NEW_DATA {
            // SAFETY: the format is PDH_FMT_DOUBLE, so the double member is the one PDH set.
            kelvin.push(unsafe { item.FmtValue.Anonymous.doubleValue });
        }
    }
    Ok(kelvin)
}

#[cfg(test)]
mod tests {
    use std::cell::Cell;

    use super::*;

    /// A query that returns a fixed read result, so that the state machine runs without PDH.
    struct FakeZones {
        read: Result<Vec<f64>, u32>,
    }

    impl ZoneReader for FakeZones {
        fn read(&self) -> Result<Vec<f64>, u32> {
            self.read.clone()
        }
    }

    #[test]
    fn a_failed_open_is_not_retried_until_close() {
        let opens = Cell::new(0u32);
        let mut state: ZoneState<FakeZones> = ZoneState::default();
        for _ in 0..2 {
            let result = sample_from(&mut state, || {
                opens.set(opens.get() + 1);
                Err(5)
            });
            assert_eq!(result, Err(Reason::NoSensor));
        }
        assert_eq!(opens.get(), 1, "the failed open is tried once");

        // close() forgets the failure, so the next sample opens again.
        state.close();
        let _ = sample_from(&mut state, || {
            opens.set(opens.get() + 1);
            Err(5)
        });
        assert_eq!(opens.get(), 2);
    }

    #[test]
    fn a_failed_collection_drops_the_query_so_the_next_sample_opens_again() {
        let opens = Cell::new(0u32);
        let mut state: ZoneState<FakeZones> = ZoneState::default();
        let failing = sample_from(&mut state, || {
            opens.set(opens.get() + 1);
            Ok(FakeZones { read: Err(7) })
        });
        assert_eq!(failing, Err(Reason::NoSensor));
        let _ = sample_from(&mut state, || {
            opens.set(opens.get() + 1);
            Ok(FakeZones { read: Err(7) })
        });
        assert_eq!(opens.get(), 2, "the collection failure closes the query");
    }

    #[test]
    fn an_open_query_reads_the_hottest_accepted_zone() {
        let mut state = ZoneState::Open(FakeZones {
            read: Ok(vec![318.15, 290.0]),
        });
        let reading = sample_from(&mut state, || Err(0)).map(|reading| reading.hottest_c.round());
        assert_eq!(reading, Ok(45.0), "the 16.9 C zone is not a reading");
    }

    #[test]
    fn kelvin_zones_convert_to_celsius() {
        let accepted = accept_zones(&[318.15, 303.15]);
        assert_eq!(accepted.len(), 2);
        assert!((accepted[0] - 45.0).abs() < 1e-9, "got {}", accepted[0]);
        assert!((accepted[1] - 30.0).abs() < 1e-9, "got {}", accepted[1]);
    }

    #[test]
    fn zone_at_16_9_celsius_is_rejected() {
        // The only zone on the spike machine: 290.00 K, which is about 16.9 C. Not a CPU reading.
        assert!(accept_zones(&[290.0]).is_empty());
    }

    #[test]
    fn plausible_zone_of_45_celsius_is_accepted() {
        assert_eq!(accept_zones(&[318.15]).len(), 1);
    }

    #[test]
    fn limits_of_20_and_125_celsius_are_inclusive() {
        assert_eq!(accept_zones(&[293.15]).len(), 1, "20.0 C must pass");
        assert_eq!(accept_zones(&[398.15]).len(), 1, "125.0 C must pass");
    }

    #[test]
    fn values_just_outside_the_limits_are_rejected() {
        assert!(accept_zones(&[398.25]).is_empty(), "125.1 C must fail");
        assert!(accept_zones(&[293.05]).is_empty(), "19.9 C must fail");
    }

    #[test]
    fn nan_zone_is_rejected() {
        assert!(accept_zones(&[f64::NAN]).is_empty());
    }

    #[test]
    fn only_plausible_zones_are_kept_from_a_mixed_list() {
        let accepted = accept_zones(&[290.0, 318.15, f64::NAN, 398.25]);
        assert_eq!(accepted.len(), 1);
        assert!((accepted[0] - 45.0).abs() < 1e-9);
    }

    #[test]
    fn hottest_is_the_maximum_of_the_accepted_zones() {
        let reading = reading_from_zones(&[30.5, 45.0, 38.0]).unwrap();
        assert!((reading.hottest_c - 45.0).abs() < 1e-6);
        assert_eq!(reading.zones.len(), 3);
    }

    #[test]
    fn no_accepted_zone_is_no_sensor() {
        assert_eq!(reading_from_zones(&[]), Err(Reason::NoSensor));
    }

    #[test]
    fn live_sample_reports_no_sensor_or_a_plausible_value() {
        let mut sampler = ThermalSampler::new();
        match sampler.sample() {
            Err(reason) => assert_eq!(reason, Reason::NoSensor),
            Ok(reading) => assert!(
                (20.0..=125.0).contains(&reading.hottest_c),
                "implausible hottest zone {}",
                reading.hottest_c
            ),
        }
        // A second sample reuses the open query.
        let _ = sampler.sample();
        sampler.close();
    }

    #[test]
    fn live_probe_reports_no_sensor_or_ok() {
        let mut sampler = ThermalSampler::new();
        let probe = sampler.probe();
        assert!(
            matches!(probe, Ok(()) | Err(Reason::NoSensor)),
            "unexpected probe result {probe:?}"
        );
    }
}
