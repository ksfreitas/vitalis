//! Frame building: turns one sample into the `VtFrame` that the shells draw.
//!
//! [`Layout`] is the tray layout that `vt_layout` returns: one slot per visible indicator, in
//! settings order. [`FrameEngine`] computes one [`VtReading`] per slot from a [`Sample`]. It keeps
//! the counters that rates need, the five-sample column history of each slot and the previous
//! reading of each slot (for the `changed` flag). The `#[repr(C)]` structs are the C ABI of
//! contracts.md ("C ABI") and architecture Decision 6.

use crate::catalog::{
    self, gpu_label, series_disk, series_disk_id, series_fan, series_gpu, series_pwr,
    series_tmp_zone, IndicatorDef, Module, State, Unit, SERIES_CPU_CLASS_E, SERIES_CPU_CLASS_P,
    SERIES_CPU_FREQ, SERIES_CPU_FREQ_E, SERIES_CPU_FREQ_P, SERIES_CPU_SYSTEM, SERIES_CPU_USER,
    SERIES_GPU_FPS, SERIES_MEM_CACHED, SERIES_MEM_COMMIT, SERIES_MEM_FREE, SERIES_MEM_PRESSURE,
    SERIES_MEM_SWAP, SERIES_MEM_TEMP, SERIES_MEM_USED, SERIES_NET_LATENCY, SERIES_NET_RX,
    SERIES_NET_TX, SERIES_NET_WIFI_TEMP, SERIES_PWR_SYSTEM, SERIES_PWR_TOTAL, SERIES_TMP_MAX,
};
use crate::format::{copy_to_fixed, format_rate_bits, long_text, net_tray_in, tray_text, Locale};
use crate::history_rows::reading_labels;
use crate::panel::{self, CoreCounters};
use crate::settings::{
    DiskSetting, DisplayMode, GpuTrayMode, IndicatorSetting, NetUnit, Settings,
    DEFAULT_SCALE_MAX_C, DEFAULT_SCALE_MIN_C,
};
use crate::state::Thresholds;
use serde::Serialize;
use std::collections::VecDeque;
use vitalis_sensors::{
    CpuReading, DiskReading, EnergyReading, FanReading, GpuInfo, MemoryReading, NetworkReading,
    ProbeResult, Reason, Sample, Sampled, ThermalReading, VolumeInfo,
};

// `VtFrame.flags` bit 1 (value 1) is reserved. Do not reuse it without a new contract version.

/// `VtFrame.flags`: `capabilities.json` was rewritten.
pub const VT_FRAME_CAPABILITIES_CHANGED: u32 = 2;
/// `VtFrame.flags`: the state file has changes that are not written yet.
pub const VT_FRAME_STATE_DIRTY: u32 = 4;
/// The `VtFrame.flags` bits that the core sets or passes through. Bit 1 is reserved and never set.
const FRAME_FLAGS_MASK: u32 = VT_FRAME_CAPABILITIES_CHANGED | VT_FRAME_STATE_DIRTY;

/// One reading of a frame. This is the C ABI struct `VtReading` of `include/vitalis_core.h`: 64
/// bytes, no padding.
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct VtReading {
    /// Index of the slot in the layout that `vt_layout` returned.
    pub slot: u16,
    /// `VtState` code.
    pub state: u8,
    /// `VtUnit` code of the value.
    pub unit: u8,
    /// 1 when the tray text, state, unit letter or columns differ from the previous frame.
    pub changed: u8,
    /// `b'K'`, `b'M'` or `b'G'` for network byte rates, `b'k'`, `b'm'`, `b'g'` or `b't'` for
    /// network bit/s rates, 0 otherwise. The shell shows the letter in the number row, glued to
    /// `tray_text`; the label of a network slot is `DN` or `UP`, without it.
    pub unit_letter: u8,
    /// Unavailable reason code (`Reason::code`), 0 when the reading is available.
    pub reason: u8,
    /// Padding, always 0.
    pub reserved: u8,
    /// The value in `unit`, NaN when unavailable.
    pub value: f32,
    /// 0 to 1 for the bar style.
    pub level: f32,
    /// The last five samples normalized to 0 to 1, oldest first.
    pub columns: [f32; 5],
    /// NUL-terminated tray text, at most 7 bytes.
    pub tray_text: [u8; 8],
    /// NUL-terminated long text, at most 19 bytes.
    pub long_text: [u8; 20],
}

const _: () = assert!(size_of::<VtReading>() == 64);

/// One frame: the C ABI struct `VtFrame`. `readings` points into the engine that produced it and is
/// valid until the next `compute` or until the engine is dropped.
#[repr(C)]
#[derive(Debug)]
pub struct VtFrame {
    /// Increments on every compute.
    pub revision: u32,
    /// `Layout::revision` of the layout the readings follow.
    pub layout_revision: u32,
    /// The caller's flags (`VT_FRAME_*`) that are defined; reserved bit 1 is dropped.
    pub flags: u32,
    /// Number of readings.
    pub count: u32,
    /// The readings, one per layout slot, in slot order.
    pub readings: *const VtReading,
}

/// The tray layout: which indicators are shown, in which slots, with which labels and styles. Its
/// JSON is the `vt_layout` response (contracts.md).
#[derive(Clone, Debug, PartialEq)]
pub struct Layout {
    /// Changes whenever the slots change; the shell reads the layout again when it sees a new one.
    pub revision: u32,
    /// The slots, in display order. `slots[i].slot == i`.
    pub slots: Vec<LayoutSlot>,
}

/// One slot of a [`Layout`].
#[derive(Clone, Debug, PartialEq)]
pub struct LayoutSlot {
    /// Index of the slot; equal to its position in [`Layout::slots`].
    pub slot: u16,
    /// Catalog indicator id, for example `cpu`, `gpu`, `disk:0`.
    pub indicator: String,
    /// Tray label, for example `CPU`, `GPU0` or the user's disk label.
    pub label: String,
    /// Display style for the running OS: `number`, `bar`, `columns` on Windows.
    pub style: String,
    /// Module that produces the reading.
    pub module: Module,
    /// GPU slot (0 to 3) of a per-GPU `gpu` slot; `None` otherwise.
    pub gpu_slot: Option<u8>,
    /// Whether the value takes the alert color when it reaches a threshold.
    pub alert_color: bool,
    /// Disk slot (0 to 7) of a `disk:<slot>` slot; `None` otherwise.
    pub disk_slot: Option<u8>,
    /// Volume id of a disk slot, resolved as the engine resolves it: the probe's id of the volume
    /// that the disk setting names (the system volume for an empty id), or the setting's own id when
    /// the probe does not list it. The slot's history series are `disk.<id>.used|read|write`. `None`
    /// on the slots that are not disks.
    pub disk_id: Option<String>,
}

/// Everything [`FrameEngine::compute`] needs for one tick.
#[derive(Clone, Copy, Debug)]
pub struct FrameInput<'a> {
    /// The user's settings: visibility, thresholds, disk ids and labels.
    pub settings: &'a Settings,
    /// The layout the readings follow.
    pub layout: &'a Layout,
    /// What the samplers returned this tick.
    pub sample: &'a Sample,
    /// What the hardware offers now; used to resolve disk volume ids.
    pub probe: &'a ProbeResult,
    /// The shell's monotonic clock in milliseconds; rates use the difference between ticks.
    pub mono_ms: u64,
    /// Decimal and group separators of the numbers.
    pub locale: &'a Locale,
    /// Extra `VT_FRAME_*` flags set by the core (capabilities changed, state dirty).
    pub flags: u32,
    /// Whether the shell runs on Windows. Windows keeps the temperature scale of 20 to 100 degrees;
    /// macOS uses the temperature scale of the settings.
    pub os_windows: bool,
}

/// Number of samples in each slot's column history.
const COLUMN_COUNT: usize = 5;

/// Computes frames from samples. One engine serves one core handle; it is not shared between
/// threads.
#[derive(Debug)]
pub struct FrameEngine {
    frame: VtFrame,
    readings: Vec<VtReading>,
    slots: Vec<SlotState>,
    layout_seen: Option<Layout>,
    series: Vec<(String, f32)>,
    last_values: Vec<(String, f32)>,
    prev_cpu: Option<CpuCounters>,
    prev_net: Option<Snapshot>,
    prev_disk: Option<Snapshot>,
    /// The per-core counters of the last CPU reading that had them, for the `cpu.class.*` series.
    prev_cores: Vec<CoreCounters>,
    /// The sources whose counters were dropped by [`FrameEngine::reset_counters`] and have no fresh rate yet.
    /// Their carried values still show in the tray, but no series records them (FR-017).
    resumed: Resumed,
    /// Received and sent bytes between the last two network samples, summed over the interfaces
    /// present in both. Zero when the last tick had no network sample or no previous one.
    net_bytes: (u64, u64),
}

/// What the engine keeps for one layout slot between frames.
#[derive(Debug, Default)]
struct SlotState {
    /// The reading the slot showed in the previous frame.
    reading: Option<VtReading>,
    /// The last values of the slot, raw (percent, degrees or bytes per second), oldest first.
    history: VecDeque<f32>,
}

/// Which counter sources wait for their first rate after a reset.
#[derive(Clone, Copy, Debug, Default)]
struct Resumed {
    cpu: bool,
    net: bool,
    disk: bool,
}

/// Cumulative CPU counters as `GetSystemTimes` reports them.
#[derive(Clone, Copy, Debug, PartialEq)]
struct CpuCounters {
    idle: u64,
    kernel: u64,
    user: u64,
}

/// CPU percentages of one tick.
#[derive(Clone, Copy, Debug, PartialEq)]
struct CpuValues {
    usage: f32,
    user: f32,
    system: f32,
}

/// Cumulative counters of several entries (interfaces or physical disks) at one monotonic time.
/// Each entry is `(id, first counter, second counter)`.
#[derive(Clone, Debug)]
struct Snapshot {
    mono_ms: u64,
    entries: Vec<(u64, u64, u64)>,
}

impl Layout {
    /// Builds the layout from the settings and the probe. See the module documentation for the
    /// rules. A slot takes `style_windows` only on Windows when the indicators are in the
    /// notification area, that is when `display_mode` is [`DisplayMode::Tray`] or the system has no
    /// taskbar mode (`taskbar_supported` is false). Otherwise, on macOS and in the taskbar, it
    /// takes `style_macos`.
    pub fn build(
        settings: &Settings,
        probe: &ProbeResult,
        os_is_windows: bool,
        taskbar_supported: bool,
        revision: u32,
    ) -> Layout {
        let mut slots = Vec::new();
        for setting in settings.indicators.iter().filter(|item| item.visible) {
            let Some(def) = catalog::indicator(&setting.id) else {
                continue;
            };
            if !module_available(probe, def.module) {
                continue;
            }
            let style = if os_is_windows
                && (settings.display_mode == DisplayMode::Tray || !taskbar_supported)
            {
                &setting.style_windows
            } else {
                &setting.style_macos
            };
            let slot = LayoutSlot {
                slot: 0,
                indicator: setting.id.clone(),
                label: def.label.clone(),
                style: style.clone(),
                module: def.module,
                gpu_slot: None,
                alert_color: setting.alert_color,
                disk_slot: None,
                disk_id: None,
            };
            match def.module {
                Module::Disk => {
                    // A disk without a disk setting is left out, as settings validation requires.
                    let Some(number) = disk_slot_of(&setting.id) else {
                        continue;
                    };
                    let Some(disk) = settings.disks.iter().find(|disk| disk.slot == number) else {
                        continue;
                    };
                    let mut disk_slot = slot;
                    disk_slot.label = disk.label.clone();
                    disk_slot.disk_slot = Some(number);
                    disk_slot.disk_id = Some(resolve_volume_id(probe, &disk.id));
                    add_slot(&mut slots, disk_slot);
                }
                Module::Gpu
                    if setting.id == "gpu" && settings.gpu_tray_mode == GpuTrayMode::PerGpu =>
                {
                    let mut gpus: Vec<&GpuInfo> = probe.gpus.iter().collect();
                    gpus.sort_by_key(|gpu| gpu.slot);
                    for gpu in gpus {
                        let mut gpu_slot = slot.clone();
                        gpu_slot.label = gpu_label(gpu.slot);
                        gpu_slot.gpu_slot = Some(gpu.slot);
                        add_slot(&mut slots, gpu_slot);
                    }
                }
                _ => add_slot(&mut slots, slot),
            }
        }
        Layout { revision, slots }
    }

    /// The `vt_layout` JSON: `{"layout_revision": n, "slots": [...]}`. `gpu_slot` and `disk_id`
    /// appear only on the slots that have them.
    pub fn to_json(&self) -> String {
        #[derive(Serialize)]
        struct Wire<'a> {
            layout_revision: u32,
            slots: Vec<WireSlot<'a>>,
        }
        #[derive(Serialize)]
        struct WireSlot<'a> {
            slot: u16,
            indicator: &'a str,
            label: &'a str,
            style: &'a str,
            module: &'static str,
            #[serde(skip_serializing_if = "Option::is_none")]
            gpu_slot: Option<u8>,
            alert_color: bool,
            #[serde(skip_serializing_if = "Option::is_none")]
            disk_id: Option<&'a str>,
        }
        let wire = Wire {
            layout_revision: self.revision,
            slots: self
                .slots
                .iter()
                .map(|slot| WireSlot {
                    slot: slot.slot,
                    indicator: &slot.indicator,
                    label: &slot.label,
                    style: &slot.style,
                    module: slot.module.as_str(),
                    gpu_slot: slot.gpu_slot,
                    alert_color: slot.alert_color,
                    disk_id: slot.disk_id.as_deref(),
                })
                .collect(),
        };
        serde_json::to_string(&wire).unwrap_or_else(|_| "{}".to_string())
    }
}

impl FrameEngine {
    /// An engine with no history: the first frame has no previous counters and no previous readings.
    pub fn new() -> Self {
        FrameEngine {
            frame: VtFrame {
                revision: 0,
                layout_revision: 0,
                flags: 0,
                count: 0,
                readings: std::ptr::null(),
            },
            readings: Vec::new(),
            slots: Vec::new(),
            layout_seen: None,
            series: Vec::new(),
            last_values: Vec::new(),
            prev_cpu: None,
            prev_net: None,
            prev_disk: None,
            prev_cores: Vec::new(),
            resumed: Resumed::default(),
            net_bytes: (0, 0),
        }
    }

    /// Computes the frame for `input` and returns it. The frame and its readings stay valid until
    /// the next call.
    pub fn compute(&mut self, input: &FrameInput<'_>) -> &VtFrame {
        self.frame.revision = self.frame.revision.wrapping_add(1);
        self.net_bytes = (0, 0);
        if self.layout_seen.as_ref() != Some(input.layout) {
            // A new layout has new slots: nothing carries over, so every slot reports a change.
            self.slots = input
                .layout
                .slots
                .iter()
                .map(|_| SlotState::default())
                .collect();
            self.layout_seen = Some(input.layout.clone());
        }
        self.series.clear();
        let stage = self.sample_stage(input);
        self.readings.clear();
        for (index, slot) in input.layout.slots.iter().enumerate() {
            let reading = self.slot_reading(index, slot, &stage, input);
            self.readings.push(reading);
        }
        self.frame.layout_revision = input.layout.revision;
        self.frame.flags = input.flags & FRAME_FLAGS_MASK;
        self.frame.count = self.readings.len() as u32;
        self.frame.readings = self.readings.as_ptr();
        &self.frame
    }

    /// The readings of the last frame, one per layout slot.
    pub fn readings(&self) -> &[VtReading] {
        &self.readings
    }

    /// The history series values computed in the last `compute`, for the series whose source was
    /// sampled in that tick.
    pub fn series_values(&self) -> &[(String, f32)] {
        &self.series
    }

