//! Panel state and details for the open panel window (`vt_set_panel`, `vt_panel_details`).
//!
//! [`details_json`] gives the envelope of the open module (contracts.md): the hero value, a subtitle,
//! the secondary numbers and the processes that use the resource. The GPU and Disk panels add their
//! own lists. The core returns keys, codes and numbers; the texts are numbers and units formatted by
//! `format.rs` with the locale, and the words belong to the shells. A value the platform does not
//! give is left out, so the shell shows an em dash for it. A hero that cannot be computed has a null
//! value, the unavailable state and the reason code.

use std::cmp::Ordering;

use serde_json::{json, Value};
use vitalis_sensors::{
    net_process_order, ConnectionKind, CoreClass, CoreReading, CoreReadings, CoreTimes, DiskHealth,
    DiskHealthStatus, EnergyReading, GpuInfo, GpuKind, MemoryInfo, MemoryKind, MemoryPressure,
    NetLink, NetProcessRow, PowerComponent, ProcessUsage, Reason, Sample, Sampled, SensorStatus,
    ThermalReading, VolumeInfo, WifiBand, WifiStandard, ZoneKind,
};

use crate::catalog::{
    self, Module, State, Unit, SERIES_CPU_SYSTEM, SERIES_CPU_USER, SERIES_MEM_USED, SERIES_NET_RX,
    SERIES_NET_TX,
};
use crate::engine::Core;
use crate::format::{self, Locale};
use crate::frame::{self, KEY_CPU_USAGE};
use crate::settings::{DiskSetting, NetUnit, Settings};

/// The text of a value that is not available. It is the same em dash the tray uses.
const UNAVAILABLE_TEXT: &str = "\u{2014}";

/// What the panel details keep between ticks. The disk space source runs once a minute, and the CPU
/// kinds need the counters of the previous tick, so both are kept here.
#[derive(Debug, Default)]
pub(crate) struct PanelState {
    /// Cumulative counters of each logical core at the last tick that had them.
    cores: Vec<CoreCounters>,
    /// Usage of the lowest and the highest class of core at the last tick, in percent: the efficiency and the
    /// performance cores on Windows. `None` when the processor has one class of core or the last tick had no
    /// usable delta.
    kinds: Option<(f32, f32)>,
    /// The volumes of the last tick that listed any. Most ticks list none.
    volumes: Vec<VolumeInfo>,
}

/// The cumulative counters of one logical core and its efficiency class.
#[derive(Debug, Clone, Copy, PartialEq)]
struct CoreCounters {
    class: u8,
    busy: u64,
    idle: u64,
}

impl PanelState {
    /// Keeps what the panel details need from the sample of one tick.
    pub(crate) fn observe(&mut self, sample: &Sample) {
        if let Some(Ok(cpu)) = &sample.cpu {
            self.observe_cores(&cpu.cores);
        }
        if let Some(Ok(disk)) = &sample.disk {
            if !disk.volumes.is_empty() {
                self.volumes = disk.volumes.clone();
            }
        }
    }

    /// Forgets the per-core counters, so the next tick starts the CPU kinds again. The core calls it
    /// when the open panel changes and when sampling resumes after a pause.
    pub(crate) fn reset_cores(&mut self) {
        self.cores.clear();
        self.kinds = None;
    }

    /// The usage of the lowest and the highest class of core at the last tick, when the processor has two or more
    /// classes.
    pub(crate) fn kinds(&self) -> Option<(f32, f32)> {
        self.kinds
    }

    /// The volumes of the last tick that listed any.
    pub(crate) fn volumes(&self) -> &[VolumeInfo] {
        &self.volumes
    }

    /// Stores this tick's counters and computes the kinds from the change since the last tick. A
    /// change in the number of cores (a processor that was added or removed) gives no kinds.
    fn observe_cores(&mut self, cores: &[CoreTimes]) {
        let now: Vec<CoreCounters> = cores
            .iter()
            .map(|core| CoreCounters {
                class: core.efficiency_class,
                busy: core.busy_ticks,
                idle: core.idle_ticks,
            })
            .collect();
        let before = std::mem::replace(&mut self.cores, now);
        self.kinds = None;
        if before.is_empty() || before.len() != self.cores.len() {
            return;
        }
        let mut classes: Vec<u8> = self.cores.iter().map(|core| core.class).collect();
        classes.sort_unstable();
        classes.dedup();
        if classes.len() < 2 {
            return;
        }
        let lowest = class_usage(&before, &self.cores, classes[0]);
        let highest = class_usage(&before, &self.cores, classes[classes.len() - 1]);
        if let (Some(efficiency), Some(performance)) = (lowest, highest) {
            self.kinds = Some((efficiency, performance));
        }
    }
}

/// Usage in percent of the cores of `class` over the change from `before` to `now`: busy time over
/// busy plus idle time. A counter that went backwards adds nothing. `None` when no time passed.
fn class_usage(before: &[CoreCounters], now: &[CoreCounters], class: u8) -> Option<f32> {
    let (mut busy_total, mut time_total) = (0u64, 0u64);
    for (old, new) in before.iter().zip(now) {
        if new.class == class {
            let busy = new.busy.saturating_sub(old.busy);
            let idle = new.idle.saturating_sub(old.idle);
            busy_total += busy;
            time_total += busy + idle;
        }
    }
    (time_total > 0).then(|| (100.0 * busy_total as f64 / time_total as f64) as f32)
}

/// The `vt_panel_details` JSON: the envelope of the open module, or `{"module": null}` when no panel
/// is open. See the module documentation for the rules of the values.
pub fn details_json(core: &Core) -> String {
    let value = match core.open_panel() {
        None => json!({ "module": null }),
        Some(Module::Cpu) => cpu_panel(core),
        Some(Module::Gpu) => gpu_panel(core),
        Some(Module::Mem) => memory_panel(core),
        Some(Module::Disk) => disk_panel(core),
        Some(Module::Net) => network_panel(core),
        Some(Module::Tmp) => temperature_panel(core),
    };
    value.to_string()
}

/// The envelope shared by every module panel. The GPU and Disk panels add their lists to it.
fn envelope(
    module: Module,
    hero: Value,
    subtitle: Vec<Value>,
    numbers: Vec<Value>,
    processes: Vec<Value>,
) -> Value {
    json!({
        "module": module.as_str(),
        "hero": hero,
        "subtitle": subtitle,
        "numbers": numbers,
        "processes": processes,
    })
}

/// A hero with its value, unit, text and state.
fn hero_value(unit: Unit, value: f32, text: String, state: State) -> Value {
    json!({
        "value": round1(f64::from(value)),
        "unit": unit.code(),
        "text": text,
        "state": state.code(),
    })
}

/// A hero that cannot be shown: a null value, the em dash, the unavailable state and the reason.
fn hero_unavailable(unit: Unit, reason: Reason) -> Value {
    json!({
        "value": null,
        "unit": unit.code(),
        "text": UNAVAILABLE_TEXT,
        "state": State::Unavailable.code(),
        "reason": reason.code(),
    })
}

/// A `{key, text}` entry of a subtitle or numbers list.
fn text_entry(key: &str, text: String) -> Value {
    json!({ "key": key, "text": text })
}

/// A `{key, code}` entry: a stable code that the shell maps to words.
fn code_entry(key: &str, code: &str) -> Value {
    json!({ "key": key, "code": code })
}

/// A process entry: its name, the number that ranks it and the text of that number. A number that is NaN has no rate
/// yet: its value is null and its text the em dash, and `text` is not called.
fn process_entry(name: &str, value: f64, text: impl FnOnce() -> String) -> Value {
    if value.is_nan() {
        json!({ "name": name, "value": null, "text": UNAVAILABLE_TEXT })
    } else {
        json!({ "name": name, "value": round1(value), "text": text() })
    }
}

/// How a process list is cut. Every panel keeps the `process_rows` setting rows on both systems. A row without a rate
/// is listed after the rows that have a number.
#[derive(Debug, Clone, Copy)]
struct ProcessList {
    limit: usize,
    keep_unrated: bool,
}

