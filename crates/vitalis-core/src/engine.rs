//! The core handle that the C ABI wraps: settings, sampling, frames, history, day totals and the
//! network logic, wired together (architecture Decisions 4, 6, 8 and 10 to 12).
//!
//! A [`Core`] belongs to one thread: the shell calls it from its tick thread only (architecture
//! Decision 4), and debug builds check that on every `&mut self` call. The core starts no thread.
//! [`Core::tick`] is the only call that samples; the other calls read or write what the last tick
//! left behind.
//!
//! Two roles share the type. The resident role samples, keeps the history and writes `state.json`
//! and `capabilities.json`. The settings role reads and writes `settings.json` and reads
//! `capabilities.json`; it never samples and never writes history or state (architecture
//! Decision 8). `settings_update` has no role check, so both roles can write `settings.json`;
//! `settings_reload` takes in a change that the other handle wrote.
//!
//! The core reads the system clock only where no time is passed in: when it starts (history file
//! stamp), when it answers the capabilities from its own probe, and for diagnostics raised outside
//! a tick. Every other time comes from the shell.

use std::fmt;
use std::fs;
use std::io;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

use vitalis_sensors::{ProbeResult, Sample, Sampler};

use crate::background::{self, HeldValues, HOLD_WINDOW_S};
use crate::capabilities;
use crate::catalog::Module;
use crate::diagnostics::{Diagnostics, Level};
use crate::format::Locale;
use crate::frame::{
    FrameEngine, FrameInput, KeptHistory, Layout, VtFrame, VtReading,
    VT_FRAME_CAPABILITIES_CHANGED, VT_FRAME_STATE_DIRTY,
};
use crate::history::query;
use crate::history::store::HistoryStore;
use crate::net::update;
use crate::panel::PanelState;
use crate::planner::Planner;
use crate::settings::{self, Settings, ValidationError};
use crate::totals::{self, DayTotals, NetToday, StateFile, StateRead, StateWriter};
use crate::version;

/// Monotonic time between two probes of the hardware, in milliseconds.
const REPROBE_INTERVAL_MS: u64 = 60_000;
/// Diagnostic events kept until the shell drains them.
const DIAGNOSTIC_CAPACITY: usize = 256;
/// Most series one `history_query` names. The catalog has 13 static series and a few per GPU and per
/// disk, so 64 is far above any panel's need; at 2,000 bars the response stays near 1 MiB.
const MAX_QUERY_SERIES: usize = 64;

/// Which process owns a core handle.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Role {
    /// Samples the hardware and owns the history file and `state.json`.
    Resident,
    /// Reads and writes `settings.json` and reads `capabilities.json`. Never samples.
    Settings,
}

/// Operating system of the shell. It selects `style_windows` or `style_macos` of each indicator.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Os {
    Windows,
    Macos,
}

/// Whether the monitor samples. The shell pauses on session lock, display off and suspend.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Activity {
    /// Sampling runs on each tick.
    Active,
    /// No sampling; the history records a gap.
    Paused,
}

/// Arguments of [`Core::new`].
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct CoreOptions {
    /// Per-user app data folder, which holds `settings.json`, `state.json`, `history.vtr` and
    /// `capabilities.json`.
    pub data_dir: PathBuf,
    /// Which process owns the handle.
    pub role: Role,
    /// Decimal separator of the numbers, for example `,`. The first character is used.
    pub decimal_sep: String,
    /// Group (thousands) separator of the numbers, for example `.`. The first character is used.
    pub group_sep: String,
    /// Operating system of the shell.
    pub os: Os,
    /// Windows only: whether the system has the taskbar mode (Windows 11). With `false`, the
    /// layout keeps the Windows chart styles even when `display_mode` is `taskbar`.
    pub taskbar_supported: bool,
}

/// Errors of the core calls. The FFI maps each variant to a `VtStatus` code.
#[derive(Debug, Clone, PartialEq)]
pub enum CoreError {
    /// The caller passed something the core cannot use.
    InvalidArgument(String),
    /// A settings patch breaks a rule. The error names the field.
    Validation(ValidationError),
    /// A file could not be read, written or parsed.
    Io(String),
    /// The call does not exist for this role or this state.
    Unsupported,
}

impl fmt::Display for CoreError {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            CoreError::InvalidArgument(message) => write!(formatter, "invalid argument: {message}"),
            CoreError::Validation(error) => write!(formatter, "invalid settings: {error}"),
            CoreError::Io(message) => write!(formatter, "I/O error: {message}"),
            CoreError::Unsupported => formatter.write_str("not supported by this role"),
        }
    }
}

impl std::error::Error for CoreError {}

/// One core handle. See the module documentation for the threading rule and the roles.
pub struct Core {
    role: Role,
    data_dir: PathBuf,
    os_windows: bool,
    taskbar_supported: bool,
    locale: Locale,
    settings: Settings,
    /// `false` while `settings.json` cannot be read. Nothing is stored until a reload reads it.
    settings_readable: bool,
    /// Set when the settings changed. The next tick gives the sampler the latency target and the
    /// frame-rate flag.
    sampler_settings_stale: bool,
    state: StateFile,
    state_writer: StateWriter,
    diagnostics: Diagnostics,
    open_panel: Option<Module>,
    paused: bool,
    closed: bool,
    /// Wall-clock time of the last tick. Pause and close stamp their writes with it.
    last_wall_ms: Option<i64>,
    /// The state that only the resident role keeps; `None` for the settings role.
    runtime: Option<Runtime>,
    /// The thread that created the handle. Debug builds check it on every `&mut self` call.
    #[cfg(debug_assertions)]
    owner: std::thread::ThreadId,
}

/// The state of a resident handle.
struct Runtime {
    sampler: Box<dyn Sampler>,
    planner: Planner,
    engine: FrameEngine,
    /// The last probe of the hardware.
    probe: ProbeResult,
    layout: Layout,
    /// `None` when the history file could not be opened. The core then runs without history.
    history: Option<HistoryStore>,
    totals: DayTotals,
    /// Monotonic time of the last probe.
    last_probe_ms: Option<u64>,
    /// Set by [`Core::notify_volume_change`]. The next tick probes the hardware.
    reprobe_requested: bool,
    /// The sample of the last tick, kept for the panel details.
    last_sample: Option<Sample>,
    /// What the panel details keep between ticks (see [`crate::panel`]).
    panel: PanelState,
    /// The last recorded value of each kept series across a background interval above 10 s.
    held: HeldValues,
    /// True when the last tick reported that the per-process network session failed to start (ADR 0009). The
    /// diagnostic is written when this becomes true, not on every tick.
    net_processes_failed: bool,
}

impl Runtime {
    /// True when the hardware is probed on this tick: a notice came in, the interval has passed, or
    /// the monotonic clock went back. The first tick only starts the interval, because `new` has
    /// just probed.
    fn probe_due(&mut self, mono_ms: u64) -> bool {
        let timed = match self.last_probe_ms {
            None => {
                self.last_probe_ms = Some(mono_ms);
                false
            }
            Some(last) => mono_ms < last || mono_ms - last >= REPROBE_INTERVAL_MS,
        };
        let due = timed || self.reprobe_requested;
        if due {
            self.last_probe_ms = Some(mono_ms);
            self.reprobe_requested = false;
        }
        due
    }
}

