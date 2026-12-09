//! The power of the processor, its cores and its memory, and of the whole system, from the PDH Energy Meter counter
//! (`ENERGY`, architecture Decision 2, contracts.md "Sensor ids").
//!
//! The counter `\Energy Meter(*)\Energy` lists one instance per energy meter. Each value is cumulative, in
//! picowatt-hours, so the watts are the difference between two readings divided by the time between them. The English
//! counter path is used, so that a pt-BR system finds the counter too. `PDH_FMT_LARGE` keeps the cumulative value exact.
//!
//! The instances map as follows, with names compared without case:
//!
//! - `rapl_package<N>_pkg` is a processor package, and the packages sum to `cpu:package`;
//! - `rapl_package<N>_core<M>_core` is a processor core, and the cores sum to `cpu:cores`;
//! - a name that ends in `_dram` is the memory, `cpu:dram`;
//! - a name that ends in `_psys` is the whole system, `system_w`;
//! - every other instance, such as `_total`, is ignored.
//!
//! The first reading after the query opens gives no value: it only takes the baseline. A negative difference (a counter
//! reset or wrap) and an interval of zero drop that instance for the tick, and its new value becomes the baseline. A sum
//! takes the instances that gave a value in the tick.
//!
//! The query is open only while ENERGY is requested. `release` closes it and forgets the baselines, so the first reading
//! after a pause gives no value. The PDH helpers repeat those of `thermal.rs`, which keeps its own private.

use std::collections::BTreeMap;
use std::iter::once;
use std::mem::size_of;
use std::ptr::{null, null_mut};

use windows_sys::Win32::System::Performance::{
    PdhAddEnglishCounterW, PdhCloseQuery, PdhCollectQueryData, PdhGetFormattedCounterArrayW,
    PdhOpenQueryW, PDH_CSTATUS_NEW_DATA, PDH_CSTATUS_VALID_DATA, PDH_FMT_COUNTERVALUE_ITEM_W,
    PDH_FMT_LARGE, PDH_HCOUNTER, PDH_HQUERY, PDH_MORE_DATA,
};

use crate::{EnergyReading, PowerComponent};

/// The PDH counter that lists every energy meter, in picowatt-hours.
const METER_COUNTER: &str = r"\Energy Meter(*)\Energy";

/// The component that an instance of the counter feeds.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Part {
    /// A processor package, summed into `cpu:package`.
    Package,
    /// A processor core, summed into `cpu:cores`.
    Cores,
    /// The memory, `cpu:dram`.
    Dram,
    /// The whole system, `system_w`.
    System,
}

/// The part that the instance `instance` feeds, or `None` for an instance that is ignored. The match ignores case.
pub fn classify(instance: &str) -> Option<Part> {
    let name = instance.to_ascii_lowercase();
    if let Some(part) = rapl_part(&name) {
        return Some(part);
    }
    if name.ends_with("_dram") {
        Some(Part::Dram)
    } else if name.ends_with("_psys") {
        Some(Part::System)
    } else {
        None
    }
}

/// The package and core instances, `rapl_package<N>_pkg` and `rapl_package<N>_core<M>_core`. `name` is lowercase.
fn rapl_part(name: &str) -> Option<Part> {
    let rest = after_digits(name.strip_prefix("rapl_package")?)?;
    if rest == "_pkg" {
        Some(Part::Package)
    } else if is_core_suffix(rest) {
        Some(Part::Cores)
    } else {
        None
    }
}

/// The text after the leading decimal digits of `text`. `None` when `text` does not start with a digit.
fn after_digits(text: &str) -> Option<&str> {
    let digits = text.bytes().take_while(u8::is_ascii_digit).count();
    if digits > 0 {
        Some(&text[digits..])
    } else {
        None
    }
}

/// True for `_core<M>_core`, where `<M>` is one or more digits.
fn is_core_suffix(text: &str) -> bool {
    text.strip_prefix("_core")
        .and_then(after_digits)
        .is_some_and(|rest| rest == "_core")
}

