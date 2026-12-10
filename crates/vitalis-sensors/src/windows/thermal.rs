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

use super::hw_sensors::CpuHw;
use super::pawnio::spd5118::zone_name;
use super::pawnio::superio_ite::IteReading;

use crate::{Reason, Sampled, ThermalReading, ZoneKind};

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
        let named_kelvin = query.read().map_err(|_| Reason::NoSensor)?;
        reading_from_zones(&named_kelvin).map(|_| ())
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
    let named_kelvin = match state {
        ZoneState::Open(query) => query.read(),
        ZoneState::Closed | ZoneState::Unavailable => return Err(Reason::NoSensor),
    };
    match named_kelvin {
        Ok(named_kelvin) => reading_from_zones(&named_kelvin),
        Err(_) => {
            *state = ZoneState::Closed;
            Err(Reason::NoSensor)
        }
    }
}

/// The zones that are plausible for a processor or system sensor, in Celsius, each with its name.
///
/// Each Kelvin value is converted to Celsius, then kept only when it lies between 20.0 and 125.0
/// inclusive. A NaN value fails the range test and is dropped. The names of the kept zones keep the
/// order of the zones, so the two vectors stay parallel. When every kept name is empty, the names
/// come back empty, which tells the core that the platform gives no names.
pub fn accept_zones(named_kelvin: &[(String, f64)]) -> (Vec<f64>, Vec<String>) {
    let plausible = MIN_PLAUSIBLE_C - LIMIT_TOLERANCE_C..=MAX_PLAUSIBLE_C + LIMIT_TOLERANCE_C;
    let mut zones = Vec::new();
    let mut names = Vec::new();
    for (name, kelvin) in named_kelvin {
        let celsius = *kelvin - KELVIN_OFFSET;
        if plausible.contains(&celsius) {
            zones.push(celsius);
            names.push(name.clone());
        }
    }
    if names.iter().all(String::is_empty) {
        names.clear();
    }
    (zones, names)
}

/// The reading from the named zones, in Kelvin: the hottest plausible zone and every plausible zone,
/// each with its name. No plausible zone means `NoSensor`.
fn reading_from_zones(named_kelvin: &[(String, f64)]) -> Sampled<ThermalReading> {
    let (accepted_c, zone_names) = accept_zones(named_kelvin);
    let zones: Vec<f32> = accepted_c.iter().map(|&celsius| celsius as f32).collect();
    let hottest_c = zones
        .iter()
        .copied()
        .reduce(f32::max)
        .ok_or(Reason::NoSensor)?;
    // The thermal zone counter gives ACPI zones only, so every zone is an ACPI zone.
    let zone_kinds = vec![ZoneKind::Acpi; zones.len()];
    Ok(ThermalReading {
        hottest_c,
        zones,
        zone_names,
        zone_kinds,
        cpu_c: None,
    })
}

/// One zone of a Tier B source, before it joins the ACPI zones of a reading (architecture Decision 1).
#[derive(Clone, Debug, PartialEq)]
pub struct HwZone {
    /// The sensor id of contracts.md "Sensor ids", such as `amd:tctl`, `amd:ccd1`, `ite:8689:temp2` or `spd:51`.
    pub name: String,
    /// The kind of the zone: `ZoneKind::Cpu`, `CpuDie`, `Board` or `Memory`.
    pub kind: ZoneKind,
    /// The temperature in degrees Celsius.
    pub celsius: f32,
}

/// The Tier B zones of one tick, in reading order, and the processor temperature that becomes `cpu_c`.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct TierBZones {
    /// The processor temperature in degrees Celsius, when the processor source reads one.
    pub cpu_c: Option<f32>,
    /// The processor, then the CCDs, the board zones and the memory modules.
    pub zones: Vec<HwZone>,
}

/// The Tier B zones of one tick from the readings of the sources. `board` is passed only while FANS asks for it and
/// `memory` only while MEM_TEMP asks for it, so that the zones follow the plan bits (architecture Decision 17).
pub fn tier_b_zones(cpu: &CpuHw, board: Option<&IteReading>, memory: &[(u8, f32)]) -> TierBZones {
    let mut zones = Vec::new();
    if let Some(celsius) = cpu.tctl_or_package_c {
        zones.push(HwZone {
            name: cpu.temperature_name.to_owned(),
            kind: ZoneKind::Cpu,
            celsius,
        });
    }
    for &(index, celsius) in &cpu.ccds {
        zones.push(HwZone {
            name: format!("amd:ccd{index}"),
            kind: ZoneKind::CpuDie,
            celsius,
        });
    }
    if let Some(reading) = board {
        let chip = reading.chip_id;
        for &(index, celsius) in &reading.temps_c {
            zones.push(HwZone {
                name: format!("ite:{chip:x}:temp{index}"),
                kind: ZoneKind::Board,
                celsius,
            });
        }
    }
    for &(addr, celsius) in memory {
        zones.push(HwZone {
            name: zone_name(addr),
            kind: ZoneKind::Memory,
            celsius,
        });
    }
    TierBZones {
        cpu_c: cpu.tctl_or_package_c,
        zones,
    }
}