/// The cut of the process lists of this handle: the `process_rows` setting.
fn process_list(core: &Core) -> ProcessList {
    ProcessList {
        limit: core.current_settings().process_rows as usize,
        keep_unrated: true,
    }
}

/// Rounds to one decimal place, so that the JSON carries `17.7` and not the noise of an f32.
fn round1(value: f64) -> f64 {
    (value * 10.0).round() / 10.0
}

/// The state of `value` under the thresholds of `indicator`, the same rule the tray uses.
fn state_of(settings: &Settings, indicator: &str, value: f32) -> State {
    match catalog::indicator(indicator) {
        Some(def) => frame::thresholds_of(settings, indicator, &def).state(Some(value)),
        None => State::NoThresholds,
    }
}

/// The hero of an indicator's value. Its state and its `warn` and `crit` come from one set of
/// thresholds: the settings' entry of the indicator, or the catalog defaults without one. An indicator
/// without thresholds (the network rates) gives the state `no_thresholds` and no `warn` or `crit`.
fn indicator_hero(
    settings: &Settings,
    indicator: &str,
    unit: Unit,
    value: f32,
    text: String,
) -> Value {
    let thresholds =
        catalog::indicator(indicator).map(|def| frame::thresholds_of(settings, indicator, &def));
    let state = thresholds.map_or(State::NoThresholds, |thresholds| {
        thresholds.state(Some(value))
    });
    let mut hero = hero_value(unit, value, text, state);
    if let Some(thresholds) = thresholds {
        if let Some(warn) = thresholds.warn {
            hero["warn"] = json!(round1(f64::from(warn)));
        }
        if let Some(crit) = thresholds.crit {
            hero["crit"] = json!(round1(f64::from(crit)));
        }
    }
    hero
}

/// The processes of a panel list, at most `list.limit`, with the number that ranks each one. `rank` gives that number:
/// a process without one (`None`) is left out, and so is an infinite number. A number that is NaN has no rate yet:
/// it is listed after every row with a number, in the sampler's order, when `list.keep_unrated` is set, and it is left
/// out otherwise. The rows with a number are sorted largest first; the sort is stable, so ties keep the sampler's order.
fn top_processes(
    sample: Option<&Sample>,
    list: ProcessList,
    rank: impl Fn(&ProcessUsage) -> Option<f64>,
) -> Vec<(f64, &ProcessUsage)> {
    let Some(Ok(reading)) = sample.and_then(|sample| sample.processes.as_ref()) else {
        return Vec::new();
    };
    let mut ranked: Vec<(f64, &ProcessUsage)> = reading
        .top
        .iter()
        .filter_map(|process| {
            rank(process)
                .filter(|value| !value.is_infinite())
                .map(|value| (value, process))
        })
        .filter(|(value, _)| list.keep_unrated || !value.is_nan())
        .collect();
    ranked.sort_by(|a, b| match (a.0.is_nan(), b.0.is_nan()) {
        (false, false) => b.0.total_cmp(&a.0),
        (false, true) => Ordering::Less,
        (true, false) => Ordering::Greater,
        (true, true) => Ordering::Equal,
    });
    ranked.truncate(list.limit);
    ranked
}

/// The value when it is a number. The sensors report a missing value as NaN.
fn finite(value: Option<f32>) -> Option<f32> {
    value.filter(|value| value.is_finite())
}

/// The CPU panel: total usage, user and system, the kinds of core, the system uptime as the `uptime`
/// number when it is readable, the ring of each logical processor, frequency and temperature. The temperature is
/// in the subtitle on macOS and the last number, `temperature`, on Windows.
fn cpu_panel(core: &Core) -> Value {
    let settings = core.current_settings();
    let locale = core.current_locale();
    let sample = core.last_sample();
    let cpu = sample.and_then(|sample| sample.cpu.as_ref());
    let hero = match cpu {
        // The usage is zero until the first delta exists, as the tray shows it.
        Some(Ok(_)) => {
            let usage = core.last_series_value(KEY_CPU_USAGE).unwrap_or(0.0);
            indicator_hero(
                settings,
                "cpu",
                Unit::Percent,
                usage,
                format::format_percent(usage, 0, locale),
            )
        }
        Some(Err(reason)) => hero_unavailable(Unit::Percent, *reason),
        None => hero_unavailable(Unit::Percent, Reason::NoSensor),
    };

    let mut subtitle = Vec::new();
    if let Some(Ok(reading)) = cpu {
        if let Some(mhz) = finite(reading.frequency_mhz) {
            let hertz = f64::from(mhz) * 1e6;
            subtitle.push(text_entry(
                "frequency",
                format::format_frequency_hz(hertz, locale),
            ));
        }
    }
    // The processor temperature, when it is a number: the processor reading, else the hottest zone. macOS shows it in
    // the subtitle; Windows lists it below.
    let windows = core.os_is_windows();
    let temperature = sample
        .and_then(|sample| sample.thermal.as_ref())
        .and_then(|thermal| thermal.as_ref().ok())
        .map(|thermal| thermal.cpu_c.unwrap_or(thermal.hottest_c))
        .filter(|celsius| celsius.is_finite());
    if let Some(celsius) = temperature.filter(|_| !windows) {
        subtitle.push(text_entry(
            "temperature",
            format::format_celsius(celsius, locale),
        ));
    }

    let mut numbers = Vec::new();
    if let Some(Ok(_)) = cpu {
        for (key, series) in [("user", SERIES_CPU_USER), ("system", SERIES_CPU_SYSTEM)] {
            if let Some(value) = core.last_series_value(series) {
                numbers.push(text_entry(key, format::format_percent(value, 0, locale)));
            }
        }
        if let Some((efficiency, performance)) = core.panel_state().and_then(|state| state.kinds())
        {
            numbers.push(text_entry(
                "efficiency_cores",
                format::format_percent(efficiency, 0, locale),
            ));
            numbers.push(text_entry(
                "performance_cores",
                format::format_percent(performance, 0, locale),
            ));
        }
    }
    // The processor power is requested only while this panel is open. No reading, or a value that is not a
    // number, leaves the number out, so it never shows zero for lack of a source.
    if let Some(Ok(energy)) = sample.and_then(|sample| sample.energy.as_ref()) {
        if let Some(watts) = processor_watts(energy) {
            numbers.push(text_entry("power", format::format_watts(watts, locale)));
        }
    }
    // The system uptime is requested only while this panel is open. An unreadable or absent uptime
    // leaves the number out.
    if let Some(Ok(seconds)) = sample.and_then(|sample| sample.uptime_seconds.as_ref()) {
        numbers.push(text_entry("uptime", format::format_uptime(*seconds)));
    }
    // Windows lists the hottest processor temperature as the last number.
    if let Some(celsius) = temperature.filter(|_| windows) {
        numbers.push(text_entry(
            "temperature",
            format::format_celsius(celsius, locale),
        ));
    }

    let processes = top_processes(sample, process_list(core), |process| {
        Some(f64::from(process.cpu_pct))
    })
    .into_iter()
    .map(|(share, process)| {
        process_entry(&process.name, share, || {
            format::format_percent(process.cpu_pct, 1, locale)
        })
    })
    .collect();
    let mut panel = envelope(Module::Cpu, hero, subtitle, numbers, processes);
    cpu_ring_fields(
        &mut panel,
        sample.and_then(|sample| sample.cpu_cores.as_ref()),
    );
    // The processor model is hardware data: a name that is unreadable or empty leaves the field out.
    if let Some(Ok(model)) = sample.and_then(|sample| sample.cpu_model.as_ref()) {
        if !model.trim().is_empty() {
            panel["model"] = json!(model);
        }
    }
    panel
}

