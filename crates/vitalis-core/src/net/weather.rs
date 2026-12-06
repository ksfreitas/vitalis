//! Weather readings from Open-Meteo forecasts (contracts.md, "Open-Meteo forecast (weather)";
//! FR-008a, F1; ADR 0006).
//!
//! Pure: no I/O. The shell asks [`WeatherState::is_due`] before it makes the HTTPS request, sends
//! [`request_url`] with the `User-Agent` of ADR 0006, and hands the status and body back to
//! [`WeatherState::on_response`]. A timeout is status 0, or [`WeatherState::on_timeout`]. The last
//! successful reading is a [`WeatherCache`] that the shell stores in `state.json`.
//!
//! The schedule: every 30 minutes after a success. After failures the retry waits 5 minutes, then
//! 15 minutes, then the normal 30 minutes.

use crate::catalog::Reason;
use crate::strict_json;
use crate::totals::WeatherCache;
use serde::Deserialize;

/// Time between two requests while weather is enabled and the last attempt succeeded, in
/// milliseconds.
const REFRESH_MS: i64 = 30 * 60 * 1000;
/// Wait after the first failure, in milliseconds.
const FIRST_RETRY_MS: i64 = 5 * 60 * 1000;
/// Wait after the second failure, in milliseconds.
const SECOND_RETRY_MS: i64 = 15 * 60 * 1000;
/// A reading older than this is no longer shown, in milliseconds.
const MAX_CACHE_AGE_MS: i64 = 3 * 60 * 60 * 1000;
/// Largest response body accepted, in bytes. A larger body is a failure.
const MAX_BODY_BYTES: usize = 64 * 1024;

/// What [`WeatherState::on_response`] did with the answer.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ResponseOutcome {
    /// The body held a usable current reading, which is now the cache.
    Updated,
    /// The answer was not usable. The old cache, if any, is kept.
    Failed,
}

/// What the module shows: the cached reading while it is fresh, and the reason when there is none.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct WeatherView {
    /// Outside temperature in degrees Celsius, `None` when there is no fresh reading.
    pub temperature_c: Option<f32>,
    /// Condition code from [`condition_for_wmo`], `None` when there is no fresh reading.
    pub condition: Option<&'static str>,
    /// `Offline` after a failed attempt with no fresh reading, `NotConfigured` when no place is
    /// set, and `None` otherwise.
    pub reason: Option<Reason>,
    /// Relative humidity in percent. Kept in memory only, so it is `None` after a restart.
    pub humidity_pct: Option<f32>,
    /// Wind speed in kilometres per hour. Kept in memory only, so it is `None` after a restart.
    pub wind_kmh: Option<f32>,
}

impl WeatherView {
    /// The view of an enabled module with no place chosen.
    pub fn not_configured() -> WeatherView {
        WeatherView {
            temperature_c: None,
            condition: None,
            reason: Some(Reason::NotConfigured),
            humidity_pct: None,
            wind_kmh: None,
        }
    }
}

/// The weather schedule and the cached reading. The shell keeps one for the lifetime of the
/// core handle and stores [`WeatherState::cache`] in `state.json` when [`WeatherState::dirty`].
#[derive(Debug)]
pub struct WeatherState {
    cache: Option<WeatherCache>,
    humidity_pct: Option<f32>,
    wind_kmh: Option<f32>,
    /// Failures since the last success. Zero means the last attempt succeeded or none was made.
    failures: u32,
    /// Time of the last attempt, successful or not. `None` until the first attempt of this run.
    last_attempt_ms: Option<i64>,
    /// Set when the cache changed and must be written to `state.json`.
    dirty: bool,
}

/// Forecast body, reduced to the fields this module reads. Other members are ignored.
#[derive(Deserialize)]
struct Forecast {
    current: Option<Current>,
}

/// The `current` block, requested with the four variables of [`request_url`].
#[derive(Deserialize)]
struct Current {
    temperature_2m: Option<f64>,
    weather_code: Option<i64>,
    relative_humidity_2m: Option<f64>,
    wind_speed_10m: Option<f64>,
}