/// The reading of one tick: the Tier B zones first, then the ACPI zones of the thermal query, with `cpu_c` from the
/// processor source. A Tier B zone is a reading even when ACPI gives none. With no zone from either side the reading is
/// `NoSensor`, as before (architecture Decision 12).
pub fn merge_zones(acpi: Sampled<ThermalReading>, tier_b: TierBZones) -> Sampled<ThermalReading> {
    let acpi = acpi.ok();
    if tier_b.zones.is_empty() && acpi.is_none() {
        return Err(Reason::NoSensor);
    }
    let mut zones = Vec::new();
    let mut names = Vec::new();
    let mut kinds = Vec::new();
    for zone in tier_b.zones {
        zones.push(zone.celsius);
        names.push(zone.name);
        kinds.push(zone.kind);
    }
    if let Some(acpi) = acpi {
        // An ACPI reading without names gets an empty name per zone, so that the three vectors keep one length.
        let acpi_names = if acpi.zone_names.len() == acpi.zones.len() {
            acpi.zone_names
        } else {
            vec![String::new(); acpi.zones.len()]
        };
        zones.extend(acpi.zones);
        names.extend(acpi_names);
        kinds.extend(acpi.zone_kinds);
    }
    let hottest_c = stable_hottest(&zones, &kinds).ok_or(Reason::NoSensor)?;
    if names.iter().all(String::is_empty) {
        names.clear();
    }
    Ok(ThermalReading {
        hottest_c,
        zones,
        zone_names: names,
        zone_kinds: kinds,
        cpu_c: tier_b.cpu_c,
    })
}

