//! Generates the native design tokens from `design/vitalis-design-system/tokens.json`.
//!
//! The outputs are `native/windows/Platform/Tokens.h` (C++20) and
//! `native/macos/Vitalis/Tokens.swift`. Generation is pure: the same input
//! always yields byte-identical text, with LF line endings and no timestamps.

pub mod json;

use std::fs;
use std::path::{Path, PathBuf};

/// Design tokens, relative to the repository root.
pub const TOKENS_PATH: &str = "design/vitalis-design-system/tokens.json";
/// C++20 header for the Windows shell, relative to the repository root.
pub const HEADER_PATH: &str = "native/windows/Platform/Tokens.h";
/// Swift file for the macOS shell, relative to the repository root.
pub const SWIFT_PATH: &str = "native/macos/Vitalis/Tokens.swift";

/// An 8-bit RGBA color. Alpha 255 is opaque.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Rgba {
    pub r: u8,
    pub g: u8,
    pub b: u8,
    pub a: u8,
}

/// A length from tokens.json: whole pixels, or a percentage (only `radius-round`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Length {
    Px(u32),
    Percent(u32),
}

/// A color token with its light and dark values.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ColorToken {
    pub name: String,
    pub light: Rgba,
    pub dark: Rgba,
}

/// A named length such as `space-1` or `icon-tray-100`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct NamedLength {
    pub name: String,
    pub length: Length,
}

/// A text style with its size, line height and weight.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct TypeStyle {
    pub name: String,
    pub font_size: u32,
    pub line_height: u32,
    pub font_weight: u32,
}

/// Everything the generator reads from tokens.json, in file order.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Tokens {
    pub colors: Vec<ColorToken>,
    pub font_sans: String,
    pub font_mono: String,
    pub styles: Vec<TypeStyle>,
    pub spacing: Vec<NamedLength>,
    pub radii: Vec<NamedLength>,
    pub icon_sizes: Vec<NamedLength>,
}

/// One output file with its path under the repository root and its exact text.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GeneratedFile {
    pub path: PathBuf,
    pub contents: String,
}

/// Reads `tokens.json` under `root` and renders both output files.
pub fn build_outputs(root: &Path) -> Result<Vec<GeneratedFile>, String> {
    let source_path = root.join(TOKENS_PATH);
    let source = fs::read_to_string(&source_path)
        .map_err(|error| format!("cannot read {}: {error}", source_path.display()))?;
    let (header, swift) = render_from_source(&source)?;
    Ok(vec![
        GeneratedFile {
            path: root.join(HEADER_PATH),
            contents: header,
        },
        GeneratedFile {
            path: root.join(SWIFT_PATH),
            contents: swift,
        },
    ])
}

/// Writes each file, creating parent directories as needed.
pub fn write_outputs(files: &[GeneratedFile]) -> Result<(), String> {
    for file in files {
        if let Some(parent) = file.path.parent() {
            fs::create_dir_all(parent)
                .map_err(|error| format!("cannot create {}: {error}", parent.display()))?;
        }
        fs::write(&file.path, &file.contents)
            .map_err(|error| format!("cannot write {}: {error}", file.path.display()))?;
    }
    Ok(())
}

/// Fails if any file differs from its generated text. Never writes.
pub fn check_outputs(files: &[GeneratedFile]) -> Result<(), String> {
    let mut stale = Vec::new();
    for file in files {
        // Compare LF-normalized text so a CRLF checkout does not count as stale.
        let on_disk = fs::read_to_string(&file.path).map(|text| text.replace("\r\n", "\n"));
        if on_disk.ok().as_deref() != Some(file.contents.as_str()) {
            stale.push(file.path.display().to_string());
        }
    }
    if stale.is_empty() {
        Ok(())
    } else {
        Err(format!(
            "out of date, run gen-tokens without --check: {}",
            stale.join(", ")
        ))
    }
}

/// Renders both output files from the text of `tokens.json`.
pub fn render_from_source(source: &str) -> Result<(String, String), String> {
    let tokens = parse_tokens(source)?;
    Ok((render_header(&tokens), render_swift(&tokens)))
}

