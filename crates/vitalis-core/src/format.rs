//! Number formatting: unit scaling, binary units, separators and tray text.
//!
//! The readouts follow the design package (`design/vitalis-design-system/README.md`): a space
//! between a number and its unit, `%` and `°` attached to the number, binary units (`KiB`,
//! `MiB`, `GiB`, `TiB`, `KiB/s`) and the separators of the system locale. Thousands take the
//! group separator, as in `1.513 rpm` (pt-BR). Unavailable values (NaN or infinite) show an em
//! dash, `—`. The one exception is bit/s, the unit of network rates chosen by the user: it uses
//! decimal steps (`kbit/s`, `Mbit/s`, `Gbit/s`, `Tbit/s`), as link speeds do.

use crate::catalog::Unit;
use crate::settings::NetUnit;

/// Text of an unavailable value.
const UNAVAILABLE: &str = "\u{2014}";

/// Longest long text in characters, the limit applied by `long_text`. The buffer
/// `VtReading.long_text` is `char long_text[20]`, so `frame.rs` copies at most 19 bytes of it
/// (`copy_to_fixed`). The degree sign and the em dash take more than one byte, so for those texts
/// the byte limit can be the stricter one.
const LONG_TEXT_MAX_CHARS: usize = 19;

/// Binary size and rate units, in ascending order.
const BINARY_UNITS: [&str; 5] = ["B", "KiB", "MiB", "GiB", "TiB"];

/// Network tray letters, in ascending order: KiB/s, MiB/s and GiB/s.
const NET_LETTERS: &[u8; 3] = b"KMG";

/// Tray letters of bit/s, in ascending order: kbit/s, Mbit/s, Gbit/s and Tbit/s. They are
/// lowercase, so `12m` (12 Mbit/s) never reads as `12M` (12 MiB/s). The tray starts at kbit/s, so
/// letter `i` is the unit `BIT_UNITS[i + 1]`.
const BIT_LETTERS: &[u8; 4] = b"kmgt";

/// Units of the bit/s long text, in ascending order: bit/s, kbit/s, Mbit/s, Gbit/s and Tbit/s.
const BIT_UNITS: [&str; 5] = ["bit/s", "kbit/s", "Mbit/s", "Gbit/s", "Tbit/s"];

/// Largest bit rate of the bit/s long text, 999.9 Tbit/s. A faster rate reads as this value, so
/// the text never needs more than 12 characters and is never cut inside its unit.
const BIT_RATE_MAX: f64 = 999.9e12;

/// Largest tray number of a network rate: three digits, as the tray holds them.
const TRAY_NUMBER_MAX: f64 = 999.0;

/// Decimal places beyond this are not meaningful for `f64` and would overflow the scaling.
const MAX_DECIMALS: u32 = 15;

/// Decimal and group separators of a locale, as passed to `vt_create` and `vt_set_locale`.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Locale {
    /// Decimal separator, `,` in pt-BR.
    pub decimal: char,
    /// Group (thousands) separator, `.` in pt-BR.
    pub group: char,
}

impl Default for Locale {
    /// pt-BR: `,` as decimal separator and `.` as group separator.
    fn default() -> Self {
        Locale {
            decimal: ',',
            group: '.',
        }
    }
}

impl Locale {
    /// Builds a locale from the separator strings of the shell. The first character of each
    /// string is used; an empty string keeps the pt-BR default for that separator.
    pub fn from_strs(decimal: &str, group: &str) -> Locale {
        let defaults = Locale::default();
        Locale {
            decimal: decimal.chars().next().unwrap_or(defaults.decimal),
            group: group.chars().next().unwrap_or(defaults.group),
        }
    }
}

/// Tray number of a reading, at most three characters, without any unit letter.
///
/// Percentages are clamped to 0 to 100. Other values are rounded to the nearest integer (halves
/// away from zero) and clamped to -99 to 999. Byte values give the number of [`net_tray`]
/// without its letter. NaN and infinite values give `—`.
pub fn tray_text(unit: Unit, value: f32) -> String {
    if !value.is_finite() {
        return UNAVAILABLE.to_string();
    }
    let value = f64::from(value);
    match unit {
        Unit::Bytes | Unit::BytesPerS => net_tray(value).0,
        Unit::Percent => (value.round().clamp(0.0, 100.0) as i64).to_string(),
        _ => (value.round().clamp(-99.0, 999.0) as i64).to_string(),
    }
}

/// Tray number and unit letter (`b'K'`, `b'M'` or `b'G'`) of a byte rate.
///
/// The number is a whole number of the unit from 0 to 999. KiB/s is used while the rounded
/// number stays below 1000, so 999.4 KiB/s reads `999` `K`. A value that rounds to 1000 moves
/// up to the next letter, so 1000 KiB/s reads `1` `M`. Above 999 GiB/s the number stays at
/// 999. Negative rates count as 0; NaN and infinite rates give `—` with `K`.
pub fn net_tray(bytes_per_s: f64) -> (String, u8) {
    if !bytes_per_s.is_finite() {
        return (UNAVAILABLE.to_string(), NET_LETTERS[0]);
    }
    let mut scaled = bytes_per_s.max(0.0) / 1024.0;
    let mut index = 0;
    while index + 1 < NET_LETTERS.len() && scaled.round() >= 1000.0 {
        scaled /= 1024.0;
        index += 1;
    }
    let number = scaled.round().min(999.0) as u32;
    (number.to_string(), NET_LETTERS[index])
}

/// Tray number and unit letter (`b'k'`, `b'm'`, `b'g'` or `b't'`) of a byte rate in bit/s.
///
/// The rate is `bytes_per_s * 8` bit/s, and the steps are decimal: the number is in kbit/s, and it
/// moves up a letter while the rounded number reaches 1000, as [`net_tray`] does for bytes. So
/// 125 000 B/s (1000 kbit/s) reads `1` `m`, and above 999 Tbit/s the number stays at 999. Negative
/// rates count as 0; NaN and infinite rates give `—` with `k`.
pub fn net_tray_bits(bytes_per_s: f64) -> (String, u8) {
    if !bytes_per_s.is_finite() {
        return (UNAVAILABLE.to_string(), BIT_LETTERS[0]);
    }
    let mut scaled = bytes_per_s.max(0.0) * 8.0 / 1000.0;
    let mut index = 0;
    while index + 1 < BIT_LETTERS.len() && scaled.round() >= 1000.0 {
        scaled /= 1000.0;
        index += 1;
    }
    let number = scaled.round().min(TRAY_NUMBER_MAX) as u32;
    (number.to_string(), BIT_LETTERS[index])
}