/// Adds the rings of the CPU panel: `cores` in processor order, each with its usage and class, and
/// `core_groups` with the mean usage of each class that has cores. A processor whose usage is not a
/// number has no ring, the same rule as the class means. An unavailable reading sends `cores_reason`
/// with its code instead of the rings. Before the first reading nothing is added.
fn cpu_ring_fields(panel: &mut Value, reading: Option<&Sampled<CoreReadings>>) {
    match reading {
        None => {}
        Some(Err(reason)) => {
            panel["cores_reason"] = json!(reason.code());
        }
        Some(Ok(cores)) => {
            let rings: Vec<Value> = cores
                .iter()
                .filter(|core| core.usage_percent.is_finite())
                .map(|core| {
                    json!({
                        "usage": round1(f64::from(core.usage_percent)),
                        "class": class_code(core.class),
                    })
                })
                .collect();
            let mut groups = serde_json::Map::new();
            for class in [
                CoreClass::Super,
                CoreClass::Performance,
                CoreClass::Efficiency,
            ] {
                if let Some(mean) = class_mean(cores, class) {
                    groups.insert(class_code(class).to_owned(), json!(round1(mean)));
                }
            }
            panel["cores"] = json!(rings);
            panel["core_groups"] = Value::Object(groups);
        }
    }
}

/// The mean usage in percent of the processors of `class`, over the finite values. `None` when no
/// processor of that class has one.
fn class_mean(cores: &[CoreReading], class: CoreClass) -> Option<f64> {
    let (sum, count) = cores
        .iter()
        .filter(|core| core.class == class && core.usage_percent.is_finite())
        .fold((0.0_f64, 0_usize), |(sum, count), core| {
            (sum + f64::from(core.usage_percent), count + 1)
        });
    (count > 0).then(|| sum / count as f64)
}

/// The code of a core class, which the shell maps to a word.
fn class_code(class: CoreClass) -> &'static str {
    match class {
        CoreClass::Super => "super",
        CoreClass::Performance => "performance",
        CoreClass::Efficiency => "efficiency",
    }
}

/// The GPU panel: the busiest GPU as the hero, one entry per GPU, the frame rate when it is on, and
/// the processes across all GPUs with the slot of each. While frame rate is on and its reading is
/// unavailable, the panel sends `fps_reason` with the reason code and no frame rate number.
fn gpu_panel(core: &Core) -> Value {
    let settings = core.current_settings();
    let locale = core.current_locale();
    let sample = core.last_sample();
    let mut busiest_slot = None;
    let (hero, gpus) = match sample.and_then(|sample| sample.gpu.as_ref()) {
        None => (
            hero_unavailable(Unit::Percent, Reason::NoSensor),
            Vec::new(),
        ),
        Some(Err(reason)) => (hero_unavailable(Unit::Percent, *reason), Vec::new()),
        Some(Ok(reading)) => {
            let busiest = reading
                .gpus
                .iter()
                .filter_map(|gpu| finite(gpu.usage_pct).map(|usage| (usage, gpu.slot)))
                .max_by(|a, b| a.0.total_cmp(&b.0));
            let hero = match busiest {
                Some((usage, slot)) => {
                    busiest_slot = Some(slot);
                    indicator_hero(
                        settings,
                        "gpu",
                        Unit::Percent,
                        usage,
                        format::format_percent(usage, 0, locale),
                    )
                }
                None if reading.gpus.is_empty() => {
                    hero_unavailable(Unit::Percent, Reason::NoHardware)
                }
                None => hero_unavailable(Unit::Percent, Reason::DriverMissingField),
            };
            let gpus = reading
                .gpus
                .iter()
                .map(|gpu| gpu_entry(gpu, locale))
                .collect();
            (hero, gpus)
        }
    };

    let mut numbers = Vec::new();
    let mut fps_reason = None;
    if settings.fps.enabled {
        match sample.and_then(|sample| sample.fps.as_ref()) {
            Some(Ok(frames)) => {
                if frames.fps.is_finite() {
                    numbers.push(text_entry("fps", format::format_fps(frames.fps, locale)));
                }
            }
            Some(Err(reason)) => fps_reason = Some(reason.code()),
            None => {}
        }
    }

    let processes = top_processes(sample, process_list(core), |process| {
        process.gpu_pct.map(f64::from)
    })
    .into_iter()
    .map(|(share, process)| {
        let mut entry = process_entry(&process.name, share, || {
            format::format_percent(share as f32, 1, locale)
        });
        if let Some(slot) = process.gpu_slot {
            entry["gpu_slot"] = json!(slot);
        }
        entry
    })
    .collect();

    let mut panel = envelope(Module::Gpu, hero, Vec::new(), numbers, processes);
    panel["busiest_slot"] = json!(busiest_slot);
    panel["gpus"] = json!(gpus);
    if let Some(code) = fps_reason {
        panel["fps_reason"] = json!(code);
    }
    panel
}

/// One GPU of the GPU panel. A field the driver does not report is absent, and `fields` lists the
/// fields that are present.
fn gpu_entry(gpu: &GpuInfo, locale: &Locale) -> Value {
    let kind = match gpu.kind {
        GpuKind::Integrated => "integrated",
        GpuKind::Discrete => "discrete",
    };
    let mut entry = json!({ "slot": gpu.slot, "name": gpu.name, "kind": kind });
    let mut fields = Vec::new();
    if let Some(usage) = finite(gpu.usage_pct) {
        entry["usage"] = json!(round1(f64::from(usage)));
        entry["usage_text"] = json!(format::format_percent(usage, 0, locale));
        fields.push("usage");
    }
    if gpu.vram_used_bytes.is_some() || gpu.vram_total_bytes.is_some() {
        fields.push("vram");
    }
    if let Some(used) = gpu.vram_used_bytes {
        entry["vram_used_text"] = json!(format::format_bytes(used, locale));
    }
    if let Some(total) = gpu.vram_total_bytes {
        entry["vram_total_text"] = json!(format::format_bytes(total, locale));
    }
    if let Some(celsius) = finite(gpu.temperature_c) {
        entry["temperature_text"] = json!(format::format_celsius(celsius, locale));
        fields.push("temperature");
    }
    if let Some(mhz) = finite(gpu.clock_mhz) {
        entry["clock_text"] = json!(format::format_frequency_hz(f64::from(mhz) * 1e6, locale));
        fields.push("clock");
    }
    if let Some(watts) = finite(gpu.power_w) {
        entry["power_text"] = json!(format::format_watts(watts, locale));
        fields.push("power");
    }
    if let Some(rpm) = finite(gpu.fan_rpm) {
        entry["fan_text"] = json!(format::format_rpm(rpm, locale));
        fields.push("fan");
    }
    entry["fields"] = json!(fields);
    entry
}