/// Parses the parts of tokens.json that the generator uses.
pub fn parse_tokens(source: &str) -> Result<Tokens, String> {
    let root = json::parse(source)?;

    let colors = root
        .get("color")?
        .get("tokens")?
        .as_array()?
        .iter()
        .map(parse_color_token)
        .collect::<Result<Vec<_>, _>>()?;

    let type_root = root.get("type")?;
    let families = type_root.get("families")?;
    let font_sans = families.get("sans")?.as_str()?.to_string();
    let font_mono = families.get("mono")?.as_str()?.to_string();

    let mut styles = Vec::new();
    for group in type_root.get("groups")?.as_array()? {
        for style in group.get("styles")?.as_array()? {
            styles.push(parse_type_style(style)?);
        }
    }

    let spacing = parse_named_lengths(root.get("spacing")?.get("tokens")?, false)?;
    let radii = parse_named_lengths(root.get("radius")?.get("tokens")?, true)?;
    let icon_sizes = parse_named_lengths(root.get("iconsize")?.get("tokens")?, false)?;

    Ok(Tokens {
        colors,
        font_sans,
        font_mono,
        styles,
        spacing,
        radii,
        icon_sizes,
    })
}

/// Parses `#rrggbb` or `#rrggbbaa`. A color without alpha is opaque.
pub fn parse_hex_color(value: &str) -> Result<Rgba, String> {
    let digits = value
        .strip_prefix('#')
        .ok_or_else(|| format!("color '{value}' must start with '#'"))?;
    if digits.len() != 6 && digits.len() != 8 {
        return Err(format!("color '{value}' must be #rrggbb or #rrggbbaa"));
    }
    if !digits.chars().all(|c| c.is_ascii_hexdigit()) {
        return Err(format!("color '{value}' has a non-hex digit"));
    }
    let channel = |index: usize| {
        u8::from_str_radix(&digits[index..index + 2], 16)
            .map_err(|_| format!("color '{value}' has an invalid channel"))
    };
    let alpha = if digits.len() == 8 { channel(6)? } else { 255 };
    Ok(Rgba {
        r: channel(0)?,
        g: channel(2)?,
        b: channel(4)?,
        a: alpha,
    })
}

/// Parses a length such as `4px` or `50%`.
pub fn parse_length(value: &str) -> Result<Length, String> {
    if let Some(number) = value.strip_suffix("px") {
        Ok(Length::Px(parse_whole(number, value)?))
    } else if let Some(number) = value.strip_suffix('%') {
        Ok(Length::Percent(parse_whole(number, value)?))
    } else {
        Err(format!("length '{value}' must be in px or %"))
    }
}

/// Converts `surface-raised` to `SurfaceRaised`.
pub fn pascal_case(name: &str) -> String {
    name.split('-')
        .map(|part| {
            let mut chars = part.chars();
            match chars.next() {
                Some(first) => first.to_uppercase().chain(chars).collect(),
                None => String::new(),
            }
        })
        .collect()
}

/// Converts `surface-raised` to `surfaceRaised`.
pub fn camel_case(name: &str) -> String {
    let pascal = pascal_case(name);
    let mut chars = pascal.chars();
    match chars.next() {
        Some(first) => first.to_lowercase().chain(chars).collect(),
        None => String::new(),
    }
}

fn parse_color_token(item: &json::Value) -> Result<ColorToken, String> {
    let name = item.get("name")?.as_str()?.to_string();
    let light = parse_hex_color(item.get("value")?.get("light")?.as_str()?)
        .map_err(|error| format!("token '{name}': {error}"))?;
    let dark = parse_hex_color(item.get("value")?.get("dark")?.as_str()?)
        .map_err(|error| format!("token '{name}': {error}"))?;
    Ok(ColorToken { name, light, dark })
}

fn parse_named_lengths(
    list: &json::Value,
    allow_percent: bool,
) -> Result<Vec<NamedLength>, String> {
    list.as_array()?
        .iter()
        .map(|item| -> Result<NamedLength, String> {
            let name = item.get("name")?.as_str()?.to_string();
            let length = parse_length(item.get("value")?.as_str()?)?;
            if !allow_percent && matches!(length, Length::Percent(_)) {
                return Err(format!("token '{name}' must be in px"));
            }
            Ok(NamedLength { name, length })
        })
        .collect()
}

fn parse_type_style(style: &json::Value) -> Result<TypeStyle, String> {
    Ok(TypeStyle {
        name: style.get("name")?.as_str()?.to_string(),
        font_size: px_value(style.get("fontSize")?.as_str()?)?,
        line_height: px_value(style.get("lineHeight")?.as_str()?)?,
        font_weight: whole_number(style.get("fontWeight")?)?,
    })
}

fn parse_whole(digits: &str, value: &str) -> Result<u32, String> {
    digits
        .parse::<u32>()
        .map_err(|_| format!("length '{value}' is not a whole number"))
}

fn px_value(value: &str) -> Result<u32, String> {
    match parse_length(value)? {
        Length::Px(px) => Ok(px),
        Length::Percent(_) => Err(format!("length '{value}' must be in px")),
    }
}