    /// Drops the previous counters, so the first tick after a pause produces no rate spike. The
    /// first tick then shows the previous value, or 0 when there is none, and records no series
    /// value for the rates: the values from before the pause are not a reading of that tick, so
    /// the history keeps its gap until a source has a fresh rate.
    pub fn reset_counters(&mut self) {
        self.prev_cpu = None;
        self.prev_net = None;
        self.prev_disk = None;
        self.prev_cores.clear();
        self.resumed = Resumed {
            cpu: true,
            net: true,
            disk: true,
        };
    }

    /// The frame of the last `compute`. Before the first compute it has no readings.
    pub fn frame(&self) -> &VtFrame {
        &self.frame
    }

    /// Adds `flags` (`VT_FRAME_*`) to the flags of the last frame. The core uses it for the state
    /// flag, which is known only after the tick's writes.
    pub fn add_flags(&mut self, flags: u32) {
        self.frame.flags |= flags & FRAME_FLAGS_MASK;
    }

    /// Received and sent bytes between the last two network samples, summed over the interfaces
    /// present in both. Zero when the last tick had no network sample or no previous one.
    pub fn net_delta_bytes(&self) -> (u64, u64) {
        self.net_bytes
    }
}

impl Default for FrameEngine {
    fn default() -> Self {
        Self::new()
    }
}

/// The history series that a tick records (FR-022d), decided per indicator.
///
/// A panel-only source can be sampled while its indicator is hidden, and then the frame publishes
/// series values that no shown indicator needs. A series is recorded only when the indicator that
/// shows it is visible or has `keep_history_hidden` (contracts.md, section 4):
///
/// - `cpu.*` (usage, `cpu.freq*`, `cpu.class.*`) by `cpu`;
/// - `mem.*` by `mem`, and `mem.temp` also by `tmp`;
/// - `tmp.max` by `cpu` or `tmp`; `tmp.zone.<label>`, `fan.<label>`, `pwr.total` and `pwr.system`
///   by `tmp`; `pwr.<label>` (a power rail) by `tmp`, and the processor rail also by `cpu`;
/// - `net.rx` by `net.down` and `net.tx` by `net.up`; `net.latency` by either, and `net.wifi_temp`
///   by either or by `tmp`;
/// - `gpu.<n>.usage` by `gpu`, `gpu.<n>.vram` by `vram`, `gpu.<n>.temp` by `gtp`, and
///   `gpu.<n>.clock`, `.power`, `.fan` and `gpu.fps` by any of the three;
/// - `disk.<id>.*` by the `disk:<slot>` of the disk setting that names the volume `<id>`.
///
/// No indicator shows `gpu.fps` or `net.latency`: they are also recorded only while their
/// optional reading is enabled (FR-029). A key outside this list is not recorded.
#[derive(Clone, Copy)]
pub(crate) struct KeptHistory<'a> {
    settings: &'a Settings,
    probe: &'a ProbeResult,
    /// The volumes that name the disk series, as `disk_step` names them.
    volumes: &'a [VolumeInfo],
}

impl<'a> KeptHistory<'a> {
    /// The kept indicators of `settings`. `volumes` names the disk series: the volumes of the
    /// tick's disk reading, which are listed only on ticks that read the space, or the probe's
    /// volumes at exit.
    pub(crate) fn of(
        settings: &'a Settings,
        probe: &'a ProbeResult,
        volumes: &'a [VolumeInfo],
    ) -> Self {
        KeptHistory {
            settings,
            probe,
            volumes,
        }
    }

    /// True when the history of series `key`, such as `tmp.max`, is recorded on this tick. A key
    /// that names no known series is not recorded.
    pub(crate) fn keeps(&self, key: &str) -> bool {
        match key {
            SERIES_CPU_USER | SERIES_CPU_SYSTEM | SERIES_CPU_FREQ | SERIES_CPU_FREQ_P
            | SERIES_CPU_FREQ_E | SERIES_CPU_CLASS_P | SERIES_CPU_CLASS_E => {
                self.indicator_kept("cpu")
            }
            SERIES_TMP_MAX => self.indicator_kept("cpu") || self.indicator_kept("tmp"),
            SERIES_PWR_TOTAL | SERIES_PWR_SYSTEM => self.indicator_kept("tmp"),
            SERIES_MEM_TEMP => self.indicator_kept("mem") || self.indicator_kept("tmp"),
            SERIES_NET_RX => self.indicator_kept("net.down"),
            SERIES_NET_TX => self.indicator_kept("net.up"),
            SERIES_NET_WIFI_TEMP => self.network_kept() || self.indicator_kept("tmp"),
            SERIES_GPU_FPS => self.settings.fps.enabled && self.gpu_kept(),
            SERIES_NET_LATENCY => self.settings.latency.enabled && self.network_kept(),
            _ => self.keeps_by_prefix(key),
        }
    }

    /// Series with a family prefix: `mem.*`, `gpu.<n>.<field>`, `disk.<id>.<field>`,
    /// `tmp.zone.<label>`, `fan.<label>` and `pwr.<label>`. A label is never empty.
    fn keeps_by_prefix(&self, key: &str) -> bool {
        if key.starts_with("mem.") {
            return self.indicator_kept("mem");
        }
        if let Some(rest) = key.strip_prefix("gpu.") {
            let Some((slot, field)) = rest.split_once('.') else {
                return false;
            };
            if slot.is_empty() || !slot.bytes().all(|byte| byte.is_ascii_digit()) {
                return false;
            }
            return match field {
                "usage" => self.indicator_kept("gpu"),
                "vram" => self.indicator_kept("vram"),
                "temp" => self.indicator_kept("gtp"),
                "clock" | "power" | "fan" => self.gpu_kept(),
                _ => false,
            };
        }
        if let Some(rest) = key.strip_prefix("disk.") {
            // The volume id may hold dots, so the field is the part after the last one.
            let Some((id, field)) = rest.rsplit_once('.') else {
                return false;
            };
            return matches!(field, "used" | "read" | "write" | "temp") && self.disk_kept(id);
        }
        if let Some(label) = key.strip_prefix("tmp.zone.") {
            return !label.is_empty() && self.indicator_kept("tmp");
        }
        if let Some(label) = key.strip_prefix("fan.") {
            return !label.is_empty() && self.indicator_kept("tmp");
        }
        if let Some(label) = key.strip_prefix("pwr.") {
            // A rail is kept by `tmp`; the processor rail is also kept by `cpu` (contracts section 4).
            // The label decides which rail it is, so a held value of another rail leaves the hold
            // when `tmp` is hidden while `cpu` stays.
            return !label.is_empty() && self.keeps_power_rail(is_processor_label(label));
        }
        false
    }

    /// True when the rows of the Temperature panel (zones, fans, power) keep their history.
    fn keeps_temperature_rows(&self) -> bool {
        self.indicator_kept("tmp")
    }

    /// True when a power rail keeps its history: every rail by `tmp`, the processor rail also by
    /// `cpu`. `cpu_rail` says whether the rail is the processor one.
    pub(crate) fn keeps_power_rail(&self, cpu_rail: bool) -> bool {
        self.indicator_kept("tmp") || (cpu_rail && self.indicator_kept("cpu"))
    }

    /// True when the indicator `id` is visible or keeps its history while hidden.
    fn indicator_kept(&self, id: &str) -> bool {
        self.settings
            .indicators
            .iter()
            .any(|item| item.id == id && (item.visible || item.keep_history_hidden))
    }

    /// True when a GPU indicator is kept: usage, video memory or temperature. The clock, power and fan of
    /// the GPUs keep their history under the same rule.
    fn gpu_kept(&self) -> bool {
        ["gpu", "vram", "gtp"]
            .iter()
            .any(|id| self.indicator_kept(id))
    }

    /// True when a network indicator is kept.
    fn network_kept(&self) -> bool {
        self.indicator_kept("net.down") || self.indicator_kept("net.up")
    }

    /// True when a disk setting that names the volume `volume_id` has its indicator kept. The
    /// volume of a setting is resolved as `disk_step` resolves it: the probe's id for the setting,
    /// then the sampled volume with that id.
    fn disk_kept(&self, volume_id: &str) -> bool {
        self.settings.disks.iter().any(|setting| {
            let probed = find_volume(&self.probe.volumes, &setting.id)
                .map_or(setting.id.as_str(), |volume| volume.id.as_str());
            // A tick that reads no disk space lists no volumes, and then the probe names them.
            let listed = if self.volumes.is_empty() {
                &self.probe.volumes
            } else {
                self.volumes
            };
            let sampled = find_volume(listed, probed).map(|volume| volume.id.as_str());
            // The key holds the sanitized id (`series_disk_id`), so the volumes are compared in that form.
            sampled.is_some_and(|id| series_disk_id(id) == volume_id)
                && self.disk_indicator_kept(setting.slot)
        })
    }

    /// True when the indicator `disk:<slot>` is visible or keeps its history while hidden. A disk
    /// setting without an indicator entry has no hidden indicator to honor, so its history follows
    /// the default of `keep_history_hidden`, which is on (owner decision of 2026-12-06). The planner
    /// applies the same rule: it reads and keeps the disk sources for such a disk (T025 of the review).
    fn disk_indicator_kept(&self, slot: u8) -> bool {
        let entry = self.settings.indicators.iter().find(|item| {
            let digits = item.id.strip_prefix("disk:");
            digits.and_then(|text| text.parse::<u8>().ok()) == Some(slot)
        });
        match entry {
            Some(item) => item.visible || item.keep_history_hidden,
            None => true,
        }
    }
}

/// True when the series label of a power rail names the processor rail. The label is the component
/// name as `series_label` leaves it, with the `#2`, `#3` suffix of a duplicate cut off.
fn is_processor_label(label: &str) -> bool {
    if panel::is_processor_component(label) {
        return true;
    }
    match label.rsplit_once('#') {
        Some((base, number)) => {
            !number.is_empty()
                && number.bytes().all(|byte| byte.is_ascii_digit())
                && panel::is_processor_component(base)
        }
        None => false,
    }
}

/// Memory key of the last CPU usage percentage. It is not a series.
pub(crate) const KEY_CPU_USAGE: &str = "cpu.usage";

/// What one tick's samples give each source. `None` means the source was not sampled this tick, so
/// its slots keep their previous readings.
#[derive(Clone, Copy, Debug)]
struct Stage<'s> {
    cpu: Option<Sampled<CpuValues>>,
    memory: Option<Sampled<f32>>,
    /// `None` also when the sample lists no volumes, which means only I/O counters were read.
    disk: Option<Sampled<&'s DiskReading>>,
    /// Receive and send rates in bytes per second.
    net: Option<Sampled<(f32, f32)>>,
    gpu: Option<Sampled<&'s [GpuInfo]>>,
    thermal: Option<Sampled<f32>>,
}

/// What a slot shows in one frame: its unit, thresholds and the value or the reason it is missing.
#[derive(Clone, Copy, Debug)]
struct Shown {
    unit: Unit,
    thresholds: Thresholds,
    outcome: Sampled<f32>,
    /// The fixed unit of a network tray number; `Auto` for every other slot.
    net_unit: NetUnit,
    /// The temperature scale of the slot, used when `unit` is Celsius.
    celsius: CelsiusScale,
}

/// The degrees Celsius that a temperature reading maps to 0 and to 1: its level and its columns are
/// `(value - min) / (max - min)`, clamped to 0 to 1.
#[derive(Clone, Copy, Debug, PartialEq)]
struct CelsiusScale {
    min: f32,
    max: f32,
}

impl CelsiusScale {
    /// The scale of Windows, which has no setting: 20 to 100 degrees.
    const WINDOWS: CelsiusScale = CelsiusScale {
        min: 20.0,
        max: 100.0,
    };

    /// The scale of whole degrees Celsius from the settings.
    fn from_degrees(min: i32, max: i32) -> Self {
        Self {
            min: min as f32,
            max: max as f32,
        }
    }
}

/// The temperature scale of the slot of `indicator`. Windows always uses 20 to 100 degrees. macOS uses
/// the `scale_min_c` and `scale_max_c` of the settings, and 0 and 95 degrees when they are absent.
fn celsius_scale_of(settings: &Settings, indicator: &str, os_windows: bool) -> CelsiusScale {
    if os_windows {
        return CelsiusScale::WINDOWS;
    }
    let (min, max) = settings
        .indicators
        .iter()
        .find(|item| item.id == indicator)
        .map_or(
            (DEFAULT_SCALE_MIN_C, DEFAULT_SCALE_MAX_C),
            IndicatorSetting::scale_c,
        );
    CelsiusScale::from_degrees(min, max)
}

impl FrameEngine {
    /// The last valid value published under `key`.
    pub(crate) fn last_value(&self, key: &str) -> Option<f32> {
        self.last_values
            .iter()
            .find(|(name, _)| name == key)
            .map(|(_, value)| *value)
    }

    /// Remembers `value` as the last valid value of `key`.
    fn remember(&mut self, key: &str, value: f32) {
        match self.last_values.iter_mut().find(|(name, _)| name == key) {
            Some(entry) => entry.1 = value,
            None => self.last_values.push((key.to_owned(), value)),
        }
    }

    /// Adds a history series value for this tick and remembers it.
    fn publish_series(&mut self, key: &str, value: f32) {
        self.series.push((key.to_owned(), value));
        self.remember(key, value);
    }

    /// Adds the series `key` when `kept` records it and `value` is a number. The check comes before
    /// the key is copied, so a series that no kept indicator shows costs no allocation.
    fn publish_kept(&mut self, kept: &KeptHistory<'_>, key: &str, value: f32) {
        if value.is_finite() && kept.keeps(key) {
            self.publish_series(key, value);
        }
    }