/// The memory panel: used percentage as the hero; the app, cached and free memory; commit and swap
/// only where the platform reports them; the installed hardware (`hardware`) and the processes by memory.
fn memory_panel(core: &Core) -> Value {
    let settings = core.current_settings();
    let locale = core.current_locale();
    let sample = core.last_sample();
    let (hero, numbers) = match sample.and_then(|sample| sample.memory.as_ref()) {
        None => (
            hero_unavailable(Unit::Percent, Reason::NoSensor),
            Vec::new(),
        ),
        Some(Err(reason)) => (hero_unavailable(Unit::Percent, *reason), Vec::new()),
        Some(Ok(memory)) => {
            let hero = match core.last_series_value(SERIES_MEM_USED) {
                Some(used) => indicator_hero(
                    settings,
                    "mem",
                    Unit::Percent,
                    used,
                    format::format_percent(used, 0, locale),
                ),
                None => hero_unavailable(Unit::Percent, Reason::DriverMissingField),
            };
            let mut numbers = vec![
                text_entry("app", format::format_bytes(memory.used_bytes, locale)),
                text_entry("cached", format::format_bytes(memory.cached_bytes, locale)),
                text_entry("free", format::format_bytes(memory.available_bytes, locale)),
            ];
            if memory.commit_limit_bytes > 0 {
                let text = format!(
                    "{} / {}",
                    format::format_bytes(memory.commit_used_bytes, locale),
                    format::format_bytes(memory.commit_limit_bytes, locale)
                );
                numbers.push(text_entry("commit", text));
            }
            if memory.swap_total_bytes > 0 {
                let text = format!(
                    "{} / {}",
                    format::format_bytes(memory.swap_used_bytes, locale),
                    format::format_bytes(memory.swap_total_bytes, locale)
                );
                numbers.push(text_entry("swap", text));
            }
            // The memory temperature is requested only while this panel is open. No sensor, or a value that is
            // not a number, leaves the number out.
            if let Some(Ok(celsius)) = sample.and_then(|sample| sample.memory_temp_c.as_ref()) {
                if celsius.is_finite() {
                    numbers.push(text_entry(
                        "temperature",
                        format::format_celsius(*celsius, locale),
                    ));
                }
            }
            (hero, numbers)
        }
    };
    let mut numbers = numbers;
    // The memory pressure, where the platform reads it (macOS), with its state; left out otherwise.
    if let Some(Ok(pressure)) = sample.and_then(|sample| sample.memory_pressure.as_ref()) {
        numbers.push(pressure_entry(pressure, locale));
    }
    let processes = top_processes(sample, process_list(core), |process| {
        Some(process.memory_bytes as f64)
    })
    .into_iter()
    .map(|(bytes, process)| {
        process_entry(&process.name, bytes, || {
            format::format_bytes(process.memory_bytes, locale)
        })
    })
    .collect();
    let mut panel = envelope(Module::Mem, hero, Vec::new(), numbers, processes);
    // The physical total of the memory reading of this tick, as a number; left out while unavailable.
    if let Some(Ok(memory)) = sample.and_then(|sample| sample.memory.as_ref()) {
        if memory.total_bytes > 0 {
            panel["total_bytes"] = json!(memory.total_bytes);
        }
    }
    memory_hardware_fields(
        &mut panel,
        sample.and_then(|sample| sample.memory_info.as_ref()),
    );
    panel
}

/// The `pressure` entry of the Memory panel: the percent text (empty when the platform gives the level only) and
/// the state code of the level (0 normal, 1 warning, 2 critical, as the hero states). A level above 2 is shown
/// as critical, and a percent above 100 as 100.
fn pressure_entry(pressure: &MemoryPressure, locale: &Locale) -> Value {
    let state = match pressure.level {
        0 => State::Normal,
        1 => State::Warning,
        _ => State::Critical,
    };
    let text = pressure.percent.map_or_else(String::new, |percent| {
        format::format_percent(f32::from(percent.min(100)), 0, locale)
    });
    json!({ "key": "pressure", "text": text, "state": state.code() })
}

/// Adds the installed-memory fields of the Memory panel. `hardware` holds the module count, and the size,
/// the type and the configured speed when they are known. When the hardware cannot be read, `hardware_reason`
/// holds the reason code instead. Nothing is added before a reading exists with the panel open.
fn memory_hardware_fields(panel: &mut Value, reading: Option<&Sampled<MemoryInfo>>) {
    match reading {
        None => {}
        Some(Err(reason)) => {
            panel["hardware_reason"] = json!(reason.code());
        }
        Some(Ok(info)) => {
            let mut hardware = serde_json::Map::new();
            hardware.insert("modules".to_owned(), json!(info.module_count));
            if info.installed_bytes > 0 {
                hardware.insert("installed_bytes".to_owned(), json!(info.installed_bytes));
            }
            if let Some(kind) = info.kind {
                hardware.insert("type".to_owned(), json!(memory_kind_code(kind)));
            }
            if let Some(mts) = info.speed_mts {
                hardware.insert("speed_mts".to_owned(), json!(mts));
            }
            panel["hardware"] = Value::Object(hardware);
        }
    }
}

/// The code of a memory kind: the name of the module type, which the shell shows as it is.
fn memory_kind_code(kind: MemoryKind) -> &'static str {
    match kind {
        MemoryKind::Ddr2 => "DDR2",
        MemoryKind::Ddr3 => "DDR3",
        MemoryKind::Ddr4 => "DDR4",
        MemoryKind::Ddr5 => "DDR5",
        MemoryKind::Lpddr2 => "LPDDR2",
        MemoryKind::Lpddr3 => "LPDDR3",
        MemoryKind::Lpddr4 => "LPDDR4",
        MemoryKind::Lpddr5 => "LPDDR5",
    }
}

/// The disk panel: the occupied percentage of the first monitored disk as the hero, its free space,
/// its read and write rates, the processes by I/O, and every monitored disk in `disks`.
fn disk_panel(core: &Core) -> Value {
    let settings = core.current_settings();
    let locale = core.current_locale();
    let sample = core.last_sample();
    let volumes: &[VolumeInfo] = match core.panel_state() {
        Some(state) => state.volumes(),
        None => &[],
    };
    let (hero, subtitle, numbers) = match (
        sample.and_then(|sample| sample.disk.as_ref()),
        settings.disks.first(),
    ) {
        (Some(Err(reason)), _) => (
            hero_unavailable(Unit::Percent, *reason),
            Vec::new(),
            Vec::new(),
        ),
        (Some(Ok(_)), Some(first)) => match volume_of(volumes, &first.id) {
            Some(volume) if volume.connected => disk_figures(core, first.slot, volume),
            _ => (
                hero_unavailable(Unit::Percent, Reason::DiskDisconnected),
                Vec::new(),
                Vec::new(),
            ),
        },
        _ => (
            hero_unavailable(Unit::Percent, Reason::NoSensor),
            Vec::new(),
            Vec::new(),
        ),
    };

    // The listed disks and their free space come from the same reading, so they are sent together.
    let listed = sample
        .and_then(|sample| sample.disk.as_ref())
        .is_some_and(|disk| disk.is_ok());
    let disks: Vec<Value> = if listed {
        settings
            .disks
            .iter()
            .map(|setting| disk_entry(core, setting, volumes))
            .collect()
    } else {
        Vec::new()
    };
    let free_space = if listed {
        listed_free_space(settings, volumes)
    } else {
        None
    };
    let processes = top_processes(sample, process_list(core), |process| {
        Some(process.io_bytes_per_s)
    })
    .into_iter()
    .map(|(rate, process)| process_entry(&process.name, rate, || format::format_rate(rate, locale)))
    .collect();
    let mut panel = envelope(Module::Disk, hero, subtitle, numbers, processes);
    panel["disks"] = json!(disks);
    if let Some((total, partial)) = free_space {
        panel["free_total_bytes"] = json!(total);
        if partial {
            panel["free_total_partial"] = json!(true);
        }
    }
    panel
}

/// The free space of the listed disks: the sum over the disks whose volume is connected and reports
/// its free space, and whether a listed disk is left out of that sum. `None` when no listed disk has
/// a known free space.
fn listed_free_space(settings: &Settings, volumes: &[VolumeInfo]) -> Option<(u64, bool)> {
    let mut total: Option<u64> = None;
    let mut partial = false;
    for setting in &settings.disks {
        let free = volume_of(volumes, &setting.id)
            .filter(|volume| volume.connected)
            .and_then(|volume| volume.free_bytes);
        match free {
            Some(free) => total = Some(total.unwrap_or(0).saturating_add(free)),
            None => partial = true,
        }
    }
    total.map(|total| (total, partial))
}

/// The hero, subtitle and numbers of one connected volume.
fn disk_figures(core: &Core, slot: u8, volume: &VolumeInfo) -> (Value, Vec<Value>, Vec<Value>) {
    let settings = core.current_settings();
    let locale = core.current_locale();
    let indicator = format!("disk:{slot}");
    let hero = match core.last_series_value(&catalog::series_disk(&volume.id, "used")) {
        Some(used) => indicator_hero(
            settings,
            &indicator,
            Unit::Percent,
            used,
            format::format_percent(used, 0, locale),
        ),
        None => hero_unavailable(Unit::Percent, Reason::DriverMissingField),
    };
    let mut subtitle = Vec::new();
    if let Some(free) = volume.free_bytes {
        subtitle.push(text_entry("free", format::format_bytes(free, locale)));
    }
    let mut numbers = Vec::new();
    if let Some(read) = core.last_series_value(&catalog::series_disk(&volume.id, "read")) {
        numbers.push(text_entry(
            "read",
            format::format_rate(f64::from(read), locale),
        ));
    }
    if let Some(write) = core.last_series_value(&catalog::series_disk(&volume.id, "write")) {
        numbers.push(text_entry(
            "write",
            format::format_rate(f64::from(write), locale),
        ));
    }
    if let Some(text) = disk_temperature_text(core, volume) {
        numbers.push(text_entry("temperature", text));
    }
    (hero, subtitle, numbers)
}