/// A cumulative reading of one instance and the time it was taken.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Baseline {
    /// The cumulative value in picowatt-hours.
    pub pwh: i64,
    /// The time of the reading, in milliseconds of the shell's monotonic clock.
    pub mono_ms: u64,
}

/// Watts from the difference between a baseline and a new reading. `None` for a negative difference (a reset or wrap
/// of the counter) and for an interval of zero, so that the instance is dropped for the tick.
///
/// One watt-hour is 3600 joules and one picowatt-hour is 10^-12 watt-hours, so the energy in joules is the picowatt-hours
/// times 3600 over 10^12. The watts are that energy over the interval in seconds.
pub fn watts_between(baseline: Baseline, pwh: i64, now_mono_ms: u64) -> Option<f32> {
    let delta_pwh = pwh.checked_sub(baseline.pwh).filter(|delta| *delta >= 0)?;
    let delta_ms = now_mono_ms
        .checked_sub(baseline.mono_ms)
        .filter(|ms| *ms > 0)?;
    let joules = delta_pwh as f64 * 3600.0 / 1e12;
    Some((joules / (delta_ms as f64 / 1000.0)) as f32)
}

/// The watts of each part, summed over the instances that gave a value in the tick.
#[derive(Default)]
struct Totals {
    package: Option<f64>,
    cores: Option<f64>,
    dram: Option<f64>,
    system: Option<f64>,
}

impl Totals {
    /// Adds the watts of one instance to its part.
    fn add(&mut self, part: Part, watts: f32) {
        let slot = match part {
            Part::Package => &mut self.package,
            Part::Cores => &mut self.cores,
            Part::Dram => &mut self.dram,
            Part::System => &mut self.system,
        };
        *slot = Some(slot.unwrap_or(0.0) + f64::from(watts));
    }

    /// The reading from the sums. The components keep a fixed order. `None` when no part has a value.
    fn into_reading(self) -> Option<EnergyReading> {
        let parts = [
            ("cpu:package", self.package),
            ("cpu:cores", self.cores),
            ("cpu:dram", self.dram),
        ];
        let components: Vec<PowerComponent> = parts
            .into_iter()
            .filter_map(|(name, watts)| {
                watts.map(|watts| PowerComponent {
                    name: name.to_owned(),
                    watts: watts as f32,
                })
            })
            .collect();
        let system_w = self.system.map(|watts| watts as f32);
        if components.is_empty() && system_w.is_none() {
            None
        } else {
            Some(EnergyReading {
                components,
                system_w,
            })
        }
    }
}

/// The reading of one tick from the instances of the counter, given as (name, picowatt-hours). Each classified instance
/// is differenced with its baseline, and its new value becomes the baseline. `None` when no part has a value, as on the
/// first reading after the query opens.
pub fn reading_from_instances(
    instances: &[(String, i64)],
    baselines: &mut BTreeMap<String, Baseline>,
    now_mono_ms: u64,
) -> Option<EnergyReading> {
    let mut totals = Totals::default();
    for (instance, pwh) in instances {
        if let Some(part) = classify(instance) {
            let current = Baseline {
                pwh: *pwh,
                mono_ms: now_mono_ms,
            };
            let previous = match baselines.get_mut(instance) {
                Some(slot) => Some(std::mem::replace(slot, current)),
                None => {
                    baselines.insert(instance.clone(), current);
                    None
                }
            };
            let watts = previous.and_then(|old| watts_between(old, current.pwh, now_mono_ms));
            if let Some(watts) = watts {
                totals.add(part, watts);
            }
        }
    }
    totals.into_reading()
}

/// A query that yields the name and the picowatt-hour value of each instance. The state machine is written against this
/// trait, so that its tests need no PDH.
trait InstanceReader {
    /// Collects once and returns the name and the value of every instance that holds valid data.
    fn read(&self) -> Result<Vec<(String, i64)>, u32>;
}

