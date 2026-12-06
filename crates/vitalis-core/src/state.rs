//! Alert thresholds, inverted battery handling and state codes.

use crate::catalog::{IndicatorDef, State};

/// Alert thresholds of one indicator and the user's alert color flag.
///
/// `warn` and `crit` are `None` for indicators without thresholds (network rates and weather).
/// When `inverted` is `true` (battery charge), lower values are worse and both comparisons are
/// "at or below".
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Thresholds {
    /// Warning threshold, `None` when the indicator has none.
    pub warn: Option<f32>,
    /// Critical threshold, `None` when the indicator has none.
    pub crit: Option<f32>,
    /// `true` when lower values are worse (battery charge).
    pub inverted: bool,
    /// The user's alert color setting. It never changes the state returned by [`Thresholds::state`].
    pub alert_color: bool,
}

impl Thresholds {
    /// The state of a reading, following the indicator state transitions of contracts.md.
    ///
    /// A missing or NaN value gives `Unavailable`. An available value of an indicator with neither
    /// threshold gives `NoThresholds`. Otherwise the critical check runs first, so `Critical` wins
    /// whenever the critical threshold is reached, even if it sits on the wrong side of the warning
    /// threshold.
    pub fn state(&self, value: Option<f32>) -> State {
        let value = match value {
            Some(v) if !v.is_nan() => v,
            _ => return State::Unavailable,
        };
        if self.warn.is_none() && self.crit.is_none() {
            return State::NoThresholds;
        }
        // Inverted indicators are worse when lower, so "reached" means at or below the threshold.
        let reached = |threshold: f32| {
            if self.inverted {
                value <= threshold
            } else {
                value >= threshold
            }
        };
        if self.crit.is_some_and(reached) {
            State::Critical
        } else if self.warn.is_some_and(reached) {
            State::Warning
        } else {
            State::Normal
        }
    }

    /// `true` when the value should be drawn in the alert color: the alert color flag is on and the
    /// state is `Warning` or `Critical`.
    pub fn color_alert(&self, state: State) -> bool {
        self.alert_color && matches!(state, State::Warning | State::Critical)
    }

    /// Thresholds of an indicator from the catalog defaults, with the alert color on.
    pub fn from_indicator(def: &IndicatorDef) -> Thresholds {
        Thresholds {
            warn: def.default_warn,
            crit: def.default_crit,
            inverted: def.inverted,
            alert_color: true,
        }
    }
}

