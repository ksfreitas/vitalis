//! The core handle that the C ABI wraps: settings, sampling, frames, history, day totals and the
//! network logic, wired together (architecture Decisions 4, 6, 8 and 10 to 12).
//!
//! A [`Core`] belongs to one thread: the shell calls it from its tick thread only (architecture
//! Decision 4), and debug builds check that on every `&mut self` call. The core starts no thread.
//! [`Core::tick`] is the only call that samples; the other calls read or write what the last tick
//! left behind.
//!
//! Two roles share the type. The resident role samples, keeps the history and writes `state.json`
//! and `capabilities.json`. The settings role reads and writes `settings.json`, reads
//! `capabilities.json` and geocodes; it never samples and never writes history or state, so each
//! file has one writer (architecture Decision 8).
//!
//! The core reads the system clock only where no time is passed in: when it starts (history file
//! stamp) and for diagnostics raised outside a tick. Every other time comes from the shell.

use std::fmt;
use std::fs;
use std::io;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

use vitalis_sensors::{ProbeResult, Sampler};

use crate::capabilities;
use crate::catalog::Module;
use crate::diagnostics::{Diagnostics, Level};
use crate::format::Locale;
use crate::frame::{
    FrameEngine, FrameInput, Layout, VtFrame, VtReading, WeatherReading,
    VT_FRAME_CAPABILITIES_CHANGED, VT_FRAME_STATE_DIRTY, VT_FRAME_WEATHER_DUE,
};
use crate::history::query;
use crate::history::store::HistoryStore;
use crate::net::geocode::{self, GeocodeError};
use crate::net::update;
use crate::net::weather::{self, WeatherState};
use crate::planner::Planner;
use crate::settings::{self, Settings, ValidationError};
use crate::totals::{self, DayTotals, StateFile, StateWriter};
use crate::version;

/// Monotonic time between two probes of the hardware, in milliseconds.
const REPROBE_INTERVAL_MS: u64 = 60_000;
/// A weather request that is not answered within this time counts as lost and is asked again, in
/// milliseconds. The shell's HTTP timeout is 15 seconds.
const WEATHER_IN_FLIGHT_MS: i64 = 60_000;
/// Diagnostic events kept until the shell drains them.
const DIAGNOSTIC_CAPACITY: usize = 256;

/// Which process owns a core handle.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Role {
    /// Samples the hardware and owns the history file and `state.json`.
    Resident,
    /// Reads and writes `settings.json`, reads `capabilities.json` and geocodes. Never samples.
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
}

