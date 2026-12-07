//! Vector geometry of the module icons. The design SVGs are read through the usvg tree, and the paths are
//! written as C++ tables (`native/windows/Platform/ModuleIconData.h`) and as a XAML resource dictionary
//! (`native/windows/VitalisSettings/ModuleIcons.xaml`).

use std::fs;
use std::path::PathBuf;

use resvg::usvg::tiny_skia_path::{self, PathSegment, Point as SkPoint, Transform};
use resvg::usvg::{self, Group, Node, Options, Tree};

use crate::Result;

/// Lookup keys of the native header, each with the design icon (file stem in `ICON_DIR`) it draws.
/// The keys are the module codes of `crates/vitalis-core/src/catalog.rs`: `tmp` is the temperature module,
/// drawn with the thermometer glyph (`sensors`). `clock`, `power` and `fan`
/// are the GPU field keys of `crates/vitalis-core/src/capabilities.rs`. The battery icon is not a key (removed by owner
/// decision 2026-12-06): it is listed in `EXCLUDED_ICONS` in `main.rs`.
pub const ICON_KEYS: [(&str, &str); 9] = [
    ("cpu", "cpu"),
    ("gpu", "gpu"),
    ("mem", "memory"),
    ("disk", "disk"),
    ("net", "network"),
    ("tmp", "sensors"),
    ("clock", "clock"),
    ("power", "power"),
    ("fan", "fan"),
];

/// Elements an icon may contain. Anything else (text, images, filters, gradients and so on) is rejected:
/// the native shells draw only paths.
const ALLOWED_ELEMENTS: [&str; 11] = [
    "svg", "g", "path", "rect", "circle", "ellipse", "line", "polyline", "polygon", "title", "desc",
];

/// The SVG default miter limit. Fills do not use it, so they carry this value.
const DEFAULT_MITER_LIMIT: f32 = 4.0;

/// Tolerance for comparing transform components, view box sizes and stroke parameters.
const EPSILON: f32 = 1e-4;

/// One icon file as geometry in view box units.
#[derive(Debug)]
pub struct Icon {
    /// The file stem in the design icon folder, for example `cpu`.
    pub name: String,
    /// Width and height of the view box, which is square.
    pub view_box: f32,
    /// The paths in document order. An element that is both filled and stroked gives a fill, then a stroke.
    pub paths: Vec<IconPath>,
}

/// One painted path.
#[derive(Debug, Clone, PartialEq)]
pub struct IconPath {
    pub paint: Paint,
    /// Stroke width in view box units; 0 for fills.
    pub stroke_width: f32,
    pub cap: Cap,
    pub join: Join,
    pub miter_limit: f32,
    pub fill_rule: Rule,
    pub commands: Vec<Command>,
}