impl Core {
    /// Creates a core on `options.data_dir`.
    ///
    /// The resident role needs a sampler, and it loads `settings.json` and `state.json`, probes the
    /// sampler, writes `capabilities.json` and opens the history file. A damaged history file is
    /// moved aside and reported as a diagnostic. A history file that cannot be opened at all leaves
    /// the core without history. The settings role takes no sampler; one passed in is ignored.
    pub fn new(options: CoreOptions, sampler: Option<Box<dyn Sampler>>) -> Result<Core, CoreError> {
        let sampler = match (options.role, sampler) {
            (Role::Resident, None) => {
                return Err(CoreError::InvalidArgument(
                    "the resident role needs a sampler".to_string(),
                ))
            }
            (Role::Resident, sampler) => sampler,
            (Role::Settings, _) => None,
        };
        let now = system_now_ms();
        let loaded = settings::load(&options.data_dir);
        let mut diagnostics = Diagnostics::new(DIAGNOSTIC_CAPACITY);
        record_settings_read(&mut diagnostics, &loaded, now);
        let mut core = Core {
            role: options.role,
            data_dir: options.data_dir,
            os_windows: options.os == Os::Windows,
            taskbar_supported: options.taskbar_supported,
            locale: Locale::from_strs(&options.decimal_sep, &options.group_sep),
            settings: loaded.settings,
            settings_readable: !loaded.unreadable,
            sampler_settings_stale: true,
            state: StateFile::default(),
            state_writer: StateWriter::default(),
            diagnostics,
            open_panel: None,
            paused: false,
            closed: false,
            last_wall_ms: None,
            runtime: None,
            #[cfg(debug_assertions)]
            owner: std::thread::current().id(),
        };
        if let Some(sampler) = sampler {
            let read = StateFile::read(&core.data_dir);
            core.adopt_state_read(read, now);
            core.runtime = Some(core.start_runtime(sampler, now));
        }
        Ok(core)
    }

    /// Takes what reading `state.json` found. A damaged file that could not be moved aside is
    /// reported. A file that cannot be read, or that has another schema, is kept: the writes are
    /// blocked until a write reads it again (see [`persist`]).
    fn adopt_state_read(&mut self, read: StateRead, now_ms: i64) {
        match read {
            StateRead::Loaded(state) => self.state = state,
            StateRead::Missing | StateRead::Corrupt { moved: true } => {}
            StateRead::Corrupt { moved: false } => self.diagnostics.record(
                Level::Warn,
                "state_corrupt_not_moved",
                "state.json was invalid and could not be moved to state.json.corrupt; the next write replaces it",
                now_ms,
            ),
            StateRead::Unreadable => {
                self.diagnostics.record(
                    Level::Error,
                    "state_unreadable",
                    "state.json could not be read; it is not written until a read succeeds",
                    now_ms,
                );
                self.state_writer.block();
            }
            StateRead::UnknownSchema => {
                self.diagnostics.record(
                    Level::Warn,
                    "state_unknown_schema",
                    "state.json has a schema this version does not know; it is kept and not written",
                    now_ms,
                );
                self.state_writer.block();
            }
        }
    }

    /// Builds the resident state: probes the sampler, writes `capabilities.json`, lays out the
    /// slots and opens the history file.
    fn start_runtime(&mut self, mut sampler: Box<dyn Sampler>, now_ms: i64) -> Runtime {
        let probe = sampler.probe();
        write_capabilities(&self.data_dir, &probe, now_ms, &mut self.diagnostics);
        let layout = Layout::build(
            &self.settings,
            &probe,
            self.os_windows,
            self.taskbar_supported,
            1,
        );
        let history = match HistoryStore::open(&self.data_dir, unix_seconds(now_ms)) {
            Ok((store, moved_corrupt)) => {
                if moved_corrupt {
                    self.diagnostics.record(
                        Level::Warn,
                        "history_corrupt",
                        "history.vtr was damaged and moved to history.vtr.corrupt; a new file was started",
                        now_ms,
                    );
                }
                Some(store)
            }
            Err(error) => {
                self.diagnostics.record(
                    Level::Error,
                    "history_unavailable",
                    &format!("history.vtr could not be opened: {error}"),
                    now_ms,
                );
                None
            }
        };
        Runtime {
            sampler,
            planner: Planner::new(),
            engine: FrameEngine::new(),
            probe,
            layout,
            history,
            totals: DayTotals::from_state(self.state.net_today.clone()),
            last_probe_ms: None,
            reprobe_requested: false,
            last_sample: None,
            panel: PanelState::default(),
            held: HeldValues::new(),
            net_processes_failed: false,
        }
    }

    /// Samples what the planner selects and returns the frame for it.
    ///
    /// Every 60 seconds of monotonic time, and after a volume notice, the hardware is probed again.
    /// A change rewrites `capabilities.json`, sets `VT_FRAME_CAPABILITIES_CHANGED` for this frame
    /// and rebuilds the layout. Recorded series go to the history file and network deltas to the
    /// day totals; the history and `state.json` are written when they are due.
    ///
    /// While paused the call returns the last frame and samples nothing, as documented for
    /// `vt_tick` in `include/vitalis_core.h`. The settings role returns [`CoreError::Unsupported`]. The frame stays valid until the
    /// next call.
    pub fn tick(
        &mut self,
        mono_ms: u64,
        wall_ms: i64,
        utc_offset_min: i32,
    ) -> Result<&VtFrame, CoreError> {
        self.assert_owner_thread();
        self.ensure_open()?;
        let Some(rt) = self.runtime.as_mut() else {
            return Err(CoreError::Unsupported);
        };
        if self.paused {
            return Ok(rt.engine.frame());
        }
        self.last_wall_ms = Some(wall_ms);

        if std::mem::take(&mut self.sampler_settings_stale) {
            rt.sampler.set_latency_target(&self.settings.latency.target);
            rt.sampler.set_fps_enabled(self.settings.fps.enabled);
            rt.sampler
                .set_process_rows(self.settings.process_rows as usize);
        }
        let plan = rt.planner.plan(&self.settings, self.open_panel, mono_ms);
        let sample = rt.sampler.sample(plan.read, plan.keep, mono_ms);

        let mut flags = 0;
        if rt.probe_due(mono_ms) {
            flags |= reprobe(
                rt,
                &self.settings,
                self.os_windows,
                self.taskbar_supported,
                &self.data_dir,
                &mut self.diagnostics,
                wall_ms,
            );
        }

        let input = FrameInput {
            settings: &self.settings,
            layout: &rt.layout,
            sample: &sample,
            probe: &rt.probe,
            mono_ms,
            locale: &self.locale,
            flags,
            os_windows: self.os_windows,
        };
        rt.engine.compute(&input);

        let wall_s = wall_ms.div_euclid(1000);
        if let Some(history) = rt.history.as_mut() {
            // FR-022d: a panel-only source can publish the series of a hidden indicator. Only the
            // series of a visible or kept indicator are recorded.
            let disk_volumes = match sample.disk.as_ref() {
                Some(Ok(reading)) => reading.volumes.as_slice(),
                _ => &[],
            };
            let kept = KeptHistory::of(&self.settings, &rt.probe, disk_volumes);
            // A background read cadence that can leave a 10 s bucket empty (an interval above 10 s, or a
            // tick period that lets a read land late) holds the last value of each series across the
            // gap (FR-022b). Series that an indicator reads on every tick are published on every tick
            // and the hold adds nothing to them. The last values are observed on every tick, so a
            // change of the interval at run time has a value to hold at once. The window of the next
            // read is left to that read: it records the real sample and the hold adds no second one.
            let interval_s = self.settings.history_interval_s;
            let tick_s = self.settings.update_interval_s;
            let fill = background::hold_needed(interval_s, tick_s)
                && !plan.keep.is_empty()
                && !rt
                    .planner
                    .next_background_ms(&self.settings)
                    .is_some_and(|due_ms| {
                        background::next_read_window(
                            due_ms,
                            mono_ms,
                            wall_s,
                            u64::from(tick_s) * 1_000,
                        ) == wall_s.div_euclid(i64::from(HOLD_WINDOW_S))
                    });
            record_series(
                history,
                &mut rt.held,
                rt.engine.series_values(),
                &|series: &str| kept.keeps(series),
                RecordTick {
                    wall_s,
                    mono_ms,
                    hold_span_ms: background::hold_span_ms(interval_s, tick_s),
                    fill,
                },
            );
            if history.should_flush(wall_s) {
                if let Err(error) = history.flush(wall_s) {
                    self.diagnostics.record(
                        Level::Warn,
                        "history_write_failed",
                        &error.to_string(),
                        wall_ms,
                    );
                }
            }
        }

        if sample
            .network
            .as_ref()
            .is_some_and(|reading| reading.is_ok())
        {
            let (rx, tx) = rt.engine.net_delta_bytes();
            let rolled = rt.totals.add(rx, tx, wall_ms, utc_offset_min);
            if rolled || rx > 0 || tx > 0 {
                self.state_writer.mark_dirty();
            }
        }

        if self.state_writer.should_write(wall_ms) {
            if let Err(error) = persist(
                &mut self.state,
                &mut self.state_writer,
                &rt.totals,
                &self.data_dir,
                wall_ms,
            ) {
                self.diagnostics.record(
                    Level::Warn,
                    "state_write_failed",
                    &error.to_string(),
                    wall_ms,
                );
            }
        }
        rt.panel.observe(&sample);

        // A session that fails with `UnsupportedOs` is logged once, when the failure begins (ADR 0009).
        // The list shows nothing for it, so the log is the only trace. Only that reason is logged here:
        // `NeedsElevation` is the normal case and is not logged, and no other reason is matched.
        let net_processes_failed = matches!(
            sample.net_processes,
            Some(Err(vitalis_sensors::Reason::UnsupportedOs))
        );
        if net_processes_failed && !rt.net_processes_failed {
            self.diagnostics.record(
                Level::Warn,
                "net_processes_failed",
                "The per-process network session could not start or stopped; the process list is not shown",
                wall_ms,
            );
        }
        rt.net_processes_failed = net_processes_failed;
        rt.last_sample = Some(sample);
        if self.state_writer.is_dirty() {
            rt.engine.add_flags(VT_FRAME_STATE_DIRTY);
        }
        Ok(rt.engine.frame())
    }

