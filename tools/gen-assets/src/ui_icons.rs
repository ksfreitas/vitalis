//! UI icons of the settings window, read from `data/ui-icons.json` (copied from the owner's design package, the
//! SVG sprite of `components/WindowsSettings/preview.html`) and converted to fill-only geometry.
//!
//! Each icon becomes one NonZero geometry in view box units. Strokes are outlined with the tiny-skia stroker. A
//! `background` fill is a knockout: it cuts the strokes painted before it along its rectangle, and the cut is checked
//! (the knockout must cover the whole stroke band across the cut). The outline of an open stroke is positive, and of a
//! closed stroke the outer contour is positive and the inner contour negative, so NonZero keeps the holes of rings and
//! merges overlapping strokes.
//!
//! Outputs: `native/windows/Platform/UiIconData.h` (C++17 table) and `native/windows/VitalisSettings/UiIcons.xaml`
//! (PathGeometry resources, in the element form of ModuleIcons.xaml).

use serde::Deserialize;

use resvg::usvg::tiny_skia_path::{
    LineCap, LineJoin, Path as SkPath, PathBuilder, PathSegment, Point as SkPoint, Stroke,
    Transform,
};
use resvg::usvg::{self, Group, Node, Options, Tree};

use crate::icon_paths::{commands_of, format_number, Command, Point};
use crate::Result;

/// Icon names in the order of the file and of the outputs. The file must list exactly these.
pub const ICON_NAMES: [&str; 17] = [
    "nav.general",
    "nav.indicators",
    "nav.disks",
    "nav.optional",
    "nav.about",
    "ui.drag",
    "ui.chevron",
    "ui.plus",
    "ui.pin",
    "ui.refresh",
    "ui.license",
    "ui.ping",
    "ui.frames",
    "ui.pixel",
    "ui.display",
    "ui.position",
    "ui.list",
];

/// Samples per cubic segment when a contour is flattened for its area.
const CURVE_SAMPLES: usize = 16;
/// Tolerance, in view box units, for a stroke band that lies on the edge of a knockout.
const CUT_EPSILON: f32 = 1e-4;
/// Tolerance for comparing view box sizes.
const EPSILON: f32 = 1e-4;
/// The SVG default miter limit, used when a stroke does not give one.
const DEFAULT_MITER_LIMIT: f32 = 4.0;
/// Contours with an area below this are degenerate and are dropped.
const DEGENERATE_AREA: f64 = 1e-9;
/// Resolution scale given to the stroker, in device pixels per view box unit. The stroker flattens curves to this
/// tolerance: 1.0 leaves visible flattening of the arcs when the outline is rendered at 4 px per unit (the 64 px
/// comparison), so the outlines are built for that density.
const STROKE_RESOLUTION_SCALE: f32 = 4.0;

/// One icon: its name, its source note and its fill-only geometry in view box units.
#[derive(Debug)]
pub struct UiIcon {
    pub name: String,
    pub source: String,
    pub view_box: f32,
    /// One NonZero geometry: every contour starts with a move and ends with a close.
    pub commands: Vec<Command>,
}

/// The whole generated input: the provenance note and the icons in file order.
#[derive(Debug)]
pub struct UiIconsFile {
    pub provenance: String,
    pub icons: Vec<UiIcon>,
}

/// The JSON shape of `ui-icons.json`. Unknown fields are errors.
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct FileRoot {
    provenance: String,
    icons: Vec<FileIcon>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct FileIcon {
    name: String,
    source: String,
    view_box: f32,
    shapes: Vec<FileShape>,
}

/// One shape as written in the file. The kind decides which geometry fields are allowed (checked in `geometry_of`).
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct FileShape {
    kind: String,
    fill: Option<String>,
    stroke: Option<String>,
    stroke_width: Option<f32>,
    linecap: Option<String>,
    linejoin: Option<String>,
    miterlimit: Option<f32>,
    fill_rule: Option<String>,
    d: Option<String>,
    cx: Option<f32>,
    cy: Option<f32>,
    r: Option<f32>,
    x: Option<f32>,
    y: Option<f32>,
    width: Option<f32>,
    height: Option<f32>,
    x1: Option<f32>,
    y1: Option<f32>,
    x2: Option<f32>,
    y2: Option<f32>,
}

/// One validated icon as written in the file, before outlining.
#[derive(Debug)]
struct IconSpec {
    name: String,
    source: String,
    view_box: f32,
    shapes: Vec<Shape>,
}

/// One validated shape. A shape paints its fill, then its stroke, as an SVG element does.
#[derive(Debug)]
struct Shape {
    geometry: Geometry,
    fill: Fill,
    stroke: Option<StrokeStyle>,
}

#[derive(Debug, Clone, PartialEq)]
enum Geometry {
    Path {
        d: String,
    },
    Circle {
        cx: f32,
        cy: f32,
        r: f32,
    },
    Rect {
        x: f32,
        y: f32,
        width: f32,
        height: f32,
    },
    Line {
        x1: f32,
        y1: f32,
        x2: f32,
        y2: f32,
    },
}

/// How a shape fills. `Background` is a knockout: it paints the background colour and cuts the strokes painted
/// before it.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Fill {
    None,
    Ink,
    Background,
}

#[derive(Debug, Clone, Copy, PartialEq)]
struct StrokeStyle {
    width: f32,
    cap: LineCap,
    join: LineJoin,
    miter_limit: f32,
}

/// An axis-aligned box in view box units, used for knockouts and for bounds.
#[derive(Debug, Clone, Copy, PartialEq)]
struct Area {
    x0: f32,
    y0: f32,
    x1: f32,
    y1: f32,
}

impl Area {
    /// Closed comparison: boxes that only touch count as overlapping.
    fn overlaps(&self, other: &Area) -> bool {
        self.x0 <= other.x1 && other.x0 <= self.x1 && self.y0 <= other.y1 && other.y0 <= self.y1
    }
}

/// One piece of a stroke before outlining: an open or closed sub path.
struct Piece {
    path: SkPath,
    closed: bool,
}

fn same(a: f32, b: f32) -> bool {
    (a - b).abs() <= EPSILON
}

/// Parses `ui-icons.json`, validates it and outlines every icon.
pub fn load_icons(json: &str) -> Result<UiIconsFile> {
    let (provenance, specs) = parse_file(json)?;
    let mut icons = Vec::with_capacity(specs.len());
    for spec in &specs {
        icons.push(UiIcon {
            name: spec.name.clone(),
            source: spec.source.clone(),
            view_box: spec.view_box,
            commands: outline(spec)?,
        });
    }
    Ok(UiIconsFile { provenance, icons })
}

/// Parses the file and checks it. Returns the provenance note and the icons in file order.
fn parse_file(json: &str) -> Result<(String, Vec<IconSpec>)> {
    let root: FileRoot = serde_json::from_str(json)?;
    if root.provenance.trim().is_empty() {
        return Err("ui-icons.json needs a provenance note".into());
    }
    let names: Vec<&str> = root.icons.iter().map(|icon| icon.name.as_str()).collect();
    if names != ICON_NAMES {
        return Err(format!(
            "the icons must be exactly these names, in this order: {}",
            ICON_NAMES.join(", ")
        )
        .into());
    }
    let mut specs = Vec::with_capacity(root.icons.len());
    for icon in &root.icons {
        specs.push(parse_icon(icon)?);
    }
    let view_box = specs[0].view_box;
    if let Some(spec) = specs.iter().find(|spec| !same(spec.view_box, view_box)) {
        return Err(format!(
            "icon `{}`: every icon must have the same view box as the first one",
            spec.name
        )
        .into());
    }
    Ok((root.provenance, specs))
}

fn parse_icon(icon: &FileIcon) -> Result<IconSpec> {
    let name = icon.name.as_str();
    if icon.source.trim().is_empty() || icon.source.contains("--") {
        return Err(format!("icon `{name}` needs a source note without `--`").into());
    }
    if !(icon.view_box.is_finite() && icon.view_box > 0.0) {
        return Err(format!(
            "icon `{name}`: the view box must be positive, found {}",
            icon.view_box
        )
        .into());
    }
    if icon.shapes.is_empty() {
        return Err(format!("icon `{name}` has no shapes").into());
    }
    let shapes = icon
        .shapes
        .iter()
        .map(|shape| parse_shape(name, shape))
        .collect::<Result<Vec<Shape>>>()?;
    Ok(IconSpec {
        name: icon.name.clone(),
        source: icon.source.clone(),
        view_box: icon.view_box,
        shapes,
    })
}