fn whole_number(value: &json::Value) -> Result<u32, String> {
    let number = value.as_number()?;
    if number.fract() == 0.0 && (0.0..=f64::from(u32::MAX)).contains(&number) {
        Ok(number as u32)
    } else {
        Err(format!("{number} is not a whole number"))
    }
}

fn cpp_color_name(name: &str) -> String {
    format!("k{}", pascal_case(name))
}

fn cpp_length_name(token: &NamedLength) -> String {
    match token.length {
        Length::Px(_) => format!("k{}", pascal_case(&token.name)),
        Length::Percent(_) => format!("k{}Percent", pascal_case(&token.name)),
    }
}

fn swift_length_name(token: &NamedLength) -> String {
    match token.length {
        Length::Px(_) => camel_case(&token.name),
        Length::Percent(_) => format!("{}Percent", camel_case(&token.name)),
    }
}

fn length_value(length: Length) -> u32 {
    match length {
        Length::Px(value) | Length::Percent(value) => value,
    }
}

fn cpp_rgba(color: Rgba) -> String {
    format!(
        "Rgba{{0x{:02x}, 0x{:02x}, 0x{:02x}, 0x{:02x}}}",
        color.r, color.g, color.b, color.a
    )
}

fn swift_rgba(color: Rgba) -> String {
    format!(
        "Rgba(r: 0x{:02x}, g: 0x{:02x}, b: 0x{:02x}, a: 0x{:02x})",
        color.r, color.g, color.b, color.a
    )
}

/// Escapes a string for a C++ or Swift string literal.
fn escape_literal(text: &str) -> String {
    text.replace('\\', "\\\\").replace('"', "\\\"")
}

/// Appends `text` and a newline (LF) to `out`.
fn line(out: &mut String, text: impl AsRef<str>) {
    out.push_str(text.as_ref());
    out.push('\n');
}

/// Renders `Tokens.h`, the C++20 header for the Windows shell.
pub fn render_header(tokens: &Tokens) -> String {
    let mut out = String::new();
    line(
        &mut out,
        "// GENERATED by tools/gen-tokens from design/vitalis-design-system/tokens.json.",
    );
    line(&mut out, "// Do not edit by hand. Change tokens.json, then run `cargo run -p gen-tokens` from the repo root.");
    line(&mut out, "");
    line(&mut out, "#pragma once");
    line(&mut out, "");
    line(&mut out, "#include <cstdint>");
    line(&mut out, "");
    line(&mut out, "namespace vitalis::tokens {");
    line(&mut out, "");
    line(&mut out, "// 8-bit RGBA color. Alpha 255 is opaque.");
    line(&mut out, "struct Rgba {");
    line(&mut out, "    std::uint8_t r;");
    line(&mut out, "    std::uint8_t g;");
    line(&mut out, "    std::uint8_t b;");
    line(&mut out, "    std::uint8_t a;");
    line(&mut out, "};");
    line(&mut out, "");
    line(
        &mut out,
        "// One complete color theme, with one field per color token in tokens.json order.",
    );
    line(&mut out, "struct ThemeColors {");
    for color in &tokens.colors {
        line(
            &mut out,
            format!("    Rgba {};", cpp_color_name(&color.name)),
        );
    }
    line(&mut out, "};");
    line(&mut out, "");
    line(&mut out, "inline constexpr ThemeColors kLight{");
    for color in &tokens.colors {
        line(
            &mut out,
            format!(
                "    .{} = {},",
                cpp_color_name(&color.name),
                cpp_rgba(color.light)
            ),
        );
    }
    line(&mut out, "};");
    line(&mut out, "");
    line(&mut out, "inline constexpr ThemeColors kDark{");
    for color in &tokens.colors {
        line(
            &mut out,
            format!(
                "    .{} = {},",
                cpp_color_name(&color.name),
                cpp_rgba(color.dark)
            ),
        );
    }
    line(&mut out, "};");
    line(&mut out, "");
    line(
        &mut out,
        "// Font family fallback lists, as written in tokens.json.",
    );
    line(
        &mut out,
        format!(
            "inline constexpr const wchar_t* kFontSans = L\"{}\";",
            escape_literal(&tokens.font_sans)
        ),
    );
    line(
        &mut out,
        format!(
            "inline constexpr const wchar_t* kFontMono = L\"{}\";",
            escape_literal(&tokens.font_mono)
        ),
    );
    line(&mut out, "");
    line(
        &mut out,
        "// Type styles: sizes and line heights in logical pixels, font weight as a CSS number.",
    );
    for style in &tokens.styles {
        let base = pascal_case(&style.name);
        line(
            &mut out,
            format!(
                "inline constexpr int k{base}FontSize = {};",
                style.font_size
            ),
        );
        line(
            &mut out,
            format!(
                "inline constexpr int k{base}LineHeight = {};",
                style.line_height
            ),
        );
        line(
            &mut out,
            format!(
                "inline constexpr int k{base}FontWeight = {};",
                style.font_weight
            ),
        );
    }
    line(&mut out, "");
    line(&mut out, "// Spacing scale in logical pixels.");
    push_cpp_lengths(&mut out, &tokens.spacing);
    line(&mut out, "");
    line(
        &mut out,
        "// Corner radii in logical pixels. The round radius is a percentage, kept as its number.",
    );
    push_cpp_lengths(&mut out, &tokens.radii);
    line(&mut out, "");
    line(
        &mut out,
        "// Icon sizes in logical pixels, one per surface.",
    );
    push_cpp_lengths(&mut out, &tokens.icon_sizes);
    line(&mut out, "");
    line(&mut out, "}  // namespace vitalis::tokens");
    out
}