    /// Pauses or resumes sampling.
    ///
    /// Pausing flushes the history and the state, records a gap in the history from the last tick on,
    /// and tells the sampler to stop its optional readings (for example the latency probe). Resuming
    /// drops the previous counters, so the first tick after it shows no rate spike, and then samples
    /// normally: there is no catch-up.
    pub fn set_activity(&mut self, activity: Activity) {
        self.assert_owner_thread();
        match activity {
            Activity::Paused => {
                if !self.paused {
                    self.paused = true;
                    self.flush_for_pause();
                }
            }
            Activity::Active => {
                if self.paused {
                    self.paused = false;
                    if let Some(rt) = self.runtime.as_mut() {
                        rt.engine.reset_counters();
                        rt.panel.reset_cores();
                        // The pause released the kept sources: read the history sources on the first
                        // tick, so a delta source sets its baseline at once instead of at the next
                        // interval.
                        rt.planner.request_background();
                    }
                }
            }
        }
    }

    /// Stops the optional readings, writes the history gap and flushes the history and the state, for a
    /// pause. It runs once per pause, from the transition in [`Core::set_activity`].
    fn flush_for_pause(&mut self) {
        let Some(rt) = self.runtime.as_mut() else {
            return;
        };
        // Paused ticks sample nothing, so a probe left running here would run until the next resume.
        rt.sampler.suspend_optional();
        // A held value must not draw across a pause: the gap stays a gap (FR-017).
        rt.held.clear();
        let wall_ms = self.last_wall_ms.unwrap_or(0);
        let wall_s = wall_ms.div_euclid(1000);
        if let Some(history) = rt.history.as_mut() {
            if self.last_wall_ms.is_some() {
                history.mark_gap(wall_s);
            }
            if let Err(error) = history.flush(wall_s) {
                self.diagnostics.record(
                    Level::Warn,
                    "history_write_failed",
                    &error.to_string(),
                    wall_ms,
                );
            }
        }
        if self.state_writer.is_dirty() {
            if let Err(error) = persist(
                &mut self.state,
                &mut self.state_writer,
                &rt.totals,
                &self.data_dir,
                wall_ms,
            ) {
                self.diagnostics.record(
                    Level::Warn,
                    "state_write_failed",
                    &error.to_string(),
                    wall_ms,
                );
            }
        }
    }

    /// Sets the open panel, or `None` when no panel is open. The next tick adds the sources that the
    /// panel needs and drops them when it closes.
    pub fn set_panel(&mut self, panel: Option<Module>) {
        self.assert_owner_thread();
        if panel != self.open_panel {
            // Per-core counters from another panel's ticks are stale: the CPU kinds start again.
            if let Some(rt) = self.runtime.as_mut() {
                rt.panel.reset_cores();
            }
        }
        self.open_panel = panel;
    }

    /// The open panel, or `None` when no panel is open.
    pub fn open_panel(&self) -> Option<Module> {
        self.open_panel
    }

    /// The sample of the last tick, for the panel details. `None` before the first tick and for the
    /// settings role.
    pub(crate) fn last_sample(&self) -> Option<&Sample> {
        self.runtime.as_ref()?.last_sample.as_ref()
    }

    /// The last probe of the hardware, for the panel details. `None` for the settings role.
    pub(crate) fn last_probe(&self) -> Option<&ProbeResult> {
        self.runtime.as_ref().map(|rt| &rt.probe)
    }

    /// What the panel details keep between ticks. `None` for the settings role.
    pub(crate) fn panel_state(&self) -> Option<&PanelState> {
        self.runtime.as_ref().map(|rt| &rt.panel)
    }

    /// The settings in use, for the panel details.
    /// True when the handle runs on Windows. The panels use it where the two systems differ, for example the processor temperature.
    pub(crate) fn os_is_windows(&self) -> bool {
        self.os_windows
    }

    pub(crate) fn current_settings(&self) -> &Settings {
        &self.settings
    }

    /// The number locale in use, for the panel details.
    pub(crate) fn current_locale(&self) -> &Locale {
        &self.locale
    }

    /// The value the frame computed last for a history key such as `cpu.user`. It is kept when the
    /// source was not sampled in the last tick. `None` for the settings role.
    pub(crate) fn last_series_value(&self, key: &str) -> Option<f32> {
        self.runtime.as_ref()?.engine.last_value(key)
    }

    /// The network traffic of the current local day. `None` for the settings role.
    pub(crate) fn day_totals(&self) -> Option<NetToday> {
        self.runtime.as_ref().map(|rt| rt.totals.today())
    }

    /// Sets the decimal and group separators of the numbers. The first character of each is used.
    pub fn set_locale(&mut self, decimal_sep: &str, group_sep: &str) {
        self.assert_owner_thread();
        self.locale = Locale::from_strs(decimal_sep, group_sep);
    }

    /// Notes that a volume arrived or left. The next tick probes the hardware and requests disk
    /// space.
    pub fn notify_volume_change(&mut self) {
        self.assert_owner_thread();
        if let Some(rt) = self.runtime.as_mut() {
            rt.planner.notify_volume_change();
            rt.reprobe_requested = true;
        }
    }

    /// The `vt_layout` JSON of the current layout. The settings role has no layout and gets an empty
    /// one.
    pub fn layout_json(&self) -> String {
        match self.runtime.as_ref() {
            Some(rt) => rt.layout.to_json(),
            None => Layout {
                revision: 0,
                slots: Vec::new(),
            }
            .to_json(),
        }
    }

    /// The layout revision. It changes whenever the slots or their labels change.
    pub fn layout_revision(&self) -> u32 {
        self.runtime.as_ref().map_or(0, |rt| rt.layout.revision)
    }

    /// The readings of the last frame, one per layout slot, in slot order.
    pub fn readings(&self) -> &[VtReading] {
        match self.runtime.as_ref() {
            Some(rt) => rt.engine.readings(),
            None => &[],
        }
    }

    /// The full settings as JSON, including the members this version does not know.
    pub fn settings_json(&self) -> String {
        serde_json::to_string(&self.settings).unwrap_or_else(|_| "{}".to_string())
    }