    /// Reads every source of `input.sample` once for this tick: updates the counters, publishes the
    /// series values and returns what the slots need.
    fn sample_stage<'s>(&mut self, input: &FrameInput<'s>) -> Stage<'s> {
        let sample = input.sample;
        // The gate of the series that are published only for a kept indicator. The disk series name
        // their volumes with `disk_volumes`.
        let kept = KeptHistory::of(input.settings, input.probe, &[]);
        let cpu = match sample.cpu.as_ref() {
            None => None,
            Some(Ok(reading)) => Some(Ok(self.cpu_step(reading))),
            Some(Err(reason)) => Some(Err(*reason)),
        };
        if let (Some(Ok(values)), false) = (cpu, self.resumed.cpu) {
            self.publish_series(SERIES_CPU_USER, values.user);
            self.publish_series(SERIES_CPU_SYSTEM, values.system);
        }
        if let Some(Ok(reading)) = sample.cpu.as_ref() {
            self.cpu_class_series(reading, &kept);
            self.cpu_frequency_series(reading, &kept);
        }
        let memory = match sample.memory.as_ref() {
            None => None,
            Some(Ok(reading)) => Some(self.memory_step(reading, &kept)),
            Some(Err(reason)) => Some(Err(*reason)),
        };
        self.memory_extra_series(sample, &kept);
        let disk = match sample.disk.as_ref() {
            None => None,
            Some(Err(reason)) => Some(Err(*reason)),
            Some(Ok(reading)) => {
                self.disk_step(reading, input);
                (!reading.volumes.is_empty()).then_some(Ok(reading))
            }
        };
        self.disk_temperature_series(input);
        let net = match sample.network.as_ref() {
            None => None,
            Some(Err(reason)) => Some(Err(*reason)),
            Some(Ok(reading)) => Some(Ok(self.net_rates(reading, input.mono_ms))),
        };
        let gpu = match sample.gpu.as_ref() {
            None => None,
            Some(Err(reason)) => Some(Err(*reason)),
            Some(Ok(reading)) => {
                self.gpu_series(&reading.gpus, &kept);
                Some(Ok(reading.gpus.as_slice()))
            }
        };
        self.network_extra_series(sample, &kept);
        let thermal = match sample.thermal.as_ref() {
            None => None,
            Some(Err(reason)) => Some(Err(*reason)),
            // `tmp.max` on Windows: the processor temperature when the sensor has one (elevated mode only), else
            // the hottest zone. macOS sets no processor temperature, so there it is always the hottest zone.
            Some(Ok(reading)) => Some(Ok(reading.cpu_c.unwrap_or(reading.hottest_c))),
        };
        if let Some(Ok(hottest)) = thermal {
            self.publish_series(SERIES_TMP_MAX, hottest);
        }
        if let Some(Ok(reading)) = sample.thermal.as_ref() {
            self.zone_series(reading, &kept);
        }
        if let Some(Ok(fans)) = sample.fans.as_ref() {
            self.fan_series(fans, &kept);
        }
        if let Some(Ok(energy)) = sample.energy.as_ref() {
            self.power_series(energy, &kept);
        }
        Stage {
            cpu,
            memory,
            disk,
            net,
            gpu,
            thermal,
        }
    }

    /// CPU percentages of this tick. A usable delta gives new values; without one (first tick, a
    /// counter that went backwards, overflow, no time passed) the previous values stay, or 0.
    fn cpu_step(&mut self, reading: &CpuReading) -> CpuValues {
        let now = CpuCounters {
            idle: reading.idle_ticks,
            kernel: reading.kernel_ticks,
            user: reading.user_ticks,
        };
        let before = self.prev_cpu.replace(now);
        match before.and_then(|before| cpu_percentages(before, now)) {
            Some(values) => {
                self.resumed.cpu = false;
                self.remember(KEY_CPU_USAGE, values.usage);
                values
            }
            None => CpuValues {
                usage: self.last_value(KEY_CPU_USAGE).unwrap_or(0.0),
                user: self.last_value(SERIES_CPU_USER).unwrap_or(0.0),
                system: self.last_value(SERIES_CPU_SYSTEM).unwrap_or(0.0),
            },
        }
    }

    /// Memory used percentage, and the series of the memory rows, each as a percentage of its
    /// total: the used memory (which is also the series of the app row), the cached and free memory
    /// of the physical total on every platform, the commit
    /// charge where the platform has a commit counter (a non-zero commit limit), and the swap
    /// while there is swap.
    fn memory_step(&mut self, memory: &MemoryReading, kept: &KeptHistory<'_>) -> Sampled<f32> {
        let used = ratio_percent(memory.used_bytes, memory.total_bytes)
            .ok_or(Reason::DriverMissingField)?;
        self.publish_series(SERIES_MEM_USED, used);
        let rows = [
            (SERIES_MEM_CACHED, memory.cached_bytes),
            (SERIES_MEM_FREE, memory.available_bytes),
        ];
        for (key, bytes) in rows {
            if let Some(percent) = ratio_percent(bytes, memory.total_bytes) {
                self.publish_kept(kept, key, percent);
            }
        }
        if memory.commit_limit_bytes > 0 {
            if let Some(commit) = ratio_percent(memory.commit_used_bytes, memory.commit_limit_bytes)
            {
                self.publish_series(SERIES_MEM_COMMIT, commit);
            }
        }
        if let Some(swap) = ratio_percent(memory.swap_used_bytes, memory.swap_total_bytes) {
            self.publish_kept(kept, SERIES_MEM_SWAP, swap);
        }
        Ok(used)
    }

    /// Publishes the memory temperature and the memory pressure, which have their own sources. A
    /// pressure that the platform gives as a level only has no percentage, so it has no series.
    fn memory_extra_series(&mut self, sample: &Sample, kept: &KeptHistory<'_>) {
        if let Some(Ok(celsius)) = sample.memory_temp_c.as_ref() {
            self.publish_kept(kept, SERIES_MEM_TEMP, *celsius);
        }
        if let Some(Ok(pressure)) = sample.memory_pressure.as_ref() {
            if let Some(percent) = pressure.percent {
                self.publish_kept(kept, SERIES_MEM_PRESSURE, f32::from(percent.min(100)));
            }
        }
    }

    /// Publishes the usage of the lowest and the highest class of core, the efficiency and the
    /// performance cores, from the busy time of the cores since the last reading that listed them.
    /// A reading without per-core counters leaves the baseline as it is, so the next reading that
    /// has them takes its change over the whole span. A processor with one class has no series.
    fn cpu_class_series(&mut self, reading: &CpuReading, kept: &KeptHistory<'_>) {
        if !kept.keeps(SERIES_CPU_CLASS_P) {
            self.prev_cores.clear();
            return;
        }
        if reading.cores.is_empty() {
            return;
        }
        let now = panel::core_counters(&reading.cores);
        let before = std::mem::replace(&mut self.prev_cores, now);
        if let Some((efficiency, performance)) = panel::class_kinds(&before, &self.prev_cores) {
            self.publish_series(SERIES_CPU_CLASS_E, efficiency);
            self.publish_series(SERIES_CPU_CLASS_P, performance);
        }
    }

    /// Publishes the CPU clock in Hertz: `cpu.freq` for one clock, `cpu.freq.p` and `cpu.freq.e`
    /// for two or more classes (the highest and the lowest class id). A reading without per-class
    /// clocks publishes its average as `cpu.freq`.
    fn cpu_frequency_series(&mut self, reading: &CpuReading, kept: &KeptHistory<'_>) {
        let hertz = |mhz: f32| (f64::from(mhz) * 1e6) as f32;
        match panel::CpuClocks::of(reading) {
            panel::CpuClocks::None => {}
            panel::CpuClocks::One(mhz) => self.publish_kept(kept, SERIES_CPU_FREQ, hertz(mhz)),
            panel::CpuClocks::Two {
                performance,
                efficiency,
            } => {
                self.publish_kept(kept, SERIES_CPU_FREQ_P, hertz(performance));
                self.publish_kept(kept, SERIES_CPU_FREQ_E, hertz(efficiency));
            }
        }
    }

    /// Publishes the temperature of each named zone as `tmp.zone.<label>`. The labels follow the
    /// reading order of the platform, so a duplicate label gets `#2` and a zone without a name is
    /// `Zone <n>`. A reading whose lists do not agree is not shown, so it has no series either.
    fn zone_series(&mut self, thermal: &ThermalReading, kept: &KeptHistory<'_>) {
        if !kept.keeps_temperature_rows() || !panel::thermal_lists_agree(thermal) {
            return;
        }
        let names = (0..thermal.zones.len())
            .map(|position| thermal.zone_names.get(position).map(String::as_str));
        let labels = reading_labels(names, "Zone", &[]);
        for (label, celsius) in labels.iter().zip(&thermal.zones) {
            if celsius.is_finite() {
                self.publish_kept(kept, &series_tmp_zone(label), *celsius);
            }
        }
    }

    /// Publishes the speed of each fan as `fan.<label>`, labelled as the zones are (`Fan <n>` for a
    /// fan without a name).
    fn fan_series(&mut self, fans: &[FanReading], kept: &KeptHistory<'_>) {
        if !kept.keeps_temperature_rows() {
            return;
        }
        let labels = reading_labels(fans.iter().map(|fan| fan.name.as_deref()), "Fan", &[]);
        for (label, fan) in labels.iter().zip(fans) {
            if fan.rpm.is_finite() {
                self.publish_kept(kept, &series_fan(label), fan.rpm);
            }
        }
    }

    /// Publishes the power of each component as `pwr.<label>`, the total of the machine as
    /// `pwr.total` and the platform's system power as `pwr.system`. Every rail is kept by the
    /// Temperature indicator and the processor rail also by the CPU indicator. A rail named
    /// `total` or `system` gets `#2`, so it never takes the key of those two.
    fn power_series(&mut self, energy: &EnergyReading, kept: &KeptHistory<'_>) {
        let rows = kept.keeps_temperature_rows();
        if !rows && !kept.keeps_power_rail(true) {
            return;
        }
        let names = energy
            .components
            .iter()
            .map(|component| Some(component.name.as_str()));
        let labels = reading_labels(names, "Power", &["total", "system"]);
        for (label, component) in labels.iter().zip(&energy.components) {
            let cpu_rail = panel::is_processor_component(&component.name);
            if component.watts.is_finite() && kept.keeps_power_rail(cpu_rail) {
                self.publish_kept(kept, &series_pwr(label), component.watts);
            }
        }
        if !rows {
            return;
        }
        if let Some((watts, _)) = panel::power_total(energy) {
            self.publish_kept(kept, SERIES_PWR_TOTAL, watts);
        }
        if let Some(system) = energy.system_w.filter(|watts| *watts > 0.0) {
            self.publish_kept(kept, SERIES_PWR_SYSTEM, system);
        }
    }

    /// Publishes the temperature of the disks as `disk.<id>.temp`, for the volume of each disk
    /// setting. A volume uses the reading of its own physical disk when the list has one, and the
    /// system volume otherwise uses the internal disk's value, as the Disk panel does. The volumes
    /// are those of this tick's disk reading, or the probe's when the tick read no disk space.
    fn disk_temperature_series(&mut self, input: &FrameInput<'_>) {
        let sample = input.sample;
        if sample.disk_temps.is_empty() && sample.disk_temp_c.is_none() {
            return;
        }
        let listed: &[VolumeInfo] = match sample.disk.as_ref() {
            Some(Ok(reading)) if !reading.volumes.is_empty() => &reading.volumes,
            _ => &input.probe.volumes,
        };
        let kept = KeptHistory::of(input.settings, input.probe, listed);
        for setting in &input.settings.disks {
            let id = resolve_volume_id(input.probe, &setting.id);
            let Some(volume) = find_volume(listed, &id).filter(|volume| volume.connected) else {
                continue;
            };
            let own = volume.physical_disk.and_then(|disk| {
                sample
                    .disk_temps
                    .iter()
                    .find(|temp| temp.physical_disk == disk)
            });
            let celsius = match own {
                Some(temp) => Some(temp.celsius),
                None => match sample.disk_temp_c.as_ref() {
                    Some(Ok(celsius)) if volume.system => Some(*celsius),
                    _ => None,
                },
            };
            if let Some(celsius) = celsius {
                if kept.disk_kept(&volume.id) {
                    self.publish_kept(&kept, &series_disk(&volume.id, "temp"), celsius);
                }
            }
        }
    }

    /// Publishes the Wi-Fi module temperature, the latency and the frame rate, which have their own
    /// sources. The Wi-Fi temperature follows the range rule of the panel rows. The latency and the
    /// frame rate are also recorded only while their reading is enabled.
    fn network_extra_series(&mut self, sample: &Sample, kept: &KeptHistory<'_>) {
        if let Some(Ok(celsius)) = sample.wifi_temp_c.as_ref() {
            if panel::wifi_temp_in_range(*celsius) {
                self.publish_kept(kept, SERIES_NET_WIFI_TEMP, *celsius);
            }
        }
        if let Some(Ok(latency)) = sample.latency.as_ref() {
            self.publish_kept(kept, SERIES_NET_LATENCY, latency.ms);
        }
        if let Some(Ok(fps)) = sample.fps.as_ref() {
            self.publish_kept(kept, SERIES_GPU_FPS, fps.fps);
        }
    }

    /// Receive and send rates of this tick, published as the `net.rx` and `net.tx` series. Without
    /// a rate (no previous sample, no time passed, or only decreasing counters) the previous rates
    /// stay, or 0.
    fn net_rates(&mut self, reading: &NetworkReading, mono_ms: u64) -> (f32, f32) {
        let now = Snapshot {
            mono_ms,
            entries: reading
                .interfaces
                .iter()
                .map(|item| (item.id, item.rx_bytes, item.tx_bytes))
                .collect(),
        };
        let rates = self
            .prev_net
            .as_ref()
            .and_then(|before| entry_rates(before, &now));
        self.net_bytes = self
            .prev_net
            .as_ref()
            .map_or((0, 0), |before| byte_deltas(before, &now));
        self.prev_net = Some(now);
        let fresh = rates.filter(|list| !list.is_empty()).map(|list| {
            list.iter()
                .fold((0.0, 0.0), |(rx, tx), &(_, drx, dtx)| (rx + drx, tx + dtx))
        });
        if fresh.is_some() {
            self.resumed.net = false;
        }
        let (rx, tx) = fresh.map_or_else(
            || {
                (
                    self.last_value(SERIES_NET_RX).unwrap_or(0.0),
                    self.last_value(SERIES_NET_TX).unwrap_or(0.0),
                )
            },
            |(rx, tx): (f64, f64)| (rx as f32, tx as f32),
        );
        // The carried rates of a resumed counter are shown, not recorded.
        if !self.resumed.net {
            self.publish_series(SERIES_NET_RX, rx);
            self.publish_series(SERIES_NET_TX, tx);
        }
        (rx, tx)
    }

    /// Publishes the usage, video memory and temperature series of every GPU, and the clock (in
    /// hertz), power and fan speed of the detail reading while a GPU indicator is kept.
    fn gpu_series(&mut self, gpus: &[GpuInfo], kept: &KeptHistory<'_>) {
        for gpu in gpus {
            if let Some(usage) = gpu.usage_pct.filter(|value| value.is_finite()) {
                self.publish_series(&series_gpu(gpu.slot, "usage"), usage);
            }
            if let Some(vram) = vram_percent(gpu) {
                self.publish_series(&series_gpu(gpu.slot, "vram"), vram);
            }
            if let Some(temperature) = gpu.temperature_c.filter(|value| value.is_finite()) {
                self.publish_series(&series_gpu(gpu.slot, "temp"), temperature);
            }
            if !kept.gpu_kept() {
                continue;
            }
            let detail = [
                (
                    "clock",
                    gpu.clock_mhz.map(|mhz| (f64::from(mhz) * 1e6) as f32),
                ),
                ("power", gpu.power_w),
                ("fan", gpu.fan_rpm),
            ];
            for (field, value) in detail {
                if let Some(value) = value {
                    self.publish_kept(kept, &series_gpu(gpu.slot, field), value);
                }
            }
        }
    }

    /// Updates the physical disk I/O counters and publishes the series of every disk setting. The
    /// volume of a setting is the probe's volume for it, or the sampled one with the same id.
    fn disk_step(&mut self, reading: &DiskReading, input: &FrameInput<'_>) {
        let rates = if reading.io.is_empty() {
            None
        } else {
            let now = Snapshot {
                mono_ms: input.mono_ms,
                entries: reading
                    .io
                    .iter()
                    .map(|item| {
                        (
                            u64::from(item.physical_disk),
                            item.read_bytes,
                            item.write_bytes,
                        )
                    })
                    .collect(),
            };
            let rates = self
                .prev_disk
                .as_ref()
                .and_then(|before| entry_rates(before, &now));
            self.prev_disk = Some(now);
            rates
        };
        // The rates carried over from before a pause are not recorded; a fresh rate ends the wait.
        let carried_recorded = !self.resumed.disk;
        if rates.is_some() {
            self.resumed.disk = false;
        }
        for setting in &input.settings.disks {
            let id = resolve_volume_id(input.probe, &setting.id);
            let Some(volume) = find_volume(&reading.volumes, &id) else {
                continue;
            };
            if !volume.connected {
                continue;
            }
            let used = volume.free_bytes.and_then(|free| {
                ratio_percent(volume.total_bytes.saturating_sub(free), volume.total_bytes)
            });
            if let Some(used) = used {
                self.publish_series(&series_disk(&volume.id, "used"), used);
            }
            if reading.io.is_empty() {
                continue;
            }
            let read_key = series_disk(&volume.id, "read");
            let write_key = series_disk(&volume.id, "write");
            match rates.as_deref().and_then(|list| volume_rate(volume, list)) {
                Some((read, write)) => {
                    self.publish_series(&read_key, read as f32);
                    self.publish_series(&write_key, write as f32);
                }
                // No usable delta: the previous rates of this volume stay, and are recorded unless a pause dropped them.
                None if carried_recorded => {
                    for key in [&read_key, &write_key] {
                        if let Some(value) = self.last_value(key) {
                            self.publish_series(key, value);
                        }
                    }
                }
                None => {}
            }
        }
    }

    /// The reading of layout slot `index`. A source that was not sampled keeps the slot's previous
    /// reading with `changed` 0; a slot without one shows the placeholder reason.
    fn slot_reading(
        &mut self,
        index: usize,
        slot: &LayoutSlot,
        stage: &Stage<'_>,
        input: &FrameInput<'_>,
    ) -> VtReading {
        let celsius = celsius_scale_of(input.settings, &slot.indicator, input.os_windows);
        let Some(def) = catalog::indicator(&slot.indicator) else {
            let shown = Shown {
                unit: Unit::None,
                thresholds: Thresholds {
                    warn: None,
                    crit: None,
                    alert_color: false,
                },
                outcome: Err(Reason::NoSensor),
                net_unit: NetUnit::Auto,
                celsius,
            };
            return self.publish(index, shown, input.locale, true);
        };
        let thresholds = thresholds_of(input.settings, &slot.indicator, &def);
        let net_unit = net_unit_of(input.settings, &slot.indicator);
        let Some(outcome) = slot_source(slot, stage, input) else {
            let previous = self.slots[index].reading;
            return match previous {
                Some(previous) => VtReading {
                    changed: 0,
                    ..previous
                },
                None => {
                    let shown = Shown {
                        unit: def.value_unit,
                        thresholds,
                        outcome: Err(Reason::NoSensor),
                        net_unit,
                        celsius,
                    };
                    self.publish(index, shown, input.locale, false)
                }
            };
        };
        let shown = Shown {
            unit: def.value_unit,
            thresholds,
            outcome,
            net_unit,
            celsius,
        };
        self.publish(index, shown, input.locale, true)
    }

    /// Stores and returns the reading of slot `index`. `record` adds the value to the column
    /// history; an unavailable value is recorded as NaN and drawn as 0.
    fn publish(&mut self, index: usize, shown: Shown, locale: &Locale, record: bool) -> VtReading {
        let outcome = match shown.outcome {
            Ok(value) if !value.is_finite() => Err(Reason::DriverMissingField),
            other => other,
        };
        let (value, state, reason) = match outcome {
            Ok(value) => (value, shown.thresholds.state(Some(value)), 0),
            Err(reason) => (f32::NAN, State::Unavailable, reason.code()),
        };
        let unit = shown.unit;
        let slot = &mut self.slots[index];
        if record {
            slot.history.push_back(value);
            while slot.history.len() > COLUMN_COUNT {
                slot.history.pop_front();
            }
        }
        let columns = columns_of(unit, &slot.history, shown.celsius);
        let (tray, unit_letter) = if unit == Unit::BytesPerS {
            net_tray_in(f64::from(value), shown.net_unit)
        } else {
            (tray_text(unit, value), 0)
        };
        // A network rate in bit/s has its own long text, with decimal units. Every other reading
        // keeps the text of `long_text`.
        let long = if unit == Unit::BytesPerS && shown.net_unit == NetUnit::Bit {
            format_rate_bits(f64::from(value), locale)
        } else {
            long_text(unit, value, locale)
        };
        let mut reading = VtReading {
            slot: index as u16,
            state: state.code(),
            unit: unit.code(),
            changed: 1,
            unit_letter,
            reason,
            reserved: 0,
            value,
            level: normalize(unit, value, 0.0, shown.celsius),
            columns,
            tray_text: copy_to_fixed::<8>(&tray),
            long_text: copy_to_fixed::<20>(&long),
        };
        if let Some(previous) = self.slots[index].reading {
            reading.changed = u8::from(differs(&previous, &reading));
        }
        self.slots[index].reading = Some(reading);
        reading
    }
}