/// What the sampler holds between two samples. It follows `thermal.rs`: a failed open is kept until `release`.
enum QueryState<Q> {
    /// No query is open. The next sample opens one.
    Closed,
    /// The last open failed. Nothing is retried until `release`.
    Unavailable,
    /// The query is open, and each sample reads it.
    Open(Q),
}

// Not derived: the derive would require `Q: Default`, which the PDH query does not implement.
#[allow(clippy::derivable_impls)]
impl<Q> Default for QueryState<Q> {
    fn default() -> Self {
        QueryState::Closed
    }
}

/// Reads the power of the energy meters. The query is open only while the source is wanted.
#[derive(Default)]
pub struct EnergySampler {
    state: QueryState<MeterQuery>,
    /// The last reading of each instance, which the next reading is differenced with.
    baselines: BTreeMap<String, Baseline>,
}

impl EnergySampler {
    /// Creates a sampler with no query open.
    pub fn new() -> EnergySampler {
        EnergySampler::default()
    }

    /// Reads the energy meters at `now_mono_ms`, opening the query when it is closed. `None` when no part has a value:
    /// on the first reading after the open, when the machine has no meter, or when the query cannot be read.
    pub fn sample(&mut self, now_mono_ms: u64) -> Option<EnergyReading> {
        sample_from(
            &mut self.state,
            &mut self.baselines,
            MeterQuery::open,
            now_mono_ms,
        )
    }

    /// Releases the query and forgets the baselines and a failed open, so that the next sample starts again.
    pub fn release(&mut self) {
        self.state = QueryState::Closed;
        self.baselines.clear();
    }

    /// True while the query is open. For tests.
    #[cfg(test)]
    pub(super) fn is_open(&self) -> bool {
        matches!(self.state, QueryState::Open(_))
    }
}

/// Reads the query held in `state`, opening it through `open` when it is closed. A failed open leaves the state
/// `Unavailable`, and the next sample reads nothing without opening. A failed collection drops the query and the
/// baselines, so the next sample opens the query again and takes a new baseline.
fn sample_from<Q: InstanceReader>(
    state: &mut QueryState<Q>,
    baselines: &mut BTreeMap<String, Baseline>,
    open: impl FnOnce() -> Result<Q, u32>,
    now_mono_ms: u64,
) -> Option<EnergyReading> {
    if matches!(state, QueryState::Closed) {
        baselines.clear();
        *state = match open() {
            Ok(query) => QueryState::Open(query),
            Err(_) => QueryState::Unavailable,
        };
    }
    let instances = match state {
        QueryState::Open(query) => query.read(),
        QueryState::Closed | QueryState::Unavailable => return None,
    };
    match instances {
        Ok(instances) => reading_from_instances(&instances, baselines, now_mono_ms),
        Err(_) => {
            *state = QueryState::Closed;
            baselines.clear();
            None
        }
    }
}

/// An open PDH query on the energy meter counter. The query handle is closed on drop.
struct MeterQuery {
    query: PDH_HQUERY,
    counter: PDH_HCOUNTER,
}

// SAFETY: the PDH query is not tied to a thread. The sampler is used through `&mut`, so one thread at a time calls
// into a given query, and moving the handle to another thread keeps that rule.
unsafe impl Send for MeterQuery {}

impl MeterQuery {
    /// Opens a query with the energy meter counter. On failure returns the PDH status.
    fn open() -> Result<MeterQuery, u32> {
        let query = open_query()?;
        match add_counter(query, METER_COUNTER) {
            Ok(counter) => Ok(MeterQuery { query, counter }),
            Err(status) => {
                close_query(query);
                Err(status)
            }
        }
    }
}

impl InstanceReader for MeterQuery {
    fn read(&self) -> Result<Vec<(String, i64)>, u32> {
        collect_query(self.query)?;
        read_instances(self.counter)
    }
}

