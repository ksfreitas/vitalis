//! Net glyph sets for the tray network icon, read from `data/net-glyphs.json` and emitted as C++20 tables.
//!
//! The file holds three sets: 3 x 5 letters (D N U P K M G k m g t), 4 x 7 digits and units (0 to 9, K, M, G,
//! k, m, g, t) and two 5 x 5 arrows. The lowercase k, m, g and t are the bit/s units (decimal steps).
//! Each glyph is a list of rows of `0` and `1`, 1 = lit pixel. Every set must match its
//! rule below exactly: grid, keys (each once, none extra) and row widths.

use serde::Deserialize;

use crate::Result;

/// The shape one set must have in the file.
struct SetRule {
    /// Set name in the file.
    name: &'static str,
    /// Stem of the C++ names: `k{ident}Cols`, `k{ident}Rows`, `k{ident}` and `k{ident}Symbols` for indexed sets;
    /// named sets use it as the prefix of one constant per glyph, such as `k{ident}Down`.
    ident: &'static str,
    /// True when the glyphs form one table indexed by a symbol string, false when each glyph is a named constant.
    indexed: bool,
    cols: usize,
    rows: usize,
    /// Glyph keys: each one is required exactly once.
    keys: &'static [&'static str],
}

const LETTERS: SetRule = SetRule {
    name: "letters-3x5",
    ident: "Letters3x5",
    indexed: true,
    cols: 3,
    rows: 5,
    keys: &["D", "N", "U", "P", "K", "M", "G", "k", "m", "g", "t"],
};

const DIGITS: SetRule = SetRule {
    name: "digits-4x7",
    ident: "Digits4x7",
    indexed: true,
    cols: 4,
    rows: 7,
    keys: &[
        "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "K", "M", "G", "k", "m", "g", "t",
    ],
};

const ARROWS: SetRule = SetRule {
    name: "arrows-5x5",
    ident: "Arrow5x5",
    indexed: false,
    cols: 5,
    rows: 5,
    keys: &["down", "up"],
};

/// Every set, in the order the header emits them.
const RULES: [&SetRule; 3] = [&LETTERS, &DIGITS, &ARROWS];