fn parse_shape(icon: &str, shape: &FileShape) -> Result<Shape> {
    let geometry = geometry_of(icon, shape)?;
    let fill = match shape.fill.as_deref().unwrap_or("none") {
        "none" => Fill::None,
        "ink" => Fill::Ink,
        "background" => Fill::Background,
        other => {
            return Err(format!(
                "icon `{icon}`: unknown fill `{other}`; use none, ink or background"
            )
            .into())
        }
    };
    if fill == Fill::Background && !matches!(geometry, Geometry::Rect { .. }) {
        return Err(
            format!("icon `{icon}`: a background fill is a knockout and must be a rect").into(),
        );
    }
    // The merged icon is one nonzero fill; an evenodd shape would need its own geometry.
    match shape.fill_rule.as_deref().unwrap_or("nonzero") {
        "nonzero" => {}
        other => {
            return Err(format!(
                "icon `{icon}`: fill_rule `{other}` is not supported; the merged icon is one nonzero fill"
            )
            .into())
        }
    }
    let stroke = match shape.stroke.as_deref().unwrap_or("none") {
        "none" => {
            if shape.stroke_width.is_some()
                || shape.linecap.is_some()
                || shape.linejoin.is_some()
                || shape.miterlimit.is_some()
            {
                return Err(format!(
                    "icon `{icon}`: stroke_width, linecap, linejoin and miterlimit need stroke ink"
                )
                .into());
            }
            None
        }
        "ink" => {
            let width = shape
                .stroke_width
                .ok_or_else(|| format!("icon `{icon}`: a stroke needs stroke_width"))?;
            if !(width.is_finite() && width > 0.0) {
                return Err(
                    format!("icon `{icon}`: stroke_width must be positive, found {width}").into(),
                );
            }
            let cap = match shape.linecap.as_deref().unwrap_or("butt") {
                "butt" => LineCap::Butt,
                "round" => LineCap::Round,
                "square" => LineCap::Square,
                other => return Err(format!("icon `{icon}`: unknown linecap `{other}`").into()),
            };
            let join = match shape.linejoin.as_deref().unwrap_or("miter") {
                "miter" => LineJoin::Miter,
                "round" => LineJoin::Round,
                "bevel" => LineJoin::Bevel,
                other => return Err(format!("icon `{icon}`: unknown linejoin `{other}`").into()),
            };
            let miter_limit = shape.miterlimit.unwrap_or(DEFAULT_MITER_LIMIT);
            if !(miter_limit.is_finite() && miter_limit >= 1.0) {
                return Err(format!(
                    "icon `{icon}`: miterlimit must be at least 1, found {miter_limit}"
                )
                .into());
            }
            Some(StrokeStyle {
                width,
                cap,
                join,
                miter_limit,
            })
        }
        other => {
            return Err(format!("icon `{icon}`: unknown stroke `{other}`; use none or ink").into())
        }
    };
    if fill == Fill::None && stroke.is_none() {
        return Err(
            format!("icon `{icon}`: a shape with no fill and no stroke paints nothing").into(),
        );
    }
    Ok(Shape {
        geometry,
        fill,
        stroke,
    })
}

/// Checks the geometry fields of a shape against its kind: each kind takes its own fields, and no others.
fn geometry_of(icon: &str, shape: &FileShape) -> Result<Geometry> {
    let kind = shape.kind.as_str();
    let allowed: &[&str] = match kind {
        "path" => &["d"],
        "circle" => &["cx", "cy", "r"],
        "rect" => &["x", "y", "width", "height"],
        "line" => &["x1", "y1", "x2", "y2"],
        other => {
            return Err(format!(
                "icon `{icon}`: unsupported shape kind `{other}`; a shape is one of path, circle, rect, line"
            )
            .into())
        }
    };
    let fields = [
        ("d", shape.d.is_some()),
        ("cx", shape.cx.is_some()),
        ("cy", shape.cy.is_some()),
        ("r", shape.r.is_some()),
        ("x", shape.x.is_some()),
        ("y", shape.y.is_some()),
        ("width", shape.width.is_some()),
        ("height", shape.height.is_some()),
        ("x1", shape.x1.is_some()),
        ("y1", shape.y1.is_some()),
        ("x2", shape.x2.is_some()),
        ("y2", shape.y2.is_some()),
    ];
    for (field, present) in fields {
        let wanted = allowed.contains(&field);
        if present && !wanted {
            return Err(format!("icon `{icon}`: a {kind} shape does not take `{field}`").into());
        }
        if !present && wanted {
            return Err(format!("icon `{icon}`: a {kind} shape needs `{field}`").into());
        }
    }
    let number = |field: &str, value: Option<f32>| -> Result<f32> {
        match value {
            Some(value) if value.is_finite() => Ok(value),
            _ => Err(format!("icon `{icon}`: `{field}` must be a finite number").into()),
        }
    };
    Ok(match kind {
        "path" => {
            let d = shape.d.clone().unwrap_or_default();
            if d.trim().is_empty() || d.contains(['"', '<', '&']) {
                return Err(format!(
                    "icon `{icon}`: the path data is empty or holds a character that cannot go into an SVG attribute"
                )
                .into());
            }
            Geometry::Path { d }
        }
        "circle" => {
            let r = number("r", shape.r)?;
            if r <= 0.0 {
                return Err(
                    format!("icon `{icon}`: circle radius must be positive, found {r}").into(),
                );
            }
            Geometry::Circle {
                cx: number("cx", shape.cx)?,
                cy: number("cy", shape.cy)?,
                r,
            }
        }
        "rect" => {
            let width = number("width", shape.width)?;
            let height = number("height", shape.height)?;
            if width <= 0.0 || height <= 0.0 {
                return Err(
                    format!("icon `{icon}`: rect width and height must be positive").into(),
                );
            }
            Geometry::Rect {
                x: number("x", shape.x)?,
                y: number("y", shape.y)?,
                width,
                height,
            }
        }
        _ => Geometry::Line {
            x1: number("x1", shape.x1)?,
            y1: number("y1", shape.y1)?,
            x2: number("x2", shape.x2)?,
            y2: number("y2", shape.y2)?,
        },
    })
}

/// The SVG the icon is parsed from. Every shape gets the id `s{index}`, so its path can be found again; the fill
/// colour is the background white for a knockout, which is what the usvg reference rendering needs.
fn icon_svg(spec: &IconSpec) -> String {
    let size = spec.view_box;
    let mut svg = format!(
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"{size}\" height=\"{size}\" viewBox=\"0 0 {size} {size}\">"
    );
    for (index, shape) in spec.shapes.iter().enumerate() {
        let element = match &shape.geometry {
            Geometry::Path { d } => format!("<path d=\"{d}\""),
            Geometry::Circle { cx, cy, r } => format!("<circle cx=\"{cx}\" cy=\"{cy}\" r=\"{r}\""),
            Geometry::Rect {
                x,
                y,
                width,
                height,
            } => format!("<rect x=\"{x}\" y=\"{y}\" width=\"{width}\" height=\"{height}\""),
            Geometry::Line { x1, y1, x2, y2 } => {
                format!("<line x1=\"{x1}\" y1=\"{y1}\" x2=\"{x2}\" y2=\"{y2}\"")
            }
        };
        let fill = match shape.fill {
            Fill::None => "none",
            Fill::Ink => "#000000",
            Fill::Background => "#ffffff",
        };
        svg.push_str(&format!("{element} id=\"s{index}\" fill=\"{fill}\""));
        if let Some(stroke) = shape.stroke {
            svg.push_str(&format!(
                " stroke=\"#000000\" stroke-width=\"{}\" stroke-linecap=\"{}\" stroke-linejoin=\"{}\" stroke-miterlimit=\"{}\"",
                stroke.width,
                cap_name(stroke.cap),
                join_name(stroke.join),
                stroke.miter_limit
            ));
        }
        svg.push_str("/>");
    }
    svg.push_str("</svg>");
    svg
}

fn cap_name(cap: LineCap) -> &'static str {
    match cap {
        LineCap::Butt => "butt",
        LineCap::Round => "round",
        LineCap::Square => "square",
    }
}

fn join_name(join: LineJoin) -> &'static str {
    match join {
        LineJoin::Miter => "miter",
        LineJoin::MiterClip => "miter-clip",
        LineJoin::Round => "round",
        LineJoin::Bevel => "bevel",
    }
}