impl Drop for MeterQuery {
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

/// The name and picowatt-hour value of every instance that holds valid data, after the last collection. The integer
/// format keeps the cumulative counter exact. The names come from the same buffer as the values.
fn read_instances(counter: PDH_HCOUNTER) -> Result<Vec<(String, i64)>, u32> {
    let mut size = 0u32;
    let mut count = 0u32;
    // SAFETY: a null buffer asks PDH for the size it needs, which it reports in `size`.
    let status = unsafe {
        PdhGetFormattedCounterArrayW(counter, PDH_FMT_LARGE, &mut size, &mut count, null_mut())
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
            PDH_FMT_LARGE,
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
    let mut meters = Vec::with_capacity(items);
    for index in 0..items {
        // SAFETY: `index` is below `items`, so the item lies inside the buffer that PDH filled.
        let item = unsafe { base.add(index).read_unaligned() };
        let state = item.FmtValue.CStatus;
        if state == PDH_CSTATUS_VALID_DATA || state == PDH_CSTATUS_NEW_DATA {
            // SAFETY: the format is PDH_FMT_LARGE, so the large member is the one PDH set.
            let pwh = unsafe { item.FmtValue.Anonymous.largeValue };
            meters.push((item_name(item.szName, &buffer), pwh));
        }
    }
    Ok(meters)
}

/// The text of the zero-terminated UTF-16 name that PDH wrote into `buffer` at `name`. The scan stops at the terminator
/// or at the end of the buffer, whichever comes first. A null pointer, or one that does not point into the buffer, gives
/// an empty name.
fn item_name(name: *const u16, buffer: &[u64]) -> String {
    let start = buffer.as_ptr() as usize;
    let end = start + std::mem::size_of_val(buffer);
    let address = name as usize;
    if name.is_null() || !(start..end).contains(&address) {
        return String::new();
    }
    let max_units = (end - address) / size_of::<u16>();
    let mut units: Vec<u16> = Vec::new();
    while units.len() < max_units {
        // SAFETY: `name` lies inside `buffer` and `units.len()` is below `max_units`, so this unit is inside the
        // buffer that PDH filled.
        let unit = unsafe { name.add(units.len()).read_unaligned() };
        if unit == 0 {
            break;
        }
        units.push(unit);
    }
    String::from_utf16_lossy(&units)
}

#[cfg(test)]
mod tests {
    use std::cell::Cell;

    use super::*;

    /// Picowatt-hours that a meter adds in one hour at 10 W: 10 Wh is 10^13 pWh.
    const TEN_WATTS_AN_HOUR: i64 = 10_000_000_000_000;
    /// One hour in milliseconds.
    const HOUR_MS: u64 = 3_600_000;

    /// A query that returns a fixed read result, so that the state machine runs without PDH.
    struct FakeMeters {
        read: Result<Vec<(String, i64)>, u32>,
    }

    impl InstanceReader for FakeMeters {
        fn read(&self) -> Result<Vec<(String, i64)>, u32> {
            self.read.clone()
        }
    }

    /// The instances of one reading, from (name, picowatt-hours) pairs.
    fn instances(pairs: &[(&str, i64)]) -> Vec<(String, i64)> {
        pairs
            .iter()
            .map(|&(name, pwh)| (name.to_string(), pwh))
            .collect()
    }

    /// The watts of the component called `name`, when the reading has it.
    fn watts_of(reading: &EnergyReading, name: &str) -> Option<f32> {
        reading
            .components
            .iter()
            .find(|component| component.name == name)
            .map(|component| component.watts)
    }

    #[test]
    fn package_core_dram_and_system_instances_are_classified() {
        assert_eq!(classify("rapl_package0_pkg"), Some(Part::Package));
        assert_eq!(classify("rapl_package1_pkg"), Some(Part::Package));
        assert_eq!(classify("rapl_package0_core0_core"), Some(Part::Cores));
        assert_eq!(classify("rapl_package0_core11_core"), Some(Part::Cores));
        assert_eq!(classify("rapl_package0_dram"), Some(Part::Dram));
        assert_eq!(classify("rapl_package0_psys"), Some(Part::System));
    }

    #[test]
    fn total_and_unknown_instances_are_ignored() {
        assert_eq!(classify("_total"), None);
        assert_eq!(classify("rapl_package0_total"), None);
        assert_eq!(
            classify("rapl_package0_core_core"),
            None,
            "a core needs a number"
        );
        assert_eq!(
            classify("rapl_packagex_pkg"),
            None,
            "a package needs a number"
        );
        assert_eq!(classify("gpu_power"), None);
    }

    #[test]
    fn the_instance_match_ignores_case() {
        assert_eq!(classify("RAPL_PACKAGE0_PKG"), Some(Part::Package));
        assert_eq!(classify("Rapl_Package0_Dram"), Some(Part::Dram));
    }

    #[test]
    fn picowatt_hours_over_an_interval_give_watts() {
        // Arithmetic check with an example value, not a validated measurement: 5.1099095833e10 pWh is 183.96 J, and over
        // 3037 ms that is about 60.57 W.
        let baseline = Baseline { pwh: 0, mono_ms: 0 };
        let watts = watts_between(baseline, 51_099_095_833, 3037).unwrap();
        assert!((watts - 60.57).abs() < 0.01, "got {watts}");
    }

    #[test]
    fn a_zero_interval_or_a_negative_difference_gives_no_watts() {
        let baseline = Baseline {
            pwh: 100,
            mono_ms: 1_000,
        };
        assert_eq!(watts_between(baseline, 200, 1_000), None, "no time passed");
        assert_eq!(
            watts_between(baseline, 50, 2_000),
            None,
            "the counter went down"
        );
        assert_eq!(
            watts_between(baseline, 200, 500),
            None,
            "the clock went back"
        );
    }

    #[test]
    fn the_first_reading_after_open_gives_no_value_but_takes_the_baseline() {
        let mut baselines = BTreeMap::new();
        let first = reading_from_instances(
            &instances(&[("rapl_package0_pkg", 1_000)]),
            &mut baselines,
            0,
        );
        assert_eq!(first, None);
        assert_eq!(baselines.len(), 1, "the first reading takes the baseline");
    }

    #[test]
    fn a_negative_difference_is_dropped_and_its_new_value_is_the_next_baseline() {
        let mut baselines = BTreeMap::new();
        reading_from_instances(
            &instances(&[("rapl_package0_pkg", TEN_WATTS_AN_HOUR)]),
            &mut baselines,
            0,
        );
        // The counter went down, so the instance is dropped and no value remains.
        let reset = reading_from_instances(
            &instances(&[("rapl_package0_pkg", 5)]),
            &mut baselines,
            HOUR_MS,
        );
        assert_eq!(reset, None, "a negative delta gives no component");

        // The value 5 is now the baseline: another 10 Wh over an hour gives 10 W.
        let next = reading_from_instances(
            &instances(&[("rapl_package0_pkg", 5 + TEN_WATTS_AN_HOUR)]),
            &mut baselines,
            2 * HOUR_MS,
        )
        .unwrap();
        assert!((watts_of(&next, "cpu:package").unwrap() - 10.0).abs() < 1e-3);
    }

    #[test]
    fn cores_are_summed_and_each_part_is_its_own_component() {
        let mut baselines = BTreeMap::new();
        let start: [(&str, i64); 4] = [
            ("rapl_package0_pkg", 0),
            ("rapl_package0_core0_core", 0),
            ("rapl_package0_core1_core", 0),
            ("rapl_package0_dram", 0),
        ];
        assert_eq!(
            reading_from_instances(&instances(&start), &mut baselines, 0),
            None
        );

        let later: [(&str, i64); 4] = [
            ("rapl_package0_pkg", TEN_WATTS_AN_HOUR),
            ("rapl_package0_core0_core", TEN_WATTS_AN_HOUR / 2),
            ("rapl_package0_core1_core", TEN_WATTS_AN_HOUR / 2),
            ("rapl_package0_dram", TEN_WATTS_AN_HOUR / 5),
        ];
        let reading = reading_from_instances(&instances(&later), &mut baselines, HOUR_MS).unwrap();
        let names: Vec<&str> = reading
            .components
            .iter()
            .map(|component| component.name.as_str())
            .collect();
        assert_eq!(names, ["cpu:package", "cpu:cores", "cpu:dram"]);
        assert!((watts_of(&reading, "cpu:package").unwrap() - 10.0).abs() < 1e-3);
        assert!((watts_of(&reading, "cpu:cores").unwrap() - 10.0).abs() < 1e-3);
        assert!((watts_of(&reading, "cpu:dram").unwrap() - 2.0).abs() < 1e-3);
        assert_eq!(reading.system_w, None);
    }

    #[test]
    fn psys_becomes_the_system_power_and_no_component() {
        let mut baselines = BTreeMap::new();
        reading_from_instances(&instances(&[("rapl_package0_psys", 0)]), &mut baselines, 0);
        let reading = reading_from_instances(
            &instances(&[("rapl_package0_psys", TEN_WATTS_AN_HOUR)]),
            &mut baselines,
            HOUR_MS,
        )
        .unwrap();
        assert!(reading.components.is_empty());
        assert!((reading.system_w.unwrap() - 10.0).abs() < 1e-3);
    }

    #[test]
    fn total_instances_give_no_reading() {
        let mut baselines = BTreeMap::new();
        reading_from_instances(&instances(&[("_total", 0)]), &mut baselines, 0);
        let reading = reading_from_instances(
            &instances(&[("_total", TEN_WATTS_AN_HOUR)]),
            &mut baselines,
            HOUR_MS,
        );
        assert_eq!(reading, None);
    }

    #[test]
    fn a_failed_open_is_not_retried_until_release() {
        let opens = Cell::new(0u32);
        let mut state: QueryState<FakeMeters> = QueryState::default();
        let mut baselines = BTreeMap::new();
        for _ in 0..2 {
            let reading = sample_from(
                &mut state,
                &mut baselines,
                || {
                    opens.set(opens.get() + 1);
                    Err(5)
                },
                0,
            );
            assert_eq!(reading, None);
        }
        assert_eq!(opens.get(), 1, "the failed open is tried once");

        // release() resets the state to Closed, so the next sample opens again.
        state = QueryState::default();
        let _ = sample_from(
            &mut state,
            &mut baselines,
            || {
                opens.set(opens.get() + 1);
                Err(5)
            },
            0,
        );
        assert_eq!(opens.get(), 2);
    }

    #[test]
    fn a_failed_collection_drops_the_query_and_the_baselines() {
        let opens = Cell::new(0u32);
        let mut baselines = BTreeMap::new();
        let mut state = QueryState::Open(FakeMeters {
            read: Ok(instances(&[("rapl_package0_pkg", 0)])),
        });
        let first = sample_from(&mut state, &mut baselines, || Err(0), 0);
        assert_eq!(first, None);
        assert_eq!(baselines.len(), 1, "the first reading takes the baseline");

        state = QueryState::Open(FakeMeters { read: Err(7) });
        let failing = sample_from(&mut state, &mut baselines, || Err(0), 1_000);
        assert_eq!(failing, None);
        assert!(
            matches!(state, QueryState::Closed),
            "the failed collection drops the query"
        );
        assert!(baselines.is_empty(), "and the baselines with it");

        let _ = sample_from(
            &mut state,
            &mut baselines,
            || {
                opens.set(opens.get() + 1);
                Err(0)
            },
            2_000,
        );
        assert_eq!(opens.get(), 1, "the next sample opens the query again");
    }

    /// Live test: a machine without energy meters gives no reading, and the query is closed on release.
    #[test]
    fn live_energy_is_sane_or_absent() {
        let mut sampler = EnergySampler::new();
        let _ = sampler.sample(0);
        if let Some(reading) = sampler.sample(1_000) {
            for component in &reading.components {
                assert!(component.watts.is_finite() && component.watts >= 0.0);
            }
            if let Some(system_w) = reading.system_w {
                assert!(system_w.is_finite() && system_w >= 0.0);
            }
        }
        sampler.release();
        assert!(!sampler.is_open(), "release closes the query");
    }
}
