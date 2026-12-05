//! Rasterizes the design SVGs with resvg and encodes the results as PNG through tiny-skia.

use resvg::tiny_skia::{IntSize, Pixmap, Transform};
use resvg::usvg::{Options, Tree};

use crate::Result;

/// Renders an SVG into a square `size` x `size` pixmap, scaling its viewBox to fill it.
/// Text is not rendered: the design SVGs contain shapes only.
pub fn render_svg(svg: &[u8], size: u32) -> Result<Pixmap> {
    let tree = Tree::from_data(svg, &Options::default())?;
    let mut pixmap = Pixmap::new(size, size).ok_or("icon size must be at least 1 px")?;
    let view = tree.size();
    let transform = Transform::from_scale(size as f32 / view.width(), size as f32 / view.height());
    resvg::render(&tree, transform, &mut pixmap.as_mut());
    Ok(pixmap)
}

/// Renders a full-colour PNG (app icon).
pub fn render_png(svg: &[u8], size: u32) -> Result<Vec<u8>> {
    let pixmap = render_svg(svg, size)?;
    Ok(pixmap.encode_png()?)
}

/// Renders a glyph as a white alpha mask. The ink colour of the SVG is ignored and only its
/// coverage is kept, so the app can tint the mask at runtime.
pub fn render_glyph_mask(svg: &[u8], size: u32) -> Result<Pixmap> {
    let rendered = render_svg(svg, size)?;
    // tiny-skia stores premultiplied RGBA. A premultiplied white pixel with coverage `a` is (a, a, a, a).
    let mut data = Vec::with_capacity(rendered.data().len());
    for pixel in rendered.data().chunks_exact(4) {
        let alpha = pixel[3];
        data.extend_from_slice(&[alpha, alpha, alpha, alpha]);
    }
    let dimensions = IntSize::from_wh(size, size).ok_or("glyph size must be at least 1 px")?;
    let mask =
        Pixmap::from_vec(data, dimensions).ok_or("glyph mask buffer has the wrong length")?;
    Ok(mask)
}

/// Renders a glyph mask as a PNG: RGB is white, alpha is the glyph coverage.
pub fn render_glyph_png(svg: &[u8], size: u32) -> Result<Vec<u8>> {
    let mask = render_glyph_mask(svg, size)?;
    Ok(mask.encode_png()?)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::path::Path;

    fn design_svg(relative: &str) -> Vec<u8> {
        let path = Path::new(env!("CARGO_MANIFEST_DIR"))
            .join("../../design/vitalis-design-system/assets")
            .join(relative);
        std::fs::read(&path)
            .unwrap_or_else(|error| panic!("cannot read {}: {error}", path.display()))
    }

    #[test]
    fn small_app_icon_has_visible_pixels_at_16px() {
        let pixmap = render_svg(&design_svg("Logo/vitalis-app-small.svg"), 16).unwrap();

        assert_eq!((pixmap.width(), pixmap.height()), (16, 16));
        assert!(
            pixmap.pixels().iter().any(|pixel| pixel.alpha() > 0),
            "no visible pixels"
        );
    }

    #[test]
    fn cpu_glyph_at_16px_is_a_white_mask_with_alpha() {
        let svg = design_svg("Icons/cpu.svg");
        let mask = render_glyph_mask(&svg, 16).unwrap();

        assert!(
            mask.pixels().iter().any(|pixel| pixel.alpha() > 0),
            "glyph has no coverage"
        );
        assert!(
            mask.pixels()
                .iter()
                .all(|p| p.red() == p.alpha() && p.green() == p.alpha() && p.blue() == p.alpha()),
            "every covered pixel must be white"
        );

        let png = render_glyph_png(&svg, 16).unwrap();
        let decoded = Pixmap::decode_png(&png).unwrap();
        assert_eq!((decoded.width(), decoded.height()), (16, 16));
        assert!(decoded.pixels().iter().any(|pixel| pixel.alpha() > 0));
    }
}