/// The temperature of the internal disk as text, for the volume that is the system volume. An external volume,
/// a reading that is missing or a value that is not a number gives `None`, so no row shows zero for lack of one.
fn disk_temperature_text(core: &Core, volume: &VolumeInfo) -> Option<String> {
    if !volume.system {
        return None;
    }
    match core.last_sample()?.disk_temp_c.as_ref()? {
        Ok(celsius) if celsius.is_finite() => {
            Some(format::format_celsius(*celsius, core.current_locale()))
        }
        _ => None,
    }
}

/// The temperature text of a connected volume of the `disks` list. The reading of its own physical disk in
/// `disk_temps` is used when the list has an entry for that disk. A disk without an entry keeps the rule of the system
/// volume (`disk_temperature_text`), so only the system volume can show its sensor value. An entry that is not a number
/// gives no text.
fn disk_temp_text_of(core: &Core, volume: &VolumeInfo) -> Option<String> {
    let listed = volume.physical_disk.and_then(|disk| {
        core.last_sample()?
            .disk_temps
            .iter()
            .find(|temp| temp.physical_disk == disk)
    });
    let Some(temp) = listed else {
        return disk_temperature_text(core, volume);
    };
    temp.celsius
        .is_finite()
        .then(|| format::format_celsius(temp.celsius, core.current_locale()))
}

/// One monitored disk of the `disks` list. A disk whose volume is missing or disconnected is
/// unavailable, and keeps its id and label so that it comes back with its settings.
///
/// `volume_id` is the id that the history series of the disk use (`disk.<volume_id>.<field>`). The
/// system disk has the empty id in settings, so the shell cannot build the key from `id`; the core
/// sends the id of the volume it found. It is left out when no volume matches the setting.
fn disk_entry(core: &Core, setting: &DiskSetting, volumes: &[VolumeInfo]) -> Value {
    let settings = core.current_settings();
    let locale = core.current_locale();
    let mut entry = json!({ "id": setting.id, "label": setting.label });
    let found = volume_of(volumes, &setting.id);
    if let Some(volume) = found {
        entry["volume_id"] = json!(volume.id);
    }
    match found.filter(|volume| volume.connected) {
        None => {
            entry["used_pct"] = json!(null);
            entry["state"] = json!(State::Unavailable.code());
            entry["reason"] = json!(Reason::DiskDisconnected.code());
        }
        Some(volume) => {
            let indicator = format!("disk:{}", setting.slot);
            match core.last_series_value(&catalog::series_disk(&volume.id, "used")) {
                Some(used) => {
                    entry["used_pct"] = json!(round1(f64::from(used)));
                    entry["state"] = json!(state_of(settings, &indicator, used).code());
                }
                None => {
                    entry["used_pct"] = json!(null);
                    entry["state"] = json!(State::Unavailable.code());
                    entry["reason"] = json!(Reason::DriverMissingField.code());
                }
            }
            if let Some(free) = volume.free_bytes {
                entry["free_text"] = json!(format::format_bytes(free, locale));
            }
            if let Some(health) = disk_health_of(core, volume) {
                entry["health"] = json!(match health.status {
                    DiskHealthStatus::Verified => HEALTH_VERIFIED,
                    DiskHealthStatus::Failing => HEALTH_FAILING,
                });
                if let Some(used) = health.pct_used {
                    entry["health_pct_used"] = json!(used);
                }
            }
            let read = core.last_series_value(&catalog::series_disk(&volume.id, "read"));
            if let Some(read) = read {
                entry["read_text"] = json!(format::format_rate(f64::from(read), locale));
            }
            let write = core.last_series_value(&catalog::series_disk(&volume.id, "write"));
            if let Some(write) = write {
                entry["write_text"] = json!(format::format_rate(f64::from(write), locale));
            }
            if let Some(text) = disk_temp_text_of(core, volume) {
                entry["temp_text"] = json!(text);
            }
        }
    }
    entry
}

/// The health code of a disk that reports it as verified.
const HEALTH_VERIFIED: u8 = 1;
/// The health code of a disk that reports it as failing. Code 0 (unknown) is never sent: the member is left out.
const HEALTH_FAILING: u8 = 2;

/// The health that the last tick read for the physical disk of `volume`. `None` when the source was not
/// requested or could not be read, when the volume has no known physical disk, or when that disk reports none.
fn disk_health_of(core: &Core, volume: &VolumeInfo) -> Option<DiskHealth> {
    let disk = volume.physical_disk?;
    core.last_sample()?
        .disk_health
        .as_ref()?
        .as_ref()
        .ok()?
        .iter()
        .find(|health| health.physical_disk == disk)
        .copied()
}

/// The volume of a disk setting: the system volume for the empty id, otherwise the one with that id.
fn volume_of<'v>(volumes: &'v [VolumeInfo], id: &str) -> Option<&'v VolumeInfo> {
    if id.is_empty() {
        volumes.iter().find(|volume| volume.system)
    } else {
        volumes.iter().find(|volume| volume.id == id)
    }
}

/// The network panel: the download rate as the hero, the connection kind and the connected flag,
/// the rates, the day totals and latency when enabled. Its process list (ADR 0009) is the processes that use the
/// network. Without elevation the source reports `NeedsElevation`: the `processes` key is then left out and
/// `processes_reason` carries the code, so the shell hides that card. The `link` key describes the link of
/// the active interface (see [`network_link_field`]) and is left out while the panel has no usable reading. The
/// `wifi_temp` number is the Wi-Fi module temperature (see [`network_wifi_temp_entry`]). The rates follow the network
/// unit (see [`network_unit`]); the day volumes stay in bytes.
fn network_panel(core: &Core) -> Value {
    let settings = core.current_settings();
    let locale = core.current_locale();
    let sample = core.last_sample();
    let unit = network_unit(settings);
    let (hero, subtitle, numbers) = match sample.and_then(|sample| sample.network.as_ref()) {
        None => (
            hero_unavailable(Unit::BytesPerS, Reason::NoSensor),
            Vec::new(),
            Vec::new(),
        ),
        Some(Err(reason)) => (
            hero_unavailable(Unit::BytesPerS, *reason),
            Vec::new(),
            Vec::new(),
        ),
        Some(Ok(network)) => {
            let down_rate = core.last_series_value(SERIES_NET_RX);
            let up_rate = core.last_series_value(SERIES_NET_TX);
            let down = down_rate.unwrap_or(0.0);
            let up = up_rate.unwrap_or(0.0);
            let hero = indicator_hero(
                settings,
                "net.down",
                Unit::BytesPerS,
                down,
                network_rate_text(f64::from(down), unit, locale),
            );
            let subtitle = vec![
                code_entry("connection", connection_code(network.connection)),
                json!({ "key": "connected", "value": network.connected }),
            ];
            let mut numbers = vec![
                text_entry("down", network_rate_text(f64::from(down), unit, locale)),
                text_entry("up", network_rate_text(f64::from(up), unit, locale)),
            ];
            // The sum of the two rates. The hero above stays the download rate; the macOS shell shows this total in its
            // place. Added after the rates, and left out when neither rate is known.
            if let Some(total) = network_total(down_rate.map(f64::from), up_rate.map(f64::from)) {
                numbers.push(text_entry("total", network_rate_text(total, unit, locale)));
            }
            if let Some(today) = core.day_totals() {
                numbers.push(text_entry(
                    "today_down",
                    format::format_bytes(today.rx_bytes, locale),
                ));
                numbers.push(text_entry(
                    "today_up",
                    format::format_bytes(today.tx_bytes, locale),
                ));
            }
            if settings.latency.enabled {
                numbers.push(text_entry("latency", latency_text(sample, locale)));
            }
            // Last, so the numbers before it keep their keys and order.
            if let Some(entry) = network_wifi_temp_entry(sample, locale) {
                numbers.push(entry);
            }
            (hero, subtitle, numbers)
        }
    };
    let processes = net_process_entries(sample, process_list(core), unit, locale);
    let mut panel = envelope(Module::Net, hero, subtitle, numbers, processes);
    if let Some(Err(reason)) = sample.and_then(|sample| sample.net_processes.as_ref()) {
        // The list is not shown: the key is left out and the reason tells the shell why.
        if let Some(object) = panel.as_object_mut() {
            object.remove("processes");
        }
        panel["processes_reason"] = json!(reason.code());
    }
    network_link_field(
        &mut panel,
        sample.and_then(|sample| sample.net_link.as_ref()),
        locale,
    );
    panel
}