/// Tray number and unit letter of a byte rate in the unit chosen for a network indicator.
///
/// [`NetUnit::Auto`] is [`net_tray`] and [`NetUnit::Bit`] is [`net_tray_bits`]. A fixed unit gives
/// the whole number of KiB/s (`K`) or MiB/s (`M`), rounded to the nearest integer like the
/// automatic tray, so a rate below half a unit shows `0`; the owner chose that. A number above 999
/// has more digits than the tray holds, so that reading uses the automatic unit instead and no digit
/// is cut. NaN and infinite rates give `—` with the chosen letter.
pub fn net_tray_in(bytes_per_s: f64, unit: NetUnit) -> (String, u8) {
    let (divisor, letter) = match unit {
        NetUnit::Auto => return net_tray(bytes_per_s),
        NetUnit::Bit => return net_tray_bits(bytes_per_s),
        NetUnit::Kib => (1024.0, NET_LETTERS[0]),
        NetUnit::Mib => (1024.0 * 1024.0, NET_LETTERS[1]),
    };
    if !bytes_per_s.is_finite() {
        return (UNAVAILABLE.to_string(), letter);
    }
    let number = (bytes_per_s.max(0.0) / divisor).round();
    if number > TRAY_NUMBER_MAX {
        return net_tray(bytes_per_s);
    }
    ((number as u32).to_string(), letter)
}

/// Long text of a reading, at most 19 characters (the copy into `VtReading.long_text` keeps at
/// most 19 bytes), for example `14,4 GiB`, `25 KiB/s`, `53%`, `79°`, `3,82 GHz` or `1.513 rpm`.
/// NaN gives `—`.
pub fn long_text(unit: Unit, value: f32, locale: &Locale) -> String {
    let value = f64::from(value);
    let text = match unit {
        Unit::None => readout(value, 1, true, "", locale),
        Unit::Percent => readout(value, 0, false, "%", locale),
        Unit::Bytes => format_binary(value, "", locale),
        Unit::BytesPerS => format_binary(value, "/s", locale),
        Unit::Celsius => readout(value, 0, false, "°", locale),
        Unit::Hertz => format_frequency_hz(value, locale),
        Unit::Watts => readout(value, 1, true, " W", locale),
        Unit::Rpm => readout(value, 0, false, " rpm", locale),
        Unit::Fps => readout(value, 0, false, " fps", locale),
        Unit::Milliseconds => readout(value, 1, true, " ms", locale),
        Unit::Seconds => {
            if value.is_finite() {
                format_duration_s(value.max(0.0) as u64)
            } else {
                UNAVAILABLE.to_string()
            }
        }
    };
    truncate_chars(text, LONG_TEXT_MAX_CHARS)
}

/// Byte count with binary units, for example `512 B`, `25 KiB` or `14,4 GiB`.
pub fn format_bytes(bytes: u64, locale: &Locale) -> String {
    format_binary(bytes as f64, "", locale)
}

/// Byte rate with binary units and `/s`, for example `25 KiB/s`.
pub fn format_rate(bytes_per_s: f64, locale: &Locale) -> String {
    format_binary(bytes_per_s, "/s", locale)
}

/// Byte rate shown in bit/s with decimal units, for example `850 kbit/s`, `12,4 Mbit/s` or
/// `1,2 Gbit/s`. The rate is `bytes_per_s * 8`; whole bit/s and kbit/s, one decimal place from
/// Mbit/s up, and the decimal places are trimmed. A rate above 999.9 Tbit/s reads as
/// `999,9 Tbit/s`. At most 19 characters, as [`long_text`]. NaN gives `—`, and a negative rate
/// reads as 0.
pub fn format_rate_bits(bytes_per_s: f64, locale: &Locale) -> String {
    if !bytes_per_s.is_finite() {
        return UNAVAILABLE.to_string();
    }
    // The cap follows the `* 8`, so a rate whose bit count overflows to infinity is capped as well.
    let bits = (bytes_per_s.max(0.0) * 8.0).min(BIT_RATE_MAX);
    let (scaled, index) = scale_decimal_bits(bits);
    let digits = number(scaled, bit_decimals(index), true, locale);
    let unit = BIT_UNITS[index];
    truncate_chars(format!("{digits} {unit}"), LONG_TEXT_MAX_CHARS)
}

/// Percentage with `decimals` places and no space before `%`, for example `53%`.
pub fn format_percent(value: f32, decimals: u8, locale: &Locale) -> String {
    readout(f64::from(value), u32::from(decimals), false, "%", locale)
}

/// Temperature in degrees Celsius, for example `79°`.
pub fn format_celsius(value: f32, locale: &Locale) -> String {
    readout(f64::from(value), 0, false, "°", locale)
}

/// Frequency in hertz, shown as GHz with two decimals, or as MHz, kHz or Hz without decimals,
/// for example `3,82 GHz` or `950 MHz`.
pub fn format_frequency_hz(hz: f64, locale: &Locale) -> String {
    if !hz.is_finite() {
        return UNAVAILABLE.to_string();
    }
    let hz = hz.max(0.0);
    // From 999.5 MHz up the value is shown in GHz, so the MHz figure never reads 1000.
    if hz >= 999.5e6 {
        format!("{} GHz", number(hz / 1e9, 2, false, locale))
    } else if hz >= 1e6 {
        format!("{} MHz", number(hz / 1e6, 0, false, locale))
    } else if hz >= 1e3 {
        format!("{} kHz", number(hz / 1e3, 0, false, locale))
    } else {
        format!("{} Hz", number(hz, 0, false, locale))
    }
}

/// Link speed in bits per second, for example `100 Mbps`, `1 Gbps` or `2,5 Gbps`. Below 1 Gbps the value
/// is shown in whole Mbps; from 1 Gbps it is shown in Gbps with at most one decimal and no trailing zero.
/// Below 1 Mbps it is shown in whole kbps. The switches are at the rounding limits of the shown unit, as in
/// [`format_frequency_hz`], so the Mbps figure never reads 1000.
pub fn format_link_speed(bps: u64, locale: &Locale) -> String {
    let bps = bps as f64;
    if bps >= 999.5e6 {
        format!("{} Gbps", number(bps / 1e9, 1, true, locale))
    } else if bps >= 999.5e3 {
        format!("{} Mbps", number(bps / 1e6, 0, false, locale))
    } else {
        format!("{} kbps", number(bps / 1e3, 0, false, locale))
    }
}