/// Outlines one validated icon into its fill-only geometry.
fn outline(spec: &IconSpec) -> Result<Vec<Command>> {
    let paths = shape_paths(spec)?;
    let mut commands = Vec::new();
    for (index, shape) in spec.shapes.iter().enumerate() {
        // Knockouts painted after this shape cut it; the shape's own knockout does not, as in SVG.
        let cutters: Vec<Area> = spec.shapes[index + 1..]
            .iter()
            .filter(|later| later.fill == Fill::Background)
            .filter_map(knockout_area)
            .collect();
        let path = &paths[index];
        let half = shape.stroke.map_or(0.0, |style| style.width / 2.0);
        if shape.fill == Fill::Ink {
            if cutters.iter().any(|cut| cut.overlaps(&bounds(path, half))) {
                return Err(format!(
                    "icon `{}`: a knockout cuts a filled shape, which is not supported",
                    spec.name
                )
                .into());
            }
            commands.extend(oriented_solid(&spec.name, path)?);
        }
        if let Some(style) = shape.stroke {
            for piece in stroke_pieces(&spec.name, path, &cutters, style)? {
                commands.extend(stroke_outline(&spec.name, &piece, style)?);
            }
        }
    }
    Ok(commands)
}

/// The knockout box of a background shape: its rectangle.
fn knockout_area(shape: &Shape) -> Option<Area> {
    match shape.geometry {
        Geometry::Rect {
            x,
            y,
            width,
            height,
        } => Some(Area {
            x0: x,
            y0: y,
            x1: x + width,
            y1: y + height,
        }),
        _ => None,
    }
}

/// Parses the SVG of the icon and returns the path data of each shape, in shape order, with the transform applied.
fn shape_paths(spec: &IconSpec) -> Result<Vec<SkPath>> {
    let tree = Tree::from_str(&icon_svg(spec), &Options::default())
        .map_err(|error| format!("icon `{}`: {error}", spec.name))?;
    let mut found: Vec<&usvg::Path> = Vec::new();
    collect_paths(tree.root(), &mut found);
    let mut paths = Vec::with_capacity(spec.shapes.len());
    for index in 0..spec.shapes.len() {
        let id = format!("s{index}");
        let path = found
            .iter()
            .find(|path| path.id() == id.as_str())
            .ok_or_else(|| {
                format!(
                    "icon `{}`: shape {index} has no path in the parsed tree",
                    spec.name
                )
            })?;
        let data = path
            .data()
            .clone()
            .transform(path.abs_transform())
            .ok_or_else(|| {
                format!(
                    "icon `{}`: shape {index} has a transform that cannot apply",
                    spec.name
                )
            })?;
        paths.push(data);
    }
    Ok(paths)
}

fn collect_paths<'a>(group: &'a Group, out: &mut Vec<&'a usvg::Path>) {
    for node in group.children() {
        match node {
            Node::Group(child) => collect_paths(child, out),
            Node::Path(path) => out.push(path),
            _ => {}
        }
    }
}

/// The box of a path, grown by `half` on every side (the stroke band).
fn bounds(path: &SkPath, half: f32) -> Area {
    let rect = path.bounds();
    Area {
        x0: rect.left() - half,
        y0: rect.top() - half,
        x1: rect.right() + half,
        y1: rect.bottom() + half,
    }
}

/// A filled shape is one closed contour, drawn positive.
fn oriented_solid(icon: &str, path: &SkPath) -> Result<Vec<Command>> {
    let contours = contours_of(commands_of(path, Transform::identity()));
    if contours.len() != 1 {
        return Err(format!(
            "icon `{icon}`: a filled shape must be one closed contour, found {}",
            contours.len()
        )
        .into());
    }
    Ok(oriented(&contours[0], true))
}

/// Splits a stroke into the pieces to outline. Without a knockout that reaches the stroke, each sub path is one
/// piece. With one, the centre line is cut where the knockout covers it, and the kept runs are the pieces.
fn stroke_pieces(
    icon: &str,
    path: &SkPath,
    cutters: &[Area],
    style: StrokeStyle,
) -> Result<Vec<Piece>> {
    let half = style.width / 2.0;
    let band = bounds(path, half);
    if !cutters.iter().any(|cut| cut.overlaps(&band)) {
        return Ok(subpaths(path));
    }
    if style.cap != LineCap::Butt {
        return Err(format!(
            "icon `{icon}`: a knockout cuts a stroke with round or square caps, which is not supported"
        )
        .into());
    }
    let mut pieces = Vec::new();
    for polyline in polylines(icon, path)? {
        let mut runs = vec![polyline];
        for cut in cutters {
            let mut next = Vec::new();
            for run in &runs {
                next.extend(cut_polyline(icon, run, *cut, half)?);
            }
            runs = next;
        }
        for run in &runs {
            if let Some(open) = open_path(run) {
                pieces.push(Piece {
                    path: open,
                    closed: false,
                });
            }
        }
    }
    Ok(pieces)
}

/// Splits a path into its sub paths, keeping curves, and records whether each one is closed.
fn subpaths(path: &SkPath) -> Vec<Piece> {
    fn flush(builder: &mut Option<PathBuilder>, closed: bool, pieces: &mut Vec<Piece>) {
        if let Some(finished) = builder.take().and_then(PathBuilder::finish) {
            pieces.push(Piece {
                path: finished,
                closed,
            });
        }
    }
    let mut pieces = Vec::new();
    let mut builder: Option<PathBuilder> = None;
    let mut closed = false;
    for segment in path.segments() {
        match segment {
            PathSegment::MoveTo(point) => {
                flush(&mut builder, closed, &mut pieces);
                closed = false;
                let mut next = PathBuilder::new();
                next.move_to(point.x, point.y);
                builder = Some(next);
            }
            PathSegment::LineTo(point) => {
                if let Some(current) = builder.as_mut() {
                    current.line_to(point.x, point.y);
                }
            }
            PathSegment::QuadTo(control, point) => {
                if let Some(current) = builder.as_mut() {
                    current.quad_to(control.x, control.y, point.x, point.y);
                }
            }
            PathSegment::CubicTo(control1, control2, point) => {
                if let Some(current) = builder.as_mut() {
                    current.cubic_to(
                        control1.x, control1.y, control2.x, control2.y, point.x, point.y,
                    );
                }
            }
            PathSegment::Close => {
                if let Some(current) = builder.as_mut() {
                    current.close();
                }
                closed = true;
            }
        }
    }
    flush(&mut builder, closed, &mut pieces);
    pieces
}

/// The points of each sub path of a path made only of moves and lines, with at least two points each.
fn polylines(icon: &str, path: &SkPath) -> Result<Vec<Vec<SkPoint>>> {
    let mut lines: Vec<Vec<SkPoint>> = Vec::new();
    for segment in path.segments() {
        match segment {
            PathSegment::MoveTo(point) => lines.push(vec![point]),
            PathSegment::LineTo(point) => match lines.last_mut() {
                Some(line) => line.push(point),
                None => {
                    return Err(format!("icon `{icon}`: a stroke starts without a move").into());
                }
            },
            _ => {
                return Err(format!(
                    "icon `{icon}`: a knockout cuts a stroke that is not a plain polyline, which is not supported"
                )
                .into())
            }
        }
    }
    Ok(lines.into_iter().filter(|line| line.len() >= 2).collect())
}

/// Removes the part of a polyline that the knockout covers. Returns the kept runs. A run is broken only where the
/// knockout cuts it: a join inside a run is kept, a join at a cut point is not.
fn cut_polyline(icon: &str, points: &[SkPoint], cut: Area, half: f32) -> Result<Vec<Vec<SkPoint>>> {
    let mut runs = Vec::new();
    let mut current: Vec<SkPoint> = Vec::new();
    for pair in points.windows(2) {
        for (from, to) in kept_parts(icon, pair[0], pair[1], cut, half)? {
            if current.last() == Some(&from) {
                current.push(to);
            } else {
                if current.len() >= 2 {
                    runs.push(std::mem::take(&mut current));
                }
                current = vec![from, to];
            }
        }
    }
    if current.len() >= 2 {
        runs.push(current);
    }
    Ok(runs)
}