/// Whether a path is stroked or filled.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Paint {
    Stroke,
    Fill,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Cap {
    Butt,
    Round,
    Square,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Join {
    Miter,
    Round,
    Bevel,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Rule {
    NonZero,
    EvenOdd,
}

/// A point in view box units, rounded to three decimals.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Point {
    pub x: f32,
    pub y: f32,
}

/// One absolute path command. Quadratic segments from the SVG are written as cubic ones.
#[derive(Debug, Clone, Copy, PartialEq)]
pub enum Command {
    Move(Point),
    Line(Point),
    Cubic(Point, Point, Point),
    Close,
}

/// Parses one icon SVG. `name` is the file stem; every error names the file.
pub fn parse_icon(name: &str, svg: &[u8]) -> Result<Icon> {
    let file = format!("{name}.svg");
    let text = std::str::from_utf8(svg).map_err(|error| format!("{file}: not UTF-8: {error}"))?;
    let document =
        usvg::roxmltree::Document::parse(text).map_err(|error| format!("{file}: {error}"))?;
    for element in document.descendants().filter(|node| node.is_element()) {
        let tag = element.tag_name().name();
        if !ALLOWED_ELEMENTS.contains(&tag) {
            return Err(format!(
                "{file}: unsupported element <{tag}>; an icon may contain only {}",
                ALLOWED_ELEMENTS.join(", ")
            )
            .into());
        }
    }

    let tree =
        Tree::from_data(svg, &Options::default()).map_err(|error| format!("{file}: {error}"))?;
    let size = tree.size();
    if (size.width() - size.height()).abs() > EPSILON {
        return Err(format!(
            "{file}: the view box must be square, found {} x {}",
            size.width(),
            size.height()
        )
        .into());
    }
    let mut paths = Vec::new();
    collect_group(&file, tree.root(), &mut paths)?;
    if paths.is_empty() {
        return Err(format!("{file}: the icon has no visible path").into());
    }
    Ok(Icon {
        name: name.to_string(),
        view_box: size.width(),
        paths,
    })
}

/// Reads the icon files, in the order given, and checks them against `ICON_KEYS`: every key must name an
/// icon, every icon must have a key, and all icons must share one view box size.
pub fn load_icons(files: &[PathBuf]) -> Result<Vec<Icon>> {
    let mut icons = Vec::with_capacity(files.len());
    for file in files {
        let name = file
            .file_stem()
            .and_then(|stem| stem.to_str())
            .ok_or("icon file name is not valid UTF-8")?;
        let svg = fs::read(file)?;
        icons.push(parse_icon(name, &svg)?);
    }
    for (key, name) in ICON_KEYS {
        if !icons.iter().any(|icon| icon.name == name) {
            return Err(format!(
                "key `{key}` names the icon `{name}`, which is not in the design icon folder"
            )
            .into());
        }
    }
    for icon in &icons {
        if !ICON_KEYS.iter().any(|(_, name)| *name == icon.name) {
            return Err(format!("icon `{}` has no key in ICON_KEYS", icon.name).into());
        }
        if !same(icon.view_box, icons[0].view_box) {
            return Err(format!("icon `{}` has a different view box size", icon.name).into());
        }
    }
    Ok(icons)
}

/// Formats a value rounded to three decimals, with no trailing zeros but at least one decimal digit:
/// `2.0`, `1.235`, `-0.5`. A value that rounds to zero is written without a sign.
pub fn format_number(value: f32) -> String {
    let thousandths = (f64::from(value) * 1000.0).round() as i64;
    let sign = if thousandths < 0 { "-" } else { "" };
    let magnitude = thousandths.unsigned_abs();
    let whole = magnitude / 1000;
    let fraction = magnitude % 1000;
    if fraction == 0 {
        format!("{sign}{whole}.0")
    } else {
        let digits = format!("{fraction:03}");
        format!("{sign}{whole}.{}", digits.trim_end_matches('0'))
    }
}

/// Renders the C++17 header `native/windows/Platform/ModuleIconData.h`.
pub fn render_header(icons: &[Icon]) -> String {
    let view_box = icons.first().map_or(0.0, |icon| icon.view_box);
    let mut out = String::from(HEADER_TOP);
    out.push_str(&format!(
        "inline constexpr float kViewBoxSize = {};\n\n",
        cpp_float(view_box)
    ));
    out.push_str(HEADER_TYPES);

    out.push_str("enum class IconId : std::uint8_t {\n");
    for icon in icons {
        out.push_str(&format!("    {},\n", pascal(&icon.name)));
    }
    out.push_str("};\n\n");
    out.push_str(HEADER_STRUCTS);

    for icon in icons {
        let stem = pascal(&icon.name);
        for (index, path) in icon.paths.iter().enumerate() {
            out.push_str(&format!(
                "inline constexpr PathCommand k{stem}Commands{index}[] = {{\n"
            ));
            for command in &path.commands {
                out.push_str(&format!("    {},\n", cpp_command(command)));
            }
            out.push_str("};\n\n");
        }
        out.push_str(&format!("inline constexpr IconPath k{stem}Paths[] = {{\n"));
        for (index, path) in icon.paths.iter().enumerate() {
            out.push_str(&format!(
                "    {{{}, k{stem}Commands{index}, {}}},\n",
                cpp_style(path),
                path.commands.len()
            ));
        }
        out.push_str("};\n\n");
    }

    out.push_str("inline constexpr Icon kIcons[] = {\n");
    for icon in icons {
        let stem = pascal(&icon.name);
        out.push_str(&format!(
            "    {{IconId::{stem}, \"{}\", k{stem}Paths, {}}},\n",
            icon.name,
            icon.paths.len()
        ));
    }
    out.push_str("};\n\n");

    out.push_str("inline constexpr IconKey kIconKeys[] = {\n");
    for (key, name) in ICON_KEYS {
        out.push_str(&format!("    {{\"{key}\", IconId::{}}},\n", pascal(name)));
    }
    out.push_str("};\n");
    out.push_str(HEADER_FOOTER);
    out
}

/// Renders the XAML resource dictionary `native/windows/VitalisSettings/ModuleIcons.xaml`.
///
/// An icon with only strokes gets one geometry (`Icon.<Name>`) and `Icon.<Name>.StrokeWidth`; an icon with only
/// fills gets one geometry (`Icon.<Name>`); an icon with both gets `Icon.<Name>.Stroke` and `Icon.<Name>.Fill`.
/// Errors when the strokes of one icon differ in width, cap, join or miter limit, or its fills in fill rule,
/// because XAML takes those from the Path and the geometry, not per figure.
pub fn render_xaml(icons: &[Icon]) -> Result<String> {
    let view_box = icons.first().map_or(0.0, |icon| icon.view_box);
    let mut out = String::from(XAML_TOP);
    out.push_str(&format!(
        "    <!-- View box edge, in geometry units. -->\n    <x:Double x:Key=\"Icon.ViewBox\">{}</x:Double>\n\n",
        format_number(view_box)
    ));
    for icon in icons {
        let strokes: Vec<&IconPath> = icon
            .paths
            .iter()
            .filter(|path| path.paint == Paint::Stroke)
            .collect();
        let fills: Vec<&IconPath> = icon
            .paths
            .iter()
            .filter(|path| path.paint == Paint::Fill)
            .collect();
        check_uniform(&icon.name, &strokes, &fills)?;
        let stem = pascal(&icon.name);

        match (strokes.first(), fills.is_empty()) {
            (Some(first), false) => {
                out.push_str(&indent(&format!(
                    "<!-- {stem}, stroke part: use Stroke with StrokeThickness from Icon.{stem}.StrokeWidth. {} -->\n",
                    stroke_style_text(first)
                )));
                out.push_str(&indent(&geometry_xml(
                    &format!("Icon.{stem}.Stroke"),
                    &strokes,
                )));
                out.push_str(&indent(&format!(
                    "<x:Double x:Key=\"Icon.{stem}.StrokeWidth\">{}</x:Double>\n\n",
                    format_number(first.stroke_width)
                )));
                out.push_str(&indent(&format!(
                    "<!-- {stem}, fill part: use Fill, no StrokeThickness. -->\n"
                )));
                out.push_str(&indent(&geometry_xml(&format!("Icon.{stem}.Fill"), &fills)));
            }
            (Some(first), true) => {
                out.push_str(&indent(&format!(
                    "<!-- {stem}: stroke. Use Stroke with StrokeThickness from Icon.{stem}.StrokeWidth. {} -->\n",
                    stroke_style_text(first)
                )));
                out.push_str(&indent(&geometry_xml(&format!("Icon.{stem}"), &strokes)));
                out.push_str(&indent(&format!(
                    "<x:Double x:Key=\"Icon.{stem}.StrokeWidth\">{}</x:Double>\n\n",
                    format_number(first.stroke_width)
                )));
            }
            (None, _) => {
                out.push_str(&indent(&format!(
                    "<!-- {stem}: fill. Use Fill, no StrokeThickness. -->\n"
                )));
                out.push_str(&indent(&geometry_xml(&format!("Icon.{stem}"), &fills)));
            }
        }
    }
    out.push_str("</ResourceDictionary>\n");
    Ok(out)
}

/// Walks a group and its children. A group that changes how its paths are drawn is rejected.
fn collect_group(file: &str, group: &Group, paths: &mut Vec<IconPath>) -> Result<()> {
    if group.clip_path().is_some() {
        return Err(unsupported(file, "clip-path"));
    }
    if group.mask().is_some() {
        return Err(unsupported(file, "mask"));
    }
    if !group.filters().is_empty() {
        return Err(unsupported(file, "filter"));
    }
    if !same(group.opacity().get(), 1.0) {
        return Err(unsupported(file, "group opacity"));
    }
    for node in group.children() {
        match node {
            Node::Group(child) => collect_group(file, child, paths)?,
            Node::Path(path) => collect_path(file, path, paths)?,
            Node::Image(_) => return Err(unsupported(file, "element <image>")),
            Node::Text(_) => return Err(unsupported(file, "element <text>")),
        }
    }
    Ok(())
}

/// Adds the fill and the stroke of one path. Both use the path's absolute transform.
fn collect_path(file: &str, path: &usvg::Path, paths: &mut Vec<IconPath>) -> Result<()> {
    if !path.is_visible() {
        return Ok(());
    }
    let transform = path.abs_transform();
    let scale = uniform_scale(file, transform)?;
    let commands = commands_of(path.data(), transform);
    if commands.is_empty() {
        return Ok(());
    }
    if let Some(fill) = path.fill() {
        check_paint(file, fill.paint(), fill.opacity().get(), "fill")?;
        paths.push(IconPath {
            paint: Paint::Fill,
            stroke_width: 0.0,
            cap: Cap::Butt,
            join: Join::Miter,
            miter_limit: DEFAULT_MITER_LIMIT,
            fill_rule: match fill.rule() {
                usvg::FillRule::NonZero => Rule::NonZero,
                usvg::FillRule::EvenOdd => Rule::EvenOdd,
            },
            commands: commands.clone(),
        });
    }
    if let Some(stroke) = path.stroke() {
        check_paint(file, stroke.paint(), stroke.opacity().get(), "stroke")?;
        if stroke.dasharray().is_some() {
            return Err(unsupported(file, "stroke-dasharray"));
        }
        let cap = match stroke.linecap() {
            usvg::LineCap::Butt => Cap::Butt,
            usvg::LineCap::Round => Cap::Round,
            usvg::LineCap::Square => Cap::Square,
        };
        let join = match stroke.linejoin() {
            usvg::LineJoin::Miter => Join::Miter,
            usvg::LineJoin::Round => Join::Round,
            usvg::LineJoin::Bevel => Join::Bevel,
            usvg::LineJoin::MiterClip => {
                return Err(unsupported(file, "stroke-linejoin miter-clip"))
            }
        };
        paths.push(IconPath {
            paint: Paint::Stroke,
            stroke_width: round3(stroke.width().get() * scale),
            cap,
            join,
            miter_limit: round3(stroke.miterlimit().get()),
            fill_rule: Rule::NonZero,
            commands,
        });
    }
    Ok(())
}

fn check_paint(file: &str, paint: &usvg::Paint, opacity: f32, role: &str) -> Result<()> {
    if !matches!(paint, usvg::Paint::Color(_)) {
        return Err(unsupported(
            file,
            &format!("{role} paint (gradients and patterns)"),
        ));
    }
    if !same(opacity, 1.0) {
        return Err(unsupported(file, &format!("{role} opacity")));
    }
    Ok(())
}

/// Returns the scale of a rotation with uniform scale, the only transforms under which a stroke stays
/// uniform. Skew and non-uniform scale are rejected.
fn uniform_scale(file: &str, transform: Transform) -> Result<f32> {
    if (transform.sx - transform.sy).abs() > EPSILON
        || (transform.kx + transform.ky).abs() > EPSILON
    {
        return Err(unsupported(file, "transform (skew or non-uniform scale)"));
    }
    Ok(transform.sx.hypot(transform.ky))
}

/// Converts path data to absolute commands in view box units. The transform is applied first, then each
/// value is rounded; quadratic segments become cubic ones, which is exact for any affine transform.
pub(crate) fn commands_of(data: &tiny_skia_path::Path, transform: Transform) -> Vec<Command> {
    let map = |point: SkPoint| {
        let mut mapped = [point];
        transform.map_points(&mut mapped);
        round_point(Point {
            x: mapped[0].x,
            y: mapped[0].y,
        })
    };
    let mut commands = Vec::new();
    let mut current = Point { x: 0.0, y: 0.0 };
    let mut start = current;
    for segment in data.segments() {
        match segment {
            PathSegment::MoveTo(point) => {
                let point = map(point);
                commands.push(Command::Move(point));
                current = point;
                start = point;
            }
            PathSegment::LineTo(point) => {
                let point = map(point);
                commands.push(Command::Line(point));
                current = point;
            }
            PathSegment::QuadTo(control, end) => {
                let control = map(control);
                let end = map(end);
                let c1 = Point {
                    x: current.x + 2.0 / 3.0 * (control.x - current.x),
                    y: current.y + 2.0 / 3.0 * (control.y - current.y),
                };
                let c2 = Point {
                    x: end.x + 2.0 / 3.0 * (control.x - end.x),
                    y: end.y + 2.0 / 3.0 * (control.y - end.y),
                };
                commands.push(Command::Cubic(round_point(c1), round_point(c2), end));
                current = end;
            }
            PathSegment::CubicTo(c1, c2, end) => {
                let end = map(end);
                commands.push(Command::Cubic(map(c1), map(c2), end));
                current = end;
            }
            PathSegment::Close => {
                commands.push(Command::Close);
                current = start;
            }
        }
    }
    commands
}

/// Checks the strokes of one icon share width, cap, join and miter limit, and its fills share a fill rule.
fn check_uniform(name: &str, strokes: &[&IconPath], fills: &[&IconPath]) -> Result<()> {
    if let Some(first) = strokes.first() {
        for path in strokes {
            if !same(path.stroke_width, first.stroke_width)
                || path.cap != first.cap
                || path.join != first.join
                || !same(path.miter_limit, first.miter_limit)
            {
                return Err(format!(
                    "icon {name}: its stroke paths differ in width, cap, join or miter limit; the XAML dictionary keeps one stroke style per icon"
                )
                .into());
            }
        }
    }
    if let Some(first) = fills.first() {
        for path in fills {
            if path.fill_rule != first.fill_rule {
                return Err(format!(
                    "icon {name}: its fill paths differ in fill rule; the XAML dictionary keeps one fill rule per icon"
                )
                .into());
            }
        }
    }
    Ok(())
}

/// One XAML figure: a start point, its segments and whether it is closed.
struct Figure {
    start: Point,
    closed: bool,
    segments: Vec<Segment>,
}

enum Segment {
    Line(Point),
    Cubic(Point, Point, Point),
}

/// Groups commands into the figures XAML expects. A move starts a figure. After a close, a drawing command
/// continues at the subpath start. Figures without segments are dropped.
fn figures(commands: &[Command]) -> Vec<Figure> {
    let mut figures = Vec::new();
    let mut open: Option<Figure> = None;
    let mut cursor = Point { x: 0.0, y: 0.0 };
    let mut start = cursor;
    for command in commands {
        match *command {
            Command::Move(point) => {
                finish(&mut figures, open.take());
                open = Some(Figure {
                    start: point,
                    closed: false,
                    segments: Vec::new(),
                });
                cursor = point;
                start = point;
            }
            Command::Line(point) => {
                open_figure(&mut open, cursor)
                    .segments
                    .push(Segment::Line(point));
                cursor = point;
            }
            Command::Cubic(c1, c2, end) => {
                open_figure(&mut open, cursor)
                    .segments
                    .push(Segment::Cubic(c1, c2, end));
                cursor = end;
            }
            Command::Close => {
                if let Some(mut figure) = open.take() {
                    figure.closed = true;
                    finish(&mut figures, Some(figure));
                }
                cursor = start;
            }
        }
    }
    finish(&mut figures, open.take());
    figures
}

fn open_figure(open: &mut Option<Figure>, cursor: Point) -> &mut Figure {
    open.get_or_insert_with(|| Figure {
        start: cursor,
        closed: false,
        segments: Vec::new(),
    })
}

fn finish(figures: &mut Vec<Figure>, figure: Option<Figure>) {
    if let Some(figure) = figure {
        if !figure.segments.is_empty() {
            figures.push(figure);
        }
    }
}

/// Writes one `PathGeometry` resource with the figures of the given paths, in order.
fn geometry_xml(key: &str, paths: &[&IconPath]) -> String {
    let filled = paths.first().is_some_and(|path| path.paint == Paint::Fill);
    let fill_rule = match paths.first().map(|path| path.fill_rule) {
        Some(Rule::EvenOdd) if filled => " FillRule=\"EvenOdd\"",
        Some(Rule::NonZero) if filled => " FillRule=\"Nonzero\"",
        _ => "",
    };
    let mut out = format!("<PathGeometry x:Key=\"{key}\"{fill_rule}>\n");
    for path in paths {
        for figure in figures(&path.commands) {
            out.push_str(&format!(
                "  <PathFigure StartPoint=\"{}\" IsClosed=\"{}\" IsFilled=\"{}\">\n",
                point_text(figure.start),
                xaml_bool(figure.closed),
                xaml_bool(filled)
            ));
            for segment in &figure.segments {
                match segment {
                    Segment::Line(point) => {
                        out.push_str(&format!(
                            "    <LineSegment Point=\"{}\"/>\n",
                            point_text(*point)
                        ));
                    }
                    Segment::Cubic(c1, c2, end) => out.push_str(&format!(
                        "    <BezierSegment Point1=\"{}\" Point2=\"{}\" Point3=\"{}\"/>\n",
                        point_text(*c1),
                        point_text(*c2),
                        point_text(*end)
                    )),
                }
            }
            out.push_str("  </PathFigure>\n");
        }
    }
    out.push_str("</PathGeometry>\n\n");
    out
}

/// The cap, join and miter limit of a stroke, for the comment above its geometry.
fn stroke_style_text(path: &IconPath) -> String {
    format!(
        "Caps {:?}, joins {:?}, miter limit {}.",
        path.cap,
        path.join,
        format_number(path.miter_limit)
    )
}

fn cpp_style(path: &IconPath) -> String {
    format!(
        "{{PaintKind::{:?}, {}, LineCap::{:?}, LineJoin::{:?}, {}, FillRule::{:?}}}",
        path.paint,
        cpp_float(path.stroke_width),
        path.cap,
        path.join,
        cpp_float(path.miter_limit),
        path.fill_rule
    )
}

fn cpp_command(command: &Command) -> String {
    match command {
        Command::Move(point) => format!(
            "{{PathVerb::Move, {}, {}, 0.0f, 0.0f, 0.0f, 0.0f}}",
            cpp_float(point.x),
            cpp_float(point.y)
        ),
        Command::Line(point) => format!(
            "{{PathVerb::Line, {}, {}, 0.0f, 0.0f, 0.0f, 0.0f}}",
            cpp_float(point.x),
            cpp_float(point.y)
        ),
        Command::Cubic(c1, c2, end) => format!(
            "{{PathVerb::Cubic, {}, {}, {}, {}, {}, {}}}",
            cpp_float(c1.x),
            cpp_float(c1.y),
            cpp_float(c2.x),
            cpp_float(c2.y),
            cpp_float(end.x),
            cpp_float(end.y)
        ),
        Command::Close => "{PathVerb::Close, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f}".to_string(),
    }
}

/// A C++ float literal: the formatted number with the `f` suffix.
fn cpp_float(value: f32) -> String {
    format!("{}f", format_number(value))
}

fn point_text(point: Point) -> String {
    format!("{},{}", format_number(point.x), format_number(point.y))
}

fn xaml_bool(value: bool) -> &'static str {
    if value {
        "True"
    } else {
        "False"
    }
}