/// The disk slot of a `disk:<slot>` indicator id.
fn disk_slot_of(id: &str) -> Option<u8> {
    id.strip_prefix("disk:")?.parse().ok()
}

/// Whether the probe says `module` can be sampled.
fn module_available(probe: &ProbeResult, module: Module) -> bool {
    let status = match module {
        Module::Cpu => &probe.cpu,
        Module::Gpu => &probe.gpu,
        Module::Mem => &probe.memory,
        Module::Disk => &probe.disk,
        Module::Net => &probe.network,
        Module::Tmp => &probe.thermal,
    };
    status.is_ok()
}

/// Appends `slot` to `slots` with its index as the slot number.
fn add_slot(slots: &mut Vec<LayoutSlot>, mut slot: LayoutSlot) {
    slot.slot = u16::try_from(slots.len()).unwrap_or(u16::MAX);
    slots.push(slot);
}

/// The disk setting of `slot`, if any.
fn disk_setting(settings: &Settings, slot: u8) -> Option<&DiskSetting> {
    settings.disks.iter().find(|disk| disk.slot == slot)
}

/// `part` as a percentage of `whole`, clamped to 0 to 100. `None` when `whole` is zero.
fn ratio_percent(part: u64, whole: u64) -> Option<f32> {
    if whole == 0 {
        return None;
    }
    Some((100.0 * part as f64 / whole as f64).clamp(0.0, 100.0) as f32)
}

/// The CPU percentages between two counter readings. `None` when a counter went backwards, the sum
/// overflows or the counters did not advance.
fn cpu_percentages(before: CpuCounters, now: CpuCounters) -> Option<CpuValues> {
    let idle = now.idle.checked_sub(before.idle)?;
    let kernel = now.kernel.checked_sub(before.kernel)?;
    let user = now.user.checked_sub(before.user)?;
    // Kernel time includes idle time, so the total of the busy and idle time is kernel plus user.
    let total = kernel.checked_add(user)?;
    if total == 0 {
        return None;
    }
    let (total, idle, kernel, user) = (total as f64, idle as f64, kernel as f64, user as f64);
    let percent = |part: f64| (100.0 * part / total).clamp(0.0, 100.0) as f32;
    Some(CpuValues {
        usage: percent((total - idle).clamp(0.0, total)),
        user: percent(user),
        system: percent((kernel - idle).clamp(0.0, total)),
    })
}

/// The rate in bytes per second of every entry present in both snapshots whose counters did not
/// decrease. `None` when no time passed.
fn entry_rates(before: &Snapshot, now: &Snapshot) -> Option<Vec<(u64, f64, f64)>> {
    let elapsed_ms = now
        .mono_ms
        .checked_sub(before.mono_ms)
        .filter(|ms| *ms > 0)?;
    let seconds = elapsed_ms as f64 / 1000.0;
    Some(
        now.entries
            .iter()
            .filter_map(|&(id, rx, tx)| {
                let &(_, before_rx, before_tx) =
                    before.entries.iter().find(|(known, _, _)| *known == id)?;
                let drx = rx.checked_sub(before_rx)?;
                let dtx = tx.checked_sub(before_tx)?;
                Some((id, drx as f64 / seconds, dtx as f64 / seconds))
            })
            .collect(),
    )
}

/// The received and sent byte deltas between two snapshots, summed over the entries present in both.
/// A counter that went backwards adds nothing for that entry, so a reset never subtracts bytes.
fn byte_deltas(before: &Snapshot, now: &Snapshot) -> (u64, u64) {
    now.entries
        .iter()
        .fold((0u64, 0u64), |(rx_sum, tx_sum), &(id, rx, tx)| {
            let Some(&(_, before_rx, before_tx)) =
                before.entries.iter().find(|(known, _, _)| *known == id)
            else {
                return (rx_sum, tx_sum);
            };
            let drx = rx.saturating_sub(before_rx);
            let dtx = tx.saturating_sub(before_tx);
            (rx_sum.saturating_add(drx), tx_sum.saturating_add(dtx))
        })
}

/// The volume a disk setting names: the system volume for an empty id, else the volume with that id.
fn find_volume<'v>(volumes: &'v [VolumeInfo], id: &str) -> Option<&'v VolumeInfo> {
    if id.is_empty() {
        volumes.iter().find(|volume| volume.system)
    } else {
        volumes.iter().find(|volume| volume.id == id)
    }
}

/// The volume id of a disk setting: the probe's id for that volume, or the setting's own id when the
/// probe does not list it.
fn resolve_volume_id(probe: &ProbeResult, setting_id: &str) -> String {
    find_volume(&probe.volumes, setting_id)
        .map_or_else(|| setting_id.to_owned(), |volume| volume.id.clone())
}

/// The read and write rates of a volume: the sum over all physical disks for the system volume,
/// otherwise the rate of its own physical disk. `None` when the rate is not known.
fn volume_rate(volume: &VolumeInfo, rates: &[(u64, f64, f64)]) -> Option<(f64, f64)> {
    if volume.system {
        if rates.is_empty() {
            return None;
        }
        return Some(rates.iter().fold((0.0, 0.0), |(read, write), &(_, r, w)| {
            (read + r, write + w)
        }));
    }
    let disk = u64::from(volume.physical_disk?);
    rates
        .iter()
        .find(|(id, _, _)| *id == disk)
        .map(|&(_, read, write)| (read, write))
}

/// Occupied percentage of the volume `id`, or the reason it cannot be given.
fn disk_occupancy(volumes: &[VolumeInfo], id: &str) -> Sampled<f32> {
    let volume = find_volume(volumes, id).ok_or(Reason::DiskDisconnected)?;
    if !volume.connected {
        return Err(Reason::DiskDisconnected);
    }
    let free = volume.free_bytes.ok_or(Reason::DriverMissingField)?;
    ratio_percent(volume.total_bytes.saturating_sub(free), volume.total_bytes)
        .ok_or(Reason::DriverMissingField)
}

/// Video memory in use, as a percentage of the capacity, when both are reported.
fn vram_percent(gpu: &GpuInfo) -> Option<f32> {
    ratio_percent(gpu.vram_used_bytes?, gpu.vram_total_bytes?)
}

/// The largest finite value, if there is one.
fn largest(values: impl Iterator<Item = f32>) -> Option<f32> {
    values
        .filter(|value| value.is_finite())
        .fold(None, |best: Option<f32>, value| {
            Some(best.map_or(value, |best| best.max(value)))
        })
}

/// The GPU value of a slot: the hottest temperature (`gtp`), the highest video memory share
/// (`vram`), the usage of the slot's GPU in per-GPU mode, or the usage of the busiest GPU.
fn gpu_value(indicator: &str, gpu_slot: Option<u8>, gpus: &[GpuInfo]) -> Sampled<f32> {
    if gpus.is_empty() {
        return Err(Reason::NoHardware);
    }
    let value = match (indicator, gpu_slot) {
        ("gtp", _) => largest(gpus.iter().filter_map(|gpu| gpu.temperature_c)),
        ("vram", _) => largest(gpus.iter().filter_map(vram_percent)),
        (_, Some(slot)) => {
            let gpu = gpus
                .iter()
                .find(|gpu| gpu.slot == slot)
                .ok_or(Reason::NoHardware)?;
            gpu.usage_pct.filter(|value| value.is_finite())
        }
        (_, None) => largest(gpus.iter().filter_map(|gpu| gpu.usage_pct)),
    };
    value.ok_or(Reason::DriverMissingField)
}

/// What the stage gives a slot. `None` when the slot's source was not sampled this tick.
fn slot_source(
    slot: &LayoutSlot,
    stage: &Stage<'_>,
    input: &FrameInput<'_>,
) -> Option<Sampled<f32>> {
    match slot.module {
        Module::Cpu => stage.cpu.map(|cpu| cpu.map(|values| values.usage)),
        Module::Mem => stage.memory,
        Module::Disk => {
            let setting = disk_setting(input.settings, slot.disk_slot?)?;
            let id = resolve_volume_id(input.probe, &setting.id);
            match stage.disk? {
                Err(reason) => Some(Err(reason)),
                Ok(reading) => Some(disk_occupancy(&reading.volumes, &id)),
            }
        }
        Module::Gpu => match stage.gpu? {
            Err(reason) => Some(Err(reason)),
            Ok(gpus) => Some(gpu_value(&slot.indicator, slot.gpu_slot, gpus)),
        },
        Module::Net => stage
            .net
            .map(|net| net.map(|(rx, tx)| if slot.indicator == "net.up" { tx } else { rx })),
        Module::Tmp => stage.thermal,
    }
}

/// Thresholds of an indicator from the user's settings, with the catalog's direction and the
/// catalog defaults when the settings have no entry for it.
pub(crate) fn thresholds_of(
    settings: &Settings,
    indicator: &str,
    def: &IndicatorDef,
) -> Thresholds {
    match settings.indicators.iter().find(|item| item.id == indicator) {
        Some(item) => Thresholds {
            warn: item.warn,
            crit: item.crit,
            alert_color: item.alert_color,
        },
        None => Thresholds::from_indicator(def),
    }
}

/// The fixed unit of the tray number of `indicator`: the `unit` member of the user's settings for a
/// network indicator, `Auto` for every other indicator and for an indicator without a setting.
pub(crate) fn net_unit_of(settings: &Settings, indicator: &str) -> NetUnit {
    settings
        .indicators
        .iter()
        .find(|item| item.id == indicator)
        .map_or(NetUnit::Auto, |item| item.net_unit())
}

/// Maps a raw value to 0 to 1 for the given unit: percentages by 100, temperatures by `celsius`, and
/// byte rates by `max` (0 when `max` is 0). NaN gives 0.
fn normalize(unit: Unit, value: f32, max: f32, celsius: CelsiusScale) -> f32 {
    if !value.is_finite() {
        return 0.0;
    }
    match unit {
        Unit::Percent => (value / 100.0).clamp(0.0, 1.0),
        Unit::Celsius if celsius.max > celsius.min => {
            ((value - celsius.min) / (celsius.max - celsius.min)).clamp(0.0, 1.0)
        }
        Unit::Celsius => 0.0,
        _ if max > 0.0 => (value / max).clamp(0.0, 1.0),
        _ => 0.0,
    }
}

/// The five-sample column history of a slot, normalized and oldest first. A slot with fewer
/// samples is padded with 0 at the start. Byte rates are normalized by the largest sample of the
/// window; temperatures by `celsius`.
fn columns_of(unit: Unit, history: &VecDeque<f32>, celsius: CelsiusScale) -> [f32; COLUMN_COUNT] {
    let mut columns = [0.0; COLUMN_COUNT];
    let skip = history.len().saturating_sub(COLUMN_COUNT);
    let window = history.iter().skip(skip);
    let max = window
        .clone()
        .copied()
        .filter(|value| value.is_finite())
        .fold(0.0f32, f32::max);
    let offset = COLUMN_COUNT - (history.len() - skip);
    for (position, value) in window.enumerate() {
        columns[offset + position] = normalize(unit, *value, max, celsius);
    }
    columns
}