fn push_cpp_lengths(out: &mut String, lengths: &[NamedLength]) {
    for token in lengths {
        line(
            out,
            format!(
                "inline constexpr int {} = {};",
                cpp_length_name(token),
                length_value(token.length)
            ),
        );
    }
}

/// Renders `Tokens.swift`, the Swift file for the macOS shell.
pub fn render_swift(tokens: &Tokens) -> String {
    let mut out = String::new();
    line(
        &mut out,
        "// GENERATED by tools/gen-tokens from design/vitalis-design-system/tokens.json.",
    );
    line(&mut out, "// Do not edit by hand. Change tokens.json, then run `cargo run -p gen-tokens` from the repo root.");
    line(&mut out, "");
    line(
        &mut out,
        "/// Design tokens shared with the Windows header.",
    );
    line(&mut out, "enum VitalisTokens {");
    line(&mut out, "    /// 8-bit RGBA color. Alpha 255 is opaque.");
    line(&mut out, "    struct Rgba: Equatable {");
    line(&mut out, "        let r: UInt8");
    line(&mut out, "        let g: UInt8");
    line(&mut out, "        let b: UInt8");
    line(&mut out, "        let a: UInt8");
    line(&mut out, "    }");
    line(&mut out, "");
    line(
        &mut out,
        "    /// One complete color theme, with one property per color token in tokens.json order.",
    );
    line(&mut out, "    struct ThemeColors: Equatable {");
    for color in &tokens.colors {
        line(
            &mut out,
            format!("        let {}: Rgba", camel_case(&color.name)),
        );
    }
    line(&mut out, "    }");
    line(&mut out, "");
    push_swift_theme(&mut out, "light", &tokens.colors, |color| color.light);
    push_swift_theme(&mut out, "dark", &tokens.colors, |color| color.dark);
    line(
        &mut out,
        "    // Font family fallback lists, as written in tokens.json.",
    );
    line(
        &mut out,
        format!(
            "    static let fontSans = \"{}\"",
            escape_literal(&tokens.font_sans)
        ),
    );
    line(
        &mut out,
        format!(
            "    static let fontMono = \"{}\"",
            escape_literal(&tokens.font_mono)
        ),
    );
    line(&mut out, "");
    line(
        &mut out,
        "    // Type styles: sizes and line heights in logical pixels, font weight as a number.",
    );
    for style in &tokens.styles {
        let base = camel_case(&style.name);
        line(
            &mut out,
            format!("    static let {base}FontSize = {}", style.font_size),
        );
        line(
            &mut out,
            format!("    static let {base}LineHeight = {}", style.line_height),
        );
        line(
            &mut out,
            format!("    static let {base}FontWeight = {}", style.font_weight),
        );
    }
    line(&mut out, "");
    line(&mut out, "    // Spacing scale in logical pixels.");
    push_swift_lengths(&mut out, &tokens.spacing);
    line(&mut out, "");
    line(&mut out, "    // Corner radii in logical pixels. The round radius is a percentage, kept as its number.");
    push_swift_lengths(&mut out, &tokens.radii);
    line(&mut out, "");
    line(
        &mut out,
        "    // Icon sizes in logical pixels, one per surface.",
    );
    push_swift_lengths(&mut out, &tokens.icon_sizes);
    line(&mut out, "}");
    out
}