/// Upper-camel identifier from a file stem: `memory` becomes `Memory`.
fn pascal(name: &str) -> String {
    let mut chars = name.chars();
    match chars.next() {
        Some(first) => first.to_uppercase().collect::<String>() + chars.as_str(),
        None => String::new(),
    }
}

/// Indents every line by four spaces, for nesting inside the dictionary.
fn indent(text: &str) -> String {
    text.lines()
        .map(|line| {
            if line.is_empty() {
                "\n".to_string()
            } else {
                format!("    {line}\n")
            }
        })
        .collect()
}

fn unsupported(file: &str, feature: &str) -> Box<dyn std::error::Error> {
    format!("{file}: unsupported {feature}").into()
}

/// Rounds to three decimals through integer thousandths, which keeps the value exact and never yields -0.
fn round3(value: f32) -> f32 {
    let thousandths = (f64::from(value) * 1000.0).round() as i64;
    thousandths as f32 / 1000.0
}

fn round_point(point: Point) -> Point {
    Point {
        x: round3(point.x),
        y: round3(point.y),
    }
}

fn same(a: f32, b: f32) -> bool {
    (a - b).abs() <= EPSILON
}

/// Fixed text of the generated header, split at the points where the icon tables are written.
const HEADER_TOP: &str = r##"#pragma once

