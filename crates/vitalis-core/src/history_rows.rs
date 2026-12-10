//! Series keys of instance-based panel rows (temperature zones, fans and power rails), and the
//! `history` member that tells a shell which series a panel row charts.
//!
//! These rows are named by the label the sensor reports, not by a fixed id. A label can hold any
//! text, so it is sanitized before it becomes part of a series key: the history query splits keys
//! on commas, and a key must stay short and printable. The helpers here are pure.
//!
//! The row-to-series table lives in `panel.rs`, next to the rows it describes: each builder names
//! the keys of its row (contracts section 2) and [`RowHistory::member`] turns them into the member.
//! A key is listed only when the history gate keeps it, so a shell never offers a chart that cannot
//! have data.

use std::collections::HashSet;

use serde_json::{json, Value};

use crate::catalog::series_unit;
use crate::frame::KeptHistory;

/// Most series that one row can chart.
pub const MAX_ROW_SERIES: usize = 4;

/// Legend role of a series: the performance cores.
pub const ROLE_PERFORMANCE: u8 = 1;
/// Legend role of a series: the efficiency cores.
pub const ROLE_EFFICIENCY: u8 = 2;
/// Legend role of a series: the download rate.
pub const ROLE_DOWNLOAD: u8 = 3;
/// Legend role of a series: the upload rate.
pub const ROLE_UPLOAD: u8 = 4;

/// One series of a row: its key and its legend role, `None` when the legend uses the row label.
pub type RowSeries<'a> = (&'a str, Option<u8>);

/// Builds the `history` members of one panel reply from the history gate of the handle.
#[derive(Clone, Copy)]
pub(crate) struct RowHistory<'a> {
    /// `None` when the handle has no runtime (the settings role): then no row has history.
    kept: Option<KeptHistory<'a>>,
}

impl<'a> RowHistory<'a> {
    /// A builder over `kept`, or one that gives no member at all for `None`.
    pub(crate) fn new(kept: Option<KeptHistory<'a>>) -> Self {
        Self { kept }
    }

    /// The `history` member of a row with the series `series`: `{"unit", "series": [{"key", "role"?}]}`.
    /// A series that the gate does not keep, or whose key is unknown, is left out. `None` when none is
    /// left. The unit is that of the first series kept, and all the series of a row share it.
    pub(crate) fn member(&self, series: &[RowSeries<'_>]) -> Option<Value> {
        let kept = self.kept.as_ref()?;
        let mut unit = None;
        let mut listed = Vec::with_capacity(series.len().min(MAX_ROW_SERIES));
        for &(key, role) in series.iter().take(MAX_ROW_SERIES) {
            if !kept.keeps(key) {
                continue;
            }
            let Some(key_unit) = series_unit(key) else {
                continue;
            };
            debug_assert!(
                unit.is_none() || unit == Some(key_unit),
                "the series of a row share one unit"
            );
            unit.get_or_insert(key_unit);
            listed.push(match role {
                Some(role) => json!({ "key": key, "role": role }),
                None => json!({ "key": key }),
            });
        }
        Some(json!({ "unit": unit?.code(), "series": listed }))
    }

    /// The member of a power rail row. A rail is kept by the Temperature indicator, and the processor
    /// rail also by the CPU indicator, so the check is the rail's own and not the key's.
    pub(crate) fn rail_member(&self, key: &str, cpu_rail: bool) -> Option<Value> {
        if !self.kept.as_ref()?.keeps_power_rail(cpu_rail) {
            return None;
        }
        self.member(&[(key, None)])
    }
}

/// Longest sanitized label in bytes, before a `#<n>` duplicate suffix.
pub const MAX_LABEL_BYTES: usize = 48;

/// Label used when the sensor reports an empty label, so the key never ends in a bare dot.
const EMPTY_LABEL: &str = "_";

/// The sanitized form of a sensor label, without duplicate handling.
///
/// Each `,` and each control character becomes `_`, and the result is cut at [`MAX_LABEL_BYTES`] on a
/// character boundary. Then each whitespace character at the start or the end of the cut result becomes `_`,
/// because the history query trims every name it is given (`char::is_whitespace`, as `str::trim` does), so a key
/// that starts or ends with one could not be read back. An empty label becomes `_`.
pub fn series_label(raw: &str) -> String {
    let mut cut = String::with_capacity(raw.len().min(MAX_LABEL_BYTES));
    for c in raw.chars() {
        let replacement = if c == ',' || c.is_control() { '_' } else { c };
        if cut.len() + replacement.len_utf8() > MAX_LABEL_BYTES {
            break;
        }
        cut.push(replacement);
    }
    if cut.is_empty() {
        return EMPTY_LABEL.to_owned();
    }
    let chars: Vec<char> = cut.chars().collect();
    let first = chars
        .iter()
        .position(|c| !c.is_whitespace())
        .unwrap_or(chars.len());
    let last = chars
        .iter()
        .rposition(|c| !c.is_whitespace())
        .map_or(0, |at| at + 1);
    chars
        .iter()
        .enumerate()
        .map(|(at, &c)| {
            if c.is_whitespace() && (at < first || at >= last) {
                '_'
            } else {
                c
            }
        })
        .collect()
}

/// The labels already used in one reading. A label used before gets `#2`, `#3` in reading order.
///
/// Make one set per reading and feed it the labels in the order the sensor lists them. The suffix
/// follows the cut, so a duplicate label can be up to two bytes longer than [`MAX_LABEL_BYTES`].
#[derive(Debug, Default, Clone)]
pub struct LabelSet {
    used: HashSet<String>,
}

impl LabelSet {
    /// An empty set, for the first label of a reading.
    pub fn new() -> Self {
        Self::default()
    }