    /// Applies a JSON merge patch to the settings, validates the result, writes `settings.json` and
    /// takes the new settings.
    ///
    /// A rejected patch returns [`CoreError::Validation`] and leaves the memory and the file
    /// unchanged. A success rebuilds the layout (revision plus one, resident role) and pushes the
    /// latency and frame-rate settings to the sampler on the next tick.
    ///
    /// While `settings.json` cannot be read the call fails with [`CoreError::Io`] and writes
    /// nothing, because a store would replace a file the handle cannot see. See
    /// [`Core::settings_reload`].
    pub fn settings_update(&mut self, patch_json: &str) -> Result<(), CoreError> {
        self.assert_owner_thread();
        self.ensure_open()?;
        if !self.settings_readable {
            return Err(CoreError::Io(
                "settings.json cannot be read; nothing is written until a reload".to_string(),
            ));
        }
        let updated =
            settings::apply_patch(&self.settings, patch_json).map_err(CoreError::Validation)?;
        settings::store(&self.data_dir, &updated)
            .map_err(|error| CoreError::Io(error.to_string()))?;
        self.adopt_settings(updated);
        Ok(())
    }

    /// Reloads `settings.json`, which the settings role may have written. The layout is rebuilt, and
    /// its revision goes up, only when the content differs. A file that cannot be read keeps the
    /// settings in use, records a diagnostic and blocks the writes until a reload reads it.
    pub fn settings_reload(&mut self) {
        self.assert_owner_thread();
        let loaded = settings::load(&self.data_dir);
        record_settings_read(&mut self.diagnostics, &loaded, system_now_ms());
        self.settings_readable = !loaded.unreadable;
        if !loaded.unreadable && loaded.settings != self.settings {
            self.adopt_settings(loaded.settings);
        }
    }

    /// Takes new settings in memory and rebuilds the layout of a resident handle.
    fn adopt_settings(&mut self, updated: Settings) {
        self.settings = updated;
        self.sampler_settings_stale = true;
        if let Some(rt) = self.runtime.as_mut() {
            rebuild_layout(rt, &self.settings, self.os_windows, self.taskbar_supported);
        }
    }

    /// The capabilities JSON: `capabilities.json` as the resident process wrote it, when it can be
    /// read and parsed.
    ///
    /// A resident handle has probed the hardware, so when the file is missing, unreadable or invalid
    /// it answers from that probe, which the file only copies. A settings handle has no probe: without
    /// a valid file it fails with [`CoreError::Io`], and the shells read that as "unknown", never as
    /// "unavailable".
    pub fn capabilities_json(&self) -> Result<String, CoreError> {
        let file = fs::read_to_string(self.data_dir.join(capabilities::CAPABILITIES_FILE))
            .map_err(|error| error.to_string())
            .and_then(|text| {
                capabilities::parse(&text)?;
                Ok(text)
            });
        match (file, &self.runtime) {
            (Ok(text), _) => Ok(text),
            (Err(_), Some(runtime)) => {
                Ok(capabilities::probe_to_json(&runtime.probe, system_now_ms()))
            }
            (Err(error), None) => Err(CoreError::Io(format!("capabilities.json: {error}"))),
        }
    }

    /// The history of the comma-separated `series_csv` over the last `range_s` seconds, in `bars`
    /// bars, as the binary response of contracts.md. `now_wall_ms` is the end of the range.
    ///
    /// Fails with [`CoreError::Unsupported`] for the settings role, with [`CoreError::Io`] when the
    /// history file is not available or cannot be read, and with [`CoreError::InvalidArgument`] when
    /// the list is empty or names more than 64 series.
    pub fn history_query(
        &self,
        series_csv: &str,
        range_s: u32,
        bars: u32,
        now_wall_ms: i64,
    ) -> Result<Vec<u8>, CoreError> {
        let Some(rt) = self.runtime.as_ref() else {
            return Err(CoreError::Unsupported);
        };
        let Some(history) = rt.history.as_ref() else {
            return Err(CoreError::Io(
                "the history file is not available".to_string(),
            ));
        };
        let mut series: Vec<&str> = Vec::new();
        for name in series_csv
            .split(',')
            .map(str::trim)
            .filter(|name| !name.is_empty())
        {
            // The check comes before the push, so the list never grows past the limit.
            if series.len() == MAX_QUERY_SERIES {
                return Err(CoreError::InvalidArgument(format!(
                    "the query names more than {MAX_QUERY_SERIES} series"
                )));
            }
            series.push(name);
        }
        if series.is_empty() {
            return Err(CoreError::InvalidArgument(
                "the query names no series".to_string(),
            ));
        }
        if range_s == 0 {
            return Err(CoreError::InvalidArgument(
                "the range must be at least one second".to_string(),
            ));
        }
        query::query_checked(
            history,
            &series,
            range_s,
            bars,
            now_wall_ms.div_euclid(1000),
        )
        .map_err(|error| CoreError::Io(error.to_string()))
    }

    /// The URL of the release check (the latest release of the build's repository), or `None` while
    /// the repository is empty or malformed. `None` means "not configured": the shell makes no request.
    pub fn update_request_url(&self) -> Option<String> {
        update::request_url(update::UPDATE_REPOSITORY)
    }

    /// Evaluates the answer of the release check against the running version and returns the
    /// outcome as JSON. The outcome is cached as `update_cache` in `state.json` on the resident role.
    pub fn update_evaluate(
        &mut self,
        status: u16,
        body: &[u8],
        now_ms: i64,
    ) -> Result<String, CoreError> {
        self.assert_owner_thread();
        self.ensure_open()?;
        let outcome = update::evaluate(
            update::UPDATE_REPOSITORY,
            version::VERSION,
            u32::from(status),
            body,
            now_ms,
        )
        .map_err(|error| {
            CoreError::InvalidArgument(format!("the update check cannot be evaluated: {error:?}"))
        })?;
        if self.runtime.is_some() {
            if let Some(cache) = outcome.cache.clone() {
                self.state.update_cache = Some(cache);
                self.state_writer.mark_dirty();
            }
        }
        Ok(update::outcome_to_json(&outcome))
    }

    /// True once per install: the first call on a fresh state returns `true` and stores that the
    /// hint was shown, so later calls, also after a restart, return `false`. The settings role
    /// never shows it.
    pub fn take_first_run_hint(&mut self) -> bool {
        self.assert_owner_thread();
        if self.runtime.is_none() {
            return false;
        }
        let show = totals::take_first_run_hint(&mut self.state);
        if show {
            self.state_writer.mark_dirty();
            let wall_ms = self.last_wall_ms.unwrap_or(0);
            if let Some(rt) = self.runtime.as_ref() {
                if let Err(error) = persist(
                    &mut self.state,
                    &mut self.state_writer,
                    &rt.totals,
                    &self.data_dir,
                    wall_ms,
                ) {
                    self.diagnostics.record(
                        Level::Warn,
                        "state_write_failed",
                        &error.to_string(),
                        wall_ms,
                    );
                }
            }
        }
        show
    }

    /// The pending diagnostic events as JSON lines. Draining empties the queue.
    pub fn diagnostics_drain(&mut self) -> Vec<u8> {
        self.assert_owner_thread();
        self.diagnostics.drain_json_lines()
    }

    /// Flushes the history (open buckets included), the state and a diagnostic event, then stops
    /// the handle. A second call does nothing, and `Drop` calls it as well.
    pub fn close(&mut self) {
        self.assert_owner_thread();
        self.close_now();
    }