/// Duration in milliseconds, for example `12 ms` or `12,5 ms`.
pub fn format_millis(ms: f32, locale: &Locale) -> String {
    readout(f64::from(ms), 1, true, " ms", locale)
}

/// Frames per second, for example `60 fps`.
pub fn format_fps(fps: f32, locale: &Locale) -> String {
    readout(f64::from(fps), 0, false, " fps", locale)
}

/// Power in watts, for example `45 W` or `45,3 W`.
pub fn format_watts(watts: f32, locale: &Locale) -> String {
    readout(f64::from(watts), 1, true, " W", locale)
}

/// Fan speed in revolutions per minute, for example `1.513 rpm`.
pub fn format_rpm(rpm: f32, locale: &Locale) -> String {
    readout(f64::from(rpm), 0, false, " rpm", locale)
}

/// Duration in seconds as `H:MM`, for example `2:05` for 7500 seconds. Seconds are dropped.
pub fn format_duration_s(seconds: u64) -> String {
    let minutes = seconds / 60;
    format!("{}:{:02}", minutes / 60, minutes % 60)
}

/// System uptime as `d:hh:mm:ss`, for example `1:22:15:20` for 166520 seconds. The days have no
/// padding and the hours, minutes and seconds have two digits. The digits are plain ASCII, without
/// the locale separators.
pub fn format_uptime(seconds: u64) -> String {
    const DAY: u64 = 86_400;
    const HOUR: u64 = 3_600;
    const MINUTE: u64 = 60;
    let days = seconds / DAY;
    let hours = (seconds % DAY) / HOUR;
    let minutes = (seconds % HOUR) / MINUTE;
    let secs = seconds % MINUTE;
    format!("{days}:{hours:02}:{minutes:02}:{secs:02}")
}

/// Copies `text` into a NUL-terminated fixed buffer of `N` bytes.
///
/// At most `N - 1` bytes of `text` are copied, cut back to a UTF-8 character boundary, so the
/// buffer stays valid UTF-8. The byte after the copied text is always 0. For `N == 0` the
/// result is empty.
pub fn copy_to_fixed<const N: usize>(text: &str) -> [u8; N] {
    let mut out = [0u8; N];
    if N == 0 {
        return out;
    }
    let mut end = text.len().min(N - 1);
    while !text.is_char_boundary(end) {
        end -= 1;
    }
    out[..end].copy_from_slice(&text.as_bytes()[..end]);
    out
}

/// Formats `value` with `decimals` places, `suffix` after the number. NaN and infinite values
/// give the unavailable text.
fn readout(value: f64, decimals: u32, trim: bool, suffix: &str, locale: &Locale) -> String {
    if !value.is_finite() {
        return UNAVAILABLE.to_string();
    }
    format!("{}{suffix}", number(value, decimals, trim, locale))
}

/// Formats a byte count or rate scaled to a binary unit, with `suffix` after the unit name.
fn format_binary(value: f64, suffix: &str, locale: &Locale) -> String {
    if !value.is_finite() {
        return UNAVAILABLE.to_string();
    }
    let (scaled, index) = scale_binary(value.max(0.0));
    let digits = number(scaled, binary_decimals(index), true, locale);
    let unit = BINARY_UNITS[index];
    format!("{digits} {unit}{suffix}")
}

/// Scales `bytes` to the largest binary unit whose number, rounded for display, stays below
/// 1024. So 1023.999 KiB rounds to 1024,0 KiB and moves up to 1 MiB. Returns the scaled value
/// and its index in `BINARY_UNITS`.
fn scale_binary(bytes: f64) -> (f64, usize) {
    let mut scaled = bytes;
    let mut index = 0;
    while index + 1 < BINARY_UNITS.len() && round_to(scaled, binary_decimals(index)) >= 1024.0 {
        scaled /= 1024.0;
        index += 1;
    }
    (scaled, index)
}

/// Decimal places of a binary unit: whole bytes, then one decimal place.
fn binary_decimals(index: usize) -> u32 {
    if index == 0 {
        0
    } else {
        1
    }
}

/// Scales `bits` per second by 1000 to the largest bit unit whose number, rounded for display,
/// stays below 1000. So 999.96 Mbit/s rounds to 1000,0 and moves up to 1 Gbit/s. Returns the scaled
/// value and its index in `BIT_UNITS`.
fn scale_decimal_bits(bits: f64) -> (f64, usize) {
    let mut scaled = bits;
    let mut index = 0;
    while index + 1 < BIT_UNITS.len() && round_to(scaled, bit_decimals(index)) >= 1000.0 {
        scaled /= 1000.0;
        index += 1;
    }
    (scaled, index)
}

/// Decimal places of a bit unit: whole numbers of bit/s and kbit/s, then one decimal place.
fn bit_decimals(index: usize) -> u32 {
    if index < 2 {
        0
    } else {
        1
    }
}

/// Rounds `value` to `decimals` decimal places, halves away from zero.
fn round_to(value: f64, decimals: u32) -> f64 {
    let factor = 10f64.powi(decimals as i32);
    (value * factor).round() / factor
}

/// Formats a finite `value` with `decimals` places in `locale`. The integer part gets group
/// separators from 1000 up. With `trim`, trailing zeros of the fraction are dropped, together
/// with the decimal separator when nothing is left.
fn number(value: f64, decimals: u32, trim: bool, locale: &Locale) -> String {
    let decimals = decimals.min(MAX_DECIMALS);
    // Adding 0.0 turns -0.0 into 0.0, so a value that rounds to zero never prints as "-0".
    let rounded = round_to(value, decimals) + 0.0;
    let places = decimals as usize;
    let text = format!("{rounded:.places$}");
    let (sign, digits) = match text.strip_prefix('-') {
        Some(rest) => ("-", rest),
        None => ("", text.as_str()),
    };
    let (integer, fraction) = digits.split_once('.').unwrap_or((digits, ""));
    let fraction = if trim {
        fraction.trim_end_matches('0')
    } else {
        fraction
    };
    let mut out = String::with_capacity(text.len() + 4);
    out.push_str(sign);
    push_grouped(&mut out, integer, locale.group);
    if !fraction.is_empty() {
        out.push(locale.decimal);
        out.push_str(fraction);
    }
    out
}