/// Whether the tray text, long text, state, unit letter or columns of two readings of one slot
/// differ.
fn differs(previous: &VtReading, current: &VtReading) -> bool {
    previous.tray_text != current.tray_text
        || previous.long_text != current.long_text
        || previous.state != current.state
        || previous.unit_letter != current.unit_letter
        || previous
            .columns
            .iter()
            .zip(&current.columns)
            .any(|(a, b)| a.to_bits() != b.to_bits())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::catalog::{Module, State};
    use crate::settings::{DiskSetting, DisplayMode, GpuTrayMode, IndicatorSetting};
    use vitalis_sensors::fake::FakeSampler;
    use vitalis_sensors::{
        ConnectionKind, CpuReading, DiskReading, GpuInfo, GpuKind, GpuReading, InterfaceCounters,
        MemoryReading, NetworkReading, Sampler, SourceSet, ThermalReading, VolumeInfo,
    };

    fn gpu(slot: u8, usage: Option<f32>, temperature: Option<f32>) -> GpuInfo {
        GpuInfo {
            slot,
            name: format!("GPU {slot}"),
            kind: GpuKind::Discrete,
            usage_pct: usage,
            vram_used_bytes: Some(2),
            vram_total_bytes: Some(8),
            temperature_c: temperature,
            clock_mhz: None,
            power_w: None,
            fan_rpm: None,
        }
    }

    fn probe_with_gpus(gpus: Vec<GpuInfo>) -> ProbeResult {
        ProbeResult {
            gpus,
            ..ProbeResult::default()
        }
    }

    fn volume(
        id: &str,
        system: bool,
        connected: bool,
        total: u64,
        free: Option<u64>,
    ) -> VolumeInfo {
        VolumeInfo {
            id: id.to_owned(),
            mount: "D:\\".to_owned(),
            name: "Data".to_owned(),
            system,
            connected,
            total_bytes: total,
            free_bytes: free,
            physical_disk: Some(0),
        }
    }

    fn labels(layout: &Layout) -> Vec<String> {
        layout.slots.iter().map(|s| s.label.clone()).collect()
    }

    fn of_module(layout: &Layout, module: Module) -> Vec<&LayoutSlot> {
        layout.slots.iter().filter(|s| s.module == module).collect()
    }

    /// The slot number of the layout slot with indicator id `indicator`.
    fn index_of(layout: &Layout, indicator: &str) -> usize {
        layout
            .slots
            .iter()
            .position(|slot| slot.indicator == indicator)
            .expect("indicator in the layout")
    }

    /// Text of a NUL-terminated fixed buffer.
    fn text(bytes: &[u8]) -> String {
        let end = bytes.iter().position(|&b| b == 0).unwrap_or(bytes.len());
        String::from_utf8_lossy(&bytes[..end]).into_owned()
    }

    #[test]
    fn default_layout_shows_the_visible_indicators_in_catalog_order() {
        // `style_windows` applies on Windows only in the notification area.
        let settings = Settings {
            display_mode: DisplayMode::Tray,
            ..Settings::default()
        };
        let layout = Layout::build(&settings, &ProbeResult::default(), true, true, 3);
        assert_eq!(layout.revision, 3);
        let ids: Vec<&str> = layout.slots.iter().map(|s| s.indicator.as_str()).collect();
        assert_eq!(ids, ["cpu", "gpu", "mem", "disk:0", "net.down", "net.up"]);
        assert_eq!(labels(&layout), ["CPU", "GPU", "MEM", "SSD", "DN", "UP"]);
        let styles: Vec<&str> = layout.slots.iter().map(|s| s.style.as_str()).collect();
        assert_eq!(
            styles,
            ["number", "number", "number", "bar", "number", "number"]
        );
        let numbers: Vec<u16> = layout.slots.iter().map(|s| s.slot).collect();
        assert_eq!(numbers, [0, 1, 2, 3, 4, 5]);
        assert!(layout.slots.iter().all(|s| s.gpu_slot.is_none()));
        assert_eq!(layout.slots[3].disk_slot, Some(0));
        assert!(layout.slots.iter().all(|s| s.alert_color));
    }

    #[test]
    fn unavailable_modules_are_left_out() {
        let probe = ProbeResult {
            memory: Err(Reason::UnsupportedOs),
            ..ProbeResult::default()
        };
        let layout = Layout::build(&Settings::default(), &probe, true, true, 1);
        assert!(!layout.slots.iter().any(|s| s.indicator == "mem"));
        assert_eq!(labels(&layout), ["CPU", "GPU", "SSD", "DN", "UP"]);
    }

    #[test]
    fn removed_battery_entry_is_ignored_by_the_layout() {
        // A settings file written before the battery indicator was removed still lists `bat`, visible.
        let mut settings = Settings::default();
        settings.indicators.push(IndicatorSetting {
            id: "bat".to_owned(),
            visible: true,
            ..IndicatorSetting::default()
        });
        let layout = Layout::build(&settings, &ProbeResult::default(), true, true, 1);
        assert!(!layout.slots.iter().any(|s| s.indicator == "bat"));
        assert_eq!(labels(&layout), ["CPU", "GPU", "MEM", "SSD", "DN", "UP"]);
    }

    #[test]
    fn macos_layout_takes_the_macos_styles() {
        let layout = Layout::build(
            &Settings::default(),
            &ProbeResult::default(),
            false,
            true,
            1,
        );
        let styles: Vec<&str> = layout.slots.iter().map(|s| s.style.as_str()).collect();
        assert_eq!(
            styles,
            ["chart", "chart", "chart", "read_write", "chart", "chart"]
        );
    }

    #[test]
    fn per_gpu_layout_has_one_slot_per_gpu_with_its_gpu_slot() {
        let settings = Settings {
            gpu_tray_mode: GpuTrayMode::PerGpu,
            ..Settings::default()
        };
        let probe = probe_with_gpus(vec![gpu(1, Some(80.0), None), gpu(0, Some(30.0), None)]);
        let layout = Layout::build(&settings, &probe, true, true, 1);
        let gpu_slots = of_module(&layout, Module::Gpu);
        let gpu_labels: Vec<&str> = gpu_slots.iter().map(|s| s.label.as_str()).collect();
        assert_eq!(gpu_labels, ["GPU0", "GPU1"]);
        let gpu_numbers: Vec<Option<u8>> = gpu_slots.iter().map(|s| s.gpu_slot).collect();
        assert_eq!(gpu_numbers, [Some(0), Some(1)]);
        assert!(gpu_slots.iter().all(|s| s.indicator == "gpu"));
    }

    #[test]
    fn busiest_layout_has_a_single_gpu_slot() {
        let probe = probe_with_gpus(vec![gpu(0, Some(30.0), None), gpu(1, Some(80.0), None)]);
        let layout = Layout::build(&Settings::default(), &probe, true, true, 1);
        let gpu_slots = of_module(&layout, Module::Gpu);
        assert_eq!(gpu_slots.len(), 1);
        assert_eq!(gpu_slots[0].label, "GPU");
        assert_eq!(gpu_slots[0].gpu_slot, None);
    }

    #[test]
    fn gtp_and_vram_are_single_slots_in_per_gpu_mode() {
        let mut settings = Settings {
            gpu_tray_mode: GpuTrayMode::PerGpu,
            ..Settings::default()
        };
        for item in settings.indicators.iter_mut() {
            if item.id == "gtp" || item.id == "vram" {
                item.visible = true;
            }
        }
        let probe = probe_with_gpus(vec![gpu(0, Some(30.0), None), gpu(1, Some(80.0), None)]);
        let layout = Layout::build(&settings, &probe, true, true, 1);
        assert_eq!(
            labels(&layout),
            ["CPU", "GPU0", "GPU1", "GTP", "VRAM", "MEM", "SSD", "DN", "UP"]
        );
    }

    #[test]
    fn disk_slots_take_their_labels_from_settings() {
        let mut settings = Settings::default();
        settings.disks.push(DiskSetting {
            slot: 1,
            id: "vol-d".to_owned(),
            label: "D:".to_owned(),
            ..DiskSetting::default()
        });
        settings.indicators.push(IndicatorSetting {
            id: "disk:1".to_owned(),
            visible: true,
            ..IndicatorSetting::default()
        });
        let layout = Layout::build(&settings, &ProbeResult::default(), true, true, 1);
        let disks = of_module(&layout, Module::Disk);
        let disk_labels: Vec<&str> = disks.iter().map(|s| s.label.as_str()).collect();
        assert_eq!(disk_labels, ["SSD", "D:"]);
        let disk_numbers: Vec<Option<u8>> = disks.iter().map(|s| s.disk_slot).collect();
        assert_eq!(disk_numbers, [Some(0), Some(1)]);
    }

    #[test]
    fn layout_json_has_the_contract_shape() {
        let layout = Layout {
            revision: 7,
            slots: vec![
                LayoutSlot {
                    slot: 0,
                    indicator: "cpu".to_owned(),
                    label: "CPU".to_owned(),
                    style: "number".to_owned(),
                    module: Module::Cpu,
                    gpu_slot: None,
                    alert_color: true,
                    disk_slot: None,
                    disk_id: None,
                },
                LayoutSlot {
                    slot: 1,
                    indicator: "gpu".to_owned(),
                    label: "GPU1".to_owned(),
                    style: "number".to_owned(),
                    module: Module::Gpu,
                    gpu_slot: Some(1),
                    alert_color: true,
                    disk_slot: None,
                    disk_id: None,
                },
            ],
        };
        assert_eq!(
            layout.to_json(),
            r#"{"layout_revision":7,"slots":[{"slot":0,"indicator":"cpu","label":"CPU","style":"number","module":"cpu","alert_color":true},{"slot":1,"indicator":"gpu","label":"GPU1","style":"number","module":"gpu","gpu_slot":1,"alert_color":true}]}"#
        );
    }

    #[test]
    fn disk_slots_take_the_resolved_volume_id_and_other_slots_have_none() {
        let mut settings = Settings::default();
        // Disk 1 names a volume that the probe lists; disk 2 names one that it does not.
        settings.disks.push(DiskSetting {
            slot: 1,
            id: "vol-d".to_owned(),
            label: "D:".to_owned(),
            ..DiskSetting::default()
        });
        settings.disks.push(DiskSetting {
            slot: 2,
            id: "vol-x".to_owned(),
            label: "X:".to_owned(),
            ..DiskSetting::default()
        });
        settings.indicators.push(IndicatorSetting {
            id: "disk:1".to_owned(),
            visible: true,
            ..IndicatorSetting::default()
        });
        settings.indicators.push(IndicatorSetting {
            id: "disk:2".to_owned(),
            visible: true,
            ..IndicatorSetting::default()
        });
        let probe = ProbeResult {
            volumes: vec![
                volume("vol-c", true, true, 1000, Some(400)),
                volume("vol-d", false, true, 2000, Some(500)),
            ],
            ..ProbeResult::default()
        };
        let layout = Layout::build(&settings, &probe, true, true, 1);

        // The empty id of disk 0 takes the system volume of the probe.
        let disk0 = &layout.slots[index_of(&layout, "disk:0")];
        assert_eq!(disk0.disk_id.as_deref(), Some("vol-c"));
        // An id that the probe lists keeps the probe's id.
        let disk1 = &layout.slots[index_of(&layout, "disk:1")];
        assert_eq!(disk1.disk_id.as_deref(), Some("vol-d"));
        // An id that the probe does not list keeps the setting's own id.
        let disk2 = &layout.slots[index_of(&layout, "disk:2")];
        assert_eq!(disk2.disk_id.as_deref(), Some("vol-x"));
        // Slots that are not disks have no disk id.
        assert!(layout
            .slots
            .iter()
            .filter(|slot| slot.module != Module::Disk)
            .all(|slot| slot.disk_id.is_none()));
    }

    #[test]
    fn layout_json_has_disk_id_only_on_disk_slots() {
        let layout = Layout {
            revision: 4,
            slots: vec![
                slot("cpu", Module::Cpu, "CPU"),
                LayoutSlot {
                    slot: 1,
                    disk_slot: Some(0),
                    disk_id: Some("vol-c".to_owned()),
                    ..slot("disk:0", Module::Disk, "SSD")
                },
            ],
        };
        // The cpu slot has no disk_id member; the disk slot has one, after alert_color.
        assert_eq!(
            layout.to_json(),
            r#"{"layout_revision":4,"slots":[{"slot":0,"indicator":"cpu","label":"CPU","style":"number","module":"cpu","alert_color":true},{"slot":1,"indicator":"disk:0","label":"SSD","style":"number","module":"disk","alert_color":true,"disk_id":"vol-c"}]}"#
        );
    }

    fn slot(indicator: &str, module: Module, label: &str) -> LayoutSlot {
        LayoutSlot {
            slot: 0,
            indicator: indicator.to_owned(),
            label: label.to_owned(),
            style: "number".to_owned(),
            module,
            gpu_slot: None,
            alert_color: true,
            disk_slot: None,
            disk_id: None,
        }
    }

    fn layout_of(slots: Vec<LayoutSlot>) -> Layout {
        Layout { revision: 1, slots }
    }

    /// One tick with the given settings and probe, on macOS; returns the readings.
    fn run_in(
        engine: &mut FrameEngine,
        settings: &Settings,
        probe: &ProbeResult,
        layout: &Layout,
        sample: &Sample,
        mono_ms: u64,
    ) -> Vec<VtReading> {
        run_on(engine, settings, probe, layout, sample, mono_ms, false)
    }

    /// One tick with the given settings and probe on the given platform; returns the readings.
    /// `os_windows` selects the Windows temperature scale of 20 to 100 degrees.
    fn run_on(
        engine: &mut FrameEngine,
        settings: &Settings,
        probe: &ProbeResult,
        layout: &Layout,
        sample: &Sample,
        mono_ms: u64,
        os_windows: bool,
    ) -> Vec<VtReading> {
        let locale = Locale::default();
        let input = FrameInput {
            settings,
            layout,
            sample,
            probe,
            mono_ms,
            locale: &locale,
            flags: 0,
            os_windows,
        };
        engine.compute(&input);
        engine.readings().to_vec()
    }

    /// One tick with the default settings and an empty probe.
    fn run(
        engine: &mut FrameEngine,
        layout: &Layout,
        sample: &Sample,
        mono_ms: u64,
    ) -> Vec<VtReading> {
        run_in(
            engine,
            &Settings::default(),
            &ProbeResult::default(),
            layout,
            sample,
            mono_ms,
        )
    }

    fn series_value(engine: &FrameEngine, key: &str) -> Option<f32> {
        engine
            .series_values()
            .iter()
            .find(|(name, _)| name == key)
            .map(|(_, value)| *value)
    }

    fn assert_close(actual: f32, expected: f32) {
        assert!(
            (actual - expected).abs() < 1e-3,
            "{actual} is not {expected}"
        );
    }

    fn cpu_sample(idle: u64, kernel: u64, user: u64) -> Sample {
        Sample {
            cpu: Some(Ok(CpuReading {
                idle_ticks: idle,
                kernel_ticks: kernel,
                user_ticks: user,
                cores: Vec::new(),
                frequency_mhz: None,
                max_frequency_mhz: None,
                class_frequency_mhz: Vec::new(),
            })),
            ..Sample::default()
        }
    }

    fn mem_sample(used: u64, total: u64) -> Sample {
        Sample {
            memory: Some(Ok(MemoryReading {
                total_bytes: total,
                used_bytes: used,
                available_bytes: total - used,
                cached_bytes: 0,
                commit_used_bytes: 0,
                commit_limit_bytes: 0,
                swap_used_bytes: 0,
                swap_total_bytes: 0,
            })),
            ..Sample::default()
        }
    }

    /// A network sample from `(interface id, received bytes)` pairs; sent bytes stay at 0.
    fn net_sample(interfaces: &[(u64, u64)]) -> Sample {
        Sample {
            network: Some(Ok(NetworkReading {
                interfaces: interfaces
                    .iter()
                    .map(|&(id, rx_bytes)| InterfaceCounters {
                        id,
                        rx_bytes,
                        tx_bytes: 0,
                    })
                    .collect(),
                connection: ConnectionKind::Ethernet,
                connected: true,
                interface_changed: false,
            })),
            ..Sample::default()
        }
    }

    fn thermal_sample(hottest_c: f32) -> Sample {
        Sample {
            thermal: Some(Ok(ThermalReading {
                hottest_c,
                zones: vec![hottest_c],
                zone_names: Vec::new(),
                zone_kinds: Vec::new(),
                cpu_c: None,
            })),
            ..Sample::default()
        }
    }

    #[test]
    fn vt_reading_is_64_bytes_with_the_header_offsets() {
        assert_eq!(size_of::<VtReading>(), 64);
        assert_eq!(std::mem::offset_of!(VtReading, value), 8);
        assert_eq!(std::mem::offset_of!(VtReading, level), 12);
        assert_eq!(std::mem::offset_of!(VtReading, columns), 16);
        assert_eq!(std::mem::offset_of!(VtReading, tray_text), 36);
        assert_eq!(std::mem::offset_of!(VtReading, long_text), 44);
    }

    #[test]
    fn frame_flag_constants_match_the_header() {
        assert_eq!(VT_FRAME_CAPABILITIES_CHANGED, 2);
        assert_eq!(VT_FRAME_STATE_DIRTY, 4);
    }

    #[test]
    fn the_reserved_flag_bit_one_is_never_set() {
        let layout = layout_of(vec![slot("cpu", Module::Cpu, "CPU")]);
        let settings = Settings::default();
        let probe = ProbeResult::default();
        let sample = cpu_sample(1000, 2000, 1000);
        let locale = Locale::default();
        let input = FrameInput {
            settings: &settings,
            layout: &layout,
            sample: &sample,
            probe: &probe,
            mono_ms: 0,
            locale: &locale,
            flags: u32::MAX,
            os_windows: false,
        };
        let mut engine = FrameEngine::new();
        engine.compute(&input);
        let expected = VT_FRAME_CAPABILITIES_CHANGED | VT_FRAME_STATE_DIRTY;
        assert_eq!(
            engine.frame().flags,
            expected,
            "the caller's flags keep only the defined bits"
        );
        engine.add_flags(u32::MAX);
        assert_eq!(
            engine.frame().flags,
            expected,
            "add_flags keeps only the defined bits"
        );
    }

    #[test]
    fn a_change_of_the_long_text_alone_counts_as_a_change() {
        let layout = layout_of(vec![slot("cpu", Module::Cpu, "CPU")]);
        let mut engine = FrameEngine::new();
        let previous = run(&mut engine, &layout, &cpu_sample(1000, 2000, 1000), 0)[0];
        assert!(
            !differs(&previous, &previous),
            "a reading does not differ from itself"
        );
        let mut current = previous;
        current.long_text = [0_u8; 20];
        current.long_text[..3].copy_from_slice(b"zzz");
        assert!(
            differs(&previous, &current),
            "the long text is part of the changed flag"
        );
    }

    #[test]
    fn cpu_usage_user_and_system_come_from_counter_deltas() {
        let layout = layout_of(vec![slot("cpu", Module::Cpu, "CPU")]);
        let mut engine = FrameEngine::new();
        let first = run(&mut engine, &layout, &cpu_sample(1000, 2000, 1000), 0);
        assert_close(first[0].value, 0.0);
        assert_eq!(first[0].state, 0);

        // Deltas: kernel+user 200, idle 50, kernel 100, user 100.
        let second = run(&mut engine, &layout, &cpu_sample(1050, 2100, 1100), 1000);
        assert_close(second[0].value, 75.0);
        assert_close(series_value(&engine, "cpu.user").unwrap(), 50.0);
        assert_close(series_value(&engine, "cpu.system").unwrap(), 25.0);
    }

    #[test]
    fn counter_decreases_keep_the_previous_value_and_never_go_negative() {
        let layout = layout_of(vec![slot("cpu", Module::Cpu, "CPU")]);
        let mut engine = FrameEngine::new();
        let ticks: [(u64, u64, u64); 6] = [
            (1000, 2000, 1000),
            (1050, 2100, 1100),
            // Every counter decreased: a reset.
            (10, 50, 5),
            (20, 70, 15),
            // Kernel plus user overflows: an absurd delta.
            (u64::MAX - 10, u64::MAX - 10, u64::MAX - 10),
            // A wrap from near u64::MAX back to small values.
            (4, 4, 4),
        ];
        let values: Vec<f32> = ticks
            .iter()
            .enumerate()
            .map(|(tick, &(idle, kernel, user))| {
                run(
                    &mut engine,
                    &layout,
                    &cpu_sample(idle, kernel, user),
                    tick as u64 * 1000,
                )[0]
                .value
            })
            .collect();
        assert_close(values[0], 0.0);
        assert_close(values[1], 75.0);
        assert_close(values[2], 75.0);
        assert_close(values[3], 200.0 / 3.0);
        assert_close(values[4], 200.0 / 3.0);
        assert_close(values[5], 200.0 / 3.0);
        assert!(values.iter().all(|v| (0.0..=100.0).contains(v)));
    }

    #[test]
    fn reset_counters_makes_the_first_tick_show_the_previous_value() {
        let layout = layout_of(vec![slot("cpu", Module::Cpu, "CPU")]);
        let mut engine = FrameEngine::new();
        run(&mut engine, &layout, &cpu_sample(1000, 2000, 1000), 0);
        let before = run(&mut engine, &layout, &cpu_sample(1050, 2100, 1100), 1000);
        assert_close(before[0].value, 75.0);

        engine.reset_counters();
        // Counters advanced while paused: no rate is computed, the previous value stays.
        let resumed = run(&mut engine, &layout, &cpu_sample(1100, 2200, 1200), 60_000);
        assert_close(resumed[0].value, 75.0);

        // The next tick is measured from the resumed counters: busy 100 of 150.
        let next = run(&mut engine, &layout, &cpu_sample(1150, 2300, 1250), 61_000);
        assert_close(next[0].value, 200.0 / 3.0);
    }

    #[test]
    fn the_first_tick_after_a_reset_records_no_rate_series_from_before_the_pause() {
        let settings = Settings::default();
        let volumes = vec![volume("vol-c", true, true, 1000, Some(400))];
        let probe = ProbeResult {
            volumes: volumes.clone(),
            ..ProbeResult::default()
        };
        let layout = Layout::build(&settings, &probe, true, true, 1);
        let sample = |used: u64, rx: u64, read: u64| {
            let mut sample = cpu_sample(1000 + used, 2000 + used, 1000 + used);
            sample.network = net_sample(&[(7, rx)]).network;
            sample.disk = Some(Ok(DiskReading {
                volumes: volumes.clone(),
                io: vec![vitalis_sensors::DiskIoCounters {
                    physical_disk: 0,
                    read_bytes: read,
                    write_bytes: 0,
                }],
            }));
            sample
        };
        let rates = [
            "cpu.user",
            "cpu.system",
            "net.rx",
            "net.tx",
            "disk.vol-c.read",
            "disk.vol-c.write",
        ];
        let mut engine = FrameEngine::new();
        run_in(&mut engine, &settings, &probe, &layout, &sample(0, 0, 0), 0);
        run_in(
            &mut engine,
            &settings,
            &probe,
            &layout,
            &sample(50, 5_000, 4_000),
            1000,
        );
        for key in rates {
            assert!(
                series_value(&engine, key).is_some(),
                "{key} before the pause"
            );
        }

        engine.reset_counters();
        run_in(
            &mut engine,
            &settings,
            &probe,
            &layout,
            &sample(100, 9_000, 9_000),
            60_000,
        );
        for key in rates {
            assert!(
                series_value(&engine, key).is_none(),
                "{key} on the first tick after the reset"
            );
        }
        // A level is not a rate: the used space of the volume is a fresh reading.
        assert!(series_value(&engine, "disk.vol-c.used").is_some());

        // The next tick is measured from the resumed counters, so the gap ends there.
        run_in(
            &mut engine,
            &settings,
            &probe,
            &layout,
            &sample(150, 10_000, 11_000),
            61_000,
        );
        for key in rates {
            assert!(
                series_value(&engine, key).is_some(),
                "{key} on the second tick"
            );
        }
        assert_close(series_value(&engine, "disk.vol-c.read").unwrap(), 2000.0);
    }

    #[test]
    fn network_rate_is_the_counter_delta_over_the_elapsed_time() {
        let mut fake = FakeSampler::new();
        fake.script_network_counters(7, &[(0, 0), (1_048_576, 0)]);
        let layout = layout_of(vec![
            slot("net.down", Module::Net, "DN"),
            slot("net.up", Module::Net, "UP"),
        ]);
        let mut engine = FrameEngine::new();
        run(
            &mut engine,
            &layout,
            &fake.sample(SourceSet::NETWORK, SourceSet::empty(), 0),
            0,
        );
        let readings = run(
            &mut engine,
            &layout,
            &fake.sample(SourceSet::NETWORK, SourceSet::empty(), 1000),
            1000,
        );
        assert_close(readings[0].value, 1_048_576.0);
        // The default unit of a network indicator is bit/s: 1 048 576 B/s is 8,4 Mbit/s.
        assert_eq!(text(&readings[0].long_text), "8,4 Mbit/s");
        assert_eq!(text(&readings[0].tray_text), "8");
        assert_eq!(readings[0].unit_letter, b'm');
        assert_eq!(readings[0].unit, Unit::BytesPerS.code());
        assert_eq!(readings[0].state, State::NoThresholds.code());
        assert_close(series_value(&engine, "net.rx").unwrap(), 1_048_576.0);
    }

    /// The reading of `net.down` after one second in which `rate` bytes arrived, with `unit` set as
    /// the `unit` member of that indicator (`None` leaves the member absent).
    fn net_down_reading(unit: Option<&str>, rate: u64) -> VtReading {
        let mut fake = FakeSampler::new();
        fake.script_network_counters(7, &[(0, 0), (rate, 0)]);
        let mut settings = Settings::default();
        let item = settings
            .indicators
            .iter_mut()
            .find(|item| item.id == "net.down")
            .expect("net.down");
        item.unit = unit.map(str::to_owned);
        let layout = layout_of(vec![slot("net.down", Module::Net, "DN")]);
        let probe = ProbeResult::default();
        let mut engine = FrameEngine::new();
        run_in(
            &mut engine,
            &settings,
            &probe,
            &layout,
            &fake.sample(SourceSet::NETWORK, SourceSet::empty(), 0),
            0,
        );
        let readings = run_in(
            &mut engine,
            &settings,
            &probe,
            &layout,
            &fake.sample(SourceSet::NETWORK, SourceSet::empty(), 1000),
            1000,
        );
        readings[0]
    }

    #[test]
    fn a_fixed_kib_unit_shows_the_number_of_kib_and_the_k_letter() {
        let reading = net_down_reading(Some("kib"), 25 * 1024);
        assert_eq!(text(&reading.tray_text), "25");
        assert_eq!(reading.unit_letter, b'K');
        assert_eq!(
            text(&reading.long_text),
            "25 KiB/s",
            "the long text keeps its unit"
        );
    }

    #[test]
    fn a_fixed_kib_unit_above_999_kib_falls_back_to_the_automatic_unit_for_that_tick() {
        // 1 MiB/s is 1024 KiB/s, four digits: the tray shows the automatic 1 M.
        let reading = net_down_reading(Some("kib"), 1_048_576);
        assert_eq!(text(&reading.tray_text), "1");
        assert_eq!(reading.unit_letter, b'M');
        assert_eq!(text(&reading.long_text), "1 MiB/s");
        // 999 KiB/s still fits and stays in KiB.
        let reading = net_down_reading(Some("kib"), 999 * 1024);
        assert_eq!(text(&reading.tray_text), "999");
        assert_eq!(reading.unit_letter, b'K');
    }

    #[test]
    fn a_fixed_mib_unit_shows_a_small_rate_as_zero_with_the_m_letter() {
        // 500 KiB/s is 0.49 MiB/s, which rounds to 0 like every small value of the automatic tray.
        let reading = net_down_reading(Some("mib"), 500 * 1024);
        assert_eq!(text(&reading.tray_text), "0");
        assert_eq!(reading.unit_letter, b'M');
        assert_eq!(
            text(&reading.long_text),
            "500 KiB/s",
            "the long text keeps its unit"
        );
    }

    #[test]
    fn a_bit_unit_shows_the_bit_rate_with_the_lowercase_letter() {
        // 25 KiB/s is 204 800 bit/s, which is 205 kbit/s: the tray shows 205 with `k`.
        let reading = net_down_reading(Some("bit"), 25 * 1024);
        assert_eq!(text(&reading.tray_text), "205");
        assert_eq!(reading.unit_letter, b'k');
        assert_eq!(text(&reading.long_text), "205 kbit/s");
        // 1 MiB/s is 8,4 Mbit/s: the tray shows 8 with `m`.
        let reading = net_down_reading(Some("bit"), 1_048_576);
        assert_eq!(text(&reading.tray_text), "8");
        assert_eq!(reading.unit_letter, b'm');
        assert_eq!(text(&reading.long_text), "8,4 Mbit/s");
    }

    #[test]
    fn the_automatic_unit_is_the_same_whether_absent_or_auto() {
        for rate in [25 * 1024, 1_048_576, 3 * 1_073_741_824u64] {
            let absent = net_down_reading(None, rate);
            let auto = net_down_reading(Some("auto"), rate);
            assert_eq!(absent.tray_text, auto.tray_text, "tray of {rate}");
            assert_eq!(absent.unit_letter, auto.unit_letter, "letter of {rate}");
        }
        // The automatic long text keeps the byte unit, with and without the member.
        let absent = net_down_reading(None, 25 * 1024);
        let auto = net_down_reading(Some("auto"), 25 * 1024);
        assert_eq!(text(&absent.long_text), "25 KiB/s", "absent member");
        assert_eq!(text(&auto.long_text), "25 KiB/s", "auto member");
    }

    #[test]
    fn network_rate_ignores_interfaces_whose_counter_decreased() {
        let layout = layout_of(vec![slot("net.down", Module::Net, "DN")]);
        let mut engine = FrameEngine::new();
        run(
            &mut engine,
            &layout,
            &net_sample(&[(1, 1000), (2, 5000)]),
            0,
        );
        // Interface 1 went backwards and is ignored; interface 2 gained 500 bytes in 1 s.
        let readings = run(
            &mut engine,
            &layout,
            &net_sample(&[(1, 500), (2, 5500)]),
            1000,
        );
        assert_close(readings[0].value, 500.0);
        // The default unit is bit/s: 500 B/s is 4 kbit/s.
        assert_eq!(text(&readings[0].long_text), "4 kbit/s");
    }

    #[test]
    fn changed_is_zero_for_identical_values_once_the_window_is_full() {
        let layout = layout_of(vec![slot("mem", Module::Mem, "MEM")]);
        let mut engine = FrameEngine::new();
        let mut flags = Vec::new();
        for tick in 0..6u64 {
            let readings = run(&mut engine, &layout, &mem_sample(50, 100), tick * 1000);
            flags.push(readings[0].changed);
        }
        assert_eq!(flags[0], 1, "the first frame always reports a change");
        assert_eq!(flags[5], 0, "five identical samples fill the columns");

        let changed = run(&mut engine, &layout, &mem_sample(51, 100), 6000);
        assert_eq!(changed[0].changed, 1);
    }

    #[test]
    fn a_new_layout_reports_every_slot_as_changed() {
        let slots = vec![slot("mem", Module::Mem, "MEM")];
        let mut engine = FrameEngine::new();
        let first = layout_of(slots.clone());
        for tick in 0..6u64 {
            run(&mut engine, &first, &mem_sample(50, 100), tick * 1000);
        }
        let second = Layout { revision: 2, slots };
        let readings = run(&mut engine, &second, &mem_sample(50, 100), 6000);
        assert_eq!(readings[0].changed, 1);
    }

    #[test]
    fn five_sample_columns_are_normalized_and_oldest_first() {
        let layout = layout_of(vec![slot("mem", Module::Mem, "MEM")]);
        let mut engine = FrameEngine::new();
        let mut readings = Vec::new();
        for (tick, used) in [10u64, 20, 30, 40, 50, 60].into_iter().enumerate() {
            readings = run(
                &mut engine,
                &layout,
                &mem_sample(used, 100),
                tick as u64 * 1000,
            );
        }
        for (actual, expected) in readings[0].columns.iter().zip([0.2, 0.3, 0.4, 0.5, 0.6]) {
            assert_close(*actual, expected);
        }
        assert_close(readings[0].level, 0.6);
    }

    #[test]
    fn temperature_level_and_columns_use_the_0_to_95_scale_on_macos() {
        let layout = layout_of(vec![slot("tmp", Module::Tmp, "TMP")]);
        let mut engine = FrameEngine::new();
        let readings = run(&mut engine, &layout, &thermal_sample(60.0), 0);
        assert_eq!(readings[0].unit, Unit::Celsius.code());
        assert_eq!(text(&readings[0].tray_text), "60");
        assert_eq!(text(&readings[0].long_text), "60°");
        assert_close(readings[0].level, 60.0 / 95.0);
        assert_close(readings[0].columns[4], 60.0 / 95.0);
        let cold = run(&mut engine, &layout, &thermal_sample(0.0), 1000);
        assert_close(cold[0].level, 0.0);
        let middle = run(&mut engine, &layout, &thermal_sample(47.5), 2000);
        assert_close(middle[0].level, 0.5);
        let hot = run(&mut engine, &layout, &thermal_sample(95.0), 3000);
        assert_close(hot[0].level, 1.0);
        let above = run(&mut engine, &layout, &thermal_sample(120.0), 4000);
        assert_close(above[0].level, 1.0);
    }

    #[test]
    fn tmp_reading_and_history_use_the_processor_temperature_when_the_platform_gives_one() {
        let layout = layout_of(vec![slot("tmp", Module::Tmp, "TMP")]);
        let mut engine = FrameEngine::new();
        let sample = Sample {
            thermal: Some(Ok(ThermalReading {
                hottest_c: 70.0,
                zones: vec![70.0, 52.0],
                zone_names: Vec::new(),
                zone_kinds: Vec::new(),
                cpu_c: Some(61.0),
            })),
            ..Sample::default()
        };
        let readings = run(&mut engine, &layout, &sample, 0);
        assert_close(readings[0].value, 61.0);
        let history = series_value(&engine, SERIES_TMP_MAX).expect("tmp.max is published");
        assert_close(history, 61.0);
    }

    #[test]
    fn the_temperature_scale_of_the_settings_maps_the_level_and_the_columns_on_macos() {
        let mut settings = Settings::default();
        let tmp = settings
            .indicators
            .iter_mut()
            .find(|item| item.id == "tmp")
            .expect("tmp is listed");
        tmp.scale_min_c = Some(20);
        tmp.scale_max_c = Some(80);
        let probe = ProbeResult::default();
        let layout = layout_of(vec![slot("tmp", Module::Tmp, "TMP")]);
        let mut engine = FrameEngine::new();
        let middle = run_in(
            &mut engine,
            &settings,
            &probe,
            &layout,
            &thermal_sample(50.0),
            0,
        );
        assert_close(middle[0].level, 0.5);
        assert_close(middle[0].columns[4], 0.5);
        let low = run_in(
            &mut engine,
            &settings,
            &probe,
            &layout,
            &thermal_sample(20.0),
            1000,
        );
        assert_close(low[0].level, 0.0);
        let high = run_in(
            &mut engine,
            &settings,
            &probe,
            &layout,
            &thermal_sample(80.0),
            2000,
        );
        assert_close(high[0].level, 1.0);
        let above = run_in(
            &mut engine,
            &settings,
            &probe,
            &layout,
            &thermal_sample(95.0),
            3000,
        );
        assert_close(above[0].level, 1.0);
        // Below the minimum, the level is clamped to 0 as well.
        let below = run_in(
            &mut engine,
            &settings,
            &probe,
            &layout,
            &thermal_sample(10.0),
            4000,
        );
        assert_close(below[0].level, 0.0);
    }

    #[test]
    fn windows_keeps_the_20_to_100_scale_whatever_the_settings_say() {
        let mut settings = Settings::default();
        let tmp = settings
            .indicators
            .iter_mut()
            .find(|item| item.id == "tmp")
            .expect("tmp is listed");
        tmp.scale_min_c = Some(0);
        tmp.scale_max_c = Some(50);
        let probe = ProbeResult::default();
        let layout = layout_of(vec![slot("tmp", Module::Tmp, "TMP")]);
        let mut engine = FrameEngine::new();
        // On a 0 to 50 scale 60 degrees would be full; on the Windows scale it is 0.5.
        let readings = run_on(
            &mut engine,
            &settings,
            &probe,
            &layout,
            &thermal_sample(60.0),
            0,
            true,
        );
        assert_close(readings[0].level, 0.5);
        assert_close(readings[0].columns[4], 0.5);
        let cold = run_on(
            &mut engine,
            &settings,
            &probe,
            &layout,
            &thermal_sample(20.0),
            1000,
            true,
        );
        assert_close(cold[0].level, 0.0);
    }

    #[test]
    fn the_gpu_temperature_uses_its_own_scale_on_macos_and_windows_keeps_20_to_100() {
        let mut settings = Settings::default();
        let gtp = settings
            .indicators
            .iter_mut()
            .find(|item| item.id == "gtp")
            .expect("gtp is listed");
        gtp.scale_min_c = Some(20);
        gtp.scale_max_c = Some(80);
        let own_scale = CelsiusScale {
            min: 20.0,
            max: 80.0,
        };
        assert_eq!(celsius_scale_of(&settings, "gtp", false), own_scale);
        assert_eq!(
            celsius_scale_of(&settings, "tmp", false),
            CelsiusScale {
                min: 0.0,
                max: 95.0,
            },
            "the temperature keeps its own default"
        );
        assert_eq!(
            celsius_scale_of(&settings, "gtp", true),
            CelsiusScale::WINDOWS
        );

        // The GPU temperature of 50 degrees: (50 - 20) / 60 on macOS, (50 - 20) / 80 on Windows.
        let sample = Sample {
            gpu: Some(Ok(GpuReading {
                gpus: vec![gpu(0, Some(30.0), Some(50.0))],
            })),
            ..Sample::default()
        };
        let layout = layout_of(vec![slot("gtp", Module::Gpu, "GTP")]);
        let probe = ProbeResult::default();
        let mut engine = FrameEngine::new();
        let macos = run_in(&mut engine, &settings, &probe, &layout, &sample, 0);
        assert_close(macos[0].level, 0.5);
        let windows = run_on(&mut engine, &settings, &probe, &layout, &sample, 1000, true);
        assert_close(windows[0].level, 0.375);
    }

    #[test]
    fn a_temperature_scale_on_an_indicator_without_one_is_not_used() {
        let mut settings = Settings::default();
        let mem = settings
            .indicators
            .iter_mut()
            .find(|item| item.id == "mem")
            .expect("mem is listed");
        mem.scale_min_c = Some(20);
        mem.scale_max_c = Some(80);
        assert_eq!(
            celsius_scale_of(&settings, "mem", false),
            CelsiusScale {
                min: 0.0,
                max: 95.0,
            }
        );
    }

    #[test]
    fn rate_columns_are_normalized_by_the_window_maximum() {
        let layout = layout_of(vec![slot("net.down", Module::Net, "DN")]);
        let mut engine = FrameEngine::new();
        run(&mut engine, &layout, &net_sample(&[(1, 0)]), 0);
        run(&mut engine, &layout, &net_sample(&[(1, 1024)]), 1000);
        // Rates 0, 1024 and 2048 bytes/s: the window maximum is 2048.
        let readings = run(&mut engine, &layout, &net_sample(&[(1, 3072)]), 2000);
        let expected = [0.0, 0.0, 0.0, 0.5, 1.0];
        for (actual, want) in readings[0].columns.iter().zip(expected) {
            assert_close(*actual, want);
        }
    }

    #[test]
    fn gpu_busiest_and_per_gpu_readings_map_to_their_gpu() {
        let sample = Sample {
            gpu: Some(Ok(GpuReading {
                gpus: vec![
                    gpu(0, Some(30.0), Some(60.0)),
                    gpu(1, Some(80.0), Some(70.0)),
                ],
            })),
            ..Sample::default()
        };
        let mut engine = FrameEngine::new();

        let busiest = layout_of(vec![slot("gpu", Module::Gpu, "GPU")]);
        assert_close(run(&mut engine, &busiest, &sample, 0)[0].value, 80.0);

        let per_gpu = Layout {
            revision: 2,
            slots: vec![
                LayoutSlot {
                    gpu_slot: Some(0),
                    ..slot("gpu", Module::Gpu, "GPU0")
                },
                LayoutSlot {
                    gpu_slot: Some(1),
                    ..slot("gpu", Module::Gpu, "GPU1")
                },
            ],
        };
        let readings = run(&mut engine, &per_gpu, &sample, 1000);
        assert_close(readings[0].value, 30.0);
        assert_close(readings[1].value, 80.0);
        assert_close(series_value(&engine, "gpu.0.usage").unwrap(), 30.0);
        assert_close(series_value(&engine, "gpu.1.temp").unwrap(), 70.0);

        // The hottest GPU gives GTP; both GPUs use 2 of 8 GiB, so VRAM is 25 %.
        let gtp = layout_of(vec![slot("gtp", Module::Gpu, "GTP")]);
        assert_close(run(&mut engine, &gtp, &sample, 2000)[0].value, 70.0);
        let vram = layout_of(vec![slot("vram", Module::Gpu, "VRAM")]);
        assert_close(run(&mut engine, &vram, &sample, 3000)[0].value, 25.0);
    }

    #[test]
    fn gtp_without_any_temperature_reports_driver_missing_field() {
        let sample = Sample {
            gpu: Some(Ok(GpuReading {
                gpus: vec![gpu(0, Some(30.0), None)],
            })),
            ..Sample::default()
        };
        let gtp = layout_of(vec![slot("gtp", Module::Gpu, "GTP")]);
        let readings = run(&mut FrameEngine::new(), &gtp, &sample, 0);
        assert_eq!(readings[0].state, State::Unavailable.code());
        assert_eq!(readings[0].reason, Reason::DriverMissingField.code());
    }

    #[test]
    fn disk_slots_map_the_empty_id_to_the_system_volume_and_others_by_id() {
        let mut settings = Settings::default();
        settings.disks.push(DiskSetting {
            slot: 1,
            id: "vol-d".to_owned(),
            label: "D:".to_owned(),
            ..DiskSetting::default()
        });
        settings.indicators.push(IndicatorSetting {
            id: "disk:1".to_owned(),
            visible: true,
            ..IndicatorSetting::default()
        });
        let volumes = vec![
            volume("vol-c", true, true, 1000, Some(400)),
            volume("vol-d", false, true, 2000, Some(500)),
        ];
        let probe = ProbeResult {
            volumes: volumes.clone(),
            ..ProbeResult::default()
        };
        let sample = Sample {
            disk: Some(Ok(DiskReading {
                volumes,
                io: Vec::new(),
            })),
            ..Sample::default()
        };
        let layout = Layout::build(&settings, &probe, true, true, 1);
        let mut engine = FrameEngine::new();
        let readings = run_in(&mut engine, &settings, &probe, &layout, &sample, 0);
        let disk0 = index_of(&layout, "disk:0");
        let disk1 = index_of(&layout, "disk:1");
        assert_close(readings[disk0].value, 60.0);
        // A percent level: 60 of 100.
        assert_close(readings[disk0].level, 0.6);
        assert_close(readings[disk1].value, 75.0);
        assert_eq!(usize::from(readings[disk1].slot), disk1);
        assert_close(series_value(&engine, "disk.vol-c.used").unwrap(), 60.0);
        assert_close(series_value(&engine, "disk.vol-d.used").unwrap(), 75.0);
    }

    #[test]
    fn a_disconnected_or_missing_volume_is_unavailable_with_disk_disconnected() {
        let mut settings = Settings::default();
        settings.disks.push(DiskSetting {
            slot: 1,
            id: "vol-d".to_owned(),
            label: "D:".to_owned(),
            ..DiskSetting::default()
        });
        settings.indicators.push(IndicatorSetting {
            id: "disk:1".to_owned(),
            visible: true,
            ..IndicatorSetting::default()
        });
        let probe = ProbeResult {
            volumes: vec![volume("vol-c", true, true, 1000, Some(400))],
            ..ProbeResult::default()
        };
        let layout = Layout::build(&settings, &probe, true, true, 1);
        let disconnected = Sample {
            disk: Some(Ok(DiskReading {
                volumes: vec![
                    volume("vol-c", true, true, 1000, Some(400)),
                    volume("vol-d", false, false, 2000, None),
                ],
                io: Vec::new(),
            })),
            ..Sample::default()
        };
        let missing = Sample {
            disk: Some(Ok(DiskReading {
                volumes: vec![volume("vol-c", true, true, 1000, Some(400))],
                io: Vec::new(),
            })),
            ..Sample::default()
        };
        for sample in [disconnected, missing] {
            let mut engine = FrameEngine::new();
            let readings = run_in(&mut engine, &settings, &probe, &layout, &sample, 0);
            let disk1 = &readings[index_of(&layout, "disk:1")];
            assert_eq!(disk1.state, State::Unavailable.code());
            assert_eq!(disk1.reason, Reason::DiskDisconnected.code());
            assert!(disk1.value.is_nan());
            assert_eq!(text(&disk1.tray_text), "\u{2014}");
        }
    }

    #[test]
    fn system_disk_series_sums_the_physical_disk_rates() {
        let settings = Settings::default();
        let volumes = vec![volume("vol-c", true, true, 1000, Some(400))];
        let probe = ProbeResult {
            volumes: volumes.clone(),
            ..ProbeResult::default()
        };
        let layout = Layout::build(&settings, &probe, true, true, 1);
        let disk = |read: u64| Sample {
            disk: Some(Ok(DiskReading {
                volumes: volumes.clone(),
                io: vec![
                    vitalis_sensors::DiskIoCounters {
                        physical_disk: 0,
                        read_bytes: read,
                        write_bytes: 0,
                    },
                    vitalis_sensors::DiskIoCounters {
                        physical_disk: 1,
                        read_bytes: 0,
                        write_bytes: 0,
                    },
                ],
            })),
            ..Sample::default()
        };
        let mut engine = FrameEngine::new();
        run_in(&mut engine, &settings, &probe, &layout, &disk(1000), 0);
        run_in(&mut engine, &settings, &probe, &layout, &disk(3000), 1000);
        assert_close(series_value(&engine, "disk.vol-c.read").unwrap(), 2000.0);
    }

    #[test]
    fn frame_flags_are_passed_through_from_the_input() {
        let settings = Settings::default();
        let probe = ProbeResult::default();
        let locale = Locale::default();
        let layout = layout_of(vec![slot("cpu", Module::Cpu, "CPU")]);
        let sample = Sample::default();
        let input = FrameInput {
            settings: &settings,
            layout: &layout,
            sample: &sample,
            probe: &probe,
            mono_ms: 0,
            locale: &locale,
            flags: VT_FRAME_STATE_DIRTY,
            os_windows: false,
        };
        let mut engine = FrameEngine::new();
        let frame = engine.compute(&input);
        assert_eq!(frame.flags, VT_FRAME_STATE_DIRTY);
        assert_eq!(frame.count, 1);
        assert_eq!(frame.layout_revision, 1);
    }

    #[test]
    fn alert_color_off_still_reports_the_state_of_a_slot() {
        // The alert color flag never changes the state code, so a slot with it off reports the same states.
        let mut settings = Settings::default();
        for item in settings.indicators.iter_mut() {
            if item.id == "tmp" {
                item.alert_color = false;
            }
        }
        let probe = ProbeResult::default();
        let layout = layout_of(vec![slot("tmp", Module::Tmp, "TMP")]);
        let mut engine = FrameEngine::new();
        let normal = run_in(
            &mut engine,
            &settings,
            &probe,
            &layout,
            &thermal_sample(70.0),
            0,
        );
        assert_eq!(normal[0].state, State::Normal.code());
        let warning = run_in(
            &mut engine,
            &settings,
            &probe,
            &layout,
            &thermal_sample(80.0),
            1000,
        );
        assert_eq!(warning[0].state, State::Warning.code());
        let critical = run_in(
            &mut engine,
            &settings,
            &probe,
            &layout,
            &thermal_sample(95.0),
            2000,
        );
        assert_eq!(critical[0].state, State::Critical.code());
        // 95 degrees is the top of the default 0 to 95 scale: 95 / 95.
        assert_close(critical[0].level, 1.0);
    }

    #[test]
    fn an_unavailable_source_gives_its_reason_and_dash_texts() {
        let layout = layout_of(vec![
            slot("cpu", Module::Cpu, "CPU"),
            slot("gpu", Module::Gpu, "GPU"),
        ]);
        let sample = Sample {
            cpu: Some(Err(Reason::NoSensor)),
            gpu: Some(Err(Reason::NoHardware)),
            ..Sample::default()
        };
        let readings = run(&mut FrameEngine::new(), &layout, &sample, 0);
        assert_eq!(readings[0].state, State::Unavailable.code());
        assert_eq!(readings[0].reason, Reason::NoSensor.code());
        assert!(readings[0].value.is_nan());
        assert_eq!(text(&readings[0].tray_text), "\u{2014}");
        assert_eq!(text(&readings[0].long_text), "\u{2014}");
        assert_eq!(readings[1].reason, Reason::NoHardware.code());
    }

    #[test]
    fn a_source_not_sampled_this_tick_keeps_the_previous_reading() {
        let layout = layout_of(vec![
            slot("mem", Module::Mem, "MEM"),
            slot("cpu", Module::Cpu, "CPU"),
        ]);
        let both = Sample {
            cpu: cpu_sample(1000, 2000, 1000).cpu,
            ..mem_sample(50, 100)
        };
        let mut engine = FrameEngine::new();
        let first = run(&mut engine, &layout, &both, 0);
        let second = run(&mut engine, &layout, &Sample::default(), 1000);
        for (now, before) in second.iter().zip(&first) {
            assert_eq!(now.changed, 0);
            assert_eq!(now.value.to_bits(), before.value.to_bits());
            assert_eq!(now.tray_text, before.tray_text);
        }
    }

    #[test]
    fn series_values_come_only_from_sources_sampled_this_tick() {
        let layout = layout_of(vec![slot("mem", Module::Mem, "MEM")]);
        let mut engine = FrameEngine::new();
        let sample = Sample {
            memory: Some(Ok(MemoryReading {
                total_bytes: 100,
                used_bytes: 50,
                available_bytes: 50,
                cached_bytes: 20,
                commit_used_bytes: 30,
                commit_limit_bytes: 60,
                swap_used_bytes: 0,
                swap_total_bytes: 0,
            })),
            ..Sample::default()
        };
        run(&mut engine, &layout, &sample, 0);
        assert_close(series_value(&engine, "mem.used").unwrap(), 50.0);
        assert_close(series_value(&engine, "mem.cached").unwrap(), 20.0);
        assert_close(series_value(&engine, "mem.commit").unwrap(), 50.0);
        assert!(series_value(&engine, "cpu.user").is_none());
        assert!(series_value(&engine, "net.rx").is_none());

        run(&mut engine, &layout, &Sample::default(), 1000);
        assert!(engine.series_values().is_empty());
    }

    #[test]
    fn frame_readings_pointer_points_at_the_readings() {
        let layout = layout_of(vec![
            slot("cpu", Module::Cpu, "CPU"),
            slot("mem", Module::Mem, "MEM"),
        ]);
        let settings = Settings::default();
        let probe = ProbeResult::default();
        let locale = Locale::default();
        let sample = mem_sample(50, 100);
        let input = FrameInput {
            settings: &settings,
            layout: &layout,
            sample: &sample,
            probe: &probe,
            mono_ms: 0,
            locale: &locale,
            flags: 0,
            os_windows: false,
        };
        let mut engine = FrameEngine::new();
        let frame = engine.compute(&input);
        let (revision, count, layout_revision, pointer) = (
            frame.revision,
            frame.count,
            frame.layout_revision,
            frame.readings,
        );
        assert_eq!(revision, 1);
        assert_eq!(count, 2);
        assert_eq!(layout_revision, 1);
        // SAFETY: the frame points at the engine's readings, which hold `count` items.
        let raw = unsafe { std::slice::from_raw_parts(pointer, count as usize) };
        assert_eq!(raw[1].slot, 1);
        assert_eq!(engine.compute(&input).revision, 2);
    }

    /// Settings whose indicator list is exactly `indicators`, each as `(id, visible, kept hidden)`.
    fn kept_settings(indicators: &[(&str, bool, bool)]) -> Settings {
        let mut settings = Settings::default();
        settings.fps.enabled = true;
        settings.latency.enabled = true;
        settings.indicators = indicators
            .iter()
            .map(|&(id, visible, keep_history_hidden)| IndicatorSetting {
                id: id.to_owned(),
                visible,
                keep_history_hidden,
                ..IndicatorSetting::default()
            })
            .collect();
        settings
    }

    fn keeps_key(settings: &Settings, key: &str) -> bool {
        let probe = ProbeResult::default();
        KeptHistory::of(settings, &probe, &[]).keeps(key)
    }

    /// Every indicator id the history gate knows, apart from the disk slots.
    const KEPT_IDS: [&str; 8] = [
        "cpu", "mem", "tmp", "net.down", "net.up", "gpu", "vram", "gtp",
    ];

    /// Checks that `key` is kept exactly when one of `owners` is visible or kept hidden, with the
    /// other indicators visible-off and not kept.
    fn assert_kept_by(key: &str, owners: &[&str]) {
        for id in KEPT_IDS {
            let expected = owners.contains(&id);
            let visible = kept_settings(&[(id, true, false)]);
            assert_eq!(
                keeps_key(&visible, key),
                expected,
                "{key} with {id} visible"
            );
            let hidden_kept = kept_settings(&[(id, false, true)]);
            assert_eq!(
                keeps_key(&hidden_kept, key),
                expected,
                "{key} with {id} hidden and kept"
            );
            let hidden = kept_settings(&[(id, false, false)]);
            assert!(!keeps_key(&hidden, key), "{key} with {id} hidden and free");
        }
        let nothing = kept_settings(&[]);
        assert!(!keeps_key(&nothing, key), "{key} with no indicator");
    }

    #[test]
    fn the_cpu_series_are_kept_by_the_cpu_indicator() {
        for key in [
            "cpu.user",
            "cpu.system",
            "cpu.freq",
            "cpu.freq.p",
            "cpu.freq.e",
            "cpu.class.p",
            "cpu.class.e",
        ] {
            assert_kept_by(key, &["cpu"]);
        }
    }

    #[test]
    fn the_memory_series_are_kept_by_the_mem_indicator() {
        for key in [
            "mem.used",
            "mem.app",
            "mem.cached",
            "mem.compressed",
            "mem.wired",
            "mem.commit",
            "mem.free",
            "mem.swap",
            "mem.pressure",
        ] {
            assert_kept_by(key, &["mem"]);
        }
    }

    #[test]
    fn the_memory_temperature_is_kept_by_mem_or_tmp() {
        assert_kept_by("mem.temp", &["mem", "tmp"]);
    }

    #[test]
    fn the_power_rails_are_kept_by_tmp_and_the_processor_rail_also_by_cpu() {
        for key in [
            "pwr.CPU Energy",
            "pwr.CPU Energy#2",
            "pwr.cpu:package",
            "pwr.cpu:package#3",
        ] {
            assert_kept_by(key, &["cpu", "tmp"]);
        }
        for key in ["pwr.GPU Energy", "pwr.cpu:dram", "pwr.CPU", "pwr.Package#2"] {
            assert_kept_by(key, &["tmp"]);
        }
        assert_kept_by("pwr.total", &["tmp"]);
        assert_kept_by("pwr.system", &["tmp"]);
    }

    #[test]
    fn the_hottest_temperature_is_kept_by_cpu_or_tmp() {
        assert_kept_by("tmp.max", &["cpu", "tmp"]);
    }

    #[test]
    fn zones_and_fans_are_kept_by_the_tmp_indicator() {
        assert_kept_by("tmp.zone.PCH", &["tmp"]);
        assert_kept_by("tmp.zone.Zone 1#2", &["tmp"]);
        assert_kept_by("fan.Fan 1", &["tmp"]);
        assert_kept_by("fan.Fan#3", &["tmp"]);
    }

    #[test]
    fn the_network_series_are_kept_by_the_net_indicators() {
        assert_kept_by("net.rx", &["net.down"]);
        assert_kept_by("net.tx", &["net.up"]);
        assert_kept_by("net.latency", &["net.down", "net.up"]);
        assert_kept_by("net.wifi_temp", &["net.down", "net.up", "tmp"]);
    }

    #[test]
    fn the_latency_is_kept_only_while_the_latency_reading_is_enabled() {
        let mut settings = kept_settings(&[("net.down", true, false)]);
        settings.latency.enabled = false;
        assert!(!keeps_key(&settings, "net.latency"));
        // The Wi-Fi temperature has no optional reading.
        assert!(keeps_key(&settings, "net.wifi_temp"));
    }

    #[test]
    fn the_gpu_series_are_kept_by_each_gpu_indicator() {
        let gpu_ids = ["gpu", "vram", "gtp"];
        assert_kept_by("gpu.0.usage", &["gpu"]);
        assert_kept_by("gpu.1.vram", &["vram"]);
        assert_kept_by("gpu.2.temp", &["gtp"]);
        for key in ["gpu.0.clock", "gpu.1.power", "gpu.3.fan", "gpu.fps"] {
            assert_kept_by(key, &gpu_ids);
        }
    }

    #[test]
    fn the_frame_rate_is_kept_only_while_the_fps_reading_is_enabled() {
        let mut settings = kept_settings(&[("gpu", true, false)]);
        settings.fps.enabled = false;
        assert!(!keeps_key(&settings, "gpu.fps"));
        settings.fps.enabled = true;
        assert!(keeps_key(&settings, "gpu.fps"));
    }

    #[test]
    fn a_disk_series_is_kept_by_the_indicator_of_its_slot() {
        let volumes = vec![
            volume("vol-c", true, true, 1000, Some(400)),
            volume("vol-d", false, true, 2000, Some(500)),
        ];
        let probe = ProbeResult {
            volumes: volumes.clone(),
            ..ProbeResult::default()
        };
        let mut settings = kept_settings(&[("disk:0", true, false), ("disk:1", false, false)]);
        settings.disks = vec![
            DiskSetting {
                slot: 0,
                id: "vol-c".to_owned(),
                label: "C:".to_owned(),
                ..DiskSetting::default()
            },
            DiskSetting {
                slot: 1,
                id: "vol-d".to_owned(),
                label: "D:".to_owned(),
                ..DiskSetting::default()
            },
        ];
        let kept = KeptHistory::of(&settings, &probe, &volumes);
        for field in ["used", "read", "write", "temp"] {
            assert!(kept.keeps(&format!("disk.vol-c.{field}")), "{field} of c");
            assert!(!kept.keeps(&format!("disk.vol-d.{field}")), "{field} of d");
            assert!(!kept.keeps(&format!("disk.vol-x.{field}")), "{field} of x");
        }
        assert!(!kept.keeps("disk.vol-c.health"));
        assert!(!kept.keeps("disk.vol-c"));
    }

    #[test]
    fn a_disk_without_an_indicator_entry_follows_the_default_of_keep_history_hidden() {
        // The gate keeps the series of a disk setting that has no `disk:<slot>` entry, as the default of
        // `keep_history_hidden` (on) says. The planner reads the disk sources of the indicators only, so such a
        // disk is sampled while the Disk panel is open and not in the background. This test fixes the gate side.
        let volumes = vec![volume("vol-c", true, true, 1000, Some(400))];
        let probe = ProbeResult {
            volumes: volumes.clone(),
            ..ProbeResult::default()
        };
        let mut settings = kept_settings(&[("cpu", true, false)]);
        settings.disks = vec![DiskSetting {
            slot: 0,
            id: "vol-c".to_owned(),
            label: "C:".to_owned(),
            ..DiskSetting::default()
        }];
        let kept = KeptHistory::of(&settings, &probe, &volumes);
        for field in ["used", "read", "write", "temp"] {
            assert!(kept.keeps(&format!("disk.vol-c.{field}")), "{field}");
        }
        // An entry that is hidden and not kept turns the disk off.
        settings.indicators.push(IndicatorSetting {
            id: "disk:0".to_owned(),
            visible: false,
            keep_history_hidden: false,
            ..IndicatorSetting::default()
        });
        let kept = KeptHistory::of(&settings, &probe, &volumes);
        assert!(!kept.keeps("disk.vol-c.read"));
    }

    #[test]
    fn a_volume_id_with_a_comma_gives_a_key_the_query_can_read() {
        // The fallback id `mount:<path>` holds the path, and the query splits its list on commas.
        let id = "mount:/Volumes/Backup, 2024";
        let volumes = vec![volume(id, false, true, 1000, Some(400))];
        let probe = ProbeResult {
            volumes: volumes.clone(),
            ..ProbeResult::default()
        };
        let mut settings = kept_settings(&[("disk:0", true, false)]);
        settings.disks = vec![DiskSetting {
            slot: 0,
            id: id.to_owned(),
            label: "Backup".to_owned(),
            ..DiskSetting::default()
        }];
        let key = series_disk(id, "read");
        assert!(!key.contains(','), "{key}");
        assert_eq!(key, "disk.mount:/Volumes/Backup_ 2024.read");
        assert!(KeptHistory::of(&settings, &probe, &volumes).keeps(&key));
        assert!(catalog::series_unit(&key).is_some());
    }

    #[test]
    fn unknown_series_keys_are_not_kept() {
        let all: Vec<(&str, bool, bool)> = KEPT_IDS.iter().map(|&id| (id, true, true)).collect();
        let settings = kept_settings(&all);
        for key in [
            "",
            "cpu",
            "cpu.usage",
            "cpu.freq.x",
            "cpu.class.x",
            "cpu.core.0",
            "mem",
            "tmp",
            "tmp.zone.",
            "tmp.zone",
            "tmp.other",
            "fan.",
            "fan",
            "pwr.",
            "pwr",
            "net.other",
            "gpu.0.bogus",
            "gpu.x.clock",
            "gpu.clock",
            "gpu.0",
            "disk.vol-c.bogus",
            "bat.level",
            "proc.cpu",
        ] {
            assert!(!keeps_key(&settings, key), "{key:?} must not be kept");
        }
    }

    /// The setting of the indicator `id`.
    fn setting_of<'a>(settings: &'a Settings, id: &str) -> &'a IndicatorSetting {
        settings
            .indicators
            .iter()
            .find(|item| item.id == id)
            .expect("the indicator has a setting")
    }

    #[test]
    fn taskbar_on_windows_shows_the_macos_style_of_each_indicator() {
        // The taskbar takes the macOS styles on Windows too: the CPU is a chart, not a number.
        let settings = Settings {
            display_mode: DisplayMode::Taskbar,
            ..Settings::default()
        };
        let layout = Layout::build(&settings, &ProbeResult::default(), true, true, 1);
        assert_eq!(layout.slots[index_of(&layout, "cpu")].style, "chart");
        for slot in &layout.slots {
            let item = setting_of(&settings, &slot.indicator);
            assert_eq!(slot.style, item.style_macos, "style of {}", slot.indicator);
        }
    }

    #[test]
    fn taskbar_without_taskbar_support_shows_the_windows_style_of_each_indicator() {
        // Windows 10 has no taskbar widget, so the tray runs even when the display mode is taskbar:
        // the CPU is a number there, as in the tray.
        let settings = Settings {
            display_mode: DisplayMode::Taskbar,
            ..Settings::default()
        };
        let layout = Layout::build(&settings, &ProbeResult::default(), true, false, 1);
        assert_eq!(layout.slots[index_of(&layout, "cpu")].style, "number");
        for slot in &layout.slots {
            let item = setting_of(&settings, &slot.indicator);
            assert_eq!(
                slot.style, item.style_windows,
                "style of {}",
                slot.indicator
            );
        }
    }

    #[test]
    fn tray_on_windows_shows_the_windows_style_of_each_indicator() {
        // The tray keeps the Windows styles: the CPU is a number there.
        let settings = Settings {
            display_mode: DisplayMode::Tray,
            ..Settings::default()
        };
        let layout = Layout::build(&settings, &ProbeResult::default(), true, true, 1);
        assert_eq!(layout.slots[index_of(&layout, "cpu")].style, "number");
        for slot in &layout.slots {
            let item = setting_of(&settings, &slot.indicator);
            assert_eq!(
                slot.style, item.style_windows,
                "style of {}",
                slot.indicator
            );
        }
    }

    #[test]
    fn macos_shows_the_macos_style_in_both_display_modes() {
        // macOS has one style per indicator, and the display mode does not change it.
        for display_mode in [DisplayMode::Tray, DisplayMode::Taskbar] {
            let settings = Settings {
                display_mode,
                ..Settings::default()
            };
            let layout = Layout::build(&settings, &ProbeResult::default(), false, true, 1);
            assert_eq!(layout.slots[index_of(&layout, "cpu")].style, "chart");
            for slot in &layout.slots {
                let item = setting_of(&settings, &slot.indicator);
                assert_eq!(slot.style, item.style_macos, "style of {}", slot.indicator);
            }
        }
    }
}