    /// The body of [`Core::close`], without the thread check, so that `Drop` can call it.
    fn close_now(&mut self) {
        if self.closed {
            return;
        }
        self.closed = true;
        let Some(rt) = self.runtime.as_mut() else {
            return;
        };
        let wall_ms = self.last_wall_ms.unwrap_or(0);
        let wall_s = wall_ms.div_euclid(1000);
        if let Some(history) = rt.history.as_mut() {
            // At exit only the open buckets of series that are still kept are written (FR-022d).
            // The last sample may list no volumes, so the probe's volumes name the disk series.
            let kept = KeptHistory::of(&self.settings, &rt.probe, &rt.probe.volumes);
            if let Err(error) = history.close_kept(wall_s, &|series: &str| kept.keeps(series)) {
                self.diagnostics.record(
                    Level::Warn,
                    "history_write_failed",
                    &error.to_string(),
                    wall_ms,
                );
            }
        }
        if self.state_writer.is_dirty() {
            if let Err(error) = persist(
                &mut self.state,
                &mut self.state_writer,
                &rt.totals,
                &self.data_dir,
                wall_ms,
            ) {
                self.diagnostics.record(
                    Level::Warn,
                    "state_write_failed",
                    &error.to_string(),
                    wall_ms,
                );
            }
        }
        self.diagnostics.record(
            Level::Info,
            "core_closed",
            "history and state were flushed",
            wall_ms,
        );
    }

    /// Fails once the handle is closed.
    fn ensure_open(&self) -> Result<(), CoreError> {
        if self.closed {
            Err(CoreError::InvalidArgument(
                "the core handle is closed".to_string(),
            ))
        } else {
            Ok(())
        }
    }

    /// Debug builds: the calling thread must be the one that created the handle (architecture
    /// Decision 4). Release builds check nothing.
    fn assert_owner_thread(&self) {
        #[cfg(debug_assertions)]
        debug_assert_eq!(
            self.owner,
            std::thread::current().id(),
            "a core handle must stay on the thread that created it"
        );
    }
}

impl Drop for Core {
    fn drop(&mut self) {
        self.close_now();
    }
}

impl fmt::Debug for Core {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter
            .debug_struct("Core")
            .field("role", &self.role)
            .field("data_dir", &self.data_dir)
            .field("paused", &self.paused)
            .field("closed", &self.closed)
            .finish_non_exhaustive()
    }
}

/// Probes the hardware again. Returns `VT_FRAME_CAPABILITIES_CHANGED` when the availability or
/// the reason of a module, the GPUs or the volumes differ from the last probe; then the file is
/// rewritten and the layout rebuilt.
fn reprobe(
    rt: &mut Runtime,
    settings: &Settings,
    os_windows: bool,
    taskbar_supported: bool,
    data_dir: &Path,
    diagnostics: &mut Diagnostics,
    wall_ms: i64,
) -> u32 {
    let probe = rt.sampler.probe();
    let changed = capabilities::changed_on(&rt.probe, &probe, os_windows);
    rt.probe = probe;
    if !changed {
        return 0;
    }
    write_capabilities(data_dir, &rt.probe, wall_ms, diagnostics);
    rebuild_layout(rt, settings, os_windows, taskbar_supported);
    VT_FRAME_CAPABILITIES_CHANGED
}

/// Writes `probe` as `capabilities.json`. A failure is a diagnostic, not an error: the monitor keeps
/// running without the file.
fn write_capabilities(dir: &Path, probe: &ProbeResult, now_ms: i64, diagnostics: &mut Diagnostics) {
    let json = capabilities::probe_to_json(probe, now_ms);
    if let Err(error) = capabilities::write_file(dir, &json) {
        diagnostics.record(
            Level::Error,
            "capabilities_write_failed",
            &format!("capabilities.json could not be written: {error}"),
            now_ms,
        );
    }
}

/// Lays out the slots again for the current settings and probe. The revision goes up by one.
fn rebuild_layout(
    rt: &mut Runtime,
    settings: &Settings,
    os_windows: bool,
    taskbar_supported: bool,
) {
    let revision = rt.layout.revision.wrapping_add(1);
    rt.layout = Layout::build(settings, &rt.probe, os_windows, taskbar_supported, revision);
}

/// Copies the day totals into `state`, then writes it through `writer`. The totals are copied only
/// once a date is known. A blocked writer reads `state.json` again first.
fn persist(
    state: &mut StateFile,
    writer: &mut StateWriter,
    totals: &DayTotals,
    data_dir: &Path,
    now_ms: i64,
) -> io::Result<()> {
    if writer.is_blocked() {
        retry_blocked_state(state, writer, data_dir);
    }
    let today = totals.today();
    if !today.local_date.is_empty() {
        state.net_today = Some(today);
    }
    writer.write(state, data_dir, now_ms)
}

/// Reads a blocked `state.json` again before a write. A read that succeeds lifts the block, and its
/// content becomes the base of the write: the first-run flag and the update cache set in memory are
/// kept, and the day totals are copied over the stored ones by the caller. A file that is still
/// unreadable or has another schema keeps the block.
fn retry_blocked_state(state: &mut StateFile, writer: &mut StateWriter, data_dir: &Path) {
    match StateFile::read(data_dir) {
        StateRead::Loaded(mut stored) => {
            stored.first_run_hint_shown |= state.first_run_hint_shown;
            if state.update_cache.is_some() {
                stored.update_cache = state.update_cache.clone();
            }
            *state = stored;
            writer.unblock();
        }
        StateRead::Missing | StateRead::Corrupt { .. } => writer.unblock(),
        StateRead::Unreadable | StateRead::UnknownSchema => {}
    }
}

/// Records the diagnostics of one read of `settings.json`: a damaged file that was moved aside or
/// could not be, and a file that cannot be read.
fn record_settings_read(
    diagnostics: &mut Diagnostics,
    loaded: &settings::LoadOutcome,
    now_ms: i64,
) {
    if loaded.corrupt_backup {
        diagnostics.record(
            Level::Warn,
            "settings_corrupt",
            "settings.json was invalid and moved to settings.json.corrupt; the defaults are in use",
            now_ms,
        );
    }
    if loaded.corrupt_not_moved {
        diagnostics.record(
            Level::Warn,
            "settings_corrupt_not_moved",
            "settings.json was invalid and could not be moved to settings.json.corrupt; the defaults are in use",
            now_ms,
        );
    }
    if loaded.unreadable {
        diagnostics.record(
            Level::Error,
            "settings_unreadable",
            "settings.json could not be read; settings are not written until a read succeeds",
            now_ms,
        );
    }
}

/// What one tick's record step needs besides the series: the clocks and the hold rule.
#[derive(Debug, Clone, Copy)]
struct RecordTick {
    /// Wall-clock second of the tick. It stamps the samples and picks the 10 s window.
    wall_s: i64,
    /// Monotonic millisecond of the tick. It dates the reads that the hold keeps.
    mono_ms: u64,
    /// How long a held value stays valid ([`background::hold_span_ms`]).
    hold_span_ms: u64,
    /// True when the hold may record the values that were not recorded in this tick's window: the
    /// read cadence can leave a window empty, a source that the plan keeps open was not read on this
    /// tick, and the next read does not land in this window. A series that is missing from `series`
    /// may then be drawn from the hold.
    fill: bool,
}

/// Records the series of one tick.
///
/// A series that `keeps` allows is recorded as read and remembered as the held value, whether or not
/// the hold is in use, so the hold has a value to draw when the interval grows. When `tick.fill` is
/// set, the held values that are not yet recorded in the tick's 10 s window are recorded too, so that a
/// background interval leaves no empty window between two reads (architecture Decision 3). A real
/// read marks its window as recorded, and a window that already has its sample gets no second one,
/// which would only average a stale reading with a fresh one.
fn record_series(
    history: &mut HistoryStore,
    held: &mut HeldValues,
    series: &[(String, f32)],
    keeps: &dyn Fn(&str) -> bool,
    tick: RecordTick,
) {
    let window = tick.wall_s.div_euclid(i64::from(HOLD_WINDOW_S));
    for (key, value) in series {
        if keeps(key) {
            history.record(key, tick.wall_s, *value);
            held.observe(key, *value, tick.mono_ms, window);
        }
    }
    held.retain(tick.mono_ms, tick.hold_span_ms, keeps);
    if tick.fill {
        for (key, value) in held.due_held(tick.mono_ms, window, tick.hold_span_ms) {
            history.record(key, tick.wall_s, value);
        }
    }
}