/// The `wifi_temp` number of the Network panel: the Wi-Fi module temperature as a Celsius text, the same text as a
/// zone. It is left out unless the reading passes [`wifi_temp_in_range`], and also when the link is known not to be
/// Wi-Fi: an Ethernet link, or no link at all (`NetLink::None`). An unreadable link does not give the type, so the
/// number is sent whenever the reading exists, and the shell decides from the connection it shows.
fn network_wifi_temp_entry(sample: Option<&Sample>, locale: &Locale) -> Option<Value> {
    if matches!(
        sample.and_then(|sample| sample.net_link.as_ref()),
        Some(Ok(NetLink::Ethernet { .. } | NetLink::None))
    ) {
        return None;
    }
    match sample.and_then(|sample| sample.wifi_temp_c.as_ref()) {
        Some(Ok(celsius)) if wifi_temp_in_range(*celsius) => Some(text_entry(
            "wifi_temp",
            format::format_celsius(*celsius, locale),
        )),
        _ => None,
    }
}

/// The sum of the download and the upload rates, for the `total` entry of the Network panel. A rate that is missing
/// or not finite counts as zero when the other rate is finite, and there is no total when neither rate is.
pub fn network_total(down: Option<f64>, up: Option<f64>) -> Option<f64> {
    let down = down.filter(|rate| rate.is_finite());
    let up = up.filter(|rate| rate.is_finite());
    match (down, up) {
        (None, None) => None,
        (down, up) => Some(down.unwrap_or(0.0) + up.unwrap_or(0.0)),
    }
}

/// Adds the `link` field of the Network panel: the link of the active interface. An Ethernet link gives its
/// `kind` and, when the speed is known and above zero, `speed_text`, the speed in `format_link_speed`. A Wi-Fi
/// link gives its `kind` and each of `standard`, `band` and `channel` that is known: the standard and the band
/// as codes, the channel as a number. Nothing is added for an unknown link (`NetLink::None`), an unreadable one,
/// or while no reading exists.
fn network_link_field(panel: &mut Value, reading: Option<&Sampled<NetLink>>, locale: &Locale) {
    let Some(Ok(link)) = reading else {
        return;
    };
    let field = match *link {
        NetLink::Ethernet { speed_bps } => {
            let mut field = json!({ "kind": "ethernet" });
            if let Some(bps) = speed_bps.filter(|bps| *bps > 0) {
                field["speed_text"] = json!(format::format_link_speed(bps, locale));
            }
            field
        }
        NetLink::Wifi {
            standard,
            band,
            channel,
        } => {
            let mut field = json!({ "kind": "wifi" });
            if let Some(standard) = standard {
                field["standard"] = json!(wifi_standard_code(standard));
            }
            if let Some(band) = band {
                field["band"] = json!(wifi_band_code(band));
            }
            if let Some(channel) = channel {
                field["channel"] = json!(channel);
            }
            field
        }
        NetLink::None => return,
    };
    panel["link"] = field;
}

/// The code of a Wi-Fi standard, which the shell maps to a name.
fn wifi_standard_code(standard: WifiStandard) -> &'static str {
    match standard {
        WifiStandard::Legacy => "legacy",
        WifiStandard::Wifi4 => "wifi4",
        WifiStandard::Wifi5 => "wifi5",
        WifiStandard::Wifi6 => "wifi6",
        WifiStandard::Wifi6E => "wifi6e",
        WifiStandard::Wifi7 => "wifi7",
    }
}

/// The code of a Wi-Fi band in GHz: `2.4`, `5` or `6`.
fn wifi_band_code(band: WifiBand) -> &'static str {
    match band {
        WifiBand::Ghz2_4 => "2.4",
        WifiBand::Ghz5 => "5",
        WifiBand::Ghz6 => "6",
    }
}

/// The unit of the network rates in the Network panel: the unit of the visible `net.down` indicator, or of the visible
/// `net.up` when `net.down` is hidden. With neither visible it is the unit of `net.down` as stored.
fn network_unit(settings: &Settings) -> NetUnit {
    let visible = |id: &str| {
        settings
            .indicators
            .iter()
            .any(|item| item.visible && item.id == id)
    };
    let indicator = if !visible("net.down") && visible("net.up") {
        "net.up"
    } else {
        "net.down"
    };
    frame::net_unit_of(settings, indicator)
}

/// The text of a network rate in the Network panel. In bit/s with decimal units when `unit` is `Bit`, and the binary
/// byte rate otherwise, as before the unit setting.
fn network_rate_text(bytes_per_s: f64, unit: NetUnit, locale: &Locale) -> String {
    match unit {
        NetUnit::Bit => format::format_rate_bits(bytes_per_s, locale),
        NetUnit::Auto | NetUnit::Kib | NetUnit::Mib => format::format_rate(bytes_per_s, locale),
    }
}

/// The entries of the per-process network list: the rows with traffic, most first, at most `list.limit`. An
/// entry has its name, its total and the text of the total, and the texts of the download and the upload, all in
/// the network unit. The list is empty for a gap (no earlier reading), an unavailable reading and a tick without
/// the reading.
fn net_process_entries(
    sample: Option<&Sample>,
    list: ProcessList,
    unit: NetUnit,
    locale: &Locale,
) -> Vec<Value> {
    let Some(Ok(rows)) = sample.and_then(|sample| sample.net_processes.as_ref()) else {
        return Vec::new();
    };
    let mut ranked: Vec<&NetProcessRow> = rows
        .iter()
        .filter(|row| {
            let total = row.total_bytes_per_s();
            total.is_finite() && total > 0.0
        })
        .collect();
    ranked.sort_by(|a, b| net_process_order(a, b));
    ranked
        .into_iter()
        .take(list.limit)
        .map(|row| {
            let total = row.total_bytes_per_s();
            let mut entry =
                process_entry(&row.name, total, || network_rate_text(total, unit, locale));
            entry["down_text"] = json!(network_rate_text(row.down_bytes_per_s, unit, locale));
            entry["up_text"] = json!(network_rate_text(row.up_bytes_per_s, unit, locale));
            entry
        })
        .collect()
}

/// The latency text: milliseconds, or the em dash while no reading exists.
fn latency_text(sample: Option<&Sample>, locale: &Locale) -> String {
    match sample.and_then(|sample| sample.latency.as_ref()) {
        Some(Ok(latency)) if latency.ms.is_finite() => format::format_millis(latency.ms, locale),
        _ => UNAVAILABLE_TEXT.to_owned(),
    }
}

/// The code of a connection kind, which the shell maps to a word.
fn connection_code(kind: ConnectionKind) -> &'static str {
    match kind {
        ConnectionKind::Unknown => "unknown",
        ConnectionKind::Ethernet => "ethernet",
        ConnectionKind::Wifi => "wifi",
        ConnectionKind::Cellular => "cellular",
        ConnectionKind::Other => "other",
    }
}

/// The raw name of the Wi-Fi module temperature, the SMC key `TW0P`. The core passes it as a code, and the shell maps it
/// to a name.
const WIFI_TEMP_NAME: &str = "TW0P";