/// The `hottest_c` of a merged reading: the highest zone that every thermal tick reads. Board and memory zones
/// are left out, because they join a reading only on ticks that also read FANS or MEM_TEMP, and the recorded
/// maximum would otherwise change its composition once per background interval. When no other zone exists, the
/// highest of all zones is used. `kinds[i]` is the kind of `zones[i]`; a zone without a kind counts as stable.
fn stable_hottest(zones: &[f32], kinds: &[ZoneKind]) -> Option<f32> {
    let stable = zones
        .iter()
        .enumerate()
        .filter(|(index, _)| !matches!(kinds.get(*index), Some(ZoneKind::Board | ZoneKind::Memory)))
        .map(|(_, celsius)| *celsius)
        .reduce(f32::max);
    stable.or_else(|| zones.iter().copied().reduce(f32::max))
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

/// A query that yields the name and Kelvin value of each zone. The sampler's state machine is
/// written against this trait, so that its tests need no PDH.
trait ZoneReader {
    /// Collects once and returns the name and the Kelvin value of every zone that holds valid data.
    fn read(&self) -> Result<Vec<(String, f64)>, u32>;
}

impl ZoneReader for ZoneQuery {
    fn read(&self) -> Result<Vec<(String, f64)>, u32> {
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

/// The name and Kelvin value of every instance of a counter that holds valid data, after the last
/// collection. The names come from the same buffer as the values, so no PDH call is added.
fn read_kelvin(counter: PDH_HCOUNTER) -> Result<Vec<(String, f64)>, u32> {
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
    let mut zones = Vec::with_capacity(items);
    for index in 0..items {
        // SAFETY: `index` is below `items`, so the item lies inside the buffer that PDH filled.
        let item = unsafe { base.add(index).read_unaligned() };
        let state = item.FmtValue.CStatus;
        if state == PDH_CSTATUS_VALID_DATA || state == PDH_CSTATUS_NEW_DATA {
            // SAFETY: the format is PDH_FMT_DOUBLE, so the double member is the one PDH set.
            let kelvin = unsafe { item.FmtValue.Anonymous.doubleValue };
            zones.push((item_name(item.szName, &buffer), kelvin));
        }
    }
    Ok(zones)
}

/// The text of the zero-terminated UTF-16 name that PDH wrote into `buffer` at `name`. The scan
/// stops at the terminator or at the end of the buffer, whichever comes first. A null pointer, or
/// one that does not point into the buffer, gives an empty name.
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
        // SAFETY: `name` lies inside `buffer` and `units.len()` is below `max_units`, so this unit
        // is inside the buffer that PDH filled.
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

    /// A query that returns a fixed read result, so that the state machine runs without PDH.
    struct FakeZones {
        read: Result<Vec<(String, f64)>, u32>,
    }

    impl ZoneReader for FakeZones {
        fn read(&self) -> Result<Vec<(String, f64)>, u32> {
            self.read.clone()
        }
    }

    /// Zones without names, for the tests that look only at the Kelvin values.
    fn unnamed(kelvin: &[f64]) -> Vec<(String, f64)> {
        kelvin.iter().map(|&value| (String::new(), value)).collect()
    }

    /// Zones with the given names and Kelvin values, for the tests of the pairing.
    fn named(pairs: &[(&str, f64)]) -> Vec<(String, f64)> {
        pairs
            .iter()
            .map(|&(name, kelvin)| (name.to_string(), kelvin))
            .collect()
    }

    /// The Celsius values of the plausible zones, for the tests of the range.
    fn plausible(kelvin: &[f64]) -> Vec<f64> {
        accept_zones(&unnamed(kelvin)).0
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
            read: Ok(unnamed(&[318.15, 290.0])),
        });
        let reading = sample_from(&mut state, || Err(0)).map(|reading| reading.hottest_c.round());
        assert_eq!(reading, Ok(45.0), "the 16.9 C zone is not a reading");
    }

    #[test]
    fn kelvin_zones_convert_to_celsius() {
        let accepted = plausible(&[318.15, 303.15]);
        assert_eq!(accepted.len(), 2);
        assert!((accepted[0] - 45.0).abs() < 1e-9, "got {}", accepted[0]);
        assert!((accepted[1] - 30.0).abs() < 1e-9, "got {}", accepted[1]);
    }

    #[test]
    fn zone_at_16_9_celsius_is_rejected() {
        // The only zone on the spike machine: 290.00 K, which is about 16.9 C. Not a CPU reading.
        assert!(plausible(&[290.0]).is_empty());
    }

    #[test]
    fn plausible_zone_of_45_celsius_is_accepted() {
        assert_eq!(plausible(&[318.15]).len(), 1);
    }

    #[test]
    fn limits_of_20_and_125_celsius_are_inclusive() {
        assert_eq!(plausible(&[293.15]).len(), 1, "20.0 C must pass");
        assert_eq!(plausible(&[398.15]).len(), 1, "125.0 C must pass");
    }

    #[test]
    fn values_just_outside_the_limits_are_rejected() {
        assert!(plausible(&[398.25]).is_empty(), "125.1 C must fail");
        assert!(plausible(&[293.05]).is_empty(), "19.9 C must fail");
    }

    #[test]
    fn nan_zone_is_rejected() {
        assert!(plausible(&[f64::NAN]).is_empty());
    }

    #[test]
    fn only_plausible_zones_are_kept_from_a_mixed_list() {
        let accepted = plausible(&[290.0, 318.15, f64::NAN, 398.25]);
        assert_eq!(accepted.len(), 1);
        assert!((accepted[0] - 45.0).abs() < 1e-9);
    }

    #[test]
    fn hottest_is_the_maximum_of_the_accepted_zones() {
        let reading = reading_from_zones(&unnamed(&[303.65, 318.15, 311.15])).unwrap();
        assert!((reading.hottest_c - 45.0).abs() < 1e-6);
        assert_eq!(reading.zones.len(), 3);
    }

    #[test]
    fn no_accepted_zone_is_no_sensor() {
        assert_eq!(reading_from_zones(&[]), Err(Reason::NoSensor));
    }

    #[test]
    fn filtered_zones_drop_their_names() {
        let input = named(&[("TZ00", 318.15), ("TZ01", 290.0), ("TZ02", 303.15)]);
        let (zones, names) = accept_zones(&input);
        assert_eq!(
            names,
            vec!["TZ00", "TZ02"],
            "the 16.9 C zone takes its name with it"
        );
        assert_eq!(zones.len(), names.len());
        assert!((zones[0] - 45.0).abs() < 1e-9);
        assert!((zones[1] - 30.0).abs() < 1e-9);
    }

    #[test]
    fn no_plausible_zone_gives_no_names() {
        let (zones, names) = accept_zones(&named(&[("TZ00", 290.0)]));
        assert!(zones.is_empty());
        assert!(names.is_empty());
    }

    #[test]
    fn all_empty_names_give_an_empty_names_vec() {
        let (zones, names) = accept_zones(&named(&[("", 318.15), ("", 303.15)]));
        assert_eq!(zones.len(), 2);
        assert!(
            names.is_empty(),
            "no label is sent when the platform gives no names"
        );
    }

    #[test]
    fn names_keep_the_order_of_the_zones() {
        let input = named(&[("TZ02", 333.15), ("TZ00", 318.15), ("TZ01", 303.15)]);
        let (zones, names) = accept_zones(&input);
        assert_eq!(names, vec!["TZ02", "TZ00", "TZ01"]);
        assert!((zones[0] - 60.0).abs() < 1e-9, "got {}", zones[0]);
        assert!((zones[1] - 45.0).abs() < 1e-9, "got {}", zones[1]);
        assert!((zones[2] - 30.0).abs() < 1e-9, "got {}", zones[2]);
    }

    #[test]
    fn an_empty_name_keeps_its_place_among_named_zones() {
        let (_, names) = accept_zones(&named(&[("", 318.15), ("TZ01", 303.15)]));
        assert_eq!(names, vec!["", "TZ01"]);
    }

    #[test]
    fn reading_carries_the_names_of_the_accepted_zones() {
        let named_zones = named(&[("TZ00", 318.15), ("TZ01", 303.15)]);
        let reading = reading_from_zones(&named_zones).unwrap();
        assert_eq!(reading.zone_names, vec!["TZ00", "TZ01"]);
        assert_eq!(reading.zones.len(), 2);
    }

    #[test]
    fn every_zone_is_an_acpi_zone_and_no_processor_temperature_is_read() {
        let reading = reading_from_zones(&unnamed(&[303.65, 318.15, 311.15])).unwrap();
        assert_eq!(reading.zone_kinds, vec![ZoneKind::Acpi; 3]);
        assert_eq!(reading.zone_kinds.len(), reading.zones.len());
        assert_eq!(reading.cpu_c, None);
    }

    #[test]
    fn item_name_reads_to_the_terminator_and_no_further() {
        // Eight UTF-16 units in a buffer of two words, all zero to begin with.
        let mut buffer = vec![0u64; 2];
        let units: *mut u16 = buffer.as_mut_ptr().cast();
        // SAFETY: the eight units lie inside the buffer, so each write is in bounds.
        unsafe {
            for (index, unit) in "TZ0".encode_utf16().enumerate() {
                units.add(index).write(unit);
            }
        }
        assert_eq!(item_name(units, &buffer), "TZ0");
        // SAFETY: the eight units lie inside the buffer, so each write is in bounds.
        unsafe {
            for index in 0..8 {
                units.add(index).write(u16::from(b'A'));
            }
        }
        assert_eq!(
            item_name(units, &buffer),
            "AAAAAAAA",
            "no terminator: the name stops at the end of the buffer"
        );
        assert_eq!(item_name(std::ptr::null(), &buffer), "");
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

    /// A processor with Tctl at 60 C and one CCD at 70 C, the Tier B input of the zone tests.
    fn amd_cpu() -> CpuHw {
        CpuHw {
            tctl_or_package_c: Some(60.0),
            temperature_name: "amd:tctl",
            ccds: vec![(1, 70.0)],
            ..CpuHw::default()
        }
    }

    /// The Tier B zones come first in reading order, each with its name and kind, and `cpu_c` is Tctl.
    #[test]
    fn tier_b_zones_come_first_in_reading_order_with_their_kinds() {
        let board = IteReading {
            chip_id: 0x8689,
            temps_c: vec![(2, 45.0)],
            fans_rpm: Vec::new(),
        };
        let zones = tier_b_zones(&amd_cpu(), Some(&board), &[(0x51, 41.0)]);
        let reading =
            merge_zones(Err(Reason::NoSensor), zones).expect("the Tier B zones are a reading");
        assert_eq!(
            reading.zone_names,
            ["amd:tctl", "amd:ccd1", "ite:8689:temp2", "spd:51"]
        );
        assert_eq!(reading.zones, [60.0, 70.0, 45.0, 41.0]);
        assert_eq!(
            reading.zone_kinds,
            [
                ZoneKind::Cpu,
                ZoneKind::CpuDie,
                ZoneKind::Board,
                ZoneKind::Memory
            ]
        );
        assert_eq!(reading.cpu_c, Some(60.0));
        assert_eq!(
            reading.hottest_c, 70.0,
            "hottest is the maximum of the zones that every tick reads"
        );
    }

    /// Board and memory zones are left out of `hottest_c`, so that it keeps one composition on every tick.
    #[test]
    fn hottest_leaves_out_board_and_memory_zones() {
        let board = IteReading {
            chip_id: 0x8689,
            temps_c: vec![(2, 95.0)],
            fans_rpm: Vec::new(),
        };
        let with_board = merge_zones(
            Err(Reason::NoSensor),
            tier_b_zones(&amd_cpu(), Some(&board), &[(0x51, 99.0)]),
        )
        .expect("a reading");
        let without = merge_zones(Err(Reason::NoSensor), tier_b_zones(&amd_cpu(), None, &[]))
            .expect("a reading");
        assert_eq!(with_board.zones.len(), 4, "every zone stays in the list");
        assert_eq!(with_board.hottest_c, 70.0);
        assert_eq!(with_board.hottest_c, without.hottest_c);
    }

    /// With board or memory zones only, the highest of them is the reading, as there is nothing else to show.
    #[test]
    fn hottest_falls_back_to_every_zone_when_only_board_and_memory_exist() {
        assert_eq!(
            stable_hottest(&[45.0, 41.0], &[ZoneKind::Board, ZoneKind::Memory]),
            Some(45.0)
        );
        assert_eq!(stable_hottest(&[], &[]), None);
        assert_eq!(
            stable_hottest(&[90.0, 50.0], &[ZoneKind::Board, ZoneKind::Acpi]),
            Some(50.0)
        );
    }

    /// The ACPI zones follow the processor zones and keep their names and their Acpi kind.
    #[test]
    fn acpi_zones_follow_the_processor_and_keep_their_names_and_kind() {
        let acpi = Ok(ThermalReading {
            hottest_c: 45.0,
            zones: vec![45.0],
            zone_names: vec!["\\_TZ.TZ10".to_owned()],
            zone_kinds: vec![ZoneKind::Acpi],
            cpu_c: None,
        });
        let reading = merge_zones(acpi, tier_b_zones(&amd_cpu(), None, &[])).expect("a reading");
        assert_eq!(reading.zone_names, ["amd:tctl", "amd:ccd1", "\\_TZ.TZ10"]);
        assert_eq!(
            reading.zone_kinds,
            [ZoneKind::Cpu, ZoneKind::CpuDie, ZoneKind::Acpi]
        );
        assert_eq!(reading.zones, [60.0, 70.0, 45.0]);
        assert_eq!(reading.cpu_c, Some(60.0));
    }

    /// Without Tier B zones the ACPI reading stays as it was: its zones, and no processor temperature.
    #[test]
    fn acpi_alone_is_unchanged_and_has_no_processor_temperature() {
        let acpi = Ok(ThermalReading {
            hottest_c: 45.0,
            zones: vec![45.0],
            zone_names: Vec::new(),
            zone_kinds: vec![ZoneKind::Acpi],
            cpu_c: None,
        });
        let reading = merge_zones(acpi, TierBZones::default()).expect("a reading");
        assert_eq!(reading.zones, [45.0]);
        assert!(
            reading.zone_names.is_empty(),
            "no name is invented for an ACPI zone without one"
        );
        assert_eq!(reading.zone_kinds, [ZoneKind::Acpi]);
        assert_eq!(reading.cpu_c, None);
    }

    /// A Tier B zone is a reading even when the ACPI thermal query gives none.
    #[test]
    fn tier_b_is_a_reading_when_acpi_has_none() {
        let reading = merge_zones(Err(Reason::NoSensor), tier_b_zones(&amd_cpu(), None, &[]))
            .expect("the processor zones are a reading");
        assert_eq!(reading.zones.len(), 2);
        assert_eq!(reading.cpu_c, Some(60.0));
    }

    /// With no zone from either side the reading is `NoSensor`, as it was before Tier B.
    #[test]
    fn no_zone_from_either_side_is_no_sensor() {
        assert_eq!(
            merge_zones(Err(Reason::NoSensor), TierBZones::default()),
            Err(Reason::NoSensor)
        );
    }

    /// The board zones are listed only when the caller passes the board reading (FANS), so a THERMAL-only tick has none.
    #[test]
    fn board_zones_are_listed_only_when_the_board_is_passed() {
        let board = IteReading {
            chip_id: 0x8689,
            temps_c: vec![(1, 30.0)],
            fans_rpm: Vec::new(),
        };
        assert!(tier_b_zones(&CpuHw::default(), None, &[]).zones.is_empty());
        let with_board = tier_b_zones(&CpuHw::default(), Some(&board), &[]);
        assert_eq!(with_board.zones.len(), 1);
        assert_eq!(with_board.zones[0].kind, ZoneKind::Board);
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