/// Whole seconds of a Unix time in milliseconds, never negative.
fn unix_seconds(ms: i64) -> u64 {
    u64::try_from(ms.div_euclid(1000)).unwrap_or(0)
}

/// The system clock in Unix milliseconds. Used only where no time is passed in.
fn system_now_ms() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map_or(0, |elapsed| {
            i64::try_from(elapsed.as_millis()).unwrap_or(i64::MAX)
        })
}

#[cfg(test)]
mod capabilities_document_tests {
    use super::*;

    #[test]
    fn a_settings_handle_without_a_document_reports_an_io_error_instead_of_a_default() {
        // The folder does not exist: there is no capabilities.json and no probe has run.
        let options = CoreOptions {
            data_dir: PathBuf::from("vitalis-engine-capabilities-folder-that-does-not-exist"),
            role: Role::Settings,
            decimal_sep: ",".to_string(),
            group_sep: ".".to_string(),
            os: Os::Windows,
            taskbar_supported: true,
        };
        let core = Core::new(options, None).expect("the settings role needs no sampler");
        assert!(matches!(core.capabilities_json(), Err(CoreError::Io(_))));
    }
}

#[cfg(all(test, debug_assertions))]
mod tests {
    use super::*;

    #[test]
    #[should_panic(expected = "stay on the thread that created it")]
    fn a_handle_used_from_another_thread_fails_the_debug_check() {
        let options = CoreOptions {
            data_dir: PathBuf::from("vitalis-engine-test-folder-that-does-not-exist"),
            role: Role::Settings,
            decimal_sep: ",".to_string(),
            group_sep: ".".to_string(),
            os: Os::Windows,
            taskbar_supported: true,
        };
        let mut core = Core::new(options, None).expect("the settings role needs no sampler");
        core.owner = std::thread::spawn(|| std::thread::current().id())
            .join()
            .expect("the thread finishes");

        core.set_activity(Activity::Paused);
    }
}

#[cfg(test)]
mod hold_tests {
    use super::*;
    use crate::history::query::decode;

    /// A scratch folder for one test, removed on drop.
    struct Scratch(PathBuf);

    impl Scratch {
        fn new(tag: &str) -> Self {
            static NEXT: std::sync::atomic::AtomicUsize = std::sync::atomic::AtomicUsize::new(0);
            let dir = std::env::temp_dir().join(format!(
                "vitalis-hold-{tag}-{}-{}",
                std::process::id(),
                NEXT.fetch_add(1, std::sync::atomic::Ordering::Relaxed)
            ));
            fs::create_dir_all(&dir).expect("scratch folder");
            Scratch(dir)
        }
    }

    impl Drop for Scratch {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    const START_S: i64 = 1_796_475_900;

    /// Runs `seconds` ticks of one second. A series `bg` is published only on the second where
    /// `reads(second)` is true, as a background-only source would, and `fast` on every tick. The
    /// plan keeps a source open on every tick that is not a read. Returns the 10 s bars of `bg` over
    /// the run.
    fn run(
        interval_s: u32,
        seconds: u64,
        reads: impl Fn(u64) -> bool,
        keeps: &dyn Fn(&str) -> bool,
    ) -> Vec<f32> {
        let scratch = Scratch::new("run");
        let (mut history, _) = HistoryStore::open(&scratch.0, START_S as u64).expect("history");
        let mut held = HeldValues::new();
        for second in 0..seconds {
            let mut series = vec![("fast".to_owned(), 1.0)];
            let read = reads(second);
            if read {
                series.push(("bg".to_owned(), 10.0 + second as f32));
            }
            record_series(
                &mut history,
                &mut held,
                &series,
                keeps,
                RecordTick {
                    wall_s: START_S + second as i64,
                    mono_ms: second * 1_000,
                    hold_span_ms: background::hold_span_ms(interval_s, 1),
                    fill: !read && background::hold_needed(interval_s, 1),
                },
            );
        }
        let range = u32::try_from(seconds).expect("range") + 10;
        let bytes = query::query(
            &history,
            &["bg"],
            range - range % 10,
            range / 10,
            START_S + seconds as i64,
        );
        let mut result = decode(&bytes).expect("decodable response");
        result.avg.remove(0)
    }

    fn on_schedule(interval_s: u64) -> impl Fn(u64) -> bool {
        move |second| second % interval_s == 0
    }

    #[test]
    fn an_interval_of_30_s_leaves_no_empty_window_between_reads_on_schedule() {
        let bars = run(30, 90, on_schedule(30), &|_| true);
        let finite: Vec<f32> = bars.iter().copied().filter(|v| v.is_finite()).collect();
        assert_eq!(finite.len(), 9, "nine 10 s windows in 90 s: {bars:?}");
        // The windows of a read hold that read's value. START_S is a multiple of 10, so the
        // window edges fall on the test seconds 0, 10, 20 and so on.
        assert_eq!(finite[..3], [10.0, 10.0, 10.0]);
        assert_eq!(finite[3..6], [40.0, 40.0, 40.0]);
        assert_eq!(finite[6..9], [70.0, 70.0, 70.0]);
    }

    #[test]
    fn an_interval_of_10_s_records_no_held_value() {
        let bars = run(10, 90, on_schedule(10), &|_| true);
        // One real read per window, each with its own value: a held value would show as a repeat.
        let finite: Vec<f32> = bars.iter().copied().filter(|v| v.is_finite()).collect();
        let expected: Vec<f32> = (0..9).map(|window| 10.0 + 10.0 * window as f32).collect();
        assert_eq!(finite, expected, "{bars:?}");
    }

    #[test]
    fn a_stopped_source_is_drawn_until_the_hold_expires_and_then_leaves_a_gap() {
        // One read at second 0, interval 30 s: held through second 40.
        let bars = run(30, 90, |second| second == 0, &|_| true);
        let finite = bars.iter().filter(|v| v.is_finite()).count();
        assert_eq!(finite, 5, "windows 0 to 4: {bars:?}");
    }

    #[test]
    fn a_series_that_is_not_kept_is_not_held() {
        let bars = run(30, 90, on_schedule(30), &|key| key != "bg");
        assert!(bars.iter().all(|v| v.is_nan()), "{bars:?}");
    }

    #[test]
    fn a_series_that_stops_being_kept_leaves_the_hold_map() {
        let scratch = Scratch::new("kept");
        let (mut history, _) = HistoryStore::open(&scratch.0, START_S as u64).expect("history");
        let mut held = HeldValues::new();
        let tick = |second: u64, fill: bool| RecordTick {
            wall_s: START_S + second as i64,
            mono_ms: second * 1_000,
            hold_span_ms: background::hold_span_ms(30, 1),
            fill,
        };
        let series = vec![("bg".to_owned(), 5.0)];
        record_series(&mut history, &mut held, &series, &|_| true, tick(0, false));
        assert_eq!(held.len(), 1);
        let none: Vec<(String, f32)> = Vec::new();
        record_series(&mut history, &mut held, &none, &|_| false, tick(10, true));
        assert!(held.is_empty(), "a module that is not kept holds nothing");
        assert_eq!(
            history.current_partial("bg", 0).map(|open| open.0),
            Some(START_S as u64),
            "nothing was recorded for the window of second 10"
        );
    }