/// Errors of the core calls. The FFI maps each variant to a `VtStatus` code.
#[derive(Debug, Clone, PartialEq)]
pub enum CoreError {
    /// The caller passed something the core cannot use.
    InvalidArgument(String),
    /// A settings patch breaks a rule. The error names the field.
    Validation(ValidationError),
    /// A file could not be read or written.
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
    locale: Locale,
    settings: Settings,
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
    weather: WeatherState,
    /// Wall time of the weather request in flight, if one was raised and is not answered yet.
    weather_asked_ms: Option<i64>,
    /// Monotonic time of the last probe.
    last_probe_ms: Option<u64>,
    /// Set by [`Core::notify_volume_change`]. The next tick probes the hardware.
    reprobe_requested: bool,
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
        let mut core = Core {
            role: options.role,
            data_dir: options.data_dir,
            os_windows: options.os == Os::Windows,
            locale: Locale::from_strs(&options.decimal_sep, &options.group_sep),
            settings: loaded.settings,
            sampler_settings_stale: true,
            state: StateFile::default(),
            state_writer: StateWriter::default(),
            diagnostics: Diagnostics::new(DIAGNOSTIC_CAPACITY),
            open_panel: None,
            paused: false,
            closed: false,
            last_wall_ms: None,
            runtime: None,
            #[cfg(debug_assertions)]
            owner: std::thread::current().id(),
        };
        if loaded.corrupt_backup {
            core.diagnostics.record(
                Level::Warn,
                "settings_corrupt",
                "settings.json was invalid and moved to settings.json.corrupt; the defaults are in use",
                now,
            );
        }
        if let Some(sampler) = sampler {
            core.state = StateFile::load(&core.data_dir);
            core.runtime = Some(core.start_runtime(sampler, now));
        }
        Ok(core)
    }

    /// Builds the resident state: probes the sampler, writes `capabilities.json`, lays out the
    /// slots and opens the history file.
    fn start_runtime(&mut self, mut sampler: Box<dyn Sampler>, now_ms: i64) -> Runtime {
        let probe = sampler.probe();
        write_capabilities(&self.data_dir, &probe, now_ms, &mut self.diagnostics);
        let layout = Layout::build(&self.settings, &probe, self.os_windows, 1);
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
            weather: WeatherState::new(self.state.weather_cache.clone()),
            weather_asked_ms: None,
            last_probe_ms: None,
            reprobe_requested: false,
        }
    }

    /// Samples what the planner selects and returns the frame for it.
    ///
    /// Every 60 seconds of monotonic time, and after a volume notice, the hardware is probed again.
    /// A change rewrites `capabilities.json`, sets `VT_FRAME_CAPABILITIES_CHANGED` for this frame
    /// and rebuilds the layout. A weather request is raised with `VT_FRAME_WEATHER_DUE` when one is
    /// due and none is in flight. Recorded series go to the history file and network deltas to the
    /// day totals; the history and `state.json` are written when they are due.
    ///
    /// While paused the call returns the last frame and samples nothing, as documented in the
    /// header. The settings role returns [`CoreError::Unsupported`]. The frame stays valid until the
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
        }
        let wanted = rt.planner.plan(&self.settings, self.open_panel, mono_ms);
        let sample = rt.sampler.sample(wanted, mono_ms);

        let mut flags = 0;
        if rt.probe_due(mono_ms) {
            flags |= reprobe(
                rt,
                &self.settings,
                self.os_windows,
                &self.data_dir,
                &mut self.diagnostics,
                wall_ms,
            );
        }

        let weather_reading = if Planner::weather_enabled(&self.settings) {
            let in_flight = rt.weather_asked_ms.is_some_and(|asked| {
                (0..WEATHER_IN_FLIGHT_MS).contains(&wall_ms.saturating_sub(asked))
            });
            if !in_flight && rt.weather.is_due(true, wall_ms) {
                rt.weather_asked_ms = Some(wall_ms);
                flags |= VT_FRAME_WEATHER_DUE;
            }
            let view = rt.weather.reading(wall_ms);
            Some(WeatherReading {
                temperature_c: view.temperature_c,
                reason: view.reason,
            })
        } else {
            rt.weather_asked_ms = None;
            None
        };

        let input = FrameInput {
            settings: &self.settings,
            layout: &rt.layout,
            sample: &sample,
            probe: &rt.probe,
            mono_ms,
            locale: &self.locale,
            flags,
            weather: weather_reading,
        };
        rt.engine.compute(&input);

        let wall_s = wall_ms.div_euclid(1000);
        if let Some(history) = rt.history.as_mut() {
            for (series, value) in rt.engine.series_values() {
                history.record(series, wall_s, *value);
            }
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
                &rt.weather,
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
        if self.state_writer.is_dirty() {
            rt.engine.add_flags(VT_FRAME_STATE_DIRTY);
        }
        Ok(rt.engine.frame())
    }

    /// Pauses or resumes sampling.
    ///
    /// Pausing flushes the history and the state, and records a gap in the history from the last
    /// tick on. Resuming drops the previous counters, so the first tick after it shows no rate spike,
    /// and then samples normally: there is no catch-up.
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
                    }
                }
            }
        }
    }

    /// Writes the history gap and flushes the history and the state, for a pause.
    fn flush_for_pause(&mut self) {
        let Some(rt) = self.runtime.as_mut() else {
            return;
        };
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
                &rt.weather,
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
        self.open_panel = panel;
    }

    /// The open panel, or `None` when no panel is open.
    pub fn open_panel(&self) -> Option<Module> {
        self.open_panel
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
    pub fn settings_update(&mut self, patch_json: &str) -> Result<(), CoreError> {
        self.assert_owner_thread();
        self.ensure_open()?;
        let updated =
            settings::apply_patch(&self.settings, patch_json).map_err(CoreError::Validation)?;
        settings::store(&self.data_dir, &updated)
            .map_err(|error| CoreError::Io(error.to_string()))?;
        self.adopt_settings(updated);
        Ok(())
    }

    /// Reloads `settings.json`, which the settings role may have written. The layout is rebuilt, and
    /// its revision goes up, only when the content differs.
    pub fn settings_reload(&mut self) {
        self.assert_owner_thread();
        let loaded = settings::load(&self.data_dir);
        if loaded.corrupt_backup {
            self.diagnostics.record(
                Level::Warn,
                "settings_corrupt",
                "settings.json was invalid and moved to settings.json.corrupt; the defaults are in use",
                system_now_ms(),
            );
        }
        if loaded.settings != self.settings {
            self.adopt_settings(loaded.settings);
        }
    }

    /// Takes new settings in memory and rebuilds the layout of a resident handle.
    fn adopt_settings(&mut self, updated: Settings) {
        self.settings = updated;
        self.sampler_settings_stale = true;
        if let Some(rt) = self.runtime.as_mut() {
            rebuild_layout(rt, &self.settings, self.os_windows);
        }
    }

    /// The capabilities JSON: `capabilities.json` as the resident process wrote it. A missing or
    /// unreadable file gives a document in which every module is unknown and no device is listed.
    pub fn capabilities_json(&self) -> String {
        match fs::read_to_string(self.data_dir.join(capabilities::CAPABILITIES_FILE)) {
            Ok(text) if capabilities::parse(&text).is_ok() => text,
            _ => default_capabilities_json(),
        }
    }

    /// The history of the comma-separated `series_csv` over the last `range_s` seconds, in `bars`
    /// bars, as the binary response of contracts.md. `now_wall_ms` is the end of the range.
    ///
    /// Fails with [`CoreError::Unsupported`] for the settings role and with [`CoreError::Io`] when
    /// the history file is not available.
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
        let series: Vec<&str> = series_csv
            .split(',')
            .map(str::trim)
            .filter(|name| !name.is_empty())
            .collect();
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
        Ok(query::query(
            history,
            &series,
            range_s,
            bars,
            now_wall_ms.div_euclid(1000),
        ))
    }

    /// The URL of the forecast request for the chosen place, or `None` when weather is off or no
    /// place is chosen.
    pub fn weather_request_url(&self) -> Option<String> {
        if self.runtime.is_none() || !Planner::weather_enabled(&self.settings) {
            return None;
        }
        let place = self.settings.weather.place.as_ref()?;
        Some(weather::request_url(place.latitude, place.longitude))
    }

    /// Records the answer of the forecast request. `status` is 0 for a timeout. A usable answer
    /// replaces the cached reading and marks the state for writing; a failure keeps the cache and
    /// starts the backoff.
    pub fn weather_response(&mut self, status: u16, body: &[u8], now_ms: i64) {
        self.assert_owner_thread();
        let Some(rt) = self.runtime.as_mut() else {
            return;
        };
        rt.weather.on_response(status, body, now_ms);
        rt.weather_asked_ms = None;
        if rt.weather.dirty() {
            rt.weather.clear_dirty();
            self.state_writer.mark_dirty();
        }
    }

    /// The URL of the place search for `name` in `language` (`pt` or `en`).
    ///
    /// Fails with [`CoreError::InvalidArgument`] when the trimmed name is empty or too long.
    pub fn geocode_request_url(&self, name: &str, language: &str) -> Result<String, CoreError> {
        geocode::request_url(name, language).ok_or_else(|| {
            CoreError::InvalidArgument("the place name is empty or too long".to_string())
        })
    }

    /// Parses the answer of the place search and returns the places as JSON.
    ///
    /// Fails with [`CoreError::InvalidArgument`] for a non-200 status, a body of the wrong shape or
    /// a body that is too large. An answer without results gives an empty list.
    pub fn geocode_response(&self, status: u16, body: &[u8]) -> Result<String, CoreError> {
        match geocode::parse_response(status, body) {
            Ok(places) => Ok(geocode::places_to_json(&places)),
            Err(error) => Err(CoreError::InvalidArgument(geocode_failure(error))),
        }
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
                    &rt.weather,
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
            if let Err(error) = history.close(wall_s) {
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
                &rt.weather,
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

/// Probes the hardware again. Returns `VT_FRAME_CAPABILITIES_CHANGED` when the availability, the
/// GPUs or the volumes differ from the last probe; then the file is rewritten and the layout rebuilt.
fn reprobe(
    rt: &mut Runtime,
    settings: &Settings,
    os_windows: bool,
    data_dir: &Path,
    diagnostics: &mut Diagnostics,
    wall_ms: i64,
) -> u32 {
    let probe = rt.sampler.probe();
    let changed = capabilities::changed(&rt.probe, &probe);
    rt.probe = probe;
    if !changed {
        return 0;
    }
    write_capabilities(data_dir, &rt.probe, wall_ms, diagnostics);
    rebuild_layout(rt, settings, os_windows);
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
fn rebuild_layout(rt: &mut Runtime, settings: &Settings, os_windows: bool) {
    let revision = rt.layout.revision.wrapping_add(1);
    rt.layout = Layout::build(settings, &rt.probe, os_windows, revision);
}

/// Copies the day totals and the weather cache into `state`, then writes it through `writer`. The
/// totals are copied only once a date is known.
fn persist(
    state: &mut StateFile,
    writer: &mut StateWriter,
    totals: &DayTotals,
    weather_state: &WeatherState,
    data_dir: &Path,
    now_ms: i64,
) -> io::Result<()> {
    let today = totals.today();
    if !today.local_date.is_empty() {
        state.net_today = Some(today);
    }
    state.weather_cache = weather_state.cache().cloned();
    writer.write(state, data_dir, now_ms)
}

/// Capabilities of a machine nothing has been written for: every module unknown, no devices. It has
/// the shape of `capabilities.json`, so the settings process can read it the same way.
fn default_capabilities_json() -> String {
    let unknown = r#"{"available":false}"#;
    format!(
        r#"{{"schema":{schema},"written_at_ms":0,"modules":{{"cpu":{unknown},"gpu":{unknown},"mem":{unknown},"disk":{unknown},"net":{unknown},"tmp":{unknown},"bat":{unknown},"weather":{unknown}}},"gpus":[],"volumes":[],"fps":{unknown}}}"#,
        schema = capabilities::SCHEMA_VERSION
    )
}

/// The message of a geocoding failure, for [`CoreError::InvalidArgument`].
fn geocode_failure(error: GeocodeError) -> String {
    match error {
        GeocodeError::Http(status) => format!("the place search answered HTTP {status}"),
        GeocodeError::Parse => "the place search answer has the wrong shape".to_string(),
        GeocodeError::TooLarge => "the place search answer is too large".to_string(),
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
mod default_document_tests {
    use super::*;

    #[test]
    fn the_default_capabilities_document_parses_like_the_file() {
        let parsed = capabilities::parse(&default_capabilities_json());
        assert!(parsed.is_ok(), "{parsed:?}");
        let parsed = parsed.expect("the default document parses");
        assert_eq!(
            parsed.module(Module::Cpu).map(|found| found.available),
            Some(false)
        );
        assert!(parsed.gpus.is_empty() && parsed.volumes.is_empty());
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
        };
        let mut core = Core::new(options, None).expect("the settings role needs no sampler");
        core.owner = std::thread::spawn(|| std::thread::current().id())
            .join()
            .expect("the thread finishes");

        core.set_activity(Activity::Paused);
    }
}