/// Appends the ASCII `digits` to `out`, with `group` before every group of three from the right.
fn push_grouped(out: &mut String, digits: &str, group: char) {
    let len = digits.len();
    for (index, digit) in digits.char_indices() {
        if index > 0 && (len - index) % 3 == 0 {
            out.push(group);
        }
        out.push(digit);
    }
}

/// Keeps the first `max` characters of `text`.
fn truncate_chars(text: String, max: usize) -> String {
    match text.char_indices().nth(max) {
        Some((end, _)) => text[..end].to_string(),
        None => text,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const KIB: u64 = 1024;
    const MIB: u64 = KIB * 1024;
    const GIB: u64 = MIB * 1024;
    const TIB: u64 = GIB * 1024;

    /// Bytes of a size in GiB, rounded to the nearest byte.
    fn gib(size: f64) -> u64 {
        (size * GIB as f64).round() as u64
    }

    fn pt() -> Locale {
        Locale::default()
    }

    fn en() -> Locale {
        Locale::from_strs(".", ",")
    }

    const ALL_UNITS: [Unit; 11] = [
        Unit::None,
        Unit::Percent,
        Unit::Bytes,
        Unit::BytesPerS,
        Unit::Celsius,
        Unit::Hertz,
        Unit::Watts,
        Unit::Rpm,
        Unit::Fps,
        Unit::Milliseconds,
        Unit::Seconds,
    ];

    #[test]
    fn locale_default_is_pt_br() {
        assert_eq!(Locale::default().decimal, ',');
        assert_eq!(Locale::default().group, '.');
    }

    #[test]
    fn locale_from_strs_uses_first_character_and_falls_back_on_empty() {
        assert_eq!(Locale::from_strs(",", "."), Locale::default());
        assert_eq!(
            Locale::from_strs(".", ","),
            Locale {
                decimal: '.',
                group: ','
            }
        );
        assert_eq!(Locale::from_strs("", ""), Locale::default());
        assert_eq!(Locale::from_strs(",", ".x").group, '.');
        assert_eq!(Locale::from_strs(",", "\u{a0}").group, '\u{a0}');
    }

    #[test]
    fn binary_units_scale_from_bytes_to_tib() {
        let pt = pt();
        assert_eq!(format_bytes(0, &pt), "0 B");
        assert_eq!(format_bytes(999, &pt), "999 B");
        assert_eq!(format_bytes(KIB, &pt), "1 KiB");
        assert_eq!(format_bytes(1536, &pt), "1,5 KiB");
        assert_eq!(format_bytes(MIB, &pt), "1 MiB");
        assert_eq!(format_bytes(GIB, &pt), "1 GiB");
        assert_eq!(format_bytes(TIB, &pt), "1 TiB");
        assert_eq!(format_bytes(2 * TIB, &pt), "2 TiB");
        assert_eq!(format_bytes(gib(14.4), &pt), "14,4 GiB");
    }

    #[test]
    fn scaling_rolls_over_at_1024_after_rounding() {
        let pt = pt();
        assert_eq!(format_bytes(999 * KIB, &pt), "999 KiB");
        assert_eq!(format_bytes(1000 * KIB, &pt), "1.000 KiB");
        assert_eq!(format_bytes(MIB - KIB, &pt), "1.023 KiB");
        assert_eq!(format_bytes(MIB - KIB + 512, &pt), "1.023,5 KiB");
        // 1023.999 KiB rounds to 1024,0 KiB, so the value moves up to MiB.
        assert_eq!(format_bytes(MIB - 1, &pt), "1 MiB");
        assert_eq!(format_bytes(GIB - 1, &pt), "1 GiB");
        assert_eq!(format_rate(1023.97 * 1024.0, &pt), "1 MiB/s");
    }

    #[test]
    fn decimal_and_group_separators_follow_locale() {
        let pt = pt();
        let en = en();
        assert_eq!(format_bytes(gib(14.4), &en), "14.4 GiB");
        assert_eq!(format_bytes(gib(22.5), &pt), "22,5 GiB");
        assert_eq!(format_bytes(gib(22.5), &en), "22.5 GiB");
        assert_eq!(format_bytes(MIB - KIB, &en), "1,023 KiB");
        assert_eq!(format_bytes(2048 * TIB, &pt), "2.048 TiB");
        assert_eq!(format_bytes(2048 * TIB, &en), "2,048 TiB");
        assert_eq!(format_rate(25.0 * 1024.0, &en), "25 KiB/s");
        assert_eq!(format_rpm(1513.0, &pt), "1.513 rpm");
        assert_eq!(format_rpm(1513.0, &en), "1,513 rpm");
        assert_eq!(format_percent(17.7, 1, &pt), "17,7%");
        assert_eq!(format_percent(17.7, 1, &en), "17.7%");
        assert_eq!(format_celsius(-5.0, &en), "-5°");
        // A non-ASCII group separator is passed through as is.
        let nbsp = Locale::from_strs(",", "\u{a0}");
        assert_eq!(format_rpm(1513.0, &nbsp), "1\u{a0}513 rpm");
    }

    #[test]
    fn long_text_separators_follow_locale() {
        let en = en();
        assert_eq!(long_text(Unit::Bytes, 14.4 * GIB as f32, &en), "14.4 GiB");
        assert_eq!(long_text(Unit::Hertz, 3.82e9, &en), "3.82 GHz");
        assert_eq!(long_text(Unit::Rpm, 1513.0, &en), "1,513 rpm");
    }

    #[test]
    fn percent_has_no_space_before_the_sign() {
        let pt = pt();
        assert_eq!(format_percent(0.0, 0, &pt), "0%");
        assert_eq!(format_percent(53.0, 0, &pt), "53%");
        assert_eq!(format_percent(100.0, 0, &pt), "100%");
        assert_eq!(format_percent(99.6, 0, &pt), "100%");
        assert_eq!(format_percent(17.0, 1, &pt), "17,0%");
        assert_eq!(long_text(Unit::Percent, 53.0, &pt), "53%");
        assert_eq!(long_text(Unit::Percent, 99.6, &pt), "100%");
    }

    #[test]
    fn celsius_and_frequency_readouts() {
        let pt = pt();
        assert_eq!(format_celsius(79.0, &pt), "79°");
        assert_eq!(format_celsius(79.4, &pt), "79°");
        assert_eq!(format_celsius(-5.0, &pt), "-5°");
        assert_eq!(long_text(Unit::Celsius, 79.0, &pt), "79°");
        assert_eq!(format_frequency_hz(3.82e9, &pt), "3,82 GHz");
        assert_eq!(format_frequency_hz(3.8e9, &pt), "3,80 GHz");
        assert_eq!(format_frequency_hz(950e6, &pt), "950 MHz");
        assert_eq!(format_frequency_hz(999.4e6, &pt), "999 MHz");
        assert_eq!(format_frequency_hz(999.6e6, &pt), "1,00 GHz");
        assert_eq!(long_text(Unit::Hertz, 3.82e9, &pt), "3,82 GHz");
    }

    #[test]
    fn link_speed_is_mbps_below_a_gigabit_and_gbps_from_it() {
        let pt = pt();
        let en = en();
        assert_eq!(format_link_speed(10_000_000, &pt), "10 Mbps");
        assert_eq!(format_link_speed(100_000_000, &pt), "100 Mbps");
        assert_eq!(format_link_speed(1_000_000_000, &pt), "1 Gbps");
        assert_eq!(format_link_speed(1_500_000_000, &pt), "1,5 Gbps");
        assert_eq!(format_link_speed(2_500_000_000, &pt), "2,5 Gbps");
        assert_eq!(format_link_speed(2_500_000_000, &en), "2.5 Gbps");
        assert_eq!(format_link_speed(5_000_000_000, &pt), "5 Gbps");
        assert_eq!(format_link_speed(10_000_000_000, &pt), "10 Gbps");
    }

    #[test]
    fn link_speed_rolls_over_after_rounding_and_falls_to_kbps_below_a_megabit() {
        let pt = pt();
        assert_eq!(format_link_speed(999_400_000, &pt), "999 Mbps");
        // 999.6 Mbps rounds to 1000 Mbps, so the value moves up to Gbps.
        assert_eq!(format_link_speed(999_600_000, &pt), "1 Gbps");
        assert_eq!(format_link_speed(500_000, &pt), "500 kbps");
        assert_eq!(format_link_speed(999_400, &pt), "999 kbps");
        // 999.6 kbps rounds to 1000 kbps, so the value moves up to Mbps.
        assert_eq!(format_link_speed(999_600, &pt), "1 Mbps");
        assert_eq!(format_link_speed(0, &pt), "0 kbps");
    }

    #[test]
    fn other_units_have_a_space_before_the_unit() {
        let pt = pt();
        assert_eq!(format_watts(45.0, &pt), "45 W");
        assert_eq!(format_watts(45.3, &pt), "45,3 W");
        assert_eq!(format_fps(59.94, &pt), "60 fps");
        assert_eq!(format_millis(12.5, &pt), "12,5 ms");
        assert_eq!(format_millis(12.0, &pt), "12 ms");
        assert_eq!(long_text(Unit::Watts, 45.0, &pt), "45 W");
        assert_eq!(long_text(Unit::Fps, 60.0, &pt), "60 fps");
        assert_eq!(long_text(Unit::Milliseconds, 12.0, &pt), "12 ms");
        assert_eq!(long_text(Unit::Rpm, 1513.0, &pt), "1.513 rpm");
    }

    #[test]
    fn duration_is_hours_and_minutes() {
        assert_eq!(format_duration_s(59), "0:00");
        assert_eq!(format_duration_s(3600), "1:00");
        assert_eq!(format_duration_s(7500), "2:05");
        assert_eq!(format_duration_s(90_000), "25:00");
        assert_eq!(long_text(Unit::Seconds, 7500.0, &pt()), "2:05");
    }

    #[test]
    fn uptime_is_days_then_hours_minutes_and_seconds() {
        assert_eq!(format_uptime(166_520), "1:22:15:20");
        assert_eq!(format_uptime(0), "0:00:00:00");
        assert_eq!(format_uptime(59), "0:00:00:59");
        assert_eq!(format_uptime(86_400), "1:00:00:00");
        assert_eq!(format_uptime(8_640_000), "100:00:00:00");
    }

    #[test]
    fn uptime_pads_hours_minutes_and_seconds_to_two_digits() {
        assert_eq!(format_uptime(3_600), "0:01:00:00");
        assert_eq!(format_uptime(90_061), "1:01:01:01");
    }

    #[test]
    fn two_and_three_digit_tray_text_for_percent() {
        assert_eq!(tray_text(Unit::Percent, 0.4), "0");
        assert_eq!(tray_text(Unit::Percent, 7.5), "8");
        assert_eq!(tray_text(Unit::Percent, 25.0), "25");
        assert_eq!(tray_text(Unit::Percent, 53.0), "53");
        assert_eq!(tray_text(Unit::Percent, 99.4), "99");
        assert_eq!(tray_text(Unit::Percent, 99.6), "100");
        assert_eq!(tray_text(Unit::Percent, 100.0), "100");
        assert_eq!(tray_text(Unit::Percent, 150.0), "100");
        assert_eq!(tray_text(Unit::Percent, -3.0), "0");
    }

    #[test]
    fn tray_text_for_celsius_and_other_units() {
        assert_eq!(tray_text(Unit::Celsius, 79.0), "79");
        assert_eq!(tray_text(Unit::Celsius, 79.4), "79");
        assert_eq!(tray_text(Unit::Celsius, -5.0), "-5");
        assert_eq!(tray_text(Unit::Celsius, 5000.0), "999");
        assert_eq!(tray_text(Unit::BytesPerS, 25.0 * 1024.0), "25");
    }

    #[test]
    fn tray_text_never_exceeds_three_characters() {
        let values = [
            0.0,
            9.5,
            99.5,
            999.5,
            1e6,
            -1e6,
            1e30,
            f32::MAX,
            -f32::MAX,
            f32::MIN_POSITIVE,
        ];
        for unit in ALL_UNITS {
            for value in values {
                let text = tray_text(unit, value);
                assert!(text.chars().count() <= 3, "{unit:?} {value} gave {text:?}");
            }
        }
    }

    #[test]
    fn network_tray_uses_kib_mib_gib_letters() {
        assert_eq!(net_tray(0.0), ("0".to_string(), b'K'));
        assert_eq!(net_tray(-5.0), ("0".to_string(), b'K'));
        assert_eq!(net_tray(25.0 * 1024.0), ("25".to_string(), b'K'));
        assert_eq!(net_tray(53.0 * MIB as f64), ("53".to_string(), b'M'));
        assert_eq!(net_tray(1.4 * GIB as f64), ("1".to_string(), b'G'));
    }

    #[test]
    fn network_tray_rolls_over_at_999() {
        // 999.4 KiB/s stays in KiB; 999.5 KiB/s rounds to 1000 KiB/s and moves to MiB.
        assert_eq!(net_tray(999.4 * 1024.0), ("999".to_string(), b'K'));
        assert_eq!(net_tray(999.5 * 1024.0), ("1".to_string(), b'M'));
        assert_eq!(net_tray(1000.0 * 1024.0), ("1".to_string(), b'M'));
        assert_eq!(net_tray(999.4 * MIB as f64), ("999".to_string(), b'M'));
        assert_eq!(net_tray(1000.0 * MIB as f64), ("1".to_string(), b'G'));
        // GiB is the largest letter; beyond 999 GiB/s the number stays at 999.
        assert_eq!(net_tray(2000.0 * GIB as f64), ("999".to_string(), b'G'));
    }

    #[test]
    fn network_tray_number_is_zero_to_999() {
        for bytes in [0.0, 1.0, 1023.0, 5e4, 3e6, 7e8, 2e10, 9e12, 1e15, 1e300] {
            let (text, letter) = net_tray(bytes);
            let number: u32 = text.parse().expect("tray number");
            assert!(number <= 999, "{bytes} gave {text}");
            assert!(matches!(letter, b'K' | b'M' | b'G'));
        }
    }

    #[test]
    fn fixed_kib_unit_shows_the_whole_number_of_kib() {
        assert_eq!(
            net_tray_in(25.0 * 1024.0, NetUnit::Kib),
            ("25".to_string(), b'K')
        );
        assert_eq!(net_tray_in(0.0, NetUnit::Kib), ("0".to_string(), b'K'));
        assert_eq!(net_tray_in(-5.0, NetUnit::Kib), ("0".to_string(), b'K'));
        assert_eq!(
            net_tray_in(999.4 * 1024.0, NetUnit::Kib),
            ("999".to_string(), b'K')
        );
    }

    #[test]
    fn fixed_mib_unit_shows_small_rates_as_zero() {
        // Integer rounding, as in the automatic tray: below 0.5 MiB/s the number is 0. The owner
        // chose to show small values as 0 under a fixed unit.
        assert_eq!(
            net_tray_in(500.0 * 1024.0, NetUnit::Mib),
            ("0".to_string(), b'M')
        );
        assert_eq!(
            net_tray_in(53.0 * MIB as f64, NetUnit::Mib),
            ("53".to_string(), b'M')
        );
    }

    #[test]
    fn fixed_unit_above_three_digits_falls_back_to_the_automatic_unit_for_that_reading() {
        // 999 is the most a tray number holds (design README: two digits, three when needed).
        // 1000 KiB/s would need four digits, so that reading shows in the automatic unit: 1 M.
        assert_eq!(
            net_tray_in(999.6 * 1024.0, NetUnit::Kib),
            net_tray(999.6 * 1024.0)
        );
        assert_eq!(
            net_tray_in(5000.0 * 1024.0, NetUnit::Kib),
            ("5".to_string(), b'M')
        );
        assert_eq!(
            net_tray_in(1000.0 * MIB as f64, NetUnit::Mib),
            ("1".to_string(), b'G')
        );
        assert_eq!(
            net_tray_in(2000.0 * MIB as f64, NetUnit::Mib),
            ("2".to_string(), b'G')
        );
    }

    #[test]
    fn automatic_unit_is_the_automatic_tray() {
        for bytes in [
            0.0,
            25.0 * 1024.0,
            53.0 * MIB as f64,
            1.4 * GIB as f64,
            f64::NAN,
        ] {
            assert_eq!(
                net_tray_in(bytes, NetUnit::Auto),
                net_tray(bytes),
                "{bytes}"
            );
        }
    }

    #[test]
    fn unavailable_rate_keeps_the_dash_and_the_chosen_letter() {
        let dash = "\u{2014}";
        assert_eq!(
            net_tray_in(f64::NAN, NetUnit::Auto),
            (dash.to_string(), b'K')
        );
        assert_eq!(
            net_tray_in(f64::NAN, NetUnit::Mib),
            (dash.to_string(), b'M')
        );
        assert_eq!(
            net_tray_in(f64::INFINITY, NetUnit::Kib),
            (dash.to_string(), b'K')
        );
    }

    #[test]
    fn fixed_unit_tray_text_is_at_most_three_characters_and_never_truncated() {
        for unit in [NetUnit::Kib, NetUnit::Mib] {
            let mut bytes = 0.0_f64;
            while bytes < 1e13 {
                let (text, letter) = net_tray_in(bytes, unit);
                assert!(text.len() <= 3, "{bytes} gave {text} in {unit:?}");
                assert!(text.bytes().all(|b| b.is_ascii_digit()), "{text}");
                assert!(matches!(letter, b'K' | b'M' | b'G'));
                bytes = bytes * 1.37 + 1.0;
            }
        }
    }

    #[test]
    fn bit_tray_is_kbit_and_moves_up_with_lowercase_letters() {
        assert_eq!(net_tray_in(0.0, NetUnit::Bit), ("0".to_string(), b'k'));
        // 125 B/s is 1000 bit/s, that is 1 kbit/s.
        assert_eq!(net_tray_in(125.0, NetUnit::Bit), ("1".to_string(), b'k'));
        assert_eq!(
            net_tray_in(12_500.0, NetUnit::Bit),
            ("100".to_string(), b'k')
        );
        // 1 250 000 B/s is 10 Mbit/s.
        assert_eq!(
            net_tray_in(1_250_000.0, NetUnit::Bit),
            ("10".to_string(), b'm')
        );
        // 999.4 kbit/s stays in kbit/s; 1000 kbit/s (125 000 B/s) moves to Mbit/s.
        assert_eq!(
            net_tray_in(124_925.0, NetUnit::Bit),
            ("999".to_string(), b'k')
        );
        assert_eq!(
            net_tray_in(125_000.0, NetUnit::Bit),
            ("1".to_string(), b'm')
        );
    }

    #[test]
    fn bit_tray_rolls_over_up_to_tbit_and_stays_at_999() {
        // 999.4 Gbit/s is 124 925 000 000 B/s and stays in Gbit/s.
        assert_eq!(
            net_tray_in(124_925_000_000.0, NetUnit::Bit),
            ("999".to_string(), b'g')
        );
        // 1000 Gbit/s is 1 Tbit/s: 125 000 000 000 B/s.
        assert_eq!(
            net_tray_in(125_000_000_000.0, NetUnit::Bit),
            ("1".to_string(), b't')
        );
        // Above 999 Tbit/s the number stays at 999 with `t`; 1e16 B/s is 80 000 Tbit/s.
        assert_eq!(net_tray_in(1e16, NetUnit::Bit), ("999".to_string(), b't'));
    }

    #[test]
    fn bit_tray_negative_is_zero_and_unavailable_keeps_the_dash() {
        let dash = "\u{2014}";
        assert_eq!(net_tray_in(-5.0, NetUnit::Bit), ("0".to_string(), b'k'));
        assert_eq!(
            net_tray_in(f64::NAN, NetUnit::Bit),
            (dash.to_string(), b'k')
        );
        assert_eq!(
            net_tray_in(f64::INFINITY, NetUnit::Bit),
            (dash.to_string(), b'k')
        );
    }

    #[test]
    fn bit_tray_text_is_at_most_three_digits_and_a_bit_letter() {
        // Exact (number, letter) of byte rates. The rate in bit/s is `bytes * 8`, the number is in
        // the unit of the letter, and halves round away from zero.
        let cases: [(f64, &str, u8); 11] = [
            (0.0, "0", b'k'),
            // 500 bit/s is 0.5 kbit/s, which rounds to 1.
            (62.5, "1", b'k'),
            // 850 kbit/s.
            (106_250.0, "850", b'k'),
            // 999.5 kbit/s rounds to 1000 kbit/s, so the value moves up to 1 Mbit/s.
            (124_937.5, "1", b'm'),
            // 12.4 Mbit/s.
            (1_550_000.0, "12", b'm'),
            // 10 Gbit/s.
            (1_250_000_000.0, "10", b'g'),
            // 1 Tbit/s.
            (125_000_000_000.0, "1", b't'),
            // 1000 Tbit/s: the number holds three digits at most, so it stays at 999.
            (1.25e14, "999", b't'),
            // 1e16 B/s is 80 000 Tbit/s.
            (1e16, "999", b't'),
            (1e21, "999", b't'),
            (f64::MAX, "999", b't'),
        ];
        for (bytes, text, letter) in cases {
            assert_eq!(
                net_tray_in(bytes, NetUnit::Bit),
                (text.to_string(), letter),
                "{bytes} B/s"
            );
        }
        let mut bytes = 0.0_f64;
        while bytes < 1e18 {
            let (text, letter) = net_tray_in(bytes, NetUnit::Bit);
            assert!(text.len() <= 3, "{bytes} gave {text}");
            assert!(text.bytes().all(|b| b.is_ascii_digit()), "{text}");
            assert!(matches!(letter, b'k' | b'm' | b'g' | b't'), "{letter}");
            bytes = bytes * 1.37 + 1.0;
        }
    }

    #[test]
    fn bit_long_text_examples() {
        let pt = pt();
        let en = en();
        // 106 250 B/s is 850 kbit/s.
        assert_eq!(format_rate_bits(106_250.0, &pt), "850 kbit/s");
        // 1 550 000 B/s is 12.4 Mbit/s.
        assert_eq!(format_rate_bits(1_550_000.0, &pt), "12,4 Mbit/s");
        assert_eq!(format_rate_bits(1_550_000.0, &en), "12.4 Mbit/s");
        // 150 000 000 B/s is 1.2 Gbit/s.
        assert_eq!(format_rate_bits(150_000_000.0, &pt), "1,2 Gbit/s");
        // 125 000 000 000 B/s is 1 Tbit/s, 150 000 000 000 B/s is 1.2 Tbit/s and
        // 1 500 000 000 000 B/s is 12 Tbit/s.
        assert_eq!(format_rate_bits(125_000_000_000.0, &pt), "1 Tbit/s");
        assert_eq!(format_rate_bits(150_000_000_000.0, &pt), "1,2 Tbit/s");
        assert_eq!(format_rate_bits(1_500_000_000_000.0, &pt), "12 Tbit/s");
    }

    #[test]
    fn bit_long_text_rolls_over_after_rounding() {
        let pt = pt();
        // 124.95 B/s is 999.6 bit/s, which rounds to 1000 bit/s and reads as 1 kbit/s.
        assert_eq!(format_rate_bits(124.95, &pt), "1 kbit/s");
        // 124 995 B/s is 999.96 kbit/s, which rounds to 1000 kbit/s and reads as 1 Mbit/s.
        assert_eq!(format_rate_bits(124_995.0, &pt), "1 Mbit/s");
        // 124 995 000 B/s is 999.96 Mbit/s, which rounds to 1000,0 Mbit/s and reads as 1 Gbit/s.
        assert_eq!(format_rate_bits(124_995_000.0, &pt), "1 Gbit/s");
    }

    #[test]
    fn bit_long_text_is_at_most_19_bytes() {
        let pt = pt();
        let en = en();
        let dash = "\u{2014}";
        // Exact texts in pt-BR and en-US. The rate is capped at 999.9 Tbit/s, so the rows from
        // 1e15 B/s up read the cap. 1e14 B/s is 800 Tbit/s, below the cap.
        let cases: [(f64, &str, &str); 15] = [
            (0.0, "0 bit/s", "0 bit/s"),
            (1.0, "8 bit/s", "8 bit/s"),
            (124.95, "1 kbit/s", "1 kbit/s"),
            (1e3, "8 kbit/s", "8 kbit/s"),
            (1e6, "8 Mbit/s", "8 Mbit/s"),
            (1e9, "8 Gbit/s", "8 Gbit/s"),
            (1e12, "8 Tbit/s", "8 Tbit/s"),
            (1e14, "800 Tbit/s", "800 Tbit/s"),
            (1e15, "999,9 Tbit/s", "999.9 Tbit/s"),
            (1e21, "999,9 Tbit/s", "999.9 Tbit/s"),
            (1e30, "999,9 Tbit/s", "999.9 Tbit/s"),
            (f64::from(f32::MAX), "999,9 Tbit/s", "999.9 Tbit/s"),
            (-1.0, "0 bit/s", "0 bit/s"),
            (f64::NAN, dash, dash),
            (f64::INFINITY, dash, dash),
        ];
        for (value, expected_pt, expected_en) in cases {
            assert_eq!(
                format_rate_bits(value, &pt),
                expected_pt,
                "pt-BR of {value} B/s"
            );
            assert_eq!(
                format_rate_bits(value, &en),
                expected_en,
                "en-US of {value} B/s"
            );
        }
        let values = [
            0.0,
            1.0,
            124.95,
            1e3,
            1e6,
            1e9,
            1e12,
            1e15,
            1e18,
            1e21,
            1e30,
            f64::from(f32::MAX),
            -1.0,
            f64::NAN,
            f64::INFINITY,
        ];
        for value in values {
            for locale in [&pt, &en] {
                let text = format_rate_bits(value, locale);
                assert!(text.len() <= 19, "{value} gave {text:?}");
            }
        }
    }

    #[test]
    fn bit_long_text_is_capped_at_999_9_tbit() {
        let pt = pt();
        let en = en();
        // 999.9 Tbit/s is 999.9e12 bit/s, that is 999.9e12 / 8 B/s: the cap itself.
        assert_eq!(format_rate_bits(999.9e12 / 8.0, &pt), "999,9 Tbit/s");
        assert_eq!(format_rate_bits(999.9e12 / 8.0, &en), "999.9 Tbit/s");
        // 999.8 Tbit/s is below the cap and keeps its own digit.
        assert_eq!(format_rate_bits(999.8e12 / 8.0, &pt), "999,8 Tbit/s");
        // Faster rates read as the cap, and the text is never cut inside its unit. 1e21 B/s is
        // 8e21 bit/s, and f64::MAX times 8 overflows to infinity before the cap applies.
        assert_eq!(format_rate_bits(1e21, &pt), "999,9 Tbit/s");
        assert_eq!(format_rate_bits(1e21, &en), "999.9 Tbit/s");
        assert_eq!(format_rate_bits(f64::MAX, &pt), "999,9 Tbit/s");
        assert_eq!(format_rate_bits(f64::MAX, &en), "999.9 Tbit/s");
    }

    #[test]
    fn bit_long_text_negative_is_zero_and_unavailable_is_a_dash() {
        let pt = pt();
        let dash = "\u{2014}";
        assert_eq!(format_rate_bits(-1.0, &pt), "0 bit/s");
        assert_eq!(format_rate_bits(f64::NAN, &pt), dash);
        assert_eq!(format_rate_bits(f64::INFINITY, &pt), dash);
    }

    #[test]
    fn long_text_examples_from_the_design() {
        let pt = pt();
        assert_eq!(long_text(Unit::Bytes, 14.4 * GIB as f32, &pt), "14,4 GiB");
        assert_eq!(long_text(Unit::Bytes, gib(22.5) as f32, &pt), "22,5 GiB");
        assert_eq!(long_text(Unit::BytesPerS, 25.0 * 1024.0, &pt), "25 KiB/s");
        assert_eq!(long_text(Unit::BytesPerS, 512.0, &pt), "512 B/s");
        assert_eq!(long_text(Unit::Percent, 53.0, &pt), "53%");
        assert_eq!(long_text(Unit::Celsius, 79.0, &pt), "79°");
        assert_eq!(long_text(Unit::Hertz, 3.82e9, &pt), "3,82 GHz");
        assert_eq!(long_text(Unit::Rpm, 1513.0, &pt), "1.513 rpm");
    }

    #[test]
    fn long_text_is_at_most_19_characters() {
        let en = en();
        for unit in ALL_UNITS {
            for value in [0.0, 53.0, 1e6, f32::MAX, -f32::MAX] {
                let text = long_text(unit, value, &en);
                assert!(text.chars().count() <= 19, "{unit:?} {value} gave {text:?}");
            }
        }
    }

    #[test]
    fn unavailable_values_show_an_em_dash() {
        let pt = pt();
        let dash = "\u{2014}";
        assert_eq!(long_text(Unit::Bytes, f32::NAN, &pt), dash);
        assert_eq!(long_text(Unit::Percent, f32::NAN, &pt), dash);
        assert_eq!(long_text(Unit::Rpm, f32::NAN, &pt), dash);
        assert_eq!(tray_text(Unit::Percent, f32::NAN), dash);
        assert_eq!(tray_text(Unit::Celsius, f32::NAN), dash);
        assert_eq!(net_tray(f64::NAN), (dash.to_string(), b'K'));
        assert_eq!(format_rate(f64::NAN, &pt), dash);
        assert_eq!(format_rate(f64::INFINITY, &pt), dash);
        assert_eq!(format_percent(f32::NAN, 0, &pt), dash);
        assert_eq!(format_celsius(f32::NAN, &pt), dash);
        assert_eq!(format_frequency_hz(f64::NAN, &pt), dash);
        assert_eq!(format_millis(f32::NAN, &pt), dash);
        assert_eq!(format_fps(f32::NAN, &pt), dash);
        assert_eq!(format_watts(f32::NAN, &pt), dash);
        assert_eq!(format_rpm(f32::NAN, &pt), dash);
    }

    #[test]
    fn negative_rates_are_shown_as_zero() {
        assert_eq!(format_rate(-1.0, &pt()), "0 B/s");
    }

    #[test]
    fn copy_to_fixed_nul_terminates_and_truncates_on_a_character_boundary() {
        assert_eq!(copy_to_fixed::<8>("53"), [b'5', b'3', 0, 0, 0, 0, 0, 0]);
        assert_eq!(
            copy_to_fixed::<8>("123456789"),
            [b'1', b'2', b'3', b'4', b'5', b'6', b'7', 0]
        );
        assert_eq!(copy_to_fixed::<1>("x"), [0]);
        assert_eq!(copy_to_fixed::<4>("ab\u{2014}"), [b'a', b'b', 0, 0]);
        assert_eq!(copy_to_fixed::<4>("a\u{2014}"), [b'a', 0, 0, 0]);
        assert_eq!(copy_to_fixed::<4>("\u{2014}"), [0xE2, 0x80, 0x94, 0]);
    }
}