/// Stable key of a state, which each shell maps to its own word ("Normal", "Atenção", "Crítico").
pub fn state_word_key(state: State) -> &'static str {
    match state {
        State::Normal => "normal",
        State::Warning => "warning",
        State::Critical => "critical",
        State::Unavailable => "unavailable",
        State::NoThresholds => "no_thresholds",
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::catalog::indicator;

    /// Non-inverted thresholds with the alert color on.
    fn upward(warn: f32, crit: f32) -> Thresholds {
        Thresholds {
            warn: Some(warn),
            crit: Some(crit),
            inverted: false,
            alert_color: true,
        }
    }

    /// Battery thresholds of the catalog: warning at 20 or less, critical at 10 or less.
    fn battery() -> Thresholds {
        Thresholds {
            warn: Some(20.0),
            crit: Some(10.0),
            inverted: true,
            alert_color: true,
        }
    }

    #[test]
    fn normal_below_warning() {
        let t = upward(70.0, 90.0);
        assert_eq!(t.state(Some(0.0)), State::Normal);
        assert_eq!(t.state(Some(69.9)), State::Normal);
    }

    #[test]
    fn warning_at_exactly_warn() {
        let t = upward(70.0, 90.0);
        assert_eq!(t.state(Some(70.0)), State::Warning);
        assert_eq!(t.state(Some(89.9)), State::Warning);
    }

    #[test]
    fn critical_at_exactly_crit() {
        let t = upward(70.0, 90.0);
        assert_eq!(t.state(Some(90.0)), State::Critical);
    }

    #[test]
    fn values_above_thresholds() {
        let t = upward(70.0, 90.0);
        assert_eq!(t.state(Some(95.0)), State::Critical);
        assert_eq!(t.state(Some(100.0)), State::Critical);
        assert_eq!(t.state(Some(250.0)), State::Critical);
    }

    #[test]
    fn inverted_battery_is_at_or_below() {
        let t = battery();
        assert_eq!(t.state(Some(100.0)), State::Normal);
        assert_eq!(t.state(Some(21.0)), State::Normal);
        assert_eq!(t.state(Some(20.0)), State::Warning);
        assert_eq!(t.state(Some(15.0)), State::Warning);
        assert_eq!(t.state(Some(10.0)), State::Critical);
        assert_eq!(t.state(Some(5.0)), State::Critical);
        assert_eq!(t.state(Some(0.0)), State::Critical);
    }

    #[test]
    fn alert_color_off_keeps_state_code() {
        let t = Thresholds {
            alert_color: false,
            ..upward(70.0, 90.0)
        };
        assert_eq!(t.state(Some(75.0)), State::Warning);
        assert_eq!(t.state(Some(95.0)), State::Critical);
        assert_eq!(t.state(Some(75.0)).code(), 1);
        assert_eq!(t.state(Some(95.0)).code(), 2);
        assert!(!t.color_alert(State::Warning));
        assert!(!t.color_alert(State::Critical));
    }

    #[test]
    fn color_alert_only_for_warning_and_critical() {
        let t = upward(70.0, 90.0);
        assert!(t.color_alert(State::Warning));
        assert!(t.color_alert(State::Critical));
        assert!(!t.color_alert(State::Normal));
        assert!(!t.color_alert(State::Unavailable));
        assert!(!t.color_alert(State::NoThresholds));
    }

    #[test]
    fn unavailable_value_is_none_or_nan() {
        let t = upward(70.0, 90.0);
        assert_eq!(t.state(None), State::Unavailable);
        assert_eq!(t.state(Some(f32::NAN)), State::Unavailable);
        assert_eq!(battery().state(None), State::Unavailable);
        assert_eq!(battery().state(Some(f32::NAN)), State::Unavailable);
    }

    #[test]
    fn no_thresholds_for_available_values() {
        let t = Thresholds {
            warn: None,
            crit: None,
            inverted: false,
            alert_color: true,
        };
        assert_eq!(t.state(Some(12_345.0)), State::NoThresholds);
        assert_eq!(t.state(Some(0.0)), State::NoThresholds);
        assert_eq!(t.state(None), State::Unavailable);
        assert_eq!(t.state(Some(f32::NAN)), State::Unavailable);
    }

    #[test]
    fn catalog_modules_without_thresholds() {
        for id in ["net.down", "net.up", "weather"] {
            let t = Thresholds::from_indicator(&indicator(id).unwrap());
            assert_eq!(t.warn, None, "warn of {id}");
            assert_eq!(t.crit, None, "crit of {id}");
            assert_eq!(t.state(Some(42.0)), State::NoThresholds, "state of {id}");
            assert_eq!(t.state(None), State::Unavailable, "missing state of {id}");
        }
    }

    #[test]
    fn warn_only_and_crit_only() {
        let warn_only = Thresholds {
            warn: Some(70.0),
            crit: None,
            inverted: false,
            alert_color: true,
        };
        assert_eq!(warn_only.state(Some(69.0)), State::Normal);
        assert_eq!(warn_only.state(Some(70.0)), State::Warning);
        assert_eq!(warn_only.state(Some(200.0)), State::Warning);

        let crit_only = Thresholds {
            warn: None,
            crit: Some(90.0),
            inverted: false,
            alert_color: true,
        };
        assert_eq!(crit_only.state(Some(89.0)), State::Normal);
        assert_eq!(crit_only.state(Some(90.0)), State::Critical);

        let inverted_warn_only = Thresholds {
            warn: Some(20.0),
            crit: None,
            inverted: true,
            alert_color: true,
        };
        assert_eq!(inverted_warn_only.state(Some(21.0)), State::Normal);
        assert_eq!(inverted_warn_only.state(Some(20.0)), State::Warning);
        assert_eq!(inverted_warn_only.state(Some(5.0)), State::Warning);

        let inverted_crit_only = Thresholds {
            warn: None,
            crit: Some(10.0),
            inverted: true,
            alert_color: true,
        };
        assert_eq!(inverted_crit_only.state(Some(11.0)), State::Normal);
        assert_eq!(inverted_crit_only.state(Some(10.0)), State::Critical);
    }

    #[test]
    fn non_inverted_crit_below_warn_is_defensive() {
        // Settings validation rejects crit < warn; the state logic still stays defined:
        // critical wins whenever the value reaches crit.
        let t = upward(90.0, 70.0);
        assert_eq!(t.state(Some(69.0)), State::Normal);
        assert_eq!(t.state(Some(70.0)), State::Critical);
        assert_eq!(t.state(Some(80.0)), State::Critical);
        assert_eq!(t.state(Some(95.0)), State::Critical);
    }

    #[test]
    fn from_indicator_uses_catalog_defaults() {
        let cpu = Thresholds::from_indicator(&indicator("cpu").unwrap());
        assert_eq!(
            cpu,
            Thresholds {
                warn: Some(70.0),
                crit: Some(90.0),
                inverted: false,
                alert_color: true,
            }
        );
        let tmp = Thresholds::from_indicator(&indicator("tmp").unwrap());
        assert_eq!(tmp.warn, Some(80.0));
        assert_eq!(tmp.crit, Some(95.0));
        assert!(!tmp.inverted);
        let disk = Thresholds::from_indicator(&indicator("disk:3").unwrap());
        assert_eq!(disk.warn, Some(70.0));
        assert_eq!(disk.crit, Some(90.0));
        let bat = Thresholds::from_indicator(&indicator("bat").unwrap());
        assert_eq!(
            bat,
            Thresholds {
                warn: Some(20.0),
                crit: Some(10.0),
                inverted: true,
                alert_color: true,
            }
        );
    }

    #[test]
    fn from_indicator_battery_follows_inverted_rule() {
        let bat = Thresholds::from_indicator(&indicator("bat").unwrap());
        assert_eq!(bat.state(Some(21.0)), State::Normal);
        assert_eq!(bat.state(Some(20.0)), State::Warning);
        assert_eq!(bat.state(Some(10.0)), State::Critical);
        assert_eq!(bat.state(Some(5.0)), State::Critical);
        assert_eq!(bat.state(None), State::Unavailable);
    }

    #[test]
    fn state_word_keys_are_stable() {
        assert_eq!(state_word_key(State::Normal), "normal");
        assert_eq!(state_word_key(State::Warning), "warning");
        assert_eq!(state_word_key(State::Critical), "critical");
        assert_eq!(state_word_key(State::Unavailable), "unavailable");
        assert_eq!(state_word_key(State::NoThresholds), "no_thresholds");
    }
}