/// A usable reading parsed from a 200 body.
#[derive(Debug, Clone, Copy, PartialEq)]
struct Reading {
    temperature_c: f32,
    weather_code: i32,
    humidity_pct: Option<f32>,
    wind_kmh: Option<f32>,
}

/// URL of the forecast for a place. Coordinates are rounded to 4 decimals with `.` as the
/// decimal separator, whatever the system locale. The caller passes finite coordinates, which
/// the settings already guarantee.
pub fn request_url(lat: f64, lon: f64) -> String {
    format!(
        "https://api.open-meteo.com/v1/forecast?latitude={lat:.4}&longitude={lon:.4}\
         &current=temperature_2m,weather_code,relative_humidity_2m,wind_speed_10m&timezone=auto"
    )
}

/// Condition code of a WMO weather code: `clear`, `cloudy`, `fog`, `drizzle`, `rain`, `snow`,
/// `showers`, `snow_showers`, `thunderstorm`, or `unknown` for any other code.
pub fn condition_for_wmo(code: i32) -> &'static str {
    match code {
        0 | 1 => "clear",
        2 | 3 => "cloudy",
        45 | 48 => "fog",
        51..=57 => "drizzle",
        61..=67 => "rain",
        71..=77 => "snow",
        80..=82 => "showers",
        85 | 86 => "snow_showers",
        95..=99 => "thunderstorm",
        _ => "unknown",
    }
}

impl WeatherState {
    /// A new schedule that starts from `cache`, the reading stored in `state.json` (if any). Nothing
    /// is due until the first call of [`WeatherState::is_due`] says so.
    pub fn new(cache: Option<WeatherCache>) -> WeatherState {
        WeatherState {
            cache,
            humidity_pct: None,
            wind_kmh: None,
            failures: 0,
            last_attempt_ms: None,
            dirty: false,
        }
    }

    /// `true` when a request should be made now. `enabled_with_place` is weather enabled with a
    /// place chosen; when it is `false`, nothing is due. A clock that moved back counts as due.
    pub fn is_due(&self, enabled_with_place: bool, now_ms: i64) -> bool {
        if !enabled_with_place {
            return false;
        }
        // The wait counts from the last attempt, or from the stored reading after a restart.
        let since = self
            .last_attempt_ms
            .or(self.cache.as_ref().map(|cache| cache.fetched_at_ms));
        let Some(since) = since else {
            return true;
        };
        let elapsed = now_ms.saturating_sub(since);
        // A negative elapsed time is the clock moving back: due.
        elapsed < 0 || elapsed >= self.wait_ms()
    }

    /// Records the answer of the forecast request. Status 200 with a usable `current` block of
    /// at most 64 KiB updates the cache. Any other answer is a failure, and the cache is kept.
    pub fn on_response(&mut self, http_status: u16, body: &[u8], now_ms: i64) -> ResponseOutcome {
        let reading = if http_status == 200 {
            parse_reading(body)
        } else {
            None
        };
        match reading {
            Some(reading) => {
                self.record_success(reading, now_ms);
                ResponseOutcome::Updated
            }
            None => {
                self.record_failure(now_ms);
                ResponseOutcome::Failed
            }
        }
    }

    /// Records a timeout or a transport failure. Same as [`WeatherState::on_response`] with status 0.
    pub fn on_timeout(&mut self, now_ms: i64) {
        self.record_failure(now_ms);
    }

    /// What to show at `now_ms`. A cache older than three hours is not shown.
    pub fn reading(&self, now_ms: i64) -> WeatherView {
        let fresh = self.cache.as_ref().filter(|cache| is_fresh(cache, now_ms));
        let Some(cache) = fresh else {
            // No fresh reading: the last attempt failed, or none has been made yet.
            return WeatherView {
                temperature_c: None,
                condition: None,
                reason: (self.failures > 0).then_some(Reason::Offline),
                humidity_pct: None,
                wind_kmh: None,
            };
        };
        WeatherView {
            temperature_c: Some(cache.temperature_c),
            condition: Some(condition_for_wmo(cache.weather_code)),
            reason: None,
            humidity_pct: self.humidity_pct,
            wind_kmh: self.wind_kmh,
        }
    }