// GENERATED by tools/gen-assets from design/vitalis-design-system/assets/Icons/*.svg (weather and battery are not used and are not emitted).
// Do not edit by hand: change the SVG, the key table ICON_KEYS in tools/gen-assets/src/icon_paths.rs or the generator, then run gen-assets.
//
// Geometry is in view box units (kViewBoxSize). Stroke widths use the same units, so an icon drawn at S px is scaled by
// S / kViewBoxSize. No colour is stored: the shell paints each path with its own ink. Plain C++17, no Win32 types.

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace vitalis::icons {

"##;

const HEADER_TYPES: &str = r##"enum class PathVerb : std::uint8_t { Move, Line, Cubic, Close };
enum class PaintKind : std::uint8_t { Stroke, Fill };
enum class LineCap : std::uint8_t { Butt, Round, Square };
enum class LineJoin : std::uint8_t { Miter, Round, Bevel };
enum class FillRule : std::uint8_t { NonZero, EvenOdd };

// One step of a path. Move and Line use (x1, y1). Cubic uses all three points. Close uses none (zeros).
struct PathCommand {
    PathVerb verb;
    float x1;
    float y1;
    float x2;
    float y2;
    float x3;
    float y3;
};

// How one path is painted. strokeWidth is 0 for fills. Widths are in view box units.
struct PathStyle {
    PaintKind paint;
    float strokeWidth;
    LineCap cap;
    LineJoin join;
    float miterLimit;
    FillRule fillRule;
};

// One painted path: its style and its commands.
struct IconPath {
    PathStyle style;
    const PathCommand* commands;
    std::size_t commandCount;
};

"##;

const HEADER_STRUCTS: &str = r##"// One icon: its id, the design file stem it came from, and its paths.
struct Icon {
    IconId id;
    std::string_view name;
    const IconPath* paths;
    std::size_t pathCount;
};

// A lookup key: a module code or GPU field key, and the icon it draws.
struct IconKey {
    std::string_view key;
    IconId id;
};

"##;

const HEADER_FOOTER: &str = r##"
// Returns the icon with this id.
constexpr const Icon& IconById(IconId id) noexcept
{
    return kIcons[static_cast<std::size_t>(id)];
}

// Returns the icon for a module or GPU field key, or nullptr when no icon has that key.
constexpr const Icon* FindIconByKey(std::string_view key) noexcept
{
    for (const IconKey& entry : kIconKeys) {
        if (entry.key == key) {
            return &IconById(entry.id);
        }
    }
    return nullptr;
}

}  // namespace vitalis::icons
"##;