/// The Wi-Fi module temperature is shown only above this many degrees Celsius ...
const WIFI_TEMP_ABOVE_C: f32 = 0.0;

/// ... and only below this many degrees Celsius.
const WIFI_TEMP_BELOW_C: f32 = 150.0;

/// True when the Wi-Fi module temperature is a number above zero and below 150 degrees Celsius. The Temperature panel's
/// zone and the Network panel's `wifi_temp` number use this one rule.
fn wifi_temp_in_range(celsius: f32) -> bool {
    celsius.is_finite() && celsius > WIFI_TEMP_ABOVE_C && celsius < WIFI_TEMP_BELOW_C
}

/// True when the per-zone lists of a thermal reading agree with its zones: the kinds and the names are either absent
/// or as many as the zones. A reading that breaks this rule is not shown.
fn thermal_lists_agree(thermal: &ThermalReading) -> bool {
    let count = thermal.zones.len();
    (thermal.zone_kinds.is_empty() || thermal.zone_kinds.len() == count)
        && (thermal.zone_names.is_empty() || thermal.zone_names.len() == count)
}

/// The code of a zone kind, which the shell maps to a word.
fn zone_kind_code(kind: ZoneKind) -> &'static str {
    match kind {
        ZoneKind::Cpu => "cpu",
        ZoneKind::CpuDie => "cpu_die",
        ZoneKind::Board => "board",
        ZoneKind::Memory => "memory",
        ZoneKind::Acpi => "acpi",
        ZoneKind::Other => "other",
    }
}

/// One reading of a kind of sensor before its row is numbered: the value, the name the platform gave the sensor when
/// it gave one, and the code of its kind when the row has one (the zones have one, the fans have none).
struct SensorReading {
    value: f32,
    label: Option<String>,
    kind: Option<&'static str>,
}

/// The rows of one kind of sensor, numbered `<prefix>_<n>`. The readings are ordered largest first, the zones from the
/// hottest and the fans from the fastest, and numbered after the sort, so `zone_0` is the hottest. The sort is stable,
/// so equal readings keep the order they were given in. The label of each reading travels with it.
fn sensor_entries(
    prefix: &str,
    mut readings: Vec<SensorReading>,
    text: impl Fn(f32) -> String,
) -> Vec<Value> {
    readings.sort_by(|a, b| b.value.total_cmp(&a.value));
    readings
        .into_iter()
        .enumerate()
        .map(|(index, reading)| {
            let mut entry = text_entry(&format!("{prefix}_{index}"), text(reading.value));
            if let Some(label) = reading.label {
                entry["label"] = Value::String(label);
            }
            if let Some(kind) = reading.kind {
                entry["kind"] = json!(kind);
            }
            entry
        })
        .collect()
}

/// The reason of a temperature hero that cannot be read. `NoSensor` becomes `NeedsElevation` when the probe reports
/// that the processor temperature needs an elevated process (ADR 0010). Every other reason stays as it is.
fn temperature_reason(core: &Core, reason: Reason) -> Reason {
    let needs_elevation = core
        .last_probe()
        .is_some_and(|probe| probe.sensors.cpu_temperature == Some(SensorStatus::NeedsElevation));
    if reason == Reason::NoSensor && needs_elevation {
        Reason::NeedsElevation
    } else {
        reason
    }
}

/// The temperature panel: the processor temperature as the hero when the platform gives one, else the hottest zone; one
/// number per zone (`zone_<n>`, with its `kind`), the Wi-Fi module temperature
/// as one more zone (labelled `TW0P`), one per fan (`fan_<n>`) and the power numbers (`power_<n>`, `power_total` and
/// `power_system`, after the fans). The zones are listed hottest first (the Wi-Fi zone sorted with them) and the fans
/// fastest first, on macOS and on Windows alike. It has no processes.
fn temperature_panel(core: &Core) -> Value {
    let settings = core.current_settings();
    let locale = core.current_locale();
    let sample = core.last_sample();
    let (hero, mut zones) = match sample.and_then(|sample| sample.thermal.as_ref()) {
        None => (
            hero_unavailable(Unit::Celsius, temperature_reason(core, Reason::NoSensor)),
            Vec::new(),
        ),
        Some(Err(reason)) => (
            hero_unavailable(Unit::Celsius, temperature_reason(core, *reason)),
            Vec::new(),
        ),
        // A reading whose per-zone lists do not match the zones is not shown: it counts as unavailable.
        Some(Ok(thermal)) if !thermal_lists_agree(thermal) => (
            hero_unavailable(Unit::Celsius, temperature_reason(core, Reason::NoSensor)),
            Vec::new(),
        ),
        Some(Ok(thermal)) => {
            // The hero is the processor temperature when the platform gives one, else the hottest zone.
            let temperature = thermal.cpu_c.unwrap_or(thermal.hottest_c);
            let hero = if temperature.is_finite() {
                indicator_hero(
                    settings,
                    "tmp",
                    Unit::Celsius,
                    temperature,
                    format::format_celsius(temperature, locale),
                )
            } else {
                hero_unavailable(Unit::Celsius, Reason::DriverMissingField)
            };
            // The processor zones with the sensor's own name, as a code, when the platform gave one for the index.
            let zones: Vec<SensorReading> = thermal
                .zones
                .iter()
                .enumerate()
                .filter(|(_, zone)| zone.is_finite())
                .map(|(position, zone)| SensorReading {
                    value: *zone,
                    // A name that is empty or only whitespace gives no label, so the entry has no `label` key.
                    label: thermal
                        .zone_names
                        .get(position)
                        .filter(|name| !name.trim().is_empty())
                        .cloned(),
                    // The kind of the zone. Without zone kinds every zone is `other`.
                    kind: Some(zone_kind_code(
                        thermal
                            .zone_kinds
                            .get(position)
                            .copied()
                            .unwrap_or(ZoneKind::Other),
                    )),
                })
                .collect();
            (hero, zones)
        }
    };
    // The Wi-Fi module temperature is read on its own, so it is listed even when the processor zones cannot be read.
    // It is one more zone after the processor zones, and it is left out unless it is a number above zero and below
    // 150 degrees Celsius: an absent key, a value that is not a number or an out-of-range value gives no row.
    if let Some(Ok(celsius)) = sample.and_then(|sample| sample.wifi_temp_c.as_ref()) {
        if wifi_temp_in_range(*celsius) {
            zones.push(SensorReading {
                value: *celsius,
                label: Some(WIFI_TEMP_NAME.to_owned()),
                // The Wi-Fi module is neither a processor, a board nor a memory sensor, so it is `other`.
                kind: Some("other"),
            });
        }
    }
    let mut numbers = sensor_entries("zone", zones, |celsius| {
        format::format_celsius(celsius, locale)
    });
    // The fans are independent of the zones: a machine whose temperatures cannot be read can still show them. A
    // machine without fans, or whose SMC cannot be read, adds nothing, and a value that is not a number is
    // left out, so no fan is ever shown as zero for lack of a reading.
    if let Some(Ok(fans)) = sample.and_then(|sample| sample.fans.as_ref()) {
        let readings: Vec<SensorReading> = fans
            .iter()
            .filter(|fan| fan.rpm.is_finite())
            .map(|fan| SensorReading {
                value: fan.rpm,
                label: fan.name.clone(),
                kind: None,
            })
            .collect();
        numbers.extend(sensor_entries("fan", readings, |rpm| {
            format::format_rpm(rpm, locale)
        }));
    }
    // The power of the components and of the system, after the fans. Each part is independent: a machine whose
    // processor power cannot be read still shows the components and the system power that it can.
    if let Some(Ok(energy)) = sample.and_then(|sample| sample.energy.as_ref()) {
        numbers.extend(power_entries(energy, locale));
    }
    envelope(Module::Tmp, hero, Vec::new(), numbers, Vec::new())
}