/// The parts of the segment `a` to `b` that the knockout does not cover, in travel order.
///
/// A horizontal or vertical segment is cut only when the knockout covers its whole stroke band across the cut.
/// A band that is partly covered, or a diagonal segment that the knockout touches, is an error: the outline would
/// be wrong there.
fn kept_parts(
    icon: &str,
    a: SkPoint,
    b: SkPoint,
    cut: Area,
    half: f32,
) -> Result<Vec<(SkPoint, SkPoint)>> {
    let horizontal = a.y == b.y && a.x != b.x;
    let vertical = a.x == b.x && a.y != b.y;
    if !horizontal && !vertical {
        let segment = Area {
            x0: a.x.min(b.x),
            y0: a.y.min(b.y),
            x1: a.x.max(b.x),
            y1: a.y.max(b.y),
        };
        if cut.overlaps(&segment) {
            return Err(format!(
                "icon `{icon}`: a knockout cuts a diagonal stroke, which is not supported"
            )
            .into());
        }
        return Ok(vec![(a, b)]);
    }
    // Along the segment and across it: the band is `across` plus or minus `half`.
    let (along_a, along_b, across, cut_along, cut_across) = if horizontal {
        (a.x, b.x, a.y, (cut.x0, cut.x1), (cut.y0, cut.y1))
    } else {
        (a.y, b.y, a.x, (cut.y0, cut.y1), (cut.x0, cut.x1))
    };
    let point = |along: f32| {
        if horizontal {
            SkPoint::from_xy(along, across)
        } else {
            SkPoint::from_xy(across, along)
        }
    };
    let (band_low, band_high) = (across - half, across + half);
    if band_high <= cut_across.0 || band_low >= cut_across.1 {
        return Ok(vec![(a, b)]);
    }
    if band_low < cut_across.0 - CUT_EPSILON || band_high > cut_across.1 + CUT_EPSILON {
        return Err(format!(
            "icon `{icon}`: a knockout covers only part of a stroke's width, which is not supported"
        )
        .into());
    }
    let (low, high) = (along_a.min(along_b), along_a.max(along_b));
    let (cut_low, cut_high) = (low.max(cut_along.0), high.min(cut_along.1));
    if cut_high <= cut_low {
        return Ok(vec![(a, b)]);
    }
    let before = (low < cut_low).then_some((low, cut_low));
    let after = (cut_high < high).then_some((cut_high, high));
    let forward = along_a <= along_b;
    let ordered = if forward {
        [before, after]
    } else {
        [after, before]
    };
    Ok(ordered
        .into_iter()
        .flatten()
        .map(|(from, to)| {
            if forward {
                (point(from), point(to))
            } else {
                (point(to), point(from))
            }
        })
        .collect())
}

/// A tiny-skia path of one open run.
fn open_path(points: &[SkPoint]) -> Option<SkPath> {
    let mut builder = PathBuilder::new();
    builder.move_to(points[0].x, points[0].y);
    for point in &points[1..] {
        builder.line_to(point.x, point.y);
    }
    builder.finish()
}

/// Outlines one piece with the stroker. A closed piece gives an outer and an inner contour: the larger one is
/// positive, the other negative. An open piece gives one contour, positive. A piece that the stroker refuses is an
/// error: an empty outline would drop the stroke from the icon without notice.
fn stroke_outline(icon: &str, piece: &Piece, style: StrokeStyle) -> Result<Vec<Command>> {
    let stroke = Stroke {
        width: style.width,
        miter_limit: style.miter_limit,
        line_cap: style.cap,
        line_join: style.join,
        dash: None,
    };
    let Some(outline) = piece.path.stroke(&stroke, STROKE_RESOLUTION_SCALE) else {
        return Err(format!(
            "icon `{icon}`: the stroker cannot outline a stroke, which would drop it from the icon"
        )
        .into());
    };
    let contours = contours_of(commands_of(&outline, Transform::identity()));
    let mut out = Vec::new();
    if piece.closed && contours.len() == 2 {
        let outer = if area(&contours[0]).abs() >= area(&contours[1]).abs() {
            0
        } else {
            1
        };
        for (index, contour) in contours.iter().enumerate() {
            out.extend(oriented(contour, index == outer));
        }
    } else {
        for contour in &contours {
            out.extend(oriented(contour, true));
        }
    }
    Ok(out)
}

/// Splits commands into contours. Each contour starts with a move, ends with a close, and draws something; a
/// contour that draws nothing is dropped.
fn contours_of(commands: Vec<Command>) -> Vec<Vec<Command>> {
    let mut contours: Vec<Vec<Command>> = Vec::new();
    for command in commands {
        if let Command::Move(_) = command {
            contours.push(Vec::new());
        }
        if let Some(contour) = contours.last_mut() {
            contour.push(command);
        }
    }
    contours
        .into_iter()
        .filter_map(|mut contour| {
            if !contour
                .iter()
                .any(|command| matches!(command, Command::Line(_) | Command::Cubic(..)))
            {
                return None;
            }
            if !matches!(contour.last(), Some(Command::Close)) {
                contour.push(Command::Close);
            }
            Some(contour)
        })
        .collect()
}

/// The contour with the requested orientation: positive when `positive` is true. A degenerate contour is dropped.
fn oriented(contour: &[Command], positive: bool) -> Vec<Command> {
    let signed = area(contour);
    if signed.abs() < DEGENERATE_AREA {
        return Vec::new();
    }
    if (signed > 0.0) == positive {
        contour.to_vec()
    } else {
        reverse_contour(contour)
    }
}

/// Signed area of a contour (shoelace over the flattened curves).
fn area(contour: &[Command]) -> f64 {
    let points = flatten(contour);
    let count = points.len();
    (0..count)
        .map(|index| {
            let (x0, y0) = points[index];
            let (x1, y1) = points[(index + 1) % count];
            x0 * y1 - x1 * y0
        })
        .sum::<f64>()
        / 2.0
}

fn flatten(contour: &[Command]) -> Vec<(f64, f64)> {
    let to_f64 = |point: Point| (f64::from(point.x), f64::from(point.y));
    let mut points = Vec::new();
    let mut cursor = (0.0, 0.0);
    for command in contour {
        match *command {
            Command::Move(point) | Command::Line(point) => {
                cursor = to_f64(point);
                points.push(cursor);
            }
            Command::Cubic(control1, control2, end) => {
                let (p0, p1, p2, p3) = (cursor, to_f64(control1), to_f64(control2), to_f64(end));
                for step in 1..=CURVE_SAMPLES {
                    let t = step as f64 / CURVE_SAMPLES as f64;
                    points.push(bezier(p0, p1, p2, p3, t));
                }
                cursor = p3;
            }
            Command::Close => {}
        }
    }
    points
}

fn bezier(p0: (f64, f64), p1: (f64, f64), p2: (f64, f64), p3: (f64, f64), t: f64) -> (f64, f64) {
    let u = 1.0 - t;
    let weight = |a: f64, b: f64, c: f64, d: f64| {
        u * u * u * a + 3.0 * u * u * t * b + 3.0 * u * t * t * c + t * t * t * d
    };
    (
        weight(p0.0, p1.0, p2.0, p3.0),
        weight(p0.1, p1.1, p2.1, p3.1),
    )
}

/// The same contour in the opposite direction: each segment is walked backwards, cubic controls swapped.
fn reverse_contour(contour: &[Command]) -> Vec<Command> {
    let Some(Command::Move(start)) = contour.first().copied() else {
        return contour.to_vec();
    };
    // Each segment: its control points (for a cubic) and its end point.
    let mut segments: Vec<(Option<(Point, Point)>, Point)> = Vec::new();
    let mut cursor = start;
    for command in &contour[1..] {
        match *command {
            Command::Line(end) => {
                segments.push((None, end));
                cursor = end;
            }
            Command::Cubic(control1, control2, end) => {
                segments.push((Some((control1, control2)), end));
                cursor = end;
            }
            Command::Close => {
                if cursor != start {
                    segments.push((None, start));
                    cursor = start;
                }
            }
            Command::Move(_) => {}
        }
    }
    // starts[index] is where segment `index` begins.
    let mut starts = Vec::with_capacity(segments.len());
    let mut at = start;
    for (_, end) in &segments {
        starts.push(at);
        at = *end;
    }
    let mut out = vec![Command::Move(at)];
    for (index, (controls, _)) in segments.iter().enumerate().rev() {
        let from = starts[index];
        out.push(match controls {
            None => Command::Line(from),
            Some((control1, control2)) => Command::Cubic(*control2, *control1, from),
        });
    }
    out.push(Command::Close);
    out
}