const XAML_TOP: &str = r##"<?xml version="1.0" encoding="utf-8"?>
<!--
  GENERATED by tools/gen-assets from the icon SVGs in design/vitalis-design-system/assets/Icons (weather and battery are not used).
  Do not edit by hand: change the SVG or the generator, then run gen-assets.

  How a page draws an icon. The Path takes its colour from the theme:
    <Path Data="{StaticResource Icon.Network}" Stroke="{ThemeResource TextFillColorPrimaryBrush}"
          StrokeThickness="{StaticResource Icon.Network.StrokeWidth}"
          Width="20" Height="20" Stretch="Uniform"/>
  A fill-only icon (Icon.Power) takes Fill instead and has no StrokeThickness.
  An icon with both kinds has two geometries, one Path for each: Icon.Cpu.Stroke with StrokeThickness, and
  Icon.Cpu.Fill with Fill.

  Scale. The geometry is in view box units (Icon.ViewBox, 16). Stretch="Uniform" scales it to the Width and Height of
  the Path, and the stroke scales with it, so a stroke of 1 unit is 1 px at 16 and 1.25 px at 20. Check this on
  Windows the first time an icon appears in a page.

  This dictionary is merged in App.xaml (Application.Resources.MergedDictionaries), so every page reads its Icon.*
  keys.