    /// The last successful reading, the one stored in `state.json`.
    pub fn cache(&self) -> Option<&WeatherCache> {
        self.cache.as_ref()
    }

    /// `true` when the cache changed since the shell last wrote it.
    pub fn dirty(&self) -> bool {
        self.dirty
    }

    /// Clears the dirty flag after the shell has written the cache.
    pub fn clear_dirty(&mut self) {
        self.dirty = false;
    }

    /// Time to wait after the last attempt: 5 minutes after the first failure, 15 minutes after
    /// the second, and 30 minutes otherwise.
    fn wait_ms(&self) -> i64 {
        match self.failures {
            1 => FIRST_RETRY_MS,
            2 => SECOND_RETRY_MS,
            _ => REFRESH_MS,
        }
    }

    /// Stores a usable reading and returns to the normal schedule.
    fn record_success(&mut self, reading: Reading, now_ms: i64) {
        self.cache = Some(WeatherCache {
            fetched_at_ms: now_ms,
            temperature_c: reading.temperature_c,
            weather_code: reading.weather_code,
        });
        self.humidity_pct = reading.humidity_pct;
        self.wind_kmh = reading.wind_kmh;
        self.failures = 0;
        self.last_attempt_ms = Some(now_ms);
        self.dirty = true;
    }

    /// Counts a failed attempt. The cache is kept.
    fn record_failure(&mut self, now_ms: i64) {
        self.failures = self.failures.saturating_add(1);
        self.last_attempt_ms = Some(now_ms);
    }
}

/// `true` while the reading is less than three hours old. A reading stamped after `now_ms`, which
/// means the clock moved back, is not fresh.
fn is_fresh(cache: &WeatherCache, now_ms: i64) -> bool {
    (0..MAX_CACHE_AGE_MS).contains(&now_ms.saturating_sub(cache.fetched_at_ms))
}

/// Parses a 200 body into a reading. `None` when the body is over the size limit, is not strict
/// JSON, or has no `current` block with a finite temperature and an integer weather code.
fn parse_reading(body: &[u8]) -> Option<Reading> {
    strict_json::parse_object(body, MAX_BODY_BYTES).ok()?;
    let forecast: Forecast = serde_json::from_slice(body).ok()?;
    let current = forecast.current?;
    let temperature = current.temperature_2m.filter(|value| value.is_finite())?;
    let weather_code = i32::try_from(current.weather_code?).ok()?;
    Some(Reading {
        temperature_c: temperature as f32,
        weather_code,
        humidity_pct: finite_f32(current.relative_humidity_2m),
        wind_kmh: finite_f32(current.wind_speed_10m),
    })
}