/// Renders the C++17 header `native/windows/Platform/UiIconData.h`.
pub fn render_header(file: &UiIconsFile) -> String {
    let view_box = file.icons.first().map_or(0.0, |icon| icon.view_box);
    let mut out = String::from(HEADER_TOP);
    out.push_str(&wrapped_comment(&file.provenance));
    out.push_str(HEADER_MIDDLE);
    out.push_str(&format!(
        "inline constexpr float kViewBoxSize = {};\n\n",
        cpp_float(view_box)
    ));
    out.push_str(HEADER_TYPES);

    out.push_str("enum class IconId : std::uint8_t {\n");
    for icon in &file.icons {
        out.push_str(&format!("    {},\n", ident(&icon.name)));
    }
    out.push_str("};\n\n");
    out.push_str(&format!(
        "inline constexpr std::size_t kIconCount = {};\n\n",
        file.icons.len()
    ));
    out.push_str(HEADER_STRUCTS);

    for icon in &file.icons {
        out.push_str(&format!(
            "inline constexpr PathCommand k{}Commands[] = {{\n",
            ident(&icon.name)
        ));
        for command in &icon.commands {
            out.push_str(&format!("    {},\n", cpp_command(command)));
        }
        out.push_str("};\n\n");
    }

    out.push_str("inline constexpr Icon kIcons[] = {\n");
    for icon in &file.icons {
        let id = ident(&icon.name);
        out.push_str(&format!(
            "    {{IconId::{id}, \"{}\", k{id}Commands, {}}},\n",
            icon.name,
            icon.commands.len()
        ));
    }
    out.push_str("};\n");
    out.push_str(HEADER_FOOTER);
    out
}

/// Renders the XAML resource dictionary `native/windows/VitalisSettings/UiIcons.xaml`: one PathGeometry per icon, in
/// the element form that ModuleIcons.xaml uses and the WinUI XAML compiler accepts. The geometry takes FillRule
/// Nonzero; its contours are PathFigure elements (see `figures_xaml`).
pub fn render_xaml(file: &UiIconsFile) -> String {
    let view_box = file.icons.first().map_or(0.0, |icon| icon.view_box);
    let mut out = String::from(XAML_TOP);
    out.push_str(&format!(
        "    <x:Double x:Key=\"UiIcon.ViewBox\">{}</x:Double>\n\n",
        format_number(view_box)
    ));
    for icon in &file.icons {
        out.push_str(&format!("    <!-- {}: {} -->\n", icon.name, icon.source));
        out.push_str(&format!(
            "    <PathGeometry x:Key=\"UiIcon.{}\" FillRule=\"Nonzero\">\n",
            icon.name
        ));
        out.push_str(&figures_xaml(&icon.commands));
        out.push_str("    </PathGeometry>\n\n");
    }
    out.push_str("</ResourceDictionary>\n");
    out
}

/// The PathFigure elements of one outline, in contour order, with the segments as child elements. A contour starts
/// with its Move and ends with its Close, so each Close ends one figure. Every figure is closed and filled
/// (`IsClosed="True" IsFilled="True"`), as ModuleIcons.xaml writes a filled geometry.
fn figures_xaml(commands: &[Command]) -> String {
    let mut out = String::new();
    for command in commands {
        match *command {
            Command::Move(start) => out.push_str(&format!(
                "      <PathFigure StartPoint=\"{}\" IsClosed=\"True\" IsFilled=\"True\">\n",
                point_text(start)
            )),
            Command::Line(point) => out.push_str(&format!(
                "        <LineSegment Point=\"{}\"/>\n",
                point_text(point)
            )),
            Command::Cubic(control1, control2, end) => out.push_str(&format!(
                "        <BezierSegment Point1=\"{}\" Point2=\"{}\" Point3=\"{}\"/>\n",
                point_text(control1),
                point_text(control2),
                point_text(end)
            )),
            Command::Close => out.push_str("      </PathFigure>\n"),
        }
    }
    out
}