-->
<ResourceDictionary xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation"
                    xmlns:x="http://schemas.microsoft.com/winfx/2006/xaml">

"##;

#[cfg(test)]
mod tests {
    use super::*;
    use std::path::Path;

    const SVG_OPEN: &str =
        r#"<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16">"#;

    fn svg(body: &str) -> String {
        format!("{SVG_OPEN}{body}</svg>")
    }

    fn parse(body: &str) -> Icon {
        parse_icon("test", svg(body).as_bytes()).expect("the inline SVG parses")
    }

    fn point(x: f32, y: f32) -> Point {
        Point { x, y }
    }

    fn design_icon_dir() -> PathBuf {
        Path::new(env!("CARGO_MANIFEST_DIR"))
            .join("../../design/vitalis-design-system/assets/Icons")
    }

    #[test]
    fn parser_extracts_one_path_per_stroke_and_fill() {
        let icon = parse(
            r#"<path d="M1 1 L15 1" fill="none" stroke="black"/><rect x="2" y="2" width="3" height="3" fill="black"/>"#,
        );

        assert_eq!(icon.paths.len(), 2);
        let stroke = &icon.paths[0];
        assert_eq!(stroke.paint, Paint::Stroke);
        assert_eq!(stroke.stroke_width, 1.0);
        assert_eq!(stroke.cap, Cap::Butt);
        assert_eq!(stroke.join, Join::Miter);
        assert_eq!(
            stroke.commands,
            vec![
                Command::Move(point(1.0, 1.0)),
                Command::Line(point(15.0, 1.0))
            ]
        );
        let fill = &icon.paths[1];
        assert_eq!(fill.paint, Paint::Fill);
        assert_eq!(fill.stroke_width, 0.0);
        assert_eq!(fill.fill_rule, Rule::NonZero);
        assert_eq!(fill.commands.first(), Some(&Command::Move(point(2.0, 2.0))));
        assert_eq!(fill.commands.last(), Some(&Command::Close));
    }

    #[test]
    fn parser_applies_group_and_path_transforms() {
        let icon = parse(
            r#"<g transform="translate(2 3)"><path d="M0 0 L1 0" fill="none" stroke="black" transform="scale(2)"/></g>"#,
        );

        let stroke = &icon.paths[0];
        assert_eq!(
            stroke.commands,
            vec![
                Command::Move(point(2.0, 3.0)),
                Command::Line(point(4.0, 3.0))
            ]
        );
        // A uniform scale of 2 doubles the stroke width.
        assert_eq!(stroke.stroke_width, 2.0);
    }