/// An optional finite number as `f32`. A missing or non-finite value gives `None`.
fn finite_f32(value: Option<f64>) -> Option<f32> {
    value
        .filter(|number| number.is_finite())
        .map(|number| number as f32)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::totals::StateFile;
    use serde_json::json;
    use std::fs;
    use std::path::{Path, PathBuf};
    use std::time::{SystemTime, UNIX_EPOCH};

    const OK_CLEAR: &[u8] = include_bytes!("../../tests/fixtures/open-meteo/ok_clear.json");
    const OK_RAIN: &[u8] = include_bytes!("../../tests/fixtures/open-meteo/ok_rain.json");
    const OK_THUNDERSTORM: &[u8] =
        include_bytes!("../../tests/fixtures/open-meteo/ok_thunderstorm.json");
    const MISSING_CURRENT: &[u8] =
        include_bytes!("../../tests/fixtures/open-meteo/missing_current.json");
    const MALFORMED: &[u8] = include_bytes!("../../tests/fixtures/open-meteo/malformed.json");
    const ERROR_400: &[u8] = include_bytes!("../../tests/fixtures/open-meteo/error_400.json");

    /// 2026-12-05 10:00 UTC.
    const NOW: i64 = 1_796_475_900_000;
    const MINUTE: i64 = 60 * 1000;
    const URL_TAIL: &str =
        "&current=temperature_2m,weather_code,relative_humidity_2m,wind_speed_10m&timezone=auto";

    /// A directory under the system temp directory, removed when the guard is dropped.
    struct TempDir(PathBuf);

    impl TempDir {
        fn new(tag: &str) -> TempDir {
            let nanos = SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .unwrap()
                .as_nanos();
            let path = std::env::temp_dir().join(format!(
                "vitalis-weather-{tag}-{}-{nanos}",
                std::process::id()
            ));
            fs::create_dir_all(&path).unwrap();
            TempDir(path)
        }

        fn path(&self) -> &Path {
            &self.0
        }
    }

    impl Drop for TempDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    /// A schedule that has just succeeded with `body` at `NOW`.
    fn succeeded_with(body: &[u8]) -> WeatherState {
        let mut state = WeatherState::new(None);
        assert_eq!(state.on_response(200, body, NOW), ResponseOutcome::Updated);
        state
    }

    fn cache_at(fetched_at_ms: i64, temperature_c: f32, weather_code: i32) -> WeatherCache {
        WeatherCache {
            fetched_at_ms,
            temperature_c,
            weather_code,
        }
    }

    #[test]
    fn request_url_has_four_decimals_and_negative_coordinates() {
        assert_eq!(
            request_url(-23.5475, -46.6361),
            format!(
                "https://api.open-meteo.com/v1/forecast?latitude=-23.5475&longitude=-46.6361{URL_TAIL}"
            )
        );
    }

    #[test]
    fn request_url_pads_and_rounds_to_four_decimals() {
        assert_eq!(
            request_url(52.52, 13.405),
            format!(
                "https://api.open-meteo.com/v1/forecast?latitude=52.5200&longitude=13.4050{URL_TAIL}"
            )
        );
        assert_eq!(
            request_url(-23.123456, 46.987651),
            format!(
                "https://api.open-meteo.com/v1/forecast?latitude=-23.1235&longitude=46.9877{URL_TAIL}"
            )
        );
    }

    #[test]
    fn wmo_codes_map_to_condition_codes() {
        let cases: [(i32, &str); 36] = [
            (0, "clear"),
            (1, "clear"),
            (2, "cloudy"),
            (3, "cloudy"),
            (4, "unknown"),
            (44, "unknown"),
            (45, "fog"),
            (48, "fog"),
            (49, "unknown"),
            (50, "unknown"),
            (51, "drizzle"),
            (57, "drizzle"),
            (58, "unknown"),
            (60, "unknown"),
            (61, "rain"),
            (67, "rain"),
            (68, "unknown"),
            (70, "unknown"),
            (71, "snow"),
            (77, "snow"),
            (78, "unknown"),
            (79, "unknown"),
            (80, "showers"),
            (82, "showers"),
            (83, "unknown"),
            (84, "unknown"),
            (85, "snow_showers"),
            (86, "snow_showers"),
            (87, "unknown"),
            (94, "unknown"),
            (95, "thunderstorm"),
            (99, "thunderstorm"),
            (100, "unknown"),
            (-1, "unknown"),
            (1000, "unknown"),
            (i32::MAX, "unknown"),
        ];
        for (code, expected) in cases {
            assert_eq!(condition_for_wmo(code), expected, "WMO code {code}");
        }
    }

    #[test]
    fn a_new_schedule_is_due_once_enabled_with_a_place() {
        let state = WeatherState::new(None);
        assert!(state.is_due(true, NOW));
        assert!(!state.is_due(false, NOW));
        assert!(!state.is_due(false, NOW + 60 * MINUTE));
    }

    #[test]
    fn a_success_is_due_again_every_thirty_minutes() {
        let mut state = succeeded_with(OK_CLEAR);
        assert!(!state.is_due(true, NOW));
        assert!(!state.is_due(true, NOW + 30 * MINUTE - 1));
        assert!(state.is_due(true, NOW + 30 * MINUTE));

        assert_eq!(
            state.on_response(200, OK_RAIN, NOW + 30 * MINUTE),
            ResponseOutcome::Updated
        );
        assert!(!state.is_due(true, NOW + 60 * MINUTE - 1));
        assert!(state.is_due(true, NOW + 60 * MINUTE));
    }

    #[test]
    fn disabled_weather_is_never_due() {
        let state = succeeded_with(OK_CLEAR);
        assert!(!state.is_due(false, NOW + 30 * MINUTE));
        assert!(!state.is_due(false, NOW + 24 * 60 * MINUTE));
    }

    #[test]
    fn a_clock_moved_back_is_due() {
        let state = succeeded_with(OK_CLEAR);
        assert!(state.is_due(true, NOW - MINUTE));

        let mut failing = WeatherState::new(None);
        failing.on_timeout(NOW);
        assert!(failing.is_due(true, NOW - MINUTE));
    }

    #[test]
    fn backoff_after_failures_is_five_fifteen_then_thirty_minutes() {
        let mut state = WeatherState::new(None);
        assert_eq!(state.on_response(500, b"", NOW), ResponseOutcome::Failed);
        assert!(!state.is_due(true, NOW + FIRST_RETRY_MS - 1));
        assert!(state.is_due(true, NOW + 5 * MINUTE));

        // A timeout is status 0 and counts as the second failure.
        let second = NOW + 5 * MINUTE;
        state.on_timeout(second);
        assert!(!state.is_due(true, second + 15 * MINUTE - 1));
        assert!(state.is_due(true, second + 15 * MINUTE));

        // The third failure and later ones wait the normal 30 minutes.
        let third = second + 15 * MINUTE;
        assert_eq!(state.on_response(0, b"", third), ResponseOutcome::Failed);
        assert!(!state.is_due(true, third + 30 * MINUTE - 1));
        assert!(state.is_due(true, third + 30 * MINUTE));
        state.on_timeout(third + 30 * MINUTE);
        assert!(state.is_due(true, third + 60 * MINUTE));
    }

    #[test]
    fn a_success_after_failures_returns_to_the_thirty_minute_schedule() {
        let mut state = WeatherState::new(None);
        state.on_timeout(NOW);
        state.on_timeout(NOW + 5 * MINUTE);
        assert_eq!(
            state.on_response(200, OK_CLEAR, NOW + 20 * MINUTE),
            ResponseOutcome::Updated
        );
        assert!(!state.is_due(true, NOW + 20 * MINUTE + 30 * MINUTE - 1));
        assert!(state.is_due(true, NOW + 20 * MINUTE + 30 * MINUTE));
    }

    #[test]
    fn a_failure_after_a_success_backs_off_from_the_attempt() {
        let mut state = succeeded_with(OK_CLEAR);
        let failed_at = NOW + 30 * MINUTE;
        assert_eq!(
            state.on_response(503, b"", failed_at),
            ResponseOutcome::Failed
        );
        assert!(!state.is_due(true, failed_at + 5 * MINUTE - 1));
        assert!(state.is_due(true, failed_at + 5 * MINUTE));
        // The old reading stays, so the view keeps it while it is fresh.
        assert_eq!(state.cache().map(|cache| cache.temperature_c), Some(24.6));
    }

    #[test]
    fn ok_clear_is_an_update_with_its_reading() {
        let mut state = WeatherState::new(None);
        assert_eq!(
            state.on_response(200, OK_CLEAR, NOW),
            ResponseOutcome::Updated
        );
        assert_eq!(
            state.cache(),
            Some(&cache_at(NOW, 24.6, 0)),
            "the cache holds the temperature and the WMO code"
        );
        let view = state.reading(NOW);
        assert_eq!(view.temperature_c, Some(24.6));
        assert_eq!(view.condition, Some("clear"));
        assert_eq!(view.reason, None);
        assert_eq!(view.humidity_pct, Some(58.0));
        assert_eq!(view.wind_kmh, Some(9.4));
    }

    #[test]
    fn ok_rain_maps_to_rain() {
        let state = succeeded_with(OK_RAIN);
        assert_eq!(state.cache(), Some(&cache_at(NOW, 19.8, 61)));
        let view = state.reading(NOW);
        assert_eq!(view.condition, Some("rain"));
        assert_eq!(view.humidity_pct, Some(93.0));
        assert_eq!(view.wind_kmh, Some(13.6));
    }

    #[test]
    fn ok_thunderstorm_maps_to_thunderstorm() {
        let state = succeeded_with(OK_THUNDERSTORM);
        assert_eq!(state.cache(), Some(&cache_at(NOW, 22.3, 95)));
        assert_eq!(state.reading(NOW).condition, Some("thunderstorm"));
    }

    #[test]
    fn missing_current_is_a_failure_and_keeps_the_old_cache() {
        let mut state = succeeded_with(OK_CLEAR);
        assert_eq!(
            state.on_response(200, MISSING_CURRENT, NOW + 30 * MINUTE),
            ResponseOutcome::Failed
        );
        assert_eq!(state.cache(), Some(&cache_at(NOW, 24.6, 0)));
        assert!(!state.is_due(true, NOW + 30 * MINUTE + 5 * MINUTE - 1));
    }

    #[test]
    fn malformed_json_is_a_failure() {
        let mut state = WeatherState::new(None);
        assert_eq!(
            state.on_response(200, MALFORMED, NOW),
            ResponseOutcome::Failed
        );
        assert_eq!(state.cache(), None);
        assert!(!state.dirty());
    }

    #[test]
    fn an_error_400_body_is_a_failure() {
        let mut state = WeatherState::new(None);
        assert_eq!(
            state.on_response(400, ERROR_400, NOW),
            ResponseOutcome::Failed
        );
        assert_eq!(state.cache(), None);
    }

    #[test]
    fn any_status_other_than_200_is_a_failure_even_with_a_good_body() {
        for status in [0_u16, 201, 204, 301, 304, 400, 403, 404, 429, 500, 503] {
            let mut state = WeatherState::new(None);
            assert_eq!(
                state.on_response(status, OK_CLEAR, NOW),
                ResponseOutcome::Failed,
                "status {status}"
            );
            assert_eq!(state.cache(), None, "status {status} must not cache");
        }
    }

    #[test]
    fn bodies_without_usable_current_values_are_failures() {
        let bodies: [&[u8]; 7] = [
            br#"{"current": null}"#,
            br#"{"current": {"temperature_2m": 20.0}}"#,
            br#"{"current": {"weather_code": 1}}"#,
            br#"{"current": {"temperature_2m": "20.0", "weather_code": 1}}"#,
            br#"{"current": {"temperature_2m": 20.0, "weather_code": 1.5}}"#,
            br#"[]"#,
            br#"{"current": {"temperature_2m": 20.0, "weather_code": 1}, "current": {}}"#,
        ];
        for body in bodies {
            let mut state = WeatherState::new(None);
            assert_eq!(
                state.on_response(200, body, NOW),
                ResponseOutcome::Failed,
                "body {}",
                String::from_utf8_lossy(body)
            );
        }
    }

    #[test]
    fn a_body_of_exactly_64_kib_is_accepted_and_one_byte_more_is_not() {
        let mut padded = OK_CLEAR.to_vec();
        padded.resize(MAX_BODY_BYTES, b' ');
        let mut state = WeatherState::new(None);
        assert_eq!(
            state.on_response(200, &padded, NOW),
            ResponseOutcome::Updated
        );

        padded.push(b' ');
        let mut state = WeatherState::new(None);
        assert_eq!(
            state.on_response(200, &padded, NOW),
            ResponseOutcome::Failed
        );
    }

    #[test]
    fn a_reading_is_not_shown_before_any_attempt_and_no_reason_is_given() {
        let state = WeatherState::new(None);
        let view = state.reading(NOW);
        assert_eq!(view.temperature_c, None);
        assert_eq!(view.condition, None);
        assert_eq!(view.reason, None);
    }

    #[test]
    fn offline_reason_appears_after_a_failure_with_no_fresh_cache() {
        let mut state = WeatherState::new(None);
        state.on_response(500, b"", NOW);
        let view = state.reading(NOW);
        assert_eq!(view.reason, Some(Reason::Offline));
        assert_eq!(view.temperature_c, None);
        assert_eq!(view.condition, None);
        assert_eq!(view.humidity_pct, None);
        assert_eq!(view.wind_kmh, None);
    }

    #[test]
    fn offline_reason_clears_on_the_next_success() {
        let mut state = WeatherState::new(None);
        state.on_timeout(NOW);
        state.on_response(200, OK_CLEAR, NOW + 5 * MINUTE);
        assert_eq!(state.reading(NOW + 5 * MINUTE).reason, None);
    }

    #[test]
    fn a_failure_with_a_fresh_cache_shows_the_cache_without_the_reason() {
        let mut state = succeeded_with(OK_CLEAR);
        state.on_timeout(NOW + 30 * MINUTE);
        let view = state.reading(NOW + 30 * MINUTE);
        assert_eq!(view.temperature_c, Some(24.6));
        assert_eq!(view.condition, Some("clear"));
        assert_eq!(view.reason, None);
    }

    #[test]
    fn a_cache_older_than_three_hours_is_not_shown() {
        let state = WeatherState::new(Some(cache_at(NOW, 18.0, 3)));
        let just_fresh = state.reading(NOW + 3 * 60 * MINUTE - 1);
        assert_eq!(just_fresh.temperature_c, Some(18.0));
        assert_eq!(just_fresh.condition, Some("cloudy"));

        let stale = state.reading(NOW + 3 * 60 * MINUTE);
        assert_eq!(stale.temperature_c, None);
        assert_eq!(stale.condition, None);
        assert_eq!(stale.reason, None, "no attempt has failed yet");
    }

    #[test]
    fn a_stale_cache_with_a_failed_attempt_gives_offline() {
        let mut state = WeatherState::new(Some(cache_at(NOW, 18.0, 3)));
        let later = NOW + 4 * 60 * MINUTE;
        state.on_timeout(later);
        let view = state.reading(later);
        assert_eq!(view.temperature_c, None);
        assert_eq!(view.reason, Some(Reason::Offline));
    }

    #[test]
    fn a_stale_cache_is_retried_at_once_after_a_restart() {
        let state = WeatherState::new(Some(cache_at(NOW - 40 * MINUTE, 18.0, 3)));
        assert!(state.is_due(true, NOW));
    }

    #[test]
    fn not_configured_view_names_the_reason() {
        let view = WeatherView::not_configured();
        assert_eq!(view.reason, Some(Reason::NotConfigured));
        assert_eq!(view.temperature_c, None);
        assert_eq!(view.condition, None);
    }

    #[test]
    fn dirty_is_set_by_an_update_and_cleared_by_the_shell() {
        let mut state = WeatherState::new(None);
        assert!(!state.dirty());
        state.on_response(200, OK_CLEAR, NOW);
        assert!(state.dirty());
        state.clear_dirty();
        assert!(!state.dirty());

        state.on_timeout(NOW + 30 * MINUTE);
        assert!(!state.dirty(), "a failure changes nothing that is stored");
    }

    #[test]
    fn the_cache_round_trips_through_state_json() {
        let dir = TempDir::new("round-trip");
        let mut state = WeatherState::new(None);
        state.on_response(200, OK_RAIN, NOW);
        let stored = state.cache().cloned();

        let file = StateFile {
            weather_cache: stored.clone(),
            ..StateFile::default()
        };
        file.store(dir.path()).expect("store state");

        let on_disk: serde_json::Value =
            serde_json::from_slice(&fs::read(dir.path().join("state.json")).unwrap()).unwrap();
        assert_eq!(
            on_disk["weather_cache"],
            json!({"fetched_at_ms": NOW, "temperature_c": 19.8, "weather_code": 61})
        );

        let loaded = StateFile::load(dir.path());
        assert_eq!(loaded.weather_cache, stored);

        let restored = WeatherState::new(loaded.weather_cache);
        assert_eq!(restored.cache(), state.cache());
        assert!(!restored.dirty());
        let view = restored.reading(NOW);
        assert_eq!(view.temperature_c, Some(19.8));
        assert_eq!(view.condition, Some("rain"));
        assert_eq!(view.humidity_pct, None, "humidity is kept in memory only");
        assert_eq!(view.wind_kmh, None, "wind is kept in memory only");
        assert!(!restored.is_due(true, NOW + 30 * MINUTE - 1));
        assert!(restored.is_due(true, NOW + 30 * MINUTE));
    }
}