    #[test]
    fn a_non_cpu_power_rail_leaves_the_hold_when_tmp_is_hidden_and_cpu_stays() {
        use crate::settings::IndicatorSetting;
        let indicators = |tmp_visible: bool| {
            ["cpu", "tmp"]
                .iter()
                .map(|id| IndicatorSetting {
                    id: (*id).to_owned(),
                    visible: *id == "cpu" || tmp_visible,
                    keep_history_hidden: false,
                    ..IndicatorSetting::default()
                })
                .collect::<Vec<_>>()
        };
        let scratch = Scratch::new("rail");
        let (mut history, _) = HistoryStore::open(&scratch.0, START_S as u64).expect("history");
        let mut held = HeldValues::new();
        let tick = |second: u64| RecordTick {
            wall_s: START_S + second as i64,
            mono_ms: second * 1_000,
            hold_span_ms: background::hold_span_ms(30, 1),
            fill: true,
        };
        let probe = ProbeResult::default();
        let series = vec![
            ("pwr.cpu:package".to_owned(), 8.0),
            ("pwr.cpu:dram".to_owned(), 2.0),
        ];

        // Temperature visible: both rails are kept and held.
        let settings = Settings {
            indicators: indicators(true),
            ..Settings::default()
        };
        let kept = KeptHistory::of(&settings, &probe, &[]);
        record_series(
            &mut history,
            &mut held,
            &series,
            &|k| kept.keeps(k),
            tick(0),
        );
        assert_eq!(held.len(), 2);

        // Temperature hidden, CPU still visible: only the processor rail stays (contracts section 4).
        let settings = Settings {
            indicators: indicators(false),
            ..Settings::default()
        };
        let kept = KeptHistory::of(&settings, &probe, &[]);
        let none: Vec<(String, f32)> = Vec::new();
        record_series(&mut history, &mut held, &none, &|k| kept.keeps(k), tick(10));
        assert_eq!(held.len(), 1, "the DRAM rail is dropped with tmp hidden");
        assert_ne!(
            history
                .current_partial("pwr.cpu:dram", 0)
                .map(|open| open.0),
            Some(START_S as u64 + 10),
            "no held write for the DRAM rail"
        );
    }

    #[test]
    fn a_clear_stops_the_hold_until_the_next_read() {
        let scratch = Scratch::new("clear");
        let (mut history, _) = HistoryStore::open(&scratch.0, START_S as u64).expect("history");
        let mut held = HeldValues::new();
        let tick = |second: u64, fill: bool| RecordTick {
            wall_s: START_S + second as i64,
            mono_ms: second * 1_000,
            hold_span_ms: background::hold_span_ms(30, 1),
            fill,
        };
        let open_window = |history: &HistoryStore| history.current_partial("bg", 0).map(|o| o.0);
        let series = vec![("bg".to_owned(), 5.0)];
        record_series(&mut history, &mut held, &series, &|_| true, tick(0, false));
        held.clear();
        let none: Vec<(String, f32)> = Vec::new();
        record_series(&mut history, &mut held, &none, &|_| true, tick(10, true));
        assert_eq!(open_window(&history), Some(START_S as u64), "nothing held");
        record_series(&mut history, &mut held, &series, &|_| true, tick(30, false));
        record_series(&mut history, &mut held, &none, &|_| true, tick(40, true));
        assert_eq!(
            open_window(&history),
            Some(START_S as u64 + 40),
            "the read at 30 is held again"
        );
    }

    #[test]
    fn a_tick_that_keeps_nothing_open_does_not_fill() {
        let scratch = Scratch::new("nofill");
        let (mut history, _) = HistoryStore::open(&scratch.0, START_S as u64).expect("history");
        let mut held = HeldValues::new();
        let series = vec![("bg".to_owned(), 5.0)];
        let tick = |second: u64| RecordTick {
            wall_s: START_S + second as i64,
            mono_ms: second * 1_000,
            hold_span_ms: background::hold_span_ms(30, 1),
            fill: false,
        };
        record_series(&mut history, &mut held, &series, &|_| true, tick(0));
        let none: Vec<(String, f32)> = Vec::new();
        record_series(&mut history, &mut held, &none, &|_| true, tick(10));
        assert_eq!(
            history.current_partial("bg", 0).map(|open| open.0),
            Some(START_S as u64)
        );
    }

    /// A resident core on a scratch folder with a scripted fake sampler: CPU counters that grow by
    /// the second.
    fn resident_core(scratch: &Scratch, patch: &str) -> Core {
        let mut sampler = vitalis_sensors::fake::FakeSampler::new();
        sampler.script_cpu(
            (0..200)
                .map(|t| {
                    Ok(vitalis_sensors::CpuReading {
                        idle_ticks: 1_000 + 50 * t,
                        kernel_ticks: 2_000 + 100 * t,
                        user_ticks: 500 + 50 * t,
                        cores: Vec::new(),
                        frequency_mhz: None,
                        max_frequency_mhz: None,
                        class_frequency_mhz: Vec::new(),
                    })
                })
                .collect(),
        );
        let options = CoreOptions {
            data_dir: scratch.0.clone(),
            role: Role::Resident,
            decimal_sep: ",".to_string(),
            group_sep: ".".to_string(),
            os: Os::Windows,
            taskbar_supported: true,
        };
        let mut core = Core::new(options, Some(Box::new(sampler))).expect("resident core");
        core.settings_update(patch).expect("valid patch");
        core
    }

    fn tick_at(core: &mut Core, second: u64) {
        core.tick(second * 1_000, (START_S + second as i64) * 1_000, 0)
            .expect("tick");
    }