/// Shape of `net-glyphs.json`. Unknown fields are errors.
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct NetGlyphsFile {
    /// Where the shapes come from, and why any shape differs from the design package. Copied into the generated
    /// header as one comment line.
    provenance: String,
    sets: Vec<SetFile>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct SetFile {
    name: String,
    cols: usize,
    rows: usize,
    glyphs: Vec<GlyphFile>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct GlyphFile {
    key: String,
    rows: Vec<String>,
}

/// One glyph: its key and its cells, row-major, 1 = lit pixel.
pub struct Glyph {
    pub key: String,
    pub cells: Vec<u8>,
}

/// One validated set, glyphs in file order.
pub struct GlyphSet {
    pub ident: &'static str,
    pub indexed: bool,
    pub cols: usize,
    pub rows: usize,
    pub glyphs: Vec<Glyph>,
}

/// The parsed file: the provenance note and the three sets, in `RULES` order.
pub struct NetGlyphs {
    pub provenance: String,
    pub sets: Vec<GlyphSet>,
}

/// Parses `net-glyphs.json` and checks it against `RULES`. Any mismatch is an error.
pub fn parse_net_glyphs(json: &str) -> Result<NetGlyphs> {
    let file: NetGlyphsFile = serde_json::from_str(json)?;
    // The note becomes a `//` comment line in C++. A line break would end the comment early, and a backslash
    // would splice the next line into it, so the note is written on one line and may not hold a backslash.
    let provenance = file
        .provenance
        .split_whitespace()
        .collect::<Vec<&str>>()
        .join(" ");
    if provenance.is_empty() {
        return Err("net-glyphs.json needs a provenance note".into());
    }
    if provenance.contains('\\') {
        return Err("net-glyphs.json: the provenance note must not contain a backslash".into());
    }
    if let Some(set) = file
        .sets
        .iter()
        .find(|set| !RULES.iter().any(|rule| rule.name == set.name))
    {
        return Err(format!("unknown set `{}`", set.name).into());
    }

    let mut sets = Vec::with_capacity(RULES.len());
    for rule in RULES {
        let matches: Vec<&SetFile> = file
            .sets
            .iter()
            .filter(|set| set.name == rule.name)
            .collect();
        let set = match matches.as_slice() {
            [set] => *set,
            [] => return Err(format!("set `{}` is missing", rule.name).into()),
            _ => {
                return Err(format!("set `{}` is listed {} times", rule.name, matches.len()).into())
            }
        };
        sets.push(parse_set(set, rule)?);
    }
    Ok(NetGlyphs { provenance, sets })
}

fn parse_set(set: &SetFile, rule: &SetRule) -> Result<GlyphSet> {
    if set.cols != rule.cols || set.rows != rule.rows {
        return Err(format!(
            "set `{}` is {}x{}, expected {}x{}",
            rule.name, set.cols, set.rows, rule.cols, rule.rows
        )
        .into());
    }

    let mut glyphs: Vec<Glyph> = Vec::with_capacity(set.glyphs.len());
    for glyph in &set.glyphs {
        if !rule.keys.contains(&glyph.key.as_str()) {
            return Err(format!("set `{}` has unknown glyph `{}`", rule.name, glyph.key).into());
        }
        if glyphs.iter().any(|done| done.key == glyph.key) {
            return Err(format!("set `{}` has glyph `{}` twice", rule.name, glyph.key).into());
        }
        glyphs.push(Glyph {
            key: glyph.key.clone(),
            cells: parse_cells(rule, &glyph.key, &glyph.rows)?,
        });
    }
    for key in rule.keys {
        if !glyphs.iter().any(|glyph| glyph.key == *key) {
            return Err(format!("set `{}` is missing glyph `{key}`", rule.name).into());
        }
    }

    Ok(GlyphSet {
        ident: rule.ident,
        indexed: rule.indexed,
        cols: rule.cols,
        rows: rule.rows,
        glyphs,
    })
}

/// Cells of one glyph, row-major. Every row must be `cols` characters, each `0` or `1`.
fn parse_cells(rule: &SetRule, key: &str, lines: &[String]) -> Result<Vec<u8>> {
    if lines.len() != rule.rows {
        return Err(format!(
            "glyph `{key}` in `{}` has {} rows, expected {}",
            rule.name,
            lines.len(),
            rule.rows
        )
        .into());
    }

    let mut cells = Vec::with_capacity(rule.cols * rule.rows);
    for (row, line) in lines.iter().enumerate() {
        if line.len() != rule.cols {
            return Err(format!(
                "glyph `{key}` in `{}` row {row} is not {} cells wide",
                rule.name, rule.cols
            )
            .into());
        }
        for byte in line.bytes() {
            cells.push(match byte {
                b'0' => 0,
                b'1' => 1,
                other => {
                    return Err(format!(
                        "glyph `{key}` in `{}` has invalid cell {:?}",
                        rule.name, other as char
                    )
                    .into())
                }
            });
        }
    }
    Ok(cells)
}

/// Renders the net part of `PixelMasterData.h`. The text depends only on the parsed data.
pub fn render_tables(net: &NetGlyphs) -> String {
    let mut out = String::new();
    out.push_str("// Net tray icon (crisp mode): these tables are drawn with 1 px cells.\n");
    out.push_str(&format!("// Glyph source: {}.\n\n", net.provenance));
    for set in &net.sets {
        if set.indexed {
            render_indexed(&mut out, set);
        } else {
            render_named(&mut out, set);
        }
    }
    out
}

/// One table of glyphs in the order of a symbol string, for example `kDigits4x7Symbols` = "0123456789KMG".
fn render_indexed(out: &mut String, set: &GlyphSet) {
    let ident = set.ident;
    let symbols: String = set.glyphs.iter().map(|glyph| glyph.key.as_str()).collect();
    let cells = set.cols * set.rows;
    let count = set.glyphs.len();

    out.push_str(&format!(
        "inline constexpr int k{ident}Cols = {};\n",
        set.cols
    ));
    out.push_str(&format!(
        "inline constexpr int k{ident}Rows = {};\n",
        set.rows
    ));
    out.push_str(&format!(
        "inline constexpr std::string_view k{ident}Symbols = \"{symbols}\";\n\n"
    ));
    out.push_str(&format!(
        "// Glyphs in the order of k{ident}Symbols: {} x {} cells, row-major, 1 = lit pixel.\n",
        set.cols, set.rows
    ));
    out.push_str(&format!(
        "inline constexpr std::array<std::array<std::uint8_t, {cells}>, {count}> k{ident} = {{{{\n"
    ));
    for glyph in &set.glyphs {
        let picture = glyph
            .cells
            .chunks(set.cols)
            .map(|row| {
                row.iter()
                    .map(|&cell| if cell == 1 { '1' } else { '0' })
                    .collect::<String>()
            })
            .collect::<Vec<_>>()
            .join(" ");
        let values = glyph
            .cells
            .iter()
            .map(|cell| cell.to_string())
            .collect::<Vec<_>>()
            .join(", ");
        out.push_str(&format!("    // {}: {picture}\n", glyph.key));
        out.push_str(&format!("    {{{values}}},\n"));
    }
    out.push_str("}};\n");
    out.push_str(&format!(
        "static_assert(k{ident}Symbols.size() == k{ident}.size(), \"one symbol per glyph\");\n\n"
    ));
}

/// One constant per glyph, named from its key: `kArrow5x5Down` and `kArrow5x5Up`.
fn render_named(out: &mut String, set: &GlyphSet) {
    let ident = set.ident;
    out.push_str(&format!(
        "inline constexpr int k{ident}Cols = {};\n",
        set.cols
    ));
    out.push_str(&format!(
        "inline constexpr int k{ident}Rows = {};\n\n",
        set.rows
    ));
    for glyph in &set.glyphs {
        let name = format!("k{ident}{}", capitalize(&glyph.key));
        out.push_str(&format!(
            "// {ident} {}, row by row (1 = lit pixel).\n",
            glyph.key
        ));
        out.push_str(&format!(
            "inline constexpr std::array<std::uint8_t, {}> {name} = {{{{\n",
            set.cols * set.rows
        ));
        for row in glyph.cells.chunks(set.cols) {
            let values = row
                .iter()
                .map(|cell| cell.to_string())
                .collect::<Vec<_>>()
                .join(", ");
            out.push_str(&format!("    {values},\n"));
        }
        out.push_str("}};\n\n");
    }
}

fn capitalize(key: &str) -> String {
    let mut chars = key.chars();
    match chars.next() {
        Some(first) => first.to_uppercase().chain(chars).collect(),
        None => String::new(),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::{json, Value};
    use std::path::Path;

    fn shipped_json() -> String {
        let path = Path::new(env!("CARGO_MANIFEST_DIR")).join("data/net-glyphs.json");
        std::fs::read_to_string(&path)
            .unwrap_or_else(|error| panic!("cannot read {}: {error}", path.display()))
    }

    /// The shipped file as a JSON tree, so a test can break one field and parse the result.
    fn shipped_value() -> Value {
        serde_json::from_str(&shipped_json()).unwrap()
    }

    fn parse_value(value: &Value) -> Result<NetGlyphs> {
        parse_net_glyphs(&value.to_string())
    }

    fn error_of(result: Result<NetGlyphs>) -> String {
        match result {
            Ok(_) => panic!("the file was accepted but should be rejected"),
            Err(error) => error.to_string(),
        }
    }

    fn set_index(value: &Value, name: &str) -> usize {
        value["sets"]
            .as_array()
            .unwrap()
            .iter()
            .position(|set| set["name"] == name)
            .unwrap()
    }

    fn glyph_index(value: &Value, name: &str, key: &str) -> usize {
        let set = set_index(value, name);
        value["sets"][set]["glyphs"]
            .as_array()
            .unwrap()
            .iter()
            .position(|glyph| glyph["key"] == key)
            .unwrap()
    }

    #[test]
    fn shipped_file_holds_the_three_sets_in_order() {
        let net = parse_net_glyphs(&shipped_json()).unwrap();
        let counts: Vec<(&str, usize)> = net
            .sets
            .iter()
            .map(|set| (set.ident, set.glyphs.len()))
            .collect();

        assert_eq!(
            counts,
            vec![("Letters3x5", 11), ("Digits4x7", 17), ("Arrow5x5", 2)]
        );
    }

    #[test]
    fn letter_n_uses_the_corrected_shape() {
        let net = parse_net_glyphs(&shipped_json()).unwrap();
        let letters = net
            .sets
            .iter()
            .find(|set| set.ident == "Letters3x5")
            .unwrap();
        let n = letters
            .glyphs
            .iter()
            .find(|glyph| glyph.key == "N")
            .unwrap();

        // 101 / 111 / 111 / 111 / 101. The shipped 110 / 101 / 101 / 101 / 101 is not used.
        // The design package draws N that way (components/bundle.js line 27, LET.N). That shape has no diagonal and
        // reads as a broken D, so the file keeps the corrected shape. No other glyph was changed.
        assert_eq!(n.cells, vec![1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1]);
    }

    #[test]
    fn rejects_a_row_that_is_not_as_wide_as_the_grid() {
        let mut value = shipped_value();
        let set = set_index(&value, "letters-3x5");
        let glyph = glyph_index(&value, "letters-3x5", "D");
        value["sets"][set]["glyphs"][glyph]["rows"][0] = json!("11");

        let message = error_of(parse_value(&value));

        assert!(message.contains("row 0"), "{message}");
        assert!(message.contains("3 cells wide"), "{message}");
    }

    #[test]
    fn rejects_a_glyph_with_the_wrong_number_of_rows() {
        let mut value = shipped_value();
        let set = set_index(&value, "digits-4x7");
        let glyph = glyph_index(&value, "digits-4x7", "8");
        value["sets"][set]["glyphs"][glyph]["rows"]
            .as_array_mut()
            .unwrap()
            .pop();

        let message = error_of(parse_value(&value));

        assert!(message.contains("glyph `8`"), "{message}");
        assert!(message.contains("6 rows, expected 7"), "{message}");
    }

    #[test]
    fn rejects_a_cell_that_is_not_zero_or_one() {
        let mut value = shipped_value();
        let set = set_index(&value, "arrows-5x5");
        let glyph = glyph_index(&value, "arrows-5x5", "up");
        value["sets"][set]["glyphs"][glyph]["rows"][2] = json!("1x111");

        let message = error_of(parse_value(&value));

        assert!(message.contains("glyph `up`"), "{message}");
        assert!(message.contains("invalid cell 'x'"), "{message}");
    }

    #[test]
    fn rejects_an_unknown_set_name() {
        let mut value = shipped_value();
        let set = set_index(&value, "letters-3x5");
        value["sets"][set]["name"] = json!("letters-5x3");

        let message = error_of(parse_value(&value));

        assert!(message.contains("unknown set `letters-5x3`"), "{message}");
    }

    #[test]
    fn rejects_a_lowercase_glyph_that_is_not_a_bit_unit() {
        let mut value = shipped_value();
        let set = set_index(&value, "letters-3x5");
        let glyph = glyph_index(&value, "letters-3x5", "k");
        value["sets"][set]["glyphs"][glyph]["key"] = json!("b");

        let message = error_of(parse_value(&value));

        assert!(message.contains("unknown glyph `b`"), "{message}");
    }

    #[test]
    fn rejects_a_set_with_another_grid() {
        let mut value = shipped_value();
        let set = set_index(&value, "letters-3x5");
        value["sets"][set]["cols"] = json!(4);

        let message = error_of(parse_value(&value));

        assert!(message.contains("letters-3x5"), "{message}");
        assert!(message.contains("is 4x5, expected 3x5"), "{message}");
    }

    #[test]
    fn rejects_a_missing_glyph() {
        let mut value = shipped_value();
        let set = set_index(&value, "letters-3x5");
        let glyph = glyph_index(&value, "letters-3x5", "D");
        value["sets"][set]["glyphs"]
            .as_array_mut()
            .unwrap()
            .remove(glyph);

        let message = error_of(parse_value(&value));

        assert!(message.contains("missing glyph `D`"), "{message}");
    }

    #[test]
    fn rejects_a_duplicate_glyph() {
        let mut value = shipped_value();
        let set = set_index(&value, "letters-3x5");
        let copy = value["sets"][set]["glyphs"][0].clone();
        value["sets"][set]["glyphs"]
            .as_array_mut()
            .unwrap()
            .push(copy);

        let message = error_of(parse_value(&value));

        assert!(message.contains("glyph `D` twice"), "{message}");
    }

    #[test]
    fn rejects_an_unknown_glyph_key() {
        let mut value = shipped_value();
        let set = set_index(&value, "letters-3x5");
        value["sets"][set]["glyphs"][0]["key"] = json!("Q");

        let message = error_of(parse_value(&value));

        assert!(message.contains("unknown glyph `Q`"), "{message}");
    }

    #[test]
    fn rejects_a_file_without_a_provenance_note() {
        let mut value = shipped_value();
        value["provenance"] = json!("  ");

        let message = error_of(parse_value(&value));

        assert!(message.contains("provenance"), "{message}");
    }

    #[test]
    fn rejects_a_provenance_note_with_a_backslash() {
        let mut value = shipped_value();
        value["provenance"] = json!("design\\package");

        let message = error_of(parse_value(&value));

        assert!(message.contains("backslash"), "{message}");
    }

    #[test]
    fn a_provenance_note_with_line_breaks_stays_on_one_comment_line() {
        let mut value = shipped_value();
        value["provenance"] = json!("first part\nsecond part");

        let net = parse_value(&value).unwrap();
        let text = render_tables(&net);

        assert!(
            text.contains("// Glyph source: first part second part.\n"),
            "{text}"
        );
    }

    #[test]
    fn rejects_an_unknown_field_in_the_file() {
        let mut value = shipped_value();
        value["correction"] = json!("a note that belongs in the provenance");

        let message = error_of(parse_value(&value));

        assert!(message.contains("correction"), "{message}");
    }

    #[test]
    fn rejects_a_missing_set() {
        let mut value = shipped_value();
        let set = set_index(&value, "arrows-5x5");
        value["sets"].as_array_mut().unwrap().remove(set);

        let message = error_of(parse_value(&value));

        assert!(message.contains("set `arrows-5x5` is missing"), "{message}");
    }

    #[test]
    fn rejects_a_set_listed_twice() {
        let mut value = shipped_value();
        let set = set_index(&value, "letters-3x5");
        let copy = value["sets"][set].clone();
        value["sets"].as_array_mut().unwrap().push(copy);

        let message = error_of(parse_value(&value));

        assert!(
            message.contains("set `letters-3x5` is listed 2 times"),
            "{message}"
        );
    }

    #[test]
    fn lowercase_bit_unit_glyphs_follow_the_capitals_in_both_sets() {
        let net = parse_net_glyphs(&shipped_json()).unwrap();
        let text = render_tables(&net);

        // The bit/s units k, m, g and t come after K, M and G, so a symbol's index is its row in the table.
        assert!(text
            .contains("inline constexpr std::string_view kLetters3x5Symbols = \"DNUPKMGkmgt\";\n"));
        assert!(text.contains(
            "inline constexpr std::string_view kDigits4x7Symbols = \"0123456789KMGkmgt\";\n"
        ));
        assert!(text.contains(
            "    // k: 100 101 110 101 101\n    {1, 0, 0, 1, 0, 1, 1, 1, 0, 1, 0, 1, 1, 0, 1},\n"
        ));
        assert!(text.contains(
            "    // m: 000 111 111 101 101\n    {0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 0, 1, 1, 0, 1},\n"
        ));
        assert!(text.contains(
            "    // g: 011 101 011 001 110\n    {0, 1, 1, 1, 0, 1, 0, 1, 1, 0, 0, 1, 1, 1, 0},\n"
        ));
        assert!(text.contains(
            "    // t: 010 111 010 010 011\n    {0, 1, 0, 1, 1, 1, 0, 1, 0, 0, 1, 0, 0, 1, 1},\n"
        ));
        assert!(text.contains(
            "    // k: 1000 1000 1001 1010 1100 1010 1001\n    {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 1, 1, 0, 1, 0, 1, 1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 1},\n"
        ));
        assert!(text.contains(
            "    // m: 0000 0000 1110 1111 1001 1001 1001\n    {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 0, 1, 1, 1, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1},\n"
        ));
        assert!(text.contains(
            "    // g: 0000 0111 1001 1001 0111 0001 0110\n    {0, 0, 0, 0, 0, 1, 1, 1, 1, 0, 0, 1, 1, 0, 0, 1, 0, 1, 1, 1, 0, 0, 0, 1, 0, 1, 1, 0},\n"
        ));
        assert!(text.contains(
            "    // t: 0100 0100 1110 0100 0100 0100 0011\n    {0, 1, 0, 0, 0, 1, 0, 0, 1, 1, 1, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 1, 1},\n"
        ));
    }

    #[test]
    fn rendered_tables_keep_symbols_and_rows_in_file_order() {
        let net = parse_net_glyphs(&shipped_json()).unwrap();
        let text = render_tables(&net);

        assert!(text
            .contains("inline constexpr std::string_view kLetters3x5Symbols = \"DNUPKMGkmgt\";\n"));
        assert!(text.contains(
            "    // D: 110 101 101 101 110\n    {1, 1, 0, 1, 0, 1, 1, 0, 1, 1, 0, 1, 1, 1, 0},\n"
        ));
        assert!(text.contains(
            "inline constexpr std::string_view kDigits4x7Symbols = \"0123456789KMGkmgt\";\n"
        ));
        assert!(text.contains(
            "    // 1: 0010 0110 0010 0010 0010 0010 0111\n    {0, 0, 1, 0, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 1, 1, 1},\n"
        ));
        assert!(text.contains(
            "inline constexpr std::array<std::uint8_t, 25> kArrow5x5Down = {{\n    0, 0, 1, 0, 0,\n"
        ));
        assert!(text.contains("kArrow5x5Up = {{\n"));
    }
}