/// The component of the processor in an energy reading on macOS.
const PROCESSOR_COMPONENT: &str = "CPU Energy";
/// The Windows component of the processor package, which is the processor power.
const WINDOWS_PACKAGE: &str = "cpu:package";
/// The Windows component of the DRAM power.
const WINDOWS_DRAM: &str = "cpu:dram";
/// The prefix of the Windows processor component ids (`cpu:package`, `cpu:cores` and `cpu:dram`).
const WINDOWS_CPU_PREFIX: &str = "cpu:";
/// The prefix of the Windows GPU component ids (`gpu:<n>`).
const WINDOWS_GPU_PREFIX: &str = "gpu:";

/// The processor power in watts: the `CPU Energy` component on macOS or the `cpu:package` component on Windows,
/// when it is a number.
fn processor_watts(energy: &EnergyReading) -> Option<f32> {
    energy
        .components
        .iter()
        .find(|component| {
            component.name == PROCESSOR_COMPONENT || component.name == WINDOWS_PACKAGE
        })
        .map(|component| component.watts)
        .filter(|watts| watts.is_finite())
}

/// True for a Windows component id: a processor (`cpu:`) or a GPU (`gpu:`) id.
fn is_windows_id(name: &str) -> bool {
    name.starts_with(WINDOWS_CPU_PREFIX) || name.starts_with(WINDOWS_GPU_PREFIX)
}

/// True for a component that adds to the Windows machine total: the package, the DRAM and each GPU. The cores are
/// inside the package, so they are not one of them.
fn is_total_part(name: &str) -> bool {
    name == WINDOWS_PACKAGE || name == WINDOWS_DRAM || name.starts_with(WINDOWS_GPU_PREFIX)
}

/// One power number of the Temperature panel before its key is assigned: the system power, the total of the
/// components, or one component. `windows` marks the total of Windows, which is a sum of parts and carries `sum`.
enum PowerNumber<'a> {
    System(f32),
    Total { watts: f32, windows: bool },
    Component(&'a PowerComponent),
}

impl PowerNumber<'_> {
    /// The watts of the number, the value it is ordered by.
    fn watts(&self) -> f32 {
        match *self {
            Self::System(watts) | Self::Total { watts, .. } => watts,
            Self::Component(component) => component.watts,
        }
    }
}

/// The power numbers of the Temperature panel, all of them in one list ordered by value, largest first: the system
/// power, the total and the components. The components are numbered `power_<n>` after the sort, so `power_0` is the
/// one that uses the most power and each carries its own name as `label` (the shell maps it to a word). The system
/// power and the total keep their names, `power_system` and `power_total`, wherever they fall in the list.
///
/// The total is the machine's power and is sent only when it is a sum that the platform can give. On Windows (component
/// ids `cpu:` or `gpu:`) it is the sum of the package, the DRAM and the GPUs, and it needs two of those parts: the cores
/// are inside the package and are not added. On macOS it is the sum of every component, and it is sent only when the
/// processor is among them, because a sum that leaves out the processor is not the power of the machine. The system
/// power is the platform's own figure for the whole machine, and is sent when it is a positive number. On equal watts
/// the system power comes first, then the total, then the components in the sampler's order.
fn power_entries(energy: &EnergyReading, locale: &Locale) -> Vec<Value> {
    let components: Vec<&PowerComponent> = energy
        .components
        .iter()
        .filter(|component| component.watts.is_finite())
        .collect();
    let windows = components
        .iter()
        .any(|component| is_windows_id(&component.name));
    let total: Option<PowerNumber<'_>> = if windows {
        let parts: Vec<f64> = components
            .iter()
            .filter(|component| is_total_part(&component.name))
            .map(|component| f64::from(component.watts))
            .collect();
        (parts.len() >= 2).then(|| PowerNumber::Total {
            watts: parts.iter().sum::<f64>() as f32,
            windows: true,
        })
    } else {
        processor_watts(energy)
            .is_some()
            .then(|| PowerNumber::Total {
                watts: components
                    .iter()
                    .map(|component| f64::from(component.watts))
                    .sum::<f64>() as f32,
                windows: false,
            })
    };
    // The order that breaks ties. The sort below is stable, so equal watts keep it.
    let mut numbers: Vec<PowerNumber> = Vec::new();
    if let Some(system) = energy
        .system_w
        .filter(|watts| watts.is_finite() && *watts > 0.0)
    {
        numbers.push(PowerNumber::System(system));
    }
    numbers.extend(total);
    numbers.extend(components.into_iter().map(PowerNumber::Component));
    numbers.sort_by(|a, b| b.watts().total_cmp(&a.watts()));
    // The keys are assigned after the sort, so the components are numbered in their sorted order.
    let mut entries = Vec::with_capacity(numbers.len());
    let mut component_index = 0;
    for number in numbers {
        let entry = match number {
            PowerNumber::System(watts) => {
                text_entry("power_system", format::format_watts(watts, locale))
            }
            PowerNumber::Total { watts, windows } => {
                let mut entry = text_entry("power_total", format::format_watts(watts, locale));
                if windows {
                    entry["sum"] = json!(true);
                }
                entry
            }
            PowerNumber::Component(component) => {
                let mut entry = text_entry(
                    &format!("power_{component_index}"),
                    format::format_watts(component.watts, locale),
                );
                entry["label"] = Value::String(component.name.clone());
                component_index += 1;
                entry
            }
        };
        entries.push(entry);
    }
    entries
}

#[cfg(test)]
mod tests {
    use super::*;

    const SUPER: CoreClass = CoreClass::Super;
    const PERFORMANCE: CoreClass = CoreClass::Performance;
    const EFFICIENCY: CoreClass = CoreClass::Efficiency;

    fn logical(usage_percent: f32, class: CoreClass) -> CoreReading {
        CoreReading {
            usage_percent,
            class,
        }
    }

    #[test]
    fn class_mean_averages_only_the_processors_of_that_class() {
        let cores = [
            logical(10.0, PERFORMANCE),
            logical(90.0, EFFICIENCY),
            logical(30.0, PERFORMANCE),
        ];
        assert_eq!(class_mean(&cores, PERFORMANCE), Some(20.0));
        assert_eq!(class_mean(&cores, EFFICIENCY), Some(90.0));
    }

    #[test]
    fn class_mean_is_none_without_processors_of_the_class() {
        let cores = [logical(10.0, PERFORMANCE), logical(20.0, PERFORMANCE)];
        assert_eq!(class_mean(&cores, EFFICIENCY), None);
        assert_eq!(class_mean(&[], PERFORMANCE), None);
    }

    #[test]
    fn class_mean_skips_a_value_that_is_not_a_number() {
        let cores = [
            logical(10.0, PERFORMANCE),
            logical(f32::NAN, PERFORMANCE),
            logical(30.0, PERFORMANCE),
        ];
        assert_eq!(class_mean(&cores, PERFORMANCE), Some(20.0));
    }

    #[test]
    fn cpu_rings_skip_a_value_that_is_not_a_number() {
        let reading: Sampled<CoreReadings> = Ok(vec![
            logical(10.0, PERFORMANCE),
            logical(f32::NAN, PERFORMANCE),
            logical(30.0, EFFICIENCY),
        ]);
        let mut panel = json!({});
        cpu_ring_fields(&mut panel, Some(&reading));
        let rings = panel["cores"].as_array().expect("the rings are a list");
        assert_eq!(rings.len(), 2);
        assert!(rings.iter().all(|ring| ring["usage"].is_number()));
        assert_eq!(panel["core_groups"]["performance"], json!(10.0));
        assert_eq!(panel["core_groups"]["efficiency"], json!(30.0));
    }

    #[test]
    fn cpu_rings_name_the_super_class_and_group_all_three_classes() {
        let reading: Sampled<CoreReadings> = Ok(vec![
            logical(10.0, EFFICIENCY),
            logical(20.0, PERFORMANCE),
            logical(30.0, SUPER),
        ]);
        let mut panel = json!({});
        cpu_ring_fields(&mut panel, Some(&reading));
        assert_eq!(panel["cores"][2], json!({"usage": 30.0, "class": "super"}));
        assert_eq!(
            panel["core_groups"],
            json!({"super": 30.0, "performance": 20.0, "efficiency": 10.0})
        );
    }
}