    /// A set in which `reserved` labels are already taken, so that no sensor label can reach a
    /// key that has a fixed meaning. A rail named `total` becomes `total#2`, and `pwr.total`
    /// stays the key of the total power.
    pub fn reserving(reserved: &[&str]) -> Self {
        Self {
            used: reserved.iter().map(|label| (*label).to_owned()).collect(),
        }
    }

    /// The unique series label of `raw` in this reading.
    pub fn label(&mut self, raw: &str) -> String {
        let base = series_label(raw);
        if self.used.insert(base.clone()) {
            return base;
        }
        // A real label such as `a#2` can already hold the suffix, so test each candidate.
        for number in 2u32.. {
            let candidate = format!("{base}#{number}");
            if self.used.insert(candidate.clone()) {
                return candidate;
            }
        }
        unreachable!("the duplicate counter is unbounded")
    }
}

/// The series labels of one reading, in reading order, one per sensor. A sensor that has no name,
/// or only blanks, gets `<fallback> <n>` with `n` counting from 1 at its position in the reading,
/// so its key follows the sensor order that the platform reports. Every sensor of the reading is
/// labelled, whether or not it has a value this tick, so a label does not move when a neighbour
/// loses its reading. `reserved` holds the labels that other keys of the family already use.
pub fn reading_labels<'a>(
    names: impl IntoIterator<Item = Option<&'a str>>,
    fallback: &str,
    reserved: &[&str],
) -> Vec<String> {
    let mut set = LabelSet::reserving(reserved);
    names
        .into_iter()
        .enumerate()
        .map(
            |(position, name)| match name.filter(|text| !text.trim().is_empty()) {
                Some(text) => set.label(text),
                None => set.label(&format!("{fallback} {}", position + 1)),
            },
        )
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::settings::{IndicatorSetting, Settings};
    use vitalis_sensors::ProbeResult;

    /// Settings in which only the listed indicators are monitored: visible, and none keeps its history while hidden.
    fn visible_only(ids: &[&str]) -> Settings {
        let indicators = [
            "cpu", "mem", "tmp", "net.down", "net.up", "gpu", "vram", "gtp",
        ]
        .iter()
        .map(|id| IndicatorSetting {
            id: (*id).to_owned(),
            visible: ids.contains(id),
            keep_history_hidden: false,
            ..IndicatorSetting::default()
        })
        .collect();
        Settings {
            indicators,
            ..Settings::default()
        }
    }

    #[test]
    fn a_member_lists_the_unit_the_keys_and_the_roles() {
        let settings = visible_only(&["net.down", "net.up"]);
        let probe = ProbeResult::default();
        let rows = RowHistory::new(Some(KeptHistory::of(&settings, &probe, &[])));
        let member = rows
            .member(&[
                ("net.rx", Some(ROLE_DOWNLOAD)),
                ("net.tx", Some(ROLE_UPLOAD)),
            ])
            .expect("a member");
        assert_eq!(
            member,
            json!({"unit": 3, "series": [
                {"key": "net.rx", "role": 3},
                {"key": "net.tx", "role": 4},
            ]})
        );
    }

    #[test]
    fn a_member_leaves_out_the_series_that_are_not_kept() {
        let settings = visible_only(&["net.down"]);
        let probe = ProbeResult::default();
        let rows = RowHistory::new(Some(KeptHistory::of(&settings, &probe, &[])));
        let member = rows
            .member(&[
                ("net.rx", Some(ROLE_DOWNLOAD)),
                ("net.tx", Some(ROLE_UPLOAD)),
            ])
            .expect("a member");
        assert_eq!(
            member,
            json!({"unit": 3, "series": [{"key": "net.rx", "role": 3}]})
        );
        assert_eq!(rows.member(&[("net.tx", None)]), None);
    }

    #[test]
    fn a_member_has_no_unit_without_a_series_and_none_for_an_unknown_key() {
        let settings = visible_only(&["cpu"]);
        let probe = ProbeResult::default();
        let rows = RowHistory::new(Some(KeptHistory::of(&settings, &probe, &[])));
        assert_eq!(rows.member(&[]), None);
        assert_eq!(rows.member(&[("cpu.nothing", None)]), None);
        assert_eq!(
            rows.member(&[("cpu.freq.p", Some(ROLE_PERFORMANCE))]),
            Some(json!({"unit": 5, "series": [{"key": "cpu.freq.p", "role": 1}]}))
        );
    }

    #[test]
    fn a_member_lists_at_most_four_series() {
        let settings = visible_only(&["cpu", "mem"]);
        let probe = ProbeResult::default();
        let rows = RowHistory::new(Some(KeptHistory::of(&settings, &probe, &[])));
        // Five series that are all kept and share the percent unit: the fifth is cut.
        let member = rows
            .member(&[
                ("cpu.user", None),
                ("cpu.system", None),
                ("cpu.class.p", None),
                ("cpu.class.e", None),
                ("mem.used", None),
            ])
            .expect("a member");
        let keys: Vec<&str> = member["series"]
            .as_array()
            .expect("a list")
            .iter()
            .filter_map(|entry| entry["key"].as_str())
            .collect();
        assert_eq!(keys.len(), MAX_ROW_SERIES);
        assert_eq!(
            keys,
            ["cpu.user", "cpu.system", "cpu.class.p", "cpu.class.e"]
        );
    }

    #[test]
    fn a_member_needs_the_runtime_gate() {
        assert_eq!(RowHistory::new(None).member(&[("cpu.user", None)]), None);
        assert_eq!(RowHistory::new(None).rail_member("pwr.CPU", true), None);
    }

    #[test]
    fn a_rail_is_kept_by_the_temperature_indicator_and_the_processor_rail_also_by_the_cpu_one() {
        let probe = ProbeResult::default();
        let cpu_only = visible_only(&["cpu"]);
        let rows = RowHistory::new(Some(KeptHistory::of(&cpu_only, &probe, &[])));
        assert!(rows.rail_member("pwr.CPU Energy", true).is_some());
        assert_eq!(rows.rail_member("pwr.GPU Energy", false), None);
        let tmp_only = visible_only(&["tmp"]);
        let rows = RowHistory::new(Some(KeptHistory::of(&tmp_only, &probe, &[])));
        assert!(rows.rail_member("pwr.GPU Energy", false).is_some());
    }

    #[test]
    fn a_reserved_label_is_taken_before_the_first_sensor() {
        let mut set = LabelSet::reserving(&["total", "system"]);
        assert_eq!(set.label("total"), "total#2");
        assert_eq!(set.label("CPU"), "CPU");
    }

    #[test]
    fn unnamed_sensors_are_labelled_by_position() {
        let labels = reading_labels([None, Some("Left"), Some("  "), Some("Left")], "Fan", &[]);
        assert_eq!(labels, ["Fan 1", "Left", "Fan 3", "Left#2"]);
    }

    #[test]
    fn reading_labels_honor_the_reserved_labels() {
        let labels = reading_labels([Some("total"), Some("CPU")], "Rail", &["total"]);
        assert_eq!(labels, ["total#2", "CPU"]);
    }

    #[test]
    fn a_plain_label_is_unchanged() {
        assert_eq!(series_label("CPU Package"), "CPU Package");
    }

    #[test]
    fn commas_become_underscores() {
        assert_eq!(series_label("a,b,,c"), "a_b__c");
    }

    #[test]
    fn control_characters_become_underscores() {
        assert_eq!(series_label("a\tb\nc\u{0}d\u{7f}e"), "a_b_c_d_e");
    }

    #[test]
    fn only_leading_and_trailing_spaces_are_replaced() {
        assert_eq!(series_label("  Zone 1 "), "__Zone 1_");
        assert_eq!(series_label("   "), "___");
    }

    #[test]
    fn the_edge_rule_applies_after_the_cut() {
        // The cut leaves a space at the end: it is replaced, so the trimmed key reads back whole.
        let raw = format!("{} y", "x".repeat(47));
        let label = series_label(&raw);
        assert_eq!(label, format!("{}_", "x".repeat(47)));
        assert_eq!(label.trim(), label);
        // A space inside the cut result stays.
        let inside = format!("{} y", "x".repeat(46));
        assert_eq!(series_label(&inside), inside);
    }

    #[test]
    fn unicode_whitespace_at_the_edges_is_replaced_and_the_label_reads_back() {
        assert_eq!(series_label("total\u{a0}"), "total_");
        assert_eq!(
            series_label("\u{3000}Zone\u{2003}1\u{a0}"),
            "_Zone\u{2003}1_"
        );
        for raw in ["total\u{a0}", "\u{a0}", " \u{a0} x \u{a0} "] {
            let label = series_label(raw);
            assert_eq!(label.trim(), label, "{raw:?}");
        }
    }

    #[test]
    fn a_rail_named_total_with_a_no_break_space_does_not_take_the_total_key() {
        let labels = reading_labels([Some("total\u{a0}"), Some("total")], "Power", &["total"]);
        assert_eq!(labels, ["total_", "total#2"]);
    }

    #[test]
    fn an_empty_label_becomes_one_underscore() {
        assert_eq!(series_label(""), "_");
    }

    #[test]
    fn the_cut_is_at_48_bytes() {
        let raw = "x".repeat(60);
        assert_eq!(series_label(&raw), "x".repeat(48));
        let exact = "y".repeat(48);
        assert_eq!(series_label(&exact), exact);
    }

    #[test]
    fn the_cut_never_splits_a_multi_byte_character() {
        // 47 ASCII bytes plus a 2-byte character: 49 bytes, so the character does not fit.
        let raw = format!("{}\u{e9}z", "x".repeat(47));
        let label = series_label(&raw);
        assert_eq!(label, "x".repeat(47));
        // 46 ASCII bytes plus a 2-byte character: 48 bytes fit exactly.
        let raw = format!("{}\u{e9}z", "x".repeat(46));
        let label = series_label(&raw);
        assert_eq!(label.len(), 48);
        assert!(label.ends_with('\u{e9}'));
        // A 3-byte character at the boundary.
        let raw = format!("{}\u{20ac}", "x".repeat(46));
        assert_eq!(series_label(&raw), "x".repeat(46));
    }

    #[test]
    fn a_label_that_is_replaced_before_the_cut_counts_its_new_bytes() {
        let raw = format!(",{}", "x".repeat(60));
        let label = series_label(&raw);
        assert_eq!(label.len(), 48);
        assert!(label.starts_with("_x"));
    }

    #[test]
    fn duplicates_get_numbered_in_reading_order() {
        let mut set = LabelSet::new();
        assert_eq!(set.label("Fan"), "Fan");
        assert_eq!(set.label("Fan"), "Fan#2");
        assert_eq!(set.label("Other"), "Other");
        assert_eq!(set.label("Fan"), "Fan#3");
    }

    #[test]
    fn labels_that_collapse_to_the_same_text_are_duplicates() {
        let mut set = LabelSet::new();
        assert_eq!(set.label("a,b"), "a_b");
        assert_eq!(set.label("a;b".replace(';', ",").as_str()), "a_b#2");
        assert_eq!(set.label("a_b"), "a_b#3");
    }

    #[test]
    fn a_real_label_with_a_suffix_does_not_collide() {
        let mut set = LabelSet::new();
        assert_eq!(set.label("Fan#2"), "Fan#2");
        assert_eq!(set.label("Fan"), "Fan");
        assert_eq!(set.label("Fan"), "Fan#3");
    }

    #[test]
    fn empty_labels_are_duplicates_of_each_other() {
        let mut set = LabelSet::new();
        assert_eq!(set.label(""), "_");
        assert_eq!(set.label(""), "_#2");
    }

    #[test]
    fn each_reading_has_its_own_set() {
        let mut first = LabelSet::new();
        let mut second = LabelSet::new();
        assert_eq!(first.label("Fan"), "Fan");
        assert_eq!(second.label("Fan"), "Fan");
    }
}