fn point_text(point: Point) -> String {
    format!("{},{}", format_number(point.x), format_number(point.y))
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
        Command::Cubic(control1, control2, end) => format!(
            "{{PathVerb::Cubic, {}, {}, {}, {}, {}, {}}}",
            cpp_float(control1.x),
            cpp_float(control1.y),
            cpp_float(control2.x),
            cpp_float(control2.y),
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

/// C++ identifier of an icon name: `nav.general` becomes `NavGeneral`.
fn ident(name: &str) -> String {
    name.split('.')
        .map(|part| {
            let mut chars = part.chars();
            match chars.next() {
                Some(first) => first.to_uppercase().collect::<String>() + chars.as_str(),
                None => String::new(),
            }
        })
        .collect()
}

/// The provenance note as `//` comment lines, wrapped at about 110 columns.
fn wrapped_comment(text: &str) -> String {
    let mut out = String::new();
    let mut line = String::from("//");
    for word in text.split_whitespace() {
        if line.len() + word.len() + 1 > 110 && line.len() > 2 {
            out.push_str(&line);
            out.push('\n');
            line = String::from("//");
        }
        line.push(' ');
        line.push_str(word);
    }
    out.push_str(&line);
    out.push('\n');
    out
}

/// Fixed text of the generated header, split where the generated tables are written.
const HEADER_TOP: &str = r##"#pragma once

// GENERATED by tools/gen-assets from tools/gen-assets/data/ui-icons.json. Do not edit by hand: change the JSON or the
// generator (tools/gen-assets/src/ui_icons.rs), then run gen-assets from the repository root.
//
// Source, as recorded in the JSON:
"##;

const HEADER_MIDDLE: &str = r##"//
// Each icon is fill-only: its strokes are outlined and its knockouts are cut, so one NonZero fill draws it. Geometry is
// in view box units (kViewBoxSize); the shell scales the view box to its control. No colour is stored: the shell paints
// the fill with its own brush. Plain C++17, no Win32 types.

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace vitalis::uiicons {

"##;

const HEADER_TYPES: &str = r##"enum class PathVerb : std::uint8_t { Move, Line, Cubic, Close };

// One step of a contour. Move and Line use (x1, y1). Cubic uses all three points. Close uses none (zeros).
struct PathCommand {
    PathVerb verb;
    float x1;
    float y1;
    float x2;
    float y2;
    float x3;
    float y3;
};

"##;

const HEADER_STRUCTS: &str = r##"// One icon: its id, its name (as in the JSON, for example "nav.general") and its fill commands.
struct Icon {
    IconId id;
    std::string_view name;
    const PathCommand* commands;
    std::size_t commandCount;
};

"##;

const HEADER_FOOTER: &str = r##"
// Returns the icon with this id.
constexpr const Icon& IconById(IconId id) noexcept
{
    return kIcons[static_cast<std::size_t>(id)];
}

// Returns the icon with this name, or nullptr when no icon has it.
constexpr const Icon* FindIconByName(std::string_view name) noexcept
{
    for (const Icon& icon : kIcons) {
        if (icon.name == name) {
            return &icon;
        }
    }
    return nullptr;
}

}  // namespace vitalis::uiicons
"##;

const XAML_TOP: &str = r##"<?xml version="1.0" encoding="utf-8"?>
<!--
  GENERATED by tools/gen-assets from tools/gen-assets/data/ui-icons.json. Do not edit by hand: change the JSON or the
  generator, then run gen-assets from the repository root.

  Fill-only UI icons of the settings window. Each icon is one PathGeometry in view box units (UiIcon.ViewBox, 16),
  filled with the Nonzero rule. Its contours are PathFigure elements, the same form as ModuleIcons.xaml. Strokes are
  outlined here, so the Path needs no stroke property.

  Navigation item (NavigationViewItem.Icon):
    <NavigationViewItem.Icon>
      <IconSourceElement>
        <PathIconSource Data="{StaticResource UiIcon.nav.general}"/>
      </IconSourceElement>
    </NavigationViewItem.Icon>

  Icon control, at the default size of the control:
    <PathIcon Data="{StaticResource UiIcon.ui.plus}"/>

  Card header or button, at any size: a Viewbox around a 16 x 16 Canvas holding the Path. The Path has no Stretch,
  so its geometry keeps view box units and the Viewbox scales 16 units to its Width and Height:
    <Viewbox Width="20" Height="20">
      <Canvas Width="16" Height="16">
        <Path Data="{StaticResource UiIcon.ui.chevron}" Fill="{ThemeResource TextFillColorSecondaryBrush}"/>
      </Canvas>
    </Viewbox>

  The dictionary is merged in App.xaml (Application.Resources.MergedDictionaries), so every page reads the UiIcon.*
  keys. WinUI draws PathIconSource and PathIcon in their own boxes; check the scale on Windows the first time an icon
  appears in navigation or in a button.
-->
<ResourceDictionary xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation"
                    xmlns:x="http://schemas.microsoft.com/winfx/2006/xaml">

"##;

#[cfg(test)]
mod tests {
    use super::*;
    use resvg::tiny_skia::{
        Color, FillRule, IntSize, Paint, Pixmap, Rect, Transform as SkTransform,
    };

    /// The committed input, read at compile time so the tests see the file that `gen-assets` reads.
    const COMMITTED: &str = include_str!("../data/ui-icons.json");

    /// Size of the rendered comparison, in px. Each view box unit is `SIZE / 16` px.
    const SIZE: u32 = 64;
    /// A pixel differs when its coverage differs by more than this (0 to 1).
    const TOLERANCE: f32 = 0.25;
    /// The largest share of pixels allowed to differ between the outline and the usvg rendering.
    const MAX_DIFFERING_FRACTION: f32 = 0.03;

    /// Parses the file and returns its validated icons (test view of `parse_file`).
    fn parse_specs(json: &str) -> Result<Vec<IconSpec>> {
        Ok(parse_file(json)?.1)
    }

    /// Returns the error message of a file that must not parse.
    fn error_of(json: &str) -> String {
        match parse_specs(json) {
            Ok(_) => panic!("the file must be rejected"),
            Err(error) => error.to_string(),
        }
    }

    /// The committed file with one edit applied to its JSON tree.
    fn mutated(edit: impl FnOnce(&mut serde_json::Value)) -> String {
        let mut value: serde_json::Value = serde_json::from_str(COMMITTED).unwrap();
        edit(&mut value);
        value.to_string()
    }

    /// A tiny-skia path from commands, for rendering.
    fn to_tiny_path(commands: &[Command]) -> Option<SkPath> {
        let mut builder = PathBuilder::new();
        for command in commands {
            match *command {
                Command::Move(point) => builder.move_to(point.x, point.y),
                Command::Line(point) => builder.line_to(point.x, point.y),
                Command::Cubic(control1, control2, end) => {
                    builder.cubic_to(control1.x, control1.y, control2.x, control2.y, end.x, end.y)
                }
                Command::Close => builder.close(),
            }
        }
        builder.finish()
    }

    /// Coverage of the fill-only geometry, one value per pixel: 0 is no ink, 1 is full ink.
    fn outline_coverage(commands: &[Command], view_box: f32, size: u32) -> Vec<f32> {
        let path = to_tiny_path(commands).expect("the outline is a valid path");
        let mut pixmap = Pixmap::new(size, size).unwrap();
        let mut paint = Paint::default();
        paint.set_color_rgba8(0, 0, 0, 255);
        paint.anti_alias = true;
        let scale = size as f32 / view_box;
        pixmap.fill_path(
            &path,
            &paint,
            FillRule::Winding,
            SkTransform::from_scale(scale, scale),
            None,
        );
        pixmap
            .data()
            .chunks_exact(4)
            .map(|pixel| pixel[3] as f32 / 255.0)
            .collect()
    }

    /// Coverage of the usvg rendering of the same SVG: ink on an opaque white canvas, so the knockouts (white fills)
    /// show as the background they stand for.
    fn reference_coverage(spec: &IconSpec, size: u32) -> Vec<f32> {
        let tree = Tree::from_str(&icon_svg(spec), &Options::default()).unwrap();
        let mut pixmap = Pixmap::new(size, size).unwrap();
        pixmap.fill(Color::WHITE);
        let scale = size as f32 / spec.view_box;
        resvg::render(
            &tree,
            SkTransform::from_scale(scale, scale),
            &mut pixmap.as_mut(),
        );
        pixmap
            .data()
            .chunks_exact(4)
            .map(|pixel| 1.0 - pixel[0] as f32 / 255.0)
            .collect()
    }

    /// Writes the render check sheet: every icon at 16, 20 and 32 px, dark ink on a light background and light ink
    /// on a dark background, enlarged twice with nearest neighbour so the small sizes can be inspected.
    fn contact_sheet_png(file: &UiIconsFile) -> Result<Vec<u8>> {
        const SIZES: [u32; 3] = [16, 20, 32];
        const CELL: u32 = 48;
        const ENLARGE: u32 = 2;
        type Rgb = (u8, u8, u8);
        const THEMES: [(Rgb, Rgb); 2] = [
            ((243, 243, 243), (28, 28, 28)),
            ((32, 32, 32), (255, 255, 255)),
        ];
        let width = THEMES.len() as u32 * SIZES.len() as u32 * CELL;
        let height = file.icons.len() as u32 * CELL;
        let mut sheet = Pixmap::new(width, height).ok_or("the sheet size must be positive")?;
        for (row, icon) in file.icons.iter().enumerate() {
            let path = to_tiny_path(&icon.commands)
                .ok_or_else(|| format!("icon `{}`: the outline is empty", icon.name))?;
            for (theme, (background, ink)) in THEMES.iter().enumerate() {
                for (column, &size) in SIZES.iter().enumerate() {
                    let x0 = (theme * SIZES.len() + column) as u32 * CELL;
                    let y0 = row as u32 * CELL;
                    let mut backdrop = Paint::default();
                    backdrop.set_color_rgba8(background.0, background.1, background.2, 255);
                    let cell = Rect::from_xywh(x0 as f32, y0 as f32, CELL as f32, CELL as f32)
                        .ok_or("the cell size must be positive")?;
                    sheet.fill_rect(cell, &backdrop, SkTransform::identity(), None);
                    let scale = size as f32 / icon.view_box;
                    let offset = (CELL - size) as f32 / 2.0;
                    let transform = SkTransform::from_row(
                        scale,
                        0.0,
                        0.0,
                        scale,
                        x0 as f32 + offset,
                        y0 as f32 + offset,
                    );
                    let mut glyph = Paint::default();
                    glyph.set_color_rgba8(ink.0, ink.1, ink.2, 255);
                    glyph.anti_alias = true;
                    sheet.fill_path(&path, &glyph, FillRule::Winding, transform, None);
                }
            }
        }
        let (big_width, big_height) = (width * ENLARGE, height * ENLARGE);
        let source = sheet.data();
        let mut data = vec![0u8; (big_width * big_height * 4) as usize];
        for y in 0..big_height {
            for x in 0..big_width {
                let from = (((y / ENLARGE) * width + x / ENLARGE) * 4) as usize;
                let to = ((y * big_width + x) * 4) as usize;
                data[to..to + 4].copy_from_slice(&source[from..from + 4]);
            }
        }
        let enlarged = Pixmap::from_vec(
            data,
            IntSize::from_wh(big_width, big_height).ok_or("the sheet size must be positive")?,
        )
        .ok_or("the sheet buffer has the wrong length")?;
        Ok(enlarged.encode_png()?)
    }

    #[test]
    fn committed_input_lists_the_seventeen_icons_in_order() {
        let specs = parse_specs(COMMITTED).expect("the committed file is valid");
        let names: Vec<&str> = specs.iter().map(|spec| spec.name.as_str()).collect();

        assert_eq!(names, ICON_NAMES.to_vec());
        assert!(specs.iter().all(|spec| spec.view_box == 16.0));
    }

    #[test]
    fn parse_rejects_an_unsupported_shape_kind_and_names_the_icon() {
        let error = error_of(&mutated(|value| {
            value["icons"][0]["shapes"][0]["kind"] = "polyline".into();
        }));

        assert!(error.contains("nav.general"), "{error}");
        assert!(error.contains("polyline"), "{error}");
    }

    #[test]
    fn parse_rejects_a_non_positive_stroke_width_and_names_the_icon() {
        let error = error_of(&mutated(|value| {
            value["icons"][1]["shapes"][0]["stroke_width"] = 0.0.into();
        }));

        assert!(error.contains("nav.indicators"), "{error}");
        assert!(error.contains("stroke_width"), "{error}");
    }

    #[test]
    fn parse_rejects_a_non_positive_view_box_and_names_the_icon() {
        let error = error_of(&mutated(|value| {
            value["icons"][2]["view_box"] = 0.0.into();
        }));

        assert!(error.contains("nav.disks"), "{error}");
        assert!(error.contains("view box"), "{error}");
    }

    #[test]
    fn parse_rejects_an_icon_list_that_differs_from_the_names() {
        let error = error_of(&mutated(|value| {
            value["icons"].as_array_mut().unwrap().pop();
        }));

        assert!(error.contains("exactly"), "{error}");
    }

    #[test]
    fn parse_rejects_an_evenodd_fill_rule() {
        let error = error_of(&mutated(|value| {
            value["icons"][2]["shapes"][2]["fill_rule"] = "evenodd".into();
        }));

        assert!(error.contains("nav.disks"), "{error}");
        assert!(error.contains("evenodd"), "{error}");
    }

    #[test]
    fn parse_rejects_an_unknown_field() {
        let error = error_of(&mutated(|value| {
            value["icons"][0]["shapes"][0]["bogus"] = 1.into();
        }));

        assert!(error.contains("bogus"), "{error}");
    }

    #[test]
    fn parse_rejects_a_source_note_with_a_double_dash() {
        let error = error_of(&mutated(|value| {
            value["icons"][0]["source"] = "design -- note".into();
        }));

        assert!(error.contains("nav.general"), "{error}");
        assert!(error.contains("source note"), "{error}");
    }

    #[test]
    fn parse_rejects_a_background_fill_that_is_not_a_rect() {
        let error = error_of(&mutated(|value| {
            value["icons"][0]["shapes"]
                .as_array_mut()
                .unwrap()
                .push(serde_json::json!({
                    "kind": "circle",
                    "fill": "background",
                    "cx": 8.0,
                    "cy": 8.0,
                    "r": 2.0
                }));
        }));

        assert!(error.contains("nav.general"), "{error}");
        assert!(error.contains("must be a rect"), "{error}");
    }

    #[test]
    fn parse_rejects_a_miterlimit_below_one() {
        let error = error_of(&mutated(|value| {
            value["icons"][0]["shapes"]
                .as_array_mut()
                .unwrap()
                .push(serde_json::json!({
                    "kind": "line",
                    "stroke": "ink",
                    "stroke_width": 1.0,
                    "miterlimit": 0.5,
                    "x1": 1.0,
                    "y1": 1.0,
                    "x2": 2.0,
                    "y2": 2.0
                }));
        }));

        assert!(error.contains("at least 1"), "{error}");
    }

    #[test]
    fn parse_rejects_a_shape_with_no_fill_and_no_stroke() {
        let error = error_of(&mutated(|value| {
            value["icons"][0]["shapes"]
                .as_array_mut()
                .unwrap()
                .push(serde_json::json!({
                    "kind": "line",
                    "x1": 1.0,
                    "y1": 1.0,
                    "x2": 2.0,
                    "y2": 2.0
                }));
        }));

        assert!(error.contains("paints nothing"), "{error}");
    }

    /// An icon made of the given shapes, outlined on its own so that no other shape takes part.
    fn spec_of(shapes: Vec<Shape>) -> IconSpec {
        IconSpec {
            name: "test.icon".to_string(),
            source: "test".to_string(),
            view_box: 16.0,
            shapes,
        }
    }

    /// A shape painted with an ink stroke only.
    fn stroked(geometry: Geometry, width: f32, cap: LineCap) -> Shape {
        Shape {
            geometry,
            fill: Fill::None,
            stroke: Some(StrokeStyle {
                width,
                cap,
                join: LineJoin::Miter,
                miter_limit: DEFAULT_MITER_LIMIT,
            }),
        }
    }

    /// A shape painted with a fill only.
    fn filled(geometry: Geometry, fill: Fill) -> Shape {
        Shape {
            geometry,
            fill,
            stroke: None,
        }
    }

    /// The message of the error that outlining the icon must raise.
    fn outline_error_of(spec: &IconSpec) -> String {
        match outline(spec) {
            Ok(_) => panic!("the outline must be rejected"),
            Err(error) => error.to_string(),
        }
    }

    #[test]
    fn a_stroke_the_stroker_cannot_outline_is_an_error_naming_the_icon() {
        let mut builder = PathBuilder::new();
        builder.move_to(1.0, 1.0);
        builder.line_to(15.0, 1.0);
        let piece = Piece {
            path: builder.finish().unwrap(),
            closed: false,
        };
        // A zero width is not a stroke the stroker can apply: it returns no outline.
        let style = StrokeStyle {
            width: 0.0,
            cap: LineCap::Butt,
            join: LineJoin::Miter,
            miter_limit: DEFAULT_MITER_LIMIT,
        };

        let message = match stroke_outline("test.icon", &piece, style) {
            Ok(_) => panic!("a stroke without an outline must not be dropped silently"),
            Err(error) => error.to_string(),
        };

        assert!(message.contains("test.icon"), "{message}");
        assert!(message.contains("cannot outline"), "{message}");
    }

    #[test]
    fn kept_parts_cuts_a_vertical_segment_and_keeps_both_ends() {
        let cut = Area {
            x0: 4.0,
            y0: 4.0,
            x1: 6.0,
            y1: 6.0,
        };

        let parts = kept_parts(
            "test.icon",
            SkPoint::from_xy(5.0, 0.0),
            SkPoint::from_xy(5.0, 10.0),
            cut,
            0.5,
        )
        .unwrap();

        assert_eq!(
            parts,
            vec![
                (SkPoint::from_xy(5.0, 0.0), SkPoint::from_xy(5.0, 4.0)),
                (SkPoint::from_xy(5.0, 6.0), SkPoint::from_xy(5.0, 10.0)),
            ]
        );
    }

    #[test]
    fn kept_parts_keeps_travel_order_for_a_backward_horizontal_segment() {
        let cut = Area {
            x0: 4.0,
            y0: 4.0,
            x1: 6.0,
            y1: 6.0,
        };

        let parts = kept_parts(
            "test.icon",
            SkPoint::from_xy(10.0, 5.0),
            SkPoint::from_xy(2.0, 5.0),
            cut,
            0.5,
        )
        .unwrap();

        // Travelling from x = 10 to x = 2, the part after the cut comes first.
        assert_eq!(
            parts,
            vec![
                (SkPoint::from_xy(10.0, 5.0), SkPoint::from_xy(6.0, 5.0)),
                (SkPoint::from_xy(4.0, 5.0), SkPoint::from_xy(2.0, 5.0)),
            ]
        );
    }

    #[test]
    fn kept_parts_keeps_travel_order_for_a_backward_vertical_segment() {
        let cut = Area {
            x0: 4.0,
            y0: 4.0,
            x1: 6.0,
            y1: 6.0,
        };

        let parts = kept_parts(
            "test.icon",
            SkPoint::from_xy(5.0, 10.0),
            SkPoint::from_xy(5.0, 0.0),
            cut,
            0.5,
        )
        .unwrap();

        assert_eq!(
            parts,
            vec![
                (SkPoint::from_xy(5.0, 10.0), SkPoint::from_xy(5.0, 6.0)),
                (SkPoint::from_xy(5.0, 4.0), SkPoint::from_xy(5.0, 0.0)),
            ]
        );
    }

    #[test]
    fn a_knockout_that_cuts_a_filled_shape_is_an_error() {
        let message = outline_error_of(&spec_of(vec![
            filled(
                Geometry::Rect {
                    x: 1.0,
                    y: 1.0,
                    width: 2.0,
                    height: 2.0,
                },
                Fill::Ink,
            ),
            filled(
                Geometry::Rect {
                    x: 0.0,
                    y: 0.0,
                    width: 16.0,
                    height: 16.0,
                },
                Fill::Background,
            ),
        ]));

        assert!(
            message.contains("a knockout cuts a filled shape"),
            "{message}"
        );
    }

    #[test]
    fn a_filled_shape_must_be_one_closed_contour() {
        let message = outline_error_of(&spec_of(vec![filled(
            Geometry::Path {
                d: "M1 1 L3 1 L3 3 Z M5 5 L7 5 L7 7 Z".to_string(),
            },
            Fill::Ink,
        )]));

        assert!(message.contains("one closed contour"), "{message}");
        assert!(message.contains("found 2"), "{message}");
    }

    #[test]
    fn a_knockout_that_cuts_a_round_capped_stroke_is_an_error() {
        let message = outline_error_of(&spec_of(vec![
            stroked(
                Geometry::Line {
                    x1: 1.0,
                    y1: 8.0,
                    x2: 15.0,
                    y2: 8.0,
                },
                1.0,
                LineCap::Round,
            ),
            filled(
                Geometry::Rect {
                    x: 0.0,
                    y: 7.0,
                    width: 16.0,
                    height: 2.0,
                },
                Fill::Background,
            ),
        ]));

        assert!(message.contains("round or square caps"), "{message}");
    }

    #[test]
    fn a_knockout_that_cuts_a_curved_stroke_is_an_error() {
        let message = outline_error_of(&spec_of(vec![
            stroked(
                Geometry::Path {
                    d: "M1 8 C4 2 12 2 15 8".to_string(),
                },
                1.0,
                LineCap::Butt,
            ),
            filled(
                Geometry::Rect {
                    x: 0.0,
                    y: 0.0,
                    width: 16.0,
                    height: 16.0,
                },
                Fill::Background,
            ),
        ]));

        assert!(message.contains("not a plain polyline"), "{message}");
    }

    #[test]
    fn a_knockout_that_cuts_a_diagonal_stroke_is_an_error() {
        let message = outline_error_of(&spec_of(vec![
            stroked(
                Geometry::Line {
                    x1: 1.0,
                    y1: 1.0,
                    x2: 15.0,
                    y2: 15.0,
                },
                1.0,
                LineCap::Butt,
            ),
            filled(
                Geometry::Rect {
                    x: 6.0,
                    y: 6.0,
                    width: 4.0,
                    height: 4.0,
                },
                Fill::Background,
            ),
        ]));

        assert!(message.contains("diagonal stroke"), "{message}");
    }

    #[test]
    fn a_knockout_that_covers_only_part_of_a_stroke_is_an_error() {
        // The stroke band is y 7 to 9; the knockout starts at y 8, so it covers half of the band.
        let message = outline_error_of(&spec_of(vec![
            stroked(
                Geometry::Line {
                    x1: 1.0,
                    y1: 8.0,
                    x2: 15.0,
                    y2: 8.0,
                },
                2.0,
                LineCap::Butt,
            ),
            filled(
                Geometry::Rect {
                    x: 4.0,
                    y: 8.0,
                    width: 2.0,
                    height: 4.0,
                },
                Fill::Background,
            ),
        ]));

        assert!(message.contains("only part of a stroke"), "{message}");
    }

    #[test]
    fn outline_matches_usvg_rendering_for_all_icons() {
        let specs = parse_specs(COMMITTED).unwrap();
        for spec in &specs {
            let commands = outline(spec).expect("the outline builds");
            let reference = reference_coverage(spec, SIZE);
            let ours = outline_coverage(&commands, spec.view_box, SIZE);
            let differing = reference
                .iter()
                .zip(&ours)
                .filter(|(a, b)| (*a - *b).abs() > TOLERANCE)
                .count();
            let fraction = differing as f32 / (SIZE * SIZE) as f32;
            println!(
                "{}: {} of {} px differ ({:.3} %)",
                spec.name,
                differing,
                SIZE * SIZE,
                fraction * 100.0
            );
            assert!(
                fraction < MAX_DIFFERING_FRACTION,
                "{}: {:.2} % of the pixels differ from the usvg rendering",
                spec.name,
                fraction * 100.0
            );
        }
    }

    #[test]
    fn sliders_knockout_clears_the_bars_inside_the_knobs() {
        let specs = parse_specs(COMMITTED).unwrap();
        let sliders = specs
            .iter()
            .find(|spec| spec.name == "nav.optional")
            .unwrap();
        let coverage = outline_coverage(&outline(sliders).unwrap(), 16.0, SIZE);
        let at = |x: f32, y: f32| coverage[(y * 4.0) as usize * SIZE as usize + (x * 4.0) as usize];

        // Inside the first knob, the top bar is cut away.
        assert!(at(5.5, 4.5) < 0.5, "bar inside the first knob");
        // Inside the second knob, the bottom bar is cut away.
        assert!(at(11.0, 11.5) < 0.5, "bar inside the second knob");
        // The bars outside the knobs stay, and so does the knob outline.
        assert!(at(2.0, 4.5) > 0.5, "bar left of the first knob");
        assert!(at(10.5, 4.5) > 0.5, "bar right of the first knob");
        assert!(at(4.0, 5.5) > 0.5, "knob outline");
    }

    #[test]
    fn rings_keep_their_holes_under_nonzero() {
        let specs = parse_specs(COMMITTED).unwrap();
        let gear = specs
            .iter()
            .find(|spec| spec.name == "nav.general")
            .unwrap();
        let coverage = outline_coverage(&outline(gear).unwrap(), 16.0, SIZE);
        let at = |x: f32, y: f32| coverage[(y * 4.0) as usize * SIZE as usize + (x * 4.0) as usize];

        // The centre of the gear is inside the small ring's hole.
        assert!(at(8.0, 8.0) < 0.5, "centre of the gear");
        // A point on the small ring is ink.
        assert!(at(9.25, 8.0) > 0.5, "small ring of the gear");
    }

    #[test]
    fn outline_is_deterministic_and_made_of_closed_contours() {
        let specs = parse_specs(COMMITTED).unwrap();
        for spec in &specs {
            let first = outline(spec).unwrap();
            let second = outline(spec).unwrap();
            assert_eq!(first, second, "{}", spec.name);

            let mut open = false;
            for command in &first {
                match command {
                    Command::Move(_) => {
                        assert!(
                            !open,
                            "{}: a contour starts before the last one closed",
                            spec.name
                        );
                        open = true;
                    }
                    Command::Close => {
                        assert!(open, "{}: close without a contour", spec.name);
                        open = false;
                    }
                    _ => assert!(open, "{}: drawing outside a contour", spec.name),
                }
            }
            assert!(!open, "{}: the last contour is not closed", spec.name);
        }
    }

    #[test]
    fn header_names_the_namespace_and_has_no_win32_include() {
        let file = load_icons(COMMITTED).unwrap();
        let header = render_header(&file);

        assert!(header.contains("namespace vitalis::uiicons {"));
        assert!(header.contains("inline constexpr float kViewBoxSize = 16.0f;"));
        assert!(header.contains("UiPixel"));
        assert!(!header.to_lowercase().contains("windows.h"));
        assert!(!header.to_lowercase().contains("#include <win"));
    }

    #[test]
    fn xaml_has_one_nonzero_path_geometry_per_icon_and_no_stroke() {
        let file = load_icons(COMMITTED).unwrap();
        let xaml = render_xaml(&file);

        assert_eq!(
            xaml.matches("<PathGeometry x:Key=\"UiIcon.").count(),
            ICON_NAMES.len()
        );
        assert_eq!(
            xaml.matches("FillRule=\"Nonzero\"").count(),
            ICON_NAMES.len()
        );
        assert!(xaml.contains("<PathGeometry x:Key=\"UiIcon.nav.general\" FillRule=\"Nonzero\">"));
        assert!(!xaml.contains("StrokeThickness"));
        assert!(!xaml.contains("StreamGeometry"));
    }

    #[test]
    fn xaml_has_one_path_figure_per_contour_and_one_element_per_segment() {
        let file = load_icons(COMMITTED).unwrap();
        let xaml = render_xaml(&file);
        let commands = || file.icons.iter().flat_map(|icon| &icon.commands);
        let moves = commands()
            .filter(|command| matches!(command, Command::Move(_)))
            .count();
        let lines = commands()
            .filter(|command| matches!(command, Command::Line(_)))
            .count();
        let cubics = commands()
            .filter(|command| matches!(command, Command::Cubic(..)))
            .count();

        assert_eq!(xaml.matches("<PathFigure ").count(), moves);
        assert_eq!(xaml.matches("</PathFigure>").count(), moves);
        assert_eq!(xaml.matches("<LineSegment ").count(), lines);
        assert_eq!(xaml.matches("<BezierSegment ").count(), cubics);
    }

    /// The committed XAML, read at compile time so the test sees the file that the settings build reads.
    const COMMITTED_XAML: &str =
        include_str!("../../../native/windows/VitalisSettings/UiIcons.xaml");

    #[test]
    fn committed_ui_icon_xaml_has_no_stream_geometry() {
        assert!(!COMMITTED_XAML.contains("StreamGeometry"));
        assert!(COMMITTED_XAML
            .contains("<PathGeometry x:Key=\"UiIcon.nav.general\" FillRule=\"Nonzero\">"));
    }

    #[test]
    fn generation_is_deterministic() {
        let first = load_icons(COMMITTED).unwrap();
        let second = load_icons(COMMITTED).unwrap();

        assert_eq!(render_header(&first), render_header(&second));
        assert_eq!(render_xaml(&first), render_xaml(&second));
    }

    /// Writes the render check sheet to the path in `VITALIS_UI_ICON_SHEET`. Run with `--ignored`.
    #[test]
    #[ignore = "writes the render check sheet; set VITALIS_UI_ICON_SHEET and run with --ignored"]
    fn write_contact_sheet() {
        let path = std::env::var("VITALIS_UI_ICON_SHEET").expect("VITALIS_UI_ICON_SHEET is set");
        let file = load_icons(COMMITTED).unwrap();
        let png = contact_sheet_png(&file).unwrap();
        std::fs::write(&path, png).unwrap();
        println!("wrote {path}");
    }
}
