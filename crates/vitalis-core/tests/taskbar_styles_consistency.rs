//! Consistency of the macOS style table of the Windows taskbar widget with the Rust catalog.
//!
//! `native/windows/Platform/WidgetStyles.h` mirrors `macos_styles` and `macos_default_style` of
//! `catalog.rs`, which is the truth. This test reads the header as text and parses its table: one
//! row per module, each in exactly this form (the allowed names in order, the default last):
//!
//! `{"cpu", {"chart", "bars", "ring", "glyph", "text"}, "chart"},`
//!
//! A missing header fails the test. It is not skipped, as the version checks are skipped, because
//! the table is part of the widget from the start.

use std::path::Path;

use vitalis_core::catalog::{macos_default_style, macos_styles, Module};

/// The header, relative to the workspace root.
const HEADER: &str = "native/windows/Platform/WidgetStyles.h";

/// Every module of the catalog.
const ALL_MODULES: [Module; 6] = [
    Module::Cpu,
    Module::Gpu,
    Module::Mem,
    Module::Disk,
    Module::Net,
    Module::Tmp,
];

/// One row of the table in the header.
#[derive(Debug)]
struct Row {
    code: String,
    styles: Vec<String>,
    default: String,
}

/// Returns the text between the first pair of double quotes, and what follows the closing quote.
fn quoted(text: &str) -> Option<(&str, &str)> {
    let rest = text.strip_prefix('"')?;
    let end = rest.find('"')?;
    Some((&rest[..end], &rest[end + 1..]))
}

/// Parses one row in the form of the module comment. Returns `None` for any other text.
fn parse_row(line: &str) -> Option<Row> {
    let body = line.trim().strip_prefix('{')?.strip_suffix("},")?;
    let (code, rest) = quoted(body)?;
    let rest = rest.strip_prefix(", {")?;
    let close = rest.find('}')?;
    let (default, tail) = quoted(rest[close + 1..].strip_prefix(", ")?)?;
    if !tail.is_empty() {
        return None;
    }
    let mut styles = Vec::new();
    for item in rest[..close].split(", ") {
        let (style, tail) = quoted(item)?;
        if !tail.is_empty() {
            return None;
        }
        styles.push(style.to_string());
    }
    Some(Row {
        code: code.to_string(),
        styles,
        default: default.to_string(),
    })
}

/// Returns the rows of the table. Each line that starts with `{"` must parse, or the check fails with that line.
fn table_rows(header: &str) -> Vec<Row> {
    header
        .lines()
        .filter(|line| line.trim_start().starts_with("{\""))
        .map(|line| {
            parse_row(line).unwrap_or_else(|| {
                panic!(
                    "{HEADER}: this table line does not follow the row form: {}",
                    line.trim()
                )
            })
        })
        .collect()
}

#[test]
fn widget_style_table_matches_the_catalog() {
    let path = Path::new(env!("CARGO_MANIFEST_DIR"))
        .join("..")
        .join("..")
        .join(HEADER);
    if !path.is_file() {
        panic!(
            "{HEADER} does not exist yet; create the macOS style table of the taskbar widget (T035) \
             so that its rows can be compared with catalog.rs"
        );
    }
    let header = std::fs::read_to_string(&path)
        .unwrap_or_else(|error| panic!("cannot read {}: {error}", path.display()));
    let rows = table_rows(&header);
    assert_eq!(
        rows.len(),
        ALL_MODULES.len(),
        "{HEADER} must have one table row per module of catalog.rs, found {} rows",
        rows.len()
    );
    for module in ALL_MODULES {
        let code = module.as_str();
        let matching: Vec<&Row> = rows.iter().filter(|row| row.code == code).collect();
        assert_eq!(
            matching.len(),
            1,
            "{HEADER} must have exactly one row for module `{code}`"
        );
        let row = matching[0];
        let mut expected = macos_styles(module).to_vec();
        expected.sort_unstable();
        let mut actual: Vec<&str> = row.styles.iter().map(String::as_str).collect();
        actual.sort_unstable();
        assert_eq!(
            actual, expected,
            "the allowed styles of `{code}` in {HEADER} differ from macos_styles in catalog.rs"
        );
        assert_eq!(
            row.default.as_str(),
            macos_default_style(module),
            "the default of `{code}` in {HEADER} differs from macos_default_style in catalog.rs"
        );
    }
}

#[test]
fn table_row_parser_reads_the_form_and_refuses_the_rest() {
    let row =
        parse_row(r#"    {"net", {"chart", "text"}, "chart"},"#).expect("the row form parses");
    assert_eq!(row.code, "net");
    assert_eq!(row.styles, ["chart", "text"]);
    assert_eq!(row.default, "chart");
    // A missing comma between two names, and a row without its closing comma, are not the form.
    assert!(parse_row(r#"{"net", {"chart" "text"}, "chart"},"#).is_none());
    assert!(parse_row(r#"{"net", {"chart", "text"}, "chart"}"#).is_none());
}