    #[test]
    fn a_pause_clears_the_holds_of_a_resident_core() {
        let scratch = Scratch::new("pause");
        let mut core = resident_core(&scratch, r#"{"history_interval_s":30}"#);
        for second in 0..5 {
            tick_at(&mut core, second);
        }
        let held = |core: &Core| core.runtime.as_ref().expect("resident").held.len();
        assert!(held(&core) > 0, "the CPU series are held at 30 s");
        core.set_activity(Activity::Paused);
        assert_eq!(held(&core), 0);
    }

    #[test]
    fn a_module_that_is_not_monitored_leaves_the_hold_map_empty() {
        let scratch = Scratch::new("unmonitored");
        let mut core = resident_core(&scratch, r#"{"history_interval_s":30}"#);
        // Hide every indicator and keep no hidden history.
        let mut settings: serde_json::Value =
            serde_json::from_str(&core.settings_json()).expect("settings JSON");
        for item in settings["indicators"].as_array_mut().expect("indicators") {
            item["visible"] = serde_json::json!(false);
            item["keep_history_hidden"] = serde_json::json!(false);
        }
        core.settings_update(
            &serde_json::json!({ "indicators": settings["indicators"] }).to_string(),
        )
        .expect("valid patch");
        for second in 0..30 {
            tick_at(&mut core, second);
        }
        assert_eq!(core.runtime.as_ref().expect("resident").held.len(), 0);
    }

    /// A resident core with the default indicators whose memory pressure is the only series that
    /// no indicator reads: it comes from the background read alone. Read `k` publishes
    /// `10 + k` percent (wrapping at 90 reads); after `stops_after` reads the sensor is gone.
    fn pressure_core(scratch: &Scratch, patch: &str, stops_after: usize) -> Core {
        let mut sampler = vitalis_sensors::fake::FakeSampler::new();
        sampler.script_memory_pressure(
            (0..stops_after.min(200))
                .map(|k| {
                    Ok(vitalis_sensors::MemoryPressure {
                        level: 0,
                        percent: Some(10 + (k % 80) as u8),
                    })
                })
                .chain(std::iter::once(Err(vitalis_sensors::Reason::NoSensor)))
                .collect(),
        );
        let options = CoreOptions {
            data_dir: scratch.0.clone(),
            role: Role::Resident,
            decimal_sep: ",".to_string(),
            group_sep: ".".to_string(),
            os: Os::Windows,
            taskbar_supported: true,
        };
        let mut core = Core::new(options, Some(Box::new(sampler))).expect("resident core");
        core.settings_update(patch).expect("valid patch");
        core
    }

    /// Ticks `core` every `tick_s` seconds from test second `first_s` through `last_s`.
    fn run_ticks(core: &mut Core, first_s: u64, last_s: u64, tick_s: u64) {
        let mut second = first_s;
        while second <= last_s {
            tick_at(core, second);
            second += tick_s;
        }
    }

    /// The 10 s bars of the memory pressure from `START_S` over `windows` windows.
    fn pressure_bars(core: &Core, windows: u32) -> Vec<f32> {
        let end_ms = (START_S + i64::from(windows) * 10) * 1_000;
        let bytes = core
            .history_query("mem.pressure", windows * 10, windows, end_ms)
            .expect("history query");
        decode(&bytes).expect("decodable response").avg.remove(0)
    }

    /// What the bars of the pressure series must be, worked out from the schedule alone: a read is
    /// due on every `interval_s` mark from `first_s` and lands on the first tick at or after the
    /// mark (the ticks come every `tick_s` from `first_s`). A window with reads shows the average of
    /// their values, and a window without one shows the last read's value.
    fn expected_pressure_bars(interval_s: u64, tick_s: u64, first_s: u64, last_s: u64) -> Vec<f32> {
        let mut reads: Vec<(usize, f32)> = Vec::new();
        let mut mark = first_s;
        while mark <= last_s {
            let tick = first_s + (mark - first_s).div_ceil(tick_s) * tick_s;
            if tick <= last_s {
                reads.push((tick as usize / 10, 10.0 + reads.len() as f32));
            }
            mark += interval_s;
        }
        let windows = last_s as usize / 10 + 1;
        (0..windows)
            .map(|window| {
                let here: Vec<f32> = reads
                    .iter()
                    .filter(|(read_window, _)| *read_window == window)
                    .map(|(_, value)| *value)
                    .collect();
                if !here.is_empty() {
                    return here.iter().sum::<f32>() / here.len() as f32;
                }
                reads
                    .iter()
                    .rev()
                    .find(|(read_window, _)| *read_window < window)
                    .map_or(f32::NAN, |(_, value)| *value)
            })
            .collect()
    }

    /// Asserts that `bars` equal `expected` on every window but the last, which the run leaves open.
    fn assert_bars(bars: &[f32], expected: &[f32], context: &str) {
        for window in 0..expected.len() - 1 {
            let (got, want) = (bars[window], expected[window]);
            assert!(
                (got.is_nan() && want.is_nan()) || (got - want).abs() < 0.01,
                "{context}: window {window} is {got}, expected {want}\nbars     {bars:?}\nexpected {expected:?}"
            );
        }
    }

    #[test]
    fn a_stopped_source_expires_after_70_s_at_a_60_s_interval() {
        let scratch = Scratch::new("expiry");
        // One read at second 0; the next, at 60 s, finds no sensor.
        let mut core = pressure_core(
            &scratch,
            r#"{"history_interval_s":60,"update_interval_s":1}"#,
            1,
        );
        run_ticks(&mut core, 0, 130, 1);
        let bars = pressure_bars(&core, 14);
        let finite = bars.iter().filter(|value| value.is_finite()).count();
        assert_eq!(finite, 8, "windows 0 to 7 (read plus 70 s): {bars:?}");
        assert!(
            bars[..8].iter().all(|value| (value - 10.0).abs() < 0.01),
            "{bars:?}"
        );
        assert!(bars[8..13].iter().all(|value| value.is_nan()), "{bars:?}");
    }

    #[test]
    fn reads_off_the_10_s_grid_record_one_sample_per_window() {
        // The first tick is five seconds into a window, so the reads and the window edges never meet.
        for (interval_s, tick_s) in [(25, 3), (30, 3), (30, 1), (25, 1), (60, 3)] {
            let scratch = Scratch::new("off-grid");
            let patch =
                format!(r#"{{"history_interval_s":{interval_s},"update_interval_s":{tick_s}}}"#);
            let mut core = pressure_core(&scratch, &patch, 80);
            run_ticks(&mut core, 5, 305, tick_s);
            let bars = pressure_bars(&core, 31);
            let expected = expected_pressure_bars(interval_s, tick_s, 5, 305);
            assert_bars(
                &bars,
                &expected,
                &format!("interval {interval_s}, tick {tick_s}"),
            );
        }
    }

    #[test]
    fn a_3_s_tick_with_a_10_s_interval_leaves_no_empty_window() {
        for first_s in [0, 5, 8, 9] {
            let scratch = Scratch::new("tick-3");
            let mut core = pressure_core(
                &scratch,
                r#"{"history_interval_s":10,"update_interval_s":3}"#,
                80,
            );
            run_ticks(&mut core, first_s, 599, 3);
            let bars = pressure_bars(&core, 60);
            // Windows 0 to 58: the run ends inside window 59.
            for (window, bar) in bars[..59].iter().enumerate() {
                assert!(
                    bar.is_finite(),
                    "first tick {first_s}: window {window} is empty: {bars:?}"
                );
            }
            let expected = expected_pressure_bars(10, 3, first_s, 599);
            assert_bars(&bars, &expected, &format!("first tick {first_s}"));
        }
    }

    #[test]
    fn a_runtime_change_from_10_s_to_30_s_leaves_no_empty_window() {
        let scratch = Scratch::new("change");
        let mut core = pressure_core(
            &scratch,
            r#"{"history_interval_s":10,"update_interval_s":1}"#,
            80,
        );
        run_ticks(&mut core, 0, 104, 1);
        core.settings_update(r#"{"history_interval_s":30}"#)
            .expect("valid patch");
        run_ticks(&mut core, 105, 199, 1);
        let bars = pressure_bars(&core, 20);
        // Reads at 0, 10, ..., 100 (values 10 to 20), then the 30 s grid from the read at 100: 130, 160.
        assert!(
            bars[..19].iter().all(|value| value.is_finite()),
            "no window is empty: {bars:?}"
        );
        assert!((bars[10] - 20.0).abs() < 0.01, "{bars:?}");
        assert!(
            (bars[11] - 20.0).abs() < 0.01,
            "held from the read at 100: {bars:?}"
        );
        assert!((bars[12] - 20.0).abs() < 0.01, "{bars:?}");
        assert!((bars[13] - 21.0).abs() < 0.01, "read at 130: {bars:?}");
    }

    #[test]
    fn a_pause_does_not_draw_a_held_value_across_the_gap() {
        let scratch = Scratch::new("pause-gap");
        // One read at second 0; the read on resume finds no sensor, so only the hold could draw.
        let mut core = pressure_core(
            &scratch,
            r#"{"history_interval_s":60,"update_interval_s":1}"#,
            1,
        );
        run_ticks(&mut core, 0, 20, 1);
        core.set_activity(Activity::Paused);
        core.set_activity(Activity::Active);
        run_ticks(&mut core, 40, 69, 1);
        let bars = pressure_bars(&core, 8);
        assert!(bars[..3].iter().all(|value| value.is_finite()), "{bars:?}");
        assert!(bars[3..7].iter().all(|value| value.is_nan()), "{bars:?}");
    }

    #[test]
    fn one_flush_every_five_minutes_with_the_holds_active() {
        // SC-004: the hold adds samples, not writes.
        let scratch = Scratch::new("flush");
        let mut core = pressure_core(
            &scratch,
            r#"{"history_interval_s":30,"update_interval_s":1}"#,
            200,
        );
        let pending = |core: &Core| {
            core.runtime
                .as_ref()
                .and_then(|rt| rt.history.as_ref())
                .map_or(0, HistoryStore::pending_len)
        };
        let mut flushes = Vec::new();
        let mut before = 0;
        for second in 0..3_600 {
            tick_at(&mut core, second);
            let now = pending(&core);
            if now < before {
                flushes.push(second);
            }
            before = now;
        }
        assert!(
            flushes.len() >= 11 && flushes.len() <= 13,
            "one flush per 300 s over an hour: {flushes:?}"
        );
        assert!(
            flushes.windows(2).all(|pair| pair[1] - pair[0] == 300),
            "flushes are 300 s apart: {flushes:?}"
        );
        assert!(
            core.runtime.as_ref().is_some_and(|rt| !rt.held.is_empty()),
            "the hold was in use"
        );
    }
}