    #[test]
    fn coordinates_round_to_three_decimals() {
        let icon = parse(r#"<path d="M1.23456 2 L3 4.0004" fill="none" stroke="black"/>"#);

        assert_eq!(
            icon.paths[0].commands,
            vec![
                Command::Move(point(1.235, 2.0)),
                Command::Line(point(3.0, 4.0))
            ]
        );
        assert_eq!(format_number(1.235), "1.235");
        assert_eq!(format_number(2.0), "2.0");
        assert_eq!(format_number(-1.5), "-1.5");
        assert_eq!(format_number(0.25), "0.25");
        // A value that rounds to zero is written without a minus sign.
        assert_eq!(format_number(-0.0004), "0.0");
    }

    #[test]
    fn quadratic_curves_become_cubic_curves() {
        let icon = parse(r#"<path d="M0 0 Q8 16 16 0" fill="none" stroke="black"/>"#);

        assert_eq!(
            icon.paths[0].commands,
            vec![
                Command::Move(point(0.0, 0.0)),
                Command::Cubic(
                    point(5.333, 10.667),
                    point(10.667, 10.667),
                    point(16.0, 0.0)
                ),
            ]
        );
    }

    #[test]
    fn unsupported_text_is_rejected_and_the_error_names_the_file() {
        let error = parse_icon("label", svg(r#"<text x="1" y="5">DN</text>"#).as_bytes())
            .expect_err("text is not an icon element");

        let message = error.to_string();
        assert!(message.contains("label.svg"), "{message}");
        assert!(message.contains("<text>"), "{message}");
    }

    #[test]
    fn unsupported_image_is_rejected_and_the_error_names_the_file() {
        let error = parse_icon(
            "photo",
            svg(r#"<image href="x.png" width="4" height="4"/>"#).as_bytes(),
        )
        .expect_err("image is not an icon element");

        let message = error.to_string();
        assert!(message.contains("photo.svg"), "{message}");
        assert!(message.contains("<image>"), "{message}");
    }

    #[test]
    fn non_uniform_scale_is_rejected_because_it_would_distort_the_stroke() {
        let error = parse_icon(
            "stretch",
            svg(r#"<path d="M0 0 L1 1" fill="none" stroke="black" transform="scale(2 1)"/>"#)
                .as_bytes(),
        )
        .expect_err("a non-uniform transform is not supported");

        let message = error.to_string();
        assert!(message.contains("stretch.svg"), "{message}");
        assert!(message.contains("transform"), "{message}");
    }

    #[test]
    fn key_table_matches_the_design_icons_without_weather_and_battery() {
        let paths = crate::icon_svgs(&Path::new(env!("CARGO_MANIFEST_DIR")).join("../.."))
            .expect("the design icon folder is readable");
        let icons = load_icons(&paths).expect("every design icon parses");

        // Nine icons have a key; weather and battery are excluded, and their SVGs stay in the design package.
        assert_eq!(icons.len(), 9);
        assert!(icons.iter().all(|icon| icon.name != "weather"));
        assert!(icons.iter().all(|icon| icon.name != "battery"));
        for (key, file) in ICON_KEYS {
            assert!(
                icons.iter().any(|icon| icon.name == file),
                "key {key} names {file}, which is not a design icon"
            );
        }
        assert!(design_icon_dir().join("weather.svg").exists());
        assert!(design_icon_dir().join("battery.svg").exists());
    }

    #[test]
    fn header_has_no_win32_include_and_names_the_namespace() {
        let icons = load_icons(
            &crate::icon_svgs(&Path::new(env!("CARGO_MANIFEST_DIR")).join("../..")).unwrap(),
        )
        .unwrap();
        let header = render_header(&icons);

        assert!(header.contains("namespace vitalis::icons {"));
        assert!(header.contains("inline constexpr float kViewBoxSize = 16.0f;"));
        assert!(!header.to_lowercase().contains("windows.h"));
        assert!(!header.to_lowercase().contains("#include <win"));
    }

    #[test]
    fn xaml_names_mixed_icons_with_separate_stroke_and_fill_geometries() {
        let icons = load_icons(
            &crate::icon_svgs(&Path::new(env!("CARGO_MANIFEST_DIR")).join("../..")).unwrap(),
        )
        .unwrap();
        let xaml = render_xaml(&icons).expect("the design icons form valid XAML groups");

        assert!(
            xaml.contains(r#"x:Key="Icon.Cpu.Stroke""#),
            "mixed icon has a stroke geometry"
        );
        assert!(
            xaml.contains(r#"x:Key="Icon.Cpu.Fill""#),
            "mixed icon has a fill geometry"
        );
        assert!(
            xaml.contains(r#"x:Key="Icon.Power""#),
            "fill-only icon keeps the plain key"
        );
        assert!(!xaml.contains("Icon.Power.Fill"));
        assert!(xaml.contains(r#"x:Key="Icon.Cpu.StrokeWidth""#));
        assert!(!xaml.contains(r#"x:Key="Icon.Weather"#));
        assert!(!xaml.contains(r#"x:Key="Icon.Battery"#));
    }

    #[test]
    fn xaml_rejects_an_icon_whose_strokes_disagree() {
        let icon = parse_icon(
            "uneven",
            svg(
                r#"<path d="M1 1 L2 2" fill="none" stroke="black"/><path d="M3 3 L4 4" fill="none" stroke="black" stroke-width="2"/>"#,
            )
            .as_bytes(),
        )
        .unwrap();

        let error = render_xaml(&[icon]).expect_err("one stroke width per icon");
        assert!(error.to_string().contains("uneven"), "{error}");
    }

    /// The error message of an inline icon that must be rejected.
    fn rejection_of(name: &str, body: &str) -> String {
        match parse_icon(name, svg(body).as_bytes()) {
            Ok(_) => panic!("{name}: the icon must be rejected"),
            Err(error) => error.to_string(),
        }
    }

    #[test]
    fn xaml_of_a_stroke_only_icon_has_one_stroke_geometry_and_its_width() {
        let icon = parse(r#"<path d="M1 1 L15 1" fill="none" stroke="black" stroke-width="2"/>"#);

        let xaml = render_xaml(&[icon]).expect("a stroke-only icon is valid");

        assert!(
            xaml.contains(r#"<PathGeometry x:Key="Icon.Test">"#),
            "{xaml}"
        );
        assert!(
            xaml.contains(r#"<x:Double x:Key="Icon.Test.StrokeWidth">2.0</x:Double>"#),
            "{xaml}"
        );
        assert!(!xaml.contains("Icon.Test.Fill"), "{xaml}");
    }

    #[test]
    fn xaml_rejects_an_icon_whose_fills_differ_in_fill_rule() {
        let icon = parse_icon(
            "mixed",
            svg(r#"<path d="M1 1 L5 1 L5 5 Z" fill="black" fill-rule="evenodd"/><path d="M8 8 L12 8 L12 12 Z" fill="black"/>"#)
                .as_bytes(),
        )
        .unwrap();

        let error = render_xaml(&[icon]).expect_err("one fill rule per icon");
        assert!(error.to_string().contains("fill rule"), "{error}");
    }

    #[test]
    fn unsupported_clip_path_is_rejected() {
        // A nested svg with a width and a height is clipped to its viewport, which the outline cannot express.
        let message = rejection_of(
            "clipped",
            r#"<svg width="8" height="8"><path d="M1 1 L7 1" fill="none" stroke="black"/></svg>"#,
        );

        assert!(message.contains("clipped.svg"), "{message}");
        assert!(message.contains("clip-path"), "{message}");
    }

    #[test]
    fn unsupported_filter_is_rejected() {
        let message = rejection_of(
            "glow",
            r#"<g filter="blur(2)"><rect x="1" y="1" width="4" height="4" fill="black"/></g>"#,
        );

        assert!(message.contains("glow.svg"), "{message}");
        assert!(message.contains("filter"), "{message}");
    }

    #[test]
    fn unsupported_group_opacity_is_rejected() {
        let message = rejection_of(
            "faded",
            r#"<g opacity="0.5"><path d="M1 1 L15 1" fill="none" stroke="black"/></g>"#,
        );

        assert!(message.contains("group opacity"), "{message}");
    }

    #[test]
    fn unsupported_fill_opacity_is_rejected() {
        let message = rejection_of(
            "tinted",
            r#"<path d="M1 1 L5 1 L5 5 Z" fill="black" fill-opacity="0.5"/>"#,
        );

        assert!(message.contains("fill opacity"), "{message}");
    }

    #[test]
    fn unsupported_stroke_opacity_is_rejected() {
        let message = rejection_of(
            "tinted",
            r#"<path d="M1 1 L15 1" fill="none" stroke="black" stroke-opacity="0.5"/>"#,
        );

        assert!(message.contains("stroke opacity"), "{message}");
    }

    #[test]
    fn dashed_strokes_are_rejected() {
        let message = rejection_of(
            "dashed",
            r#"<path d="M1 8 L15 8" fill="none" stroke="black" stroke-dasharray="2 1"/>"#,
        );

        assert!(message.contains("stroke-dasharray"), "{message}");
    }

    #[test]
    fn miter_clip_joins_are_rejected() {
        let message = rejection_of(
            "clipjoin",
            r#"<path d="M1 1 L15 1 L15 15" fill="none" stroke="black" stroke-linejoin="miter-clip"/>"#,
        );

        assert!(message.contains("miter-clip"), "{message}");
    }

    #[test]
    fn skewed_shapes_are_rejected_because_they_would_shear_the_stroke() {
        let message = rejection_of(
            "shear",
            r#"<path d="M0 0 L1 1" fill="none" stroke="black" transform="skewX(30)"/>"#,
        );

        assert!(message.contains("skew"), "{message}");
    }

    #[test]
    fn mask_and_gradient_elements_are_rejected_by_the_element_list() {
        // A mask or a gradient paint needs its defining element, and the element list refuses that element first.
        for tag in ["mask", "linearGradient"] {
            let message = rejection_of("paint", &format!(r#"<{tag} id="x"/>"#));

            assert!(message.contains(&format!("<{tag}>")), "{message}");
        }
    }

    #[test]
    fn rendering_is_deterministic() {
        let icons = load_icons(
            &crate::icon_svgs(&Path::new(env!("CARGO_MANIFEST_DIR")).join("../..")).unwrap(),
        )
        .unwrap();

        assert_eq!(render_header(&icons), render_header(&icons));
        assert_eq!(render_xaml(&icons).unwrap(), render_xaml(&icons).unwrap());
    }
}
