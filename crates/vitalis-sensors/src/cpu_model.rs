//! Normalization of the processor model name that the platform reports (`CPU_MODEL`).
//!
//! The name is hardware data, not display text: the shell shows it as it is. The platform reports it in
//! its own style, with trademark marks, a core count and a clock suffix, for example
//! `Intel(R) Core(TM) i7-12700K CPU @ 3.60GHz`. This function keeps the part that names the model. It
//! is platform-free, so it is tested on every platform, and a later platform reuses it.

/// Trademark marks that the platform puts after vendor and product names.
const MARKS: [&str; 4] = ["(R)", "(TM)", "(tm)", "(r)"];

/// Normalizes a processor name: trademark marks are removed, repeated spaces are collapsed, an Intel-style
/// `@ 3.60GHz` clock suffix is removed, and trailing filler words (`Processor`, `CPU`, `8-Core`) are
/// removed, then the result is trimmed. Nothing else is cut. A name that is only filler becomes empty.
pub fn normalize_model(raw: &str) -> String {
    let mut text = raw.to_owned();
    for mark in MARKS {
        text = text.replace(mark, " ");
    }
    let mut text = collapse_spaces(&text);
    if let Some(cut) = clock_suffix_start(&text) {
        text.truncate(cut);
    }
    let mut words: Vec<&str> = text.split(' ').filter(|word| !word.is_empty()).collect();
    while words.last().is_some_and(|word| is_trailing_filler(word)) {
        words.pop();
    }
    words.join(" ")
}

/// The text with every run of white space replaced by one space, and the ends trimmed.
fn collapse_spaces(text: &str) -> String {
    text.split_whitespace().collect::<Vec<_>>().join(" ")
}

/// Where an Intel-style clock suffix starts: ` @ <number>GHz` at the end of the text. `None` when the text
/// has no such suffix.
fn clock_suffix_start(text: &str) -> Option<usize> {
    let at = text.rfind(" @ ")?;
    let clock = text.get(at + 3..)?;
    let unit_at = clock.len().checked_sub(3)?;
    let number = clock.get(..unit_at)?.trim_end();
    let unit = clock.get(unit_at..)?;
    let is_clock = unit.eq_ignore_ascii_case("GHz")
        && !number.is_empty()
        && number
            .bytes()
            .all(|byte| byte.is_ascii_digit() || byte == b'.');
    is_clock.then_some(at)
}

/// True for a word that is filler at the end of a name: `Processor`, `CPU` or a core count such as `8-Core`.
fn is_trailing_filler(word: &str) -> bool {
    word.eq_ignore_ascii_case("processor")
        || word.eq_ignore_ascii_case("cpu")
        || is_core_count(word)
}

/// True for `<digits>-Core`, in any letter case of `Core`.
fn is_core_count(word: &str) -> bool {
    let Some(split) = word.len().checked_sub(5) else {
        return false;
    };
    let (count, suffix) = (word.get(..split), word.get(split..));
    match (count, suffix) {
        (Some(count), Some(suffix)) => {
            suffix.eq_ignore_ascii_case("-core")
                && !count.is_empty()
                && count.bytes().all(|byte| byte.is_ascii_digit())
        }
        _ => false,
    }
}

#[cfg(test)]
mod tests {
    use super::normalize_model;

    #[test]
    fn a_core_count_and_processor_word_at_the_end_are_removed() {
        assert_eq!(
            normalize_model("AMD Ryzen 7 9800X3D 8-Core Processor"),
            "AMD Ryzen 7 9800X3D"
        );
        assert_eq!(
            normalize_model("AMD Ryzen 9 7950X 16-Core"),
            "AMD Ryzen 9 7950X"
        );
    }

    #[test]
    fn trademark_marks_and_the_clock_suffix_are_removed() {
        assert_eq!(
            normalize_model("Intel(R) Core(TM) i7-12700K CPU @ 3.60GHz"),
            "Intel Core i7-12700K"
        );
        assert_eq!(
            normalize_model("Intel(r) Xeon(tm) CPU E5-2680 v4 @ 2.40GHz"),
            "Intel Xeon CPU E5-2680 v4"
        );
    }

    #[test]
    fn a_generation_prefix_is_kept() {
        assert_eq!(
            normalize_model("12th Gen Intel(R) Core(TM) i9-12900HK"),
            "12th Gen Intel Core i9-12900HK"
        );
        assert_eq!(
            normalize_model("Intel(R) Core(TM) Ultra 7 155H"),
            "Intel Core Ultra 7 155H"
        );
    }

    #[test]
    fn a_name_without_filler_is_unchanged() {
        assert_eq!(normalize_model("Apple M2 Pro"), "Apple M2 Pro");
    }

    #[test]
    fn repeated_spaces_are_collapsed_and_the_ends_are_trimmed() {
        assert_eq!(
            normalize_model("  Qualcomm   Snapdragon  X Elite  @ 3.4GHz  "),
            "Qualcomm Snapdragon X Elite"
        );
    }

    #[test]
    fn an_empty_or_filler_only_name_becomes_empty() {
        assert_eq!(normalize_model(""), "");
        assert_eq!(normalize_model("   "), "");
        assert_eq!(normalize_model("Processor"), "");
        assert_eq!(normalize_model("CPU @ 3.60GHz"), "");
    }

    #[test]
    fn only_a_clock_suffix_at_the_end_is_removed() {
        // The suffix must be a clock at the end of the name: anything else is kept.
        assert_eq!(normalize_model("Foo @ bar"), "Foo @ bar");
        assert_eq!(normalize_model("Foo @ 3.6GHz Bar"), "Foo @ 3.6GHz Bar");
    }

    #[test]
    fn a_model_word_that_only_looks_like_filler_is_kept_in_the_middle() {
        // Filler is removed from the end only: CPU and Processor inside the name stay.
        assert_eq!(
            normalize_model("Intel Xeon CPU E5-2680 v4"),
            "Intel Xeon CPU E5-2680 v4"
        );
    }
}