fn push_swift_theme(
    out: &mut String,
    theme: &str,
    colors: &[ColorToken],
    pick: fn(&ColorToken) -> Rgba,
) {
    line(out, format!("    static let {theme} = ThemeColors("));
    for color in colors {
        line(
            out,
            format!(
                "        {}: {},",
                camel_case(&color.name),
                swift_rgba(pick(color))
            ),
        );
    }
    line(out, "    )");
    line(out, "");
}

fn push_swift_lengths(out: &mut String, lengths: &[NamedLength]) {
    for token in lengths {
        line(
            out,
            format!(
                "    static let {} = {}",
                swift_length_name(token),
                length_value(token.length)
            ),
        );
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const TOKENS_JSON: &str = include_str!("../../../design/vitalis-design-system/tokens.json");

    fn outputs() -> (String, String) {
        render_from_source(TOKENS_JSON).expect("tokens.json renders")
    }

    #[test]
    fn output_is_deterministic() {
        assert_eq!(outputs(), outputs());
    }

    #[test]
    fn outputs_use_lf_and_end_with_a_newline() {
        let (header, swift) = outputs();
        for text in [header.as_str(), swift.as_str()] {
            assert!(text.ends_with('\n'));
            assert!(!text.contains('\r'));
        }
    }

    #[test]
    fn parses_hex_colors_with_and_without_alpha() {
        assert_eq!(
            parse_hex_color("#f3f4f6"),
            Ok(Rgba {
                r: 0xf3,
                g: 0xf4,
                b: 0xf6,
                a: 0xff
            })
        );
        assert_eq!(
            parse_hex_color("#11141840"),
            Ok(Rgba {
                r: 0x11,
                g: 0x14,
                b: 0x18,
                a: 0x40
            })
        );
        assert!(parse_hex_color("#fff").is_err());
        assert!(parse_hex_color("f3f4f6").is_err());
        assert!(parse_hex_color("#gggggg").is_err());
    }

    #[test]
    fn converts_token_names_to_identifiers() {
        assert_eq!(pascal_case("surface-raised"), "SurfaceRaised");
        assert_eq!(camel_case("surface-raised"), "surfaceRaised");
        assert_eq!(pascal_case("icon-tray-100"), "IconTray100");
        assert_eq!(camel_case("series-a"), "seriesA");
    }

    #[test]
    fn known_color_appears_in_both_outputs() {
        let (header, swift) = outputs();
        assert!(header.contains(".kSurface = Rgba{0xf3, 0xf4, 0xf6, 0xff},"));
        assert!(swift.contains("surface: Rgba(r: 0xf3, g: 0xf4, b: 0xf6, a: 0xff),"));
    }

    #[test]
    fn every_token_appears_in_both_outputs() {
        let tokens = parse_tokens(TOKENS_JSON).expect("tokens.json parses");
        let (header, swift) = outputs();

        for color in &tokens.colors {
            let cpp = format!(".{} = Rgba{{", cpp_color_name(&color.name));
            let swift_entry = format!("        {}: Rgba(", camel_case(&color.name));
            assert!(header.contains(cpp.as_str()), "{cpp} missing from header");
            assert!(
                swift.contains(swift_entry.as_str()),
                "{swift_entry} missing from swift"
            );
        }

        for style in &tokens.styles {
            let base = pascal_case(&style.name);
            let swift_base = camel_case(&style.name);
            let fields = [
                ("FontSize", style.font_size),
                ("LineHeight", style.line_height),
                ("FontWeight", style.font_weight),
            ];
            for (suffix, value) in fields {
                let cpp = format!("inline constexpr int k{base}{suffix} = {value};");
                let swift_line = format!("static let {swift_base}{suffix} = {value}");
                assert!(header.contains(cpp.as_str()), "{cpp} missing from header");
                assert!(
                    swift.contains(swift_line.as_str()),
                    "{swift_line} missing from swift"
                );
            }
        }

        for token in tokens
            .spacing
            .iter()
            .chain(&tokens.radii)
            .chain(&tokens.icon_sizes)
        {
            let value = length_value(token.length);
            let cpp = format!("inline constexpr int {} = {value};", cpp_length_name(token));
            let swift_line = format!("static let {} = {value}", swift_length_name(token));
            assert!(header.contains(cpp.as_str()), "{cpp} missing from header");
            assert!(
                swift.contains(swift_line.as_str()),
                "{swift_line} missing from swift"
            );
        }

        assert!(header.contains("inline constexpr const wchar_t* kFontSans = L\""));
        assert!(header.contains("inline constexpr const wchar_t* kFontMono = L\""));
        assert!(swift.contains("static let fontSans = \""));
        assert!(swift.contains("static let fontMono = \""));
    }
}
